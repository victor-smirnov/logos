# ADR 0020 — Memoria: the container-interface plane of Deem, and Canon, its design orchestrator

- Status: PARTIALLY IMPLEMENTED (checked). Accepted (user; pair-designed, `1c6faaf23`). Landed: §10 steps 1–3 — the `container` item (`8b059e933`, `e596b3600`; `SemaChecker::reconstruct_container_def`), Canon verdicts (`6255d860a`, `stdlib/lcm/canon/canon.logos`), verdict-driven projection (`1082b58be`), kinds `vector`, `ordered_map` (`c8cca71a8`), `multimap` (`a3cc020e8`), `node` / `branch`, measure `sum` (ADR 0027 S14, `0d7ece9d6`) in `stdlib/lcm/canon/vocab.logos`, the parity gate measured not-equal, ceiling 1.45x (`87f40c9b6`, `tests/logos/ctr_point_parity_gate.sh`); step 4 in part — `apply_delta` over a Z-set of rows (ADR 0039 M9, `9ab7cbebc`, `stdlib/lcm/canon/zset.logos`), `delta_since` (M5, `27a81b955`); step 4 further — the DML statements `insert into` / `delete from` / `update … set` / `upsert into`, first over an `ordered_map` (`eed173950`, `d5e6af2d3`, `e9f2e0c11`), now over every kind through the `DmlMap` / `DmlBag` / `DmlSeq` impls a `container` item emits (`stdlib/mem/wql/dml.logos`, `stdlib/lcm/canon/container_item.logos`) and the ingestion gate `logos_09_ctr_ingest_dense`, 37 Ir/row against the C++ floor 43 (`23504b58b` … `78f80c32e`); step 5 in part — indexes as library wrappers read as Deem sources (ADR 0027 S12, `2ed7ee07a`, `0ed3bd314`, `stdlib/lcm/canon/rowindex.logos`), and as an access path — `where cell(e.val, N) == v` routed to a table's `op entry.val cell eq`, probe or walk decided at run time, and its order comparisons `cell ge|gt|le|lt` (`pass/memoria_row_cell_access`, `logos_09_row_cell_access_path`). §7 in part — the format check at `open` and `format_hash` as a fact, with the store catalog's format queries (`logos.lcm.canon.catalog`), and a build's expectations checked against a store (`catalog_moved` / `catalog_missing`). The wave-0 implementation strategy is superseded by ADR 0021. Step 4 further — Queue as a delta source over a persistent Z-set, and `kind queue` on a declaration with Canon's not-a-rel verdict (`logos.lcm.canon.queue`). §4.1 `freq` / weighted sampling — `measure sum(<value>)` as a weight, `sample(r)` over every key shape (`pass/ctr_weighted_sample`, `pass/ctr_weighted_sample_keys`). §5 composition — `part <role> <Name>;` judged by Canon over the part's own facts, roles as data, a queue over a named Z-set log, the part's name resolved through imports (`pass/ctr_queue_part_log`, `pass/ctr_queue_part_log_imported`). §6 `#[derive_rel_source]` — a native struct's Vec fields as deem! relations (`pass/deem_derive_rel_source`). §4.3 CREATE FROM SELECT — `ctas`, atomic create-and-fill (`pass/deem_ctas`). Open: AssocMemory, the placement decision.
- Date: 2026-07-13
- Builds on: ADR 0016 (mappings first-class; since c246699b/e8689a51 the whole
  query surface is language items — `deem`/`mapping`/`rel`; `deem!` retired,
  0.10.0), ADR 0017 (epoch = commit; journal + replay), ADR 0018 (Memoria
  port; NO compilation firewall §2.4; registry `(ctr_hash, block_hash) →
  BlockOps`), ADR 0013 (DBSP incremental engine, ±-provenance), ADR 0015
  (completeness-oracle pattern — the orchestrator here is its separate
  prototype), the checker-enforced view-invalidation contract
  (6adf7149/d5e232ff).
- Supersedes: the "structure of views" application-interface plan implicit in
  ADR 0018 §1 (the C++ containers-api surface as the model for the Logos API).

---

## 0. Context

C++ Memoria's hardest engineering was not algorithms but the API plane: a
layered stack (raw packed structures → containers → clients) separated by a
compilation firewall (CF), with bulk data crossing the CF as buffers of views.
The CF conflated three concerns: (a) compile-time insulation (a C++ template
pathology), (b) abstraction over storage engines, (c) forced batching of data
transfer (virtual-call cost made per-element access across the CF
unaffordable).

In Logos: (a) is structural — modules/binary archives insulate compilation;
(b) is trait-level, monomorphized; (c) dissolves — cross-layer calls inline,
so batching becomes an access-pattern choice, not an architecture. Views are
language objects whose validity the borrow checker enforces (a live view of a
block blocks every `&mut` on it — the invalidation contract).

Old Memoria's container interface was designed "for all occasions" because no
query engine existed above it. Now one does: **Deem is the primary consumer**.
The API is therefore designed top-down — from the needs of Deem's execution
model, with old Memoria as a capability reference (not an interface source),
down to physical layout (pkd).

## 1. Decision: the level map

```
Deem plane      rels, adornments, static plans, Z-sets            (the language)
   ↑ mappings — generated projections (item pipeline; attribute-derive for externals)
Memoria         container-interface language: kinds, measures,    (THIS ADR)
                cursors, batch ops, delta plane
   ↑ impl
implementations b+tree & friends over pkd                          (placement: §7)
   ↑
pkd             packed physical layout (blocks, slots, columns)
```

- **Memoria is part of Deem — fully integrated from day one.** Memoria
  declarations are LANGUAGE ITEMS immediately (user decision: no library/
  macro incubation phase), riding the machinery the deem arc rehearsed:
  contextual keywords (no reserved identifiers), RAW_TEXT bodies, DEF/DONE
  node pairs so binary-archive consumers re-register declarations
  (cross-module Canon reasoning needs exactly this), ABI break as the
  routine price of a language arc (the 0.10.0 precedent). The concrete item
  surface is the first-wave syntax spike's deliverable. Container
  IMPLEMENTATIONS incubate in `conuco/memoria`; the language work lands in
  the language tree directly.
- **Memoria is an ONTOLOGY of data structures with two facets**: descriptive
  (kinds, measures, laws, capabilities — the ontology proper, Canon's rules
  are its axioms) and operational (real traits with real signatures —
  cursors, views, builders — compiling to monomorphized calls). The fact
  mirror stitches them: every ontological assertion is pinned to a
  compilable artifact. The operational facet is what keeps this ontology
  from floating away from executable reality.
- Containers are NOT necessarily tables. From the planner's seat a container
  is whatever its mapping projects: table, index (an access path), queue (a
  pure delta source), associative memory (a soft source). The interface level
  speaks *data-structure semantics*; mappings translate to *relational
  semantics*.

## 2. Requirements, derived top-down from Deem

Read plane (static plans):

1. **scan** — tuple enumeration in leaf order, span-per-leaf, zero-copy views.
2. **seek by bound prefix** — the adornment path; every join's inner loop.
   Must compile to shuttle descent (log n), not scan+filter (§10 parity gate).
3. **range** — `k ∈ [a, b)` for comparisons and merge joins.
4. **ordered metadata** — the planner must KNOW enumeration order (merge
   joins, streaming aggregates without re-sort).
5. **cardinality / rank / sum** — join-ordering estimates + sublinear
   aggregates (range count, top-k, select_k). Ranked/summed trees are the
   Memoria capability SQL engines lack; the deferred sum-index gets its
   "need" here — from the planner, not from bt.
6. **projection pushdown** — read only needed columns ⇒ leaves are COLUMNAR
   (C++ PackedDataTypeBuffer re-derived as a requirement, not inherited).

Incremental plane (DBSP):

7. **deltas per epoch** — `changes(since) → Z-set` (epoch = commit, journal +
   replay already exist per ADR 0017).
8. **snapshot anchoring** — every read borrows `&Snapshot`; committed CoW
   snapshots are immutable ⇒ shared borrows of arbitrary extent are sound by
   construction. Writers take the `&mut` path — the view-invalidation
   contract one level up.

Write plane:

9. Deem delivers writes as **Z-set batches per commit** ⇒ the primary write
   path is `apply_delta(sorted batch) + commit`, i.e. bulk-build/merge — old
   Memoria's killer feature becomes the NORMAL write mode. Point
   assert/retract is secondary sugar. Rules-with-effects (ASP) stay out of
   scope; the DML statement layer over PURE queries is in — §4.3.

## 3. The interface language: three orthogonal axes

The language separates, without mixing:

- **A. Element contract** — what `T` must be: `Fst`/`StableLayout`/
  `EntryBytes` (already built at pkd level).
- **B. Kind semantics** — Map/Vector/Queue/… as traits with laws. Laws are
  not type-system-expressible; the oracle harness checks them (property
  tests), and STRUCTURAL invariants are Deem queries over low-level pkd/bt
  rels ("branch max = child max", "offs monotone", "back-refs closed") —
  verification in the same language as access.
- **C. Measure declarations** — which monoids annotate the tree.

The core theft from academia is the finger-tree measurement framework
(Hinze/Paterson): a tree annotated in a monoid, search = descent by a
predicate over branch summaries. Old Memoria's branch keys and sum indexes ARE
this: max-key = monoid max ⇒ seek; count = (+,0) ⇒ rank/select; sum(len) ⇒
byte offsets. **find/rank/select/range/seek are ONE operation — predicate
descent over measures** — so the interface core stays small. Shuttles are
zippers (Huet) + task logic; cursors are zipper state + a snapshot borrow.
Stepanov's iterator-category lattice is the discipline precedent for the
capability lattice; Calcite traits / System R "interesting orders" for the
planner profile; Okasaki for the persistence vocabulary; monoid comprehension
calculus (Fegaras/Maier) if the projection bridge ever wants a correctness
proof (mapping = monoid homomorphism).

The capability lattice (RelScan/RelSeek-by-adornment/RelRange/RelOrdered/
RelRank/RelDeltas) is NOT the container interface — it is the **output
profile of a mapping**: what the planner sees after projection. Containers
declare semantics (B) and measures (C); profiles are derived (§5).

View contract (until explicit lifetimes exist): view-returning interface
methods take `&self` + scalars only, so elision ties the result to the
receiver unambiguously — the checker's `result_borrows_self` heuristic makes
this a hard API rule, not a convention.

### Result-set materialization: the view-schema policy, refined

Old Memoria's data-lifting technique — lightweight structures of views
(view-schemas) — survives in the Deem plane, refined into a two-mode COLUMN
policy for tuple flow:

- **by-value** — primitive/small columns (`Fst` ∧ `sizeof ≤ 32B`, incl.
  composite fixed keys) are COPIED into tuples: copying ≤ 32B beats
  indirection and frees the tuple from the borrow.
- **by-view** — everything else (str, blobs, nested entries) flows as views:
  borrow-carrying tuples anchored to `&Snapshot` — the mechanism already
  proven at the Writ level (`#[borrow_carrying]`).

Column mode is DERIVED, not hand-declared: a Canon rule over `entry_shape`
facts (`fst(col) ∧ size(col) ≤ threshold → by_value; else by_view`). The
threshold (32B default) is metaprogram configuration (the WritStatic config
space), not a hardcoded constant.

Without fanaticism: both scenarios are engine-level. A consumer/algorithm may
request OWNED results (materialize mode — result must outlive the snapshot,
or the algorithm prefers ownership/locality); the engine then copies
DIRECTLY at extraction — no intermediate view-schema is built and then
deep-copied. View mode remains the zero-copy default for pipelined plans.

## 4. Kinds: first wave and their projections

First wave (accepted): **Map (ordered), Vector, Queue.**

| kind | native vocabulary | planner projection |
|---|---|---|
| Map<K,V> | find/range/cursor, apply_delta | EDB rel: scan+seek+range (+rank with count measure) |
| Vector<T> | select_k/rank, spans | EDB rel with POSITION column; O(log n) positional adornment |
| Queue<T> | push_batch/poll/subscribe | **not a rel — a pure delta source** (Z-set stream, no integrated state) |

Queue closes the DBSP square: table = integrated stream, queue =
differentiated table; the interface level spans both poles of one algebra.
(The same queue interface is Hest's future substrate — designed with both
consumers in mind, gated on neither.)

Second wave: **Index** — not an independent rel but an ACCESS PATH of another
rel (seek-only profile; the planner rewrites base-rel seeks into probes);
**AssocMemory** — a "soft rel": probe = top-k by similarity, a score column,
no enumerable extension; planner-wise an oracle source (same slot as
built-ins). The bridge toward the reasoner-registry endgame; listed with a
profile now, implemented much later.

### 4.1 Beyond enumerable columns: system measures and dense domains

The plane's relational model is OPEN along two axes; both are proven Memoria
capabilities (C++ instance), and both enter the VOCABULARY now regardless of
implementation wave.

**System measures — frequency and weighted sampling.** Any container may
attach the dedicated system attribute `freq`. As a measure (monoid `sum w`,
prefix sums in branch nodes) it derives O(log n) weighted sampling: draw
r ∈ [0, total), predicate-descend by cumulative weight. No new machinery —
axis C (§3) paying out: a decoration ANY kind can add; Canon rule
`measure(C, sum freq) → can_sample(C)`. Two consumers: query-level sampling
operators (probabilistic/approximate algorithms) and the optimizer's own
cardinality estimation. Sampling is nondeterministic choice — outside
classical Datalog semantics — so it enters plans as an explicit
operator/source profile, not as a change to rel semantics. Staging: `freq`
is the natural SECOND measure for the Vector first load — it forces open
question §9.1 (heterogeneous measures) early, where the design risk sits.

*As built.* The attribute is a declared measure:
`measure sum(w)` over an `ordered_map`'s value column is a weight. Canon's
`canon_weight` turns it into `can_sample(C, w)` when `w` is an unsigned
integer; a signed or float weight is refused as `sample_weight`. The family
carries `"weight"` in its CFG document, so a weighted map is its own format.
Its branch keeps a fourth column, the subtree weight sum, as the second
stream of `BtBranch<K, 2>`; the ops cores are generic over the stream count.
`total_weight()` reads the root. `sample(r)` (`bt_seek_weight`) descends by
cumulative weight and returns the cursor of the entry whose interval holds
`r`; a zero weight is never drawn. The batch writers (`pack`: splice,
remove, range removal, merges) keep the weight column too: a weighted
branch is a four-column node, and a row's weight is read off its child (a
leaf's value sum, a branch's weight sum). Every key shape takes the
weight: a `str` key, a tuple key (whose handle answers `sample(r)` as the
drawn `(key, value)`), a user-type key. Fixtures: pass/ctr_weighted_sample
(single inserts, a batch, removals by key and by position, each checked
against a model) and pass/ctr_weighted_sample_keys (`str` and tuple keys).

**Dense domains — hypercube encoding (associative memory 2).** Column
domains need not be enumerable: AM2's domains are (pseudo-)continuum, and a
stored "tuple" is a HYPERCUBE (product of intervals), not a point. One box
encodes a whole cross-product of ranges — the compact representation of
many-to-many relations that enumerable-only models handle badly (|A|×|B|
materialization). Formally: constraint relations — generalized tuples as
conjunctions of interval constraints (the constraint-database line,
Kanellakis/Kuper/Revesz); matching = stab / box-intersection queries. The
vocabulary carries the axis explicitly: `domain(col, enumerable(card) |
dense)`, `encoding(rel, points | boxes)`; capabilities `can_stab` /
`can_intersect`. AM2 joins AM1 as the second associative kind — AM1 is SOFT
(score, no exact extension), AM2 is EXACT but intensional (constraint
tuples). Kind implementation: second wave+; the domain axis enters the fact
schema NOW so nothing retrofits.

### 4.2 The extension law: how container capabilities enter the plane

Containers can do more than Datalog. Using Deem as their computational
frontend poses a dilemma: extend Deem toward Memoria, or restrict containers
to Datalog. The second is REJECTED (user decision); the first proceeds by
LAW, not by precedent — "carefully" has exact mathematical content:

- **Axis 1 — annotations (semiring provenance, Green/Tannen).** K-relations:
  facts carry annotations from a commutative semiring; least-fixpoint
  semantics is preserved for ω-continuous K. Boolean K = classical Datalog;
  ℕ = bags; [0,1] = probabilities/scores (AM1); tropical = min-cost; **ℤ =
  Z-sets — DBSP already IS a semiring-Datalog instance**. Frequencies,
  weights, similarity scores, costs enter here — a change of annotation
  domain inside blessed theory, not a semantics break.
- **Axis 2 — stratified operators.** Non-monotone / nondeterministic
  capabilities (sample, top-k, select_k, argmin) enter as operators at
  STRATUM BOUNDARIES: they consume a fully-computed relation, produce a
  relation, and are FORBIDDEN inside recursion — the same law and the same
  machinery as stratified negation (already shipped).
- **Domain generalizations preserving fixpoints** need neither axis:
  constraint relations (AM2) keep Datalog semantics as-is.

Three tests for any capability entering the relational plane:

1. It is expressible as (a) a semiring annotation, (b) a stratified
   operator/source, or (c) a fixpoint-preserving domain generalization.
   Fits none → it does not enter (see the hatch).
2. **Nondeterminism is externalized**: `sample` takes an explicit seed —
   `db × seed → tuple` is deterministic and replayable (the oracle harness
   and incremental re-runs depend on this).
3. **The incrementality contract is declared in the profile**:
   `differentiated` (DBSP-differentiable) | `re-derived` (region recompute) |
   `index-backed-fresh` (e.g. the prefix-sum sampler holds no state — every
   call is fresh from the index).

**The escape hatch dissolves the dilemma structurally**: Deem is the
frontend, not a prison. Memoria kinds are ordinary monomorphized Logos
objects; their native APIs stay public and directly usable. "Restricting
containers to Datalog" cannot happen by construction — the relational plane
is a projection, not the only door. A capability that fails the tests is not
lost; it is simply not relational (consistent with the Deem-judiciously
rule: loops and group-bys are plain Logos).

Engineering note: the generalized-K engine is NOT built now. The law is
stated; instances arrive on demand (freq/sampling first, AM1 scores second);
the internal algebra is prepared — DBSP is already the ℤ instance.

### 4.3 DML: the statement layer and the ingestion pipeline

Batch construction is Memoria's strongest side — every container supports it,
and it is ~90% of the generalized constructor's complexity; relational tables
build at hundreds of MB of dense data PER CORE. The plane therefore carries a
DML layer: INSERT, UPDATE, DELETE, INSERT FROM SELECT, CREATE FROM SELECT.

This does NOT reopen §2.9's rejection of rules-with-effects: DML is a
STATEMENT layer over pure queries. All five forms reduce to one shape —

```
INSERT  q              = q → +Δ             → apply_delta + commit
DELETE  WHERE q        = q(keys) → −Δ       → apply_delta + commit
UPDATE  SET… WHERE q   = q → (−old, +new)   → apply_delta + commit
INSERT FROM SELECT     = same, q = arbitrary plan
CREATE  FROM SELECT    = CTAS: new container, schema from q's signature
```

— a pure query producing a Z-set, applied atomically at commit. Statement
reads see the snapshot the statement runs against; the delta births epoch
S+1 (ADR 0017). In §4.2 terms, effects are the third boundary-operator kind:
**sinks at the OUTERMOST plan boundary — never inside recursion, never in
rule semantics**. Datalog stays pure.

**The pipe is where the MB/s live**: the plan's output streams DIRECTLY into
the bulk builder (bottom-up leaf filling, no per-element descent); data is
copied exactly once — into the new leaves. The pipe's contract is ORDER: the
builder requires sorted input; the planner knows plan output order (§2.4
interesting orders) — matching order → direct streaming, otherwise a sort
operator intervenes. Classical CTAS machinery, monomorphized and zero-copy
to the leaf.

Consequences for the interface language:

- **Builder is first-class axis-B vocabulary** (not an afterthought): every
  kind declares its builder contract — ordered stream in → container out,
  with input-order requirements. Canon fact `builder(C, order_req)`; the
  planner matches plan order against it.
- **CTAS is the SANCTIONED materialization**: the no-gratuitous-
  materialization rule (ADR 0016) demands materialization be targeted and
  explicit — CREATE FROM SELECT is its legal form. The new container's
  schema derives from the query's column signature (Canon: entry_shape from
  the rel signature; kind/measures declared or defaulted).
- Horizon (not first wave, vocabulary must not obstruct it): a STANDING
  INSERT FROM SELECT + DBSP = a materialized view with automatic
  maintenance — the write and incremental planes converge.

**Decided (User):**

- *Surface.* A statement is the body of a `deem` item, at the top level only: never inside a `rel` or a recursion. The target is a `&mut` parameter.
  ```logos
  pub deem restock(t: &mut Stock, src: &[Arrival]) { insert into t from src a select (a.sku, a.qty) }
  pub deem purge(t: &mut Stock, lo: i64) { delete from t e where e.val < lo }
  pub deem bump(t: &mut Stock) { update t e set val = e.val + 1 where e.key > 10 }
  ```
  The statement's delta is checked whole before the first write, so a refused statement writes nothing. The commit is the caller's, as with `circuit_tick`.
  The streaming `insert into` / `upsert into` is the exception (ADR 0042 E3). When the source query takes the §12 direct door and does not read the target, the statement writes packet by packet. Each packet is checked whole before it writes. A refusal after an earlier packet wrote leaves those packets in place and carries `RevertContainer`; `revert_updates()` drops them. A buffered source is one packet, so its refusal writes nothing and says `Retry`.
- *A present key.* An INSERT of a key already in an `ordered_map`, or in a table with a unique key, refuses the whole statement, as in SQL. Replacing a row is an UPDATE. An explicit upsert form may come later.
- *First slice.* The targets are the Canon containers whose entry is typed: `ordered_map`, `multimap` and the Z-set (`str -> i64`). Tables wait for their row type (ADR 0027 OPEN-2). CTAS and the bulk pipe are the second slice, together with the ingestion gate.

**Slice 1a, an `ordered_map` with a fixed-width key and value:**

- *Grammar* (`wql.peg`). A program ends in a query or in a statement (`dml_stmt`), after any rels. A rel body is a `query`, so a statement there does not parse. New keywords: `insert`, `into`, `delete`, `update` and `set`.
- *Lowering.*
  - `core::lower_program` lowers the statement's query into the entry and records the statement as `CProgram.dml`.
  - An insert keeps its own `select`.
  - `crewrite::core_desugar_dml` writes the other two projections: `e.key` for a delete, `(e.key, new key, new value)` for an update. `set` names the target's columns, `key` and `val`.
- *Emission* (`wql::deem_dml`). The query is emitted as a private `__dml_<name>` that takes the target as `&`. An insert whose query does not read its target is not handed it, and its natspec entry is dropped: every native source the query is handed is scanned, so passing an unread target would drain the whole map on each insert. The fn under the written name runs it and hands the rows to `dml_insert`, `dml_delete` or `dml_update`, which live in `logos.std.wql.dml`. The fn returns `Result<u64, DmlError>`, the row count. A failed query is `DmlError::QueryFailed`. The variant is not named `Query`, which is a cut symbol of the interpreter census.
- *Refusal before the first write.*
  - An insert refuses a present key (`KeyPresent`) and a key the statement writes twice (`KeyRepeated`).
  - An update refuses a new key written twice. It also refuses a new key held by a row the statement leaves alone. It admits a key that another of its rows vacates.
- *The target.* `impl DmlMap<K, V>` is emitted on every BTSS `ordered_map` family whose key and value are fixed-width (`container_item::emit_cow_map`).
- *Fixtures.* Each expected count was computed by hand from the fixture's data, independently of the compiler.
  - `pass/deem_dml_ordered_map`, checked against a `BTreeMap` model after every statement: 300 scrambled inserts, the two insert refusals, a delete by value, an update of values, a key move, a move onto a kept key (refused), a shift onto vacated keys, an insert from a rel, an insert that reads its own target, a private statement, and a delete with no predicate.
  - `fail/deem_dml_target_not_mut`, `fail/deem_dml_update_column` and `fail/deem_dml_in_rel`.
  - `pass/deem_mut_container_param`: a `&mut` container parameter keeps its `mut` and its native source.
- *Controls.* Each one turned the pass fixture red through `lt`:
  - the present-key check removed;
  - the repeat check removed;
  - the kept-key check removed;
  - vacated keys not admitted.
- *Compiler.* The compiler fix, from the peer session, lands with this slice. Two places in `sema_expr.cpp` lost a parameter's `&mut`:
  - the respelling of a `<typeof(C) as CtrFamily>::Handle` projection by its struct name;
  - the native-source lookup, which read `&mut H` as `mut H`. Both natspec copies now strip the reference spelling with `deem_param_base_type_` (`&`, `&'a`, `&mut`).
- *Pins.* Measured leave-one-out per fixture, with the attribution in each pin's comment in `plan_ground_census_gate.sh`. The DML fixture adds 8 query outputs: 3 are direct doors and 5 refused. It adds no drain.

**Slice 1b, a `str` value:**

- *Owned rows.* A query row that reads the target holds a lazy `{N}Value` handle, which borrows the map, while the write takes it mutably. The wrapper first turns the rows into owned rows with `DmlOwn`: `dml_own_pairs` for an insert, `dml_own_triples` for an update. Then it writes. `DmlOwn` is implemented for the primitives, `String` and `&str` in `logos.std.wql.dml`; Canon implements it for each family's `{N}Value` (to `String`).
- *The target.* A volume family implements `DmlMap<K, String>`. `DmlMap::dml_put` takes the value by reference.
  - A volume family gains `contains_key`. Its `get_or` cannot tell an empty value from a miss.
- *Frame limit.* `DmlMap::dml_fits` is checked with the other refusals before the first write. A row over the frame limit refuses the statement as `DmlError::TooLarge`, instead of tripping `insert`'s assert halfway through.
- *Fixture.* `pass/deem_dml_str_value`, checked against a `BTreeMap<i64, String>` model:
  - 200 inserts with values of varying length;
  - a present key (refused);
  - a delete;
  - a key move that carries the stored value;
  - an insert that copies values out of the target;
  - an update that sets a value from a `&str` parameter;
  - a value over the frame limit (refused, together with its small sibling row).
- *Controls.* Each turned the fixture red through `lt`: `dml_fits` always true (the assert aborts mid-statement), and a `{N}Value` owned as an empty string.
- *Compiler divergence, closed.* `impl DmlOwn for &'s str` once had to spell its receiver `self: &Self`, because the Rust spelling `&&'s str` was refused as not matching the trait. Closed by `4150b665e` (squeue `impl_ref_target_self_receiver`); the impl now spells `self: &&'s str`.

**Slice 1c, upsert:**

- *Surface.* `upsert into t <query>`, the spelling CockroachDB uses. It is the explicit form of replacing on a present key, so `insert into` keeps SQL's refusal. New keyword: `upsert`.
- *Semantics* (`dml_upsert`). A present key's value is replaced and an absent key is added. A key the statement writes twice still refuses (`KeyRepeated`): otherwise the result would depend on the order of the query's rows, which a relation does not have. The frame limit is checked before the first write, as for an insert.
- *Fixture.* `pass/deem_dml_str_value` covers two present keys replaced (one with an empty value) plus a new key, and a repeated key (refused). A control removed the repeat check and turned the fixture red.
- *Left in slice 1:*
  - `multimap` and the Z-set, which were not Deem sources at slice 1c (a `str` key did not project; a multimap emitted no source). Both landed below.
- *The multimap source, as measured *
  - *No new hub trait.* A multimap implements `OrderedMapSource<K, V>`, with `rel entry(key, val)` giving one row per (key, value) pair, in key order and then stored value order. The hub does not promise one row per key: uniqueness is a separate `unique <rel> = <col>` declaration, which the Canon map families make and the multimap does not. The planner's consumers of order accept equal keys in a row. The merge join keeps a run of equal step rows (`__mr`), and `order by` and DESC elision hold under ties.
  - *What it needs first is a forward walk.* The BTFL runtime has positional seeks only (`btfl_seek_nth`, `btfl_row_at`, `btfl_key_run`). A source built on the family's `seek(n)` cursors would pay one descent per row, O(n log n) for a scan. The step is a leaf-to-leaf walk over the key stream and its value runs (`btfl_walk_*`). The source's `rel entry` materializer and its `op entry.key eq/ge/le` ride on that walk.
  - *Landed:*
    - `btfl_walk_pairs` / `btfl_walk_next` in `logos.mem.bt.btfl`: one descent to the first leaf, then leaf to leaf through the path. A value run that continues into the next leaf keeps its key.
    - The multimap family emits `{N}PairWalk`, a row-major `BatchStream` (ADR 0025 §1): each pull fills a window of up to 256 (key, value) rows from the walk. It also implements `OrderedBy<u64>`, `SizedStream` and `RowMajor`. It is row-major because a leaf's key column is run-encoded, and a row's key is its run's. The family also emits `impl OrderedMapSource<u64, u64>` with `rel entry = __ctr_mmrows_{N}` and `size entry = __ctr_mmsize_{N}` (the value stream's count, read off the root). The emitted scans call `next_batch()`, never a per-row `.next()`. `op entry.key eq = __ctr_mmat_{N} exact` answers `key == k` with the key's value run (`find`: one descent plus the run). The plan takes it and drops the residual filter. `op entry.key ge = __ctr_mmfrom_{N} exact` and `le = __ctr_mmupto_{N} exact` open the walk at a key: `btfl_walk_pairs_from(krank)` descends by the key symbol's count column, as `btfl_select` does, and keeps the path. The walk carries the rows still to come, counted off the root (`__ctr_mmbefore_{N}`: the value stream's rank at the key's symbol), which is also its exact `size`. `ge` starts at `seek_key(lo)`'s rank, and `le` stops before the first key above `hi`.
    - Fixture: `pass/deem_multimap_source` has 500 keys, key k holding k mod 7 values, inserted in scrambled order, with a tree of level > 0. Every row is checked against the rule, and the counts are derived by hand (1494 pairs). A control whose walk stops at the first leaf turned it red.
  - *The statement target, as landed *
    - *A row is named by its key only when the key is unique.* The Canon `ordered_map` families (BTSS fixed-width, BTSS volume, BTFL) now declare `unique entry = key;`, as `BTreeMap` and `HashMap` already did. The multimap does not. The DML wrapper reads the target's `?key` natspec flag (`wql::dml_natspec_unique`). With it, a delete projects the key and an update `(old key, new key, new value)`, as before. Without it, a delete projects the pair `(key, val)` and an update `(old key, old value, new key, new value)` (`crewrite::core_desugar_dml`).
    - *`DmlBag<K, V>`* (`logos.std.wql.dml`) is the write trait of a target with many values per key: `dml_fits`, `dml_add`, `dml_take`. A query keeps a repeated pair as two rows (measured), so a statement's row is one occurrence. `dml_bag_insert` adds pairs to present and new keys alike, with no present-key or repeated-key refusal. `dml_bag_delete` takes one occurrence per row. `dml_bag_update` takes every old pair before it adds the first new one. A row the query found and the target lacks is an assert.
    - The multimap family emits `impl DmlBag<u64, u64>` and `take(key, val)`, which removes the first occurrence in stored order (`btfl_remove_rows` on the value stream). The key goes with its last value. `dml_add` appends to a present key's run and inserts a new key.
    - `upsert into` a target whose key is not unique is refused at compile time: there is no one value to replace (`fail/deem_dml_upsert_multimap_fail`).
    - Fixture: `pass/deem_dml_multimap` has 2000 pairs over 60 keys, the first 50 inserted twice, with a tree of level > 0. It is checked after every statement against a model, a list of pairs compared as a multiset, and the counts are derived independently. It covers a delete by value that takes both copies of a repeated pair, an update of values, an update of keys that merges runs and one that makes new keys, an insert that reads its target, and a delete of everything.
- *A `str` key and the Z-set, as landed *
  - *Semantics.* The Z-set is an `ordered_map` `entry { key: str, val: i64 }` (ADR 0039 M9), and a statement writes it as it writes any map: a row is a key and a value, and a present key refuses an insert. Weight arithmetic stays with `zset_apply`, which adds weights and drops a row that cancels to zero. A statement that wants that arithmetic says it, as `upsert` with `e.val + w`.
  - *The source.* A BTSS `ordered_map` with a `str` key and a fixed-width value projects `rel entry(key, val)`, one row per entry in key order. A key is a VLE cell of its leaf, and the row lends it as `&'a str` (`key_at`), which is Copy, so a scan copies no key. The producer `{N}LeafWalk` is a `BatchStream` of one leaf's window per pull, with `SizedStream` and `OrderedBy<&str>`. `op entry.key eq/ge/le` land with one `seek_key` descent each. The family declares `order entry = key` and `unique entry = key`. A `str` value (a volume family) projects as the lazy handle `{N}Value<'a>` (ADR 0027 S5(d3)), whose `bytes()` reads the value when it is used; that family implements `DmlMap<String, String>` and `DmlOwn` for the handle. A private query fn whose generic params already named the query region (`{N}Value<'a>` in its row) was emitted with `<'a, 'a>`; `rexpr_walk::tps_with_query_region` now declares it once at the three sites that prefix it. Fixture: `pass/deem_dml_str_str` (300 keys, delete over `le`, update over `ge`, a key move that keeps its value, delete of everything; a control whose value handle named the window's first key turned it red).
  - *Column vocabulary.* A hub trait's argument that is a borrowed `str` (`&'a str`) is written into the natspec as the column type `str`, the spelling a deem's own rel uses (`SemaChecker::native_source_spec`, `resolve_col_ty`). Spelled `&str`, it is not a type of the EL lattice, and the column was typed `i64`.
  - *The target.* `DmlMap` now takes its key by reference, and the writes need `K: Ord + Clone`, not `Copy`. Every query column is owned before the write (`dml_own_keys`, `dml_own_pairs`, `dml_own_triples`, `dml_own_quads`, each over `DmlOwn`), because a key the query read from the target borrows it. The `str`-key family implements `DmlMap<String, V>`.
  - Fixture: `pass/deem_dml_str_key` has 400 keys `"k<n>"` inserted in scrambled order, whose string order is not their number order, spanning leaves. It is checked after every statement against a sorted model, with counts derived independently. It covers an insert of a present key (refused), a delete by value, an update over a key range (`ge`), a point update (`eq`), a key move and a move onto a present key (refused), an insert into a second map from the first, an upsert that reads its own target, and a delete of everything.
- *Slice 2, the bulk pipe for `insert into`, as landed *
  - *The path.* `dml_insert` first hands its rows to the target's bulk builder, in key order. It does this when no key repeats and each row fits: `DmlMap::dml_put_run(rows, ord)`, which stages a buffer and calls `insert_batch`. `ord` is the rows' positions in key order (`dml_key_order`). Rows already in key order are not sorted. Other rows are sorted by a stable sort of their positions, and the rows themselves are not moved. A run that lands whole between two adjacent keys of the target holds no present key, so it needs no per-row lookup. A run that interleaves the target's keys is refused by the builder, which leaves the tree untouched. That run, and a statement that repeats a key or holds a row that does not fit, take the per-row path in the query's row order. That path refuses a present or repeated key as before, with the same first error. On a multimap, `dml_bag_insert` calls `DmlBag::dml_add_run`: the rows, in the same key order, are grouped into one entry per key, with the values in row order, and given to the BTFL `insert_batch`. A `str`-key map has no batch surface yet, and its `dml_put_run` returns false. A `str` value longer than the staging buffer's entry bound (1/4 block) also sends its statement row by row.
  - *Read in place.* The splice reads its run from a `PkSrc`: a key cell pointer, a value cell pointer and a stride, or for VLE values a staging column. A staged buffer is a `PkSrc` of stride 1. When the rows are already in key order, `dml_key_order` returns an empty order, meaning the rows' own order. For a map of 8-byte integer keys and values, `dml_put_run` then points a `PkSrc` at the rows' key and value fields. The data is copied once, from the rows into the leaves. At 200k rows, the whole statement measures 291 Ir/row under callgrind, against about 321 for C++ Memoria's `Map::append` (`examples/ingest_map.cpp`).
  - *What it is not yet.* The rows are still materialized as a `Vec` first. Other key and value types, and rows not in key order, are copied into the buffer. The library sorts at run time. The planner does not yet match plan order against a `builder(C, order_req)` fact, which would drop that sort when the plan already yields key order. The CTAS surface (`create … from`) and the ingestion gate against C++ Memoria are open.
  - *Gate.* `logos_09_ctr_dml_bulk_insert` (`dml_bulk_insert_gate.sh`) counts calls with callgrind over `pass/deem_dml_bulk_insert`. That fixture checks every statement against a model: an i64 map, a str-value map and a multimap, with ascending, above-every-key, between-keys, present-key, repeated-key and out-of-order statements. The fixture also has out-of-order statements on all three families; the multimap one repeats each key. The gate asserts, exactly and from counts derived by hand: seven map runs and three multimap runs given to the builder; of the seven, four i64 runs read in place and three staged; per-row lookups only for the refused statements (34), 30 per-row writes and 60 adds. Two controls turned it red: one skipped the builder (2104 lookups), and one skipped the sort. A third control disabled the in-place read, and the gate refused (no `dml_put_run -> insert_run` edge).

### 4.4 DDL: managed tables vs mapped externals

Two source classes in the plane:

- **Deem-managed tables** — ordinary multi-column containers living in the
  store under Deem's management: full lifecycle via DDL (CREATE / ALTER /
  DROP TABLE).
- **Mapped externals** — objects whose shape is owned by their own
  declarations, projected via mappings: NO DDL; the mapping is the
  interface.

**The catalog is EDB, in Canon's vocabulary.** CREATE TABLE = write
`kind/entry_shape/measure/format_hash` facts into the store catalog +
allocate the container + register the format. This is EXACTLY Canon's fact
schema — one vocabulary, two lifetimes: compile-time facts about
declarations (Canon) and the runtime catalog of live store objects.
Consequence: **Canon's validation rules double as runtime DDL validators** —
rules are ordinary Deem rules and run in either tier.

**Schema is epoch-scoped: ALTER is non-destructive by construction.** In the
CoW store a schema change is a commit: new epoch, old snapshots keep reading
the old schema, time-travel includes schema. Migration paths — both
available, chosen per ALTER kind:

- **eager rewrite** via the §4.3 pipe: CTAS into the new format + swap —
  bulk speed (hundreds of MB/core) makes a full rewrite cheap;
- **lazy per-block**: the registry already supports format coexistence
  (`format_hash`) [no format registry and no `format_hash` exist; see the note in §7.: `format_hash` exists, a hash of the stored schema bytes; per-block coexistence does not]; blocks upgrade on CoW touch — fit for metadata-only
  changes (add column with default).

**Static/dynamic tiers.** Statically declared managed tables are schema
items queries compile against; their DDL materializes at store open, where a
Deem query over the catalog checks compiled expectations against reality
(mismatch → error or migration) — the principled form of the migrations
story. Runtime CREATE serves the dynamic query tier (the ADR 0012 interp
path). §4.3's CTAS = CREATE TABLE + INSERT FROM SELECT, so CREATE enters
with the Map wave; ALTER is second wave+.

**Live self-evolution.** Standing computations (DBSP fixpoints, materialized
views, subscriptions) are BRANCH-ANCHORED consumers: runtime DDL creates a
new branch, and old fixpoints keep running on the old schema untouched —
their delta streams live there. Migrating a standing computation is
blue-green INSIDE the store, by construction: backfill on the new branch via
the CTAS pipe (bulk speed), delta catch-up, consumer switch, retire the old
branch. Zero-downtime schema evolution is a property of the construction,
not an ops procedure. Horizon: this is precisely the substrate property the
self-applicable-reasoner line (ADR 0015 / Synthea) requires — a system
reshaping its own schema while its reasoning fixpoints keep running. Open:
merge semantics for schema-DIVERGENT branches (the ADR 0017 multi-parent
merge meets DDL) — §9.

## 5. Canon — the design orchestrator

**Canon** (κανών — the measuring rod, whence "rule"; the judge-by-measure,
register-mate of Writ and Deem). **Role: orchestrator of container DESIGN —
never in the query-execution path.** It replaces, in principled form, what
mbt + the BTTypes/CtrTF template floors were in C++: the thing that derives,
from declarations, what exists, what is complete, and what to generate.

- **Facts** — a mirror of Memoria declarations, emitted natively by the
  item handlers (§1; pipeline-shape precedent: ADR 0014 docs):
  `kind(C, ordered_map)`,
  `measure(C, M)`, `entry_shape(C, S)`, `domain(col, enumerable(card) |
  dense)`, `encoding(rel, points | boxes)`, `leaf(C, L)`, `impl(C, Trait)`,
  `builder(C, order_req)`, `format_hash(Impl, H)`, …
- **Rules** — ordinary `mapping` modules over those facts: capability
  closure (`measure(C, count) ∧ annotated_tree(C) → can_rank(C)`), profile
  projection, column materialization modes (`col_mode` — §3), completeness
  queries ("what is missing for Vector to serve as a
  Map leaf?"). Capability composition is a transitive closure — exactly the
  Deem-appropriate shape; hand-listing explodes exactly where C++'s TMP floor
  did.
- **Harness** — the Memoria item handler (managed kinds) or attribute-
  derive (mapped externals) runs Canon via metacall at compile time and
  consumes its verdicts to emit the projection. First production instance of
  "the compiler invokes a reasoner".
- **A Deem APPLICATION, not a Deem extension**: Canon's own reasoning is
  classical stratified Datalog (capability closure = transitive closure,
  completeness = negation-as-failure). The §4.2 extension law serves the
  DATA plane, not Canon. Canon needs from the engine only: metacall
  execution, provenance, (later) incremental re-deem.
- **Judge, not doer** — the responsibility chain is rigid:
  `declarations → facts (compiler) → Canon verdicts (with provenance) →
  derive handlers consume verdicts → trama/metaprog emit → compiler
  compiles`. Canon never emits; metaprog never decides. If either crosses,
  mbt returns.
- **First instance of reasoner-driven codegen** — the rehearsal of
  compilation-as-deduction: Canon (containers) → the harness transfers to
  Nous (ontologies) → logosc-on-Logos (the whole language over the reasoner
  registry). The perf story (incremental re-deem) gets proven at Canon's
  scale (dozens of facts per module) before meeting logosc's (millions).
- **Two free wins**: ±-provenance ⇒ diagnostics are derivations ("C cannot be
  a Map leaf BECAUSE measure(count) is missing"); DBSP ⇒ incremental re-deem
  of profiles on per-module fact changes — a future compile-speed lever.
- **Separate from Nous, prototype FOR Nous** (user decision): the generic
  harness (facts + rules + completeness queries + provenance explanations) is
  the transferable part; the container vocabulary stays domain rule-modules.
  Thin generic core, domain as data.
- **First load: Vector** — smallest kind (one measure, count), exercises
  monoid descent, rank/select, the zipper cursor, and the full
  facts → rules → derive → generated-mapping chain.

Equational boundaries (honest): monoid laws, measure-homomorphism
correctness, kind laws (FIFO) are NOT Horn derivations — oracle property
tests now, the SMT floor later (EL ⊂ Datalog ⊂ solvers ladder).

Operation semantics as delta rules (wave direction for the oracle harness):
in a CoW/DBSP store the semantics of a mutating operation IS the delta it
commits, and a delta is a relation — so an operation SPEC is a rule deriving
the EXPECTED Z-set from the arguments and the snapshot
(`insert(k,v) ⊨ Δ = +{(k,v)} − {(k,old) | old = lookup(k)}`). The imperative
implementation (fast) is then property-checked against the declarative spec
(slow, exact) — the C++-Memoria-as-oracle pattern generalized to
spec-as-oracle. §4.3's DML reduction already carries the formalism. This is
specification and verification of semantics, not synthesis of
implementations.

## 6. The projection bridge

Direction (accepted): **interface → relational projection is generated**,
never "table generates container". For MANAGED kinds the bridge IS the item
pipeline (§1): the Memoria item's handler emits facts, runs Canon via
metacall, hands verdicts to metaprog — projection generation is the item's
compilation semantics, not a separate attribute. Hand-written = kind impl
over bt/pkd (semantics); generated = the projection (mechanics): scan from
cursor, seek from find, range from range-cursor, deltas from the journal.
Attribute-derive (`#[derive_rel_source]`, precedent `#[derive_graph_source]`)
remains for MAPPED EXTERNALS only (§4.4) — native objects projected via
mappings. Container configs remain WritStatic (ADR 0018) — the config space
is itself EDB, queryable by Deem; the loop closes.

- **`#[derive_rel_source]` as built.** On a struct `S`, one relation per `Vec<E>` field `f`: its columns are `E`'s fields in declaration order, each typed as declared (`E` a non-generic struct), or one column `value: E` (a scalar, `String`, anything else). Per field the derive emits a source trait `__Rs_S_f { rel f(…); }`, a materializer that clones each column (`fn(&S) -> Vec<row>`), `size f` = `Vec::len`, and the impl for `S` — the source-trait mechanism (`deem.source.trait`) written by the derive instead of by hand. A deem! param `s: &S` carries the union: two or more relations are param-prefixed (`s_orders`), a single one is the param. Non-Vec fields are no relation; a struct with no Vec field is refused; a column that is not `Hash` is refused by sema's rel-column check. Two compiler edits: the quote grammar takes an antiquoted rel name (`rel #r(…);` in a trait, `rel #r = #fn;` in an impl — the name rides a child, one antiquote per node), and a deem site over an annotated struct whose impls have not landed waits a metaprog round (`note_pending_`, as a site over a pending container does) instead of answering "unknown source". Fixture `pass/deem_derive_rel_source` (a struct, a `&str`, a `String` column; a join + group over two relations; a single-relation struct); `fail/derive_rel_source_no_vec_fail`, `fail/derive_rel_source_float_col_fail`; control: the wait removed — "unknown source `s_orders`". A generic `S` (second commit): every trait, materializer and impl takes `S`'s type parameters (`impl<T: Clone> __Rs_S_f<T> for S<T>`), so a deem over `&S<i64>` reads `T = i64` off the param and a `T` column is typed by it; a lifetime or const parameter is refused. Two grammar alternatives (an antiquoted trait name with type params; `impl<…> #Tr<…> for …`), and the round wait keys on the param's base name. Fixture adds `Bag<T>` and `Two<K>` (a `K`-free relation, its `K` inferred from `Self`); `fail/derive_rel_source_lifetime_fail`; control: the wait on the full name — `source `b` is not a slice`. A `String` column (third commit) is BORROWED: declared `&str` and read `.as_str()`, the materializer's rows borrowing `&S` under elided lifetimes (`fn(&S) -> Vec<(&str, bool)>`); other columns are cloned. A `String` element's `value` column is `&str` too, so a deem selecting it returns `Vec<&str>` (the fixture binds it so: the control). Declared uniqueness (fourth commit): `#[rel(unique(c))]` on the field — the derive's helper attribute, declared by its handler as `#[metaprog_handler("derive_rel_source", attributes(rel))]` (Rust's `#[proc_macro_derive(.., attributes(..))]`) and known only inside an item carrying that derive — emits `unique f = c;`, one per call; the derive refuses another argument shape and a column the relation lacks at the field. The fixture declares `custs.name` unique: `vip_total`'s join indexes it as a map of one row per key (plan: `unique key on name`). `op` and `order` do not apply to a `Vec` field (no index; no `OrderedBy`).

## 7. Placement and versioning

- **Fundamental level (interface language + facts + rules + derive) → the
  language tree**, under the abi-diff gate; targets tools-stable early (the
  vocabulary is small and closed — it was derived from a finite requirement
  list, §2).
- **Implementations: OPEN** (decided separately, soon). Two compat contracts
  with different lifetimes: code ABI (lives with releases) vs **on-disk data
  formats** (must outlive releases). The ADR 0018 registry already decouples
  them: formats are identified by `ctr_type_hash`/`block_hash`, not by
  release. [2026-10-11: no such registry exists; the store image is self-describing — "no level, no type hashes, no registry" (`stdlib/mem/bt/memstore.logos`, save/restore header); the only TypeHash is compiler-side (`src/compiler/mono_clone.cpp`, structural TypeHash).] Both options stay open — in-tree with hash-locked formats, or a
  separate release train (the SDK-extras line). Prerequisite either way:
  `format_hash` is a first-class fact from day one, so format-compatibility
  questions ("which formats does this build read; what migrates on store
  upgrade") are Deem queries over the registry.
- **A container's format is checked at `open`.** A family publishes its CFG document into every root it makes (`ctr_publish_meta_static`), and that document's content hash is the family identity (`@hs`). `open` / `open_read` of every generated family now compares the root's system document with its own byte for byte (`meta_is`, `stdlib/mem/bt/meta.logos`) and answers `Err(CtrError::WrongFormat)` (Resolution Retry) on a mismatch, before taking a hold. Before, a u64→u64 map opened as u32→u8 answered `get(3) = 184`, the low byte of 3000. Measured on the way: the check first admitted every pair, because the CFG spliced into a factory chunk is the RESOLVED value AST (`{NAME, VALUE, SLOT_UID}`, no TYPE) and `lower_writ_val` lowered such a slot as an anonymous type (uid 0, no name) — every family's stored document was one byte string, so the store's self-description named no column type either. The slot now finds its type by uid (`cfg_slot_type_of`, filled where the resolved form is minted). Fixture `pass/memoria_open_wrong_format_refused`: seven refusals (value width, a generic's key or value width, a vector against a map either way, `open_read`), a twin declaration and the right family reopen after them.
- **`format_hash` is a fact.** A format is the schema document a family writes into a root; `format_hash` is FNV-1a-64 over those bytes — the bytes `open` compares, so equal hashes is "this family opens that container", up to a collision. It is not `family_id` (`@hs`), which the compiler hashes over the declaration's AST and nothing can recompute from a store. Two sides carry it: the store, from bytes alone (`MemorySnapshot::ctr_format_hash`), and the build (`CtrFamily::format_hash`, emitted beside `family_id` over the same CFG blob). `store_catalog(ms, families)` (`logos.lcm.canon.catalog`) writes both into one fact document — `stored {id, kind, format}`, `formats {name, format}` — and the two format questions are Deem queries over it: `catalog_reads` (which stored container this build reads, and with which family) and `catalog_unread` (which it does not — what a store upgrade has to migrate). Fixture `pass/canon_catalog_formats`: a twin and a generic at `<u64, u64>` share Ledger's format (the name is not in the document); a narrower map and a vector at another width are unread. Left: per-block format coexistence (lazy migration, §4).
- **A build's expectations against a store.** The stored half of the catalog is persisted already — each root carries its schema document, and `store_catalog` reads it; a second copy would add nothing. What a store lacks is a container's declared NAME, and it cannot hold one: a family is keyed by its format (`CtrClass<NameCfg>`, twins one family; the name lives in the `type Name = …` alias only), so no `create` knows it. The application, which chose every `ctr_id`, does. So the §4.4 check takes the expectations from the build: `store_catalog_expecting(ms, families, [(id, name, format)])` adds an `expected` section, and two Deem queries answer the migration question by the build's name — `catalog_moved` (held at that id in another format) and `catalog_missing` (not held). Fixture `pass/canon_catalog_expected`; control: the format comparison dropped — `moved` lists the holding containers too (diagnostic 4). A name slot in the root (designed first) was dropped on this finding.

## 8. Non-goals

- No compilation firewall port (ADR 0018 §2.4 stands).
- No rules-with-effects (the DML statement layer §4.3 sits ABOVE pure
  queries; ASP later, if ever).
- Canon does not execute queries, emit code, or check types.
- No byte compatibility promises pre-stabilization (break-freely rule), but
  format identity is tracked by hash from the start.

## 9. Open questions

1. **Heterogeneous measures**: branch summaries are monoid TUPLES
   (max-key × count × sum-len). Tuple type with componentwise Monoid impl, or
   separate measure declarations composed by metaprog (more flexible — adding
   a measure doesn't change the container type — but needs derive machinery
   immediately)?
2. **Entry shape ↔ columns**: a schema-like row declaration from which derive
   gets both the columnar leaf layout and the rel columns — reuse Writ
   `schema` or a Memoria-native declaration (smells like the WritStatic
   config space)?
3. **Cursor genericity**: one generic zipper-state Cursor vs per-kind cursors.
4. **Implementation placement** (§7) — pending the format-versioning
   decision.
5. **Memoria item surface** — one `container` item with kind/entry/measure/
   builder clauses vs an item family; concrete grammar = the syntax spike.
6. **DDL surface** — schema items + store-open materialization vs an
   imperative catalog API (likely both, mirroring the static/dynamic query
   tiers); ALTER-kind → migration-path policy table; merge semantics for
   schema-divergent branches (multi-parent merge × DDL).
7. **When the Canon harness pattern transfers to Nous** (after Vector? after
   the composition wave?).

## 10. Staging

1. Syntax spike: the Memoria item(s) — grammar + AST nodes + sema
   registration + native fact emission (declarations mirror, reasoner-
   readable from day one) — co-designed with the minimal Vector interface.
2. Canon harness: rule modules + metacall invocation + provenance
   diagnostics. First load = Vector: kind decl + count measure → derived
   profile → generated rel-source.
3. **Parity gate** (the load-bearing benchmark): a bound-key seek through the
   generated projection compiles to the same code as a direct shuttle call —
   measured, not assumed. If parity fails, the whole plane pays query tax and
   the design iterates HERE before widening.
   **MEASURED 2026-10-06 (#362), gate `logos_09_ctr_point_parity`.** Not the
   same code: a point probe through the projection (`where e.key == k`, the
   `op entry.key eq` leaf-batch landing) cost 2.6x the direct `find` (wall,
   interleaved). Two of the causes were the walk's and are gone: the first
   `advance()` re-descended from the root although the landing had the leaf,
   and it binary-searched the leaf a second time for the key bound although the
   landing's ordinal bound was exact. Now one descent per probe, as `find`,
   and 1.60x in instructions (callgrind), then 1.32x once a branch's scans
   (`find_child`, `total_size`, the rank prefix) resolved their column once
   instead of per child — which also cut `find` itself by 42 % and a 100k
   insert run by 44 % (the gate's ceiling is 1.45x). The rest
   is named: the landing computes the row's ORDINAL (`bt_cur_seek_key` sums the
   left siblings' counts per level; `find` does not), and a query returns a
   `Vec`. A range or full scan pays the same one descent per leaf
   (`logos_09_ctr_leaf_descent`: 3·leaves + 2).
   **(deem, User approved): the ORDINAL is out of the point
   landing.** The gate had since moved to a per-probe overhead (2139 Ir/probe
   over `find`, ceiling 3100). The landing now descends as `find` does
   (`bt_cur_find_key` / `seek_key_local`: no `count_prefix` per level) and its
   walk keeps LEAF-LOCAL coordinates with an unresolved offset, resolved by
   one rank descent only when a re-landing (`Landed::seek_key`) or a pull
   beyond the landed leaf needs it; a key whose lower bound falls past the
   leaf keeps the ranked landing (its empty bound is an ordinal). The backward
   pull keeps the landed leaf as the forward one does since #362. Measured:
   970 Ir/probe, ceiling 1050; `ctr_leaf_descent` 3·leaves + 1. What remains
   is the walk and the `Vec`. `pass/ctr_point_landing_local` holds the
   re-landing and backward paths (controls: offset without `- pidx` → exit 6;
   a local-coordinate seek → exit 5).
4. Map + Queue; write plane as Z-set batch apply (bulk path first) + the
   DML statement layer (§4.3). **Ingestion gate** (second load-bearing
   benchmark, peer of the parity gate): dense-data CTAS throughput, MB/s per
   core, oracle baseline = C++ Memoria.
   **(deem): the ingestion gate landed, 2.3x the floor.**
   `logos_09_ctr_ingest_dense` (`ctr_ingest_dense_gate.sh` over
   `pass/deem_ingest_dense`): dense `i64 -> i64` rows `2k -> k` in key order
   into an empty `ordered_map` through `insert into`, compiled at -O2 (as the
   stdlib archives and the C++ Release build are), priced in Ir per row under
   callgrind as the difference of the deem's inclusive cost at N and N/2
   (200000 / 100000). The C++ floor is measured the same way over
   `examples/ingest_map.cpp` (`Map<BigInt, BigInt>::append`, the same rows):
   **43 Ir/row** on the current build (`~/cxx/mbuild-writ`, memoria-writ
   `2891c4598`). The "291 against about 321" of slice 2 was a -O0 program
   (logosc's default) against an older C++ build (`~/cxx/mbuild`,
, 321 today). Logos at -O2: **100 Ir/row, 2.3x the floor**
   (301 at -O0). The ceiling is a ratchet on Logos' own number (105) until
   the gap closes; the target is the floor. The gate also asserts the bulk
   path (one `dml_put_run`, read in place, no `dml_has`). Control: the bulk
   path disabled in `dml_insert` → red (4448 Ir/row, `put_run=0`, 200000
   lookups; at -O2 a lookup is `dml_insert → bt_descend_find`, `dml_has`
   being inlined).
   Where the 100 go: the leaf build `pk_pack_leaves` 57 (of which
   `commit_insert_vals` 20, `pk_leaf_new_like` 15), `dml_insert`'s checks
   around it 33 (with an out-of-line `i64::cmp` per row, 10: the `Ord for
   i64` impl lives in another archive and is not inlined), the query 10. The
   CTAS surface (`create … from`, §4.4) is not part of this gate.
   **100 → 73 Ir/row (1.7x), ceiling 76.** (a) The primitive `Ord`,
   `PartialOrd`, `PartialEq`, `Clone` impls and `Ordering`'s methods are
   `#[inline]`, as in Rust core: a generic instance in another archive
   inlines them (82). (b) `dml_run_ascends` checks the identity order in its
   own loop, which folds away for a fixed-width entry (73). What remains:
   the leaf build ~56 (931 leaves at ~12k Ir each, through the general
   `PdtBuf` price / prepare / commit path; the copy itself ~9), the query ~9.
   **73 → 37 Ir/row (0.85x the floor), ceiling 40.** An FSE leaf's geometry
   is a function of its row count alone, so `pk_pack_leaves` builds the
   first full leaf through the general path and every later full leaf as
   its region clone (`pk_clone_region`, the `pk_private` copy) with the
   cells overwritten (`PdtBuf::fill_cells`) and the index rebuilt. Oracle:
   both builds of every full leaf compared (geometry, cells, index,
   recursively) across the ctr/btree/deem/wql corpus (L0+L1, 12.5k tests);
   controls: a skipped value fill is caught; a skipped reindex cannot be, as no
   pack-family column is indexed (`btss_fmt_slot` and `interp` describe MAX /
   UNORDERED, `indexed = false`; an index is SUM only), so `reindex` is a
   no-op on both paths until a family with a SUM leaf column packs. Left: the leaf build ~20 (the
   copy ~9, the block clone ~6), `dml_insert`'s checks, the query ~9.
   **Queue as a delta source.** `Queue<M, T>`
   (`logos.lcm.canon.queue`) is §4's Queue semantics: no rel, a log of Z-set
   batches read as the change since a consumer's version — `impl Versioned`
   (`Version = u64`), the door a circuit reads a source through; `poll` /
   `subscribe` are `delta_since` at the consumer's cursor. The log lives in any
   persistent Z-set (`ZStore`): batch `s` holds row `r` under the bytes of
   `(s, r)`, so the change since `v` is one descent to `(v + 1)`
   (`ZStore::z_entries_from`, emitted beside `z_entries` over `seek_key`) and
   a walk; the version is the weight of the row `0u64`, and `push_batch` writes
   the rows and the version's +1 in one `zset_apply`, checked whole. Fixture
   `pass/canon_queue_delta_source`: four batches (a retraction, an empty
   batch), every `since`, and a fork that pushes while its committed parent
   stays (control: the lower bound `v` instead of `v + 1` → the version row is
   read as a row, trap). On the way, a compiler defect: a bounded generic impl
   (`impl<M: ZStore> … for W<M>`) at `W<<typeof(C) as CtrFamily>::Handle>`
   was an ICE in mono's first pass, which runs before the factory drain emits
   the family — the receiver counted as concrete with an unresolved projection
   inside it (`pass/ctr_handle_projection_bounded_impl`).
   **`kind queue`.** `container N { kind queue; entry { … } }`
   declares a queue. Canon judges it: capability `delta_source` and no
   `can_scan` — the "not a rel" verdict; a `measure` / `stream` / `ops` is
   refused (`queue_state`), and so is a row column with no order
   (`queue_row`: rows are stored as `RowKey` bytes). The declaration emits
   `pub type N = QueueClass<Log, Row>`: `QueueClass` is a `CtrFamily` whose
   handle is `Queue<Log::Handle, Row>`, `Log` the `str -> i64` family
   `QueueLog` of `logos.lcm.canon.queue`, `Row` the entry's tuple (`str` → `String`). So
   `create_ctr::<N>` / `open_ctr` / `open_ctr_read` give a queue, a Deem query
   over it is refused (no source trait), and its `format_hash` is the log's.
   Fixtures `pass/canon_queue_kind_decl`, `fail/canon_queue_state_refused`,
   `fail/canon_queue_row_float_refused`, `fail/canon_queue_not_a_rel`.
   Compiler defects on the way: a type CONTAINING a factory marker whose
   family is owed (`QueueClass<CtrClass<CFG>, T>`) was judged before the drain
   (bounds, deem parameters, a mismatch) instead of waiting; a deferred static
   call in a generic body kept the callee's own parameter names for what its
   arguments did not bind (`pass/generic_static_call_partial_infer`); and
   `<A as Tr>::f()` through `type A = S<X, Y>` dropped the alias's arguments
   (`pass/qualified_call_through_generic_alias`); and a `CtrClass<@{…}>`
   alias in an imported module reached the consumer's factory drain without
   its CFG document (a metaprog round's loan of the sema cache dropped it)
   and without its `<type:..>` slot types (the archive did not carry them) —
   both now carried, so the library names `QueueLog`
   (`pass/ctr_family_alias_from_library`).
   **CREATE FROM SELECT.** `ctas::<F>(snap, id, fill)`
   (`logos.lcm.canon.metaclass`) makes container `id` of family `F` and fills
   it by `fill`, a statement over the new handle — a deem's `insert into`, so
   the rows take the bulk path into the empty container — as one step: on a
   refusal the container is removed again (`Snapshot::remove_container`, the
   public tier's `drop_ctr`, 0.189.0), so the snapshot holds it exactly when it
   holds the rows and the refusal answers Retry; an id already held is
   `DmlErrorKind::Create(Exists)`, never appended to. A library function, not
   a deem statement (user's choice): the handler reads a target's shape (its
   DML trait, its key column) off a parameter's resolved type, and a container
   named inside a statement has none. Schema from the query's signature (a
   `container` emitted by the expansion) is a later row. Fixture
   `pass/deem_ctas` (control: the removal dropped — the refused statement's
   container stays, exit 15).
5. Second wave (Index as access path; composition — where Canon starts
   earning its keep) + the implementation-placement decision.
   **Index as an access path.** A table's column is named in a
   query by the EL builtin `cell(e.val, N)`, positional as Writ rows are; its
   type is the value it is compared with (an integer or a string), so a
   comparison is its only position (`!=` and any other use are refused by
   name). The
   planner reads `cell(x.c, N) == v` as column `c.cell` and routes it to the
   source's `op entry.val cell eq = <fn> exact;` (grammar: the word rides
   INDEX, the text `c.cell`), called `fn(handle, N, v)`. The decision between
   probe and scan is the LIBRARY's, at run time (`clustered_rows_cell_eq` /
   `heap_rows_cell_eq`, `stdlib/lcm/canon/rowtable.logos`): an index attached
   on N is probed and its identities sorted, so the rows still arrive in key
   order; without one, a key walk reads each cell. A null cell, a dead or an
   unknown column holds no value. Where the op cannot drop the filter (a join,
   another conjunct, a string literal) the comparison is the row's own
   `TableRow::cell_is`. A producer may take a value parameter its handle does
   not bind: the return type must resolve at the source's type, nothing more.
   Fixture `pass/memoria_row_cell_access` (probe and walk agree with a model
   read by key; the branch taken is observed); gate
   `logos_09_row_cell_access_path` (control: the planner match removed — the
   gate fails, the fixture passes on the filter).

   **A range over a cell, and a join side.** `<`, `<=`, `>`, `>=`
   over a cell, the cell on either side, route to `op entry.val cell
   ge|gt|le|lt` (`clustered_rows_cell_*`, `heap_rows_cell_*`): an attached
   index answers through `RowIndex::ix_from(v, up, strict)` (the unique index
   walks `(v, id)` keys from or up to `v`, the multi index its value runs),
   the identities sorted; without one the walk reads each cell by
   `CellVal::meets`. A null cell or a cell of another type meets no order; a
   residual comparison is the row's `cell_cmp` / `cell_cmp_str`. Two bounds
   narrow by one (F1) and filter by the other. `!=` stays refused: over a
   cell that holds none it has no answer a filter could keep. A join step's
   own conjuncts now pick its access path too (`plan_narrow_sides`), and a
   source the query reads twice is narrowed for no read — an access path is
   one per source, so a self-join's narrowing had answered for both sides
   (`scan_shared`, gate `logos_09_join_side_access_path`). Control for the
   range: the probe's `strict` forced off — the fixture fails (code 31).
   Left: composition; placement.

   **Composition: a part named by its declaration (detail,;
   pre-approved row, «одобряю ADR 0020»).** What exists: a
   container already owns parts — the labelled tree's label vector (ADR 0048
   R8, the root's PARTS slot), the queue's `str -> i64` log (`QueueLog`), the
   multimap's streams — but each is fixed by its kind, and no declaration
   names another. `container_decl_named(pkg::Name)` gives any container
   declared in the compile (ADR 0060 Q4), so a handler can read a part's
   declaration without a new compiler seam. One decision in the emitter is
   Canon's by §5 and is not yet: a `str -> i64` map is a persistent Z-set
   (`impl ZStore`) by the test `kstr && i64` in `emit_cow_map`.

   Rows, each a commit with its fixtures:
   - **C1: the Z-set capability.** Canon gives `z_store` to an `ordered_map`
     whose entry is exactly `(str, i64)`; the emitter writes `impl ZStore` by
     that verdict. Three premises, each a rule: kind `ordered_map`, a `str`
     key, an `i64` value and no other column. No fixture changes (the
     verdict replaces the test one for one).
   - **C2: the clause.** `part <role> <Name>;` in a container body (grammar:
     one alternative of `container_clause`). Sema records shape only — a
     role word and a container name, once per role; which roles exist, which
     kinds take them and what each asks of its part are Canon's verdicts. A
     bare `Name` is the declaring package's; `pkg::Name` (or `pkg.Name`)
     another's. The declaration document carries `parts: [ { role, path } ]`.
   - **C3: the verdict.** A role is data in Canon's vocabulary: `(role, owner
     kind, capability)` rows; today one, `(log, queue, z_store)`. Canon judges
     the part by its own facts, and a refusal is a derivation:
     `part_role` (no such role, or not for the owner's kind),
     `part_missing` ("`Store` cannot serve as `Events`'s `log`: it has no
     `z_store` because its value `w` is `u64`; a Z-set weight is `i64`") —
     one reason per failed premise.
   - **C4: the emission.** A queue with `part log Store;` is
     `QueueClass<Store, Row>`: its stored bytes are `Store`'s, the same
     container opens as either. Without the clause it stays
     `QueueClass<QueueLog, Row>`.
   - Fixtures, expectations by hand first: `pass/ctr_queue_part_log` (rows
     pushed through the queue read back through `Store` as `(row bytes,
     weight)`; `delta_since` as with `QueueLog`; equal `format_hash`); fail
     fixtures for a `u64` value, a vector part, a tuple key, an unknown role,
     `part log` on an `ordered_map`, an undeclared name, a duplicate role.
   - Not in this row: the labelled tree's labels as a named part (it needs a
     handle over a part family, not a type alias), a part's part (the closure
     is one level until a second role asks for more), an import alias as the
     part's name.
   - Budget: compiler about +60, stdlib about +170, tests about +150.
   - *As built.* C1–C4 as above, with three corrections. The
     part's name is one identifier (an imported one: below). A container's name is not a type
     in a type position: the queue names its log by the map's family,
     `QueueClass<CtrClass<StoreCfg>, Row>`, and code opens the map as
     `typeof(Store)`. And the `z_store` premises fix the log's format
     exactly — `(str, i64)`, the measure outside the document — so a named
     log's format is `QueueLog`'s (one factory hash): what the clause adds
     is the judgement and the name, not a second format. A generic part is
     refused (`it is generic; a part is one family`). Controls: the
     verdict withheld from the emitter — the queue fixture fails to compile
     (no `ZStore`); the part's premises skipped — the three `z_store` fail
     fixtures fail. Landed: compiler +36 −3, stdlib +182 −8 (C1 +69 −5), tests +153 (8
     fixtures).
   - *An imported part.* The part's name resolves in sema as
     `typeof(C)` and a deem class source do (`container_named_`: this
     package, then an import, visibility checked), to the `pkg::Name`
     `container_decl_named` reads; the handler judges that declaration and
     names the map's family by its `<Name>Cfg`. `part log ZLog;` over
     `use ctr_mod;` (`pass/ctr_queue_part_log_imported`); a `pub(crate)`
     container of another module is refused as `typeof` refuses it
     (`fail/ctr_part_private_fail`). Control: the resolution skipped — the
     imported fixture fails (`no container `test::ZLog``). A path written in
     the clause (`part log a::Store;`) is not taken: the grammar keeps one
     identifier, as every other container-naming site does.

pkd order of work, re-derived by §2: multi-column/columnar leaf first
(pushdown + Map), branch prefix-sums/rank second (§2.5), SSRLE later (a
single-column compression optimization, not a load-bearing capability).
