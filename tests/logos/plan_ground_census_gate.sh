#!/usr/bin/env bash
# plan_ground_census_gate.sh LOGOSC PASS_DIR WHY_LOGOS ACCESS_PLAN_LOGOS FACTS_ROOT
#
# THE REFUSAL CENSUS, RE-DERIVED BY MACHINE — ADR 0025 S2 ("the refusal census
# (why-vocabulary) re-derived, no silence where a drain happens").
#
# TWO VOCABULARIES, ONE CORPUS SWEEP. This compiler publishes justification
# sentences in two families and both are claims about queries that no test held:
#
#   THE REFUSAL VOCABULARY  `why::wg_words` / `why::rj_words` / `why::sz_*_words`
#                           — WHICH ANTECEDENT refused the order axis.
#   THE MATERIALIZATION     `access_plan::MG_*` — WHY a buffer exists (ADR 0025
#   VOCABULARY              §4: `Drain`/`Sort`/`Arrange`, and the two ways of
#                           building NOTHING).
#
# A ground sentence with no query that reaches it is a sentence nobody has ever
# read — the COVERAGE question, and the recorded rule is that coverage is
# measured against what the CORPUS has, not what the lattice admits. This gate
# measures it: it compiles the whole `wql_*`/`deem_*` pass corpus with
# `LOGOS_TRACE_PLAN=1` and `--gen-dir`, tallies every ground token EXTRACTED FROM
# THE SOURCE FILES (never a second copy of the list — a hand-kept copy is how a
# new ground escapes a census), and partitions the vocabulary into WITNESSED and
# UNWITNESSED against the pin block below.
#
# ⚠ THE PARTITION IS CHECKED IN BOTH DIRECTIONS. A token declared UNWITNESSED
# that the corpus DOES reach is a failure exactly like a witnessed one going
# quiet: an exemption nobody checks in the abuse direction is worse than no
# exemption, because the green then vouches for it.
#
# ⚠⚠ THE MATERIALIZATION HALF OF THE DEBT LEDGER IS EMPTY AS OF S2h, AND ITS FOUR
# ENTRIES LEFT IT BY TWO DIFFERENT ROUTES. It read `MG_REL_BLOCK` /
# `MG_UNDECIDED` / `MG_GPATH` / `MG_UNPROVEN` — the grounds the single-pass walk
# (`plan_insert_drains`, `plan_mark_single_pass` before the S2j inversion) carries
# that no fixture had driven through a node, and the S2 rule was that the proof
# could not be retired until the set was empty. It was retired at S2j, by moving
# the grounds onto the nodes rather than by dropping them — which is why this
# gate's subject did not change when the function's name did: the census has
# always read the TRACE, and the trace still names all eight grounds.
#
#   THREE WERE DEBT AND ARE NOW WITNESSED — `MG_REL_BLOCK`, `MG_UNDECIDED`,
#   `MG_UNPROVEN`, all three by `pass/deem_mat_ground_witness.logos`, the one
#   fixture this census has ever been given. WHY 175 CORPUS FIXTURES COULD NOT
#   REACH THEM AND ONE FILE COULD: all three require a source whose producer
#   OFFERS AN ITERATOR, because `access_plan_decide_mode` answers `MG_CONTAINER`
#   first for everything else — and every `rel` block, `&Writ` graph and `&[T]`
#   param in the corpus is a container. The fixture pairs an iterator source
#   (`MapSource::rel entry`) with a `rel` block, with a traversal step, and with a
#   query that never names it.
#
#   ONE WAS NOT DEBT — `MG_GPATH` IS DELETED, REFUTED RATHER THAN WITNESSED.
#   `desugar_program_gpaths` (`wql.logos:177`) runs BEFORE `walk_program_params`
#   and clears `has_gpath` on every query kind (Simple's entry node is REPLACED by
#   an `RQJoin`; Join and Aggr assign `false` in place), so the two arms of
#   the single-pass walk that read it could not execute. CONTROL, both
#   directions, one at a time, restored to a byte-identical source with a green
#   checkpoint between: `error(…)` in both gpath arms ⇒ the corpus is UNCHANGED
#   (159 dumps / 6,776,657 bytes, `diff -rq` EMPTY, the same two pinned compile
#   failures) across the ~20 graph-path fixtures that exercise the sugar; the SAME
#   edit in the `has_order` arm one line up ⇒ 158 dumps / 3 failures / −111,952
#   bytes, which is what says the zero was measured rather than inherited from a
#   stale build. A ground nothing can reach is not a fixture someone owes — it is
#   a justification for a decision the compiler never makes, and carrying it as
#   debt would have held a census line open forever.
#
# ⚠ THE FIXTURE IS NOT THIS GATE GRADING ITS OWN HOMEWORK, and the guard is
# stated rather than asserted. A fixture written to make a census line green would
# assert the TRACE and nothing else, and would pass over an emitter that
# materialized the wrong thing or nothing at all. Each of the three queries has a
# RUNTIME oracle over the emitted artifact — the row sequence, and the PULL COUNT
# of an iterator that has no length and cannot be read twice. The third one's
# oracle found a real cost rather than confirming one: `w_unproven` pulls six rows
# out of a source its query never names, because the walk answers only for the
# sources the ENTRY QUERY NAMES while the prelude materializes every source the
# natspec REGISTERED. (S2j moved that fallback INTO `plan_insert_drains`, where
# the sentence is now authored beside the ground instead of being recovered from
# the mode pass one phase later; the trace text is unchanged.) `MG_UNPROVEN` is the plan's honest account of
# that drain, and it is pinned here, not fixed in passing: removing the drain is
# an emitter change with its own artifact delta.
#
# ── ADR 0025 S3b — THIS GATE DID NOT MOVE, AND THAT IS THE ASSERTION ─────────
#
# S3b changed the Drain node's LANDING TYPE (`Vec<R>` -> `Buffer<R>`, the
# accumulator spelling: two string literals in `plan_walker::emit_prelude_oneshot`'s
# drain arm). It changed no ground, no node, no plan decision and no count here,
# and every number in this header is the same number afterwards. That is not a
# stage that "didn't need the census" — it is the census being the thing that says
# S3b touched only the landing: had the change reached the DECISION layer, the
# `MG_*` tallies or the Arrange/hash-join counts would have moved, and had it
# reached the slice arm, `logos_09_slice_scan_codegen`'s byte-pin would have.
# Corpus-wide the whole delta was 10 sites in 6 fixtures, +60 bytes.
#
# ── NO SILENT DRAIN (the structural half, and the reason for the sweep) ───────
#
#   FACT A  NO SILENCE, CORPUS-WIDE. Per plan block, a rel that reports the
#           `materialize` verdict must ALSO carry a node line or the positive
#           "no node: already a buffer" ground. A materialization the plan
#           performed and did not name is the exact defect S2 closes, and the
#           four-fixture `logos_09_plan_nodes` sees it on four plans; this sees
#           it on every plan the corpus compiles.
#
#   FACT B  THE PRELUDE BUFFERS ARE THE DRAIN/SORT NODES, PER FIXTURE AND IN
#           TOTAL. #(drain+sort nodes) == #(`let mut __it_…` bindings in the
#           `--gen-dir` dump). ⚠ Since S2b the emitter CHOOSES that arm from the
#           node, so for the per-rel prelude this equality is true by
#           construction; it is kept because it still fails on a node dropped
#           past the list's capacity, an arrange node miscounted as a prelude
#           one, or a rel whose prelude arm is the container arm. The independent
#           oracle for that clause is the forcing control recorded in ADR 0025,
#           not this gate.
#
#   FACT N  THE PRELUDE LANDING IS ITS NODE'S, PER HEAD, PER FIXTURE AND IN
#           TOTAL (ADR 0025 R-F). #(`drain` nodes) == #(`let mut __rdb_<r>:
#           Buffer<…>`) == 7 and #(`sort` nodes) == #(`let mut __rsb_<r>:
#           Buffer<…>`) == 5, plus #(Buffer-typed `__rel_<r>`) == 0.
#           ⚠ THIS COULD NOT BE WRITTEN BEFORE R-F, and that is the point of the
#           rename it records. Both landings were spelled `__rel_<r>` — the name
#           the SCC accumulator, the rel-fn one-shot result and the native
#           container binding also use — so the artifact side of this identity
#           was a population of 217 that no grep could partition, and FACT B
#           could pin only the PRODUCER binding (`__it_`) and only as a SUM over
#           the two heads. `push_land_name` (access_plan.logos) spells the name
#           from the node; the identity is now per head.
#           ⚠ AND IT IS NOT FACT B RESTATED: FACT B compares the plan against a
#           binding the same arm writes one line earlier, so a composer that
#           spelled every landing `__rdb_` keeps FACT B green and reds this. The
#           third clause is the ABUSE DIRECTION — a Buffer landing that kept the
#           old spelling would leave the two counts merely SMALLER, which reads
#           exactly like a corpus that drains less.
#
#   FACT C  THE ARRANGE DEFICIT IS CLOSED — 598 == 598, per fixture and in
#           total (594 == 594 at S2d; S2h and then S3f each added one fixture
#           that builds two indexes, and the EQUALITY is what carried both
#           additions unremarked — the number moves, the assertion does not).
#           ⚠⚠ THIS CLAUSE CHANGED IN S2d AND BOTH THE NUMBER AND THE
#           SHAPE OF THE ASSERTION MOVED; here is the whole delta.
#
#           BEFORE (S2b): 31 arrange nodes against 594 emitted index bindings,
#           the gap PINNED as accounted debt, and the per-fixture assertion was
#           the inequality `arrange <= hash joins`.
#           AFTER  (S2d): 594 arrange nodes against 594 emitted index bindings,
#           and the per-fixture assertion is the EQUALITY `arrange == emitted
#           index bindings`.
#
#           WHY THE NUMBER MOVED — the debt was two classes and both were one
#           defect. The Arrange node used to be authored by the PLANNER
#           (`AccessPlan::arrange`), keyed by the REL REGISTRY index, one entry
#           per join STEP. So it could not count the carried nests (the emitter
#           writes one build phase per step PER NEST, and `decide_join_orders`
#           does not run until emission — after the plan is finished), and it
#           could not see a source that is not a rel AT ALL: a query over wql!
#           `&[T]` PARAMS registers zero rels, so `si >= 0` gated every node out
#           and the plan said nothing while the artifact built indexes —
#           `wql_key_spelling_e2e`, 0 node lines against 44 emitted indexes. The
#           node is now authored at the build phase (`join_sel::arrange_node`),
#           keyed by the source the registry names when it can and by the
#           source's own name when it cannot. That is the whole 31 → 594.
#
#           WHY THE ASSERTION'S SHAPE MOVED, STATED AS A LOSS AND A GAIN. The
#           old inequality's premise — one strategy decision per built index —
#           IS FALSE, and this gate's own header asserted it: measured,
#           `wql_join_order_multi_e2e` builds 27 indexes under 24 `hash join`
#           lines, because a step decided at emission is traced once and built
#           once per nest. So the inequality could not be kept truthfully. What
#           replaces it is tighter (an equality, per fixture, on the exact count)
#           but it is now TRUE BY CONSTRUCTION: `arrange_node` fires under
#           `build_phase_frag`'s own emitting condition. Said plainly rather than
#           left for a reader to discover — this clause is no longer an
#           independent oracle for "the plan's account matches the artifact". Its
#           independent oracles are the per-fixture LITERALS in
#           `plan_nodes_gate.sh` (`d` arranged 3 times over one source named
#           twice, `h` once) and the total pinned here, which reds if a build
#           phase is emitted from a fourth site that forgets to name its node.
#
#   FACT E  EVERY SORT-KEY VECTOR IS A NAMED KEY COLLECTION — #(`key vector`
#           lines) == #(emitted `let mut __ks`), per fixture and in total (123).
#           NEW IN S2d, and it is the other half of the same blind class: 119 of
#           these vectors sat in 48 fixtures against THREE Sort nodes, because a
#           sort over a slice-param source has no rel to hang a node on. ⚠ IT IS
#           NOT COUNTED AS A NODE, deliberately: `__ks` is the Sort's KEY
#           COLLECTION, not a second materialization — `deem_batch_scan_drain`
#           emits 2 `__ks` against 2 Sort nodes and 3 `__ix0`, the third
#           permutation being the aggregate's group-row one, which has NO key
#           vector. So `__ks` witnesses a sort scaffolding EXACTLY where `__ix0`
#           over-counts, and it is reported as the Sort's field (key type,
#           index-vector arity) under its own verdict word. The prelude Sort
#           (FACT B's 3, part of the 7 `__it_`) is a DIFFERENT thing — the
#           ordered drain of a SOURCE — and conflating the two is what left 119
#           vectors unclassed.
#
#   FACT G  THE PERMUTATION VECTORS ARE COUNTED — #(`let mut __ix<k>`) == 311,
#           corpus-wide, plus the per-fixture direction `perm >= ks` (a key
#           vector with nothing to permute is red). NEW IN S3e.
#
#           ⚠ IT IS A COUNT AND NOT AN EQUALITY AGAINST THE NODE LAYER, and the
#           number that refuses the equality is 85. S3e was asked to make the 311
#           permutation bindings "node-owned" by the Sort node. Measured on this
#           corpus first: 39 of the 89 fixtures that emit `__ix<k>` emit NO `__ks`
#           whatsoever, accounting for 85 of the 311 bindings. Those are not sort
#           permutations. The aggregate emitter declares `let mut __ix0` in its
#           group-row OUTPUT phase UNCONDITIONALLY (`rexpr_walk.logos`, the
#           `output` block: `collect` starts as a bare `__ix0.push(__r)` and only
#           the `mods.has_sort` arm adds `__ks`/`sort_perm_frag`), so `__ix0`
#           there is the group-row enumeration order and exists with no `order by`
#           anywhere in the query. A Sort node owning all 311 would assert a
#           materialization for an ordering nobody requested, 85 times.
#
#           ⚠ AND THE REMAINING 226 ARE ALREADY NODE-OWNED — under FACT E, by the
#           name S2d chose ON A MEASUREMENT. The scaffolding sort already reports
#           through `join_sel::sort_key_vector` (which fires at exactly the three
#           `order by` sites, already resolves the blind class through
#           `join_sel::node_subject`, and is pinned per fixture and in total).
#           What S3e would add is a RENAME of its verdict word to `sort` — and
#           that is the one edit this gate can prove wrong without running the
#           emitter: FACT B is `drain + sort == __it_` PER FIXTURE over the
#           PRELUDE plane, so a scaffolding line reading `sort` reds 89 fixtures
#           and, worse, would be counted as a prelude materialization by every
#           other reader of the trace. S2d wrote that down; this is the sensor
#           that keeps the two planes apart now that the count is pinned.
#
#           SO THE BLIND SPOT S3e ACTUALLY CLOSED is neither of those: nothing
#           held the 311 at all. `tot["ix"]` is the INDEX builds (`__hm`/`__hs`/
#           `__bt`, FACT C); the permutation vectors were never read off the
#           artifact, so a sort permutation appearing or vanishing moved no
#           number in this census. It does now.
#
#   ⚠ THE OTHER NUMBERS THAT MOVED WITH S2d, AND WHY. `already a buffer`
#     187 → 203 and `read once` 15 → 18. Neither is a behaviour change: those
#     lines are `explain()`'s POSITIVE absence sentences, printed for a rel with
#     no node of its own, and a rel whose ONLY node was the planner-side arrange
#     used to suppress them. With the arrange node authored at emission those
#     rels now say what they build in the prelude — nothing — which is the
#     sentence the absence line exists to say. `drain` 4, `sort` 3, `__it_` 7 and
#     `hash join on` 491 are UNCHANGED: S2d touched no prelude decision.
#
#   ⚠ S2f / S2g — THE SHAPE READINGS DIED AND NOT ONE PINNED NUMBER MOVED. Said
#     here explicitly, because "the gate is unchanged" is exactly what a stage
#     that did nothing also looks like, and the pin block must never be able to
#     mean two things.
#
#     WHAT CHANGED. The three emitter sites that inferred a scan's SHAPE from
#     `rel_stream` now ask the PLAN'S NODE, through one predicate that lives with
#     the field: `MacroParams::rel_src_unmaterialized` (`params.logos`), which is
#     `rel_src_node(src) == AD_NONE()`.
#       • `rexpr_walk::emit_simple`      — the streamed-scan arm (S2f)
#       • `rexpr_walk::analyze_chain`    — `st_stream[i]` (S2g)
#       • `rexpr_walk::chain_nest_frag`  — `base_streams` (S2g)
#     The prelude was already node-driven (S2b). `rel_stream`/`rel_iter` survive
#     at four sites that read a DECISION and not a shape, each now carrying the
#     S1 gate's correction at the line: `join_order::prep_size_reason` and
#     `::run_size_expr_of` (the size axis), `rexpr_walk`'s incremental-fold
#     decline, and the source-vs-scalar readings of `is_slice`.
#
#     WHY NO NUMBER MOVED, AS AN ARGUMENT AND NOT A HOPE. `plan_apply_access`
#     walks `ri < ap.n` with `ap.n == prm.rel_n` (`access_plan_new(prm.rel_n)`,
#     `plan_walker:1890`), runs on EVERY emission path after the last `rel_add`,
#     and writes `rel_node[ri] = AD_NONE()` under exactly the `ap.stream[ri]`
#     that also sets `rel_stream[ri] = true`. So over every rel a plan
#     registered the two predicates are one predicate. They differ only on a
#     name that is NO REL — where the node answers `AD_BUFFER` (a slice param IS
#     a buffer) and the boolean's `false` was an accident of its default. No
#     trace line, no ground and no artifact binding is derived from either, so
#     drain 4 / sort 3 / arrange 594 / hash join 491 / index 594 / `__ks` 123 /
#     container 203 / read-once 18 all stand.
#
#     THE ORACLE THAT MAKES THAT FALSIFIABLE IS NOT THIS GATE. It is the corpus
#     snapshot (`/home/logos/sandbox/wql_corpus_snapshot.sh`): 159 dumps /
#     6,776,657 bytes before and after each of the two stages, `diff -rq` EMPTY,
#     rc 0 from a redirect. Measured en route and worth keeping: adding
#     `use logos.std.wql.access_plan;` to `rexpr_walk.logos` so the call site
#     could spell `AD_NONE()` moved 156 of the 159 dumps (+85,994 bytes) — a
#     generated module inherits the EMITTING module's use-list verbatim. That is
#     why the predicate lives in `params.logos` and why `-1`/`-2` are spelled
#     there rather than called.
#
#     FIRE COUNTS INSIDE THE NEW BRANCHES (temporary `plan_trace`, removed after
#     measuring; a branch that never runs leaves every fixture green):
#       emit_simple streamed arm   11 fires / 6 fixtures
#       analyze_chain st_stream     3 fires / 3 fixtures
#       chain_nest_frag base        4 fires / 4 fixtures
#
#     PROBE PAIRS, each restored to a GREEN BUILD before the next:
#       A  invert `rel_src_unmaterialized`      -> stdlib build RED
#          ("slice has no method 'next'", canon_op_unknown_run)
#       B  a non-rel name answers `AD_NONE`     -> corpus 159 -> 122 dumps,
#          2 -> 39 compile-failures (37 fixtures witness the `AD_BUFFER` answer)
#       C  invert `st_stream[i]`                -> stdlib build RED
#          (canon_split_fast_run, type mismatch `&[u8]` vs `&&[u8]`)
#       D  invert `base_streams`                -> stdlib build RED
#          (canon_split_volume_run, same class, a DIFFERENT function)
#
# ⚠ LIKE CENSUS FACT 5, THE EXACT TOTALS GO RED WHEN THE CORPUS GROWS, ON
# PURPOSE. A ground census measured against a stale corpus is worth nothing; the
# failure message prints every number so the fix is one edit to the pin block,
# made WITH the change that moved it and next to the sentence saying which class
# the new materialization belongs to.
#
# ⚠ NO PIPE INTO `wc`/`grep -q` ON A COUNT: under `pipefail` a legitimately-zero
# `grep` fails the command and zero is an expected answer here throughout. All
# tallying happens in the python pass, which reads files, not pipes.
set -uo pipefail

LOGOSC="$1"
PASS="$2"
WHY_SRC="$3"
AP_SRC="$4"
# The facts tree written by the per-fixture ctest tests (task #85). See the
# fold below, and `facts_emit.sh` / `facts_fold.sh` for the argument. Copy this
# tree and pass the copy to perturb the census's INPUT for a bite-proof — the
# completeness and staleness refusals run on the copy exactly as on the real
# one, which is what this gate's siblings' old `PRESWEPT` hook gave away.
FACTS="${5:?facts root}"

TMPD=$(mktemp -d)
trap 'rm -rf "$TMPD"' EXIT
export LC_ALL=C
# shellcheck source=facts_fold.sh
. "$(dirname "$0")/facts_fold.sh"

shopt -s nullglob
FIXTURES=("$PASS"/wql_*.logos "$PASS"/deem_*.logos)
if [ "${#FIXTURES[@]}" -lt 150 ]; then
    echo "FAIL: only ${#FIXTURES[@]} corpus fixtures matched — the census is blind."
    exit 1
fi
# EVERY member of the population, or nothing at all. A census that measured 3
# of 191 fixtures and reported green would be strictly worse than the sweep it
# replaced; the refusal names every missing member. See facts_fold.sh.
facts_require "$FACTS" "$LOGOSC" "plan-ground" "${FIXTURES[@]}"

# ── THE FOLD (task #85) ─────────────────────────────────────────────────────
# THIS GATE NO LONGER COMPILES ANYTHING. It used to write a `one.sh` worker to
# a temp dir and drive 191 of them with `xargs -0 -P "$SWEEP_P"`, where
# `SWEEP_P` came from `LOGOS_GATE_SWEEP_P` / `CTEST_INTERACTIVE_DEBUG_MODE` /
# `nproc` — a second scheduler inside a test that ctest was already scheduling,
# re-compiling 191 programs the corpus tests compile anyway. Every line of that
# is deleted. The per-fixture ctest tests emit their `--gen-dir` units, their
# whole `LOGOS_TRACE_PLAN=1` stderr and their rc as a side product of the one
# compile they already run (`run_test.sh` -> `facts_emit.sh`); this gate
# declares `FIXTURES_REQUIRED "logos_facts_glob"` so ctest runs them first; and
# what remains here is a serial fold over what they wrote.
#
# The staging below reproduces EXACTLY the file layout the worker produced —
# `$O/<b>.err`, `$O/<b>.count`, `$O/<b>.dx`, `$O/_failed` — so the census pass
# that reads them is untouched. The grep block is the worker's, verbatim, with
# one substitution: the dumps come from the facts tree (`$G/gen`) instead of
# from a compile this script ran, and `$d` is now scratch only. `_failed` is
# derived from the RECORDED rc rather than from the exit status of a compile
# that happened here — the same fact, read where it was written down.
mkdir -p "$TMPD/o"
O="$TMPD/o"
for f in "${FIXTURES[@]}"; do
b=$(basename "$f" .logos)
G="$FACTS/$b"
d="$O/$b.d"
mkdir -p "$d"
cp "$G/plan.err" "$O/$b.err"
if [ "$(cat "$G/rc")" = 0 ]; then :; else echo "$b" >> "$O/_failed"; fi
shopt -s nullglob
# The USER module's dumps only: `logos.gen.*` holds the family DEFINITIONS, and
# a producer found there says nothing about what this query builds.
#
# ⚠ THE SCOPE IS "EVERY DUMP THAT IS NOT `logos.gen.*`", NOT "`test.*`" (S2d).
# It was `test.*` and that is the fixture's PACKAGE name, not a property of the
# user module: two corpus fixtures declare their own package, so their whole
# emitted side — 4 `__ks` vectors between them — was invisible to this census
# while looking exactly like a fixture that builds nothing. Named by shape, so a
# third fixture with its own package name cannot go quiet the same way.
ALLD=("$G"/gen/*.gen.logos)
UD=()
for x in "${ALLD[@]}"; do
    case "$(basename "$x")" in logos.gen.*) ;; *) UD+=("$x");; esac
done
nit=0; nix=0; nks=0; npm=0; ngk=0; ngc=0; ngr=0; nga=0; nqo=0; nqs=0; nro=0
nfdl=0; nfnd=0; nfrs=0; nfbe=0; nfky=0; nfrd=0
nrdb=0; nrsb=0; nrelb=0; nrfa=0; nrfaa=0; nrelv=0; nrls=0; nrlsa=0; nrelw=0
ndx=0
ncv=0
nap="0 0 0 0 0 0 0 0 0 0 0 0"
if [ "${#UD[@]}" -ge 1 ]; then
    grep -Eh 'let mut __it_[a-z_0-9]+:' "${UD[@]}" > "$d/it" 2>/dev/null
    # ── ADR 0025 R-F — THE PRELUDE LANDING, GREPPED PER NODE (FACT N) ────
    # Until R-F the Drain and Sort landings were both spelled `__rel_<r>`, the
    # same name the three `Vec` arms use, so no grep here could separate the
    # 12 owned Buffer landings from the 205 unowned Vec ones — FACT B could
    # pin only the PRODUCER (`__it_`) and the landing side went unmeasured.
    # `push_land_name` (access_plan.logos) now spells the name from the NODE,
    # so each head has its own artifact-side grep and the identity is per HEAD
    # rather than per arm.
    grep -Eh 'let mut __rdb_[a-z_0-9]+: Buffer<' "${UD[@]}" > "$d/rdb" 2>/dev/null
    grep -Eh 'let mut __rsb_[a-z_0-9]+: Buffer<' "${UD[@]}" > "$d/rsb" 2>/dev/null
    # ── ADR 0025 R-G — THE FIXPOINT ACCUMULATOR'S LANDING (FACT O) ───────
    # THE SHAPE AND NOT ONLY THE NAME, and that is the whole design of this
    # clause. The head (`fixpoint accumulator`) and the binding name (`__rfa_`)
    # are BOTH derived from `prm.rel_node`, so a mis-route in
    # `plan_mark_rel_landings` moves them together and a plan-vs-artifact
    # equality stays green while the plane is destroyed — the R-C2 P2 probe's
    # shape, which is the reason that probe is recorded. The RHS is derived
    # from neither: `= Vec::<R>::new()` is written by `emit_prelude_scc` and by
    # nothing else, so pinning the name against the SHAPE closes the direction
    # the equality cannot see. `rfaa` counts every `__rfa_` binding whatever
    # its shape; `rfaa != rfa` IS the mis-route.
    grep -Eh 'let mut __rfa_[a-z_0-9]+: Vec<.*> = Vec::<.*>::new\(\);' "${UD[@]}" > "$d/rfa" 2>/dev/null
    # ⚠ `let mut` OPTIONAL HERE AND MANDATORY IN THE SHAPED GREP ABOVE, which
    # is the difference that makes this clause bite: the accumulator is the only
    # arm that binds with `mut`, so a landing that wears this name WITHOUT it is
    # already the mis-route. Measured — with `mut` required here, the head-swap
    # probe left this count at 0 and the clause read green while the corpus
    # totals carried the red alone.
    grep -Eh 'let (mut )?__rfa_[a-z_0-9]+:' "${UD[@]}" > "$d/rfaa" 2>/dev/null
    # ⚠ THE ABUSE DIRECTION, R-F's clause applied to this stage: an accumulator
    # still spelled `__rel_<r>` is one that bypassed `push_land_name` — a
    # fourth arm, a hand-written literal, or half a revert. It would leave the
    # grep above merely SMALLER, which reads exactly like a corpus with less
    # recursion in it. `let mut __rel_<r>: Vec<` is unambiguous: the container
    # arm binds with `let`, not `let mut`. Pinned at 0.
    grep -Eh 'let mut __rel_[a-z_0-9]+: Vec<' "${UD[@]}" > "$d/relv" 2>/dev/null
    # ── ADR 0025 R-G ARM B — THE ONE-SHOT REL RESULT'S LANDING (FACT O) ──
    # Same three-clause shape as the accumulator above, and the shape probe is
    # the RHS again: the one-shot arm is the only emitter that binds a prelude
    # `Vec` to a call of `__wql_<q>_rel_<r>(`. `rlsa` counts the name whatever
    # the RHS; `relw` is the abuse direction — a helper result still spelled
    # `__rel_<r>`, which would leave the shaped grep merely smaller and read
    # exactly like a corpus with fewer rel blocks in it.
    grep -Eh 'let __rls_[a-z_0-9]+: Vec<.*> = \(?__wql_[a-z_0-9]+_rel_[a-z_0-9]+\(' "${UD[@]}" > "$d/rls" 2>/dev/null
    grep -Eh 'let (mut )?__rls_[a-z_0-9]+:' "${UD[@]}" > "$d/rlsa" 2>/dev/null
    grep -Eh 'let __rel_[a-z_0-9]+: Vec<.*> = \(?__wql_[a-z_0-9]+_rel_[a-z_0-9]+\(' "${UD[@]}" > "$d/relw" 2>/dev/null
    # ⚠ THE ABUSE DIRECTION, and it is the clause that makes the two above mean
    # anything. A Buffer-typed landing still spelled `__rel_<r>` is a drain or
    # sort that did NOT go through the composer — the collision returning by a
    # fourth arm, a hand-written literal, or a revert of half the rename. It
    # would leave the two greps above merely SMALLER, which reads exactly like
    # a corpus that drains less. Pinned at 0.
    grep -Eh 'let mut __rel_[a-z_0-9]+: Buffer<' "${UD[@]}" > "$d/relb" 2>/dev/null
    grep -Eh 'let mut __(hm|hs|bt)[0-9]+:' "${UD[@]}" > "$d/ix" 2>/dev/null
    grep -Eh 'let mut __ks:' "${UD[@]}" > "$d/ks" 2>/dev/null
    # S3e — THE PERMUTATION VECTORS. `__ix<k>` (digit-suffixed) and NOT the bare
    # `__ix`, which is `jc_order_pick`'s join-order discriminant — a different
    # binding that this grep must not collect. Measured: 311 suffixed against 24
    # bare, corpus-wide.
    grep -Eh 'let mut __ix[0-9]+:' "${UD[@]}" > "$d/pm" 2>/dev/null
    # ADR 0025 §8 — THE GROUP FRAME'S EMITTED COLUMNS, one grep per family
    # because the four are pinned apart: they have different consumers
    # (`__g_cnt` exists for `avg`, `__g_row` for the representative class) and a
    # single pattern would let one family absorb another's disappearance.
    grep -Eh 'let mut __g_key:' "${UD[@]}" > "$d/gk" 2>/dev/null
    grep -Eh 'let mut __g_cnt:' "${UD[@]}" > "$d/gc" 2>/dev/null
    grep -Eh 'let mut __g_row:' "${UD[@]}" > "$d/gr" 2>/dev/null
    grep -Eh 'let mut __ga_[a-z_0-9]*:' "${UD[@]}" > "$d/ga" 2>/dev/null
    # ADR 0025 R-B — THE OUTPUT SEAM'S TWO LANDINGS, GREPPED APART. `__out` is
    # the query output and `__rout` the rel one-shot's result; before R-B1 both
    # were spelled `__out` and no census could tell them apart. ⚠ `let mut`, so
    # the 336 `let __out: &mut Vec<…>` fixpoint ALIASES (and R-B1's own alias)
    # are excluded — an alias is a borrow onto someone else's landing, not a
    # materialization, and counting it here would make FACT J assert that the
    # plan names a collection that was never allocated.
    # ⚠ `Vec<`, AND THE TYPE IS LOAD-BEARING — MEASURED, NOT ASSUMED. This
    # grep was written `let mut __out:` and FACT J reddened on its first run,
    # corpus-wide 606 against a plan side of 605, all of it one fixture
    # (`wql_trama_combined_e2e`). The 606th is `let mut __out: String` — the
    # TRAMA TEMPLATE renderer's output buffer (`trama_render.logos:732`), which
    # reuses the name and is not a query output at all: it is a rendered string,
    # it has no plan, and `criterion1_materialization_instrument.sh`'s D2 never
    # counted it either (its type filter is Vec|Buffer|HashMap|BTreeMap). So the
    # collection form is what FACT J is about — and the String landing is
    # counted BESIDE it rather than dropped, because narrowing a population
    # without pinning what left it is how a class goes quiet.
    # ⚠ ADR 0025 R-H (b′) — `Vec<` BECAME `Buffer<`, AND THE TYPE IS STILL
    # LOAD-BEARING FOR THE SAME REASON. The query-output landing moved to the
    # output plane's own vocabulary (`let mut __out: Buffer<E>` +
    # `return Result::Ok(__out.into_vec())`, four emitter sites in
    # `rexpr_walk.logos`); the `Vec<` spelling now matches NOTHING and this
    # grep would read 0 against a plan side of 606. The floor does NOT move —
    # `EXPECT_OUTQ` stays 606 — because the population is the same bindings,
    # re-typed; only the token changed. The String landing beside it
    # (`trama_render.logos`) is untouched and still counted separately, and the
    # 381 `let __out: &mut Vec<…>` fixpoint ALIASES are still excluded by the
    # `let mut` prefix: (b′) did NOT move them (336 are over `__nd_<m>`, 45 over
    # `__rout`), which is why the alias spelling still says `Vec`.
    grep -Eh 'let mut __out: Buffer<' "${UD[@]}" > "$d/qo" 2>/dev/null
    grep -Eh 'let mut __out: String' "${UD[@]}" > "$d/qs" 2>/dev/null
    grep -Eh 'let mut __rout:' "${UD[@]}" > "$d/ro" 2>/dev/null
    # ── ADR 0025 R-C2 — THE FIXPOINT PLANE'S SIX LANDINGS (FACT K) ───────
    # ⚠ EVERY PATTERN REQUIRES THE `_<relname>` SUFFIX, and that is what keeps
    # these greps honest rather than convenient. The role name alone is
    # AMBIGUOUS in this tree: bare `__rs` is the one-shot rel helper's dedup
    # set in `_run` — a different role in a different emitter region, 45 of
    # them, 1:1 with `__rout` — while `__rs_<m>` is the fixpoint member's
    # novelty shadow set. A pattern written `let mut __rs` would silently take
    # both and FACT K would assert an identity over a population it had
    # mis-drawn. The relation name can itself begin with `__` (`__reach_w`
    # gives `__rs___reach_w`), which `[a-z_0-9]+` covers.
    grep -Eh 'let mut __dl_[a-z_0-9]+:'   "${UD[@]}" > "$d/fdl" 2>/dev/null
    grep -Eh 'let mut __nd_[a-z_0-9]+:'   "${UD[@]}" > "$d/fnd" 2>/dev/null
    grep -Eh 'let mut __rs_[a-z_0-9]+:'   "${UD[@]}" > "$d/frs" 2>/dev/null
    grep -Eh 'let mut __best_[a-z_0-9]+:' "${UD[@]}" > "$d/fbe" 2>/dev/null
    grep -Eh 'let mut __keys_[a-z_0-9]+:' "${UD[@]}" > "$d/fky" 2>/dev/null
    # R-C3 — the one-shot rel helper's dedup set. Its own name since R-C3
    # renamed it off the `__rs` prefix; before that this grep could not have
    # been written at all without also taking the 218 fixpoint shadow sets.
    grep -Eh 'let mut __rds:' "${UD[@]}" > "$d/frd" 2>/dev/null
    nfdl=$(wc -l < "$d/fdl"); nfnd=$(wc -l < "$d/fnd"); nfrs=$(wc -l < "$d/frs")
    nfbe=$(wc -l < "$d/fbe"); nfky=$(wc -l < "$d/fky")
    nfrd=$(wc -l < "$d/frd")
    nit=$(wc -l < "$d/it")
    nrdb=$(wc -l < "$d/rdb")
    nrsb=$(wc -l < "$d/rsb")
    nrelb=$(wc -l < "$d/relb")
    nrfa=$(wc -l < "$d/rfa")
    nrfaa=$(wc -l < "$d/rfaa")
    nrelv=$(wc -l < "$d/relv")
    nrls=$(wc -l < "$d/rls")
    nrlsa=$(wc -l < "$d/rlsa")
    nrelw=$(wc -l < "$d/relw")
    nix=$(wc -l < "$d/ix")
    nks=$(wc -l < "$d/ks")
    npm=$(wc -l < "$d/pm")
    ngk=$(wc -l < "$d/gk")
    ngc=$(wc -l < "$d/gc")
    ngr=$(wc -l < "$d/gr")
    nga=$(wc -l < "$d/ga")
    nqo=$(wc -l < "$d/qo")
    nqs=$(wc -l < "$d/qs")
    nro=$(wc -l < "$d/ro")
    # ── ADR 0025 §12 `direct` — THE STATE STRUCT, COUNTED IN THE WORKER ──
    # It has to be counted HERE because `$d/gen` is deleted below, and it is
    # counted with awk because the shape is TWO LINES: the `#[borrow_carrying]`
    # attribute and the `pub struct …Dx {` header, with the emitter's blank line
    # between them. Matching the header alone would count any user struct whose
    # name happens to end in `Dx`; the attribute is what makes it this
    # emitter's, and `emit_stream_direct` is the only place that writes the
    # pair.
    # ADR 0025 criteria L8 — a comprehension's landing `({ let mut __cv: Vec<…>`
    # (`codegen::emit_comprehension`): a materialization whose ground no other
    # count holds, pinned on its own (EXPECT_CV).
    ncv=$(grep -Eoh 'let mut __cv: Vec<' "${UD[@]}" 2>/dev/null | wc -l)
    ndx=$(awk '
        /^#\[borrow_carrying\]$/ { bc = 1; next }
        /^[[:space:]]*$/           { next }
        { if (bc && $0 ~ /^pub struct [A-Za-z_0-9]+Dx[A-Za-z_0-9]* \{$/) c++; bc = 0 }
        END { print c + 0 }' "${UD[@]}")
fi
echo "$b $nit $nix $nks $npm $ngk $ngc $ngr $nga $nqo $nqs $nro $nfdl $nfnd $nfrs $nfbe $nfky $nfrd $nrdb $nrsb $nrelb $nrfa $nrfaa $nrelv $nrls $nrlsa $nrelw" > "$O/$b.count"
echo "$ndx" > "$O/$b.dx"
echo "$ncv" > "$O/$b.cv"
rm -rf "$d"
done


# ── the census ───────────────────────────────────────────────────────────────
python3 - "$TMPD/o" "$WHY_SRC" "$AP_SRC" "${#FIXTURES[@]}" <<'PY'
import os, re, sys, glob, collections

OD, WHY_SRC, AP_SRC, NFIX = sys.argv[1], sys.argv[2], sys.argv[3], int(sys.argv[4])
fail = []

# ── THE PIN BLOCK ────────────────────────────────────────────────────────────
# Measured 2026-08-13 on the S2h tree, over the whole wql_/deem_ pass corpus.
#
# ⚠ EVERY NUMBER THAT MOVED IN S2h MOVED FOR ONE REASON — the corpus gained ONE
# fixture, `deem_mat_ground_witness`, and the deltas below are exactly that
# fixture's own artifact, counted three ways. NOTHING ELSE MOVED, and the oracle
# that makes that falsifiable is not this gate: the corpus snapshot
# (`/home/logos/sandbox/wql_corpus_snapshot.sh`) before and after S2h differs by
# the single line `Only in after: deem_mat_ground_witness.gen` — every one of the
# 159 pre-existing dumps is BYTE-IDENTICAL, so the `MG_GPATH` deletion, the
# empty-sentence fallback in the node author and the three survivor
# citations emitted no text at all. The per-fixture deltas, from that dump:
#   drain    +3   (`w_rel_block`, `w_undecided`, `w_unproven` — one each)
#   __it_    +3   (`let mut __it_s`, one per query — FACT B holds per fixture)
#   arrange  +2   ·  index  +2   ·  hash join  +2   (the two keyed steps)
#   container +1  (`hot`, the fixture's `rel` block — a container, as all are)
#   sort, __ks, key vector, read-once: UNCHANGED (the fixture has no `order by`)
#
# ⚠ S3f MOVED THEM AGAIN, FOR THE SAME KIND OF REASON AND WITH THE SAME ORACLE.
# The corpus gained ONE fixture, `deem_drain_buffer_empty` — the EMPTY drain
# landing (`Buffer::<R>::new()` built and never pushed to), the degenerate case
# §1 has a rule for and the whole corpus was silent about. Its own artifact,
# counted three ways, IS the delta:
#   drain    +1   (`s`, named twice in one chain -> `drained: second use`)
#   __it_    +1   (one query, one prelude producer binding — FACT B per fixture)
#   arrange  +2   ·  index  +2   ·  hash join  +2   (the two keyed steps)
#   materialize +1 (the same rel's `-> materialize` verdict)
#   sort, __ks, key vector, __ix<k>, container, read-once: UNCHANGED (no
#     `order by`, no aggregate, no `rel` block, and the read-once proof is
#     WITHDRAWN here rather than granted — which is why `readonce` does not move)
# The falsifiability is again NOT this gate: the corpus snapshot before and
# after S3f differs by `Only in after: deem_drain_buffer_empty.gen`, every one
# of the 160 pre-existing dumps byte-identical.
# ── RE-DERIVATION AT ADR 0025 S3-desc, WITH THE ATTRIBUTION ───────────────
#
# ⚠ THIS GATE WAS ALREADY RED WHEN S3-desc OPENED, AND THE INHERITED RED WAS
# MEASURED BEFORE ANYTHING WAS RE-PINNED. With S3-desc's two new fixtures held
# OUT of the corpus, the gate reported exactly one failure: `corpus is 178
# fixtures, pin says 177`. S3 added `pass/deem_order_elision` and did not
# re-derive this census — and because this gate is `tier_full`, S3's own L2 gate
# could not see it. Every numeric total was still correct at that point, which
# is what made the attribution below possible: the pins moved for exactly two
# reasons and both are named.
#
# ⚠ AND ONE OF THEM WAS TWO ERRORS CANCELLING — the thing this file exists to
# catch, caught. `EXPECT_IT` was pinned 11; the corpus measured 12 after S3 (the
# `by_val` refuse twin drains and sorts). S3-desc then ELIDED one drain in
# `deem_batch_scan_drain` (`tail_desc` orders by the declared column descending
# and is now a backward walk), taking the measurement back to 11 — the pinned
# number, reached by a stale pin and a real change agreeing by accident. With
# the two new fixtures it is 13. Had the corpus not grown, this clause would
# have read GREEN across a stage that moved it, and the stale pin would have
# been laundered into a vouched-for one.
#
# The deltas from the 177-fixture pin, each attributed:
#   FIXTURES  177 -> 180   +1 `deem_order_elision` (S3, unpinned) +2 S3-desc
#                          (`deem_order_desc_elision`, `deem_order_desc_forward_only`)
#   IT        11  -> 13    +1 S3's `by_val`, -1 `tail_desc` elided by S3-desc,
#                          +2 the two new refuse twins (`desc_val`, `tick_desc`)
#   KS / KV   123 -> 125   the same two refuse twins, one key vector each
#   PERM      311 -> 313   the same two, one permutation each
#   DRAIN+SORT 11 -> 13    drain 8 unchanged, sort 3 -> 5: the same two
#   ELIDED    (new)  8     4 `deem_order_desc_elision` (asc + 3 desc)
#                          + 2 `deem_order_elision` (S3) + 1 `tail_desc`
#                          + 1 `tick_asc`
#
# ⚠ `elided` IS A NEW COUNTER, AND THE ABSENCE LINE IS NOW PARSED RATHER THAN
# PATTERN-MATCHED. Before this stage the "no materialization on <ground>" line
# recognised exactly one ground by its text (`already a buffer`) and dropped
# every other into the groundless `readonce` bucket — so `MG_ORDERED_SOURCE` and
# `MG_ORDERED_SOURCE_REV` read as UNWITNESSED while the corpus reached them
# eight times. The ground is now parsed off the line and matched by exact
# equality against the extracted vocabulary, the same rule the node lines use,
# so the NEXT ground for an absence is witnessed here without editing this file.
# ── RE-DERIVATION AT ADR 0025 §8 (S4-naming), WITH THE ATTRIBUTION ───────────
#
# ⚠ THIS GATE WAS ALREADY RED WHEN THIS STAGE OPENED, AND THE INHERITED RED WAS
# MEASURED AND ATTRIBUTED BEFORE ANYTHING WAS RE-PINNED — the same discipline
# S3-desc used, and the same cause: a stage added a fixture and did not
# re-derive a `tier_full` census its own L2 gate cannot see. Measured on the
# pre-change tree, the gate reported exactly four failures:
#
#   corpus is 181 fixtures, pin says 180
#   127 `__ks` sort-key vectors, pinned 125     ·  127 `key vector` lines, pinned 125
#   319 `__ix<k>` permutation vectors, pinned 313
#
# ALL FOUR ARE ONE FIXTURE — `pass/wql_group_single_pass_fold_e2e`, added by the
# S4 fold, whose own dump holds exactly 2 `__ks` and 6 `__ix<k>` (measured
# directly on the fixture, not inferred from the difference). Nothing else moved:
# drain/sort 13, arrange 598, index 598, hash-join 495, `__it_` 13, container
# 204, read-once 18, elided 8 were all green against the S3-desc pin.
#
# ⚠ AND THE NAMING CHANGE ITSELF MOVED NO NUMBER ABOVE — that is its control,
# and it is checked outside this gate: the corpus snapshot before and after is
# BYTE-IDENTICAL (165 dumps / 7,067,309 bytes, `diff -rq` empty). The group
# frame enters the plan as TRACE, so every artifact-side pin here must be
# unchanged by it, and the arrange/index identity (598 == 598) is the sharpest
# of those controls: a group table spelled `arrange` would have broken it 152
# times.
#
# THE NEW CLASS (FACT H), measured on this tree, plan side and artifact side
# agreeing per fixture and in total:
#   group frame       152   == `let mut __g_key:`  152
#   accumulator       208   == `let mut __ga_*:`   208
#   group count        13   == `let mut __g_cnt:`   13   (S4b: `avg` and nothing else)
#   representative row   7  == `let mut __g_row:`    7   (S4c: the representative class)
#                     ───                           ───
#                     380                           380
# 380 is the WHOLE of the class criterion 1 counted as unnamed on this tree
# (`__gf_*` is 0 — the finalize pass is deleted, and its 488 bindings left the
# count by being deleted rather than by being named).
# ── RE-DERIVATION AT ADR 0025 S5 (the streaming return surface, §12) ────────
#
# ONE clause moved and it is the fixture count: `pass/deem_stream_return_surface`
# (S5) takes the corpus 181 -> 182. MEASURED BEFORE RE-PINNING, the gate reported
# exactly ONE failure:
#
#   corpus is 182 fixtures, pin says 181
#
# EVERY OTHER PINNED NUMBER HELD, and that is this stage's sharpest control, not
# a convenience. S5 adds 486 `*_stream` entries to the ARTIFACT and NOTHING to
# the PLAN: drain/sort 13, arrange 598, index 598, hash-join 495, `__it_` 13,
# `__ks` 127, `__ix<k>` 319, container 204 / read-once 18 / elided 8, and all
# four group-frame families (152/208/13/7) are unchanged. An emitter change that
# had touched a materialization decision — rather than adding a door over the
# result — could not have left all fifteen of those still.
#
# ⚠ AND THE ABSENCE THAT IS DELIBERATE AND NAMED, NOT AN OVERSIGHT. §12 says the
# `buffered` form is "semantically a `Drain` at the output seam, and the plan
# records it as one". NO SUCH NODE IS INSERTED AT S5, on purpose: the node list
# is indexed PER REL (`AccessPlan.prelude_ix(ri)`) and the output seam is not a
# rel, and — the load-bearing half — at S5 the answer is CONSTANT across the
# whole corpus, because `direct` is not landed and every query's stream surface
# is buffered. A node with one value for all 486 entries carries no information
# and would move this census by 486 while saying nothing a reader could act on.
# The output-seam node belongs to the stage where the plan first has TWO answers
# to give, which is `direct`. Written here rather than left implicit, so that the
# next reader finds a decision and not a gap.
# ── RE-DERIVATION AT ADR 0025 S5-D5 (the aggregate pulls batches) ───────────
#
# THREE clauses moved, ALL THREE ARE ONE QUERY, and the query is named:
# `parity_sums` in `pass/deem_batch_scan_drain` — the corpus's only PURE-class
# aggregate (`aggr_group_frame_pure`) over a source whose chosen producer hands
# out BATCHES. S4 proved that fold single-pass at the operator and could not
# claim it, because `emit_aggregate`'s base loop was still `while __i0 <
# (src).len()`; S5-D5 routes that loop through `batch_scan_frag` and the claim
# becomes true of the artifact, so the Drain that stood in for it goes away.
#
#   DRAIN+SORT 13 -> 12    drain 8 -> 7 (this query's `__rel_m` Buffer), sort 5
#                          unchanged — the fixture's OTHER query still sorts.
#   READ-ONCE  18 -> 19    the same node, counted on the other side of the same
#                          decision: `m -> no materialization (read once,
#                          consumed where it stands)` where the trace used to
#                          print `materialize (MG_REGROUP)`.
#   IT         13 -> 12    the `let mut __it_m: …LeafWalk` + `let mut __rel_m:
#                          Buffer<(u64,u64)>` PAIR collapses to one binding —
#                          the walk IS the source now. MEASURED IN THE FIXTURE
#                          (2 -> 1), not inferred from the corpus difference.
#
# ⚠ EVERY OTHER PINNED NUMBER HELD, and that is the control that says this is
# one decision and not a shape change: arrange 598, index 598, hash-join 495,
# `__ks` 127, `__ix<k>` 319, container 204, elided 8, and all four group-frame
# families (152/208/13/7) are unchanged. The FOLD did not move — only what the
# rows arrive in. The corpus snapshot agrees per file: `diff -rq` over 166 dumps
# reports exactly ONE differing file, this fixture, −23 bytes.
#
# ⚠ AND `MG_REGROUP` IS STILL WITNESSED (count 1), which the both-directions
# partition requires. It survives on the two classes that keep their drain: an
# aggregate whose clauses name a representative source row, and — the arm S5-D5
# adds — a PURE aggregate over a producer that hands out ROWS rather than
# batches. Had the ground gone quiet, this gate would red on the debt ledger,
# and the pure-class change would have been a vocabulary deletion in disguise.
# S5-PIPELINE: 182 -> 183, `pass/deem_pipeline_chain` (§12's composition oracle).
# S6-A: 183 -> 184, `pass/deem_rowmajor_batch_source` (§2's row-major layout).
# S6-FIX (2026-08-14, the red this gate CAUGHT after the S6 commit): the
# AuditPrep phase added deem_pipeline_handle_seam (+1 fixture, +1 read-once,
# direct-run verified) and S6-A's emitter changes MOVED read-once grounds
# BETWEEN fixtures — deem_pipeline_chain lost its 2 (it no longer carries any)
# while deem_btreemap_source and deem_order_desc_elision gained; the pinned
# total 22 was walked for neither movement because this gate is tier_full and
# the phase's L2 could not see it. Per-fixture map at the fix (gate's own
# sweep, total 25): batch_scan_drain 4, btreemap_source 4, cross_domain 2,
# ctr_family_streams 2, hashmap_source 2, order_desc_elision 5,
# order_elision 3, pipeline_handle_seam 1, source_size 1, three_domain 2.
# PROCESS NOTE, recorded where it bit: the S6 commit was pushed on a chained
# command that did not check L4's rc — the gate was red AT the push. The fix
# commit follows immediately; the discipline fix is the parent's (never chain
# a commit after a gate read).
# R-A (2026-08-15, ADR 0025 — the slice arm dissolves): 185 -> 186, and the
# three numbers that move are the ONE new fixture's own content, predicted
# before the run and then measured. `pass/deem_slice_param_batch_e2e` is the
# added fixture (the other two R-A registrations —
# `pass/stream_slice_stream_seam`, `fail/slice_stream_mutate_under_scan_fail` —
# are outside this gate's `wql_*`/`deem_*` population and correctly do not move
# it). It declares FOUR `deem`s, TWO of which carry `order by`:
#   `__ks` 127 -> 129, `key vector` 127 -> 129, `__ix<k>` 319 -> 321  = +2 each,
# one per sorting query, which is what a sort emits.
# ⚠ AND NOTHING ELSE MOVED — the control that says R-A changed the SCAN and not
# the plan: arrange 598, index 598, hash-join 495, drain+sort 12, `__it_` 12,
# container 205, and all four group-frame families (152/208/13/7) are unchanged
# across the stage. The collapse replaced an indexed walk with a batch pull
# corpus-wide (-149 walks / +149 pulls, measured on two trees — see
# `docs/deem-interpreter-deletion-census.md`) and the plan did not notice,
# because a slice param has no rel-registry identity and therefore contributes
# no ground on this plane at all. That absence is the R-A residual, not a bug
# in this gate: ROUTE P ("param rels") is what would give these scans a ground
# to census, and it is deliberately not taken here.
# ── R-D (2026-08-15, ADR 0025 — the WritWalk cursor round) ──────────────────
# 186 -> 188, and the split between the two new fixtures is the whole ledger
# entry, PREDICTED before the run and then measured:
#
#   `pass/deem_batch_build_side_join` — a BatchStream producer STREAMED onto a
#     join's BUILD side, the query that did not compile before this round
#     (`build_phase_frag` spelled `Iterator::next` unconditionally). It is ONE
#     ordinary hash-join deem, so it moves exactly the numbers one ordinary
#     hash-join deem moves and nothing else:
#       fixtures 186 -> 188 (see below), outq/aoutq 605 -> 606,
#       arrange 598 -> 599, index 598 -> 599, hashjoin 495 -> 496,
#       readonce 25 -> 26, `query output` head 477 -> 478.
#     The arrange/index IDENTITY (598 == 598 -> 599 == 599) is preserved, which
#     is the S2d clause and the sharpest single check that the new pull shape
#     changed HOW the build side reads and not WHAT it builds.
#
#   `pass/wql_writ_walk_cursor` — the cursor/Vec-producer differential. It
#     matches this gate's `wql_*` glob and so moves the FIXTURE count, and it
#     moves NOTHING ELSE: it declares no `deem` at all (it calls
#     `writ_graph_edges` and `writ_walk` directly and compares rows), so it
#     contributes zero plan lines and zero emitted landings. +1 fixture, +0
#     everywhere else, and that asymmetry is the check that it is a producer
#     differential rather than a query.
#
# ⚠ AND THE WRIT GROUNDS DID NOT MOVE — `container` stays 205. That is the
# ROUND'S REFUSAL made visible on this plane: `impl GraphSource for Writ` still
# declares `rel edge = writ_graph_edges`, so all 41 writ rels still ground
# `MG_CONTAINER`. Declaring the rel over the cursor was MEASURED on a throwaway
# build (+3 materialization nodes same-population — first recorded as +5 by a
# population mix the audit caught — +17,048 corpus bytes across the six writ
# fixtures) and reverted; the numbers and the reason are in
# `stdlib/mem/core/wql/writ_graph.logos`'s REFUSAL block. A later round closing it
# must move `container` 205 -> 164 and land those 41 on a re-walk ground, NOT on
# `MG_REL_BLOCK`/`MG_SECOND_USE`.
# ── ⚠ task #85 (2026-08-21): THE TWO ARCHIVE FIXTURES JOINED THE CENSUS ──────
# This gate stopped compiling its own corpus. The facts now come off the
# compile each fixture's own ctest test already runs, WITH the `-l` archive
# flags CMake gives it — and the sweep this gate used to run never passed any,
# so `wql_mapping_cross_module_e2e` (needs `-l libwql_map_lib.a`) and
# `wql_wref_field_pkg` (needs `-l libpub_lib.a`) failed to compile (rc 4) and
# contributed NOTHING. They were pinned as such in `EXPECT_FAILED`, which is
# how this census recorded its own blind spot. `direct_door_census_gate.sh`
# named it in as many words: "compiles the two GLOB fixtures `pull_shape`
# cannot … it is right by luck".
#
# Both now compile. `wql_wref_field_pkg` emits NO user dump (measured: 0 gen
# units, 0 trace lines), so it moves nothing; every delta below is
# `wql_mapping_cross_module_e2e`'s own artifact — 7 user units, 25 trace lines.
#
# PROVED BY CONTROL, not by inspection: the facts tree was copied, and for those
# two fixtures ONLY the `gen/` units and `plan.err` were emptied and the
# recorded rc set back to 4 — which is exactly the state the old failed compile
# left. Re-run against the copy: rc 0, output BYTE-IDENTICAL to this gate at
# HEAD 1711035e. So no pin below moved for any other reason, and NO per-fixture
# identity moved at all — every FACT's plan side and artifact side moved
# together, which is the whole point of their being two.
#
# THE DELTAS, all +1 unless stated, all one fixture:
#   EXPECT_FAILED  {the two} -> {} (they compile)
#   OUTQ 609->610 · OUTR/RLND 45->46 · OUTHEAD "query output" 481->482 and
#   "rel result" 45->46 · FPACC 84->85 · ARRANGE/INDEX 599->602 (+3) ·
#   HASHJOIN 496->499 (+3) · NOMAT container 76->77 · REFUSED 492->493 ·
#   DXWHY "borrows" 18->19 · FPHEAD derived-frontier 222->223, novelty-set
#   218->219, frontier 176->177, rel-dedup-set 45->46
# UNMOVED and worth saying so: EXPECT_FIXTURES (191 either way — the population
# was never the thing that was missing), DRAIN_SORT, IT, RDB, RSB, KS, PERM,
# FRAME, CPHEAD, CPT, IWHEAD, DIRECT (10).
EXPECT_FIXTURES   = 316  # +1 (ADR 0020 ctas: +pass/deem_ctas, one deem `insert into`; first reason `slice`). PREVIOUSLY ADR 0020 §6 #[derive_rel_source]: +pass/deem_derive_rel_source (glob; the only new fixture; 3 deems over derived native relations: vip_total join+group, tag_names and loud scans). PREVIOUSLY wql join-variable fix: +pass/deem_join_where_other_side (glob; the only new fixture; 4 deems: fill_a/fill_b DML inserts, own_at/cross_at joins). PREVIOUSLY ADR 0020 §10 step 4, the ingestion gate: +pass/deem_ingest_dense (glob; the only new fixture). PREVIOUSLY ADR 0059 U3: +pass/deem_dml_unique_not_key, +pass/deem_dml_positional_not_pos (glob). PREVIOUSLY ADR 0059 R1a: +pass/wql_generic_alias_column_as_int (glob; squeue row closed). PREVIOUSLY: +pass/wql_alias_and_ordering_column_e2e (glob). PREVIOUSLY type_decl_kind: +pass/wql_imported_enum_struct_column_e2e (glob). PREVIOUSLY deem ADR 0048 R15: +pass/deem_source_count_no_order (glob; 2 aggregate queries over a hand-written Vec-returning source: 2 query outputs, 2 `already a buffer`, 2 group frames, 2 accumulators, 2 door refusals, first reason `aggregate`). PREVIOUSLY deem `()` in EL: fail/wql_tuple_empty_fail RENAMED to pass/wql_tuple_unit (glob). PREVIOUSLY ADR 0042 E3 streaming DML: +pass/deem_dml_stream_insert (the only new fixture; 3 queries: copy and copy_up direct doors over the container source, read once; copy_sl refused, first reason slice). PREVIOUSLY ADR 0020 §4.3 slice 2, the bulk insert pipe: +pass/deem_dml_bulk_insert (6 deems: 2 direct doors, dump and dump_tags; 4 refused, first reason `slice` for __dml_restock, __dml_add and __dml_tag, `borrows` for dump_names, whose rows lend the value handle; the only new fixture; leave-one-out: without it the other 301 hold every pin). PREVIOUSLY ADR 0020 §4.3 str -> str map as a source and DML target: +pass/deem_dml_str_str (6 deems, no direct door: first reason `borrows` for the 5 whose rows lend the leaf's `&str` key or the value handle, `slice` for __dml_add; the only new fixture; per-fixture A/B against a 0a2bfb1ae build: every other fixture unmoved; leave-one-out: without it the other 300 hold every pin). PREVIOUSLY ADR 0020 §4.3 str-key map (Z-set) as a source and DML target: +pass/deem_dml_str_key (9 deems, no direct door: first reason `borrows` for the 8 whose rows lend the leaf's `&str` key (__dml_drop_low, __dml_double_from, __dml_set_one, __dml_rename, __dml_copy_upto, __dml_bump_one, __dml_clear_all, dump), `slice` for __dml_add; the only new fixture; leave-one-out: without it the other 299 hold every pin of this gate). PREVIOUSLY ADR 0020 §4.3 multimap DML target: +pass/deem_dml_multimap (7 deems: 3 direct doors, __dml_untag, __dml_clear_all and dump; 4 refused, first reason `fallible` for __dml_bump, __dml_rekey and __dml_copy_low (checked `+`) and `slice` for __dml_tag; the only new fixture; leave-one-out: without it the other 298 hold every pin of this gate). PREVIOUSLY ADR 0020 §4.3: +pass/deem_multimap_source (2 deems, both direct doors; the only new fixture; leave-one-out without it holds every pin): +1. PREVIOUSLY ADR 0020 §4.3 DML slices 1b+1c: +pass/deem_dml_str_value (7 deems, the only new fixture; leave-one-out without it holds every pin): +1. PREVIOUSLY ADR 0020 §4.3 DML slice 1a, leave-one-out over the two new fixtures: +pass/deem_mut_container_param (1 deem, a `&mut` handle param read as a source); +pass/deem_dml_ordered_map (8 deems: 7 DML statements lowered to `__dml_<n>` queries + 1 dump; an insert whose query does not read its target is not handed it, so no target drain). PREVIOUSLY: +pass/deem_circuit_keyed_anti_e2e (glob; 4 deems; leave-one-out holds every other pin). PREVIOUSLY: +pass/deem_circuit_unit_source_e2e (glob; 4 deems). Every EXPECT_* it moved here moved by that fixture alone: leave-one-out, the other 292 hold the old pins. PREVIOUSLY -8: the DRed phase fixtures (wql_incr_rel_od_phase1/_phase1_adv/_phase3/_p1b_term, wql_incr_rel_cpt_mutrec_txn, wql_incr_rel_dred_mutrec_full/_product_random, deem_dred_od_rw_split) deleted with emit_scc_od_fns, ADR 0033 I5; totals re-derived at the row end. PREVIOUSLY ADR 0033 I5: +deem_circuit_rederived_refusals_e2e (3 circuit deems, the handle tier's re-derived refusals; totals re-derived at the row end). PREVIOUSLY ADR 0033 I5: +deem_circuit_f64_out_e2e (4 circuit deems with F64Data outputs; the census totals are re-derived at the row end, by the per-fixture A/B); PREVIOUSLY ADR 0033 D5 (f64 sum/avg canonical, exact int avg; A/B of the facts against a HEAD build: the corpus with only the three new fixtures' facts reproduces this run's census exactly, every other fixture unmoved): deem_circuit_fsum_e2e (5 group deems: OUTQ +9, Arrange/hash/index +1, gkey +5, gacc +6, gcnt +3, incsnap +4, qout +5, refused +5 = aggregate +5, epoch frames +13, __ep +13 / wrappers +4) + deem_agg_order_free_e2e (6 one-shot group deems, one rel: OUTQ +10, OUTR/rls/dedup/rel seam +1, Arrange/hash/index +1, gkey +6, gacc +6, gcnt +3, incsnap +4, qout +6, refused +6 = aggregate +5 + notfwd +1, epoch frames +12, __ep +12 / wrappers +4) + wql_el_avg_fsum_exact (no deem; fixtures +1); PREVIOUSLY: +deem_generic_source_rel_columns (a deem over a generic OrderedMapSource impl). PREVIOUSLY ADR 0027 S5(d2): deem_direct_stream_reads_params (2 direct deems over a Canon FSE map, residual `where` reading params) + wql_join_named_key_eq (1 join deem on a PartialEq struct key, door refused: join); leave-one-out: without them the other 292 hold every pin: +2; ADR 0033 I9: deem_circuit_explain_e2e (6 deems, 5 recursive SCCs, one a min; its own facts: OUTQ +6, OUTR +1, FPACC +7, Arrange/index +27, hash +9, query output +6, refused +6 all fallible, derived frontier +19, frontier +15, novelty lattice / roster +1, novelty set +18, over-deletion +4, rel dedup +1); ADR 0033 I7 lattice: deem_circuit_lattice_e2e + deem_circuit_lattice_negcycle (4 lattice deems, leave-one-out: without them only RCRUN moves) +2; ADR 0033 I6: deem_circuit_recompute_e2e (3 deems, its own facts) +1; ADR 0033 I4: deem_circuit_rec_e2e (glob) +1. Split by measurement: the nine recursive fixtures ported to step, re-emitted at their pre-port version into a facts copy, reproduce every pin of this gate; without deem_circuit_rec_e2e the rest is the ports'. The ports move only their one-shot queries' plans (OUTQ +2, FPACC +2, Arrange/index +10, hash join +2, refused +2 notfwd, fixpoint frontier/novelty +6/+8, over-deletion +2); deem_circuit_rec_e2e (10 deems, each called one-shot; the handle tier still emits for the two it admits, r2's count and r9's sum over the recursive rel: epoch wrappers +2, __ep +12, __cp +12 and their working sets) the rest; ADR 0033 I3 min/max: deem_circuit_minmax_e2e (6 group deems: OUTQ +10 = query output +6, isnap output +4, frame +6/+10, Arrange/hash/index/perm +1 (m4's join), refused/aggregate +6, apply group frame +15, multiplicity +5, stored side +10, __ap +30, _apply +4 (m1 m2 m4 m6)); per-fixture plan tally: deem_incr_join_e2e, wql_incr_retract_two_ways (ported to step, handles still emitted) and matrix q_min move none: ADR 0033 I2 S6: deem_circuit_str_e2e (14 deems: str keys and outputs owned, rows rebuilt from refs: OUTQ +14, Arrange/hash/index +4, frame +4/+5, OUTHEAD +13, distinct carrier +1, refused +14 = aggregate +4, borrows +2, distinct +1, join +7; dumps +1, nb/slicestream +18, circuit-delta +60, walks +32 = internal +24, field +8) + the S6 ports by leave-one-out (wql_agg_wide_int_arg_e2e, wql_group_tuple_key_e2e, wql_incr_retract_footprint_identity, deem_local_item_e2e on step; footprint's namq moved to deem_circuit_row_noeq_fail, not in the corpus: OUTQ -2, OUTHEAD -1, frame/acc -1, isnap output -1, refused/aggregate -1, apply group frame -3, stored side -2, __ap -5, _apply -1, nb/slicestream -1; step's RetractAbsent walk of each d.<src> and the ported circuits: circuit-delta +107, walks +8 = internal +9, param -1): +1; ADR 0033 I2 traversal steps: deem_circuit_trav_e2e (8 traversal deems: linear, anti and outer Trav nodes; Trav flat-maps the input delta, so circuit-delta .next() grows with it) + matrix q_trav/q_atrav/q_otrav (3 refused shapes; leave-one-out: without the fixture only the three queries' own lines move: OUTQ +3, OUTHEAD +3, REFUSED +3, join +3, nb/slicestream +3, walks_field +3): +1; ADR 0030 R0 M7 merged from main: deem_class_source_fn_type_arg (glob; an uncalled class plan): +1; ADR 0033 I2 outer joins: deem_circuit_outer_e2e (6 left-join deems; Outer reads the Probe and Anti delta Z-sets, so circuit-delta .next() grows with it) + matrix q_full/q_lrel (2 refused shapes; leave-one-out: without the fixture only q_full/q_lrel's own lines move: OUTQ +2, OUTR +1, ARRANGE/HASHJOIN/INDEX +2, REFUSED +2, join +2, rel dedup +1, walks_fixpoint +1, walks_param +2): +1; ADR 0033 I2 S5c deem_circuit_usum_e2e (3 unsigned-sum group deems; leave-one-out: without it the other 281 hold every pin): +1; ADR 0033 I2 S5b envelope: deem_circuit_env_e2e (6 envelope deems) + matrix q_lim/q_dord (leave-one-out: without the fixture only q_lim/q_dord's own lines move): +1; ADR 0033 I2 S5 deem_circuit_group_e2e (6 group deems; leave-one-out: without it the other 279 hold every pin): +1; ADR 0033 I2 S4 rels deem_circuit_rel_e2e (6 deems over non-recursive rels; leave-one-out: without it the other 278 hold every pin): +1; ADR 0033 I2 S4 deem_circuit_set_e2e (6 deems: 3 anti-joins, 3 distinct; leave-one-out: without it the other 277 hold every pin): +1; ADR 0033 I2 S3 deem_circuit_join_e2e (4 join deems; leave-one-out: without it the other 276 hold every pin): +1; ADR 0033 I2 deem_circuit_matrix + deem_circuit_linear_e2e (leave-one-out: the other 274 hold every pin): +2; wql_join_tree_key_e2e (the first JS_TREE fixture): +1; deem_pow_e2e (pow builtin, 4 deems; leave-one-out: no other fixture moves): +1; deem_to_number_e2e (to_number + shift fallibility, 9 queries/rels; leave-one-out: no other fixture moves): +1; sort elision under any pinned nest + Option order keys (no other fixture's facts carry an elided sort): deem_order_option_e2e (order by an Option key): +1; deem_full_join_stream_e2e (the MG_FULL_PASS drain; leave-one-out: without it only the new ground's witness goes missing): +1; deem_bitwise_e2e (7 queries; the shift's checked amount makes one door fallible; leave-one-out: the other fixtures hold every pin): +1; deem_str_functors_e2e (3 queries; leave-one-out: the other fixtures hold every pin): +1; wql_domain_layer_blob_str_plus_e2e (fail -> pass): +1; wql_join_literal_key_e2e + deem_merge_join_memoria_e2e (e)(f) (leave-one-out: without the new fixture the rest is mj3/mjh; the other 264 hold every pin): +1; deem_str_concat_e2e + deem_merge_join_memoria_e2e (leave-one-out: the other 263 hold every pin): +2; deem_minmax_builtin_e2e (6 queries; leave-one-out: the other 262 hold every pin): +1; subsume: deem_subsume_e2e + deem_subsume_rec_e2e (leave-one-out: the other 260 hold every pin): +2; eqrel: deem_eqrel_e2e (5 deems) + wql_rel_fact_e2e (e) (leave-one-out: the other 258 hold every pin): +1; ADR 0026 F9 deem_merge_join_e2e (12 queries; leave-one-out: the other 258 hold every pin): +1; ADR 0026 F6 deem_btreemap_order_e2e (7 queries; leave-one-out: the other 257 hold every pin but deem_btreemap_source's 4 queries, now streamed off BTreeRows): +1; deem_full_join_group_e2e + wql_incr_eligibility_matrix::no_join_outer (each re-derived leave-one-out; the other 255 hold every pin): +1; deem_rel_full_join_e2e (+1 fixture; the other 255 hold every pin): +1; deem_rel_left_join_e2e (+1 fixture; the other 254 hold every pin): +1; wql_group_many_keys_e2e (+1 fixture; the other 253 hold every pin): +1; wql_pred_forms_e2e (+1 fixture; the other 252 hold every pin): +1; deem_local_item_e2e (+1 fixture; the other 251 hold every pin): +1; +6, merge of origin/deem: deem_full_join_e2e, deem_left_join_e2e, deem_rel_generic_col_e2e, wql_column_option_group_e2e, wql_rel_group_in_cycle_e2e, wql_rel_lattice_mutual_e2e joined the glob half. PREVIOUSLY 245: #348/#322c (+2 fixtures: deem_source_size_asked_once joined/scanned, deem_source_option_col_e2e all/per_note/same_note — 5 queries over hand-written sources, 2 joins, 1 group; every other fixture's gen + trace byte-identical): +2; #322 + ADR 0026 F1/F8 (+4 fixtures: deem_source_wide_e2e at3/from2/per_who/cities/big, deem_source_unique_e2e owed, deem_source_unique_violated_abort owed, deem_conj_pushdown_e2e range_ok/ok_at/both/none — 11 queries over hand-written sources; deem_cross_domain_join + deem_three_domain_join: the HashMap side now a unique index, one bucket loop each gone; every other fixture's gen + trace byte-identical): +4; stratified aggregate rels (+1 fixture wql_rel_group_e2e: per_region, top, per_year — five one-shot rels, four grouping bodies (one joined, one tuple-keyed beside a plain body), order by; every other fixture's gen + trace byte-identical): +1; tuple index key.N (+1 fixture wql_tuple_index_e2e: q — one grouped query, sum, having, order by; every other fixture's gen + trace byte-identical): +1; multi-key recursive aggregates (+1 fixture wql_rel_lattice_multikey_e2e: dist — one recursive lattice rel keyed by (node, mode), one hash-joined step, order by; every other fixture's gen + trace byte-identical): +1; tuple group keys (+1 fixture wql_group_tuple_key_e2e: by_ry — grouped, having, order by; keys — grouped, an incremental handle with retraction; every other fixture's gen + trace byte-identical): +1; lattice over str / Ord + Copy (+1 fixture wql_rel_lattice_ord_e2e: least_tag, top_lvl — two recursive lattice rels, one hash-joined step each, order by; every other fixture's gen + trace byte-identical): +1; recursive min/max over any integer/bool (+1 fixture wql_rel_lattice_u64_e2e: dist — one recursive lattice rel, one hash-joined step, order by; every other fixture's gen + trace byte-identical): +1; #737 (+1 fixture wql_whole_row_select_e2e: far, first_far, adults; every other fixture's gen + trace byte-identical): +1; ADR 0031 R4.5a (+1 fixture wql_const_typed_e2e: q, capped — two filtered scans; every other fixture's gen + trace byte-identical): +1; ADR 0031 R4.4 (+1 fixture wql_wide_lit_e2e: tops, high, seeded; every other fixture's gen + trace byte-identical): +1; ADR 0031 R4.1 (+4 fixtures wql_rel_col_{u64,u128,user_type,literal_type}_e2e; every other fixture's gen + trace byte-identical): +4; wql_rel_scc_hoist_e2e (ADR 0031 R7.2: one query; one recursive SCC with one hash-joined step over a slice param): +1: +1; wql_empty_axis_e2e (3 constant-empty queries: scan, join, aggregate; ADR 0031 R6.4): +1; wql_core_shapes (ADR 0031 R0: 8 deems, one per surface shape): +1; wql_ctr_point_parity (one point-probe query, one direct door; #362): +1; wql_ctr_col_hoist + wql_mapping_wide_e2e (#341); control: without them every pin holds: +2; wql_known_names_e2e (one query): +1; wql_rel_sips_edge_e2e (4 queries, demand through a traversal; control: without it every pin holds): +1; wql_params_wide_e2e (one query, 70 parameters): +1; wql_chain_wide_e2e + wql_agg_wide_e2e + wql_ty_dict_wide_e2e (8 queries; control: without them every pin holds): +3; wql_step_many_terms_e2e (two joins, an 18-term on): +1; MST (magic sets by SIPS): +1 — recursive rels read bound are adorned copies `R__b<cols>` with their own magic rels, originals dead, non-recursive rels read whole; +1 fixture wql_rel_sips_e2e; rel sets: +1 wql_rel_many_e2e (one query, 70 rels); rel cap 16: +1 wql_rel_wide_e2e (2 queries, 12 and 10 rels); live rels: +1 wql_rel_dead_e2e (two queries, five rels); wql_order_pred_base_e2e: +1 (two queries: a step `on` reading one side only, `order by`); wql_loop_join_order_e2e: +1 (three queries: a loop join under `order by`, asc/desc/limit); wql_order_undecided_step_e2e: +1 (one query: two keyed joins and a traversal, `order by`); wql_incr_epoch_atomic_e2e: +1 (one grouped query `tot`, count/sum/avg, insert-only); E9e propagation: +1 wql_rel_demand_chain_e2e (3 queries); +1 #347 NDV consumer: wql_join_ndv_order_e2e (2 queries over 3 native sources, 4 nests each); merge of origin/main (#726): +1 deem_source_distinct (one filter query over a hand-written source, as main attributed it); E9b demand: wql_rel_demand_e2e (+1 fixture, 6 queries: parameter and literal bindings, a naive twin, a declined right-linear rel, a mapping consumer and its twin); E9a facts: wql_rel_fact_e2e (+1 fixture, 4 queries: an inline table, a param-seeded recursion, a fact entry, facts mixed with a scan); #353: wql_str_lit_escape_e2e (+1 fixture, 6 queries: five `where` literals with escapes, one projected literal); E8 #349: wql_gpath_magic_e2e (+1 fixture, 8 queries: three `**` shapes, their hand-written-closure twins, and two size probes over the injected `__reach_g` / `__mreach_g`);  E4.5: wql_udf_wide_ret_e2e (+1 fixture, 2 queries: a u64 projection, an `order by` a u64 UDF key);  E4.4: wql_comprehension_typed_e2e (1 query, sel_prelude) + wql_uda_narrow_ret_e2e (1 query: group, accumulator, order by);  wql_named_key_loop_e2e (+1 fixture, 1 query: a loop join on a PartialEq-only struct key);  wql_lit_suffix_e2e (+1 fixture, 3 queries: one checked integer, two float);  wql_arith_128_tower_e2e (+1 fixture, 5 queries: four 128-bit arithmetic, one `order by` a u128);  wql_named_key_e2e (+1 fixture: a hash join, a group by and a distinct keyed by a user struct);  V2-M1 (ADR 0025 §12): 190 -> 191, +1
                         # `deem_direct_fallible_buffered` — the fixture that
                         # witnesses the CHECKED-ARITHMETIC refusal clause. It is
                         # a container walk whose `select` does arithmetic, so it
                         # is one more unbounded container scan and moves the SAME
                         # four pins its direct sibling did (OUTQ, the artifact
                         # landing, the `query output` head, the read-once
                         # ground) — plus one on EXPECT_REFUSED and on
                         # EXPECT_DXWHY["fallible"], and ZERO on EXPECT_DIRECT,
                         # which is the whole point of it.
                         # S5-direct (ADR 0025 §12): +1 `deem_direct_stream_pull`,
                         # the fixture that pins the direct door's MULTI-PACKET
                         # pull against the container cursor. Its single
                         # `pub deem scan_all` is one more unbounded container
                         # scan, which is the +1 on EXPECT_OUTQ, on the artifact
                         # landing beside it, on the `query output` head and on
                         # the read-once ground — four pins, one query, and the
                         # four are re-derived together below.
                         # D7 (#62): +1 `deem_emitted_struct_field_layout` — the
                         # metaprog round-order fixture declares `pub deem
                         # scan_all` over its own Bed container, so it joins the
                         # deem_* glob with exactly one query. Every +1 below is
                         # that one query's contribution, verified by re-running
                         # the gate with the fixture excluded (188-tree numbers).
# The two fixtures that cannot compile ALONE: each `use`s a companion package the
# suite supplies through a lib path (LOCAL_PUBLIB_USERS / LOCAL_WQLMAP_USERS in
# CMakeLists.txt). Named, so that a THIRD compile failure — or one of these two
# starting to compile, which would mean the pin is stale — is red.
EXPECT_FAILED     = set()   # task #85: both now compile with their archives
EXPECT_DRAIN_SORT = 25  # +2. join-side access path + self-join fix: pass/deem_join_where_other_side +2 deems (self_at, self_at_y: `a` read twice, so materialized + drained, arranged, hash-joined, never narrowed); a control with plan_narrow_sides off moved only cross_at's `b` plan line in the glob corpus. PREVIOUSLY sort elision under any pinned nest + Option order keys (no other fixture's facts carry an elided sort): deem_merge_join_e2e mj_anti_sorted/hj_left_sorted/hj_full_sorted (leave-one-out): +2; deem_full_join_stream_e2e (the MG_FULL_PASS drain; leave-one-out: without it only the new ground's witness goes missing): +1; ADR 0026 F9 deem_merge_join_e2e (12 queries; leave-one-out: the other 258 hold every pin): +6; ADR 0026 F6 deem_btreemap_order_e2e (7 queries; leave-one-out: the other 257 hold every pin but deem_btreemap_source's 4 queries, now streamed off BTreeRows): +2; drain 7 + sort 7, corpus-wide  (S2h: drain 4 -> 7; S3f: 7 -> 8; S3-desc: sort 3 -> 5; S5-D5: drain 8 -> 7, see RE-DERIVATION above)
EXPECT_IT         = 25  # +2. join-side access path + self-join fix: pass/deem_join_where_other_side +2 deems (self_at, self_at_y: `a` read twice, so materialized + drained, arranged, hash-joined, never narrowed); a control with plan_narrow_sides off moved only cross_at's `b` plan line in the glob corpus. PREVIOUSLY sort elision under any pinned nest + Option order keys (no other fixture's facts carry an elided sort): deem_merge_join_e2e mj_anti_sorted/hj_left_sorted/hj_full_sorted (leave-one-out): +2; deem_full_join_stream_e2e (the MG_FULL_PASS drain; leave-one-out: without it only the new ground's witness goes missing): +1; ADR 0026 F9 deem_merge_join_e2e (12 queries; leave-one-out: the other 258 hold every pin): +6; ADR 0026 F6 deem_btreemap_order_e2e (7 queries; leave-one-out: the other 257 hold every pin but deem_btreemap_source's 4 queries, now streamed off BTreeRows): +2; `let mut __it_…` prelude bindings in the artifacts  (S5-D5: 13 -> 12)
# ── ADR 0025 R-F — THE LANDING SIDE, SPLIT BY NODE (FACT N) ─────────────────
# `EXPECT_DRAIN_SORT` pins the two heads as a SUM because before R-F that was
# the only thing measurable: both landed in `__rel_<r>`, indistinguishable in
# the artifact from the three `Vec` arms that use the same name. The rename
# makes the split measurable, so it is pinned — a re-routing between `drain` and
# `sort` that kept the sum at 12 is red here and was invisible before.
# Measured on the R-F tree: 7 + 5 == 12 == EXPECT_IT, no fixture mixing.
EXPECT_RDB        = 14  # +2. join-side access path + self-join fix: pass/deem_join_where_other_side +2 deems (self_at, self_at_y: `a` read twice, so materialized + drained, arranged, hash-joined, never narrowed); a control with plan_narrow_sides off moved only cross_at's `b` plan line in the glob corpus. PREVIOUSLY deem_full_join_stream_e2e (the MG_FULL_PASS drain; leave-one-out: without it only the new ground's witness goes missing): +1; ADR 0026 F9 deem_merge_join_e2e (12 queries; leave-one-out: the other 258 hold every pin): +4; `let mut __rdb_<r>: Buffer<…>` — the Drain node's landing
EXPECT_RSB        = 11     # 2026-10-14 sort elision under any pinned nest + Option order keys (no other fixture's facts carry an elided sort): deem_merge_join_e2e mj_anti_sorted/hj_left_sorted/hj_full_sorted (leave-one-out): +2; 2026-10-13 ADR 0026 F9 deem_merge_join_e2e (12 queries; leave-one-out: the other 258 hold every pin): +2; 2026-10-12 ADR 0026 F6 deem_btreemap_order_e2e (7 queries; leave-one-out: the other 257 hold every pin but deem_btreemap_source's 4 queries, now streamed off BTreeRows): +2; `let mut __rsb_<r>: Buffer<…>` — the Sort node's landing
EXPECT_ARRANGE    = 1046  # +1: vip_total's s_custs, now a `str` key (#[derive_rel_source] borrows a String column: `c.name` was a String, unhashed). PREVIOUSLY +1: keyed's `on k.value == p.at` (#[derive_rel_source] on a generic struct: pass/deem_derive_rel_source +2 deems (big, keyed)). PREVIOUSLY +2. join-side access path + self-join fix: pass/deem_join_where_other_side +2 deems (self_at, self_at_y: `a` read twice, so materialized + drained, arranged, hash-joined, never narrowed); a control with plan_narrow_sides off moved only cross_at's `b` plan line in the glob corpus. PREVIOUSLY +2. wql join-variable fix: +pass/deem_join_where_other_side (glob; the only new fixture; 4 deems: fill_a/fill_b DML inserts, own_at/cross_at joins): each join arranges its build side b. PREVIOUSLY ADR 0059 R1a: +8: +1 claim 7 `qc` of pass/wql_join_order_key_fidelity_e2e (a `char` key: one refused join, first reason join); +6 the alias keys now admitted (claim 6 `qn` of wql_join_order_key_fidelity_e2e, claim 5 of wql_key_spelling_e2e carry every nest) (leave-one-out over a facts copy: without qc, and without the alias fixture, each moves only its own lines). PREVIOUSLY deem_circuit_keyed_anti_e2e (4 deems; leave-one-out holds this pin). PREVIOUSLY ADR 0033 I5 (the compiled tier deleted; A/B per fixture against a 03172d191 build, whose own gate holds every old pin once deem_circuit_f64_out_e2e — added there unpinned — is left out): untouched fixtures only LOSE lines, all of the deleted tier (handle epoch/apply/retract fns, the DRed od/incr SCC driver copies), plus 11 circuit translated->gap (c28914f24's representative-row gap); split as untouched / 8 deleted DRed fixtures / 13 ports / new deem_circuit_rederived_refusals_e2e / f64_out: arrange -184/-50/-54/+4/0; PREVIOUSLY ADR 0033 D5 (f64 sum/avg canonical, exact int avg; A/B of the facts against a HEAD build: the corpus with only the three new fixtures' facts reproduces this run's census exactly, every other fixture unmoved): deem_circuit_fsum_e2e (5 group deems: OUTQ +9, Arrange/hash/index +1, gkey +5, gacc +6, gcnt +3, incsnap +4, qout +5, refused +5 = aggregate +5, epoch frames +13, __ep +13 / wrappers +4) + deem_agg_order_free_e2e (6 one-shot group deems, one rel: OUTQ +10, OUTR/rls/dedup/rel seam +1, Arrange/hash/index +1, gkey +6, gacc +6, gcnt +3, incsnap +4, qout +6, refused +6 = aggregate +5 + notfwd +1, epoch frames +12, __ep +12 / wrappers +4) + wql_el_avg_fsum_exact (no deem; fixtures +1); PREVIOUSLY ADR 0033 I9: deem_circuit_explain_e2e (6 deems, 5 recursive SCCs, one a min; its own facts: OUTQ +6, OUTR +1, FPACC +7, Arrange/index +27, hash +9, query output +6, refused +6 all fallible, derived frontier +19, frontier +15, novelty lattice / roster +1, novelty set +18, over-deletion +4, rel dedup +1); ADR 0033 I7 lattice: deem_circuit_lattice_e2e + deem_circuit_lattice_negcycle (4 lattice deems, leave-one-out: without them only RCRUN moves) +4: the recursive join over e, one per deem; ADR 0033 I6: deem_circuit_recompute_e2e (3 deems, its own facts) +6: p1 recursive join + the dominance pass both sides, p2 recursive join, p3 recursive + entry join; ADR 0033 I4: deem_circuit_rec_e2e +60, ports +10; ADR 0033 I3 min/max: deem_circuit_minmax_e2e (6 group deems: OUTQ +10 = query output +6, isnap output +4, frame +6/+10, Arrange/hash/index/perm +1 (m4's join), refused/aggregate +6, apply group frame +15, multiplicity +5, stored side +10, __ap +30, _apply +4 (m1 m2 m4 m6)); per-fixture plan tally: deem_incr_join_e2e, wql_incr_retract_two_ways (ported to step, handles still emitted) and matrix q_min move none: ADR 0033 I2 S6: deem_circuit_str_e2e (14 deems: str keys and outputs owned, rows rebuilt from refs: OUTQ +14, Arrange/hash/index +4, frame +4/+5, OUTHEAD +13, distinct carrier +1, refused +14 = aggregate +4, borrows +2, distinct +1, join +7; dumps +1, nb/slicestream +18, circuit-delta +60, walks +32 = internal +24, field +8) + the S6 ports by leave-one-out (wql_agg_wide_int_arg_e2e, wql_group_tuple_key_e2e, wql_incr_retract_footprint_identity, deem_local_item_e2e on step; footprint's namq moved to deem_circuit_row_noeq_fail, not in the corpus: OUTQ -2, OUTHEAD -1, frame/acc -1, isnap output -1, refused/aggregate -1, apply group frame -3, stored side -2, __ap -5, _apply -1, nb/slicestream -1; step's RetractAbsent walk of each d.<src> and the ported circuits: circuit-delta +107, walks +8 = internal +9, param -1): +4; ADR 0033 I2 traversal steps: deem_circuit_trav_e2e (8 traversal deems: linear, anti and outer Trav nodes; Trav flat-maps the input delta, so circuit-delta .next() grows with it) + matrix q_trav/q_atrav/q_otrav (3 refused shapes; leave-one-out: without the fixture only the three queries' own lines move: OUTQ +3, OUTHEAD +3, REFUSED +3, join +3, nb/slicestream +3, walks_field +3): +1; ADR 0033 I2 outer joins: deem_circuit_outer_e2e (6 left-join deems; Outer reads the Probe and Anti delta Z-sets, so circuit-delta .next() grows with it) + matrix q_full/q_lrel (2 refused shapes; leave-one-out: without the fixture only q_full/q_lrel's own lines move: OUTQ +2, OUTR +1, ARRANGE/HASHJOIN/INDEX +2, REFUSED +2, join +2, rel dedup +1, walks_fixpoint +1, walks_param +2): +10; ADR 0033 I2 S5b envelope: deem_circuit_env_e2e (6 envelope deems) + matrix q_lim/q_dord (leave-one-out: without the fixture only q_lim/q_dord's own lines move): +2; ADR 0033 I2 S5 deem_circuit_group_e2e (6 group deems; leave-one-out: without it the other 279 hold every pin): +1; ADR 0033 I2 S4 rels deem_circuit_rel_e2e (6 deems over non-recursive rels; leave-one-out: without it the other 278 hold every pin): +3; ADR 0033 I2 S4 deem_circuit_set_e2e (6 deems: 3 anti-joins, 3 distinct; leave-one-out: without it the other 277 hold every pin): +4; ADR 0033 I2 S3 deem_circuit_join_e2e (4 join deems; leave-one-out: without it the other 276 hold every pin): +5; ADR 0033 I2 deem_circuit_matrix + deem_circuit_linear_e2e (leave-one-out: the other 274 hold every pin); wql_join_tree_key_e2e (the first fixture to reach JS_TREE: a key that orders but does not hash; one join, one output): +1; deem_pow_e2e (pow builtin, 4 deems; leave-one-out: no other fixture moves): +2; deem_to_number_e2e (to_number + shift fallibility, 9 queries/rels; leave-one-out: no other fixture moves): +2; sort elision under any pinned nest + Option order keys (no other fixture's facts carry an elided sort): deem_merge_join_e2e mj_anti_sorted/hj_left_sorted/hj_full_sorted (leave-one-out): +2, deem_order_option_e2e (order by an Option key): +4; merge under order by (deem_merge_join_e2e mj_sorted/mj_order, deem_merge_join_memoria_e2e (g); no other fixture's facts carry a merge or an elided join sort): -2; deem_full_join_stream_e2e (the MG_FULL_PASS drain; leave-one-out: without it only the new ground's witness goes missing): +1; wql_join_literal_key_e2e + deem_merge_join_memoria_e2e (e)(f) (leave-one-out: without the new fixture the rest is mj3/mjh; the other 264 hold every pin): +4; deem_str_concat_e2e + deem_merge_join_memoria_e2e (leave-one-out: the other 263 hold every pin): +2; subsume: deem_subsume_e2e + deem_subsume_rec_e2e (leave-one-out: the other 260 hold every pin): +14; eqrel: deem_eqrel_e2e (5 deems) + wql_rel_fact_e2e (e) (leave-one-out: the other 258 hold every pin): +83; ADR 0026 F9 deem_merge_join_e2e (12 queries; leave-one-out: the other 258 hold every pin): +3; deem_full_join_group_e2e + wql_incr_eligibility_matrix::no_join_outer (each re-derived leave-one-out; the other 255 hold every pin): +6; deem_rel_full_join_e2e (+1 fixture; the other 255 hold every pin): +2; deem_rel_left_join_e2e (+1 fixture; the other 254 hold every pin): +4; deem_local_item_e2e (+1 fixture; the other 251 hold every pin): +5; outer join + recursive-SCC aggregates + #744 (+6 fixtures, leave-one-out; the other 245 hold every pin): full_join +2, left_join +6, rel_generic_col +1, rel_group_in_cycle +5, rel_lattice_mutual +2: +16; #348/#322c (+2 fixtures: deem_source_size_asked_once joined/scanned, deem_source_option_col_e2e all/per_note/same_note — 5 queries over hand-written sources, 2 joins, 1 group; every other fixture's gen + trace byte-identical): +4; #322 + ADR 0026 F1/F8 (+4 fixtures: deem_source_wide_e2e at3/from2/per_who/cities/big, deem_source_unique_e2e owed, deem_source_unique_violated_abort owed, deem_conj_pushdown_e2e range_ok/ok_at/both/none — 11 queries over hand-written sources; deem_cross_domain_join + deem_three_domain_join: the HashMap side now a unique index, one bucket loop each gone; every other fixture's gen + trace byte-identical): +6; stratified aggregate rels (+1 fixture wql_rel_group_e2e: per_region, top, per_year — five one-shot rels, four grouping bodies (one joined, one tuple-keyed beside a plain body), order by; every other fixture's gen + trace byte-identical): +1; multi-key recursive aggregates (+1 fixture wql_rel_lattice_multikey_e2e: dist — one recursive lattice rel keyed by (node, mode), one hash-joined step, order by; every other fixture's gen + trace byte-identical): +1; lattice over str / Ord + Copy (+1 fixture wql_rel_lattice_ord_e2e: least_tag, top_lvl — two recursive lattice rels, one hash-joined step each, order by; every other fixture's gen + trace byte-identical): +2; recursive min/max over any integer/bool (+1 fixture wql_rel_lattice_u64_e2e: dist — one recursive lattice rel, one hash-joined step, order by; every other fixture's gen + trace byte-identical): +1; ADR 0031 R4.1 (+4 fixtures wql_rel_col_{u64,u128,user_type,literal_type}_e2e; every other fixture's gen + trace byte-identical): +8; wql_rel_scc_hoist_e2e (ADR 0031 R7.2: one query; one recursive SCC with one hash-joined step over a slice param): +1: +1; wql_core_shapes (ADR 0031 R0: 8 deems, one per surface shape): +7; wql_ctr_col_hoist + wql_mapping_wide_e2e (#341); control: without them every pin holds: +8; wql_rel_sips_edge_e2e (4 queries, demand through a traversal; control: without it every pin holds): +19; wql_chain_wide_e2e + wql_agg_wide_e2e + wql_ty_dict_wide_e2e (8 queries; control: without them every pin holds): +38; wql_step_many_terms_e2e (two joins, an 18-term on): +2; MST (magic sets by SIPS): +166 — recursive rels read bound are adorned copies `R__b<cols>` with their own magic rels, originals dead, non-recursive rels read whole; +1 fixture wql_rel_sips_e2e; rel cap 16: +11 wql_rel_wide_e2e (2 queries, 12 and 10 rels); wql_order_pred_base_e2e: +1 (two queries: a step `on` reading one side only, `order by`); wql_order_undecided_step_e2e: +2 (one query: two keyed joins and a traversal, `order by`); E9e propagation: +13 wql_rel_demand_chain_e2e (3 queries), +6 one program each in wql_mapping_generic_e2e and wql_ontology_showcase_e2e that propagation now reaches; E9d join-key seeds: +3 wql_rel_demand_e2e reach_starts (one query), +3 any_engines_full (wql_gpath_magic_e2e) and one deem_mat_ground_witness query, whose first join reads a user rel; +16 #347 NDV consumer: wql_join_ndv_order_e2e (2 queries over 3 native sources, 4 nests each); E9c (recursive magic rule, MS_FALLIBLE): +18 wql_rel_demand_e2e +4 queries (reach_rl_all, anc, reach_wide, div_guard); existing programs unchanged (measured against LOGOS_DEEM_NO_DEMAND=moving); E9b demand: +21 wql_rel_demand_e2e, -3 the 8 existing programs the rewrite now touches (the four recursive ones lose their internal DRed helpers' joins); E9a facts: +1 wql_rel_fact_e2e (reach_from's recursive join); #353: +6 wql_str_lit_escape_e2e (one `g *` hash join per query), +5 wql_mapping_rules_escape_e2e s_bs (the fused `backslash`/`pg` bodies and reach step); E8 #349: +33 wql_gpath_magic_e2e, +2 the `.db **` seed bodies of wql_gpath_e2e (one hash join each); wql_named_key_e2e (+1 fixture: a hash join, a group by and a distinct keyed by a user struct); Arrange nodes (R-D: +1) — S2d: == EXPECT_INDEX, exactly
EXPECT_CV         = 2     # ADR 0025 criteria L8 (2026-10-11): comprehension landings `let mut __cv: Vec<…>` (`codegen::emit_comprehension`), wql_comprehension_e2e + wql_comprehension_typed_e2e
EXPECT_BFILT      = 43  # +1. join-side access path + self-join fix: pass/deem_join_where_other_side +2 deems (self_at, self_at_y: `a` read twice, so materialized + drained, arranged, hash-joined, never narrowed); a control with plan_narrow_sides off moved only cross_at's `b` plan line in the glob corpus. PREVIOUSLY +1. wql join-variable fix: +pass/deem_join_where_other_side (glob; the only new fixture; 4 deems: fill_a/fill_b DML inserts, own_at/cross_at joins): own_at's `x.key == k` on the driving row (cross_at's `y.key == k` reads the build side, so it is not one). PREVIOUSLY ADR 0033 I2 S4 deem_circuit_set_e2e (6 deems: 3 anti-joins, 3 distinct; leave-one-out: without it the other 277 hold every pin): +1; ADR 0033 I2 S3 deem_circuit_join_e2e (4 join deems; leave-one-out: without it the other 276 hold every pin): +1; deem_str_concat_e2e + deem_merge_join_memoria_e2e (leave-one-out: the other 263 hold every pin): +1; ADR 0026 F9 deem_merge_join_e2e (12 queries; leave-one-out: the other 258 hold every pin): +1; ADR 0026 F7 (16 fixtures): `[plan] <src> -> base filter on <var>` — a base-only `where` conjunct decided before the probes; 0 means the hoist is gone
EXPECT_HASHJOIN   = 971  # +1: vip_total's `hash join on str` (#[derive_rel_source] borrows a String column). PREVIOUSLY +1: keyed's join (#[derive_rel_source] on a generic struct: pass/deem_derive_rel_source +2 deems (big, keyed)). PREVIOUSLY +2. join-side access path + self-join fix: pass/deem_join_where_other_side +2 deems (self_at, self_at_y: `a` read twice, so materialized + drained, arranged, hash-joined, never narrowed); a control with plan_narrow_sides off moved only cross_at's `b` plan line in the glob corpus. PREVIOUSLY +2. wql join-variable fix: +pass/deem_join_where_other_side (glob; the only new fixture; 4 deems: fill_a/fill_b DML inserts, own_at/cross_at joins): both joins hash on i64. PREVIOUSLY ADR 0059 R1a: +1: claim 7 `qc` of pass/wql_join_order_key_fidelity_e2e (a `char` key: one refused join, first reason join) (leave-one-out over a facts copy: without qc, and without the alias fixture, each moves only its own lines). PREVIOUSLY deem_circuit_keyed_anti_e2e (4 deems; leave-one-out holds this pin). PREVIOUSLY ADR 0033 I5 (the compiled tier deleted; A/B per fixture against a 03172d191 build, whose own gate holds every old pin once deem_circuit_f64_out_e2e — added there unpinned — is left out): untouched fixtures only LOSE lines, all of the deleted tier (handle epoch/apply/retract fns, the DRed od/incr SCC driver copies), plus 11 circuit translated->gap (c28914f24's representative-row gap); split as untouched / 8 deleted DRed fixtures / 13 ports / new deem_circuit_rederived_refusals_e2e / f64_out: hash join 0/-10/0/+4/0; PREVIOUSLY ADR 0033 D5 (f64 sum/avg canonical, exact int avg; A/B of the facts against a HEAD build: the corpus with only the three new fixtures' facts reproduces this run's census exactly, every other fixture unmoved): deem_circuit_fsum_e2e (5 group deems: OUTQ +9, Arrange/hash/index +1, gkey +5, gacc +6, gcnt +3, incsnap +4, qout +5, refused +5 = aggregate +5, epoch frames +13, __ep +13 / wrappers +4) + deem_agg_order_free_e2e (6 one-shot group deems, one rel: OUTQ +10, OUTR/rls/dedup/rel seam +1, Arrange/hash/index +1, gkey +6, gacc +6, gcnt +3, incsnap +4, qout +6, refused +6 = aggregate +5 + notfwd +1, epoch frames +12, __ep +12 / wrappers +4) + wql_el_avg_fsum_exact (no deem; fixtures +1); PREVIOUSLY ADR 0033 I9: deem_circuit_explain_e2e (6 deems, 5 recursive SCCs, one a min; its own facts: OUTQ +6, OUTR +1, FPACC +7, Arrange/index +27, hash +9, query output +6, refused +6 all fallible, derived frontier +19, frontier +15, novelty lattice / roster +1, novelty set +18, over-deletion +4, rel dedup +1); ADR 0033 I7 lattice: deem_circuit_lattice_e2e + deem_circuit_lattice_negcycle (4 lattice deems, leave-one-out: without them only RCRUN moves) +4: e, one per deem; ADR 0033 I6: deem_circuit_recompute_e2e (3 deems, its own facts) +5: p1 e, b; p2 e; p3 e (recursive), e (entry); ADR 0033 I4: deem_circuit_rec_e2e +18, ports +2; ADR 0033 I3 min/max: deem_circuit_minmax_e2e (6 group deems: OUTQ +10 = query output +6, isnap output +4, frame +6/+10, Arrange/hash/index/perm +1 (m4's join), refused/aggregate +6, apply group frame +15, multiplicity +5, stored side +10, __ap +30, _apply +4 (m1 m2 m4 m6)); per-fixture plan tally: deem_incr_join_e2e, wql_incr_retract_two_ways (ported to step, handles still emitted) and matrix q_min move none: ADR 0033 I2 S6: deem_circuit_str_e2e (14 deems: str keys and outputs owned, rows rebuilt from refs: OUTQ +14, Arrange/hash/index +4, frame +4/+5, OUTHEAD +13, distinct carrier +1, refused +14 = aggregate +4, borrows +2, distinct +1, join +7; dumps +1, nb/slicestream +18, circuit-delta +60, walks +32 = internal +24, field +8) + the S6 ports by leave-one-out (wql_agg_wide_int_arg_e2e, wql_group_tuple_key_e2e, wql_incr_retract_footprint_identity, deem_local_item_e2e on step; footprint's namq moved to deem_circuit_row_noeq_fail, not in the corpus: OUTQ -2, OUTHEAD -1, frame/acc -1, isnap output -1, refused/aggregate -1, apply group frame -3, stored side -2, __ap -5, _apply -1, nb/slicestream -1; step's RetractAbsent walk of each d.<src> and the ported circuits: circuit-delta +107, walks +8 = internal +9, param -1): +4; ADR 0033 I2 traversal steps: deem_circuit_trav_e2e (8 traversal deems: linear, anti and outer Trav nodes; Trav flat-maps the input delta, so circuit-delta .next() grows with it) + matrix q_trav/q_atrav/q_otrav (3 refused shapes; leave-one-out: without the fixture only the three queries' own lines move: OUTQ +3, OUTHEAD +3, REFUSED +3, join +3, nb/slicestream +3, walks_field +3): +1; ADR 0033 I2 outer joins: deem_circuit_outer_e2e (6 left-join deems; Outer reads the Probe and Anti delta Z-sets, so circuit-delta .next() grows with it) + matrix q_full/q_lrel (2 refused shapes; leave-one-out: without the fixture only q_full/q_lrel's own lines move: OUTQ +2, OUTR +1, ARRANGE/HASHJOIN/INDEX +2, REFUSED +2, join +2, rel dedup +1, walks_fixpoint +1, walks_param +2): +10; ADR 0033 I2 S5b envelope: deem_circuit_env_e2e (6 envelope deems) + matrix q_lim/q_dord (leave-one-out: without the fixture only q_lim/q_dord's own lines move): +1; ADR 0033 I2 S5 deem_circuit_group_e2e (6 group deems; leave-one-out: without it the other 279 hold every pin): +1; ADR 0033 I2 S4 rels deem_circuit_rel_e2e (6 deems over non-recursive rels; leave-one-out: without it the other 278 hold every pin): +3; ADR 0033 I2 S4 deem_circuit_set_e2e (6 deems: 3 anti-joins, 3 distinct; leave-one-out: without it the other 277 hold every pin): +4; ADR 0033 I2 S3 deem_circuit_join_e2e (4 join deems; leave-one-out: without it the other 276 hold every pin): +5; ADR 0033 I2 deem_circuit_matrix + deem_circuit_linear_e2e (leave-one-out: the other 274 hold every pin); deem_pow_e2e (pow builtin, 4 deems; leave-one-out: no other fixture moves): +1; deem_to_number_e2e (to_number + shift fallibility, 9 queries/rels; leave-one-out: no other fixture moves): +1; sort elision under any pinned nest + Option order keys (no other fixture's facts carry an elided sort): deem_merge_join_e2e mj_anti_sorted/hj_left_sorted/hj_full_sorted (leave-one-out): +3, deem_order_option_e2e (order by an Option key): +4; anti/left merge (deem_merge_join_e2e mj_anti, mj_anti_resid, mj_left; no other fixture admits a merge): +3; merge under order by (deem_merge_join_e2e mj_sorted/mj_order, deem_merge_join_memoria_e2e (g); no other fixture's facts carry a merge or an elided join sort): +2; deem_full_join_stream_e2e (the MG_FULL_PASS drain; leave-one-out: without it only the new ground's witness goes missing): +1; wql_join_literal_key_e2e + deem_merge_join_memoria_e2e (e)(f) (leave-one-out: without the new fixture the rest is mj3/mjh; the other 264 hold every pin): +7; deem_str_concat_e2e + deem_merge_join_memoria_e2e (leave-one-out: the other 263 hold every pin): +4; subsume: deem_subsume_e2e + deem_subsume_rec_e2e (leave-one-out: the other 260 hold every pin): +10; eqrel: deem_eqrel_e2e (5 deems) + wql_rel_fact_e2e (e) (leave-one-out: the other 258 hold every pin): +78; ADR 0026 F9 deem_merge_join_e2e (12 queries; leave-one-out: the other 258 hold every pin): +12, of which 10 are pass 1's decisions that the next line upgrades to `merge join` (ARRANGE/INDEX count the indexes actually built: +3); deem_full_join_group_e2e + wql_incr_eligibility_matrix::no_join_outer (each re-derived leave-one-out; the other 255 hold every pin): +6; deem_rel_full_join_e2e (+1 fixture; the other 255 hold every pin): +2; deem_rel_left_join_e2e (+1 fixture; the other 254 hold every pin): +4; deem_local_item_e2e (+1 fixture; the other 251 hold every pin): +1; outer join + recursive-SCC aggregates + #744 (+6 fixtures, leave-one-out; the other 245 hold every pin): full_join +2, left_join +6, rel_generic_col +1, rel_group_in_cycle +1, rel_lattice_mutual +2: +12; #348/#322c (+2 fixtures: deem_source_size_asked_once joined/scanned, deem_source_option_col_e2e all/per_note/same_note — 5 queries over hand-written sources, 2 joins, 1 group; every other fixture's gen + trace byte-identical): +2; #322 + ADR 0026 F1/F8 (+4 fixtures: deem_source_wide_e2e at3/from2/per_who/cities/big, deem_source_unique_e2e owed, deem_source_unique_violated_abort owed, deem_conj_pushdown_e2e range_ok/ok_at/both/none — 11 queries over hand-written sources; deem_cross_domain_join + deem_three_domain_join: the HashMap side now a unique index, one bucket loop each gone; every other fixture's gen + trace byte-identical): +3; stratified aggregate rels (+1 fixture wql_rel_group_e2e: per_region, top, per_year — five one-shot rels, four grouping bodies (one joined, one tuple-keyed beside a plain body), order by; every other fixture's gen + trace byte-identical): +1; multi-key recursive aggregates (+1 fixture wql_rel_lattice_multikey_e2e: dist — one recursive lattice rel keyed by (node, mode), one hash-joined step, order by; every other fixture's gen + trace byte-identical): +1; lattice over str / Ord + Copy (+1 fixture wql_rel_lattice_ord_e2e: least_tag, top_lvl — two recursive lattice rels, one hash-joined step each, order by; every other fixture's gen + trace byte-identical): +2; recursive min/max over any integer/bool (+1 fixture wql_rel_lattice_u64_e2e: dist — one recursive lattice rel, one hash-joined step, order by; every other fixture's gen + trace byte-identical): +1; ADR 0031 R4.1 (+4 fixtures wql_rel_col_{u64,u128,user_type,literal_type}_e2e; every other fixture's gen + trace byte-identical): u64 2, u128 1, user_type 1: +4; ADR 0031 R7.3 (delta-first fixpoint variants: each reordered variant's steps decided anew, traced): +69 = wql_ontology_showcase_e2e 21, wql_rel_sips_e2e 16, wql_datalog_same_generation_e2e 13, wql_rel_demand_e2e 12, wql_rel_sips_edge_e2e 4, wql_gpath_magic_e2e 2, wql_writ_graph_e2e 1; indexes unchanged (a reorder that would leave a step unlinked is refused): +69; wql_rel_scc_hoist_e2e (ADR 0031 R7.2: one query; one recursive SCC with one hash-joined step over a slice param): +1: +1; ADR 0031 R5.3a (every step's strategy decided once per RULE by the planner; a semi-naive delta variant no longer re-decides and re-traces its steps): 241 duplicate decision lines removed corpus-wide, 22 of them outside this population (adv_edge_trav_fuzz_vs 4, adv_rec_tc 12, query_tree_source_graph_e2e 6), no decision added or changed; generated code byte-identical: -219; wql_empty_axis_e2e (3 constant-empty queries: scan, join, aggregate; ADR 0031 R6.4): +1; wql_core_shapes (ADR 0031 R0: 8 deems, one per surface shape): +7; wql_ctr_col_hoist + wql_mapping_wide_e2e (#341); control: without them every pin holds: +8; wql_rel_sips_edge_e2e (4 queries, demand through a traversal; control: without it every pin holds): +19; wql_chain_wide_e2e + wql_agg_wide_e2e + wql_ty_dict_wide_e2e (8 queries; control: without them every pin holds): +38; wql_step_many_terms_e2e (two joins, an 18-term on): +2; MST (magic sets by SIPS): +166 — recursive rels read bound are adorned copies `R__b<cols>` with their own magic rels, originals dead, non-recursive rels read whole; +1 fixture wql_rel_sips_e2e; rel cap 16: +11 wql_rel_wide_e2e (2 queries, 12 and 10 rels); wql_order_pred_base_e2e: +1 (two queries: a step `on` reading one side only, `order by`); wql_order_undecided_step_e2e: +2 (one query: two keyed joins and a traversal, `order by`); E9e propagation: +18 (wql_rel_demand_chain_e2e (3 queries) and one program each in wql_mapping_generic_e2e and wql_ontology_showcase_e2e that propagation now reaches); E9d join-key seeds: +3 wql_rel_demand_e2e reach_starts (one query), +3 any_engines_full (wql_gpath_magic_e2e) and one deem_mat_ground_witness query, whose first join reads a user rel; +4 #347 NDV consumer: wql_join_ndv_order_e2e (2 queries over 3 native sources, 4 nests each); E9c (recursive magic rule, MS_FALLIBLE): +18 wql_rel_demand_e2e +4 queries (reach_rl_all, anc, reach_wide, div_guard); existing programs unchanged (measured against LOGOS_DEEM_NO_DEMAND=moving); E9b demand: +21 wql_rel_demand_e2e, -3 the 8 existing programs the rewrite now touches; E9a facts: +1 wql_rel_fact_e2e; #353: +6 wql_str_lit_escape_e2e, +5 wql_mapping_rules_escape_e2e s_bs; E8 #349: +33 wql_gpath_magic_e2e, +2 the `.db **` seed bodies of wql_gpath_e2e; wql_named_key_e2e (+1 fixture: a hash join, a group by and a distinct keyed by a user struct) — `hash join on Sku`; (R-D: +1) `hash join on` strategy decisions (nest 0 + pre-decided)
EXPECT_INDEX      = 1046  # +1: vip_total's index binding (#[derive_rel_source] borrows a String column). PREVIOUSLY +1: keyed's index binding (#[derive_rel_source] on a generic struct: pass/deem_derive_rel_source +2 deems (big, keyed)). PREVIOUSLY +2. join-side access path + self-join fix: pass/deem_join_where_other_side +2 deems (self_at, self_at_y: `a` read twice, so materialized + drained, arranged, hash-joined, never narrowed); a control with plan_narrow_sides off moved only cross_at's `b` plan line in the glob corpus. PREVIOUSLY +2. wql join-variable fix: +pass/deem_join_where_other_side (glob; the only new fixture; 4 deems: fill_a/fill_b DML inserts, own_at/cross_at joins): one index binding per arrange. PREVIOUSLY ADR 0059 R1a: +8: +1 claim 7 `qc` of pass/wql_join_order_key_fidelity_e2e (a `char` key: one refused join, first reason join); +6 the alias keys now admitted (claim 6 `qn` of wql_join_order_key_fidelity_e2e, claim 5 of wql_key_spelling_e2e carry every nest) (leave-one-out over a facts copy: without qc, and without the alias fixture, each moves only its own lines). PREVIOUSLY deem_circuit_keyed_anti_e2e (4 deems; leave-one-out holds this pin). PREVIOUSLY ADR 0033 I5 (the compiled tier deleted; A/B per fixture against a 03172d191 build, whose own gate holds every old pin once deem_circuit_f64_out_e2e — added there unpinned — is left out): untouched fixtures only LOSE lines, all of the deleted tier (handle epoch/apply/retract fns, the DRed od/incr SCC driver copies), plus 11 circuit translated->gap (c28914f24's representative-row gap); split as untouched / 8 deleted DRed fixtures / 13 ports / new deem_circuit_rederived_refusals_e2e / f64_out: arrange -184/-50/-54/+4/0; PREVIOUSLY ADR 0033 D5 (f64 sum/avg canonical, exact int avg; A/B of the facts against a HEAD build: the corpus with only the three new fixtures' facts reproduces this run's census exactly, every other fixture unmoved): deem_circuit_fsum_e2e (5 group deems: OUTQ +9, Arrange/hash/index +1, gkey +5, gacc +6, gcnt +3, incsnap +4, qout +5, refused +5 = aggregate +5, epoch frames +13, __ep +13 / wrappers +4) + deem_agg_order_free_e2e (6 one-shot group deems, one rel: OUTQ +10, OUTR/rls/dedup/rel seam +1, Arrange/hash/index +1, gkey +6, gacc +6, gcnt +3, incsnap +4, qout +6, refused +6 = aggregate +5 + notfwd +1, epoch frames +12, __ep +12 / wrappers +4) + wql_el_avg_fsum_exact (no deem; fixtures +1); PREVIOUSLY ADR 0033 I9: deem_circuit_explain_e2e (6 deems, 5 recursive SCCs, one a min; its own facts: OUTQ +6, OUTR +1, FPACC +7, Arrange/index +27, hash +9, query output +6, refused +6 all fallible, derived frontier +19, frontier +15, novelty lattice / roster +1, novelty set +18, over-deletion +4, rel dedup +1); ADR 0033 I7 lattice: deem_circuit_lattice_e2e + deem_circuit_lattice_negcycle (4 lattice deems, leave-one-out: without them only RCRUN moves) +4, as ARRANGE; ADR 0033 I6: deem_circuit_recompute_e2e (3 deems, its own facts) +6, as ARRANGE; ADR 0033 I4: deem_circuit_rec_e2e +60, ports +10; ADR 0033 I3 min/max: deem_circuit_minmax_e2e (6 group deems: OUTQ +10 = query output +6, isnap output +4, frame +6/+10, Arrange/hash/index/perm +1 (m4's join), refused/aggregate +6, apply group frame +15, multiplicity +5, stored side +10, __ap +30, _apply +4 (m1 m2 m4 m6)); per-fixture plan tally: deem_incr_join_e2e, wql_incr_retract_two_ways (ported to step, handles still emitted) and matrix q_min move none: ADR 0033 I2 S6: deem_circuit_str_e2e (14 deems: str keys and outputs owned, rows rebuilt from refs: OUTQ +14, Arrange/hash/index +4, frame +4/+5, OUTHEAD +13, distinct carrier +1, refused +14 = aggregate +4, borrows +2, distinct +1, join +7; dumps +1, nb/slicestream +18, circuit-delta +60, walks +32 = internal +24, field +8) + the S6 ports by leave-one-out (wql_agg_wide_int_arg_e2e, wql_group_tuple_key_e2e, wql_incr_retract_footprint_identity, deem_local_item_e2e on step; footprint's namq moved to deem_circuit_row_noeq_fail, not in the corpus: OUTQ -2, OUTHEAD -1, frame/acc -1, isnap output -1, refused/aggregate -1, apply group frame -3, stored side -2, __ap -5, _apply -1, nb/slicestream -1; step's RetractAbsent walk of each d.<src> and the ported circuits: circuit-delta +107, walks +8 = internal +9, param -1): +4; ADR 0033 I2 traversal steps: deem_circuit_trav_e2e (8 traversal deems: linear, anti and outer Trav nodes; Trav flat-maps the input delta, so circuit-delta .next() grows with it) + matrix q_trav/q_atrav/q_otrav (3 refused shapes; leave-one-out: without the fixture only the three queries' own lines move: OUTQ +3, OUTHEAD +3, REFUSED +3, join +3, nb/slicestream +3, walks_field +3): +1; ADR 0033 I2 outer joins: deem_circuit_outer_e2e (6 left-join deems; Outer reads the Probe and Anti delta Z-sets, so circuit-delta .next() grows with it) + matrix q_full/q_lrel (2 refused shapes; leave-one-out: without the fixture only q_full/q_lrel's own lines move: OUTQ +2, OUTR +1, ARRANGE/HASHJOIN/INDEX +2, REFUSED +2, join +2, rel dedup +1, walks_fixpoint +1, walks_param +2): +10; ADR 0033 I2 S5b envelope: deem_circuit_env_e2e (6 envelope deems) + matrix q_lim/q_dord (leave-one-out: without the fixture only q_lim/q_dord's own lines move): +2; ADR 0033 I2 S5 deem_circuit_group_e2e (6 group deems; leave-one-out: without it the other 279 hold every pin): +1; ADR 0033 I2 S4 rels deem_circuit_rel_e2e (6 deems over non-recursive rels; leave-one-out: without it the other 278 hold every pin): +3; ADR 0033 I2 S4 deem_circuit_set_e2e (6 deems: 3 anti-joins, 3 distinct; leave-one-out: without it the other 277 hold every pin): +4; ADR 0033 I2 S3 deem_circuit_join_e2e (4 join deems; leave-one-out: without it the other 276 hold every pin): +5; ADR 0033 I2 deem_circuit_matrix + deem_circuit_linear_e2e (leave-one-out: the other 274 hold every pin); wql_join_tree_key_e2e (the first fixture to reach JS_TREE: a key that orders but does not hash; one join, one output): +1; deem_pow_e2e (pow builtin, 4 deems; leave-one-out: no other fixture moves): +2; deem_to_number_e2e (to_number + shift fallibility, 9 queries/rels; leave-one-out: no other fixture moves): +2; sort elision under any pinned nest + Option order keys (no other fixture's facts carry an elided sort): deem_merge_join_e2e mj_anti_sorted/hj_left_sorted/hj_full_sorted (leave-one-out): +2, deem_order_option_e2e (order by an Option key): +4; merge under order by (deem_merge_join_e2e mj_sorted/mj_order, deem_merge_join_memoria_e2e (g); no other fixture's facts carry a merge or an elided join sort): -2; deem_full_join_stream_e2e (the MG_FULL_PASS drain; leave-one-out: without it only the new ground's witness goes missing): +1; wql_join_literal_key_e2e + deem_merge_join_memoria_e2e (e)(f) (leave-one-out: without the new fixture the rest is mj3/mjh; the other 264 hold every pin): +4; deem_str_concat_e2e + deem_merge_join_memoria_e2e (leave-one-out: the other 263 hold every pin): +2; subsume: deem_subsume_e2e + deem_subsume_rec_e2e (leave-one-out: the other 260 hold every pin): +14; eqrel: deem_eqrel_e2e (5 deems) + wql_rel_fact_e2e (e) (leave-one-out: the other 258 hold every pin): +83; ADR 0026 F9 deem_merge_join_e2e (12 queries; leave-one-out: the other 258 hold every pin): +3; deem_full_join_group_e2e + wql_incr_eligibility_matrix::no_join_outer (each re-derived leave-one-out; the other 255 hold every pin): +6; deem_rel_full_join_e2e (+1 fixture; the other 255 hold every pin): +2; deem_rel_left_join_e2e (+1 fixture; the other 254 hold every pin): +4; deem_local_item_e2e (+1 fixture; the other 251 hold every pin): +5; outer join + recursive-SCC aggregates + #744 (+6 fixtures, leave-one-out; the other 245 hold every pin): full_join +2, left_join +6, rel_generic_col +1, rel_group_in_cycle +5, rel_lattice_mutual +2: +16; #348/#322c (+2 fixtures: deem_source_size_asked_once joined/scanned, deem_source_option_col_e2e all/per_note/same_note — 5 queries over hand-written sources, 2 joins, 1 group; every other fixture's gen + trace byte-identical): +4; #322 + ADR 0026 F1/F8 (+4 fixtures: deem_source_wide_e2e at3/from2/per_who/cities/big, deem_source_unique_e2e owed, deem_source_unique_violated_abort owed, deem_conj_pushdown_e2e range_ok/ok_at/both/none — 11 queries over hand-written sources; deem_cross_domain_join + deem_three_domain_join: the HashMap side now a unique index, one bucket loop each gone; every other fixture's gen + trace byte-identical): +6; stratified aggregate rels (+1 fixture wql_rel_group_e2e: per_region, top, per_year — five one-shot rels, four grouping bodies (one joined, one tuple-keyed beside a plain body), order by; every other fixture's gen + trace byte-identical): +1; multi-key recursive aggregates (+1 fixture wql_rel_lattice_multikey_e2e: dist — one recursive lattice rel keyed by (node, mode), one hash-joined step, order by; every other fixture's gen + trace byte-identical): +1; lattice over str / Ord + Copy (+1 fixture wql_rel_lattice_ord_e2e: least_tag, top_lvl — two recursive lattice rels, one hash-joined step each, order by; every other fixture's gen + trace byte-identical): +2; recursive min/max over any integer/bool (+1 fixture wql_rel_lattice_u64_e2e: dist — one recursive lattice rel, one hash-joined step, order by; every other fixture's gen + trace byte-identical): +1; ADR 0031 R4.1 (+4 fixtures wql_rel_col_{u64,u128,user_type,literal_type}_e2e; every other fixture's gen + trace byte-identical): +8; wql_rel_scc_hoist_e2e (ADR 0031 R7.2: one query; one recursive SCC with one hash-joined step over a slice param): +1: +1; wql_core_shapes (ADR 0031 R0: 8 deems, one per surface shape): +7; wql_ctr_col_hoist + wql_mapping_wide_e2e (#341); control: without them every pin holds: +8; wql_rel_sips_edge_e2e (4 queries, demand through a traversal; control: without it every pin holds): +19; wql_chain_wide_e2e + wql_agg_wide_e2e + wql_ty_dict_wide_e2e (8 queries; control: without them every pin holds): +38; wql_step_many_terms_e2e (two joins, an 18-term on): +2; MST (magic sets by SIPS): +166 — recursive rels read bound are adorned copies `R__b<cols>` with their own magic rels, originals dead, non-recursive rels read whole; +1 fixture wql_rel_sips_e2e; rel cap 16: +11 wql_rel_wide_e2e (2 queries, 12 and 10 rels); wql_order_pred_base_e2e: +1 (two queries: a step `on` reading one side only, `order by`); wql_order_undecided_step_e2e: +2 (one query: two keyed joins and a traversal, `order by`); E9e propagation: +13 wql_rel_demand_chain_e2e (3 queries), +6 one program each in wql_mapping_generic_e2e and wql_ontology_showcase_e2e that propagation now reaches; E9d join-key seeds: +3 wql_rel_demand_e2e reach_starts (one query), +3 any_engines_full (wql_gpath_magic_e2e) and one deem_mat_ground_witness query, whose first join reads a user rel; +16 #347 NDV consumer: wql_join_ndv_order_e2e (2 queries over 3 native sources, 4 nests each); E9c (recursive magic rule, MS_FALLIBLE): +18 wql_rel_demand_e2e +4 queries (reach_rl_all, anc, reach_wide, div_guard); existing programs unchanged (measured against LOGOS_DEEM_NO_DEMAND=moving); E9b demand: +21 wql_rel_demand_e2e, -3 the 8 existing programs the rewrite now touches; E9a facts: +1 wql_rel_fact_e2e; #353: +6 wql_str_lit_escape_e2e, +5 wql_mapping_rules_escape_e2e s_bs; E8 #349: +33 wql_gpath_magic_e2e, +2 the `.db **` seed bodies of wql_gpath_e2e; wql_named_key_e2e (+1 fixture: a hash join, a group by and a distinct keyed by a user struct); (R-D: +1) emitted `__hm`/`__hs`/`__bt` bindings
EXPECT_KS         = 275   # ADR 0059 R1a: +1: claim 7 `qc` of pass/wql_join_order_key_fidelity_e2e (a `char` key: one refused join, first reason join) (leave-one-out over a facts copy: without qc, and without the alias fixture, each moves only its own lines). PREVIOUSLY ADR 0033 I5 (the compiled tier deleted; A/B per fixture against a 03172d191 build, whose own gate holds every old pin once deem_circuit_f64_out_e2e — added there unpinned — is left out): untouched fixtures only LOSE lines, all of the deleted tier (handle epoch/apply/retract fns, the DRed od/incr SCC driver copies), plus 11 circuit translated->gap (c28914f24's representative-row gap); split as untouched / 8 deleted DRed fixtures / 13 ports / new deem_circuit_rederived_refusals_e2e / f64_out: key vector 0/0/+1/0/0 (wql_incr_eligibility_matrix no_rowsel_order); PREVIOUSLY ADR 0033 I2 S5b envelope: deem_circuit_env_e2e (6 envelope deems) + matrix q_lim/q_dord (leave-one-out: without the fixture only q_lim/q_dord's own lines move): +7; ADR 0033 I2 deem_circuit_matrix + deem_circuit_linear_e2e (leave-one-out: the other 274 hold every pin); deem_pow_e2e (pow builtin, 4 deems; leave-one-out: no other fixture moves): +4; deem_to_number_e2e (to_number + shift fallibility, 9 queries/rels; leave-one-out: no other fixture moves): +4; sort elision under any pinned nest + Option order keys (no other fixture's facts carry an elided sort): deem_merge_join_e2e mj_anti_sorted/hj_left_sorted/hj_full_sorted (leave-one-out): +1, deem_order_option_e2e (order by an Option key): +4; deem_bitwise_e2e (7 queries; the shift's checked amount makes one door fallible; leave-one-out: the other fixtures hold every pin): +6; deem_str_functors_e2e (3 queries; leave-one-out: the other fixtures hold every pin): +3; deem_str_concat_e2e + deem_merge_join_memoria_e2e (leave-one-out: the other 263 hold every pin): +4; deem_minmax_builtin_e2e (6 queries; leave-one-out: the other 262 hold every pin): +5; subsume: deem_subsume_e2e + deem_subsume_rec_e2e (leave-one-out: the other 260 hold every pin): +8; eqrel: deem_eqrel_e2e (5 deems) + wql_rel_fact_e2e (e) (leave-one-out: the other 258 hold every pin): +6; ADR 0026 F9 deem_merge_join_e2e (12 queries; leave-one-out: the other 258 hold every pin): +1; ADR 0026 F6 deem_btreemap_order_e2e (7 queries; leave-one-out: the other 257 hold every pin but deem_btreemap_source's 4 queries, now streamed off BTreeRows): +2; deem_full_join_group_e2e + wql_incr_eligibility_matrix::no_join_outer (each re-derived leave-one-out; the other 255 hold every pin): +5; deem_rel_full_join_e2e (+1 fixture; the other 255 hold every pin): +2; deem_rel_left_join_e2e (+1 fixture; the other 254 hold every pin): +3; wql_group_many_keys_e2e (+1 fixture; the other 253 hold every pin): +4; wql_pred_forms_e2e (+1 fixture; the other 252 hold every pin): +9; outer join + recursive-SCC aggregates + #744 (+6 fixtures, leave-one-out; the other 245 hold every pin): full_join +1, left_join +5, rel_generic_col +2, column_option_group +2, rel_group_in_cycle +1, rel_lattice_mutual +1: +12; #348/#322c (+2 fixtures: deem_source_size_asked_once joined/scanned, deem_source_option_col_e2e all/per_note/same_note — 5 queries over hand-written sources, 2 joins, 1 group; every other fixture's gen + trace byte-identical): +4; #322 + ADR 0026 F1/F8 (+4 fixtures: deem_source_wide_e2e at3/from2/per_who/cities/big, deem_source_unique_e2e owed, deem_source_unique_violated_abort owed, deem_conj_pushdown_e2e range_ok/ok_at/both/none — 11 queries over hand-written sources; deem_cross_domain_join + deem_three_domain_join: the HashMap side now a unique index, one bucket loop each gone; every other fixture's gen + trace byte-identical): +8; stratified aggregate rels (+1 fixture wql_rel_group_e2e: per_region, top, per_year — five one-shot rels, four grouping bodies (one joined, one tuple-keyed beside a plain body), order by; every other fixture's gen + trace byte-identical): +3; tuple index key.N (+1 fixture wql_tuple_index_e2e: q — one grouped query, sum, having, order by; every other fixture's gen + trace byte-identical): +1; multi-key recursive aggregates (+1 fixture wql_rel_lattice_multikey_e2e: dist — one recursive lattice rel keyed by (node, mode), one hash-joined step, order by; every other fixture's gen + trace byte-identical): +1; tuple group keys (+1 fixture wql_group_tuple_key_e2e: by_ry — grouped, having, order by; keys — grouped, an incremental handle with retraction; every other fixture's gen + trace byte-identical): +1; lattice over str / Ord + Copy (+1 fixture wql_rel_lattice_ord_e2e: least_tag, top_lvl — two recursive lattice rels, one hash-joined step each, order by; every other fixture's gen + trace byte-identical): +2; recursive min/max over any integer/bool (+1 fixture wql_rel_lattice_u64_e2e: dist — one recursive lattice rel, one hash-joined step, order by; every other fixture's gen + trace byte-identical): +1; #737 (+1 fixture wql_whole_row_select_e2e: far, first_far, adults; every other fixture's gen + trace byte-identical): far, first_far (order by): +2; ADR 0031 R4.4 (+1 fixture wql_wide_lit_e2e: tops, high, seeded; every other fixture's gen + trace byte-identical): high, seeded (order by): +2; ADR 0031 R4.1 (+4 fixtures wql_rel_col_{u64,u128,user_type,literal_type}_e2e; every other fixture's gen + trace byte-identical) (sorted outputs: u64 q/sinks/bothq, u128 q): +4; wql_core_shapes (ADR 0031 R0: 8 deems, one per surface shape): +1; wql_chain_wide_e2e + wql_agg_wide_e2e + wql_ty_dict_wide_e2e (8 queries; control: without them every pin holds): +1; wql_order_pred_base_e2e: +2 (two queries: a step `on` reading one side only, `order by`); wql_loop_join_order_e2e: +3 (three queries: a loop join under `order by`, asc/desc/limit); wql_order_undecided_step_e2e: +1 (one query: two keyed joins and a traversal, `order by`); E9e propagation: +2 wql_rel_demand_chain_e2e (3 queries); +2 #347 NDV consumer: wql_join_ndv_order_e2e (2 queries over 3 native sources, 4 nests each); E9c (recursive magic rule, MS_FALLIBLE): +2 (anc, reach_wide order by); E9b demand: +3 wql_rel_demand_e2e (three `order by`); E9a facts: +3 wql_rel_fact_e2e (three `order by`); E8 #349: +1 wql_gpath_magic_e2e pool_leaves (order by); wql_udf_wide_ret_e2e by_key (E4.5); wql_uda_narrow_ret_e2e (E4.4); wql_arith_128_tower_e2e (+1 fixture, 5 queries: four 128-bit arithmetic, one `order by` a u128) — `uord`; emitted `__ks` sort-key vectors == `key vector` lines  (S4: +2, `wql_group_single_pass_fold_e2e`; R-A: +2, `deem_slice_param_batch_e2e`'s two `order by` queries)
# S3e — THE PERMUTATION VECTORS, PINNED BUT NOT ATTRIBUTED TO A SORT NODE.
# 311 `let mut __ix<k>` across 89 fixtures. This is a COUNT, not an equality
# against the node layer, and the header says why: 85 of the 311, in 39
# fixtures, are emitted where there is no sort at all.
EXPECT_PERM       = 390   # ADR 0059 R1a: +2: claim 7 `qc` of pass/wql_join_order_key_fidelity_e2e (a `char` key: one refused join, first reason join) (leave-one-out over a facts copy: without qc, and without the alias fixture, each moves only its own lines). PREVIOUSLY ADR 0033 I5 (the compiled tier deleted; A/B per fixture against a 03172d191 build, whose own gate holds every old pin once deem_circuit_f64_out_e2e — added there unpinned — is left out): untouched fixtures only LOSE lines, all of the deleted tier (handle epoch/apply/retract fns, the DRed od/incr SCC driver copies), plus 11 circuit translated->gap (c28914f24's representative-row gap); split as untouched / 8 deleted DRed fixtures / 13 ports / new deem_circuit_rederived_refusals_e2e / f64_out: __ix<k> 0/0/+1/0/0 (wql_incr_eligibility_matrix no_rowsel_order); PREVIOUSLY ADR 0033 I3 min/max: deem_circuit_minmax_e2e (6 group deems: OUTQ +10 = query output +6, isnap output +4, frame +6/+10, Arrange/hash/index/perm +1 (m4's join), refused/aggregate +6, apply group frame +15, multiplicity +5, stored side +10, __ap +30, _apply +4 (m1 m2 m4 m6)); per-fixture plan tally: deem_incr_join_e2e, wql_incr_retract_two_ways (ported to step, handles still emitted) and matrix q_min move none: ADR 0033 I2 S5c deem_circuit_usum_e2e (3 unsigned-sum group deems; leave-one-out: without it the other 281 hold every pin): +1; ADR 0033 I2 S5b envelope: deem_circuit_env_e2e (6 envelope deems) + matrix q_lim/q_dord (leave-one-out: without the fixture only q_lim/q_dord's own lines move): +8; ADR 0033 I2 S5 deem_circuit_group_e2e (6 group deems; leave-one-out: without it the other 279 hold every pin): +2; ADR 0033 I2 deem_circuit_matrix + deem_circuit_linear_e2e (leave-one-out: the other 274 hold every pin); deem_pow_e2e (pow builtin, 4 deems; leave-one-out: no other fixture moves): +5; deem_to_number_e2e (to_number + shift fallibility, 9 queries/rels; leave-one-out: no other fixture moves): +5; sort elision under any pinned nest + Option order keys (no other fixture's facts carry an elided sort): deem_merge_join_e2e mj_anti_sorted/hj_left_sorted/hj_full_sorted (leave-one-out): +2, deem_order_option_e2e (order by an Option key): +8; deem_bitwise_e2e (7 queries; the shift's checked amount makes one door fallible; leave-one-out: the other fixtures hold every pin): +6; deem_str_functors_e2e (3 queries; leave-one-out: the other fixtures hold every pin): +3; deem_str_concat_e2e + deem_merge_join_memoria_e2e (leave-one-out: the other 263 hold every pin): +5; deem_minmax_builtin_e2e (6 queries; leave-one-out: the other 262 hold every pin): +5; subsume: deem_subsume_e2e + deem_subsume_rec_e2e (leave-one-out: the other 260 hold every pin): +9; eqrel: deem_eqrel_e2e (5 deems) + wql_rel_fact_e2e (e) (leave-one-out: the other 258 hold every pin): +6; ADR 0026 F9 deem_merge_join_e2e (12 queries; leave-one-out: the other 258 hold every pin): +2; ADR 0026 F6 deem_btreemap_order_e2e (7 queries; leave-one-out: the other 257 hold every pin but deem_btreemap_source's 4 queries, now streamed off BTreeRows): +2; deem_full_join_group_e2e + wql_incr_eligibility_matrix::no_join_outer (each re-derived leave-one-out; the other 255 hold every pin): +5; deem_rel_full_join_e2e (+1 fixture; the other 255 hold every pin): +2; deem_rel_left_join_e2e (+1 fixture; the other 254 hold every pin): +3; wql_group_many_keys_e2e (+1 fixture; the other 253 hold every pin): +4; ADR 0026 F11 (no identity permutation without order by / having): -133; wql_pred_forms_e2e (+1 fixture; the other 252 hold every pin): +9; deem_local_item_e2e (+1 fixture; the other 251 hold every pin): +1; outer join + recursive-SCC aggregates + #744 (+6 fixtures, leave-one-out; the other 245 hold every pin): full_join +2, left_join +10, rel_generic_col +3, column_option_group +2, rel_group_in_cycle +1, rel_lattice_mutual +1: +19; #348/#322c (+2 fixtures: deem_source_size_asked_once joined/scanned, deem_source_option_col_e2e all/per_note/same_note — 5 queries over hand-written sources, 2 joins, 1 group; every other fixture's gen + trace byte-identical): +7; #322 + ADR 0026 F1/F8 (+4 fixtures: deem_source_wide_e2e at3/from2/per_who/cities/big, deem_source_unique_e2e owed, deem_source_unique_violated_abort owed, deem_conj_pushdown_e2e range_ok/ok_at/both/none — 11 queries over hand-written sources; deem_cross_domain_join + deem_three_domain_join: the HashMap side now a unique index, one bucket loop each gone; every other fixture's gen + trace byte-identical): +11; stratified aggregate rels (+1 fixture wql_rel_group_e2e: per_region, top, per_year — five one-shot rels, four grouping bodies (one joined, one tuple-keyed beside a plain body), order by; every other fixture's gen + trace byte-identical): +3; tuple index key.N (+1 fixture wql_tuple_index_e2e: q — one grouped query, sum, having, order by; every other fixture's gen + trace byte-identical): +1; multi-key recursive aggregates (+1 fixture wql_rel_lattice_multikey_e2e: dist — one recursive lattice rel keyed by (node, mode), one hash-joined step, order by; every other fixture's gen + trace byte-identical): +1; tuple group keys (+1 fixture wql_group_tuple_key_e2e: by_ry — grouped, having, order by; keys — grouped, an incremental handle with retraction; every other fixture's gen + trace byte-identical): +2; lattice over str / Ord + Copy (+1 fixture wql_rel_lattice_ord_e2e: least_tag, top_lvl — two recursive lattice rels, one hash-joined step each, order by; every other fixture's gen + trace byte-identical): +2; recursive min/max over any integer/bool (+1 fixture wql_rel_lattice_u64_e2e: dist — one recursive lattice rel, one hash-joined step, order by; every other fixture's gen + trace byte-identical): +1; #737 (+1 fixture wql_whole_row_select_e2e: far, first_far, adults; every other fixture's gen + trace byte-identical): far, first_far (order by): +2; ADR 0031 R4.4 (+1 fixture wql_wide_lit_e2e: tops, high, seeded; every other fixture's gen + trace byte-identical): high, seeded (order by): +2; ADR 0031 R4.1 (+4 fixtures wql_rel_col_{u64,u128,user_type,literal_type}_e2e; every other fixture's gen + trace byte-identical) (sorted outputs: u64 q/sinks/bothq, u128 q): +4; wql_core_shapes (ADR 0031 R0: 8 deems, one per surface shape): +2; wql_chain_wide_e2e + wql_agg_wide_e2e + wql_ty_dict_wide_e2e (8 queries; control: without them every pin holds): +1; wql_order_pred_base_e2e: +4 (two queries: a step `on` reading one side only, `order by`); wql_loop_join_order_e2e: +6 (three queries: a loop join under `order by`, asc/desc/limit); wql_order_undecided_step_e2e: +4 (one query: two keyed joins and a traversal, `order by`); wql_incr_epoch_atomic_e2e: +1 (one grouped query `tot`, count/sum/avg, insert-only); named-field identity: +2 wql_incr_retract_footprint_identity (nm2q, tagq); whole-row retraction identity: +2 wql_incr_retract_footprint_identity (fltq, namq: two new grouped queries); E9e propagation: +3 wql_rel_demand_chain_e2e (3 queries); +6 #347 NDV consumer: wql_join_ndv_order_e2e (2 queries over 3 native sources, 4 nests each); E9c (recursive magic rule, MS_FALLIBLE): +2 (same); E9b demand: +3 wql_rel_demand_e2e; E9a facts: +3 wql_rel_fact_e2e; E8 #349: +5 wql_gpath_magic_e2e; wql_udf_wide_ret_e2e by_key (E4.5); wql_uda_narrow_ret_e2e (E4.4); wql_arith_128_tower_e2e (+1 fixture, 5 queries: four 128-bit arithmetic, one `order by` a u128) — `uord`; wql_named_key_e2e (+1 fixture: a hash join, a group by and a distinct keyed by a user struct); (R-A: +2, `deem_slice_param_batch_e2e`'s two `order by` queries)
# S5-PIPELINE: readonce 19 -> 21. `deem_pipeline_chain` chains TWO deems onto one
# streamed source (`q2_head` bounded, `q2_all` the unbounded control), and each
# contributes one `read once, consumed where it stands` — the ground that IS the
# pipeline claim at seam 2, so the +2 is the stage's subject and not a side effect.
# ⚠ `container` DOES NOT MOVE, and the prediction that it would was REFUTED by the
# trace rather than absorbed: the fixture's THIRD deem (`q1`, over a `&[Row]`
# parameter) emits NO per-rel materialization ground at all — the `[plan] <rel> ->`
# lines in that file belong to the two streamed rels only. A bare slice parameter
# is scanned where it stands and never reaches `access_plan_decide_mode`'s
# container arm, so 204 is unchanged and predicting 205 was a wrong model of which
# sources own a ground.
# S6-A: container 204 -> 205 AND readonce 21 -> 22, both from the ONE new
# fixture and both PREDICTED — `deem_rowmajor_batch_source` is a differential: the
# same query text over a row-major BATCH source (read once, consumed where it
# stands) and over a `Vec` twin (a container, already a buffer). One ground each
# is the fixture's whole shape, so a move of +1/+1 here is the fixture arriving
# and any other split would have meant it is not the pair it claims to be.
# ── ADR 0025 R-G — `container` 205 -> 121, AND THE 84 DID NOT DISAPPEAR ─────
# Every previous move of this number was a fixture arriving or a source changing
# shape. This one is a RE-HEADING: 84 of the 205 `already a buffer` grounds were
# FALSE — a recursive SCC's `Vec::<R>::new()` accumulator, declared by the plan
# and grown by the semi-naïve driver, narrated as "the producer hands back a
# container, nothing is built". They are now `fixpoint accumulator` NODES with
# their own ground (`MG_FIXPOINT`), so the count moves out of this dict and into
# `EXPECT_FPACC` below, where the two sides are pinned against the artifact.
# 205 - 84 = 121 after arm A, and arm B takes the 45 one-shot rel results the
# same way (`rel result landing`, `MG_REL_RESULT`): 121 - 45 = 76. The identity
# `container + fpacc + rlnd == 205` is what says nothing was lost in either
# move — the trace channel's line count did not change at all (D1 6704 before
# and after; one absence line became one node line, 129 times).
#
# ⚠ WHAT 76 NOW MEANS, AND IT IS A NARROWER CLAIM THAN 205 WAS. Every remaining
# `already a buffer` ground is a NATIVE source whose producer returns a
# container the query compiler did not build — the one arm for which the
# sentence was true all along. The number is no longer "every landing that
# reached the `!offers` arm"; it is the arm's actual population, and the two
# were different by 129.
EXPECT_NOMAT      = {"container": 177, "readonce": 129, "elided": 19, "dead": 90}   # container +3 (#[derive_rel_source] on a generic struct: pass/deem_derive_rel_source +2 deems (big over &Bag<i64>, keyed over &Two<i64>): big registers Bag's one relation, keyed both of Two's). PREVIOUSLY container +7: each deem over `s: &Shop` registers all three derived relations (2 deems x 3) + loud's one, each "already a buffer" (ADR 0020 §6 #[derive_rel_source]: +pass/deem_derive_rel_source (glob; the only new fixture; 3 deems over derived native relations: vip_total join+group, tag_names and loud scans)). readonce +4 (wql join-variable fix: +pass/deem_join_where_other_side (glob; the only new fixture; 4 deems: fill_a/fill_b DML inserts, own_at/cross_at joins), one per deem). elided +1 (tick_asc). deem ADR 0025 4b order check: +pass/deem_order_decl_lying_source_panics (the only new fixture; 1 deem, tick_asc over a native Iterator source declaring `order entry = key`: sort elided, refused notfwd, pulled by `.next()`; the debug-tier check text moved no other pin). PREVIOUSLY readonce +1 (tick_all), elided +1 (ded_all). deem M6.3 globals: +pass/deem_static_mut_family_native_one_module (the only new fixture; 2 deems: ded_all, a family scan ordered by its key, takes the direct door with the sort elided; tick_all, a native Iterator source, is refused (notfwd), read once, pulled by `.next()`). PREVIOUSLY ADR 0059 U3: +pass/deem_dml_unique_not_key and +pass/deem_dml_positional_not_pos, 3 DML statements each (per-fixture from their plan.err: unique_not_key +2 `already a buffer`, positional_not_pos +2 read once). PREVIOUSLY deem ADR 0048 R15: +pass/deem_source_count_no_order (glob; 2 aggregate queries over a hand-written Vec-returning source: 2 query outputs, 2 `already a buffer`, 2 group frames, 2 accumulators, 2 door refusals, first reason `aggregate`). PREVIOUSLY ADR 0042 E3 streaming DML: +pass/deem_dml_stream_insert (the only new fixture; 3 queries: copy and copy_up direct doors over the container source, read once; copy_sl refused, first reason slice). PREVIOUSLY ADR 0020 §4.3 slice 2, the bulk insert pipe: +pass/deem_dml_bulk_insert (6 deems: 2 direct doors, dump and dump_tags; 4 refused, first reason `slice` for __dml_restock, __dml_add and __dml_tag, `borrows` for dump_names, whose rows lend the value handle; the only new fixture; leave-one-out: without it the other 301 hold every pin). PREVIOUSLY ADR 0020 §4.3 str -> str map as a source and DML target: +pass/deem_dml_str_str (6 deems, no direct door: first reason `borrows` for the 5 whose rows lend the leaf's `&str` key or the value handle, `slice` for __dml_add; the only new fixture; per-fixture A/B against a 0a2bfb1ae build: every other fixture unmoved; leave-one-out: without it the other 300 hold every pin). PREVIOUSLY ADR 0020 §4.3 multimap `op entry.key ge/le`: pass/deem_multimap_source gains from_key, upto_key and between (3 deems, all direct doors over the ranged PairWalk); the only moved fixture (per-fixture A/B against an ec33ec418 build, every other fixture unmoved). PREVIOUSLY ADR 0020 §4.3 str-key map (Z-set) as a source and DML target: +pass/deem_dml_str_key (9 deems, no direct door: first reason `borrows` for the 8 whose rows lend the leaf's `&str` key (__dml_drop_low, __dml_double_from, __dml_set_one, __dml_rename, __dml_copy_upto, __dml_bump_one, __dml_clear_all, dump), `slice` for __dml_add; the only new fixture; leave-one-out: without it the other 299 hold every pin of this gate). PREVIOUSLY ADR 0020 §4.3 multimap DML target: +pass/deem_dml_multimap (7 deems: 3 direct doors, __dml_untag, __dml_clear_all and dump; 4 refused, first reason `fallible` for __dml_bump, __dml_rekey and __dml_copy_low (checked `+`) and `slice` for __dml_tag; the only new fixture; leave-one-out: without it the other 298 hold every pin of this gate). PREVIOUSLY ADR 0020 §4.3: +pass/deem_multimap_source (2 deems, both direct doors; the only new fixture; leave-one-out without it holds every pin): readonce +2. PREVIOUSLY ADR 0020 §4.3 DML slices 1b+1c: +pass/deem_dml_str_value (7 deems, the only new fixture; leave-one-out without it holds every pin): readonce +5. PREVIOUSLY ADR 0020 §4.3 DML slice 1a, leave-one-out over the two new fixtures: readonce +1 pass/deem_mut_container_param (1 deem, a `&mut` handle param read as a source), +6 pass/deem_dml_ordered_map (8 deems: 7 DML statements lowered to `__dml_<n>` queries + 1 dump; an insert whose query does not read its target is not handed it, so no target drain). PREVIOUSLY: readonce +1 deem_generic_source_rel_columns (leave-one-out); PREVIOUSLY ADR 0027 S5(d2): deem_direct_stream_reads_params (2 direct deems over a Canon FSE map, residual `where` reading params) + wql_join_named_key_eq (1 join deem on a PartialEq struct key, door refused: join); leave-one-out: without them the other 292 hold every pin: readonce +2 (the two direct-door scans); ADR 0033 I4: deem_circuit_rec_e2e +1; sort elision under any pinned nest + Option order keys (no other fixture's facts carry an elided sort): deem_merge_join_e2e mj_anti_sorted/hj_left_sorted (leave-one-out; the two newly elided sorts, each with its read-once base): readonce +2, elided +2; MST: container +8, dead +37 (originals every reader of which reads an adorned copy)   # rel cap 16: container +1, dead +8 (wql_rel_wide_e2e: wide_demand's p2..p9); dead: live rels, 25 rels the entry cannot reach (wql_rel_dead_e2e 2, and the mapping / gpath programs that received rels they do not read: wql_mapping_e2e, wql_mapping_consume_e2e, wql_gpath_magic_e2e, wql_mapping_rules_escape_e2e, wql_incr_eligibility_matrix);   # +6 #347 NDV consumer: wql_join_ndv_order_e2e (2 queries over 3 native sources, 4 nests each); E9c (recursive magic rule, MS_FALLIBLE): container 112 -> 114; E9b demand: container 96 -> 112 (+5 wql_rel_demand_e2e, +11 the magic rels' landings); E9a facts: container 92 -> 96 (wql_rel_fact_e2e); #353: container 85 -> 92, the 7 new queries; E8 #349: container 77 -> 85, the 8 queries of wql_gpath_magic_e2e ("already a buffer"); R-D: readonce 25 -> 26 (deem_batch_build_side_join); R-G: container 205 -> 121 (arm A) -> 76 (arm B); D7 #62: readonce 26 -> 27 (deem_emitted_struct_field_layout's one scan); S5-direct: readonce 27 -> 28 (deem_direct_stream_pull's one scan — the SAME query that moves EXPECT_FIXTURES/OUTQ/OUTHEAD, counted once per pin); V2-M1: readonce 28 -> 29 (deem_direct_fallible_buffered's one scan, same rule)
# ADR 0025 R-G (FACT O) — the fixpoint accumulator. Measured at G2 in
# `criterion1_materialization_instrument.sh` on the emitter-only tree, BEFORE
# the head was classified anywhere: 84 unclassified `fixpoint accumulator`
# lines, against 84 `let mut __rfa_<r>: Vec<…> = Vec::<…>::new()` landings.
EXPECT_FPACC      = 234   # ADR 0033 I5 (the compiled tier deleted; A/B per fixture against a 03172d191 build, whose own gate holds every old pin once deem_circuit_f64_out_e2e — added there unpinned — is left out): untouched fixtures only LOSE lines, all of the deleted tier (handle epoch/apply/retract fns, the DRed od/incr SCC driver copies), plus 11 circuit translated->gap (c28914f24's representative-row gap); split as untouched / 8 deleted DRed fixtures / 13 ports / new deem_circuit_rederived_refusals_e2e / f64_out: fixpoint accumulator 0/-10/0/+4/0; PREVIOUSLY ADR 0033 I9: deem_circuit_explain_e2e (6 deems, 5 recursive SCCs, one a min; its own facts: OUTQ +6, OUTR +1, FPACC +7, Arrange/index +27, hash +9, query output +6, refused +6 all fallible, derived frontier +19, frontier +15, novelty lattice / roster +1, novelty set +18, over-deletion +4, rel dedup +1); ADR 0033 I7 lattice: deem_circuit_lattice_e2e + deem_circuit_lattice_negcycle (4 lattice deems, leave-one-out: without them only RCRUN moves) +4: one accumulator per recursive min/max rel; ADR 0033 I6: deem_circuit_recompute_e2e (3 deems, its own facts) +3: p, d, d — one accumulator per recursive rel; ADR 0033 I4: deem_circuit_rec_e2e +14, ports +2; ADR 0033 I2 deem_circuit_matrix + deem_circuit_linear_e2e (leave-one-out: the other 274 hold every pin); subsume: deem_subsume_e2e + deem_subsume_rec_e2e (leave-one-out: the other 260 hold every pin): +4; eqrel: deem_eqrel_e2e (5 deems) + wql_rel_fact_e2e (e) (leave-one-out: the other 258 hold every pin): +13; deem_rel_left_join_e2e (+1 fixture; the other 254 hold every pin): +1; deem_local_item_e2e (+1 fixture; the other 251 hold every pin): +1; outer join + recursive-SCC aggregates + #744 (+6 fixtures, leave-one-out; the other 245 hold every pin): rel_group_in_cycle +1, rel_lattice_mutual +2: +3; multi-key recursive aggregates (+1 fixture wql_rel_lattice_multikey_e2e: dist — one recursive lattice rel keyed by (node, mode), one hash-joined step, order by; every other fixture's gen + trace byte-identical): +1; lattice over str / Ord + Copy (+1 fixture wql_rel_lattice_ord_e2e: least_tag, top_lvl — two recursive lattice rels, one hash-joined step each, order by; every other fixture's gen + trace byte-identical): +2; recursive min/max over any integer/bool (+1 fixture wql_rel_lattice_u64_e2e: dist — one recursive lattice rel, one hash-joined step, order by; every other fixture's gen + trace byte-identical): +1; ADR 0031 R4.1 (+4 fixtures wql_rel_col_{u64,u128,user_type,literal_type}_e2e; every other fixture's gen + trace byte-identical): u128 1, user_type 1: +2; wql_rel_scc_hoist_e2e (ADR 0031 R7.2: one query; one recursive SCC with one hash-joined step over a slice param): +1: +1; wql_core_shapes (ADR 0031 R0: 8 deems, one per surface shape): +1; wql_rel_sips_edge_e2e (4 queries, demand through a traversal; control: without it every pin holds): +6; wql_chain_wide_e2e + wql_agg_wide_e2e + wql_ty_dict_wide_e2e (8 queries; control: without them every pin holds): +2; MST (magic sets by SIPS): +50 — recursive rels read bound are adorned copies `R__b<cols>` with their own magic rels, originals dead, non-recursive rels read whole; +1 fixture wql_rel_sips_e2e; rel cap 16: +7 wql_rel_wide_e2e (2 queries, 12 and 10 rels); live rels: -5 wql_rel_dead_e2e (two queries, five rels); -5 the recursive rels of mapping/gpath programs whose entry reads none of them (MG_DEAD: no accumulator); E9e propagation: +5 wql_rel_demand_chain_e2e (3 queries), +2 one program each in wql_mapping_generic_e2e and wql_ontology_showcase_e2e that propagation now reaches; E9d join-key seeds: +1 wql_rel_demand_e2e reach_starts (one query); E9c (recursive magic rule, MS_FALLIBLE): +5 wql_rel_demand_e2e +4 queries (reach_rl_all, anc, reach_wide, div_guard); existing programs unchanged (measured against LOGOS_DEEM_NO_DEMAND=moving); E9b demand: +6 wql_rel_demand_e2e; E9a facts: +1 wql_rel_fact_e2e (rel r); #353: +1 wql_mapping_rules_escape_e2e s_bs (its fused `__reach_g`); E8 #349: +9 wql_gpath_magic_e2e (its 9 recursive rels); task #85: 84 -> 85
EXPECT_RCRUN      = 1   # ADR 0033 I7 lattice: p2/p3 of deem_circuit_recompute_e2e move to nested lattice (facts `rule=nested lattice=[d]`), only p1's subsume re-runs; ADR 0033 I6: deem_circuit_recompute_e2e — p1 re-runs p, p2 and p3 re-run d (facts `runs=[…]`), each a second `__rfa_<r>` landing in the circuit step
# ADR 0025 §8 — THE GROUP FRAME, PINNED PER FAMILY AND NOT AS ONE TOTAL. The
# four have different consumers and different lives (`__g_cnt` exists for `avg`,
# `__g_row` for the representative class), so one number would let a family
# vanish while another grew — which is precisely how `elided` used to hide
# inside `readonce`.
EXPECT_FRAME      = {"gkey": 232, "gacc": 328,  # gkey/gacc +1: vip_total (ADR 0020 §6 #[derive_rel_source]: +pass/deem_derive_rel_source (glob; the only new fixture; 3 deems over derived native relations: vip_total join+group, tag_names and loud scans)). PREVIOUSLY deem ADR 0048 R15: +pass/deem_source_count_no_order (glob; 2 aggregate queries over a hand-written Vec-returning source: 2 query outputs, 2 `already a buffer`, 2 group frames, 2 accumulators, 2 door refusals, first reason `aggregate`). PREVIOUSLY ADR 0033 I5 (the compiled tier deleted; A/B per fixture against a 03172d191 build, whose own gate holds every old pin once deem_circuit_f64_out_e2e — added there unpinned — is left out): untouched fixtures only LOSE lines, all of the deleted tier (handle epoch/apply/retract fns, the DRed od/incr SCC driver copies), plus 11 circuit translated->gap (c28914f24's representative-row gap); split as untouched / 8 deleted DRed fixtures / 13 ports / new deem_circuit_rederived_refusals_e2e / f64_out: group frame -2/-8/+2/+3/+2 (untouched -2: wql_rel_group_in_cycle_e2e, its SCC body was emitted 3x, one-shot + incr + od driver); accumulator -2/-8/+2/+3/+5 = 0; PREVIOUSLY  ADR 0033 D5 (f64 sum/avg canonical, exact int avg; A/B of the facts against a HEAD build: the corpus with only the three new fixtures' facts reproduces this run's census exactly, every other fixture unmoved): deem_circuit_fsum_e2e (5 group deems: OUTQ +9, Arrange/hash/index +1, gkey +5, gacc +6, gcnt +3, incsnap +4, qout +5, refused +5 = aggregate +5, epoch frames +13, __ep +13 / wrappers +4) + deem_agg_order_free_e2e (6 one-shot group deems, one rel: OUTQ +10, OUTR/rls/dedup/rel seam +1, Arrange/hash/index +1, gkey +6, gacc +6, gcnt +3, incsnap +4, qout +6, refused +6 = aggregate +5 + notfwd +1, epoch frames +12, __ep +12 / wrappers +4) + wql_el_avg_fsum_exact (no deem; fixtures +1); PREVIOUSLY ADR 0033 I4: deem_circuit_rec_e2e gkey +3, gacc +3 (r2 / r9 group frames); ADR 0033 I3 min/max: deem_circuit_minmax_e2e (6 group deems: OUTQ +10 = query output +6, isnap output +4, frame +6/+10, Arrange/hash/index/perm +1 (m4's join), refused/aggregate +6, apply group frame +15, multiplicity +5, stored side +10, __ap +30, _apply +4 (m1 m2 m4 m6)); per-fixture plan tally: deem_incr_join_e2e, wql_incr_retract_two_ways (ported to step, handles still emitted) and matrix q_min move none: ADR 0033 I2 S6: deem_circuit_str_e2e (14 deems: str keys and outputs owned, rows rebuilt from refs: OUTQ +14, Arrange/hash/index +4, frame +4/+5, OUTHEAD +13, distinct carrier +1, refused +14 = aggregate +4, borrows +2, distinct +1, join +7; dumps +1, nb/slicestream +18, circuit-delta +60, walks +32 = internal +24, field +8) + the S6 ports by leave-one-out (wql_agg_wide_int_arg_e2e, wql_group_tuple_key_e2e, wql_incr_retract_footprint_identity, deem_local_item_e2e on step; footprint's namq moved to deem_circuit_row_noeq_fail, not in the corpus: OUTQ -2, OUTHEAD -1, frame/acc -1, isnap output -1, refused/aggregate -1, apply group frame -3, stored side -2, __ap -5, _apply -1, nb/slicestream -1; step's RetractAbsent walk of each d.<src> and the ported circuits: circuit-delta +107, walks +8 = internal +9, param -1): gkey +3, gacc +4; ADR 0033 I2 traversal steps: deem_circuit_trav_e2e (8 traversal deems: linear, anti and outer Trav nodes; Trav flat-maps the input delta, so circuit-delta .next() grows with it) + matrix q_trav/q_atrav/q_otrav (3 refused shapes; leave-one-out: without the fixture only the three queries' own lines move: OUTQ +3, OUTHEAD +3, REFUSED +3, join +3, nb/slicestream +3, walks_field +3): gkey +1, gacc +2; ADR 0033 I2 outer joins: deem_circuit_outer_e2e (6 left-join deems; Outer reads the Probe and Anti delta Z-sets, so circuit-delta .next() grows with it) + matrix q_full/q_lrel (2 refused shapes; leave-one-out: without the fixture only q_full/q_lrel's own lines move: OUTQ +2, OUTR +1, ARRANGE/HASHJOIN/INDEX +2, REFUSED +2, join +2, rel dedup +1, walks_fixpoint +1, walks_param +2): gkey +1, gacc +2; ADR 0033 I2 S5 deem_circuit_group_e2e (6 group deems; leave-one-out: without it the other 279 hold every pin): gkey +6, gacc +8; ADR 0033 I2 deem_circuit_matrix + deem_circuit_linear_e2e (leave-one-out: the other 274 hold every pin); wql_group_tuple_key_e2e (new `skeys` deem — group by (shop, year), count+sum, a slice door refused on `aggregate`; the incremental handle moved off the str tuple key, refused for a handle): +1 gkey, +2 gacc; deem_minmax_builtin_e2e (6 queries; leave-one-out: the other 262 hold every pin): +1; eqrel: deem_eqrel_e2e (5 deems) + wql_rel_fact_e2e (e) (leave-one-out: the other 258 hold every pin): +2; ADR 0026 F9 deem_merge_join_e2e (12 queries; leave-one-out: the other 258 hold every pin): +2; deem_full_join_group_e2e + wql_incr_eligibility_matrix::no_join_outer (each re-derived leave-one-out; the other 255 hold every pin): +8; wql_group_many_keys_e2e (+1 fixture; the other 253 hold every pin): +7; deem_local_item_e2e (+1 fixture; the other 251 hold every pin): +1; outer join + recursive-SCC aggregates + #744 (+6 fixtures, leave-one-out; the other 245 hold every pin): left_join +1, column_option_group +2, rel_group_in_cycle +3: +6; #348/#322c (+2 fixtures: deem_source_size_asked_once joined/scanned, deem_source_option_col_e2e all/per_note/same_note — 5 queries over hand-written sources, 2 joins, 1 group; every other fixture's gen + trace byte-identical): +1; #322 + ADR 0026 F1/F8 (+4 fixtures: deem_source_wide_e2e at3/from2/per_who/cities/big, deem_source_unique_e2e owed, deem_source_unique_violated_abort owed, deem_conj_pushdown_e2e range_ok/ok_at/both/none — 11 queries over hand-written sources; deem_cross_domain_join + deem_three_domain_join: the HashMap side now a unique index, one bucket loop each gone; every other fixture's gen + trace byte-identical): +1; stratified aggregate rels (+1 fixture wql_rel_group_e2e: per_region, top, per_year — five one-shot rels, four grouping bodies (one joined, one tuple-keyed beside a plain body), order by; every other fixture's gen + trace byte-identical): +6; tuple index key.N (+1 fixture wql_tuple_index_e2e: q — one grouped query, sum, having, order by; every other fixture's gen + trace byte-identical): +1; tuple group keys (+1 fixture wql_group_tuple_key_e2e: by_ry — grouped, having, order by; keys — grouped, an incremental handle with retraction; every other fixture's gen + trace byte-identical): +4; ADR 0031 R4.1 (+4 fixtures wql_rel_col_{u64,u128,user_type,literal_type}_e2e; every other fixture's gen + trace byte-identical): u64 q (count, min, max): +3; wql_core_shapes (ADR 0031 R0: 8 deems, one per surface shape): +2; wql_chain_wide_e2e + wql_agg_wide_e2e + wql_ty_dict_wide_e2e (8 queries; control: without them every pin holds): +11; wql_incr_epoch_atomic_e2e: +1 gkey / +3 gacc / +1 gcnt (one grouped query `tot`, count/sum/avg, insert-only); named-field identity: +2 wql_incr_retract_footprint_identity (nm2q, tagq); whole-row retraction identity: +2 wql_incr_retract_footprint_identity (fltq, namq: two new grouped queries); +1 each wql_uda_narrow_ret_e2e (E4.4)
                      # 2026-10-02 wql_named_key_e2e: `group by l.sku` (Vec<Sku>)
                     "gcnt": 22, "grow": 15}   # grow +1: vip_total's group (ADR 0020 §6 #[derive_rel_source]: +pass/deem_derive_rel_source (glob; the only new fixture; 3 deems over derived native relations: vip_total join+group, tag_names and loud scans)). PREVIOUSLY ADR 0033 I5: gcnt f64_out +1, new +1; grow ports +2 (wql_incr_eligibility_matrix no_rowsel_rel/no_rowsel_order)
# ── ADR 0025 R-B — THE OUTPUT SEAM (FACT J) ─────────────────────────────────
# The query output was the criterion-1 worklist's largest class (650 bindings,
# unowned) and had no plan node at all. R-B2 gave it one — FIVE heads, not one,
# because the artifact answers five ways and R-B0 measured every one by fire
# count at the emitter BEFORE the node existed:
#
#   477  query output                    plain landing
#    16  query output bounded by limit   `__out.len()` IS the limit guard operand
#     5  query output distinct carrier   the landing IS the dedup structure
#   107  incremental snapshot output     `_snapshot`; no `_stream` door of its own
#   ---  ------------------------------
#   605  == `let mut __out:` bindings    (the QUERY-OUTPUT class)
#    45  rel result                      == `let mut __rout:` bindings
#
# ⚠ THE SPLIT AT 605/45 IS R-B1 AND IT IS WHY THIS PIN CAN EXIST. Before it the
# rel one-shot's landing was also `__out`, so one name held two identities and
# an owner claimed for it would have over-credited 45 rel results as query
# outputs — the same name-only-key defect §1 records against `__rel_*`. The
# rename made the artifact side separable, and only then was the plan side worth
# stating.
#
# ⚠ WHY BOTH NUMBERS AND THE PER-FIXTURE EQUALITY, and not just the totals: the
# totals move with the corpus (one added query moves 605), while the EQUALITY
# does not — it is the FACT B/C/H pattern, "the plan names exactly what the
# artifact builds". A stage that emits a landing without a node, or a node
# without a landing, is red per fixture even if the two errors cancel in the
# total. The totals are here so that a corpus that quietly SHRANK is also red.
EXPECT_OUTQ       = 1003  # +1 (ADR 0020 ctas: +pass/deem_ctas, one deem `insert into`). PREVIOUSLY +2, one per deem (#[derive_rel_source] on a generic struct: pass/deem_derive_rel_source +2 deems (big, keyed)). PREVIOUSLY +3, one per deem (ADR 0020 §6 #[derive_rel_source]: +pass/deem_derive_rel_source (glob; the only new fixture; 3 deems over derived native relations: vip_total join+group, tag_names and loud scans)). PREVIOUSLY +2. join-side access path + self-join fix: pass/deem_join_where_other_side +2 deems (self_at, self_at_y: `a` read twice, so materialized + drained, arranged, hash-joined, never narrowed); a control with plan_narrow_sides off moved only cross_at's `b` plan line in the glob corpus. PREVIOUSLY +4. wql join-variable fix: +pass/deem_join_where_other_side (glob; the only new fixture; 4 deems: fill_a/fill_b DML inserts, own_at/cross_at joins), one per deem. PREVIOUSLY +1. ADR 0020 §10 step 4: +pass/deem_ingest_dense (the only new fixture; 1 deem, __dml_restock, a DML query over a slice: 1 query output, refused, first reason `slice`). PREVIOUSLY +1. deem ADR 0025 4b order check: +pass/deem_order_decl_lying_source_panics (the only new fixture; 1 deem, tick_asc over a native Iterator source declaring `order entry = key`: sort elided, refused notfwd, pulled by `.next()`; the debug-tier check text moved no other pin). PREVIOUSLY +2, one per deem. deem M6.3 globals: +pass/deem_static_mut_family_native_one_module (the only new fixture; 2 deems: ded_all, a family scan ordered by its key, takes the direct door with the sort elided; tick_all, a native Iterator source, is refused (notfwd), read once, pulled by `.next()`). PREVIOUSLY ADR 0059 U3: +pass/deem_dml_unique_not_key and +pass/deem_dml_positional_not_pos, 3 DML statements each (per-fixture from their plan.err: 3 query outputs each, +6). PREVIOUSLY ADR 0059 R1a: +2: claim 7 `qc` of pass/wql_join_order_key_fidelity_e2e (a `char` key: one refused join, first reason join); pass/wql_generic_alias_column_as_int (glob, squeue row closed: one slice query, first reason slice) (leave-one-out over a facts copy: without qc, and without the alias fixture, each moves only its own lines). PREVIOUSLY type_decl_kind: +4 (pass/wql_imported_enum_struct_column_e2e and wql_alias_and_ordering_column_e2e, 2 slice queries each). PREVIOUSLY deem ADR 0048 R15: +pass/deem_source_count_no_order (glob; 2 aggregate queries over a hand-written Vec-returning source: 2 query outputs, 2 `already a buffer`, 2 group frames, 2 accumulators, 2 door refusals, first reason `aggregate`). PREVIOUSLY deem `()` in EL: fail/wql_tuple_empty_fail RENAMED to pass/wql_tuple_unit (2 queries over a slice, both refused the door: first reasons slice 1, fallible 1 — `p.a * 2` can overflow). PREVIOUSLY ADR 0042 E3 streaming DML: +pass/deem_dml_stream_insert (the only new fixture; 3 queries: copy and copy_up direct doors over the container source, read once; copy_sl refused, first reason slice). PREVIOUSLY ADR 0020 §4.3 slice 2, the bulk insert pipe: +pass/deem_dml_bulk_insert (6 deems: 2 direct doors, dump and dump_tags; 4 refused, first reason `slice` for __dml_restock, __dml_add and __dml_tag, `borrows` for dump_names, whose rows lend the value handle; the only new fixture; leave-one-out: without it the other 301 hold every pin). PREVIOUSLY ADR 0020 §4.3 str -> str map as a source and DML target: +pass/deem_dml_str_str (6 deems, no direct door: first reason `borrows` for the 5 whose rows lend the leaf's `&str` key or the value handle, `slice` for __dml_add; the only new fixture; per-fixture A/B against a 0a2bfb1ae build: every other fixture unmoved; leave-one-out: without it the other 300 hold every pin). PREVIOUSLY ADR 0020 §4.3 multimap `op entry.key ge/le`: pass/deem_multimap_source gains from_key, upto_key and between (3 deems, all direct doors over the ranged PairWalk); the only moved fixture (per-fixture A/B against an ec33ec418 build, every other fixture unmoved). PREVIOUSLY ADR 0020 §4.3 str-key map (Z-set) as a source and DML target: +pass/deem_dml_str_key (9 deems, no direct door: first reason `borrows` for the 8 whose rows lend the leaf's `&str` key (__dml_drop_low, __dml_double_from, __dml_set_one, __dml_rename, __dml_copy_upto, __dml_bump_one, __dml_clear_all, dump), `slice` for __dml_add; the only new fixture; leave-one-out: without it the other 299 hold every pin of this gate). PREVIOUSLY ADR 0020 §4.3 multimap DML target: +pass/deem_dml_multimap (7 deems: 3 direct doors, __dml_untag, __dml_clear_all and dump; 4 refused, first reason `fallible` for __dml_bump, __dml_rekey and __dml_copy_low (checked `+`) and `slice` for __dml_tag; the only new fixture; leave-one-out: without it the other 298 hold every pin of this gate). PREVIOUSLY ADR 0020 §4.3: +pass/deem_multimap_source (2 deems, both direct doors; the only new fixture; leave-one-out without it holds every pin): +2. PREVIOUSLY ADR 0020 §4.3 DML slices 1b+1c: +pass/deem_dml_str_value (7 deems, the only new fixture; leave-one-out without it holds every pin): +7. PREVIOUSLY ADR 0020 §4.3 DML slice 1a, leave-one-out over the two new fixtures: +1 pass/deem_mut_container_param (1 deem, a `&mut` handle param read as a source), +8 pass/deem_dml_ordered_map (8 deems: 7 DML statements lowered to `__dml_<n>` queries + 1 dump; an insert whose query does not read its target is not handed it, so no target drain). PREVIOUSLY deem_circuit_keyed_anti_e2e (4 deems; leave-one-out holds this pin). PREVIOUSLY ADR 0033 I5 (the compiled tier deleted; A/B per fixture against a 03172d191 build, whose own gate holds every old pin once deem_circuit_f64_out_e2e — added there unpinned — is left out): untouched fixtures only LOSE lines, all of the deleted tier (handle epoch/apply/retract fns, the DRed od/incr SCC driver copies), plus 11 circuit translated->gap (c28914f24's representative-row gap); split as untouched / 8 deleted DRed fixtures / 13 ports / new deem_circuit_rederived_refusals_e2e / f64_out: incremental snapshot output -96/-8/-34/0/0 (the head is gone), query output 0/-8/+2/+3/+3, distinct carrier f64_out +1; PREVIOUSLY ADR 0033 D5 (f64 sum/avg canonical, exact int avg; A/B of the facts against a HEAD build: the corpus with only the three new fixtures' facts reproduces this run's census exactly, every other fixture unmoved): deem_circuit_fsum_e2e (5 group deems: OUTQ +9, Arrange/hash/index +1, gkey +5, gacc +6, gcnt +3, incsnap +4, qout +5, refused +5 = aggregate +5, epoch frames +13, __ep +13 / wrappers +4) + deem_agg_order_free_e2e (6 one-shot group deems, one rel: OUTQ +10, OUTR/rls/dedup/rel seam +1, Arrange/hash/index +1, gkey +6, gacc +6, gcnt +3, incsnap +4, qout +6, refused +6 = aggregate +5 + notfwd +1, epoch frames +12, __ep +12 / wrappers +4) + wql_el_avg_fsum_exact (no deem; fixtures +1); PREVIOUSLY: +deem_generic_source_rel_columns (1 deem over a generic OrderedMapSource impl; leave-one-out: without it the other 294 hold every pin): +1; PREVIOUSLY ADR 0027 S5(d2): deem_direct_stream_reads_params (2 direct deems over a Canon FSE map, residual `where` reading params) + wql_join_named_key_eq (1 join deem on a PartialEq struct key, door refused: join); leave-one-out: without them the other 292 hold every pin: +3; ADR 0033 I9: deem_circuit_explain_e2e (6 deems, 5 recursive SCCs, one a min; its own facts: OUTQ +6, OUTR +1, FPACC +7, Arrange/index +27, hash +9, query output +6, refused +6 all fallible, derived frontier +19, frontier +15, novelty lattice / roster +1, novelty set +18, over-deletion +4, rel dedup +1); ADR 0033 I7 lattice: deem_circuit_lattice_e2e + deem_circuit_lattice_negcycle (4 lattice deems, leave-one-out: without them only RCRUN moves) +4; ADR 0033 I6: deem_circuit_recompute_e2e (3 deems, its own facts) +3; ADR 0033 I4: deem_circuit_rec_e2e +12, ports +2; ADR 0033 I3 min/max: deem_circuit_minmax_e2e (6 group deems: OUTQ +10 = query output +6, isnap output +4, frame +6/+10, Arrange/hash/index/perm +1 (m4's join), refused/aggregate +6, apply group frame +15, multiplicity +5, stored side +10, __ap +30, _apply +4 (m1 m2 m4 m6)); per-fixture plan tally: deem_incr_join_e2e, wql_incr_retract_two_ways (ported to step, handles still emitted) and matrix q_min move none: ADR 0033 I2 S6: deem_circuit_str_e2e (14 deems: str keys and outputs owned, rows rebuilt from refs: OUTQ +14, Arrange/hash/index +4, frame +4/+5, OUTHEAD +13, distinct carrier +1, refused +14 = aggregate +4, borrows +2, distinct +1, join +7; dumps +1, nb/slicestream +18, circuit-delta +60, walks +32 = internal +24, field +8) + the S6 ports by leave-one-out (wql_agg_wide_int_arg_e2e, wql_group_tuple_key_e2e, wql_incr_retract_footprint_identity, deem_local_item_e2e on step; footprint's namq moved to deem_circuit_row_noeq_fail, not in the corpus: OUTQ -2, OUTHEAD -1, frame/acc -1, isnap output -1, refused/aggregate -1, apply group frame -3, stored side -2, __ap -5, _apply -1, nb/slicestream -1; step's RetractAbsent walk of each d.<src> and the ported circuits: circuit-delta +107, walks +8 = internal +9, param -1): +12; ADR 0033 I2 traversal steps: deem_circuit_trav_e2e (8 traversal deems: linear, anti and outer Trav nodes; Trav flat-maps the input delta, so circuit-delta .next() grows with it) + matrix q_trav/q_atrav/q_otrav (3 refused shapes; leave-one-out: without the fixture only the three queries' own lines move: OUTQ +3, OUTHEAD +3, REFUSED +3, join +3, nb/slicestream +3, walks_field +3): +11; ADR 0033 I2 outer joins: deem_circuit_outer_e2e (6 left-join deems; Outer reads the Probe and Anti delta Z-sets, so circuit-delta .next() grows with it) + matrix q_full/q_lrel (2 refused shapes; leave-one-out: without the fixture only q_full/q_lrel's own lines move: OUTQ +2, OUTR +1, ARRANGE/HASHJOIN/INDEX +2, REFUSED +2, join +2, rel dedup +1, walks_fixpoint +1, walks_param +2): +8; ADR 0033 I2 S5c deem_circuit_usum_e2e (3 unsigned-sum group deems; leave-one-out: without it the other 281 hold every pin): +5; ADR 0033 I2 S5b envelope: deem_circuit_env_e2e (6 envelope deems) + matrix q_lim/q_dord (leave-one-out: without the fixture only q_lim/q_dord's own lines move): +7; ADR 0033 I2 S5 deem_circuit_group_e2e (6 group deems; leave-one-out: without it the other 279 hold every pin): +10; ADR 0033 I2 S4 rels deem_circuit_rel_e2e (6 deems over non-recursive rels; leave-one-out: without it the other 278 hold every pin): +6; ADR 0033 I2 S4 deem_circuit_set_e2e (6 deems: 3 anti-joins, 3 distinct; leave-one-out: without it the other 277 hold every pin): +6; ADR 0033 I2 S3b deem_circuit_join_e2e (+jtag/jlt one-shot deems; facts per fixture: the circuit delta loops live only in the three deem_circuit_* fixtures): +2; ADR 0033 I2 S3 deem_circuit_join_e2e (4 join deems; leave-one-out: without it the other 276 hold every pin): +4; ADR 0033 I2 deem_circuit_matrix + deem_circuit_linear_e2e (leave-one-out: the other 274 hold every pin); wql_join_tree_key_e2e (the first JS_TREE fixture): +1; wql_group_tuple_key_e2e (new `skeys` deem — group by (shop, year), count+sum, a slice door refused on `aggregate`; the incremental handle moved off the str tuple key, refused for a handle): +1; deem_pow_e2e (pow builtin, 4 deems; leave-one-out: no other fixture moves): +4; deem_to_number_e2e (to_number + shift fallibility, 9 queries/rels; leave-one-out: no other fixture moves): +4; sort elision under any pinned nest + Option order keys (no other fixture's facts carry an elided sort): deem_merge_join_e2e mj_anti_sorted/hj_left_sorted/hj_full_sorted (leave-one-out): +3, deem_order_option_e2e (order by an Option key): +4; anti/left merge (deem_merge_join_e2e mj_anti, mj_anti_resid, mj_left; no other fixture admits a merge): +3; merge under order by (deem_merge_join_e2e mj_sorted/mj_order, deem_merge_join_memoria_e2e (g); no other fixture's facts carry a merge or an elided join sort): +2; deem_full_join_stream_e2e (the MG_FULL_PASS drain; leave-one-out: without it only the new ground's witness goes missing): +1; deem_bitwise_e2e (7 queries; the shift's checked amount makes one door fallible; leave-one-out: the other fixtures hold every pin): +7; deem_str_functors_e2e (3 queries; leave-one-out: the other fixtures hold every pin): +3; wql_domain_layer_blob_str_plus_e2e (fail -> pass; leave-one-out: the other fixtures hold every pin): +1; wql_join_literal_key_e2e + deem_merge_join_memoria_e2e (e)(f) (leave-one-out: without the new fixture the rest is mj3/mjh; the other 264 hold every pin): +5; deem_str_concat_e2e + deem_merge_join_memoria_e2e (leave-one-out: the other 263 hold every pin): +8; deem_minmax_builtin_e2e (6 queries; leave-one-out: the other 262 hold every pin): +7; subsume: deem_subsume_e2e + deem_subsume_rec_e2e (leave-one-out: the other 260 hold every pin): +8; eqrel: deem_eqrel_e2e (5 deems) + wql_rel_fact_e2e (e) (leave-one-out: the other 258 hold every pin): +6; ADR 0026 F9 deem_merge_join_e2e (12 queries; leave-one-out: the other 258 hold every pin): +12; ADR 0026 F6 deem_btreemap_order_e2e (7 queries; leave-one-out: the other 257 hold every pin but deem_btreemap_source's 4 queries, now streamed off BTreeRows): +7; deem_full_join_group_e2e + wql_incr_eligibility_matrix::no_join_outer (each re-derived leave-one-out; the other 255 hold every pin): +7; deem_rel_full_join_e2e (+1 fixture; the other 255 hold every pin): +2; deem_rel_left_join_e2e (+1 fixture; the other 254 hold every pin): +3; wql_group_many_keys_e2e (+1 fixture; the other 253 hold every pin): +4; wql_pred_forms_e2e (+1 fixture; the other 252 hold every pin): +9; deem_local_item_e2e (+1 fixture; the other 251 hold every pin): +8; outer join + recursive-SCC aggregates + #744 (+6 fixtures, leave-one-out; the other 245 hold every pin): full_join +2, left_join +6, rel_generic_col +2, column_option_group +2, rel_group_in_cycle +1, rel_lattice_mutual +1: +14; #348/#322c (+2 fixtures: deem_source_size_asked_once joined/scanned, deem_source_option_col_e2e all/per_note/same_note — 5 queries over hand-written sources, 2 joins, 1 group; every other fixture's gen + trace byte-identical): +5; #322 + ADR 0026 F1/F8 (+4 fixtures: deem_source_wide_e2e at3/from2/per_who/cities/big, deem_source_unique_e2e owed, deem_source_unique_violated_abort owed, deem_conj_pushdown_e2e range_ok/ok_at/both/none — 11 queries over hand-written sources; deem_cross_domain_join + deem_three_domain_join: the HashMap side now a unique index, one bucket loop each gone; every other fixture's gen + trace byte-identical): +11; stratified aggregate rels (+1 fixture wql_rel_group_e2e: per_region, top, per_year — five one-shot rels, four grouping bodies (one joined, one tuple-keyed beside a plain body), order by; every other fixture's gen + trace byte-identical): +3; tuple index key.N (+1 fixture wql_tuple_index_e2e: q — one grouped query, sum, having, order by; every other fixture's gen + trace byte-identical): +1; multi-key recursive aggregates (+1 fixture wql_rel_lattice_multikey_e2e: dist — one recursive lattice rel keyed by (node, mode), one hash-joined step, order by; every other fixture's gen + trace byte-identical): +1; tuple group keys (+1 fixture wql_group_tuple_key_e2e: by_ry — grouped, having, order by; keys — grouped, an incremental handle with retraction; every other fixture's gen + trace byte-identical): +3; lattice over str / Ord + Copy (+1 fixture wql_rel_lattice_ord_e2e: least_tag, top_lvl — two recursive lattice rels, one hash-joined step each, order by; every other fixture's gen + trace byte-identical): +2; recursive min/max over any integer/bool (+1 fixture wql_rel_lattice_u64_e2e: dist — one recursive lattice rel, one hash-joined step, order by; every other fixture's gen + trace byte-identical): +1; #737 (+1 fixture wql_whole_row_select_e2e: far, first_far, adults; every other fixture's gen + trace byte-identical): far, adults (first_far lands an Option): +2; ADR 0031 R4.5a (+1 fixture wql_const_typed_e2e: q, capped — two filtered scans; every other fixture's gen + trace byte-identical): 2 queries: +2; ADR 0031 R4.4 (+1 fixture wql_wide_lit_e2e: tops, high, seeded; every other fixture's gen + trace byte-identical): 3 queries: +3; ADR 0031 R4.1 (+4 fixtures wql_rel_col_{u64,u128,user_type,literal_type}_e2e; every other fixture's gen + trace byte-identical): u64 3, u128 1, user_type 1, literal 1: +6; wql_rel_scc_hoist_e2e (ADR 0031 R7.2: one query; one recursive SCC with one hash-joined step over a slice param): +1: +1; wql_rexpr_opt_ir rewritten through the surface (ADR 0031 R6.5: 6 deems; t_filtered is a scan over a slice param): +1; wql_core_shapes (ADR 0031 R0: 8 deems, one per surface shape): +6; wql_ctr_point_parity (one point-probe query, one direct door; #362): +1; wql_ctr_col_hoist + wql_mapping_wide_e2e (#341); control: without them every pin holds: +5; wql_known_names_e2e (one query): +1; wql_rel_sips_edge_e2e (4 queries, demand through a traversal; control: without it every pin holds): +4; wql_params_wide_e2e (one query, 70 parameters): +1; wql_chain_wide_e2e + wql_agg_wide_e2e + wql_ty_dict_wide_e2e (8 queries; control: without them every pin holds): +8; wql_step_many_terms_e2e (two joins, an 18-term on): +2; MST (magic sets by SIPS): +9 — recursive rels read bound are adorned copies `R__b<cols>` with their own magic rels, originals dead, non-recursive rels read whole; +1 fixture wql_rel_sips_e2e; rel sets: +1 wql_rel_many_e2e (one query, 70 rels); dynamic registry: +1 wql_rel_wide_e2e `long` (one query, 20 rels); rel cap 16: +2 wql_rel_wide_e2e (2 queries, 12 and 10 rels); live rels: +2 wql_rel_dead_e2e (two queries, five rels); wql_order_pred_base_e2e: +2 (two queries: a step `on` reading one side only, `order by`); wql_loop_join_order_e2e: +3 (three queries: a loop join under `order by`, asc/desc/limit); wql_order_undecided_step_e2e: +1 (one query: two keyed joins and a traversal, `order by`); wql_incr_epoch_atomic_e2e: +2 (one grouped query `tot`, count/sum/avg, insert-only); named-field identity: +4 wql_incr_retract_footprint_identity (nm2q, tagq); whole-row retraction identity: +4 wql_incr_retract_footprint_identity (fltq, namq: two new grouped queries); E9e propagation: +3 wql_rel_demand_chain_e2e (3 queries); E9d join-key seeds: +1 wql_rel_demand_e2e reach_starts (one query); +2 #347 NDV consumer: wql_join_ndv_order_e2e (2 queries over 3 native sources, 4 nests each); merge of origin/main (#726): +1 deem_source_distinct (one filter query over a hand-written source, as main attributed it); E9c (recursive magic rule, MS_FALLIBLE): +4 wql_rel_demand_e2e +4 queries (reach_rl_all, anc, reach_wide, div_guard); existing programs unchanged (measured against LOGOS_DEEM_NO_DEMAND=moving); E9b demand: +6 wql_rel_demand_e2e; E9a facts: +4 wql_rel_fact_e2e; #353: +6 wql_str_lit_escape_e2e, +1 wql_mapping_rules_escape_e2e s_bs; E8 #349: +8 wql_gpath_magic_e2e (8 queries); (E4.5: wql_udf_wide_ret_e2e (+1 fixture, 2 queries: a u64 projection, an `order by` a u64 UDF key); (E4.4: wql_comprehension_typed_e2e (1 query, sel_prelude) + wql_uda_narrow_ret_e2e (1 query: group, accumulator, order by); (wql_named_key_loop_e2e (+1 fixture, 1 query: a loop join on a PartialEq-only struct key); (wql_lit_suffix_e2e (+1 fixture, 3 queries: one checked integer, two float); (wql_arith_128_tower_e2e (+1 fixture, 5 queries: four 128-bit arithmetic, one `order by` a u128); (wql_named_key_e2e: +4 landings, three queries plus the group query's snapshot; (Rust typing: +1, wql_arith_narrow_e2e 5 -> 6 queries; R-D: +1; D7 #62: +1 deem_emitted_struct_field_layout;
                          #  S5-direct: +1 deem_direct_stream_pull;
                          #  V2-M1: +1 deem_direct_fallible_buffered — a REFUSED
                          #  door still has a `_run` landing, which is why this
                          #  pin moves for a fixture EXPECT_DIRECT does not.)
                          # ⚠ S5-direct MOVED THIS BY THE FIXTURE ONLY, AND THAT
                          # IS THE STAGE'S CLAIM, NOT AN OVERSIGHT. `direct`
                          # replaces the `_stream` DOOR and leaves the `_run`
                          # LANDING exactly where it was (S5's rule: the stream
                          # stage adds a door and moves nothing behind the old
                          # one), so the 10 direct doors remove ZERO
                          # `let mut __out: Buffer<` bindings. The population
                          # that DID move is the `_stream` facade's body, and it
                          # is accounted in EXPECT_DIRECT below rather than left
                          # implicit — a landing that leaves one pin must arrive
                          # in another, and here nothing left at all.
                          # `let mut __out:` query-output landings
                          # ⚠ R-H (b′): the landing TYPE became `Buffer<` (was
                          # `Vec<`); the FLOOR did not move — same bindings,
                          # re-typed. The artifact grep moved with it.
EXPECT_OUTR       = 288    # ADR 0020 §4.3 DML slice 1a, leave-one-out over the two new fixtures: +1 pass/deem_dml_ordered_map (8 deems: 7 DML statements lowered to `__dml_<n>` queries + 1 dump; an insert whose query does not read its target is not handed it, so no target drain) (its `rel big`). PREVIOUSLY ADR 0033 I5 (the compiled tier deleted; A/B per fixture against a 03172d191 build, whose own gate holds every old pin once deem_circuit_f64_out_e2e — added there unpinned — is left out): untouched fixtures only LOSE lines, all of the deleted tier (handle epoch/apply/retract fns, the DRed od/incr SCC driver copies), plus 11 circuit translated->gap (c28914f24's representative-row gap); split as untouched / 8 deleted DRed fixtures / 13 ports / new deem_circuit_rederived_refusals_e2e / f64_out: rel result 0/0/+1/0/0 (wql_incr_eligibility_matrix no_rowsel_rel); PREVIOUSLY ADR 0033 D5 (f64 sum/avg canonical, exact int avg; A/B of the facts against a HEAD build: the corpus with only the three new fixtures' facts reproduces this run's census exactly, every other fixture unmoved): deem_circuit_fsum_e2e (5 group deems: OUTQ +9, Arrange/hash/index +1, gkey +5, gacc +6, gcnt +3, incsnap +4, qout +5, refused +5 = aggregate +5, epoch frames +13, __ep +13 / wrappers +4) + deem_agg_order_free_e2e (6 one-shot group deems, one rel: OUTQ +10, OUTR/rls/dedup/rel seam +1, Arrange/hash/index +1, gkey +6, gacc +6, gcnt +3, incsnap +4, qout +6, refused +6 = aggregate +5 + notfwd +1, epoch frames +12, __ep +12 / wrappers +4) + wql_el_avg_fsum_exact (no deem; fixtures +1); PREVIOUSLY ADR 0033 I9: deem_circuit_explain_e2e (6 deems, 5 recursive SCCs, one a min; its own facts: OUTQ +6, OUTR +1, FPACC +7, Arrange/index +27, hash +9, query output +6, refused +6 all fallible, derived frontier +19, frontier +15, novelty lattice / roster +1, novelty set +18, over-deletion +4, rel dedup +1); ADR 0033 I4: deem_circuit_rec_e2e +2; ADR 0033 I2 outer joins: deem_circuit_outer_e2e (6 left-join deems; Outer reads the Probe and Anti delta Z-sets, so circuit-delta .next() grows with it) + matrix q_full/q_lrel (2 refused shapes; leave-one-out: without the fixture only q_full/q_lrel's own lines move: OUTQ +2, OUTR +1, ARRANGE/HASHJOIN/INDEX +2, REFUSED +2, join +2, rel dedup +1, walks_fixpoint +1, walks_param +2): +1; ADR 0033 I2 S5 deem_circuit_group_e2e (6 group deems; leave-one-out: without it the other 279 hold every pin): +1; ADR 0033 I2 S4 rels deem_circuit_rel_e2e (6 deems over non-recursive rels; leave-one-out: without it the other 278 hold every pin): +6; ADR 0033 I2 deem_circuit_matrix + deem_circuit_linear_e2e (leave-one-out: the other 274 hold every pin); deem_pow_e2e (pow builtin, 4 deems; leave-one-out: no other fixture moves): +1; deem_to_number_e2e (to_number + shift fallibility, 9 queries/rels; leave-one-out: no other fixture moves): +2; deem_str_concat_e2e + deem_merge_join_memoria_e2e (leave-one-out: the other 263 hold every pin): +1; subsume: deem_subsume_e2e + deem_subsume_rec_e2e (leave-one-out: the other 260 hold every pin): +9; eqrel: deem_eqrel_e2e (5 deems) + wql_rel_fact_e2e (e) (leave-one-out: the other 258 hold every pin): +2; ADR 0026 F9 deem_merge_join_e2e (12 queries; leave-one-out: the other 258 hold every pin): +1; deem_full_join_group_e2e + wql_incr_eligibility_matrix::no_join_outer (each re-derived leave-one-out; the other 255 hold every pin): +1; deem_rel_full_join_e2e (+1 fixture; the other 255 hold every pin): +3; deem_rel_left_join_e2e (+1 fixture; the other 254 hold every pin): +3; wql_group_many_keys_e2e (+1 fixture; the other 253 hold every pin): +1; outer join + recursive-SCC aggregates + #744 (+6 fixtures, leave-one-out; the other 245 hold every pin): rel_generic_col +2: +2; #322 + ADR 0026 F1/F8 (+4 fixtures: deem_source_wide_e2e at3/from2/per_who/cities/big, deem_source_unique_e2e owed, deem_source_unique_violated_abort owed, deem_conj_pushdown_e2e range_ok/ok_at/both/none — 11 queries over hand-written sources; deem_cross_domain_join + deem_three_domain_join: the HashMap side now a unique index, one bucket loop each gone; every other fixture's gen + trace byte-identical): +1; stratified aggregate rels (+1 fixture wql_rel_group_e2e: per_region, top, per_year — five one-shot rels, four grouping bodies (one joined, one tuple-keyed beside a plain body), order by; every other fixture's gen + trace byte-identical): +5; ADR 0031 R4.4 (+1 fixture wql_wide_lit_e2e: tops, high, seeded; every other fixture's gen + trace byte-identical): one-shot rel m: +1; ADR 0031 R4.1 (+4 fixtures wql_rel_col_{u64,u128,user_type,literal_type}_e2e; every other fixture's gen + trace byte-identical): u64 7, literal 1: +8; wql_core_shapes (ADR 0031 R0: 8 deems, one per surface shape): +1; wql_ctr_col_hoist + wql_mapping_wide_e2e (#341); control: without them every pin holds: +22; wql_chain_wide_e2e + wql_agg_wide_e2e + wql_ty_dict_wide_e2e (8 queries; control: without them every pin holds): +3; MST (magic sets by SIPS): -8 — recursive rels read bound are adorned copies `R__b<cols>` with their own magic rels, originals dead, non-recursive rels read whole; +1 fixture wql_rel_sips_e2e; rel sets: +70 wql_rel_many_e2e (one query, 70 rels); dynamic registry: +20 wql_rel_wide_e2e `long` (one query, 20 rels); rel cap 16: +17 wql_rel_wide_e2e (2 queries, 12 and 10 rels); live rels: +5 wql_rel_dead_e2e (two queries, five rels) — every rel's helper is still emitted and checked; E9e propagation: +4 wql_rel_demand_chain_e2e (3 queries); E9d join-key seeds: +1 wql_rel_demand_e2e reach_starts (one query), +2 any_engines_full (wql_gpath_magic_e2e) and one deem_mat_ground_witness query, whose first join reads a user rel; E9c (recursive magic rule, MS_FALLIBLE): +1 (div_guard's one-shot q); E9b demand: +7 wql_rel_demand_e2e, +11 `__m_<rel>` magic rels in the 8 existing programs the rewrite now touches; E9a facts: +2 wql_rel_fact_e2e (one-shot rels color, n); #353: +3 wql_mapping_rules_escape_e2e s_bs (pg, backslash, __mreach_g); E8 #349: +6 wql_gpath_magic_e2e one-shot rels, +18 `__mreach_<src>` magic rels of the existing `**` programs; `let mut __rout:` rel one-shot landings
# ADR 0025 R-G arm B — the one-shot rel helper's result, bound in the prelude.
# Measured at G2 the same way (45 unclassified `rel result landing` lines on the
# emitter-only tree). It is spelled as `EXPECT_OUTR` rather than as a second
# literal 45 because the two ARE one fact: every helper landing (`__rout`,
# inside the fn) is returned to exactly one prelude binding (`__rls_<r>`,
# outside it). Two literals here could drift; this cannot.
# 2026-10-04 live rels: a one-shot rel the entry cannot reach (MG_DEAD) keeps
# its checked helper (`rel result`) and has no prelude binding, so the caller
# side is EXPECT_OUTR less those 39 (2 in wql_rel_dead_e2e, 8 in
# wql_rel_wide_e2e, 18 in the mapping / gpath programs that received rels they
# do not read, 10 in wql_mapping_wide_e2e — its `wide_rows` reads none of the
# ten-rel chain). 2026-10-13: 39, +1 = deem_merge_join_e2e::mj_drained's
# `hot`, which exists only to drain the merge's sources and is read by nothing.
EXPECT_RLND       = EXPECT_OUTR - 40   # ADR 0033 I4: deem_circuit_rec_e2e adds 2 rel results and 1 landing (offset 39 -> 40)
# THE HOMONYM LANDING, PINNED APART. `trama_render.logos:732` emits `let mut
# __out: String` for a TEMPLATE render — same name, different plane, no query
# and no plan node. It is pinned at its own count so that narrowing FACT J's
# grep to `Vec<` did not make it disappear: a landing removed from a population
# must land in another pin or it has simply gone quiet. ⚠ It is NOT in D2's
# criterion-1 population either (that filter is Vec|Buffer|HashMap|BTreeMap), so
# this pin is the only place in the tree that counts it at all.
EXPECT_OUTS       = 2     # 2026-10-03 #353: +1 wql_str_lit_escape_e2e `tr`; `let mut __out: String` trama template render buffers
EXPECT_OUTHEAD    = {"query output": 961,  # +1 (ADR 0020 ctas: +pass/deem_ctas, one deem `insert into`). PREVIOUSLY +2, one per deem (#[derive_rel_source] on a generic struct: pass/deem_derive_rel_source +2 deems (big over &Bag<i64>, keyed over &Two<i64>)). PREVIOUSLY +3, one per deem (ADR 0020 §6 #[derive_rel_source]: +pass/deem_derive_rel_source (glob; the only new fixture; 3 deems over derived native relations: vip_total join+group, tag_names and loud scans)). PREVIOUSLY +2. join-side access path + self-join fix: pass/deem_join_where_other_side +2 deems (self_at, self_at_y), one per deem. PREVIOUSLY +4. wql join-variable fix: +pass/deem_join_where_other_side (glob; the only new fixture; 4 deems: fill_a/fill_b DML inserts, own_at/cross_at joins), one per deem. PREVIOUSLY +1. ADR 0020 §10 step 4: +pass/deem_ingest_dense (the only new fixture; 1 deem, __dml_restock, a DML query over a slice: 1 query output, refused, first reason `slice`). PREVIOUSLY +1. deem ADR 0025 4b order check: +pass/deem_order_decl_lying_source_panics (the only new fixture; 1 deem, tick_asc over a native Iterator source declaring `order entry = key`: sort elided, refused notfwd, pulled by `.next()`; the debug-tier check text moved no other pin). PREVIOUSLY +2, one per deem. deem M6.3 globals: +pass/deem_static_mut_family_native_one_module (the only new fixture; 2 deems: ded_all, a family scan ordered by its key, takes the direct door with the sort elided; tick_all, a native Iterator source, is refused (notfwd), read once, pulled by `.next()`). PREVIOUSLY ADR 0059 U3: +pass/deem_dml_unique_not_key and +pass/deem_dml_positional_not_pos, 3 DML statements each (per-fixture from their plan.err: +3 each). PREVIOUSLY ADR 0059 R1a: +2: claim 7 `qc` of pass/wql_join_order_key_fidelity_e2e (a `char` key: one refused join, first reason join); pass/wql_generic_alias_column_as_int (glob, squeue row closed: one slice query, first reason slice) (leave-one-out over a facts copy: without qc, and without the alias fixture, each moves only its own lines). PREVIOUSLY type_decl_kind: +4 (pass/wql_imported_enum_struct_column_e2e and wql_alias_and_ordering_column_e2e, 2 slice queries each). PREVIOUSLY deem ADR 0048 R15: +pass/deem_source_count_no_order (glob; 2 aggregate queries over a hand-written Vec-returning source: 2 query outputs, 2 `already a buffer`, 2 group frames, 2 accumulators, 2 door refusals, first reason `aggregate`). PREVIOUSLY deem `()` in EL: fail/wql_tuple_empty_fail RENAMED to pass/wql_tuple_unit (2 queries over a slice, both refused the door: first reasons slice 1, fallible 1 — `p.a * 2` can overflow). PREVIOUSLY ADR 0042 E3 streaming DML: +pass/deem_dml_stream_insert (the only new fixture; 3 queries: copy and copy_up direct doors over the container source, read once; copy_sl refused, first reason slice). PREVIOUSLY ADR 0020 §4.3 slice 2, the bulk insert pipe: +pass/deem_dml_bulk_insert (6 deems: 2 direct doors, dump and dump_tags; 4 refused, first reason `slice` for __dml_restock, __dml_add and __dml_tag, `borrows` for dump_names, whose rows lend the value handle; the only new fixture; leave-one-out: without it the other 301 hold every pin). PREVIOUSLY ADR 0020 §4.3 str -> str map as a source and DML target: +pass/deem_dml_str_str (6 deems, no direct door: first reason `borrows` for the 5 whose rows lend the leaf's `&str` key or the value handle, `slice` for __dml_add; the only new fixture; per-fixture A/B against a 0a2bfb1ae build: every other fixture unmoved; leave-one-out: without it the other 300 hold every pin). PREVIOUSLY ADR 0020 §4.3 multimap `op entry.key ge/le`: pass/deem_multimap_source gains from_key, upto_key and between (3 deems, all direct doors over the ranged PairWalk); the only moved fixture (per-fixture A/B against an ec33ec418 build, every other fixture unmoved). PREVIOUSLY ADR 0020 §4.3 str-key map (Z-set) as a source and DML target: +pass/deem_dml_str_key (9 deems, no direct door: first reason `borrows` for the 8 whose rows lend the leaf's `&str` key (__dml_drop_low, __dml_double_from, __dml_set_one, __dml_rename, __dml_copy_upto, __dml_bump_one, __dml_clear_all, dump), `slice` for __dml_add; the only new fixture; leave-one-out: without it the other 299 hold every pin of this gate). PREVIOUSLY ADR 0020 §4.3 multimap DML target: +pass/deem_dml_multimap (7 deems: 3 direct doors, __dml_untag, __dml_clear_all and dump; 4 refused, first reason `fallible` for __dml_bump, __dml_rekey and __dml_copy_low (checked `+`) and `slice` for __dml_tag; the only new fixture; leave-one-out: without it the other 298 hold every pin of this gate). PREVIOUSLY ADR 0020 §4.3: +pass/deem_multimap_source (2 deems, both direct doors; the only new fixture; leave-one-out without it holds every pin): +2. PREVIOUSLY ADR 0020 §4.3 DML slices 1b+1c: +pass/deem_dml_str_value (7 deems, the only new fixture; leave-one-out without it holds every pin): +7. PREVIOUSLY ADR 0020 §4.3 DML slice 1a, leave-one-out over the two new fixtures: +1 pass/deem_mut_container_param (1 deem, a `&mut` handle param read as a source), +8 pass/deem_dml_ordered_map (8 deems: 7 DML statements lowered to `__dml_<n>` queries + 1 dump; an insert whose query does not read its target is not handed it, so no target drain). PREVIOUSLY deem_circuit_keyed_anti_e2e (4 deems; leave-one-out holds this pin). PREVIOUSLY ADR 0033 I5 (the compiled tier deleted; A/B per fixture against a 03172d191 build, whose own gate holds every old pin once deem_circuit_f64_out_e2e — added there unpinned — is left out): untouched fixtures only LOSE lines, all of the deleted tier (handle epoch/apply/retract fns, the DRed od/incr SCC driver copies), plus 11 circuit translated->gap (c28914f24's representative-row gap); split as untouched / 8 deleted DRed fixtures / 13 ports / new deem_circuit_rederived_refusals_e2e / f64_out: query output 0/-8/+2/+3/+3 = 0; PREVIOUSLY ADR 0033 D5 (f64 sum/avg canonical, exact int avg; A/B of the facts against a HEAD build: the corpus with only the three new fixtures' facts reproduces this run's census exactly, every other fixture unmoved): deem_circuit_fsum_e2e (5 group deems: OUTQ +9, Arrange/hash/index +1, gkey +5, gacc +6, gcnt +3, incsnap +4, qout +5, refused +5 = aggregate +5, epoch frames +13, __ep +13 / wrappers +4) + deem_agg_order_free_e2e (6 one-shot group deems, one rel: OUTQ +10, OUTR/rls/dedup/rel seam +1, Arrange/hash/index +1, gkey +6, gacc +6, gcnt +3, incsnap +4, qout +6, refused +6 = aggregate +5 + notfwd +1, epoch frames +12, __ep +12 / wrappers +4) + wql_el_avg_fsum_exact (no deem; fixtures +1); PREVIOUSLY: +deem_generic_source_rel_columns (1 deem over a generic OrderedMapSource impl; leave-one-out: without it the other 294 hold every pin): +1; PREVIOUSLY ADR 0027 S5(d2): deem_direct_stream_reads_params (2 direct deems over a Canon FSE map, residual `where` reading params) + wql_join_named_key_eq (1 join deem on a PartialEq struct key, door refused: join); leave-one-out: without them the other 292 hold every pin: +3; ADR 0033 I9: deem_circuit_explain_e2e (6 deems, 5 recursive SCCs, one a min; its own facts: OUTQ +6, OUTR +1, FPACC +7, Arrange/index +27, hash +9, query output +6, refused +6 all fallible, derived frontier +19, frontier +15, novelty lattice / roster +1, novelty set +18, over-deletion +4, rel dedup +1); ADR 0033 I7 lattice: deem_circuit_lattice_e2e + deem_circuit_lattice_negcycle (4 lattice deems, leave-one-out: without them only RCRUN moves) +4; ADR 0033 I6: deem_circuit_recompute_e2e (3 deems, its own facts) +3; ADR 0033 I4: deem_circuit_rec_e2e +10, ports +2; ADR 0033 I3 min/max: deem_circuit_minmax_e2e (6 group deems: OUTQ +10 = query output +6, isnap output +4, frame +6/+10, Arrange/hash/index/perm +1 (m4's join), refused/aggregate +6, apply group frame +15, multiplicity +5, stored side +10, __ap +30, _apply +4 (m1 m2 m4 m6)); per-fixture plan tally: deem_incr_join_e2e, wql_incr_retract_two_ways (ported to step, handles still emitted) and matrix q_min move none: ADR 0033 I2 S6: deem_circuit_str_e2e (14 deems: str keys and outputs owned, rows rebuilt from refs: OUTQ +14, Arrange/hash/index +4, frame +4/+5, OUTHEAD +13, distinct carrier +1, refused +14 = aggregate +4, borrows +2, distinct +1, join +7; dumps +1, nb/slicestream +18, circuit-delta +60, walks +32 = internal +24, field +8) + the S6 ports by leave-one-out (wql_agg_wide_int_arg_e2e, wql_group_tuple_key_e2e, wql_incr_retract_footprint_identity, deem_local_item_e2e on step; footprint's namq moved to deem_circuit_row_noeq_fail, not in the corpus: OUTQ -2, OUTHEAD -1, frame/acc -1, isnap output -1, refused/aggregate -1, apply group frame -3, stored side -2, __ap -5, _apply -1, nb/slicestream -1; step's RetractAbsent walk of each d.<src> and the ported circuits: circuit-delta +107, walks +8 = internal +9, param -1): +12; ADR 0033 I2 traversal steps: deem_circuit_trav_e2e (8 traversal deems: linear, anti and outer Trav nodes; Trav flat-maps the input delta, so circuit-delta .next() grows with it) + matrix q_trav/q_atrav/q_otrav (3 refused shapes; leave-one-out: without the fixture only the three queries' own lines move: OUTQ +3, OUTHEAD +3, REFUSED +3, join +3, nb/slicestream +3, walks_field +3): +11; ADR 0033 I2 outer joins: deem_circuit_outer_e2e (6 left-join deems; Outer reads the Probe and Anti delta Z-sets, so circuit-delta .next() grows with it) + matrix q_full/q_lrel (2 refused shapes; leave-one-out: without the fixture only q_full/q_lrel's own lines move: OUTQ +2, OUTR +1, ARRANGE/HASHJOIN/INDEX +2, REFUSED +2, join +2, rel dedup +1, walks_fixpoint +1, walks_param +2): +8; ADR 0033 I2 S5c deem_circuit_usum_e2e (3 unsigned-sum group deems; leave-one-out: without it the other 281 hold every pin): +3; ADR 0033 I2 S5 deem_circuit_group_e2e (6 group deems; leave-one-out: without it the other 279 hold every pin): +6; ADR 0033 I2 S4 rels deem_circuit_rel_e2e (6 deems over non-recursive rels; leave-one-out: without it the other 278 hold every pin): +6; ADR 0033 I2 S4 deem_circuit_set_e2e (6 deems: 3 anti-joins, 3 distinct; leave-one-out: without it the other 277 hold every pin): +3; ADR 0033 I2 S3b deem_circuit_join_e2e (+jtag/jlt one-shot deems; facts per fixture: the circuit delta loops live only in the three deem_circuit_* fixtures): +2; ADR 0033 I2 S3 deem_circuit_join_e2e (4 join deems; leave-one-out: without it the other 276 hold every pin): +4; ADR 0033 I2 deem_circuit_matrix + deem_circuit_linear_e2e (leave-one-out: the other 274 hold every pin); wql_join_tree_key_e2e (the first fixture to reach JS_TREE: a key that orders but does not hash; one join, one output): +1; wql_group_tuple_key_e2e (new `skeys` deem — group by (shop, year), count+sum, a slice door refused on `aggregate`; the incremental handle moved off the str tuple key, refused for a handle): +1; deem_pow_e2e (pow builtin, 4 deems; leave-one-out: no other fixture moves): +4; deem_to_number_e2e (to_number + shift fallibility, 9 queries/rels; leave-one-out: no other fixture moves): +4; sort elision under any pinned nest + Option order keys (no other fixture's facts carry an elided sort): deem_merge_join_e2e mj_anti_sorted/hj_left_sorted/hj_full_sorted (leave-one-out): +3, deem_order_option_e2e (order by an Option key): +4; anti/left merge (deem_merge_join_e2e mj_anti, mj_anti_resid, mj_left; no other fixture admits a merge): +3; merge under order by (deem_merge_join_e2e mj_sorted/mj_order, deem_merge_join_memoria_e2e (g); no other fixture's facts carry a merge or an elided join sort): +1; deem_full_join_stream_e2e (the MG_FULL_PASS drain; leave-one-out: without it only the new ground's witness goes missing): +1; deem_bitwise_e2e (7 queries; the shift's checked amount makes one door fallible; leave-one-out: the other fixtures hold every pin): +7; deem_str_functors_e2e (3 queries; leave-one-out: the other fixtures hold every pin): +3; wql_domain_layer_blob_str_plus_e2e (fail -> pass; leave-one-out: the other fixtures hold every pin): +1; wql_join_literal_key_e2e + deem_merge_join_memoria_e2e (e)(f) (leave-one-out: without the new fixture the rest is mj3/mjh; the other 264 hold every pin): +5; deem_str_concat_e2e + deem_merge_join_memoria_e2e (leave-one-out: the other 263 hold every pin): +7; deem_minmax_builtin_e2e (6 queries; leave-one-out: the other 262 hold every pin): +6; subsume: deem_subsume_e2e + deem_subsume_rec_e2e (leave-one-out: the other 260 hold every pin): +8; eqrel: deem_eqrel_e2e (5 deems) + wql_rel_fact_e2e (e) (leave-one-out: the other 258 hold every pin): +6; ADR 0026 F9 deem_merge_join_e2e (12 queries; leave-one-out: the other 258 hold every pin): +11; ADR 0026 F6 deem_btreemap_order_e2e (7 queries; leave-one-out: the other 257 hold every pin but deem_btreemap_source's 4 queries, now streamed off BTreeRows): +6; deem_full_join_group_e2e + wql_incr_eligibility_matrix::no_join_outer (each re-derived leave-one-out; the other 255 hold every pin): +7; deem_rel_full_join_e2e (+1 fixture; the other 255 hold every pin): +2; deem_rel_left_join_e2e (+1 fixture; the other 254 hold every pin): +3; wql_group_many_keys_e2e (+1 fixture; the other 253 hold every pin): +4; wql_pred_forms_e2e (+1 fixture; the other 252 hold every pin): +9; deem_local_item_e2e (+1 fixture; the other 251 hold every pin): +7; outer join + recursive-SCC aggregates + #744 (+6 fixtures, leave-one-out; the other 245 hold every pin): full_join +2, left_join +6, rel_generic_col +2, column_option_group +2, rel_group_in_cycle +1, rel_lattice_mutual +1: +14; #348/#322c (+2 fixtures: deem_source_size_asked_once joined/scanned, deem_source_option_col_e2e all/per_note/same_note — 5 queries over hand-written sources, 2 joins, 1 group; every other fixture's gen + trace byte-identical): +5; #322 + ADR 0026 F1/F8 (+4 fixtures: deem_source_wide_e2e at3/from2/per_who/cities/big, deem_source_unique_e2e owed, deem_source_unique_violated_abort owed, deem_conj_pushdown_e2e range_ok/ok_at/both/none — 11 queries over hand-written sources; deem_cross_domain_join + deem_three_domain_join: the HashMap side now a unique index, one bucket loop each gone; every other fixture's gen + trace byte-identical): +11; stratified aggregate rels (+1 fixture wql_rel_group_e2e: per_region, top, per_year — five one-shot rels, four grouping bodies (one joined, one tuple-keyed beside a plain body), order by; every other fixture's gen + trace byte-identical): +3; tuple index key.N (+1 fixture wql_tuple_index_e2e: q — one grouped query, sum, having, order by; every other fixture's gen + trace byte-identical): +1; multi-key recursive aggregates (+1 fixture wql_rel_lattice_multikey_e2e: dist — one recursive lattice rel keyed by (node, mode), one hash-joined step, order by; every other fixture's gen + trace byte-identical): +1; tuple group keys (+1 fixture wql_group_tuple_key_e2e: by_ry — grouped, having, order by; keys — grouped, an incremental handle with retraction; every other fixture's gen + trace byte-identical): +2; lattice over str / Ord + Copy (+1 fixture wql_rel_lattice_ord_e2e: least_tag, top_lvl — two recursive lattice rels, one hash-joined step each, order by; every other fixture's gen + trace byte-identical): +2; recursive min/max over any integer/bool (+1 fixture wql_rel_lattice_u64_e2e: dist — one recursive lattice rel, one hash-joined step, order by; every other fixture's gen + trace byte-identical): +1; #737 (+1 fixture wql_whole_row_select_e2e: far, first_far, adults; every other fixture's gen + trace byte-identical): far, adults (first_far lands an Option): +2; ADR 0031 R4.5a (+1 fixture wql_const_typed_e2e: q, capped — two filtered scans; every other fixture's gen + trace byte-identical): 2 queries: +2; ADR 0031 R4.4 (+1 fixture wql_wide_lit_e2e: tops, high, seeded; every other fixture's gen + trace byte-identical): 3 queries: +3; ADR 0031 R4.1 (+4 fixtures wql_rel_col_{u64,u128,user_type,literal_type}_e2e; every other fixture's gen + trace byte-identical): u64 3, u128 1, user_type 1, literal 1: +6; wql_rel_scc_hoist_e2e (ADR 0031 R7.2: one query; one recursive SCC with one hash-joined step over a slice param): +1: +1; wql_rexpr_opt_ir rewritten through the surface (ADR 0031 R6.5: 6 deems; t_filtered is a scan over a slice param): +1; wql_core_shapes (ADR 0031 R0: 8 deems, one per surface shape): +5; wql_ctr_point_parity (one point-probe query, one direct door; #362): +1; wql_ctr_col_hoist + wql_mapping_wide_e2e (#341); control: without them every pin holds: +5; wql_known_names_e2e (one query): +1; wql_rel_sips_edge_e2e (4 queries, demand through a traversal; control: without it every pin holds): +4; wql_params_wide_e2e (one query, 70 parameters): +1; wql_chain_wide_e2e + wql_agg_wide_e2e + wql_ty_dict_wide_e2e (8 queries; control: without them every pin holds): +8; wql_step_many_terms_e2e (two joins, an 18-term on): +2; MST (magic sets by SIPS): +9 — recursive rels read bound are adorned copies `R__b<cols>` with their own magic rels, originals dead, non-recursive rels read whole; +1 fixture wql_rel_sips_e2e; rel sets: +1 wql_rel_many_e2e (one query, 70 rels); dynamic registry: +1 wql_rel_wide_e2e `long` (one query, 20 rels); rel cap 16: +2 wql_rel_wide_e2e (2 queries, 12 and 10 rels); live rels: +2 wql_rel_dead_e2e (two queries, five rels); wql_order_pred_base_e2e: +2 (two queries: a step `on` reading one side only, `order by`); wql_loop_join_order_e2e: +2 (three queries: a loop join under `order by`, asc/desc/limit); wql_order_undecided_step_e2e: +1 (one query: two keyed joins and a traversal, `order by`); wql_incr_epoch_atomic_e2e: +1 (one grouped query `tot`, count/sum/avg, insert-only); named-field identity: +2 wql_incr_retract_footprint_identity (nm2q, tagq); whole-row retraction identity: +2 wql_incr_retract_footprint_identity (fltq, namq: two new grouped queries); E9e propagation: +3 wql_rel_demand_chain_e2e (3 queries); E9d join-key seeds: +1 wql_rel_demand_e2e reach_starts (one query); +2 #347 NDV consumer: wql_join_ndv_order_e2e (2 queries over 3 native sources, 4 nests each); merge of origin/main (#726): +1 deem_source_distinct (one filter query over a hand-written source, as main attributed it); E9c (recursive magic rule, MS_FALLIBLE): +4; E9b demand: +6 wql_rel_demand_e2e; E9a facts: +4 wql_rel_fact_e2e; #353: 506 -> 513 (+6 wql_str_lit_escape_e2e, +1 s_bs); 498 -> 506: E8 #349: wql_gpath_magic_e2e (8 queries); 496 -> 498: E4.5: wql_udf_wide_ret_e2e (+1 fixture, 2 queries: a u64 projection, an `order by` a u64 UDF key)
                      # 494 -> 496: 2026-10-02 E4.4: wql_comprehension_typed_e2e (1 query, sel_prelude) + wql_uda_narrow_ret_e2e (1 query: group, accumulator, order by)
                      # 493 -> 494: 2026-10-02 wql_named_key_loop_e2e (+1 fixture, 1 query: a loop join on a PartialEq-only struct key)
                      # 490 -> 493: 2026-10-02 wql_lit_suffix_e2e (+1 fixture, 3 queries: one checked integer, two float)
                      # 485 -> 490: 2026-10-02 wql_arith_128_tower_e2e (+1 fixture, 5 queries: four 128-bit arithmetic, one `order by` a u128)
                     "query output bounded by limit": 29,   # ADR 0033 I2 S5b envelope: deem_circuit_env_e2e (6 envelope deems) + matrix q_lim/q_dord (leave-one-out: without the fixture only q_lim/q_dord's own lines move): +6; ADR 0033 I2 deem_circuit_matrix + deem_circuit_linear_e2e (leave-one-out: the other 274 hold every pin)
                     # 2026-10-14 merge under order by (deem_merge_join_e2e mj_sorted/mj_order, deem_merge_join_memoria_e2e (g); no other fixture's facts carry a merge or an elided join sort): +1; 2026-10-13 deem_str_concat_e2e + deem_merge_join_memoria_e2e (leave-one-out: the other 263 hold every pin): +1; 2026-10-13 ADR 0026 F9 deem_merge_join_e2e (12 queries; leave-one-out: the other 258 hold every pin): +1; 2026-10-12 ADR 0026 F6 deem_btreemap_order_e2e (7 queries; leave-one-out: the other 257 hold every pin but deem_btreemap_source's 4 queries, now streamed off BTreeRows): +1; 2026-10-06 wql_core_shapes (ADR 0031 R0: 8 deems, one per surface shape): +1; 2026-10-02: 482 -> 483 wql_arith_narrow_e2e (+1 query); 483 -> 485 wql_named_key_e2e
                     # (its join and group-by queries). ⚠ The line above lost the "bounded by
                     # limit" key to a mid-line comment in the 483 edit, and the gate stayed
                     # green: it compares only the keys present. Restored.
                     # D7 #62: "query output" 478 -> 479, the new fixture's one
                     # unbounded scan seam. The other four heads did not move.
                     # S5-direct: 479 -> 480, `deem_direct_stream_pull`'s one
                     # unbounded scan seam. THE HEADS THEMSELVES DID NOT MOVE
                     # and that is the design: `direct` changed which DOOR a
                     # query got, not what its LANDING is, so the R-B2 partition
                     # is untouched and only the SENTENCE on each line carries
                     # the door's identity. That sentence is what EXPECT_DIRECT
                     # / EXPECT_REFUSED below census.
                     # V2-M1: 480 -> 481, `deem_direct_fallible_buffered`'s one
                     # unbounded scan seam — again the heads do not move, only
                     # the sentence, which now names the CHECKED-ARITHMETIC
                     # refusal.
                     "query output distinct carrier": 13,   # ADR 0033 I5 (the compiled tier deleted; A/B per fixture against a 03172d191 build, whose own gate holds every old pin once deem_circuit_f64_out_e2e — added there unpinned — is left out): untouched fixtures only LOSE lines, all of the deleted tier (handle epoch/apply/retract fns, the DRed od/incr SCC driver copies), plus 11 circuit translated->gap (c28914f24's representative-row gap); split as untouched / 8 deleted DRed fixtures / 13 ports / new deem_circuit_rederived_refusals_e2e / f64_out: f64_out +1; PREVIOUSLY ADR 0033 I2 S6: deem_circuit_str_e2e (14 deems: str keys and outputs owned, rows rebuilt from refs: OUTQ +14, Arrange/hash/index +4, frame +4/+5, OUTHEAD +13, distinct carrier +1, refused +14 = aggregate +4, borrows +2, distinct +1, join +7; dumps +1, nb/slicestream +18, circuit-delta +60, walks +32 = internal +24, field +8) + the S6 ports by leave-one-out (wql_agg_wide_int_arg_e2e, wql_group_tuple_key_e2e, wql_incr_retract_footprint_identity, deem_local_item_e2e on step; footprint's namq moved to deem_circuit_row_noeq_fail, not in the corpus: OUTQ -2, OUTHEAD -1, frame/acc -1, isnap output -1, refused/aggregate -1, apply group frame -3, stored side -2, __ap -5, _apply -1, nb/slicestream -1; step's RetractAbsent walk of each d.<src> and the ported circuits: circuit-delta +107, walks +8 = internal +9, param -1): +1; ADR 0033 I2 S5b envelope: deem_circuit_env_e2e (6 envelope deems) + matrix q_lim/q_dord (leave-one-out: without the fixture only q_lim/q_dord's own lines move): +1; ADR 0033 I2 S4 deem_circuit_set_e2e (6 deems: 3 anti-joins, 3 distinct; leave-one-out: without it the other 277 hold every pin): +3; ADR 0033 I2 deem_circuit_matrix + deem_circuit_linear_e2e (leave-one-out: the other 274 hold every pin);: +1 wql_named_key_e2e skus
                     "rel result": 288}  # ADR 0020 §4.3 DML slice 1a, leave-one-out over the two new fixtures: +1 pass/deem_dml_ordered_map (8 deems: 7 DML statements lowered to `__dml_<n>` queries + 1 dump; an insert whose query does not read its target is not handed it, so no target drain). PREVIOUSLY ADR 0033 I5 (the compiled tier deleted; A/B per fixture against a 03172d191 build, whose own gate holds every old pin once deem_circuit_f64_out_e2e — added there unpinned — is left out): untouched fixtures only LOSE lines, all of the deleted tier (handle epoch/apply/retract fns, the DRed od/incr SCC driver copies), plus 11 circuit translated->gap (c28914f24's representative-row gap); split as untouched / 8 deleted DRed fixtures / 13 ports / new deem_circuit_rederived_refusals_e2e / f64_out: rel result 0/0/+1/0/0; `incremental snapshot output` left with the handle tier; PREVIOUSLY   ADR 0033 D5 (f64 sum/avg canonical, exact int avg; A/B of the facts against a HEAD build: the corpus with only the three new fixtures' facts reproduces this run's census exactly, every other fixture unmoved): deem_circuit_fsum_e2e (5 group deems: OUTQ +9, Arrange/hash/index +1, gkey +5, gacc +6, gcnt +3, incsnap +4, qout +5, refused +5 = aggregate +5, epoch frames +13, __ep +13 / wrappers +4) + deem_agg_order_free_e2e (6 one-shot group deems, one rel: OUTQ +10, OUTR/rls/dedup/rel seam +1, Arrange/hash/index +1, gkey +6, gacc +6, gcnt +3, incsnap +4, qout +6, refused +6 = aggregate +5 + notfwd +1, epoch frames +12, __ep +12 / wrappers +4) + wql_el_avg_fsum_exact (no deem; fixtures +1); PREVIOUSLY ADR 0033 I9: deem_circuit_explain_e2e (6 deems, 5 recursive SCCs, one a min; its own facts: OUTQ +6, OUTR +1, FPACC +7, Arrange/index +27, hash +9, query output +6, refused +6 all fallible, derived frontier +19, frontier +15, novelty lattice / roster +1, novelty set +18, over-deletion +4, rel dedup +1); ADR 0033 I4: deem_circuit_rec_e2e incremental snapshot output +2 (r2 / r9 handles), rel result +2; ADR 0033 I3 min/max: deem_circuit_minmax_e2e (6 group deems: OUTQ +10 = query output +6, isnap output +4, frame +6/+10, Arrange/hash/index/perm +1 (m4's join), refused/aggregate +6, apply group frame +15, multiplicity +5, stored side +10, __ap +30, _apply +4 (m1 m2 m4 m6)); per-fixture plan tally: deem_incr_join_e2e, wql_incr_retract_two_ways (ported to step, handles still emitted) and matrix q_min move none: ADR 0033 I2 S6: deem_circuit_str_e2e (14 deems: str keys and outputs owned, rows rebuilt from refs: OUTQ +14, Arrange/hash/index +4, frame +4/+5, OUTHEAD +13, distinct carrier +1, refused +14 = aggregate +4, borrows +2, distinct +1, join +7; dumps +1, nb/slicestream +18, circuit-delta +60, walks +32 = internal +24, field +8) + the S6 ports by leave-one-out (wql_agg_wide_int_arg_e2e, wql_group_tuple_key_e2e, wql_incr_retract_footprint_identity, deem_local_item_e2e on step; footprint's namq moved to deem_circuit_row_noeq_fail, not in the corpus: OUTQ -2, OUTHEAD -1, frame/acc -1, isnap output -1, refused/aggregate -1, apply group frame -3, stored side -2, __ap -5, _apply -1, nb/slicestream -1; step's RetractAbsent walk of each d.<src> and the ported circuits: circuit-delta +107, walks +8 = internal +9, param -1): -1; ADR 0033 I2 outer joins: deem_circuit_outer_e2e (6 left-join deems; Outer reads the Probe and Anti delta Z-sets, so circuit-delta .next() grows with it) + matrix q_full/q_lrel (2 refused shapes; leave-one-out: without the fixture only q_full/q_lrel's own lines move: OUTQ +2, OUTR +1, ARRANGE/HASHJOIN/INDEX +2, REFUSED +2, join +2, rel dedup +1, walks_fixpoint +1, walks_param +2): +1; ADR 0033 I2 S5 deem_circuit_group_e2e (6 group deems; leave-one-out: without it the other 279 hold every pin) (incremental snapshot output 119 -> 123): +1; ADR 0033 I2 S4 rels deem_circuit_rel_e2e (6 deems over non-recursive rels; leave-one-out: without it the other 278 hold every pin): +6; ADR 0033 I2 deem_circuit_matrix + deem_circuit_linear_e2e (leave-one-out: the other 274 hold every pin); eqrel: deem_eqrel_e2e (5 deems) + wql_rel_fact_e2e (e) (leave-one-out: the other 258 hold every pin): +2; MST: -8 (the shape rewrite's one-shot magic rels are gone); rel sets: +70 wql_rel_many_e2e; dynamic registry: +20 wql_rel_wide_e2e `long`; rel cap 16: +17 wql_rel_wide_e2e; live rels: +5 wql_rel_dead_e2e; wql_incr_epoch_atomic_e2e: +1 (one grouped query `tot`, count/sum/avg, insert-only); named-field identity: +2 wql_incr_retract_footprint_identity (nm2q, tagq); whole-row retraction identity: +2 wql_incr_retract_footprint_identity (fltq, namq: two new grouped queries); E9e propagation: +4;  E9d join-key seeds: +1 fixture, +2 existing;  E9c (recursive magic rule, MS_FALLIBLE): +1;  E9b demand: +7 wql_rel_demand_e2e, +11 magic rels;  E9a facts: +2 wql_rel_fact_e2e;  #353: 70 -> 73 (s_bs);  E8 #349: 46 -> 70 (+6 the fixture, +18 magic rels);: 107 -> 108, wql_named_key_e2e per_sku

# ── ADR 0025 §12 `direct` — THE DOOR CENSUS (S5-direct, this stage) ──────────
#
# The three query-landing heads above answer WHAT THE LANDING IS. Since this
# stage they also carry WHICH `_stream` DOOR the query got, and that is a second
# partition over the SAME 501 lines — every one of them says either "this
# query's `_stream` DOOR is now the §12 DIRECT form" or "the §12 direct door was
# refused here because <reason>". Pinned as a partition with an asserted sum,
# for the reason FACT J gives per head: two numbers that must add to a third
# cannot both drift, while either alone can.
#
#   DIRECT   10   every one a CONTAINER WALK (the plan's `rel_native &&
#                 rel_node == AD_NONE && rel_batch` forward arm), across 9
#                 fixtures — `deem_batch_scan_drain`, `deem_ctr_family_streams`
#                 (x2), `deem_direct_stream_pull`,
#                 `deem_emitted_struct_field_layout`, `deem_order_desc_elision`,
#                 `deem_order_elision`, `deem_pipeline_handle_seam`,
#                 `deem_rowmajor_batch_source`, `deem_source_size`.
#   REFUSED 492   and the refusal reasons are themselves a census — ASSERTED IN
#                 CODE as `EXPECT_DXWHY` below, not listed here. A per-clause
#                 breakdown that lives only in a comment is a claim nothing
#                 checks: the total can redistribute across the clauses in any
#                 way at all, up to a whole clause going silent, and a pin on
#                 the total alone stays green through it.
#
# ⚠ THE ARTIFACT CROSS-PIN. `EXPECT_DIRECT` is asserted a SECOND time against
# the emitted `<Q>Dx` state structs, which is this gate's standing rule (the
# plan names exactly what the artifact builds). A plan that claims a direct door
# no `#[borrow_carrying] pub struct …Dx` backs is the failure this catches, and
# it is exactly the failure a plan-only pin would call green.
EXPECT_DIRECT     = 34   # +1: ded_all. deem M6.3 globals: +pass/deem_static_mut_family_native_one_module (the only new fixture; 2 deems: ded_all, a family scan ordered by its key, takes the direct door with the sort elided; tick_all, a native Iterator source, is refused (notfwd), read once, pulled by `.next()`). PREVIOUSLY ADR 0042 E3 streaming DML: +pass/deem_dml_stream_insert (the only new fixture; 3 queries: copy and copy_up direct doors over the container source, read once; copy_sl refused, first reason slice). PREVIOUSLY ADR 0020 §4.3 slice 2, the bulk insert pipe: +pass/deem_dml_bulk_insert (6 deems: 2 direct doors, dump and dump_tags; 4 refused, first reason `slice` for __dml_restock, __dml_add and __dml_tag, `borrows` for dump_names, whose rows lend the value handle; the only new fixture; leave-one-out: without it the other 301 hold every pin). PREVIOUSLY ADR 0020 §4.3 multimap `op entry.key ge/le`: pass/deem_multimap_source gains from_key, upto_key and between (3 deems, all direct doors over the ranged PairWalk); the only moved fixture (per-fixture A/B against an ec33ec418 build, every other fixture unmoved). PREVIOUSLY ADR 0020 §4.3 multimap DML target: +pass/deem_dml_multimap (7 deems: 3 direct doors, __dml_untag, __dml_clear_all and dump; 4 refused, first reason `fallible` for __dml_bump, __dml_rekey and __dml_copy_low (checked `+`) and `slice` for __dml_tag; the only new fixture; leave-one-out: without it the other 298 hold every pin of this gate). PREVIOUSLY ADR 0020 §4.3: +pass/deem_multimap_source (2 deems, both direct doors; the only new fixture; leave-one-out without it holds every pin): +2. PREVIOUSLY ADR 0020 §4.3 DML slices 1b+1c: +pass/deem_dml_str_value (7 deems, the only new fixture; leave-one-out without it holds every pin): +1 (the delete's key query). PREVIOUSLY ADR 0020 §4.3 DML slice 1a, leave-one-out over the two new fixtures: +1 pass/deem_mut_container_param (1 deem, a `&mut` handle param read as a source), +3 pass/deem_dml_ordered_map (8 deems: 7 DML statements lowered to `__dml_<n>` queries + 1 dump; an insert whose query does not read its target is not handed it, so no target drain). PREVIOUSLY ADR 0027 S5(d2): deem_direct_stream_reads_params (2 direct deems over a Canon FSE map, residual `where` reading params) + wql_join_named_key_eq (1 join deem on a PartialEq struct key, door refused: join); leave-one-out: without them the other 292 hold every pin: +2
EXPECT_REFUSED    = 969  # +1 (ADR 0020 ctas: +pass/deem_ctas, one deem `insert into`). PREVIOUSLY +2, one per deem (#[derive_rel_source] on a generic struct: pass/deem_derive_rel_source +2 deems (big over &Bag<i64>, keyed over &Two<i64>): keyed first-refused by join, big by notfwd). PREVIOUSLY +3, one per deem (ADR 0020 §6 #[derive_rel_source]: +pass/deem_derive_rel_source (glob; the only new fixture; 3 deems over derived native relations: vip_total join+group, tag_names and loud scans)). PREVIOUSLY +2. join-side access path + self-join fix: pass/deem_join_where_other_side +2 deems (self_at, self_at_y: `a` read twice, so materialized + drained, arranged, hash-joined, never narrowed); a control with plan_narrow_sides off moved only cross_at's `b` plan line in the glob corpus. PREVIOUSLY +4. wql join-variable fix: +pass/deem_join_where_other_side (glob; the only new fixture; 4 deems: fill_a/fill_b DML inserts, own_at/cross_at joins): each deem a refused door. PREVIOUSLY +1. ADR 0020 §10 step 4: +pass/deem_ingest_dense (the only new fixture; 1 deem, __dml_restock, a DML query over a slice: 1 query output, refused, first reason `slice`). PREVIOUSLY +1: tick_asc. deem ADR 0025 4b order check: +pass/deem_order_decl_lying_source_panics (the only new fixture; 1 deem, tick_asc over a native Iterator source declaring `order entry = key`: sort elided, refused notfwd, pulled by `.next()`; the debug-tier check text moved no other pin). PREVIOUSLY +1: tick_all. deem M6.3 globals: +pass/deem_static_mut_family_native_one_module (the only new fixture; 2 deems: ded_all, a family scan ordered by its key, takes the direct door with the sort elided; tick_all, a native Iterator source, is refused (notfwd), read once, pulled by `.next()`). PREVIOUSLY ADR 0059 U3: +pass/deem_dml_unique_not_key and +pass/deem_dml_positional_not_pos, 3 DML statements each (per-fixture from their plan.err: each statement's query refuses the direct door: +3 each). PREVIOUSLY ADR 0059 R1a: +2: claim 7 `qc` of pass/wql_join_order_key_fidelity_e2e (a `char` key: one refused join, first reason join); pass/wql_generic_alias_column_as_int (glob, squeue row closed: one slice query, first reason slice) (leave-one-out over a facts copy: without qc, and without the alias fixture, each moves only its own lines). PREVIOUSLY type_decl_kind: +4 (pass/wql_imported_enum_struct_column_e2e and wql_alias_and_ordering_column_e2e, 2 slice queries each). PREVIOUSLY deem ADR 0048 R15: +pass/deem_source_count_no_order (glob; 2 aggregate queries over a hand-written Vec-returning source: 2 query outputs, 2 `already a buffer`, 2 group frames, 2 accumulators, 2 door refusals, first reason `aggregate`). PREVIOUSLY deem `()` in EL: fail/wql_tuple_empty_fail RENAMED to pass/wql_tuple_unit (2 queries over a slice, both refused the door: first reasons slice 1, fallible 1 — `p.a * 2` can overflow). PREVIOUSLY ADR 0042 E3 streaming DML: +pass/deem_dml_stream_insert (the only new fixture; 3 queries: copy and copy_up direct doors over the container source, read once; copy_sl refused, first reason slice). PREVIOUSLY ADR 0020 §4.3 slice 2, the bulk insert pipe: +pass/deem_dml_bulk_insert (6 deems: 2 direct doors, dump and dump_tags; 4 refused, first reason `slice` for __dml_restock, __dml_add and __dml_tag, `borrows` for dump_names, whose rows lend the value handle; the only new fixture; leave-one-out: without it the other 301 hold every pin). PREVIOUSLY ADR 0020 §4.3 str -> str map as a source and DML target: +pass/deem_dml_str_str (6 deems, no direct door: first reason `borrows` for the 5 whose rows lend the leaf's `&str` key or the value handle, `slice` for __dml_add; the only new fixture; per-fixture A/B against a 0a2bfb1ae build: every other fixture unmoved; leave-one-out: without it the other 300 hold every pin). PREVIOUSLY ADR 0020 §4.3 str-key map (Z-set) as a source and DML target: +pass/deem_dml_str_key (9 deems, no direct door: first reason `borrows` for the 8 whose rows lend the leaf's `&str` key (__dml_drop_low, __dml_double_from, __dml_set_one, __dml_rename, __dml_copy_upto, __dml_bump_one, __dml_clear_all, dump), `slice` for __dml_add; the only new fixture; leave-one-out: without it the other 299 hold every pin of this gate). PREVIOUSLY ADR 0020 §4.3 multimap DML target: +pass/deem_dml_multimap (7 deems: 3 direct doors, __dml_untag, __dml_clear_all and dump; 4 refused, first reason `fallible` for __dml_bump, __dml_rekey and __dml_copy_low (checked `+`) and `slice` for __dml_tag; the only new fixture; leave-one-out: without it the other 298 hold every pin of this gate). PREVIOUSLY ADR 0020 §4.3 DML slices 1b+1c: +pass/deem_dml_str_value (7 deems, the only new fixture; leave-one-out without it holds every pin): +6 (first reasons: borrows +4, the `{N}Value` handle rows; slice +2). PREVIOUSLY ADR 0020 §4.3 DML slice 1a, leave-one-out over the two new fixtures: +5 pass/deem_dml_ordered_map (8 deems: 7 DML statements lowered to `__dml_<n>` queries + 1 dump; an insert whose query does not read its target is not handed it, so no target drain) (first reasons: fallible +3, notfwd +1, slice +1). PREVIOUSLY deem_circuit_keyed_anti_e2e (4 deems; leave-one-out holds this pin). PREVIOUSLY ADR 0033 I5 (the compiled tier deleted; A/B per fixture against a 03172d191 build, whose own gate holds every old pin once deem_circuit_f64_out_e2e — added there unpinned — is left out): untouched fixtures only LOSE lines, all of the deleted tier (handle epoch/apply/retract fns, the DRed od/incr SCC driver copies), plus 11 circuit translated->gap (c28914f24's representative-row gap); split as untouched / 8 deleted DRed fixtures / 13 ports / new deem_circuit_rederived_refusals_e2e / f64_out: refused 0/-8/+2/+3/+4; first reasons: aggregate 0/-8/+1/+3/+2, distinct f64_out +1, slice f64_out +1, notfwd ports +1 (eligibility matrix); PREVIOUSLY ADR 0033 D5 (f64 sum/avg canonical, exact int avg; A/B of the facts against a HEAD build: the corpus with only the three new fixtures' facts reproduces this run's census exactly, every other fixture unmoved): deem_circuit_fsum_e2e (5 group deems: OUTQ +9, Arrange/hash/index +1, gkey +5, gacc +6, gcnt +3, incsnap +4, qout +5, refused +5 = aggregate +5, epoch frames +13, __ep +13 / wrappers +4) + deem_agg_order_free_e2e (6 one-shot group deems, one rel: OUTQ +10, OUTR/rls/dedup/rel seam +1, Arrange/hash/index +1, gkey +6, gacc +6, gcnt +3, incsnap +4, qout +6, refused +6 = aggregate +5 + notfwd +1, epoch frames +12, __ep +12 / wrappers +4) + wql_el_avg_fsum_exact (no deem; fixtures +1); PREVIOUSLY: +deem_generic_source_rel_columns (1 deem over a generic OrderedMapSource impl; leave-one-out: without it the other 294 hold every pin): +1; PREVIOUSLY ADR 0027 S5(d2): deem_direct_stream_reads_params (2 direct deems over a Canon FSE map, residual `where` reading params) + wql_join_named_key_eq (1 join deem on a PartialEq struct key, door refused: join); leave-one-out: without them the other 292 hold every pin: +1 (join); ADR 0033 I9: deem_circuit_explain_e2e (6 deems, 5 recursive SCCs, one a min; its own facts: OUTQ +6, OUTR +1, FPACC +7, Arrange/index +27, hash +9, query output +6, refused +6 all fallible, derived frontier +19, frontier +15, novelty lattice / roster +1, novelty set +18, over-deletion +4, rel dedup +1); ADR 0033 I7 lattice: deem_circuit_lattice_e2e + deem_circuit_lattice_negcycle (4 lattice deems, leave-one-out: without them only RCRUN moves) +4; ADR 0033 I6: deem_circuit_recompute_e2e (3 deems, its own facts) +3: p1, p2 fallible first; p3 join first; ADR 0033 I4: deem_circuit_rec_e2e +10 (aggregate +3, fallible +6, join +1), ports +2 (notfwd); ADR 0033 I3 min/max: deem_circuit_minmax_e2e (6 group deems: OUTQ +10 = query output +6, isnap output +4, frame +6/+10, Arrange/hash/index/perm +1 (m4's join), refused/aggregate +6, apply group frame +15, multiplicity +5, stored side +10, __ap +30, _apply +4 (m1 m2 m4 m6)); per-fixture plan tally: deem_incr_join_e2e, wql_incr_retract_two_ways (ported to step, handles still emitted) and matrix q_min move none: ADR 0033 I2 S6: deem_circuit_str_e2e (14 deems: str keys and outputs owned, rows rebuilt from refs: OUTQ +14, Arrange/hash/index +4, frame +4/+5, OUTHEAD +13, distinct carrier +1, refused +14 = aggregate +4, borrows +2, distinct +1, join +7; dumps +1, nb/slicestream +18, circuit-delta +60, walks +32 = internal +24, field +8) + the S6 ports by leave-one-out (wql_agg_wide_int_arg_e2e, wql_group_tuple_key_e2e, wql_incr_retract_footprint_identity, deem_local_item_e2e on step; footprint's namq moved to deem_circuit_row_noeq_fail, not in the corpus: OUTQ -2, OUTHEAD -1, frame/acc -1, isnap output -1, refused/aggregate -1, apply group frame -3, stored side -2, __ap -5, _apply -1, nb/slicestream -1; step's RetractAbsent walk of each d.<src> and the ported circuits: circuit-delta +107, walks +8 = internal +9, param -1): +13; ADR 0033 I2 traversal steps: deem_circuit_trav_e2e (8 traversal deems: linear, anti and outer Trav nodes; Trav flat-maps the input delta, so circuit-delta .next() grows with it) + matrix q_trav/q_atrav/q_otrav (3 refused shapes; leave-one-out: without the fixture only the three queries' own lines move: OUTQ +3, OUTHEAD +3, REFUSED +3, join +3, nb/slicestream +3, walks_field +3): +11; ADR 0033 I2 outer joins: deem_circuit_outer_e2e (6 left-join deems; Outer reads the Probe and Anti delta Z-sets, so circuit-delta .next() grows with it) + matrix q_full/q_lrel (2 refused shapes; leave-one-out: without the fixture only q_full/q_lrel's own lines move: OUTQ +2, OUTR +1, ARRANGE/HASHJOIN/INDEX +2, REFUSED +2, join +2, rel dedup +1, walks_fixpoint +1, walks_param +2): +8; ADR 0033 I2 S5c deem_circuit_usum_e2e (3 unsigned-sum group deems; leave-one-out: without it the other 281 hold every pin): +3; ADR 0033 I2 S5b envelope: deem_circuit_env_e2e (6 envelope deems) + matrix q_lim/q_dord (leave-one-out: without the fixture only q_lim/q_dord's own lines move): +7; ADR 0033 I2 S5 deem_circuit_group_e2e (6 group deems; leave-one-out: without it the other 279 hold every pin): +6; ADR 0033 I2 S4 rels deem_circuit_rel_e2e (6 deems over non-recursive rels; leave-one-out: without it the other 278 hold every pin): +6; ADR 0033 I2 S4 deem_circuit_set_e2e (6 deems: 3 anti-joins, 3 distinct; leave-one-out: without it the other 277 hold every pin): +6; ADR 0033 I2 S3b deem_circuit_join_e2e (+jtag/jlt one-shot deems; facts per fixture: the circuit delta loops live only in the three deem_circuit_* fixtures): +2; ADR 0033 I2 S3 deem_circuit_join_e2e (4 join deems; leave-one-out: without it the other 276 hold every pin): +4; ADR 0033 I2 deem_circuit_matrix + deem_circuit_linear_e2e (leave-one-out: the other 274 hold every pin); wql_join_tree_key_e2e (the first fixture to reach JS_TREE: a key that orders but does not hash; one join, one output): +1 (refused on `join`); wql_group_tuple_key_e2e (new `skeys` deem — group by (shop, year), count+sum, a slice door refused on `aggregate`; the incremental handle moved off the str tuple key, refused for a handle): +1; deem_pow_e2e (pow builtin, 4 deems; leave-one-out: no other fixture moves): +4; deem_to_number_e2e (to_number + shift fallibility, 9 queries/rels; leave-one-out: no other fixture moves): +4; sort elision under any pinned nest + Option order keys (no other fixture's facts carry an elided sort): deem_merge_join_e2e mj_anti_sorted/hj_left_sorted/hj_full_sorted (leave-one-out): +3, deem_order_option_e2e (order by an Option key): +4; anti/left merge (deem_merge_join_e2e mj_anti, mj_anti_resid, mj_left; no other fixture admits a merge): +3; merge under order by (deem_merge_join_e2e mj_sorted/mj_order, deem_merge_join_memoria_e2e (g); no other fixture's facts carry a merge or an elided join sort): +2; deem_full_join_stream_e2e (the MG_FULL_PASS drain; leave-one-out: without it only the new ground's witness goes missing): +1; deem_bitwise_e2e (7 queries; the shift's checked amount makes one door fallible; leave-one-out: the other fixtures hold every pin): +7; deem_str_functors_e2e (3 queries; leave-one-out: the other fixtures hold every pin): +3; wql_domain_layer_blob_str_plus_e2e (fail -> pass; leave-one-out: the other fixtures hold every pin): +1; wql_join_literal_key_e2e + deem_merge_join_memoria_e2e (e)(f) (leave-one-out: without the new fixture the rest is mj3/mjh; the other 264 hold every pin): +5; deem_str_concat_e2e + deem_merge_join_memoria_e2e (leave-one-out: the other 263 hold every pin): +8; deem_minmax_builtin_e2e (6 queries; leave-one-out: the other 262 hold every pin): +6; subsume: deem_subsume_e2e + deem_subsume_rec_e2e (leave-one-out: the other 260 hold every pin): +8; eqrel: deem_eqrel_e2e (5 deems) + wql_rel_fact_e2e (e) (leave-one-out: the other 258 hold every pin): +6; ADR 0026 F9 deem_merge_join_e2e (12 queries; leave-one-out: the other 258 hold every pin): +12; ADR 0026 F6 deem_btreemap_order_e2e (7 queries; leave-one-out: the other 257 hold every pin but deem_btreemap_source's 4 queries, now streamed off BTreeRows): +7; deem_full_join_group_e2e + wql_incr_eligibility_matrix::no_join_outer (each re-derived leave-one-out; the other 255 hold every pin): +7; deem_rel_full_join_e2e (+1 fixture; the other 255 hold every pin): +2; deem_rel_left_join_e2e (+1 fixture; the other 254 hold every pin): +3; wql_group_many_keys_e2e (+1 fixture; the other 253 hold every pin): +4; wql_pred_forms_e2e (+1 fixture; the other 252 hold every pin): +9; deem_local_item_e2e (+1 fixture; the other 251 hold every pin): +7; outer join + recursive-SCC aggregates + #744 (+6 fixtures, leave-one-out; the other 245 hold every pin): full_join +2, left_join +6, rel_generic_col +2, column_option_group +2, rel_group_in_cycle +1, rel_lattice_mutual +1: +14; #348/#322c (+2 fixtures: deem_source_size_asked_once joined/scanned, deem_source_option_col_e2e all/per_note/same_note — 5 queries over hand-written sources, 2 joins, 1 group; every other fixture's gen + trace byte-identical): +5; #322 + ADR 0026 F1/F8 (+4 fixtures: deem_source_wide_e2e at3/from2/per_who/cities/big, deem_source_unique_e2e owed, deem_source_unique_violated_abort owed, deem_conj_pushdown_e2e range_ok/ok_at/both/none — 11 queries over hand-written sources; deem_cross_domain_join + deem_three_domain_join: the HashMap side now a unique index, one bucket loop each gone; every other fixture's gen + trace byte-identical): +11; stratified aggregate rels (+1 fixture wql_rel_group_e2e: per_region, top, per_year — five one-shot rels, four grouping bodies (one joined, one tuple-keyed beside a plain body), order by; every other fixture's gen + trace byte-identical): +3; tuple index key.N (+1 fixture wql_tuple_index_e2e: q — one grouped query, sum, having, order by; every other fixture's gen + trace byte-identical): +1; multi-key recursive aggregates (+1 fixture wql_rel_lattice_multikey_e2e: dist — one recursive lattice rel keyed by (node, mode), one hash-joined step, order by; every other fixture's gen + trace byte-identical): +1; tuple group keys (+1 fixture wql_group_tuple_key_e2e: by_ry — grouped, having, order by; keys — grouped, an incremental handle with retraction; every other fixture's gen + trace byte-identical): +2; lattice over str / Ord + Copy (+1 fixture wql_rel_lattice_ord_e2e: least_tag, top_lvl — two recursive lattice rels, one hash-joined step each, order by; every other fixture's gen + trace byte-identical): +2; recursive min/max over any integer/bool (+1 fixture wql_rel_lattice_u64_e2e: dist — one recursive lattice rel, one hash-joined step, order by; every other fixture's gen + trace byte-identical): +1; #737 (+1 fixture wql_whole_row_select_e2e: far, first_far, adults; every other fixture's gen + trace byte-identical): far, adults (first_far lands an Option): +2; ADR 0031 R4.5a (+1 fixture wql_const_typed_e2e: q, capped — two filtered scans; every other fixture's gen + trace byte-identical): 2 queries: +2; ADR 0031 R4.4 (+1 fixture wql_wide_lit_e2e: tops, high, seeded; every other fixture's gen + trace byte-identical): 3 queries: +3; ADR 0031 R4.1 (+4 fixtures wql_rel_col_{u64,u128,user_type,literal_type}_e2e; every other fixture's gen + trace byte-identical): 6 queries, one door each: +6; wql_rel_scc_hoist_e2e (ADR 0031 R7.2: one query; one recursive SCC with one hash-joined step over a slice param): +1: +1; wql_rexpr_opt_ir rewritten through the surface (ADR 0031 R6.5: 6 deems; t_filtered is a scan over a slice param): +1; wql_core_shapes (ADR 0031 R0: 8 deems, one per surface shape): +6; wql_ctr_col_hoist (3 container scans, 3 direct doors, #341) + wql_mapping_wide_e2e (2 queries over 11 fused rels: 22 rel sets, 2 notfwd refusals); control: without them every pin holds: +2; wql_known_names_e2e (one query): +1; wql_rel_sips_edge_e2e (4 queries, demand through a traversal; control: without it every pin holds): +4; wql_params_wide_e2e (one query, 70 parameters): +1; wql_chain_wide_e2e + wql_agg_wide_e2e + wql_ty_dict_wide_e2e (8 queries; control: without them every pin holds): +8; wql_step_many_terms_e2e (two joins, an 18-term on): +2; MST (magic sets by SIPS): +9 — recursive rels read bound are adorned copies `R__b<cols>` with their own magic rels, originals dead, non-recursive rels read whole; +1 fixture wql_rel_sips_e2e; rel sets: +1 wql_rel_many_e2e (one query, 70 rels); dynamic registry: +1 wql_rel_wide_e2e `long` (one query, 20 rels); rel cap 16: +2 wql_rel_wide_e2e (2 queries, 12 and 10 rels); live rels: +2 wql_rel_dead_e2e (two queries, five rels); wql_order_pred_base_e2e: +2 (two queries: a step `on` reading one side only, `order by`); wql_loop_join_order_e2e: +3 (three queries: a loop join under `order by`, asc/desc/limit); wql_order_undecided_step_e2e: +1 (one query: two keyed joins and a traversal, `order by`); wql_incr_epoch_atomic_e2e: +1 (one grouped query `tot`, count/sum/avg, insert-only); named-field identity: +2 wql_incr_retract_footprint_identity (nm2q, tagq); whole-row retraction identity: +2 wql_incr_retract_footprint_identity (fltq, namq: two new grouped queries); E9e propagation: +3 wql_rel_demand_chain_e2e (3 queries) (join, notfwd, sort); E9d join-key seeds: +1 wql_rel_demand_e2e reach_starts (one query) (join); +2 #347 NDV consumer: wql_join_ndv_order_e2e (2 queries over 3 native sources, 4 nests each); merge of origin/main (#726): +1 deem_source_distinct (one filter query over a hand-written source, as main attributed it); E9c (recursive magic rule, MS_FALLIBLE): +4 (sort 2, notfwd 2); E9b demand: +6 wql_rel_demand_e2e (sort 3, notfwd 2, borrows 1); E9a facts: +4 wql_rel_fact_e2e (3 sort, 1 notfwd: `answer` reads `__unit`); #353: +6 wql_str_lit_escape_e2e (JOIN), +1 wql_mapping_rules_escape_e2e s_bs (reads a rel: notfwd); E8 #349: wql_gpath_magic_e2e +8 (its 8 queries: 5 refused as a JOIN, 3 over a rel that is not a forward batch producer); E4.5: wql_udf_wide_ret_e2e (+1 fixture, 2 queries: a u64 projection, an `order by` a u64 UDF key); E4.4: wql_comprehension_typed_e2e (1 query, sel_prelude) + wql_uda_narrow_ret_e2e (1 query: group, accumulator, order by); wql_named_key_loop_e2e (+1 fixture, 1 query: a loop join on a PartialEq-only struct key); wql_lit_suffix_e2e (+1 fixture, 3 queries: one checked integer, two float); wql_arith_128_tower_e2e (+1 fixture, 5 queries: four 128-bit arithmetic, one `order by` a u128); wql_named_key_e2e +3 (join, aggregate, distinct first reasons); task #85: 492 -> 493;: 494, wql_arith_narrow_e2e +1 query
# ── THE REFUSAL CENSUS, PER CLAUSE (ADR 0025 §12; re-derived 2026-08-19) ─────
# FIRST-REASON counts over an `else if` CASCADE — see the note beside `DXWHY`.
# A query true of three clauses is counted once, under the first one asked, so
# these numbers are a property of the decision site's ORDER as much as of the
# corpus. Reordering the cascade is a re-derivation here, not a regression.
#
# ⚠ TWO CLAUSES MOVED WITHOUT ANY QUERY CHANGING, and that is the cascade order
# doing its job. The CHECKED-ARITHMETIC clause (V2-M1) is a SHAPE clause and is
# therefore asked before the two SOURCE clauses, so the 29 queries whose
# `select`/`where` lowers through `el_add(..)?` are now attributed to it rather
# than to whatever their source happened to be: `slice` 82 -> 55 (-27),
# `notfwd` 51 -> 50 (-1). Both sentences are true of those 28 queries; the one
# the ground prints is the one that would refuse the door under ANY source.
# The 29th is `deem_direct_fallible_buffered`, the fixture that witnesses the
# clause (+1 on the total, 491 -> 492).
#
# `whr_prelude` is pinned at 0 and stated rather than deleted: it is
# `sel_prelude`'s twin and would fire on a `where` reading `__sz_<r>`; no corpus
# query does. `singlerow` is pinned at 0 for a STRUCTURAL reason and not a
# corpus one — a single-row query emits no query-output landing at all
# (`out_node_query` is called under `if !first`), so the clause's sentence
# cannot reach a plan line. Both are checked in the ABUSE direction by the same
# assertion that checks the rest: a 0 that starts firing reds here.
EXPECT_DXWHY = {
    "singlerow"   :   0,
    "aggregate"   : 222,   # +1: vip_total (ADR 0020 §6 #[derive_rel_source]: +pass/deem_derive_rel_source (glob; the only new fixture; 3 deems over derived native relations: vip_total join+group, tag_names and loud scans)). PREVIOUSLY deem ADR 0048 R15: +pass/deem_source_count_no_order (glob; 2 aggregate queries over a hand-written Vec-returning source: 2 query outputs, 2 `already a buffer`, 2 group frames, 2 accumulators, 2 door refusals, first reason `aggregate`). PREVIOUSLY ADR 0033 I5 (the compiled tier deleted; A/B per fixture against a 03172d191 build, whose own gate holds every old pin once deem_circuit_f64_out_e2e — added there unpinned — is left out): untouched fixtures only LOSE lines, all of the deleted tier (handle epoch/apply/retract fns, the DRed od/incr SCC driver copies), plus 11 circuit translated->gap (c28914f24's representative-row gap); split as untouched / 8 deleted DRed fixtures / 13 ports / new deem_circuit_rederived_refusals_e2e / f64_out: aggregate 0/-8/+1/+3/+2; PREVIOUSLY ADR 0033 D5 (f64 sum/avg canonical, exact int avg; A/B of the facts against a HEAD build: the corpus with only the three new fixtures' facts reproduces this run's census exactly, every other fixture unmoved): deem_circuit_fsum_e2e (5 group deems: OUTQ +9, Arrange/hash/index +1, gkey +5, gacc +6, gcnt +3, incsnap +4, qout +5, refused +5 = aggregate +5, epoch frames +13, __ep +13 / wrappers +4) + deem_agg_order_free_e2e (6 one-shot group deems, one rel: OUTQ +10, OUTR/rls/dedup/rel seam +1, Arrange/hash/index +1, gkey +6, gacc +6, gcnt +3, incsnap +4, qout +6, refused +6 = aggregate +5 + notfwd +1, epoch frames +12, __ep +12 / wrappers +4) + wql_el_avg_fsum_exact (no deem; fixtures +1); PREVIOUSLY ADR 0033 I4: deem_circuit_rec_e2e +3; ADR 0033 I3 min/max: deem_circuit_minmax_e2e (6 group deems: OUTQ +10 = query output +6, isnap output +4, frame +6/+10, Arrange/hash/index/perm +1 (m4's join), refused/aggregate +6, apply group frame +15, multiplicity +5, stored side +10, __ap +30, _apply +4 (m1 m2 m4 m6)); per-fixture plan tally: deem_incr_join_e2e, wql_incr_retract_two_ways (ported to step, handles still emitted) and matrix q_min move none: ADR 0033 I2 S6: deem_circuit_str_e2e (14 deems: str keys and outputs owned, rows rebuilt from refs: OUTQ +14, Arrange/hash/index +4, frame +4/+5, OUTHEAD +13, distinct carrier +1, refused +14 = aggregate +4, borrows +2, distinct +1, join +7; dumps +1, nb/slicestream +18, circuit-delta +60, walks +32 = internal +24, field +8) + the S6 ports by leave-one-out (wql_agg_wide_int_arg_e2e, wql_group_tuple_key_e2e, wql_incr_retract_footprint_identity, deem_local_item_e2e on step; footprint's namq moved to deem_circuit_row_noeq_fail, not in the corpus: OUTQ -2, OUTHEAD -1, frame/acc -1, isnap output -1, refused/aggregate -1, apply group frame -3, stored side -2, __ap -5, _apply -1, nb/slicestream -1; step's RetractAbsent walk of each d.<src> and the ported circuits: circuit-delta +107, walks +8 = internal +9, param -1): +3; ADR 0033 I2 traversal steps: deem_circuit_trav_e2e (8 traversal deems: linear, anti and outer Trav nodes; Trav flat-maps the input delta, so circuit-delta .next() grows with it) + matrix q_trav/q_atrav/q_otrav (3 refused shapes; leave-one-out: without the fixture only the three queries' own lines move: OUTQ +3, OUTHEAD +3, REFUSED +3, join +3, nb/slicestream +3, walks_field +3): +1; ADR 0033 I2 outer joins: deem_circuit_outer_e2e (6 left-join deems; Outer reads the Probe and Anti delta Z-sets, so circuit-delta .next() grows with it) + matrix q_full/q_lrel (2 refused shapes; leave-one-out: without the fixture only q_full/q_lrel's own lines move: OUTQ +2, OUTR +1, ARRANGE/HASHJOIN/INDEX +2, REFUSED +2, join +2, rel dedup +1, walks_fixpoint +1, walks_param +2): +1; ADR 0033 I2 S5c deem_circuit_usum_e2e (3 unsigned-sum group deems; leave-one-out: without it the other 281 hold every pin): +3; ADR 0033 I2 S5b envelope: deem_circuit_env_e2e (6 envelope deems) + matrix q_lim/q_dord (leave-one-out: without the fixture only q_lim/q_dord's own lines move): +1;  ADR 0033 I2 S5 deem_circuit_group_e2e (6 group deems; leave-one-out: without it the other 279 hold every pin): +6; ADR 0033 I2 deem_circuit_matrix + deem_circuit_linear_e2e (leave-one-out: the other 274 hold every pin); wql_group_tuple_key_e2e (new `skeys` deem — group by (shop, year), count+sum, a slice door refused on `aggregate`; the incremental handle moved off the str tuple key, refused for a handle): +1; deem_minmax_builtin_e2e (6 queries; leave-one-out: the other 262 hold every pin): +1; eqrel: deem_eqrel_e2e (5 deems) + wql_rel_fact_e2e (e) (leave-one-out: the other 258 hold every pin): +1; ADR 0026 F9 deem_merge_join_e2e (12 queries; leave-one-out: the other 258 hold every pin): +1; deem_full_join_group_e2e + wql_incr_eligibility_matrix::no_join_outer (each re-derived leave-one-out; the other 255 hold every pin): +6; wql_group_many_keys_e2e (+1 fixture; the other 253 hold every pin): +3; deem_local_item_e2e (+1 fixture; the other 251 hold every pin): +1; outer join + recursive-SCC aggregates + #744 (+6 fixtures, leave-one-out; the other 245 hold every pin): left_join +1, column_option_group +2: +3; #348/#322c (+2 fixtures: deem_source_size_asked_once joined/scanned, deem_source_option_col_e2e all/per_note/same_note — 5 queries over hand-written sources, 2 joins, 1 group; every other fixture's gen + trace byte-identical): +1; #322 + ADR 0026 F1/F8 (+4 fixtures, 11 queries over hand-written sources; see walks_total): +1; tuple index key.N (+1 fixture wql_tuple_index_e2e: q — one grouped query, sum, having, order by; every other fixture's gen + trace byte-identical): +1; tuple group keys (+1 fixture wql_group_tuple_key_e2e: by_ry — grouped, having, order by; keys — grouped, an incremental handle with retraction; every other fixture's gen + trace byte-identical): +2; ADR 0031 R4.1 (+4 fixtures wql_rel_col_{u64,u128,user_type,literal_type}_e2e; every other fixture's gen + trace byte-identical): u64 q (group by): +1; wql_core_shapes (ADR 0031 R0: 8 deems, one per surface shape): +1; wql_chain_wide_e2e + wql_agg_wide_e2e + wql_ty_dict_wide_e2e (8 queries; control: without them every pin holds): +1; wql_incr_epoch_atomic_e2e: +1 (one grouped query `tot`, count/sum/avg, insert-only); named-field identity: +2 wql_incr_retract_footprint_identity (nm2q, tagq); whole-row retraction identity: +2 wql_incr_retract_footprint_identity (fltq, namq: two new grouped queries); +1 wql_uda_narrow_ret_e2e (E4.4);   #: +1 wql_named_key_e2e per_sku
    "join"        : 249,  # +1: keyed (#[derive_rel_source] on a generic struct: pass/deem_derive_rel_source +2 deems (big over &Bag<i64>, keyed over &Two<i64>)). PREVIOUSLY +2. join-side access path + self-join fix: pass/deem_join_where_other_side +2 deems (self_at, self_at_y: `a` read twice, so materialized + drained, arranged, hash-joined, never narrowed); a control with plan_narrow_sides off moved only cross_at's `b` plan line in the glob corpus. PREVIOUSLY +2. wql join-variable fix: +pass/deem_join_where_other_side (glob; the only new fixture; 4 deems: fill_a/fill_b DML inserts, own_at/cross_at joins): own_at/cross_at, first reason join (no cascade move: the 4 are new doors). PREVIOUSLY ADR 0059 R1a: +1: claim 7 `qc` of pass/wql_join_order_key_fidelity_e2e (a `char` key: one refused join, first reason join) (leave-one-out over a facts copy: without qc, and without the alias fixture, each moves only its own lines). PREVIOUSLY deem_circuit_keyed_anti_e2e (4 deems; leave-one-out holds this pin). PREVIOUSLY ADR 0027 S5(d2): deem_direct_stream_reads_params (2 direct deems over a Canon FSE map, residual `where` reading params) + wql_join_named_key_eq (1 join deem on a PartialEq struct key, door refused: join); leave-one-out: without them the other 292 hold every pin: +1; ADR 0033 I6: deem_circuit_recompute_e2e (3 deems, its own facts) +1 (p3); ADR 0033 I4: deem_circuit_rec_e2e +1; ADR 0033 I2 S6: deem_circuit_str_e2e (14 deems: str keys and outputs owned, rows rebuilt from refs: OUTQ +14, Arrange/hash/index +4, frame +4/+5, OUTHEAD +13, distinct carrier +1, refused +14 = aggregate +4, borrows +2, distinct +1, join +7; dumps +1, nb/slicestream +18, circuit-delta +60, walks +32 = internal +24, field +8) + the S6 ports by leave-one-out (wql_agg_wide_int_arg_e2e, wql_group_tuple_key_e2e, wql_incr_retract_footprint_identity, deem_local_item_e2e on step; footprint's namq moved to deem_circuit_row_noeq_fail, not in the corpus: OUTQ -2, OUTHEAD -1, frame/acc -1, isnap output -1, refused/aggregate -1, apply group frame -3, stored side -2, __ap -5, _apply -1, nb/slicestream -1; step's RetractAbsent walk of each d.<src> and the ported circuits: circuit-delta +107, walks +8 = internal +9, param -1): +7; ADR 0033 I2 traversal steps: deem_circuit_trav_e2e (8 traversal deems: linear, anti and outer Trav nodes; Trav flat-maps the input delta, so circuit-delta .next() grows with it) + matrix q_trav/q_atrav/q_otrav (3 refused shapes; leave-one-out: without the fixture only the three queries' own lines move: OUTQ +3, OUTHEAD +3, REFUSED +3, join +3, nb/slicestream +3, walks_field +3): +10; ADR 0033 I2 outer joins: deem_circuit_outer_e2e (6 left-join deems; Outer reads the Probe and Anti delta Z-sets, so circuit-delta .next() grows with it) + matrix q_full/q_lrel (2 refused shapes; leave-one-out: without the fixture only q_full/q_lrel's own lines move: OUTQ +2, OUTR +1, ARRANGE/HASHJOIN/INDEX +2, REFUSED +2, join +2, rel dedup +1, walks_fixpoint +1, walks_param +2): +7; ADR 0033 I2 S5b envelope: deem_circuit_env_e2e (6 envelope deems) + matrix q_lim/q_dord (leave-one-out: without the fixture only q_lim/q_dord's own lines move): +1;  ADR 0033 I2 S4 rels deem_circuit_rel_e2e (6 deems over non-recursive rels; leave-one-out: without it the other 278 hold every pin): +3; ADR 0033 I2 S4 deem_circuit_set_e2e (6 deems: 3 anti-joins, 3 distinct; leave-one-out: without it the other 277 hold every pin): +4; ADR 0033 I2 S3b deem_circuit_join_e2e (+jtag/jlt one-shot deems; facts per fixture: the circuit delta loops live only in the three deem_circuit_* fixtures): +2; ADR 0033 I2 S3 deem_circuit_join_e2e (4 join deems; leave-one-out: without it the other 276 hold every pin): +4; ADR 0033 I2 deem_circuit_matrix + deem_circuit_linear_e2e (leave-one-out: the other 274 hold every pin); wql_join_tree_key_e2e (the first fixture to reach JS_TREE: a key that orders but does not hash; one join, one output): +1; deem_pow_e2e (pow builtin, 4 deems; leave-one-out: no other fixture moves): +1; deem_to_number_e2e (to_number + shift fallibility, 9 queries/rels; leave-one-out: no other fixture moves): +1; sort elision under any pinned nest + Option order keys (no other fixture's facts carry an elided sort): deem_merge_join_e2e mj_anti_sorted/hj_left_sorted/hj_full_sorted (leave-one-out): +3, deem_order_option_e2e (order by an Option key): +4; anti/left merge (deem_merge_join_e2e mj_anti, mj_anti_resid, mj_left; no other fixture admits a merge): +3; merge under order by (deem_merge_join_e2e mj_sorted/mj_order, deem_merge_join_memoria_e2e (g); no other fixture's facts carry a merge or an elided join sort): +2; deem_full_join_stream_e2e (the MG_FULL_PASS drain; leave-one-out: without it only the new ground's witness goes missing): +1; wql_join_literal_key_e2e + deem_merge_join_memoria_e2e (e)(f) (leave-one-out: without the new fixture the rest is mj3/mjh; the other 264 hold every pin): +5; deem_str_concat_e2e + deem_merge_join_memoria_e2e (leave-one-out: the other 263 hold every pin): +4; subsume: deem_subsume_e2e + deem_subsume_rec_e2e (leave-one-out: the other 260 hold every pin): +1; eqrel: deem_eqrel_e2e (5 deems) + wql_rel_fact_e2e (e) (leave-one-out: the other 258 hold every pin): +1; ADR 0026 F9 deem_merge_join_e2e (12 queries; leave-one-out: the other 258 hold every pin): +11; outer join + recursive-SCC aggregates + #744 (+6 fixtures, leave-one-out; the other 245 hold every pin): full_join +2, left_join +5, rel_generic_col +1: +8; #348/#322c (+2 fixtures: deem_source_size_asked_once joined/scanned, deem_source_option_col_e2e all/per_note/same_note — 5 queries over hand-written sources, 2 joins, 1 group; every other fixture's gen + trace byte-identical): +2; #322 + ADR 0026 F1/F8 (+4 fixtures, 11 queries over hand-written sources; see walks_total): +3; wql_core_shapes (ADR 0031 R0: 8 deems, one per surface shape): +2; wql_chain_wide_e2e + wql_agg_wide_e2e + wql_ty_dict_wide_e2e (8 queries; control: without them every pin holds): +1; wql_step_many_terms_e2e (two joins, an 18-term on): +2; MST (magic sets by SIPS): +2 — recursive rels read bound are adorned copies `R__b<cols>` with their own magic rels, originals dead, non-recursive rels read whole; +1 fixture wql_rel_sips_e2e; wql_order_pred_base_e2e: +2 (two queries: a step `on` reading one side only, `order by`); wql_loop_join_order_e2e: +3 (three queries: a loop join under `order by`, asc/desc/limit); wql_order_undecided_step_e2e: +1 (one query: two keyed joins and a traversal, `order by`); E9e propagation: +1;   # E9d join-key seeds: +1 wql_rel_demand_e2e reach_starts (one query);   # +2 #347 NDV consumer: wql_join_ndv_order_e2e (2 queries over 3 native sources, 4 nests each);   # #353: +6 wql_str_lit_escape_e2e;   # E8: +5 wql_gpath_magic_e2e (the `**` and `full` joins);   #: +1 wql_named_key_loop_e2e;   #: +1 wql_named_key_e2e total
    "sort"        :  153,   # ADR 0033 I2 S5b envelope: deem_circuit_env_e2e (6 envelope deems) + matrix q_lim/q_dord (leave-one-out: without the fixture only q_lim/q_dord's own lines move): +4;  ADR 0033 I2 deem_circuit_matrix + deem_circuit_linear_e2e (leave-one-out: the other 274 hold every pin); deem_pow_e2e (pow builtin, 4 deems; leave-one-out: no other fixture moves): +3; deem_to_number_e2e (to_number + shift fallibility, 9 queries/rels; leave-one-out: no other fixture moves): +3; deem_bitwise_e2e (7 queries; the shift's checked amount makes one door fallible; leave-one-out: the other fixtures hold every pin): +6; deem_str_functors_e2e (3 queries; leave-one-out: the other fixtures hold every pin): +3; deem_str_concat_e2e + deem_merge_join_memoria_e2e (leave-one-out: the other 263 hold every pin): +3; deem_minmax_builtin_e2e (6 queries; leave-one-out: the other 262 hold every pin): +5; subsume: deem_subsume_e2e + deem_subsume_rec_e2e (leave-one-out: the other 260 hold every pin): +7; eqrel: deem_eqrel_e2e (5 deems) + wql_rel_fact_e2e (e) (leave-one-out: the other 258 hold every pin): +4; ADR 0026 F6 deem_btreemap_order_e2e (7 queries; leave-one-out: the other 257 hold every pin but deem_btreemap_source's 4 queries, now streamed off BTreeRows): +2; deem_full_join_group_e2e + wql_incr_eligibility_matrix::no_join_outer (each re-derived leave-one-out; the other 255 hold every pin): +1; deem_rel_full_join_e2e (+1 fixture; the other 255 hold every pin): +2; deem_rel_left_join_e2e (+1 fixture; the other 254 hold every pin): +3; wql_group_many_keys_e2e (+1 fixture; the other 253 hold every pin): +1; wql_pred_forms_e2e (+1 fixture; the other 252 hold every pin): +9; outer join + recursive-SCC aggregates + #744 (+6 fixtures, leave-one-out; the other 245 hold every pin): rel_generic_col +1, rel_group_in_cycle +1, rel_lattice_mutual +1: +3; #348/#322c (+2 fixtures: deem_source_size_asked_once joined/scanned, deem_source_option_col_e2e all/per_note/same_note — 5 queries over hand-written sources, 2 joins, 1 group; every other fixture's gen + trace byte-identical): +2; #322 + ADR 0026 F1/F8 (+4 fixtures: deem_source_wide_e2e at3/from2/per_who/cities/big, deem_source_unique_e2e owed, deem_source_unique_violated_abort owed, deem_conj_pushdown_e2e range_ok/ok_at/both/none — 11 queries over hand-written sources; deem_cross_domain_join + deem_three_domain_join: the HashMap side now a unique index, one bucket loop each gone; every other fixture's gen + trace byte-identical): +4; stratified aggregate rels (+1 fixture wql_rel_group_e2e: per_region, top, per_year — five one-shot rels, four grouping bodies (one joined, one tuple-keyed beside a plain body), order by; every other fixture's gen + trace byte-identical): +3; multi-key recursive aggregates (+1 fixture wql_rel_lattice_multikey_e2e: dist — one recursive lattice rel keyed by (node, mode), one hash-joined step, order by; every other fixture's gen + trace byte-identical): +1; lattice over str / Ord + Copy (+1 fixture wql_rel_lattice_ord_e2e: least_tag, top_lvl — two recursive lattice rels, one hash-joined step each, order by; every other fixture's gen + trace byte-identical): +2; recursive min/max over any integer/bool (+1 fixture wql_rel_lattice_u64_e2e: dist — one recursive lattice rel, one hash-joined step, order by; every other fixture's gen + trace byte-identical): +1; #737 (+1 fixture wql_whole_row_select_e2e: far, first_far, adults; every other fixture's gen + trace byte-identical): far: +1; ADR 0031 R4.4 (+1 fixture wql_wide_lit_e2e: tops, high, seeded; every other fixture's gen + trace byte-identical): high, seeded (order by): +2; ADR 0031 R4.1 (+4 fixtures wql_rel_col_{u64,u128,user_type,literal_type}_e2e; every other fixture's gen + trace byte-identical): u64 sinks, bothq; u128 q (order by): +3; wql_core_shapes (ADR 0031 R0: 8 deems, one per surface shape): +1; E9e propagation: +1;   # E9c (recursive magic rule, MS_FALLIBLE): +2;   # E9b demand: +3 wql_rel_demand_e2e;   # E9a facts: +3 wql_rel_fact_e2e;   # +1 wql_udf_wide_ret_e2e by_key (E4.5);   #: +1 wql_arith_128_tower_e2e uord
    "distinct"    :   10,   # ADR 0033 I5 (the compiled tier deleted; A/B per fixture against a 03172d191 build, whose own gate holds every old pin once deem_circuit_f64_out_e2e — added there unpinned — is left out): untouched fixtures only LOSE lines, all of the deleted tier (handle epoch/apply/retract fns, the DRed od/incr SCC driver copies), plus 11 circuit translated->gap (c28914f24's representative-row gap); split as untouched / 8 deleted DRed fixtures / 13 ports / new deem_circuit_rederived_refusals_e2e / f64_out: distinct f64_out +1; PREVIOUSLY ADR 0033 I2 S6: deem_circuit_str_e2e (14 deems: str keys and outputs owned, rows rebuilt from refs: OUTQ +14, Arrange/hash/index +4, frame +4/+5, OUTHEAD +13, distinct carrier +1, refused +14 = aggregate +4, borrows +2, distinct +1, join +7; dumps +1, nb/slicestream +18, circuit-delta +60, walks +32 = internal +24, field +8) + the S6 ports by leave-one-out (wql_agg_wide_int_arg_e2e, wql_group_tuple_key_e2e, wql_incr_retract_footprint_identity, deem_local_item_e2e on step; footprint's namq moved to deem_circuit_row_noeq_fail, not in the corpus: OUTQ -2, OUTHEAD -1, frame/acc -1, isnap output -1, refused/aggregate -1, apply group frame -3, stored side -2, __ap -5, _apply -1, nb/slicestream -1; step's RetractAbsent walk of each d.<src> and the ported circuits: circuit-delta +107, walks +8 = internal +9, param -1): +1; ADR 0033 I2 S4 deem_circuit_set_e2e (6 deems: 3 anti-joins, 3 distinct; leave-one-out: without it the other 277 hold every pin): +2; ADR 0033 I2 deem_circuit_matrix + deem_circuit_linear_e2e (leave-one-out: the other 274 hold every pin);: +1 wql_named_key_e2e skus
    "limit"       :   9,   # ADR 0033 I2 S5b envelope: deem_circuit_env_e2e (6 envelope deems) + matrix q_lim/q_dord (leave-one-out: without the fixture only q_lim/q_dord's own lines move): +1
    "generic"     :   1,
    "borrows"     :  45,   # +1: tag_names (#[derive_rel_source] borrows a String column: the projected `&str` borrows). PREVIOUSLY ADR 0020 §4.3 slice 2, the bulk insert pipe: +pass/deem_dml_bulk_insert (6 deems: 2 direct doors, dump and dump_tags; 4 refused, first reason `slice` for __dml_restock, __dml_add and __dml_tag, `borrows` for dump_names, whose rows lend the value handle; the only new fixture; leave-one-out: without it the other 301 hold every pin). PREVIOUSLY ADR 0020 §4.3 str -> str map as a source and DML target: +pass/deem_dml_str_str (6 deems, no direct door: first reason `borrows` for the 5 whose rows lend the leaf's `&str` key or the value handle, `slice` for __dml_add; the only new fixture; per-fixture A/B against a 0a2bfb1ae build: every other fixture unmoved; leave-one-out: without it the other 300 hold every pin). PREVIOUSLY ADR 0020 §4.3 str-key map (Z-set) as a source and DML target: +pass/deem_dml_str_key (9 deems, no direct door: first reason `borrows` for the 8 whose rows lend the leaf's `&str` key (__dml_drop_low, __dml_double_from, __dml_set_one, __dml_rename, __dml_copy_upto, __dml_bump_one, __dml_clear_all, dump), `slice` for __dml_add; the only new fixture; leave-one-out: without it the other 299 hold every pin of this gate). PREVIOUSLY ADR 0020 §4.3 DML slices 1b+1c: +pass/deem_dml_str_value (7 deems, the only new fixture; leave-one-out without it holds every pin): +4. PREVIOUSLY: +deem_generic_source_rel_columns (1 deem over a generic OrderedMapSource impl; leave-one-out: without it the other 294 hold every pin): +1 (first reason: the projected row borrows its source); PREVIOUSLY ADR 0033 I2 S6: deem_circuit_str_e2e (14 deems: str keys and outputs owned, rows rebuilt from refs: OUTQ +14, Arrange/hash/index +4, frame +4/+5, OUTHEAD +13, distinct carrier +1, refused +14 = aggregate +4, borrows +2, distinct +1, join +7; dumps +1, nb/slicestream +18, circuit-delta +60, walks +32 = internal +24, field +8) + the S6 ports by leave-one-out (wql_agg_wide_int_arg_e2e, wql_group_tuple_key_e2e, wql_incr_retract_footprint_identity, deem_local_item_e2e on step; footprint's namq moved to deem_circuit_row_noeq_fail, not in the corpus: OUTQ -2, OUTHEAD -1, frame/acc -1, isnap output -1, refused/aggregate -1, apply group frame -3, stored side -2, __ap -5, _apply -1, nb/slicestream -1; step's RetractAbsent walk of each d.<src> and the ported circuits: circuit-delta +107, walks +8 = internal +9, param -1): +2; #322 + ADR 0026 F1/F8 (+4 fixtures, 11 queries over hand-written sources; see walks_total): +1; wql_core_shapes (ADR 0031 R0: 8 deems, one per surface shape): +1; wql_chain_wide_e2e + wql_agg_wide_e2e + wql_ty_dict_wide_e2e (8 queries; control: without them every pin holds): +1; E9b demand: +1 wql_rel_demand_e2e; task #85: 18 -> 19
    "sel_prelude" :   2,   # +1 wql_comprehension_typed_e2e (E4.4)
    "whr_prelude" :   0,
    "fallible"    :  55,   # ADR 0059 U3: +pass/deem_dml_unique_not_key and +pass/deem_dml_positional_not_pos, 3 DML statements each (per-fixture from their plan.err: first reason, one per fixture: the update's `+ 1` / `* 10`). PREVIOUSLY deem `()` in EL: fail/wql_tuple_empty_fail RENAMED to pass/wql_tuple_unit (2 queries over a slice, both refused the door: first reasons slice 1, fallible 1 — `p.a * 2` can overflow). PREVIOUSLY ADR 0020 §4.3 multimap DML target: +pass/deem_dml_multimap (7 deems: 3 direct doors, __dml_untag, __dml_clear_all and dump; 4 refused, first reason `fallible` for __dml_bump, __dml_rekey and __dml_copy_low (checked `+`) and `slice` for __dml_tag; the only new fixture; leave-one-out: without it the other 298 hold every pin of this gate). PREVIOUSLY ADR 0020 §4.3 DML slice 1a, leave-one-out over the two new fixtures: +3 pass/deem_dml_ordered_map (8 deems: 7 DML statements lowered to `__dml_<n>` queries + 1 dump; an insert whose query does not read its target is not handed it, so no target drain). PREVIOUSLY ADR 0033 I9: deem_circuit_explain_e2e (6 deems, 5 recursive SCCs, one a min; its own facts: OUTQ +6, OUTR +1, FPACC +7, Arrange/index +27, hash +9, query output +6, refused +6 all fallible, derived frontier +19, frontier +15, novelty lattice / roster +1, novelty set +18, over-deletion +4, rel dedup +1); ADR 0033 I7 lattice: deem_circuit_lattice_e2e + deem_circuit_lattice_negcycle (4 lattice deems, leave-one-out: without them only RCRUN moves) +4 (each recursive deem fallible first, as p1/p2); ADR 0033 I6: deem_circuit_recompute_e2e (3 deems, its own facts) +2 (p1, p2); ADR 0033 I4: deem_circuit_rec_e2e +6; ADR 0033 I2 S4 rels deem_circuit_rel_e2e (6 deems over non-recursive rels; leave-one-out: without it the other 278 hold every pin): +1; ADR 0033 I2 deem_circuit_matrix + deem_circuit_linear_e2e (leave-one-out: the other 274 hold every pin); deem_bitwise_e2e (7 queries; the shift's checked amount makes one door fallible; leave-one-out: the other fixtures hold every pin): +1; ADR 0026 F12 (a division by a positive literal is unchecked, so 13 doors are no longer fallible: first reason fallible -> slice): -13; wql_chain_wide_e2e + wql_agg_wide_e2e + wql_ty_dict_wide_e2e (8 queries; control: without them every pin holds): +1;: +1 wql_lit_suffix_e2e big;   #: 30 -> 34, wql_arith_128_tower_e2e qplus/qneg/umul/udiv;   #: 29 -> 30 — wql_arith_narrow_e2e: negd left (refused, unsigned neg), twice/roundt/dec came; all checked arithmetic
    "slice"       : 110,   # +1 (ADR 0020 ctas: +pass/deem_ctas, one deem `insert into`; first reason `slice`). PREVIOUSLY +2. wql join-variable fix: +pass/deem_join_where_other_side (glob; the only new fixture; 4 deems: fill_a/fill_b DML inserts, own_at/cross_at joins): fill_a/fill_b, first reason slice. PREVIOUSLY +1. ADR 0020 §10 step 4: +pass/deem_ingest_dense (the only new fixture; 1 deem, __dml_restock, a DML query over a slice: 1 query output, refused, first reason `slice`). PREVIOUSLY ADR 0059 U3: +pass/deem_dml_unique_not_key and +pass/deem_dml_positional_not_pos, 3 DML statements each (per-fixture from their plan.err: first reason, one per fixture: the insert over `src`). PREVIOUSLY ADR 0059 R1a: +1: pass/wql_generic_alias_column_as_int (glob, squeue row closed: one slice query, first reason slice) (leave-one-out over a facts copy: without qc, and without the alias fixture, each moves only its own lines). PREVIOUSLY type_decl_kind: +4 (pass/wql_imported_enum_struct_column_e2e and wql_alias_and_ordering_column_e2e, 2 slice queries each). PREVIOUSLY deem `()` in EL: fail/wql_tuple_empty_fail RENAMED to pass/wql_tuple_unit (2 queries over a slice, both refused the door: first reasons slice 1, fallible 1 — `p.a * 2` can overflow). PREVIOUSLY ADR 0042 E3 streaming DML: +pass/deem_dml_stream_insert (the only new fixture; 3 queries: copy and copy_up direct doors over the container source, read once; copy_sl refused, first reason slice). PREVIOUSLY ADR 0020 §4.3 slice 2, the bulk insert pipe: +pass/deem_dml_bulk_insert (6 deems: 2 direct doors, dump and dump_tags; 4 refused, first reason `slice` for __dml_restock, __dml_add and __dml_tag, `borrows` for dump_names, whose rows lend the value handle; the only new fixture; leave-one-out: without it the other 301 hold every pin). PREVIOUSLY ADR 0020 §4.3 str -> str map as a source and DML target: +pass/deem_dml_str_str (6 deems, no direct door: first reason `borrows` for the 5 whose rows lend the leaf's `&str` key or the value handle, `slice` for __dml_add; the only new fixture; per-fixture A/B against a 0a2bfb1ae build: every other fixture unmoved; leave-one-out: without it the other 300 hold every pin). PREVIOUSLY ADR 0020 §4.3 str-key map (Z-set) as a source and DML target: +pass/deem_dml_str_key (9 deems, no direct door: first reason `borrows` for the 8 whose rows lend the leaf's `&str` key (__dml_drop_low, __dml_double_from, __dml_set_one, __dml_rename, __dml_copy_upto, __dml_bump_one, __dml_clear_all, dump), `slice` for __dml_add; the only new fixture; leave-one-out: without it the other 299 hold every pin of this gate). PREVIOUSLY ADR 0020 §4.3 multimap DML target: +pass/deem_dml_multimap (7 deems: 3 direct doors, __dml_untag, __dml_clear_all and dump; 4 refused, first reason `fallible` for __dml_bump, __dml_rekey and __dml_copy_low (checked `+`) and `slice` for __dml_tag; the only new fixture; leave-one-out: without it the other 298 hold every pin of this gate). PREVIOUSLY ADR 0020 §4.3 DML slices 1b+1c: +pass/deem_dml_str_value (7 deems, the only new fixture; leave-one-out without it holds every pin): +2. PREVIOUSLY ADR 0020 §4.3 DML slice 1a, leave-one-out over the two new fixtures: +1 pass/deem_dml_ordered_map (8 deems: 7 DML statements lowered to `__dml_<n>` queries + 1 dump; an insert whose query does not read its target is not handed it, so no target drain). PREVIOUSLY ADR 0033 I5 (the compiled tier deleted; A/B per fixture against a 03172d191 build, whose own gate holds every old pin once deem_circuit_f64_out_e2e — added there unpinned — is left out): untouched fixtures only LOSE lines, all of the deleted tier (handle epoch/apply/retract fns, the DRed od/incr SCC driver copies), plus 11 circuit translated->gap (c28914f24's representative-row gap); split as untouched / 8 deleted DRed fixtures / 13 ports / new deem_circuit_rederived_refusals_e2e / f64_out: slice f64_out +1; PREVIOUSLY ADR 0033 I2 deem_circuit_matrix + deem_circuit_linear_e2e (leave-one-out: the other 274 hold every pin); wql_domain_layer_blob_str_plus_e2e (fail -> pass; leave-one-out: the other fixtures hold every pin): +1; deem_str_concat_e2e + deem_merge_join_memoria_e2e (leave-one-out: the other 263 hold every pin): +1; ADR 0026 F12 (a division by a positive literal is unchecked, so 13 doors are no longer fallible: first reason fallible -> slice): +13; deem_local_item_e2e (+1 fixture; the other 251 hold every pin): +5; #737 (+1 fixture wql_whole_row_select_e2e: far, first_far, adults; every other fixture's gen + trace byte-identical): adults: +1; ADR 0031 R4.5a (+1 fixture wql_const_typed_e2e: q, capped — two filtered scans; every other fixture's gen + trace byte-identical): 2 queries: +2; ADR 0031 R4.4 (+1 fixture wql_wide_lit_e2e: tops, high, seeded; every other fixture's gen + trace byte-identical): tops: +1; wql_rexpr_opt_ir rewritten through the surface (ADR 0031 R6.5: 6 deems; t_filtered is a scan over a slice param): +1; wql_known_names_e2e (one query): +1; wql_params_wide_e2e (one query, 70 parameters): +1; +1 wql_udf_wide_ret_e2e keys (E4.5);   #: +2 wql_lit_suffix_e2e scaled/lit
    "notfwd"      :  113,   # -1: tag_names moves to borrows (#[derive_rel_source] borrows a String column: its element is `&str`). PREVIOUSLY +1: big (#[derive_rel_source] on a generic struct: pass/deem_derive_rel_source +2 deems (big over &Bag<i64>, keyed over &Two<i64>)). PREVIOUSLY +2: tag_names, loud (ADR 0020 §6 #[derive_rel_source]: +pass/deem_derive_rel_source (glob; the only new fixture; 3 deems over derived native relations: vip_total join+group, tag_names and loud scans)). PREVIOUSLY +1: tick_asc. deem ADR 0025 4b order check: +pass/deem_order_decl_lying_source_panics (the only new fixture; 1 deem, tick_asc over a native Iterator source declaring `order entry = key`: sort elided, refused notfwd, pulled by `.next()`; the debug-tier check text moved no other pin). PREVIOUSLY +1: tick_all, first reason notfwd (a native Iterator is not a forward batch producer). deem M6.3 globals: +pass/deem_static_mut_family_native_one_module (the only new fixture; 2 deems: ded_all, a family scan ordered by its key, takes the direct door with the sort elided; tick_all, a native Iterator source, is refused (notfwd), read once, pulled by `.next()`). PREVIOUSLY ADR 0059 U3: +pass/deem_dml_unique_not_key and +pass/deem_dml_positional_not_pos, 3 DML statements each (per-fixture from their plan.err: first reason, one per fixture: the delete over the hand-written target). PREVIOUSLY ADR 0020 §4.3 DML slice 1a, leave-one-out over the two new fixtures: +1 pass/deem_dml_ordered_map (8 deems: 7 DML statements lowered to `__dml_<n>` queries + 1 dump; an insert whose query does not read its target is not handed it, so no target drain). PREVIOUSLY ADR 0033 I5 (the compiled tier deleted; A/B per fixture against a 03172d191 build, whose own gate holds every old pin once deem_circuit_f64_out_e2e — added there unpinned — is left out): untouched fixtures only LOSE lines, all of the deleted tier (handle epoch/apply/retract fns, the DRed od/incr SCC driver copies), plus 11 circuit translated->gap (c28914f24's representative-row gap); split as untouched / 8 deleted DRed fixtures / 13 ports / new deem_circuit_rederived_refusals_e2e / f64_out: notfwd ports +1 (wql_incr_eligibility_matrix); PREVIOUSLY ADR 0033 D5 (f64 sum/avg canonical, exact int avg; A/B of the facts against a HEAD build: the corpus with only the three new fixtures' facts reproduces this run's census exactly, every other fixture unmoved): deem_circuit_fsum_e2e (5 group deems: OUTQ +9, Arrange/hash/index +1, gkey +5, gacc +6, gcnt +3, incsnap +4, qout +5, refused +5 = aggregate +5, epoch frames +13, __ep +13 / wrappers +4) + deem_agg_order_free_e2e (6 one-shot group deems, one rel: OUTQ +10, OUTR/rls/dedup/rel seam +1, Arrange/hash/index +1, gkey +6, gacc +6, gcnt +3, incsnap +4, qout +6, refused +6 = aggregate +5 + notfwd +1, epoch frames +12, __ep +12 / wrappers +4) + wql_el_avg_fsum_exact (no deem; fixtures +1); PREVIOUSLY ADR 0033 I4: the ports +2; ADR 0033 I2 S4 rels deem_circuit_rel_e2e (6 deems over non-recursive rels; leave-one-out: without it the other 278 hold every pin): +2; ADR 0033 I2 deem_circuit_matrix + deem_circuit_linear_e2e (leave-one-out: the other 274 hold every pin); ADR 0026 F6 deem_btreemap_order_e2e (7 queries; leave-one-out: the other 257 hold every pin but deem_btreemap_source's 4 queries, now streamed off BTreeRows): +4; deem_local_item_e2e (+1 fixture; the other 251 hold every pin): +1; #322 + ADR 0026 F1/F8 (+4 fixtures, 11 queries over hand-written sources; see walks_total): +2; ADR 0031 R4.1 (+4 fixtures wql_rel_col_{u64,u128,user_type,literal_type}_e2e; every other fixture's gen + trace byte-identical): user_type reach_from, literal q: +2; wql_rel_scc_hoist_e2e (ADR 0031 R7.2: one query; one recursive SCC with one hash-joined step over a slice param): +1: +1; wql_core_shapes (ADR 0031 R0: 8 deems, one per surface shape): +1; wql_ctr_col_hoist (3 container scans, 3 direct doors, #341) + wql_mapping_wide_e2e (2 queries over 11 fused rels: 22 rel sets, 2 notfwd refusals); control: without them every pin holds: +2; wql_rel_sips_edge_e2e (4 queries, demand through a traversal; control: without it every pin holds): +4; wql_chain_wide_e2e + wql_agg_wide_e2e + wql_ty_dict_wide_e2e (8 queries; control: without them every pin holds): +4; MST (magic sets by SIPS): +7 — recursive rels read bound are adorned copies `R__b<cols>` with their own magic rels, originals dead, non-recursive rels read whole; +1 fixture wql_rel_sips_e2e; rel sets: +1 wql_rel_many_e2e (one query, 70 rels); dynamic registry: +1 wql_rel_wide_e2e `long` (one query, 20 rels); rel cap 16: +2 wql_rel_wide_e2e (2 queries, 12 and 10 rels); live rels: +2 wql_rel_dead_e2e (two queries, five rels); E9e propagation: +1; merge of origin/main (#726): +1 deem_source_distinct (one filter query over a hand-written source, as main attributed it); E9c (recursive magic rule, MS_FALLIBLE): +2; E9b demand: +2 wql_rel_demand_e2e; E9a facts: +1 wql_rel_fact_e2e answer; #353: +1 s_bs; E8: +3 wql_gpath_magic_e2e (full_size, db_reach_size, db_seeds read a rel)
}
# ── ADR 0025 R-C2 — THE FIXPOINT PLANE'S SIX HEADS (FACT K) ─────────────────
# Every one of these was measured at the emitter BEFORE the node existed (the
# R-B0 discipline, re-run as R-C0 on 9395c3d1), and every one came back at the
# predicted value when the nodes landed. They are pinned per head AND on both
# sides — plan line count and emitted binding count — because the identity is
# what FACT K is about and a pin on one side alone would let both drift
# together.
#
#   222  fixpoint derived frontier    `__nd_<m>`
#   218  fixpoint novelty set         `__rs_<m>`
#   176  fixpoint frontier            `__dl_<m>`
#    46  over-deletion set            `__os_<m>`
#     4  fixpoint novelty lattice     `__best_<m>`   (the four lattice fixtures)
#     4  fixpoint lattice key roster  `__keys_<m>`
#   ---
#   670
#
# ⚠ THE TWO 4s ARE THE ARMS MOST WORTH PINNING, not the least. They fire on
# exactly four fixtures — `wql_rel_sssp_e2e`, `wql_rel_widest_path_e2e`,
# `wql_rel_neg_cycle_abort`, `wql_incr_eligibility_matrix` — and an arm that
# fires four times out of 670 is the arm a refactor silently routes into its
# neighbour. Identity (ii) is what would catch that, and these pins are what
# catch identity (ii) being satisfied by both sides moving at once.
# 2026-10-03 E8 #349 (magic sets for `**`): frontier/novelty/derived frontier +9 = the 9
# recursive rels of wql_gpath_magic_e2e (3 hand-written `full`, 6 programs'
# `__reach_g`); rel dedup set +24 = 6 one-shot rels of that fixture + 18
# `__mreach_<src>` magic rels, one per `**` program in the existing wql_/deem_
# corpus (20 programs carry one; 2 sit in query_*/derive_* fixtures outside
# this census) — the reach rel itself stays one recursive rel per program.
EXPECT_FPHEAD     = {"fixpoint derived frontier": 284,   # ADR 0033 I5 (the compiled tier deleted; A/B per fixture against a 03172d191 build, whose own gate holds every old pin once deem_circuit_f64_out_e2e — added there unpinned — is left out): untouched fixtures only LOSE lines, all of the deleted tier (handle epoch/apply/retract fns, the DRed od/incr SCC driver copies), plus 11 circuit translated->gap (c28914f24's representative-row gap); split as untouched / 8 deleted DRed fixtures / 13 ports / new deem_circuit_rederived_refusals_e2e / f64_out: derived frontier -129/-40/-39/+4/0; PREVIOUSLY ADR 0033 I9: deem_circuit_explain_e2e (6 deems, 5 recursive SCCs, one a min; its own facts: OUTQ +6, OUTR +1, FPACC +7, Arrange/index +27, hash +9, query output +6, refused +6 all fallible, derived frontier +19, frontier +15, novelty lattice / roster +1, novelty set +18, over-deletion +4, rel dedup +1); ADR 0033 I7 lattice: deem_circuit_lattice_e2e + deem_circuit_lattice_negcycle (4 lattice deems, leave-one-out: without them only RCRUN moves) +4; ADR 0033 I6: deem_circuit_recompute_e2e (3 deems, its own facts) +3: p, d, d; ADR 0033 I4: deem_circuit_rec_e2e +44, ports +8; ADR 0033 I2 deem_circuit_matrix + deem_circuit_linear_e2e (leave-one-out: the other 274 hold every pin); subsume: deem_subsume_e2e + deem_subsume_rec_e2e (leave-one-out: the other 260 hold every pin): +4; eqrel: deem_eqrel_e2e (5 deems) + wql_rel_fact_e2e (e) (leave-one-out: the other 258 hold every pin): +19; deem_rel_left_join_e2e (+1 fixture; the other 254 hold every pin): +1; deem_local_item_e2e (+1 fixture; the other 251 hold every pin): +4; outer join + recursive-SCC aggregates + #744 (+6 fixtures, leave-one-out; the other 245 hold every pin): rel_group_in_cycle +4, rel_lattice_mutual +2: +6; multi-key recursive aggregates (+1 fixture wql_rel_lattice_multikey_e2e: dist — one recursive lattice rel keyed by (node, mode), one hash-joined step, order by; every other fixture's gen + trace byte-identical): +1; lattice over str / Ord + Copy (+1 fixture wql_rel_lattice_ord_e2e: least_tag, top_lvl — two recursive lattice rels, one hash-joined step each, order by; every other fixture's gen + trace byte-identical): +2; recursive min/max over any integer/bool (+1 fixture wql_rel_lattice_u64_e2e: dist — one recursive lattice rel, one hash-joined step, order by; every other fixture's gen + trace byte-identical): +1; ADR 0031 R4.1 (+4 fixtures wql_rel_col_{u64,u128,user_type,literal_type}_e2e; every other fixture's gen + trace byte-identical): u128 4, user_type 1: +5; wql_rel_scc_hoist_e2e (ADR 0031 R7.2: one query; one recursive SCC with one hash-joined step over a slice param): +1: +1; wql_core_shapes (ADR 0031 R0: 8 deems, one per surface shape): +4; wql_rel_sips_edge_e2e (4 queries, demand through a traversal; control: without it every pin holds): +14; wql_chain_wide_e2e + wql_agg_wide_e2e + wql_ty_dict_wide_e2e (8 queries; control: without them every pin holds): +3; MST (magic sets by SIPS): +78 — recursive rels read bound are adorned copies `R__b<cols>` with their own magic rels, originals dead, non-recursive rels read whole; +1 fixture wql_rel_sips_e2e; rel cap 16: +7 wql_rel_wide_e2e (2 queries, 12 and 10 rels); E9e propagation: +7 each (5 wql_rel_demand_chain_e2e (3 queries), 2 one program each in wql_mapping_generic_e2e and wql_ontology_showcase_e2e that propagation now reaches), dedup +4 (wql_rel_demand_chain_e2e (3 queries)); E9d join-key seeds: +1 each and dedup +3 (1 wql_rel_demand_e2e reach_starts (one query), 2 any_engines_full (wql_gpath_magic_e2e) and one deem_mat_ground_witness query, whose first join reads a user rel); E9c (recursive magic rule, MS_FALLIBLE): +8, novelty +8, frontier +7, over-deletion +1, dedup +1 — wql_rel_demand_e2e +4 queries (reach_rl_all, anc, reach_wide, div_guard); existing programs unchanged (measured against LOGOS_DEEM_NO_DEMAND=moving); E9a facts: +1 each and rel dedup set +2 (wql_rel_fact_e2e); #353: +1 each (and rel dedup set +3): s_bs fuses the mapping's rels
                     "fixpoint novelty set": 265,   # ADR 0033 I5 (the compiled tier deleted; A/B per fixture against a 03172d191 build, whose own gate holds every old pin once deem_circuit_f64_out_e2e — added there unpinned — is left out): untouched fixtures only LOSE lines, all of the deleted tier (handle epoch/apply/retract fns, the DRed od/incr SCC driver copies), plus 11 circuit translated->gap (c28914f24's representative-row gap); split as untouched / 8 deleted DRed fixtures / 13 ports / new deem_circuit_rederived_refusals_e2e / f64_out: novelty set -129/-40/-39/+4/0; PREVIOUSLY ADR 0033 I9: deem_circuit_explain_e2e +18 (its own facts); ADR 0033 I6: deem_circuit_recompute_e2e +1 (p1's subsume rel; its own facts); ADR 0033 I4: deem_circuit_rec_e2e +44, ports +8; ADR 0033 I2 deem_circuit_matrix + deem_circuit_linear_e2e (leave-one-out: the other 274 hold every pin): +4; subsume: deem_subsume_e2e + deem_subsume_rec_e2e (leave-one-out: the other 260 hold every pin): +3; eqrel: deem_eqrel_e2e (5 deems) + wql_rel_fact_e2e (e) (leave-one-out: the other 258 hold every pin): +19; deem_rel_left_join_e2e (+1 fixture; the other 254 hold every pin): +1; deem_local_item_e2e (+1 fixture; the other 251 hold every pin): +4; outer join + recursive-SCC aggregates + #744 (+6 fixtures, leave-one-out; the other 245 hold every pin): rel_group_in_cycle +4: +4; ADR 0031 R4.1 (+4 fixtures wql_rel_col_{u64,u128,user_type,literal_type}_e2e; every other fixture's gen + trace byte-identical): u128 4, user_type 1: +5; wql_rel_scc_hoist_e2e (ADR 0031 R7.2: one query; one recursive SCC with one hash-joined step over a slice param): +1: +1; wql_core_shapes (ADR 0031 R0: 8 deems, one per surface shape): +4; wql_rel_sips_edge_e2e (4 queries, demand through a traversal; control: without it every pin holds): +14; wql_chain_wide_e2e + wql_agg_wide_e2e + wql_ty_dict_wide_e2e (8 queries; control: without them every pin holds): +3; MST (magic sets by SIPS): +78 — recursive rels read bound are adorned copies `R__b<cols>` with their own magic rels, originals dead, non-recursive rels read whole; +1 fixture wql_rel_sips_e2e; rel cap 16: +6 wql_rel_wide_e2e (2 queries, 12 and 10 rels); E9b demand: +12 wql_rel_demand_e2e -12 the 8 existing programs the rewrite now touches (derived frontier the same)
                     "fixpoint frontier": 284,   # ADR 0033 I5 (the compiled tier deleted; A/B per fixture against a 03172d191 build, whose own gate holds every old pin once deem_circuit_f64_out_e2e — added there unpinned — is left out): untouched fixtures only LOSE lines, all of the deleted tier (handle epoch/apply/retract fns, the DRed od/incr SCC driver copies), plus 11 circuit translated->gap (c28914f24's representative-row gap); split as untouched / 8 deleted DRed fixtures / 13 ports / new deem_circuit_rederived_refusals_e2e / f64_out: frontier -86/-30/-26/+4/0; PREVIOUSLY ADR 0033 I9: deem_circuit_explain_e2e (6 deems, 5 recursive SCCs, one a min; its own facts: OUTQ +6, OUTR +1, FPACC +7, Arrange/index +27, hash +9, query output +6, refused +6 all fallible, derived frontier +19, frontier +15, novelty lattice / roster +1, novelty set +18, over-deletion +4, rel dedup +1); ADR 0033 I7 lattice: deem_circuit_lattice_e2e + deem_circuit_lattice_negcycle (4 lattice deems, leave-one-out: without them only RCRUN moves) +4; ADR 0033 I6: deem_circuit_recompute_e2e (3 deems, its own facts) +3: p, d, d; ADR 0033 I4: deem_circuit_rec_e2e +34, ports +6; ADR 0033 I2 deem_circuit_matrix + deem_circuit_linear_e2e (leave-one-out: the other 274 hold every pin): +3; subsume: deem_subsume_e2e + deem_subsume_rec_e2e (leave-one-out: the other 260 hold every pin): +4; eqrel: deem_eqrel_e2e (5 deems) + wql_rel_fact_e2e (e) (leave-one-out: the other 258 hold every pin): +18; deem_rel_left_join_e2e (+1 fixture; the other 254 hold every pin): +1; deem_local_item_e2e (+1 fixture; the other 251 hold every pin): +3; outer join + recursive-SCC aggregates + #744 (+6 fixtures, leave-one-out; the other 245 hold every pin): rel_group_in_cycle +3, rel_lattice_mutual +2: +5; multi-key recursive aggregates (+1 fixture wql_rel_lattice_multikey_e2e: dist — one recursive lattice rel keyed by (node, mode), one hash-joined step, order by; every other fixture's gen + trace byte-identical): +1; lattice over str / Ord + Copy (+1 fixture wql_rel_lattice_ord_e2e: least_tag, top_lvl — two recursive lattice rels, one hash-joined step each, order by; every other fixture's gen + trace byte-identical): +2; recursive min/max over any integer/bool (+1 fixture wql_rel_lattice_u64_e2e: dist — one recursive lattice rel, one hash-joined step, order by; every other fixture's gen + trace byte-identical): +1; ADR 0031 R4.1 (+4 fixtures wql_rel_col_{u64,u128,user_type,literal_type}_e2e; every other fixture's gen + trace byte-identical): u128 3, user_type 1: +4; wql_rel_scc_hoist_e2e (ADR 0031 R7.2: one query; one recursive SCC with one hash-joined step over a slice param): +1: +1; wql_core_shapes (ADR 0031 R0: 8 deems, one per surface shape): +3; wql_rel_sips_edge_e2e (4 queries, demand through a traversal; control: without it every pin holds): +12; wql_chain_wide_e2e + wql_agg_wide_e2e + wql_ty_dict_wide_e2e (8 queries; control: without them every pin holds): +3; MST (magic sets by SIPS): +81 — recursive rels read bound are adorned copies `R__b<cols>` with their own magic rels, originals dead, non-recursive rels read whole; +1 fixture wql_rel_sips_e2e; rel cap 16: +7 wql_rel_wide_e2e (2 queries, 12 and 10 rels); E9b demand: +10 wql_rel_demand_e2e -8 (the four recursive programs' DRed helpers)
                     "fixpoint novelty lattice": 19,   # ADR 0033 I9: deem_circuit_explain_e2e (6 deems, 5 recursive SCCs, one a min; its own facts: OUTQ +6, OUTR +1, FPACC +7, Arrange/index +27, hash +9, query output +6, refused +6 all fallible, derived frontier +19, frontier +15, novelty lattice / roster +1, novelty set +18, over-deletion +4, rel dedup +1); ADR 0033 I7 lattice: deem_circuit_lattice_e2e + deem_circuit_lattice_negcycle (4 lattice deems, leave-one-out: without them only RCRUN moves) +4; ADR 0033 I6: deem_circuit_recompute_e2e +2 (p2/p3's recursive min; its own facts); subsume: deem_subsume_e2e + deem_subsume_rec_e2e (leave-one-out: the other 260 hold every pin): +1; outer join + recursive-SCC aggregates + #744 (+6 fixtures, leave-one-out; the other 245 hold every pin): rel_lattice_mutual +2: +2; multi-key recursive aggregates (+1 fixture wql_rel_lattice_multikey_e2e: dist — one recursive lattice rel keyed by (node, mode), one hash-joined step, order by; every other fixture's gen + trace byte-identical): +1; lattice over str / Ord + Copy (+1 fixture wql_rel_lattice_ord_e2e: least_tag, top_lvl — two recursive lattice rels, one hash-joined step each, order by; every other fixture's gen + trace byte-identical): +2; recursive min/max over any integer/bool (+1 fixture wql_rel_lattice_u64_e2e: dist — one recursive lattice rel, one hash-joined step, order by; every other fixture's gen + trace byte-identical): +1; rel cap 16: +1 wql_rel_wide_e2e (hops)
                     "fixpoint lattice key roster": 19,   # ADR 0033 I9: deem_circuit_explain_e2e (6 deems, 5 recursive SCCs, one a min; its own facts: OUTQ +6, OUTR +1, FPACC +7, Arrange/index +27, hash +9, query output +6, refused +6 all fallible, derived frontier +19, frontier +15, novelty lattice / roster +1, novelty set +18, over-deletion +4, rel dedup +1); ADR 0033 I7 lattice: deem_circuit_lattice_e2e + deem_circuit_lattice_negcycle (4 lattice deems, leave-one-out: without them only RCRUN moves) +4; ADR 0033 I6: deem_circuit_recompute_e2e +2 (p2/p3's recursive min; its own facts); subsume: deem_subsume_e2e + deem_subsume_rec_e2e (leave-one-out: the other 260 hold every pin): +1; outer join + recursive-SCC aggregates + #744 (+6 fixtures, leave-one-out; the other 245 hold every pin): rel_lattice_mutual +2: +2; multi-key recursive aggregates (+1 fixture wql_rel_lattice_multikey_e2e: dist — one recursive lattice rel keyed by (node, mode), one hash-joined step, order by; every other fixture's gen + trace byte-identical): +1; lattice over str / Ord + Copy (+1 fixture wql_rel_lattice_ord_e2e: least_tag, top_lvl — two recursive lattice rels, one hash-joined step each, order by; every other fixture's gen + trace byte-identical): +2; recursive min/max over any integer/bool (+1 fixture wql_rel_lattice_u64_e2e: dist — one recursive lattice rel, one hash-joined step, order by; every other fixture's gen + trace byte-identical): +1; rel cap 16: +1 wql_rel_wide_e2e (hops)
                     # R-C3 — 1:1 with `rel result`; see the identity below.
                     "rel dedup set": 288}   # ADR 0020 §4.3 DML slice 1a, leave-one-out over the two new fixtures: +1 pass/deem_dml_ordered_map (8 deems: 7 DML statements lowered to `__dml_<n>` queries + 1 dump; an insert whose query does not read its target is not handed it, so no target drain). PREVIOUSLY ADR 0033 I5 (the compiled tier deleted; A/B per fixture against a 03172d191 build, whose own gate holds every old pin once deem_circuit_f64_out_e2e — added there unpinned — is left out): untouched fixtures only LOSE lines, all of the deleted tier (handle epoch/apply/retract fns, the DRed od/incr SCC driver copies), plus 11 circuit translated->gap (c28914f24's representative-row gap); split as untouched / 8 deleted DRed fixtures / 13 ports / new deem_circuit_rederived_refusals_e2e / f64_out: rel dedup 0/0/+1/0/0 (wql_incr_eligibility_matrix no_rowsel_rel); PREVIOUSLY ADR 0033 D5 (f64 sum/avg canonical, exact int avg; A/B of the facts against a HEAD build: the corpus with only the three new fixtures' facts reproduces this run's census exactly, every other fixture unmoved): deem_circuit_fsum_e2e (5 group deems: OUTQ +9, Arrange/hash/index +1, gkey +5, gacc +6, gcnt +3, incsnap +4, qout +5, refused +5 = aggregate +5, epoch frames +13, __ep +13 / wrappers +4) + deem_agg_order_free_e2e (6 one-shot group deems, one rel: OUTQ +10, OUTR/rls/dedup/rel seam +1, Arrange/hash/index +1, gkey +6, gacc +6, gcnt +3, incsnap +4, qout +6, refused +6 = aggregate +5 + notfwd +1, epoch frames +12, __ep +12 / wrappers +4) + wql_el_avg_fsum_exact (no deem; fixtures +1); PREVIOUSLY ADR 0033 I9: deem_circuit_explain_e2e +1 (its own facts); ADR 0033 I4: deem_circuit_rec_e2e +2; ADR 0033 I2 outer joins: deem_circuit_outer_e2e (6 left-join deems; Outer reads the Probe and Anti delta Z-sets, so circuit-delta .next() grows with it) + matrix q_full/q_lrel (2 refused shapes; leave-one-out: without the fixture only q_full/q_lrel's own lines move: OUTQ +2, OUTR +1, ARRANGE/HASHJOIN/INDEX +2, REFUSED +2, join +2, rel dedup +1, walks_fixpoint +1, walks_param +2): +1; ADR 0033 I2 S5 deem_circuit_group_e2e (6 group deems; leave-one-out: without it the other 279 hold every pin): +1; ADR 0033 I2 S4 rels deem_circuit_rel_e2e (6 deems over non-recursive rels; leave-one-out: without it the other 278 hold every pin): +6; ADR 0033 I2 deem_circuit_matrix + deem_circuit_linear_e2e (leave-one-out: the other 274 hold every pin): +1; MST: -8; rel sets: +70 wql_rel_many_e2e; dynamic registry: +20 wql_rel_wide_e2e `long`; rel cap 16: +17 wql_rel_wide_e2e; live rels: +5 wql_rel_dead_e2e (every helper is still emitted)
# The DEBT LEDGER: ground tokens the corpus does not reach. Checked in BOTH
# directions — a token here that IS witnessed fails just as loudly.
UNWITNESSED = {
    # the order axis: refusals no corpus query provokes
    # WG_MAX_FL left 2026-10-03: wql_gpath_magic_e2e `pool_leaves` (two `**`
    # in one path = 5 floatable sources) is its first witness.
    # WG_NO_STEP and WG_ONE_FLOAT left 2026-10-04 REFUTED, not witnessed: both
    # sites are unreachable by construction (no-step chains are never decided;
    # the first step is checked floatable before the set is counted). CONTROL:
    # a panic at both left all 307 wql/deem tests green, the same panic in the
    # WG_NO_SORT arm failed a join fixture. They are invariants now.
    # WG_UNDECIDED left 2026-10-04 WITNESSED by wql_order_undecided_step_e2e (a
    # classic join after a traversal, under `order by`); its sentence named the
    # wrong cause (a rel body's chain) and was corrected with it.
    # WG_CROSS left 2026-10-04 REFUTED: every floatable step has an `on`; a
    # panic at its site left all 309 wql/deem tests green.
    # WG_NO_SIZE, SZ_RUN_STREAMS and SZ_PREP_STREAMS left 2026-10-04 REFUTED:
    # `order by` (the only way into the size facts) materializes every join
    # source, so no streamed side is classified; a panic at the three sites
    # left all 309 wql/deem tests green.
    # RJ_PREDBASE left 2026-10-04 WITNESSED by wql_order_pred_base_e2e (a step
    # whose `on` reads one side only); its sentence named a wrong cause ("its
    # other side") and was corrected with it. RJ_PREDPIN and RJ_SHAPE left the
    # same day REFUTED: once a step's `on` is scoped (no later var, no anti var:
    # plan_walker::stamp_steps), the last-bound var is floatable and C5 maps the
    # identity onto itself. A panic at both sites left all 306 wql/deem tests
    # green; the same panic at RJ_PREDBASE failed its witness.
    # ⚠ NO `MG_*` ENTRY REMAINS, AND THE ABSENCE IS THE LOAD-BEARING PART (S2h).
    # This block used to hold `MG_REL_BLOCK`, `MG_UNDECIDED`, `MG_GPATH` and
    # `MG_UNPROVEN` as the S2 debt ledger. Three are now witnessed by
    # `deem_mat_ground_witness` and the fourth was refuted and deleted from the
    # vocabulary — the header carries the argument and the control for each.
    # Because the partition is checked in BOTH directions, every one of the eight
    # surviving materialization grounds is now asserted to be REACHED by the
    # corpus: `MG_SECOND_USE`, `MG_ORDER_BY`, `MG_REL_BLOCK`, `MG_RESCAN`,
    # `MG_UNDECIDED`, `MG_REGROUP`, `MG_JOIN_BUILD`, `MG_UNPROVEN` (+ the absence
    # ground `MG_CONTAINER`). A fixture deleted or a query rewritten so that one
    # of them goes quiet is a red here, which is the property the debt ledger was
    # standing in for.
}

def bad(msg):
    fail.append(msg)

# ── the vocabularies, EXTRACTED FROM THE SOURCE ──────────────────────────────
def fn_body(src, name):
    i = src.index("fn " + name + "(")
    j = src.index("\n}\n", i)
    return src[i:j]

why = open(WHY_SRC, encoding="utf-8").read()
apl = open(AP_SRC, encoding="utf-8").read()

vocab = {}   # token -> probe sentence prefix
for fname, pfx in (("wg_words", ""), ("rj_words", ""),
                   ("sz_run_words", "SZ_RUN_"), ("sz_no_prepare_words", "SZ_PREP_")):
    body = fn_body(why, fname)
    pairs = re.findall(r'if \w+ == (\w+)\(\)[^\n]*\{\s*\n?\s*return "(.*?)";', body, re.S)
    if not pairs:
        bad(f"the vocabulary extractor read ZERO sentences out of `{fname}` — "
            f"the census would have been vacuously green")
    for tok, sent in pairs:
        # `SZ_RUN_` + `SZ_STREAMS` would name one ground twice. The channel
        # prefix replaces the token's own, so the census prints the name the ADR
        # and this file both use: `SZ_RUN_STREAMS`.
        key = pfx + tok[3:] if pfx and tok.startswith("SZ_") else (pfx + tok if pfx else tok)
        vocab[key] = sent[:55]
# ⚠ TWO PREFIXES SINCE THE GROUP FRAME LANDED (ADR 0025 §8). `MG_*` grounds a
# MATERIALIZATION (or the absence of one); `AG_*` grounds a column of the
# aggregate's GROUP FRAME, which is the operator's own state and not an adapter
# over a stream — the reason it is a field rather than a node kind is argued at
# the definitions. Both are TOKENS and both are matched by exact equality on a
# trace line's ground field; the prefixes stay distinct so the census can print
# which vocabulary a ground belongs to and so that neither can be extracted by
# accident when the other's shape changes.
for tok, sent in re.findall(r'pub fn ((?:MG|AG)_\w+)\(\) -> &(?:\x27static )?str\s*\{ return "(.*?)"; \}', apl):
    vocab[tok] = sent
if len([k for k in vocab if k.startswith("MG_")]) < 8:
    bad("fewer than 8 MG_* grounds extracted — the materialization vocabulary "
        "was not read")
if len([k for k in vocab if k.startswith("AG_")]) < 4:
    bad("fewer than 4 AG_* grounds extracted — the group-frame vocabulary was "
        "not read, and every clause about it below would be vacuously green")

# ── the sweep's output ───────────────────────────────────────────────────────
errs = sorted(glob.glob(os.path.join(OD, "*.err")))
if len(errs) != NFIX:
    bad(f"{len(errs)} traces for {NFIX} fixtures — a worker died silently")
if NFIX != EXPECT_FIXTURES:
    bad(f"corpus is {NFIX} fixtures, pin says {EXPECT_FIXTURES} — re-derive the "
        f"census (every number below is measured against the corpus)")

failed = set()
fp = os.path.join(OD, "_failed")
if os.path.exists(fp):
    failed = {l.strip() for l in open(fp) if l.strip()}
if failed != EXPECT_FAILED:
    bad(f"standalone compile failures {sorted(failed)} != pinned "
        f"{sorted(EXPECT_FAILED)}")

# ⚠ THE FOURTH GROUP IS THE SENTENCE, AND IT IS CAPTURED SO IT CAN BE CHECKED
# (FACT F, S2h). The ground and the justification are two fields and only the
# ground was ever asserted; a node with a ground and an EMPTY sentence is the
# silent materialization this whole gate exists to catch, moved one field over.
# ⚠ ADR 0025 R-G ADDED THE FOURTH ALTERNATIVE, AND ADDING IT IS NOT OPTIONAL.
# This regex is what makes a rel COUNT AS NAMED for FACT A: a rel that reports
# the `materialize` mode and matches nothing here is a materialization with no
# ground. The fixpoint accumulator used to be named by the `no materialization
# on already a buffer` branch below — falsely, which is what R-G corrects — so
# a head added without coming here turns 39 fixtures red rather than passing
# unnoticed. `NODEK` maps the head to its counter key; the three original kinds
# are their own keys.
NODE = re.compile(r'^\[plan\] ([a-z_0-9]+) -> (drain|sort|arrange|fixpoint accumulator|rel result landing) on ([^(]*?)\s+\((.*)$')
NODEK = {"fixpoint accumulator": "fpacc", "rel result landing": "rlnd"}
VERB = re.compile(r'^\[plan\] ([a-z_0-9]+) -> ([a-z ]+?)\s')
# ⚠ `key vector` IS NOT A NODE KIND and must not be spelled `sort` (S2d). The
# fourth whitespace field of a trace line is what every reader of this channel —
# `NODE` above, `plan_nodes_gate`'s awk — takes for the verb, so a line reading
# `-> sort keys on …` would be counted as a Sort node by both. The verdict word
# is therefore its own.
KEYV = re.compile(r'^\[plan\] ([a-z_0-9]+) -> key vector on ')
# ── THE GROUP FRAME'S FOUR VERDICTS (ADR 0025 §8) ────────────────────────────
# Read by the same rule as `key vector` above and for the same reason: these are
# FIELDS of the aggregate the plan already carries, so their verdict words are
# their own and none of them is a node kind. In particular the group table is
# NOT spelled `arrange` — the census pins `#(arrange nodes) == #(emitted index
# bindings)`, and an arrange node is the claim that the artifact built an index,
# which a linear `==` scan over `__g_key` did not. That identity is therefore a
# CONTROL on this stage rather than a casualty of it: it must not move.
FRAME = re.compile(r'^\[plan\] ([a-z_0-9]+) -> '
                   r'(group frame|accumulator|group count|representative row)'
                   r' on ([^(]*?)\s+\((.*)$')
OUTHEADS = ("query output bounded by limit", "query output distinct carrier",
            "query output", "rel result")
OUTHEAD = re.compile(r'^\[plan\] (\S+) -> (' + "|".join(OUTHEADS) +
                     r')(?: on .*?)?   \((.*)$')
outhead = collections.Counter()
FRAMEK = {"group frame": "gkey", "accumulator": "gacc",
          "group count": "gcnt", "representative row": "grow"}
# ── ADR 0025 R-C2 — THE FIXPOINT PLANE'S SIX HEADS (FACT K) ──────────────────
# Read by the same rule as the output seam: the head is matched EXACTLY after
# the ` on <row type>` tail is stripped, so a seventh fixpoint form added later
# lands in NEITHER bucket and FACT K reds rather than passing unnamed. The
# order is longest-first for the same reason `OUTHEADS` is: `fixpoint novelty
# lattice` must be tried before `fixpoint novelty set` cannot match it, but
# alternation is first-match and a prefix that is also a whole head would
# otherwise win.
# ADR 0033 I5 — heads of the deleted compiled tier; any line under one is red.
DEADHEADS = ("incremental snapshot output", "over-deletion set",
             "retraction snapshot group frame", "retraction snapshot relation",
             "retraction snapshot latch", "apply snapshot group frame",
             "apply snapshot multiplicity map", "apply snapshot stored side",
             "epoch snapshot group frame", "epoch snapshot relation",
             "epoch snapshot latch", "over-deletion candidates",
             "epoch input working set", "member total working set",
             "preserved input", "latch out-param", "derived suffix",
             "removed rows", "work counter")
DEADHEAD = re.compile(r'^\[plan\] \S+ -> (' + "|".join(DEADHEADS) + r')(?: on |   \()')
FPHEADS = ("fixpoint derived frontier", "fixpoint novelty lattice",
           "fixpoint lattice key roster", "fixpoint novelty set",
           "fixpoint frontier", "rel dedup set")
FPHEAD = re.compile(r'^\[plan\] (\S+) -> (' + "|".join(FPHEADS) +
                    r')(?: on .*?)?   \((.*)$')
FPK = {"fixpoint frontier": "fdl", "fixpoint derived frontier": "fnd",
       "fixpoint novelty set": "frs",
       "fixpoint novelty lattice": "fbe", "fixpoint lattice key roster": "fky",
       "rel dedup set": "frd"}
# THE GROUND SENTENCE PER HEAD, collected so the six can be asserted DISTINCT.
# This is the clause that makes "six heads, not one stamp" checkable instead of
# argued: a blanket stamp is exactly a set of heads sharing one sentence, and an
# emitter that collapsed the six grounds into one would keep every count in this
# gate green while destroying the only property the node was inserted for.
fpground = collections.defaultdict(set)

tot = dict(rcrun=0, drain=0, sort=0, arrange=0, it=0, ix=0, ks=0, kv=0, hj=0, pm=0, bfilt=0,
           fpacc=0, rlnd=0,
           container=0, readonce=0, elided=0, dead=0, materialize=0, stream=0,
           gkey=0, gcnt=0, grow=0, gacc=0,
           agkey=0, agcnt=0, agrow=0, agacc=0,
           outq=0, outr=0, aoutq=0, aouts=0, aoutr=0,
           # ADR 0025 §12 `direct` (S5-direct): the SECOND partition over the
           # three query-landing heads — which `_stream` door the query got.
           dxdirect=0, dxrefused=0, adx=0,
           ardb=0, arsb=0, arelb=0, arfa=0, arfaa=0, arelv=0,
           arls=0, arlsa=0, arelw=0,
           fdl=0, fnd=0, frs=0, fbe=0, fky=0, frd=0,
           afdl=0, afnd=0, afrs=0, afbe=0, afky=0, afrd=0)
witness = {k: 0 for k in vocab}
silent = []

# ── ADR 0025 §12 `direct` — THE REFUSAL CENSUS, IN CODE (2026-08-19) ─────────
# The per-clause breakdown of `EXPECT_REFUSED` used to live in a COMMENT beside
# the pin, which made it a claim nothing checked: the 491 could redistribute
# itself across the clauses in any way at all — an entire clause going to zero,
# or absorbing another one's population — and the gate stayed green, because a
# total is blind to its own partition. That is exactly the "two numbers that
# must add to a third" argument this gate applies everywhere else, applied one
# level down. So each clause is asserted, and the clauses must sum to the total.
#
# ⚠ THESE ARE FIRST-REASON COUNTS AND THEREFORE ORDER-DEPENDENT. The decision
# site (`rexpr_walk::emit_simple`) is an `else if` CASCADE, so a query that is
# both `order by` AND generic is counted ONCE, under whichever clause is asked
# first. A number here is "how many queries this clause was the FIRST true
# reason for", never "how many queries this clause is true of" — reordering the
# cascade moves these counts with no query changing, which is a re-derivation
# and not a regression. The cascade's own comment states why the SHAPE clauses
# are asked before the SOURCE clauses; this census is downstream of that order,
# and a stage that reorders must re-measure here.
#
# ⚠ THE PROBES ARE THE CLAUSE SENTENCES' DISTINCTIVE HEADS, and every refused
# line must match EXACTLY ONE of them: zero matches is a refusal clause nobody
# wrote down (the failure this whole census exists to prevent), two matches is a
# probe that stopped discriminating.
DXWHY = (
    # key            probe (a substring of the clause's own `dx_no`)
    ("singlerow",    "the query is single-row"),
    ("aggregate",    "the query is an AGGREGATE"),
    ("join",         "the query is a JOIN"),
    ("sort",         "an `order by` survived the S3 elision"),
    ("distinct",     "`distinct` is a fact about the WHOLE output"),
    ("limit",        "`limit` is read off `__out.len()`"),
    ("generic",      "the query is GENERIC"),
    ("borrows",      "the projected element BORROWS"),
    ("sel_prelude",  "the `select` reads an emitted PRELUDE binding"),
    ("whr_prelude",  "the `where` reads an emitted PRELUDE binding"),
    ("fallible",     "lowers through the CHECKED-ARITHMETIC tower"),
    ("slice",        "the source is a `deem` slice param"),
    ("notfwd",       "the source is not a forward batch producer"),
)
dxwhy = {k: 0 for k, _ in DXWHY}

for e in errs:
    b = os.path.basename(e)[:-4]
    text = open(e, encoding="utf-8", errors="replace").read()
    # ⚠ TWO PROBES, BECAUSE THE TWO VOCABULARIES ARE SHAPED DIFFERENTLY. A `WG_*`
    # / `RJ_*` / `SZ_*` sentence is a paragraph and a substring probe over the
    # trace is exact enough to be an identity. An `MG_*` ground is a TOKEN of two
    # or three words — `order by` occurs in 290 lines of this corpus that have
    # nothing to do with a Sort node — so those are counted by EXACT EQUALITY on
    # the ground field of a node line (and, for `MG_CONTAINER`, of the
    # "no materialization" line), which is the only place a ground token is ever
    # written. A short probe read as a sentence is how a census counts the
    # question instead of the answer.
    for tok, probe in vocab.items():
        if not tok.startswith(("MG_", "AG_")):
            witness[tok] += text.count(probe)
    nd = dict(outq=0, outr=0, drain=0, sort=0, arrange=0, hj=0, kv=0, fpacc=0, rlnd=0, bfilt=0,
              gkey=0, gcnt=0, grow=0, gacc=0,
              fdl=0, fnd=0, frs=0, fbe=0, fky=0, frd=0,
              # ADR 0025 §12 `direct` (S5-direct) — the door partition, per
              # fixture, so the plan/artifact identity is checked per fixture
              # and not only in the corpus total.
              dxdirect=0, dxrefused=0, adx=0, outrd=0)
    mat, named = set(), set()
    # The rels this query does not evaluate (`[plan] live rels -> not evaluated
    # on <rel>`, printed before its plan): their helper is still emitted and
    # checked, so its `rel result` has no prelude binding (FACT O).
    qdead = set()
    for line in text.splitlines():
        if line.startswith("[plan] live rels -> not evaluated on "):
            qdead.add(line.split(" -> not evaluated on ", 1)[1].split()[0])
        m = NODE.match(line)
        if m:
            rel, kind, gnd = m.group(1), m.group(2), m.group(3).strip()
            nd[NODEK.get(kind, kind)] += 1
            named.add(rel)
            for tok, probe in vocab.items():
                if tok.startswith("MG_") and probe == gnd:
                    witness[tok] += 1
            if not gnd:
                bad(f"[{b}] a `{kind}` node carries an EMPTY ground")
            # FACT F — EVERY NODE CARRIES A SENTENCE, NOT ONLY A GROUND (S2h).
            # Found by writing the `MG_UNPROVEN` witness: the node author pushed
            # the per-rel sentence, which was `""` for a rel the single-pass walk
            # never answered for, so the corpus's first unproven drain printed
            # `-> drain on unproven: no single-read proof ()` — a ground naming a
            # mechanism and no account of it. Since S2j the sentence is authored
            # WITH the node, in `plan_insert_drains`'s fallback loop, so the
            # empty case has no way to arise; this is the sensor that keeps it
            # that way, and it is a NEW assertion rather than a tightened one.
            if not m.group(4).strip().rstrip(")").strip():
                bad(f"[{b}] a `{kind}` node on ground `{gnd}` carries an EMPTY "
                    f"justification — a materialization named and not explained")
            continue
        # ── THE GROUP FRAME'S COLUMNS (ADR 0025 §8) ─────────────────────────
        # Counted by verdict, with the ground matched by EXACT EQUALITY exactly
        # as a node line's is, and the sentence asserted non-empty for the same
        # reason FACT F gives: a ground naming a mechanism with no account of it
        # is the silent materialization this gate exists to catch, one field
        # over. These do NOT enter `named` — a group frame is state the
        # aggregate builds, not the answer to "what did the plan build over this
        # rel", and letting it discharge FACT A would let an unexplained
        # materialization ride out on an aggregate's coat-tails.
        f = FRAME.match(line)
        if f:
            verb, gnd = f.group(2), f.group(3).strip()
            nd[FRAMEK[verb]] += 1
            for tok, probe in vocab.items():
                if tok.startswith("AG_") and probe == gnd:
                    witness[tok] += 1
            if not gnd:
                bad(f"[{b}] a `{verb}` group-frame line carries an EMPTY ground")
            if not f.group(4).strip().rstrip(")").strip():
                bad(f"[{b}] a `{verb}` line on ground `{gnd}` carries an EMPTY "
                    f"justification — group state named and not explained")
            continue
        # ADR 0025 R-B2 — the output seam. Matched on the head EXACTLY (the
        # ` on <elem type>` tail is stripped first), so a sixth head added by a
        # later stage lands in NEITHER bucket and FACT J reds — which is the
        # behaviour asked for: a new output form must come here and say which
        # landing it names, exactly as G2 forces in the instrument.
        # ADR 0033 I5 — the compiled incremental tier's heads are gone with its
        # emitter (FACTs L, M, P and the over-deletion set of FACT K). A line
        # under one of them is the tier coming back without its census.
        dm = DEADHEAD.match(line)
        if dm:
            bad(f"[{b}] a `{dm.group(1)}` plan line: the head left with the "
                f"compiled incremental tier (ADR 0033 I5) and no clause of this "
                f"gate counts it")
        om = OUTHEAD.match(line)
        if om:
            h = om.group(2)
            outhead[h] += 1
            nd["outr" if h == "rel result" else "outq"] += 1
            if h == "rel result" and line.split()[1] in qdead:
                nd["outrd"] += 1
            # ADR 0025 §12 `direct` — the door, read off the SENTENCE. Two
            # POSITIVE rules over the three QUERY heads (the two incremental /
            # rel heads have no `_stream` door at all and are excluded by the
            # head test itself, which is why this is not a complement); the sum
            # is asserted against those three heads below, so a line that says
            # NEITHER is a landing whose door nobody named and reds there.
            if h != "rel result":
                g3 = om.group(3)
                if "DIRECT form" in g3:
                    nd["dxdirect"] += 1
                if "direct door was refused here because" in g3:
                    nd["dxrefused"] += 1
                    hits = [k for k, p in DXWHY if p in g3]
                    if len(hits) != 1:
                        bad(f"[{b}] a refused §12 door names a reason matching "
                            f"{len(hits)} of the {len(DXWHY)} pinned clause "
                            f"probes ({hits}) — a refusal ground that no clause "
                            f"probe claims is a decision site nobody wrote "
                            f"down, and two claims is a probe that stopped "
                            f"discriminating: {g3[:200]}")
                    else:
                        dxwhy[hits[0]] += 1
            if not om.group(3).strip().rstrip(")").strip():
                bad(f"[{b}] an output-seam `{h}` line carries an EMPTY ground — "
                    f"a landing named and not explained")
        fm = FPHEAD.match(line)
        if fm:
            h = fm.group(2)
            nd[FPK[h]] += 1
            gnd = fm.group(3).strip().rstrip(")").strip()
            if not gnd:
                bad(f"[{b}] a fixpoint `{h}` line carries an EMPTY ground — a "
                    f"landing named and not explained")
            else:
                fpground[h].add(gnd)
        if line.startswith("[plan] ") and " -> hash join on " in line:
            nd["hj"] += 1
        # ADR 0026 F7: a base-only `where` conjunct decided before the probes
        if line.startswith("[plan] ") and " -> base filter on " in line:
            nd["bfilt"] += 1
        if KEYV.match(line):
            nd["kv"] += 1
        if " -> materialize " in line or line.endswith(" -> materialize"):
            mat.add(line.split()[1])
        if " -> no materialization" in line:
            # THE ABSENCE LINE IS A GROUND FAMILY, NOT A CONTAINER SPECIAL CASE
            # (ADR 0025 S3/S3-desc). This branch used to name exactly one ground
            # by its text (`already a buffer`) and drop everything else into the
            # generic read-once bucket. That was correct while `MG_CONTAINER` was
            # the only ground for an ABSENCE; S3 added `MG_ORDERED_SOURCE` and
            # S3-desc `MG_ORDERED_SOURCE_REV`, and both were counted as
            # groundless read-once reads — so two published grounds read as
            # UNWITNESSED while the corpus reached them 4 times, which is the
            # census counting the question instead of the answer.
            #
            # Generalized rather than extended by two more `in line` tests: the
            # ground is PARSED off the line and matched by EXACT EQUALITY against
            # the extracted vocabulary, the same rule the node lines above use.
            # A ground added to `access_plan.logos` after this is witnessed here
            # with no edit to this file — which is the property that failed.
            rel = line.split()[1]
            gnd = ""
            if " -> no materialization on " in line:
                gnd = line.split(" -> no materialization on ", 1)[1]
                gnd = gnd.split("   (", 1)[0].strip()
            if gnd:
                named.add(rel)
                for tok, probe in vocab.items():
                    if tok.startswith("MG_") and probe == gnd:
                        witness[tok] += 1
                if gnd == vocab.get("MG_CONTAINER"):
                    tot["container"] += 1
                elif gnd == vocab.get("MG_DEAD"):
                    tot["dead"] += 1
                else:
                    tot["elided"] += 1
            else:
                tot["readonce"] += 1
        if " -> prepared plan on " in line:
            for r in mat - named:
                silent.append((b, r))
            mat, named = set(), set()
            qdead = set()
    for r in mat - named:
        silent.append((b, r))
    tot["materialize"] += text.count(" -> materialize   (")
    tot["stream"] += text.count(" -> stream   (")
    # ADR 0033 I6 — a circuit's Recompute is a SECOND call site of the one-shot
    # SCC driver: it lands the accumulator of every member it re-runs again,
    # and its facts line names them (`runs=[a,b]`; empty when the circuit is
    # not emitted, O1), so clause (i) below reads nodes + re-runs against the
    # landings.
    nd["rcrun"] = sum(len(m.group(1).split(",")) for m in
                      re.finditer(r'^\[facts\] \S+ circuit scc=\S+ rule=recompute runs=\[([^\]]*)\]', text, re.M)
                      if m.group(1))
    for k in ("outq", "outr", "drain", "sort", "arrange", "hj", "bfilt", "kv", "fpacc",
              "rlnd", "rcrun",
              "gkey", "gcnt", "grow", "gacc",
              "fdl", "fnd", "frs", "fbe", "fky", "frd"):
        tot[k] += nd[k]

    # ── ADR 0025 §12 `direct` — THE ARTIFACT SIDE OF THE DOOR CENSUS ────────
    # In its OWN file rather than appended to the positional `.count` tuple:
    # that tuple is unpacked by position by a single 40-name assignment, and
    # appending to it is how a field comes to be read as its neighbour. The
    # scope rule is the sweep's own — everything that is NOT `logos.gen.*` —
    # because the family DEFINITIONS carry `BatchStream` impls of their own and
    # a `Dx` found there would not be a query's door.
    cvf = os.path.join(OD, b + ".cv")
    if os.path.exists(cvf):
        tot["acv"] = tot.get("acv", 0) + int(open(cvf).read().strip() or 0)
    else:
        bad(f"[{b}] no `__cv` count file — the comprehension landings were not read")
    dxf = os.path.join(OD, b + ".dx")
    if os.path.exists(dxf):
        nd["adx"] += int(open(dxf).read().strip() or 0)
    else:
        bad(f"[{b}] no `<Q>Dx` count file — the direct door's artifact side "
            f"was not read")
    tot["adx"] += nd["adx"]
    tot["dxdirect"] += nd["dxdirect"]
    tot["dxrefused"] += nd["dxrefused"]
    # PER FIXTURE, the plan/artifact identity this gate is built on: a fixture
    # whose plan claims N direct doors must emit N state structs. The corpus
    # total below would stay green on two fixtures whose errors cancel.
    if nd["dxdirect"] != nd["adx"]:
        bad(f"[{b}] {nd['dxdirect']} plan line(s) say the `_stream` door is the "
            f"§12 DIRECT form, but the artifact holds {nd['adx']} "
            f"`#[borrow_carrying] pub struct …Dx` state struct(s) — the plan "
            f"names a door the artifact did not build (or the reverse)")

    cf = os.path.join(OD, b + ".count")
    nit = nix = nks = npm = 0
    agkey = agcnt = agrow = agacc = 0
    aoutq = aouts = aoutr = 0
    afp = dict(fdl=0, fnd=0, frs=0, fbe=0, fky=0, frd=0)
    ald = dict(rdb=0, rsb=0, relb=0, rfa=0, rfaa=0, relv=0, rls=0, rlsa=0, relw=0)
    if os.path.exists(cf):
        (_, a, c, e, g, gk, gc, gr, ga, qo, qs, ro,
         xdl, xnd, xrs, xbe, xky, xrd,
         xrdb, xrsb, xrelb, xrfa, xrfaa, xrelv,
         xrls, xrlsa, xrelw) = open(cf).read().split()
        ald = dict(rdb=int(xrdb), rsb=int(xrsb), relb=int(xrelb),
                   rfa=int(xrfa), rfaa=int(xrfaa), relv=int(xrelv),
                   rls=int(xrls), rlsa=int(xrlsa), relw=int(xrelw))
        nit, nix, nks, npm = int(a), int(c), int(e), int(g)
        agkey, agcnt, agrow, agacc = int(gk), int(gc), int(gr), int(ga)
        aoutq, aouts, aoutr = int(qo), int(qs), int(ro)
        afp = dict(fdl=int(xdl), fnd=int(xnd), frs=int(xrs),
                   fbe=int(xbe), fky=int(xky), frd=int(xrd))
    else:
        bad(f"[{b}] no artifact count file — the emitted side was not read")
    for k in afp:
        tot["a" + k] += afp[k]
    for k in ald:
        tot["a" + k] += ald[k]
    tot["it"] += nit
    tot["ix"] += nix
    tot["ks"] += nks
    tot["pm"] += npm
    tot["aoutq"] += aoutq
    tot["aouts"] += aouts
    tot["aoutr"] += aoutr
    tot["agkey"] += agkey
    tot["agcnt"] += agcnt
    tot["agrow"] += agrow
    tot["agacc"] += agacc

    # FACT H, per fixture — THE GROUP FRAME'S PLAN LINES ARE ITS EMITTED COLUMNS
    # (ADR 0025 §8). One `group frame` line per `let mut __g_key:`, one
    # `accumulator` per `__ga_<out>`, one `group count` per `__g_cnt` and one
    # `representative row` per `__g_row` — an identity BY CONSTRUCTION, because
    # each call fires inside the branch that declares its column, and stated
    # here so that a naming layer re-derived from the QUERY instead (the shape
    # that drifts) is red rather than merely different. This is FACT B/FACT C's
    # rule applied to the class those two do not cover.
    #
    # ⚠ SKIPPED FOR THE TWO STANDALONE-FAILING FIXTURES, exactly as FACT B is:
    # they emit no dump, so the artifact side is 0 by absence rather than by
    # measurement, and a fixture that compiles ONLY inside the suite would
    # otherwise be asserted against a file that was never written.
    if b not in EXPECT_FAILED:
        for verb, plan_n, art_n, art in (
                ("group frame", nd["gkey"], agkey, "`__g_key`"),
                ("accumulator", nd["gacc"], agacc, "`__ga_*`"),
                ("group count", nd["gcnt"], agcnt, "`__g_cnt`"),
                ("representative row", nd["grow"], agrow, "`__g_row`")):
            if plan_n != art_n:
                bad(f"[{b}] {plan_n} `{verb}` plan line(s) vs {art_n} emitted "
                    f"{art} binding(s) — the group frame the plan names is not "
                    f"the group frame the artifact builds")

    # FACT G, per fixture: EVERY KEY VECTOR HAS SOMETHING TO PERMUTE.
    # A sort scaffolding emits one `__ks` and `nb` index vectors (nb == the bound
    # sources), so `perm >= ks` holds for every fixture BY CONSTRUCTION — and a
    # violation is the one shape the emitter must never produce: keys collected
    # for a permutation that was not declared. This is the direction that is
    # decidable per fixture; the reverse is NOT an equality and must not be
    # written as one — see the partition in the header.
    if npm < nks:
        bad(f"[{b}] {npm} `__ix<k>` permutation vectors vs {nks} `__ks` key "
            f"vectors — a sort collects keys and permutes nothing")

    # FACT J, per fixture — THE OUTPUT SEAM'S NODES ARE ITS EMITTED LANDINGS.
    # Four of the five heads (`query output`, `… bounded by limit`,
    # `… distinct carrier`, `incremental snapshot output`) name a `let mut
    # __out:` binding; the fifth (`rel result`) names a `let mut __rout:`. The
    # identity is by construction at the five emitter sites, and stated here for
    # the reason FACT H gives: an emitter that grew a sixth output form, or one
    # that stopped emitting a landing it still announces, is RED rather than
    # merely different. ⚠ Skipped for the two standalone-failing fixtures for
    # FACT B's reason: they write no dump, so the artifact side would be 0 by
    # absence rather than by measurement.
    if b not in EXPECT_FAILED:
        if nd["outq"] != aoutq:
            bad(f"[{b}] {nd['outq']} query-output plan line(s) vs {aoutq} "
                f"`let mut __out:` landing(s) — the output the plan names is "
                f"not the output the artifact builds")
        if nd["outr"] != aoutr:
            bad(f"[{b}] {nd['outr']} `rel result` plan line(s) vs {aoutr} "
                f"`let mut __rout:` landing(s) — the rel seam the plan names is "
                f"not the one the artifact builds")

    # ── FACT K, per fixture — THE FIXPOINT PLANE'S NODES ARE ITS LANDINGS ──
    # (ADR 0025 R-C2.) Six heads, six emitted binding families, one identity
    # each — the FACT H/J pattern applied to the region that had NO node at all
    # until R-C2: 670 of the criterion-1 worklist's 1382 bindings were emitted
    # by `_scc`/`_od`/`_odp` and named by nothing.
    #
    # ⚠ WHY PER FIXTURE AND NOT ONLY IN TOTAL, restated because it is the whole
    # value: the totals move with the corpus, the EQUALITY does not. An emitter
    # that stopped declaring a member's shadow set while still announcing it,
    # or declared one it never announced, is red here even when the two errors
    # cancel corpus-wide — and both of those are wrong ANSWERS (a member with
    # no novelty structure never terminates), not slow ones.
    #
    # ⚠⚠ THE THREE CLAUSE KINDS BELOW ARE NOT REDUNDANT, AND THE PROOF IS A
    # MEASURED CONTROL RATHER THAN AN ARGUMENT (R-C2 probes, each built and
    # restored to green between runs). The identities are invariant under a
    # pure RE-ROUTING between the heads they relate, which is exactly the
    # refactor most likely to happen:
    #
    #   probe P1  all six heads muted        -> identities GREEN (0 == 0 + 0);
    #             caught by the plan-vs-artifact clauses (159 reds) and by the
    #             corpus per-head pins. G4 in the instrument independently
    #             refused all five ACC credits (rc=2, 452 bindings returned to
    #             the worklist) — ownership is not self-certifying.
    #   probe P2  lattice arm routed into the set head (`__best`/`__keys` 4 -> 0,
    #             `__rs` 218 -> 222)         -> IDENTITY (ii) GREEN, because
    #             222 == 222 + 0 still holds. The lattice plane was destroyed
    #             and the arithmetic closed anyway. Caught ONLY by the
    #             plan-vs-artifact clauses and the per-head pins.
    #   probe P3  the OD node dropped alone  -> identity (i) RED on 26 fixtures,
    #             plus the artifact clause. This is the case the identity is
    #             for: a structure that DISAPPEARS rather than moves.
    #   probe P4  all six grounds collapsed to one sentence -> EVERY count and
    #             BOTH identities green; caught only by the distinct-grounds
    #             clause at the bottom of this file. A blanket stamp is
    #             arithmetically invisible.
    #
    # So: the artifact clauses catch a MISROUTED structure, the identities catch
    # a DROPPED one, and the ground clause catches a node that stopped saying
    # anything. Delete any one of the three and a measured defect walks through.
    if b not in EXPECT_FAILED:
        for k, what, why in (
            ("fdl", "`__dl_<m>` driving delta",
             "the frontier the plan names is not the one the artifact builds"),
            ("fnd", "`__nd_<m>` derived frontier",
             "the epoch derives into a landing the plan did not name"),
            ("frs", "`__rs_<m>` novelty shadow set",
             "a member tests novelty with a set the plan never announced"),
            ("fbe", "`__best_<m>` improvement map",
             "a lattice member's novelty map is not the one the plan names"),
            ("fky", "`__keys_<m>` lattice key roster",
             "the lattice roster the plan names is not the one emitted"),
            ("frd", "`__rds` one-shot rel dedup set",
             "the rel helper dedups with a set the plan never announced"),
        ):
            if nd[k] != afp[k]:
                bad(f"[{b}] {nd[k]} `{what}` plan line(s) vs {afp[k]} emitted "
                    f"binding(s) — {why}")

        # ⚠⚠ IDENTITY (i) — `__nd == __dl`, PER FIXTURE. Since ADR 0033 I5 (DRed
        # deleted, with its phase-1a frontier and `__os_<m>` over-deletion set)
        # every derived frontier is a round's, and every round drives a delta.
        # A `__nd` without a `__dl` is a member that derives with no frontier
        # to drive it: it never reaches its own fixpoint, or reaches a wrong one.
        if nd["fnd"] != nd["fdl"]:
            bad(f"[{b}] fixpoint identity (i) broken: {nd['fnd']} derived "
                f"frontier(s) != {nd['fdl']} driving delta(s) — a derived "
                f"frontier exists that no delta drives")
        # ⚠⚠ IDENTITY (ii) — `__nd == __rs + __best`, PER FIXTURE.
        # EVERY derived member has EXACTLY ONE novelty structure, and which one
        # is the set/lattice choice. A member with NEITHER derives rows it never
        # tests for novelty — a non-terminating fixpoint. A member with BOTH
        # tests novelty twice under two disagreeing definitions (membership vs
        # improvement) and the answer depends on which gate ran first. Both are
        # wrong answers; neither is visible to any other clause in this gate.
        if nd["fnd"] != nd["frs"] + nd["fbe"]:
            bad(f"[{b}] fixpoint identity (ii) broken: {nd['fnd']} derived "
                f"frontier(s) != {nd['frs']} shadow set(s) + {nd['fbe']} "
                f"improvement map(s) — a member has two novelty structures or "
                f"none")
        # ⚠ IDENTITY (iii) — `__rds == __rout`, PER FIXTURE (R-C3).
        # The one-shot rel helper emits its landing and its dedup set in ONE
        # quote block, so the equality is by construction TODAY — and that is
        # the argument for pinning it, not against. It is the property the
        # R-C3 rename was for: before it, the dedup set shared a name prefix
        # with 218 fixpoint shadow sets and no census could count it at all,
        # so "one dedup set per rel result" was unstatable rather than true.
        # A helper that grew a second landing, or one that started sharing a
        # set between two rels, breaks it — and a shared set is a WRONG ANSWER
        # (rows of rel A suppressed as duplicates of rel B), not a slow one.
        if nd["frd"] != nd["outr"]:
            bad(f"[{b}] identity (iii) broken: {nd['frd']} `rel dedup set` "
                f"line(s) vs {nd['outr']} `rel result` line(s) — a one-shot rel "
                f"landing without its novelty set, or a set without a landing")

    # FACT B, per fixture
    if b not in EXPECT_FAILED and nd["drain"] + nd["sort"] != nit:
        bad(f"[{b}] {nd['drain']+nd['sort']} drain/sort nodes vs {nit} `__it_` "
            f"prelude bindings in the artifact")

    # ── FACT N, per fixture — THE PRELUDE LANDING IS ITS NODE'S, PER HEAD ──
    # (ADR 0025 R-F.) FACT B pins the PRODUCER side of the drain arm — one
    # `__it_` binding per drain-or-sort node — and it pins the two heads
    # TOGETHER, as a sum, because until R-F the artifact could not tell them
    # apart: both landed in a binding spelled `__rel_<r>`, a name 205 unowned
    # `Vec` landings also answered to. `push_land_name` spells the landing from
    # the node, so the LANDING side is measurable and measurable PER HEAD:
    #   drain nodes == `let mut __rdb_<r>: Buffer<…>` landings
    #   sort  nodes == `let mut __rsb_<r>: Buffer<…>` landings
    # Corpus-wide 7 == 7 and 5 == 5, and no fixture in the corpus mixes the two
    # (measured: 5 fixtures are pure-drain, 5 pure-sort), so a head leaking into
    # the other's prefix reds two fixtures rather than cancelling in a total.
    #
    # ⚠ THIS IS NOT FACT B RESTATED. FACT B compares the plan against the
    # PRODUCER binding, which the same emitter arm writes one line earlier; a
    # composer that spelled every landing `__rdb_` would keep FACT B green and
    # is red here. The two clauses fail on different defects, which is why both
    # are kept rather than the sum being trusted for both sides.
    if b not in EXPECT_FAILED:
        if nd["drain"] != ald["rdb"]:
            bad(f"[{b}] {nd['drain']} `drain` node(s) vs {ald['rdb']} "
                f"`let mut __rdb_<r>: Buffer<…>` landing(s) — the drain the "
                f"plan names is not the buffer the artifact lands in")
        if nd["sort"] != ald["rsb"]:
            bad(f"[{b}] {nd['sort']} `sort` node(s) vs {ald['rsb']} "
                f"`let mut __rsb_<r>: Buffer<…>` landing(s) — the sort the "
                f"plan names is not the buffer the artifact lands in")
        if ald["relb"] != 0:
            bad(f"[{b}] {ald['relb']} Buffer-typed `__rel_<r>` landing(s) — a "
                f"prelude landing bypassed `push_land_name`, so the name that "
                f"R-F split is holding two identities again")

    # ── FACT O, per fixture — THE `Vec` LANDINGS THAT ARE NOT CONTAINERS ───
    # (ADR 0025 R-G.) R-F named the two Buffer landings and left 205 `Vec`s
    # unowned; the verifier measured that 84 of them are a recursive SCC's
    # accumulator, declared by `emit_prelude_scc` and grown by the semi-naïve
    # driver — and that the plan called every one of them `no materialization on
    # already a buffer`. That is not an unnamed materialization but a MIS-NAMED
    # one, which is strictly worse: the criterion-1 worklist shows the first and
    # cannot show the second.
    #
    #   (i)  #(`fixpoint accumulator` nodes) == #(`__rfa_<r>` accumulator
    #        landings), per fixture — the FACT H/J/K/N pattern.
    #   (ii) every `__rfa_` binding HAS the accumulator's shape. This is the
    #        clause (i) cannot be trusted without, and the reason is structural
    #        rather than cautious: the head and the name are both spelled from
    #        `prm.rel_node`, so a mis-route in `plan_mark_rel_landings` moves
    #        BOTH sides of (i) and keeps it green. The emitted RHS
    #        (`= Vec::<R>::new()`) is written by the SCC arm alone and follows
    #        no node, so it is the independent witness.
    #   (iii) no accumulator is still spelled `__rel_<r>` — the abuse direction,
    #        R-F's clause carried forward to this stage.
    #
    # ⚠ MEASURED, NOT ARGUED, AND THE MEASUREMENT CORRECTED THE PREDICTION
    # TWICE. Probe (R-C2's P2 shape — a MIS-ROUTE, not a deletion): the two
    # heads SWAPPED in `plan_mark_rel_landings`, so every accumulator was
    # announced and named as a rel result and every rel result as an
    # accumulator. Both trees built, both swept, restored to a byte-identical
    # source with a green re-run.
    #
    #   criterion1_materialization_instrument.sh   rc 0, SUMMARY IDENTICAL
    #     N1/D1 3271/6704 = 48.79%, T 493, D2 3954, accounted 3877 (98.05%).
    #     It cannot see this: both ACC keys stay witnessed (their heads fire 84
    #     and 45, exchanged), every binding stays in an owned class, and the
    #     printed coverage does not move by one. THE INSTRUMENT IS BLIND TO A
    #     SWAP BY CONSTRUCTION — which is why the per-head identity lives here.
    #   this gate                                   rc 1, 168 FAIL lines
    #     clause (i)  19 fixtures (fpacc) + 39 (rlnd) + 6 corpus totals
    #     clause (ii) 19 + 39 — the name worn over a foreign RHS
    #     the seam    46 fixtures
    #
    # ⚠ AND THE FIRST RUN OF THAT PROBE FOUND A HOLE IN CLAUSE (ii): with `let
    # mut` REQUIRED in the any-shape greps, both counts read 0 under the swap
    # and the clause was green — the red was carried by the corpus totals alone.
    # The greps now accept either binding form (`let (mut )?__rfa_`), because
    # `mut`-ness is part of the SHAPE the clause is testing for and must not
    # also be part of the filter that decides which bindings it looks at. A
    # residual clause that excludes the shape it is meant to catch is the
    # `MG_GPATH` defect in miniature: an assertion whose subject cannot arise.
    if b not in EXPECT_FAILED:
        if nd["fpacc"] + nd["rcrun"] != ald["rfa"]:
            bad(f"[{b}] {nd['fpacc']} `fixpoint accumulator` node(s) + {nd['rcrun']} Recompute re-run(s) vs "
                f"{ald['rfa']} `let mut __rfa_<r>: Vec<…> = Vec::<…>::new()` "
                f"landing(s) — the accumulator the plan names is not the one "
                f"the fixpoint grows")
        if ald["rfaa"] != ald["rfa"]:
            bad(f"[{b}] {ald['rfaa']} `__rfa_<r>` binding(s) but only "
                f"{ald['rfa']} with the accumulator's shape — a landing wears "
                f"the fixpoint's name and is not `Vec::<…>::new()`, so the "
                f"node it was routed to is not the arm that emitted it")
        if ald["relv"] != 0:
            bad(f"[{b}] {ald['relv']} `let mut __rel_<r>: Vec<…>` landing(s) — "
                f"an accumulator bypassed `push_land_name` and kept the "
                f"container producer's name")
        # ARM B, the same three clauses over the one-shot rel helper's result.
        if nd["rlnd"] != ald["rls"]:
            bad(f"[{b}] {nd['rlnd']} `rel result landing` node(s) vs "
                f"{ald['rls']} `let __rls_<r>: Vec<…> = __wql_…_rel_…(…)` "
                f"landing(s) — the helper result the plan names is not the one "
                f"the prelude binds")
        if ald["rlsa"] != ald["rls"]:
            bad(f"[{b}] {ald['rlsa']} `__rls_<r>` binding(s) but only "
                f"{ald['rls']} bound to a `__wql_…_rel_…` call — a landing "
                f"wears the rel helper's name over a different producer")
        if ald["relw"] != 0:
            bad(f"[{b}] {ald['relw']} `let __rel_<r>: Vec<…> = __wql_…_rel_…` "
                f"landing(s) — a helper result bypassed `push_land_name` and "
                f"kept the container producer's name")
        # ⚠ THE SEAM, AND IT IS THE ONLY CLAUSE IN THIS FILE THAT RELATES TWO
        # FRAMES. `rel result` is the landing INSIDE `__wql_<q>_rel_<r>`
        # (`__rout`, R-B1); `rel result landing` is the caller's binding of what
        # that fn returns. One container, two bindings, and the plan says both —
        # so a helper that stopped returning its landing, or a prelude that
        # bound a result no helper produced, is red here even though each side
        # is internally consistent. It is also the arithmetic that says D2's
        # double count of these 45 rows is a MOVE and not two allocations.
        # A rel that is not evaluated (`MG_DEAD`) keeps its checked helper and
        # has no binding: its `rel result` is the one term outside the identity.
        if nd["rlnd"] != nd["outr"] - nd["outrd"]:
            bad(f"[{b}] {nd['rlnd']} `rel result landing` line(s) vs "
                f"{nd['outr']} `rel result` line(s) less {nd['outrd']} of rels "
                f"not evaluated — the helper's own landing and the prelude's "
                f"binding of it must be 1:1 across the call")
    # FACT C, per fixture: the arrangements ARE the indexes the artifact builds.
    if nd["arrange"] != nix:
        bad(f"[{b}] {nd['arrange']} arrange nodes vs {nix} emitted index "
            f"bindings — the node layer stopped counting what is built")
    # FACT E, per fixture: every sort-key vector is a named Sort key collection.
    if nd["kv"] != nks:
        bad(f"[{b}] {nd['kv']} `key vector` lines vs {nks} emitted `__ks` "
            f"vectors — a sort collected keys and the plan did not say so")

# FACT A
if silent:
    for b, r in silent[:20]:
        bad(f"[{b}] rel `{r}` reports `materialize` and names no node — a "
            f"materialization with no ground")

# FACT B / FACT C totals
for key, want, what in (
        ("drain", None, None),
        ("outq", EXPECT_OUTQ, "query-output plan lines"),
        ("outr", EXPECT_OUTR, "`rel result` plan lines"),
        ("aoutq", EXPECT_OUTQ, "`let mut __out: Buffer<` query-output landings"),
        ("aouts", EXPECT_OUTS, "`let mut __out: String` trama render buffers"),
        ("aoutr", EXPECT_OUTR, "`let mut __rout:` rel landings"),
        ("it", EXPECT_IT, "`__it_` prelude bindings"),
        # ADR 0025 R-F (FACT N) — the landing side, per head. `ardb + arsb`
        # must also equal `it`: the producer and the landing are two bindings
        # of ONE arm, so a total that splits them is an arm that emitted half
        # of itself.
        ("ardb", EXPECT_RDB, "`let mut __rdb_<r>: Buffer<…>` drain landings"),
        ("arsb", EXPECT_RSB, "`let mut __rsb_<r>: Buffer<…>` sort landings"),
        ("arelb", 0, "Buffer-typed `__rel_<r>` landings (the pre-R-F spelling)"),
        # ADR 0025 R-G (FACT O) — the fixpoint accumulator, both sides and the
        # abuse direction. `fpacc` is the plan side, `arfa` the shaped landings,
        # `arfaa` every binding wearing the name (equal to `arfa` or a
        # mis-route), `arelv` the pre-R-G spelling (0).
        ("fpacc", EXPECT_FPACC, "`fixpoint accumulator` plan lines"),
        ("rcrun", EXPECT_RCRUN, "Recompute re-runs of an SCC driver (facts `runs=[…]`)"),
        ("arfa", EXPECT_FPACC + EXPECT_RCRUN, "`let mut __rfa_<r>: Vec<…> = Vec::<…>::new()` landings"),
        ("arfaa", EXPECT_FPACC + EXPECT_RCRUN, "`__rfa_<r>` bindings of ANY shape"),
        ("arelv", 0, "`let mut __rel_<r>: Vec<…>` landings (the pre-R-G spelling)"),
        # ARM B — the one-shot rel result, both sides, the any-shape count and
        # the abuse direction. `EXPECT_RLND == EXPECT_OUTR` is the seam, stated
        # as one constant so the two cannot drift apart in the pin block itself.
        ("rlnd", EXPECT_RLND, "`rel result landing` plan lines"),
        ("arls", EXPECT_RLND, "`let __rls_<r>: Vec<…> = __wql_…_rel_…(…)` landings"),
        ("arlsa", EXPECT_RLND, "`__rls_<r>` bindings of ANY shape"),
        ("arelw", 0, "`let __rel_<r>: Vec<…> = __wql_…_rel_…` landings (the pre-R-G spelling)"),
        ("arrange", EXPECT_ARRANGE, "Arrange nodes"),
        ("hj", EXPECT_HASHJOIN, "`hash join` strategy decisions"),
        ("bfilt", EXPECT_BFILT, "`base filter` decisions (ADR 0026 F7)"),
        ("acv", EXPECT_CV, "`let mut __cv: Vec<` comprehension landings (ADR 0025 criteria L8)"),
        ("ix", EXPECT_INDEX, "emitted index bindings"),
        ("ks", EXPECT_KS, "emitted `__ks` sort-key vectors"),
        ("kv", EXPECT_KS, "`key vector` lines"),
        ("pm", EXPECT_PERM, "`__ix<k>` permutation vectors"),
        ("container", EXPECT_NOMAT["container"], "`already a buffer` grounds"),
        ("readonce", EXPECT_NOMAT["readonce"], "`read once, consumed where it stands` grounds"),
        # ADR 0025 S3/S3-desc — the ELIDED absences, pinned APART from the
        # groundless read-once reads they used to hide inside. An elision that
        # stopped happening would otherwise reappear silently as a read-once
        # read, which is the same number moving in two directions at once.
        ("elided", EXPECT_NOMAT["elided"], "`ordered source` elision grounds"),
        ("dead", EXPECT_NOMAT["dead"], "`dead: no reader reaches the entry` grounds"),
        # ADR 0025 §8 — the GROUP FRAME, plan side (the artifact side is
        # compared against it below, so a defect that moved both together is
        # still red against these).
        ("gkey", EXPECT_FRAME["gkey"], "`group frame` lines"),
        ("gacc", EXPECT_FRAME["gacc"], "`accumulator` lines"),
        ("gcnt", EXPECT_FRAME["gcnt"], "`group count` lines"),
        ("grow", EXPECT_FRAME["grow"], "`representative row` lines")):
    if want is None:
        continue
    if tot[key] != want:
        bad(f"corpus total: {tot[key]} {what}, pinned {want}")
# FACT H, in total — the same identity the per-fixture clause asserts, over the
# corpus. Kept BESIDE the pins rather than instead of them: the pins catch a
# class that shrank, this catches a plan that stopped describing the artifact,
# and a change that moved both sides together fails the first while a change
# that moved one fails the second.
for pk, ak, what in (("gkey", "agkey", "`__g_key` group tables"),
                     ("gacc", "agacc", "`__ga_*` accumulator columns"),
                     ("gcnt", "agcnt", "`__g_cnt` count columns"),
                     ("grow", "agrow", "`__g_row` representative rows")):
    if tot[pk] != tot[ak]:
        bad(f"corpus total: {tot[pk]} plan line(s) vs {tot[ak]} emitted {what} "
            f"— the group frame the plan names is not the one the artifact builds")
# FACT J, per HEAD — the five-valued answer is pinned VALUE BY VALUE, not as
# one total of 650. The whole ground for inserting this node (against S5's
# recorded refusal of a constant one) is that the answer VARIES across the
# corpus; a single total would stay green while the emitter collapsed all five
# arms into one word, which is exactly the node S5 refused. Each arm therefore
# carries its own fire count, and an arm that goes to ZERO is red — the "green
# over a branch that never executed" rule, pinned rather than hoped for.
for h, want in sorted(EXPECT_OUTHEAD.items()):
    if outhead[h] != want:
        bad(f"corpus total: {outhead[h]} `{h}` output-seam line(s), pinned {want}")
# ── ADR 0025 §12 `direct` — FACT J′, THE DOOR PARTITION (S5-direct) ──────────
# The SAME lines FACT J counts by HEAD, counted again by DOOR. Two positive
# rules, an asserted sum, and the artifact cross-pin — the three clauses this
# gate applies to every other population, applied to the one this stage added.
if tot["dxdirect"] != EXPECT_DIRECT:
    bad(f"corpus total: {tot['dxdirect']} §12 DIRECT `_stream` door(s), pinned "
        f"{EXPECT_DIRECT} — direct doors UP without a derivation is a stage "
        f"grading itself; DOWN is `direct` having been silently withdrawn")
if tot["dxrefused"] != EXPECT_REFUSED:
    bad(f"corpus total: {tot['dxrefused']} refused §12 direct door(s), pinned "
        f"{EXPECT_REFUSED}")
for _k, _want in sorted(EXPECT_DXWHY.items()):
    if dxwhy[_k] != _want:
        bad(f"refusal census: clause `{_k}` is the FIRST reason for "
            f"{dxwhy[_k]} refused door(s), pinned {_want} — this is an "
            f"order-dependent first-reason count, so re-derive it (and say "
            f"which way the cascade moved), never re-type it")
if sum(dxwhy.values()) != EXPECT_REFUSED:
    bad(f"refusal census: the {len(DXWHY)} clause counts sum to "
        f"{sum(dxwhy.values())} against {EXPECT_REFUSED} refused doors — the "
        f"partition of the total is what a bare total cannot see")
if tot["adx"] != EXPECT_DIRECT:
    bad(f"corpus total: {tot['adx']} emitted `<Q>Dx` state struct(s) against "
        f"{EXPECT_DIRECT} pinned direct doors — the artifact side of FACT J′")
_qheads = (outhead["query output"] + outhead["query output bounded by limit"]
           + outhead["query output distinct carrier"])
if tot["dxdirect"] + tot["dxrefused"] != _qheads:
    bad(f"PARTITION §12 door: {tot['dxdirect']} direct + {tot['dxrefused']} "
        f"refused = {tot['dxdirect'] + tot['dxrefused']} against {_qheads} "
        f"QUERY-landing plan lines — {_qheads - tot['dxdirect'] - tot['dxrefused']} "
        f"landing(s) name NEITHER door. Every query landing has a `_stream` "
        f"door and the ground must say which one it got and, when buffered, "
        f"why; a line that says neither is a refusal nobody wrote down.")
# ── FACT K, corpus totals + the two identities + the SIX DISTINCT GROUNDS ────
# (ADR 0025 R-C2.) Each head at its own count, for the reason FACT J gives per
# head: a single 670 total would stay green while the emitter collapsed six arms
# into one, which is precisely the blanket stamp this node exists NOT to be.
for h, want in sorted(EXPECT_FPHEAD.items()):
    if tot[FPK[h]] != want:
        bad(f"corpus total: {tot[FPK[h]]} `{h}` fixpoint line(s), pinned {want}")
    if tot["a" + FPK[h]] != want:
        bad(f"corpus total: {tot['a'+FPK[h]]} emitted binding(s) for `{h}`, "
            f"pinned {want} — the artifact side of FACT K moved")
# The two identities in TOTAL as well as per fixture: the per-fixture clause
# catches a plan that stopped describing its own artifact, this catches a corpus
# that quietly SHRANK a whole role away.
if tot["fnd"] != tot["fdl"]:
    bad(f"corpus: fixpoint identity (i) broken — {tot['fnd']} != {tot['fdl']}")
if tot["fnd"] != tot["frs"] + tot["fbe"]:
    bad(f"corpus: fixpoint identity (ii) broken — {tot['fnd']} != {tot['frs']} "
        f"+ {tot['fbe']}")
# ⚠ THE ANTI-STAMP CLAUSE, AND IT IS THE ONE THAT CANNOT BE SATISFIED BY
# COUNTING. Six heads whose grounds were the SAME sentence would keep every
# count above green and would be exactly the constant-word node S5 refused for
# the output seam. So: each head must carry EXACTLY ONE ground (an emitter that
# started varying a role's explanation per site has stopped stating a property
# of the role), and the six grounds must be SIX DISTINCT sentences. `explain()`
# prints these, and a reader who gets the same sentence for a driving delta and
# an over-deletion set has been told nothing.
seen = {}
for h in sorted(FPHEADS):
    gs = fpground.get(h, set())
    if len(gs) == 0:
        bad(f"head `{h}` carries NO ground anywhere in the corpus — either the "
            f"head stopped firing or its sentence went empty")
    elif len(gs) > 1:
        bad(f"head `{h}` carries {len(gs)} DIFFERENT grounds across the corpus "
            f"— a role's explanation must be a property of the role, not of "
            f"the site")
    else:
        g = next(iter(gs))
        if g in seen:
            bad(f"heads `{seen[g]}` and `{h}` publish the SAME ground sentence "
                f"— six heads sharing one explanation is a blanket stamp, which "
                f"is the node S5 refused for the output seam")
        seen[g] = h
if tot["drain"] + tot["sort"] != EXPECT_DRAIN_SORT:
    bad(f"corpus total: {tot['drain']}+{tot['sort']} drain/sort nodes, pinned "
        f"{EXPECT_DRAIN_SORT}")

# FACT D — the partition, both directions
for tok in sorted(vocab):
    n = witness[tok]
    if tok in UNWITNESSED and n > 0:
        bad(f"ground `{tok}` is pinned UNWITNESSED and the corpus reaches it "
            f"{n} times — the debt ledger is stale (this is a WIN: move it out "
            f"of UNWITNESSED)")
    if tok not in UNWITNESSED and n == 0:
        bad(f"ground `{tok}` is a published justification sentence that NO "
            f"corpus query reaches — either a fixture died or the vocabulary "
            f"grew without one")
for tok in sorted(UNWITNESSED):
    if tok not in vocab:
        bad(f"the pin block declares `{tok}` UNWITNESSED and no such ground "
            f"exists in the vocabulary — a stale exemption")

# ── the census, printed whatever the verdict ─────────────────────────────────
print("── PRELUDE LANDING, PER HEAD (R-F, FACT N) ───────────────────────────")
print(f"  {tot['drain']:6d}  {'drain':<28s} plan  |  {tot['ardb']:6d} emitted `__rdb_<r>`")
print(f"  {tot['sort']:6d}  {'sort':<28s} plan  |  {tot['arsb']:6d} emitted `__rsb_<r>`")
print(f"  {'':6s}  {'pre-R-F `__rel_<r>` Buffer':<28s}       |  {tot['arelb']:6d} (pinned 0)")
print("── PRELUDE `Vec` LANDING, PER HEAD (R-G, FACT O) ─────────────────────")
print(f"  {tot['fpacc']:6d}  {'fixpoint accumulator':<28s} plan  |  {tot['arfa']:6d} emitted `__rfa_<r>` "
      f"(shaped; {tot['arfaa']:d} of any shape)")
print(f"  {tot['rlnd']:6d}  {'rel result landing':<28s} plan  |  {tot['arls']:6d} emitted `__rls_<r>` "
      f"(shaped; {tot['arlsa']:d} of any shape)")
print(f"  {'':6s}  {'pre-R-G `__rel_<r>` Vec':<28s}       |  {tot['arelv']:6d} mut / {tot['arelw']:6d} helper-call (pinned 0)")
print(f"  {tot['container']:6d}  {'true container producers':<28s} plan  |  "
      f"{tot['container'] + tot['fpacc'] + tot['rlnd']:6d} = the pre-R-G `already a buffer` population")
print("── FIXPOINT PLANE (R-C2, FACT K) ─────────────────────────────────────")
for h in ("fixpoint derived frontier", "fixpoint novelty set",
          "fixpoint frontier",
          "fixpoint novelty lattice", "fixpoint lattice key roster",
          "rel dedup set"):
    k = FPK[h]
    print(f"  {tot[k]:6d}  {h:<28s} plan  |  {tot['a'+k]:6d} emitted")
print(f"  identities: nd {tot['fnd']} == dl {tot['fdl']}"
      f"   |   nd {tot['fnd']} == rs {tot['frs']} + best {tot['fbe']}")
print("── MATERIALIZATION PLANE ─────────────────────────────────────────────")
print(f"  drain {tot['drain']}  sort {tot['sort']}  arrange {tot['arrange']}"
      f"  key vector {tot['kv']}"
      f"   |  artifact: __it_ {tot['it']}  index {tot['ix']}  __ks {tot['ks']}"
      f"  __ix<k> {tot['pm']}")
print(f"  hash-join decisions {tot['hj']}   materialize {tot['materialize']}"
      f"   stream {tot['stream']}")
print(f"  no materialization: already-a-buffer {tot['container']}, "
      f"read-once {tot['readonce']}   |  silent {len(silent)}")
print("── GROUP FRAME (plan | artifact) ─────────────────────────────────────")
print(f"  group table {tot['gkey']}|{tot['agkey']}  accumulator {tot['gacc']}|{tot['agacc']}"
      f"  group count {tot['gcnt']}|{tot['agcnt']}"
      f"  representative row {tot['grow']}|{tot['agrow']}"
      f"   =  {tot['gkey']+tot['gacc']+tot['gcnt']+tot['grow']} named bindings")
print("── GROUND VOCABULARY ─────────────────────────────────────────────────")
for tok in sorted(vocab):
    mark = "·" if tok in UNWITNESSED else " "
    print(f"  {mark} {tok:20s} {witness[tok]:6d}")
print(f"  ({len(UNWITNESSED)} pinned UNWITNESSED — the S2 debt ledger)")

if fail:
    print("---- FAILURES ----")
    for m in fail:
        print("FAIL: " + m)
    sys.exit(1)
print("OK: the refusal census re-derived over %d corpus fixtures — no plan "
      "materializes without a named ground, the drain/sort nodes are the "
      "prelude buffers the artifact builds, and every published ground sentence "
      "is either witnessed or pinned as debt." % NFIX)
sys.exit(0)
PY
# ⚠ NO `exit $?` HERE, DELIBERATELY. The python pass is the LAST command, so this
# script's status IS its status — a real process byte rather than a number this
# file computed and could truncate. The census exits 0 or 1 and nothing else.
