#!/usr/bin/env bash
# A PLAN DECISION'S GROUND IS A RULE OVER FACTS — asserted on the FACTS, not on a
# substring of the sentence (why.logos: "THE JOIN STRATEGY'S GROUND", "THE ACCESS
# PATH'S GROUND").
#
# Each case compiles one fixture under LOGOS_TRACE_PLAN=facts and requires the
# exact `[facts]` line of one decision: the rule that fired, the antecedents that
# held, and the negative explanation (`not_hash` for a join step that is not a
# hash join; `failed` for an access path). A change to a cascade, to a type's or
# a source's facts, or to a rule's body moves one of these lines; a change to the
# WORDING moves none.
#
# Each case reads the fixture's `[facts]` line from the compile its own corpus
# test already ran, under `LOGOS_TRACE_PLAN=facts` (`run_test.sh` ->
# `facts_emit.sh` -> `<facts>/<fixture>/plan.err`). The gate declares
# FIXTURES_REQUIRED on those tests and FOLDS the files; `facts_require` refuses a
# missing or stale one. It compiles nothing of its own: it used to compile every
# fixture twice itself — serially (260-300 s against a 300 s budget), then in
# background jobs, a second scheduler inside a test `lt` already schedules
# (`logos_00_one_scheduler_lint`).
#
# CONTROL: ONE compile with the facts channel OFF (`LOGOS_TRACE_PLAN=1`) must
# print no `[facts]` line at all, so a gate that matched stale output is
# distinguishable. One serial compile, of the smallest fixture here.
set -u
LOGOSC="$1"; SRC="$2"; FACTS="$3"
. "$(dirname "$0")/facts_fold.sh"
TMPD=$(mktemp -d); trap 'rm -rf "$TMPD"' EXIT
fail=0
CF=(); CW=()
check() {   # fixture, expected facts line — recorded, verified below
    CF+=("$1"); CW+=("$2")
}
# A user struct with Hash + Eq + Copy: the hash rule fires.
check wql_named_key_e2e \
  '[facts] p join rule=hash key=Sku held=[equi_key,Hash,Eq,eq_op,key_store,self_ident,self_ord] asked=[equi_key,Hash,Eq,Ord,eq_op,key_store,self_ident,self_ord,force_tree]'
# PartialEq without Eq: loop_eq, and the one antecedent hash lacked is Eq.
check wql_named_key_loop_e2e \
  '[facts] p join rule=loop_eq key=Sku held=[equi_key,Hash,eq_op,key_store,self_ident,self_ord] asked=[equi_key,Hash,Eq,Ord,eq_op,key_store,self_ident,self_ord,force_tree] not_hash=[Eq]'
# f64: no Hash/Eq impl, and its `==` is not faithful (NaN).
check wql_join_float_key_e2e \
  '[facts] d join rule=loop_eq key=f64 held=[equi_key,eq_op,key_store] asked=[equi_key,Hash,Eq,Ord,eq_op,key_store,self_ident,self_ord,force_tree] not_hash=[Hash,Eq,self_ident]'
# ── access paths (E2) ──
# An exact declared operation, the filter belongs to this source alone: dropped.
check deem_hashmap_source \
  '[facts] m access rule=exact_drop held=[where,ops,col,own_col,bound,cmp,cover,exact,may_drop] failed=[]'
# The source declares operations, none covers this comparison: the one failed fact.
check deem_hashmap_source \
  '[facts] m access rule=scan_no_cover held=[where,ops,col,own_col,bound,cmp] failed=[cover]'
# No filter at all.
check deem_source_size \
  '[facts] s access rule=scan_all held=[] failed=[where]'
# ── how a rel travels (E3) ──
# A drain node over an iterator: the mode is the node's, and `ordered` failed.
check deem_batch_scan_drain \
  '[facts] m mode rule=drained held=[iter,drain] failed=[ordered]'
# `order by … desc` over the column the rows arrive sorted by: a backward pull.
check deem_batch_scan_drain \
  '[facts] m mode rule=ordered_rev held=[iter,ordered,desc] failed=[drain]'
# A plain single read of an iterator.
check deem_source_size \
  '[facts] s mode rule=stream held=[iter] failed=[ordered,drain]'
# `order by` the column a stdlib map's walk arrives sorted by (ADR 0026 F6).
check deem_btreemap_order_e2e \
  '[facts] m mode rule=ordered held=[iter,ordered] failed=[desc,drain]'
# ── the merge join (ADR 0026 F9) and the circuit's translation (ADR 0033 D1) ──
# The matrix fixture names its queries after the shape they test; the rule must agree.
# ADR 0026 F9 — the merge join: admitted over two ordered walks (the plain,
# the repeated-key base, the ordinal-walked drained step, under an `order by`),
# declined by a key that is not the order column.
check deem_merge_join_e2e '[facts] mj merge rule=admit'
check deem_merge_join_e2e '[facts] mj_both_runs merge rule=admit'
check deem_merge_join_e2e '[facts] mj_drained merge rule=admit'
check deem_merge_join_e2e '[facts] hj_val merge rule=not_order_col'
check deem_merge_join_e2e '[facts] mj_order merge rule=admit'
# ADR 0033 I2 (S6): admission is the translation succeeding (D1), so the fact is
# the circuit's: translated, or the node whose rule is missing and the row that
# brings it. The compiled tier's `incremental rule=` / `retraction rule=` lines
# (an admission list and a retraction class) were these checks until S6; the
# shapes it refused (self join, outer join, pre-group where, a str key) translate.
check wql_incr_eligibility_matrix '[facts] ok_join circuit rule=translated out=Project'
check wql_incr_eligibility_matrix '[facts] no_join_self circuit rule=translated out=Project'
check wql_incr_eligibility_matrix '[facts] no_join_outer circuit rule=translated out=Project'
check wql_incr_eligibility_matrix '[facts] no_where circuit rule=translated out=Project'
check wql_incr_eligibility_matrix '[facts] no_strkey circuit rule=translated out=Project'
check wql_incr_eligibility_matrix '[facts] no_rel_agg circuit rule=translated out=Project'
check wql_incr_eligibility_matrix '[facts] no_rel_agg circuit scc=dist rule=nested lattice=[dist]'
check wql_incr_eligibility_matrix '[facts] no_retract_avg circuit rule=translated out=Project'
# ADR 0033 I5: a clause above the group that reads the REPRESENTATIVE row (its
# first arrival) is a translation gap — the emitter used to write a step naming
# an unbound row var; the three clauses: select, a rel body's select, order by
check wql_incr_eligibility_matrix '[facts] no_rowsel circuit rule=gap at=Group row=I2'
check wql_incr_eligibility_matrix '[facts] no_rowsel_rel circuit rule=gap at=Group row=I2'
check wql_incr_eligibility_matrix '[facts] no_rowsel_order circuit rule=gap at=program row=I2'
# an f64 sum / avg / min / max translates (ADR 0033 D5: canonical order and value)
check deem_incr_fp_key_multiplicity '[facts] fq circuit rule=translated out=Project'
check deem_circuit_fsum_e2e '[facts] f1 circuit rule=translated out=Project'
check wql_incr_eligibility_matrix '[facts] ok_rel_rec circuit rule=translated out=Project'
# ── each SCC's translation, the planner's choice and its ground (I6); `runs` lists
# the rels whose SCC driver an EMITTED step calls again (no_rel_agg is not emitted, O1) ──
check wql_incr_eligibility_matrix '[facts] ok_rel_rec circuit scc=path rule=nested'
check deem_circuit_recompute_e2e '[facts] p1 circuit scc=p rule=recompute runs=[p] ground="a subsumptive rel: dominance has no Δ-rule"'
# ── a recursive min/max rel is a LATTICE member of nested time (I7, D4): its
# Distinct decides whole keys per round, so no Recompute ground is left for it ──
check deem_circuit_recompute_e2e '[facts] p2 circuit scc=d rule=nested lattice=[d]'
check deem_circuit_recompute_e2e '[facts] p3 circuit scc=d rule=nested lattice=[d]'
check deem_circuit_lattice_e2e '[facts] s1 circuit scc=d rule=nested lattice=[d]'
check deem_circuit_lattice_e2e '[facts] s2 circuit scc=b rule=nested lattice=[b]'
check deem_circuit_lattice_e2e '[facts] s3 circuit scc=p rule=nested lattice=[p]'
check deem_circuit_lattice_negcycle '[facts] sp circuit scc=d rule=nested lattice=[d]'
# ── provenance (I9, D8): a witness walk per SCC, or the gap that refuses it ──
check deem_circuit_explain_e2e '[facts] x1 explain scc=path rule=witness'
check deem_circuit_explain_e2e '[facts] x2 explain scc=tc rule=witness'
check deem_circuit_explain_e2e '[facts] x3 explain scc=even rule=witness'
check deem_circuit_explain_e2e '[facts] x4 explain scc=reach rule=witness'
check deem_circuit_explain_e2e '[facts] x5 explain scc=d rule=witness'
check deem_circuit_explain_e2e '[facts] x6 explain scc=far rule=gap why="a traversal, outer join, group or inner rel in a member'"'"'s rule"'
# ── the aggregate's group-frame class (E3) ──
check wql_aggregate_e2e '[facts] dept_stats aggclass rule=PURE'
# ── compile every fixture once per channel, in parallel ──
declare -A seen=()
FIXS=()
for f in "${CF[@]}"; do
    [ -n "${seen[$f]:-}" ] && continue
    seen[$f]=1
    FIXS+=("$SRC/$f.logos")
done
facts_require "$FACTS" "$LOGOSC" "plan ground facts" "${FIXS[@]}"
for f in "${!seen[@]}"; do
    if [ "$(cat "$FACTS/$f/rc")" != 0 ]; then
        echo "FAIL: $f did not compile"
        grep -v -e '^\[plan\] ' -e '^\[facts\] ' "$FACTS/$f/plan.err" | head -3
        fail=1
    fi
done
# A module that names no `explain_` gets no explain walk, and so no line.
if grep -q '^\[facts\] [a-z0-9_]* explain ' "$FACTS/deem_circuit_lattice_e2e/plan.err"; then
    echo "FAIL: deem_circuit_lattice_e2e calls no explain_, yet an explain line was printed"; fail=1
fi
# The channel-off control (see the header).
CTL=deem_source_size
LOGOS_TRACE_PLAN=1 "$LOGOSC" "$SRC/$CTL.logos" -o "$TMPD/ctl.o" 2>"$TMPD/ctl.err" >/dev/null
if ! grep -q '^\[plan\] ' "$TMPD/ctl.err"; then
    echo "FAIL: control $CTL printed no [plan] line under LOGOS_TRACE_PLAN=1 — it measured nothing"; fail=1
elif grep -q '^\[facts\]' "$TMPD/ctl.err"; then
    echo "FAIL: $CTL — a [facts] line was printed with the facts channel off"; fail=1
fi
i=0
while [ "$i" -lt "${#CF[@]}" ]; do
    f="${CF[$i]}"; want="${CW[$i]}"
    if ! grep -qxF -- "$want" "$FACTS/$f/plan.err"; then
        echo "FAIL: $f — expected the facts line"
        echo "    $want"
        echo "  got:"; grep '^\[facts\]' "$FACTS/$f/plan.err" | sed 's/^/    /'
        fail=1
    fi
    i=$((i + 1))
done
[ "$fail" = 0 ] && echo "plan ground facts: 24 cases (3 join, 5 merge, 3 access, 4 mode, 4 incremental, 3 retraction, 1 dred, 1 aggclass), rule + held + negative explanation pinned"
exit $fail  # lint:exit-ok — `fail` is set only to the literals 0 and 1
