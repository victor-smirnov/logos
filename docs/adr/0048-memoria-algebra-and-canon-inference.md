# ADR 0048: Memoria as data-structure algebra, Canon as inference over it

Status: DRAFT. User confirmed the basis the same day («да, верна в этом приближении») and chose the first acceptance structures (OQ6). IMPLEMENTED through R25 (checked): every row R1–R25 is accepted and landed (R1–R4 … R25, each with an "as landed" section below). Open, each waiting for a use or recorded not to do: OQ42, OQ47 (DView half), OQ52, OQ55, OQ60 (`between` on the other ordered families); OQ48 falls under the float rule; `EQ_NLT` waits for a container that calls it. First committed as ADR 0047 (deem 39391d3e3, 205e23d7b); renumbered 0048 because main's 0047 is trait objects. It extends ADR 0020 §C (measures are monoids; find, rank, select, range and seek are one predicate descent) and does not restate it.

## Problem

User:

> Мемория — математика структур данных в Logos, упакованная в фреймворк языка. Если язык надо расширить для этого, расширяем.
> Canon — система метапрограммирования над базовым математическим фреймворком Мемории в Logos. Строит контейнеры по их декларативным описаниям.
> Deem — пользователь Мемории в Logos.

> Нам нужно определить нашу алгебру, которая бы позволяла выражать SOTA продвинутых структур данных. И научить Canon делать в этой алгебре нормальный вывод контейнеров по заданным свойствам. У Canon, соответственно, появляется LIR, MIR и HIR. […] Мы взяли Memoria/C++ за основу, но копировать её не надо. […] В Logos мы Меморию сделаем уже совсем по другому, пойдем _явным_ образом «от математики».

Today the algebra is implicit. Canon admits a hard-coded list of types and families:
- **Admission lists.** The by-value column list (`canon.logos` `mode_value`), the `str` VLE tag, `ty_is_unit`, the signed-key verdict read off the first letter of the type name, `sum_key`/`ord_u64_key`/`ord_row_key`: about ten places in Canon.
- **Outside Canon:** `KeyCodec`, `RowKey`, `IndexValue`/`IndexId`, `BatchMapEntry`, `DmlOwn`, `Datum`. Six traits answer the same question, "how does a type become container data", each for one consumer.
- **Measures:** `max` and `count` on BTSS, `sum` (gaps) on BTFL only; BTSS SUM keys are open (ADR 0027 S15).
- **Writ data:** the DView map is one byte family that holds one Writ type per map, fixed by its first insert. Writ has no order across tags, no order for arrays, maps and tuples, no arithmetic and no hash.

Each new family or key type is a new special case in the emitter. That does not scale to the structures User intends: succinct structures, combinations like BTSS/BTFL, and what the two reference books (data structures; succinct data structures) describe.

## Decision

### D1. Three layers

- **Memoria** is the mathematics of data structures, materialized as a Logos framework: forms, measures, predicates, encodings and their laws (D2–D4). The language grows when this needs it, as it grew for Writ and zones.
- **Canon** is metaprogramming over Memoria. It infers a container from a declaration of properties, through its own IR stack (D5).
- **Deem** uses Memoria. It computes over Memoria structures and reduces to the Datalog dialect. Tables and graphs come first, but it is not limited to them.

C++ Memoria is the starting point, not the specification. It is built on the same idea and shows it poorly. What C++ Memoria does today is an acceptance target for this framework, not its design.

### D2. Forms

A **form** is an abstract data type with its operations, independent of representation:
- **sequence**: positions 0..n, with insert, remove, access and split/concat by position;
- **interleaved sequences**: several sequences over one order, the BTFL shape;
- **ordered labelled tree**: navigation (first child, next sibling, parent) and labels, the Writ shape;
- later, **map** as an abstract type, and **graph**.

A container is a form plus measures (D3) plus an encoding (D4). A data object (D6) is also an instance of a form; a Writ document is an ordered labelled tree.

### D3. Algebra: measures and predicates

**Measure.** A map `μ: element → M` into a monoid `(M, ⊕, e)`. A node's summary is the `⊕` of its children's summaries, so `μ` extends to every subsequence as a homomorphism. Branches store summaries, and leaves store elements.

**Classes of `M`, by what they buy:**

| class | laws | buys | examples |
|---|---|---|---|
| monoid | associative, identity | summaries compose | any |
| commutative monoid | + commutative | order-free merge of summaries | count, sum, max |
| group | + inverse | `P(b) − P(a)` range summary; O(1) summary update on edit | sum, count |
| ordered monoid, non-negative elements | `x ⊕ y ≥ x` | monotone prefix ⇒ single-path search | count, sum of lengths |
| join-semilattice | idempotent, commutative | ordered search when elements are sorted | max (keys) |
| lattice under a partial order | join and meet | pruning search over several paths | bounding boxes, intervals |

**Products.** `M₁ × M₂` with componentwise `⊕` is a monoid. Combinations come from this:
- a map with positional access is `max × count`;
- a symbol sequence with rank/select is `count^σ`, with `μ(s) = e_s`;
- BTFL is a product over its streams.

**Element maps.** The usual `μ` are: key ↦ key (max), element ↦ 1 (count), element ↦ its length (sum, byte offsets), symbol ↦ unit vector (rank), value ↦ value (sum keys, stored as gaps).

**Predicates.** A search is a predicate over accumulated summaries.
- **Monotone** (false…false true…true along prefixes): one descent. `find`/`seek` (max ≥ k), `seek(pos)` (count > pos), `rank` (count at pos), `select` (count_s > k) and offsets are all instances.
- **Pruning** (a summary decides whether a subtree may contain matches): several paths. Range over an unsorted measure, interval stabbing and box intersection are instances.

**Laws are checked, not assumed.** Associativity and identity are checked by property tests in the oracle harness (ADR 0020 B). Monotonicity is checked per predicate kind. A structural invariant is a Deem query over node rels ("branch summary = ⊕ of children"), as `check` does today for max and counts.

### D4. Encodings and cost

An **encoding** is how elements and summaries lie in a node. One algebra admits several encodings, with different costs.
- **Element columns:**
  - fixed width (FSE) and variable width (VLE);
  - gaps against the previous element, which a group measure enables;
  - SSRLE runs;
  - succinct representations with in-block rank/select.
- **Summary columns:** one per measure component, or packed, as C++ Memoria's PkdFSE in-node sum index.
- **Node shape:** block-based CoW tree (persistent, snapshots), or flat in a zone.

A **cost model** prices each operation per encoding: per-step constant, bytes per element, update cost. Canon chooses an encoding by stated properties and cost (D5). Writ is the same kind of choice made by hand: an ordered labelled tree encoded as a list structure on self-relative offsets in a zone, O(1) per traversal step with a low constant. LOUDS or balanced parentheses would be smaller and pay rank/select per step.

### D5. Canon's IR stack and inference

- **HIR: properties.** The declaration states what is required, not how. Examples:
  - ordered by `k`, unique by `k`;
  - positional access;
  - rank/select over symbols of alphabet σ;
  - range by `(a, b)`;
  - persistent (snapshots);
  - expected sizes.

  The `container` item grows into this vocabulary. Today's `kind` and `measure` clauses are its first words.
- **MIR: algebraic plan.**
  - the form;
  - the measure product;
  - the element maps;
  - the set of searches with their predicates;
  - the laws to check.
- **LIR: physical plan.**
  - the encoding of every column;
  - node layouts and sizes;
  - leaf and branch kernels (the generated algebra kernels of today);
  - the split and merge policy.
- **Inference HIR → MIR → LIR.** Choose measures that answer the required searches, then encodings by cost. Every step is a rule set. The verdict engine Canon already runs (`canon.logos`, Datalog over container facts) is where these rules live.
- **Monomorphization.** Every container is monomorphized fully (ADR 0021 §3: one monomorphizer, factories as metaclasses).

### D6. Data objects in containers

A **data object** is what a container holds: a key, a value, or an element.

- **Algebra traits.** A type becomes container data by stating its algebra:
  - an order, which gives the `max` measure and ordered search;
  - addition with zero (and subtraction for the group class), which gives `sum`;
  - its own measure into any monoid, for a user structure.
- **Encoding traits.** How the type lies in a column: fixed width with its cell form, or variable width with its bytes, and an order-preserving form when the order must survive bytewise comparison.

  Today's six traits become instances of these two families, and the admission lists in Canon go.
- **Full monomorphization, except Writ data** (User: «Пока что делаем полную мономорфизацию за исключением Writ-данных. Там tag dispatch уже из коробки, поэтому стирание типов сделать легко. Остальные случаи проработаем позже.»). Erasure for non-Writ types is later.
- **Writ data is native.**
  - **As a key:** a total order across Writ tags gives `max`, compared on the zone representation without re-encoding to bytes.
  - **As a measure:** numeric tags give `sum`.
  - **As a value:** a zone lies in the leaf as VLE and is read without copy or parse.
  - **Mixed tags:** one container holds objects of different tags, with dispatch by tag (today's DView map holds one type).
  - **Deem** reads fields of Writ objects in place.
- **Writ is not a container** (User: «Writ физически не является контейнером Мемории. Но он может быть объектом данных в таком контейнере.»). Writ derives from the same framework (D2: an ordered labelled tree; D4: its chosen encoding) and was taken from Hermes in applied form. Its type system (tags, `DView`, order, arithmetic) is a layer over that form and is re-derived here, not copied from Hermes.

## Instances: the check that the frame covers what exists

| structure | form | measure | searches | encoding today |
|---|---|---|---|---|
| ordered map | sequence of (k, v) | max(k) [× count] | find, seek, rank | BTSS leaf, FSE/VLE columns |
| set | sequence of k | max(k) [× count] | find, rank | BTSS leaf, one column (6e10e860c) |
| vector | sequence | count | seek(pos) | btvec |
| multimap, unbounded map | interleaved sequences | product over streams; sum (gaps) | seek, seek_k | BTFL, SSRLE structure stream |
| searchable symbol sequence (first acceptance case) | symbol sequence | count^σ | rank, select, access | SSRLE leaves, per-symbol counts in branches |
| LOUDS tree (first acceptance case) | ordered tree | count^2 over its bit sequence | parent, first child, next sibling, child count — each by rank/select | a searchable symbol sequence over {0, 1} |
| interval / box index (later) | sequence | lattice of intervals or boxes | stabbing, intersection (pruning) | — |
| Writ document (data object) | ordered labelled tree | — | traversal O(1) | zone, self-relative offsets |

A structure that does not fit this table is a gap in the frame, to be fixed in the frame, not in the emitter.

## Consequences

- **Canon's admission lists retire.** Admission becomes "the type states the algebra and encoding the inferred plan needs".
- **A new family is a new rule set over the IR,** not a new emitter path. The emitter becomes LIR → Logos lowering.
- **Composite keys need no new mechanism.** Tuples get an order from their components (lexicographic) and an encoding from theirs. ADR 0027 S12's index moves onto the set when this lands.
- **ADR 0020 B's capability lattice stays.** Profiles are derived from MIR searches, as there.
- **Every existing fixture keeps passing.** Every existing family must be expressible in MIR before the emitter is switched to it.

## Open questions

- **OQ1. Products or separate declarations. RESOLVED ** (User: «согласен»): one PRODUCT monoid. Heterogeneous measures are the componentwise product (D3); `count^σ` and BTFL's streams are products. This closes ADR 0020's open question 1.
- **OQ2. Sum. RESOLVED ** (User: «согласен»): two INDEPENDENT traits, declared separately. `Group` (an inverse: gaps, range differences, O(1) summary updates) and `OrderedMonoid` (`x ≤ x ⊕ y`: single-path search). A count is both; a signed sum is a group only. The lattice side (max: idempotent and commutative; pruning over a partial order) is separate from the additive side, as D3's table has it.
- **OQ3. The total order across Writ tags.** Which order between tags; numbers across integer and float tags; strings; arrays and maps (lexicographic?); null. The float order and NaN fall under the standing rule for floats: recorded for User, not decided here.
- **OQ4. Pruning search.** In scope for the first rows, or after the single-path classes?
- **OQ5. HIR vocabulary.** Which properties are first-class words, and what a property that no rule can satisfy reports.
- **OQ6. Reference structures. RESOLVED ** (User: «на первом этапе нужно взять searchable symbol sequence и LOUDS»). The first acceptance cases are:
  - the searchable symbol sequence (`count^σ`, rank/select/access);
  - LOUDS, an ordered tree encoded as a bit sequence whose navigation is rank/select on it.

  Together they test the two halves of the frame: a new measure product inferred from properties, and one form (a tree) encoded over another (a searchable sequence), which is the composition D4 promises.
- **OQ7. Cost model.** Its form (symbolic per-operation costs, or measured constants per encoding), and whether it decides or only ranks candidates.

## Staging

Each row is a commit with gates. No row changes behaviour of an existing container.

| row | content |
|---|---|
| R0 | this text, agreed with User |
| R1 | algebra traits in `mem` (measure, order, additive classes, laws as property tests); existing measures (max, count, gap-sum) restated as instances; no emitter change. Detail below |
| R2 | MIR in Canon: a representation of form + measures + searches; every existing family expressed in it and checked against its current cfg document |
| R3 | LIR and the lowering of today's families through it; the old emitter paths go one family at a time, each with its fixtures |
| R4 | HIR vocabulary and inference rules for today's families (properties → today's plans) |
| R5 | Writ data objects: total order across tags, numeric sum, mixed-tag containers, in-place reads |
| R6 | first new instance by inference: the searchable symbol sequence (count^σ) |
| R6b | LOUDS: the ordered-tree form encoded over a searchable bit sequence; navigation as rank/select |
| R7 | composite keys through D6 traits; ADR 0027 S12's unique index onto the set |
| R8 | the labelled ordered tree (OQ23): a label per node in a second positional stream, a nested part of the container; trie navigation by label. Detail below |
| R9 | a Deem source over a sequence (OQ20): rows `(pos, sym, rk)`, position and symbol pushdowns, rank/select/count answered from the prefix sums (OQ34). Detail below |
| R10 | a Deem source over a tree (OQ25): rows `(parent, child)` plus the child's label, a scan in one pass over the bits, `parent ==` as two descents, child counts from the reporter. Detail below |
| R11 | a multiscale count tree as the planner's filter statistic (OQ41): exact count reporters as filtered sizes, an adaptive Z-order count tree over LOUDS with estimate/quantile, a container statistic rebuilt by `analyze()`, and the planner's use of it in join order. Detail below |
| R12 | the R11 statistic on an ordered map: `statistics (key[, val])` on the fixed-width map family, its estimate declared on `entry`, a key range or a value box priced in a join. Detail below |
| R13 | an exact key-range count on the ordered map (OQ49): `agg entry count` over the subtree counts the tree already keeps (`rank_of`), the wql reporter call typed by the order column. LANDED. Detail below |
| R14 | an exact key-range count on the multimap (OQ50): `agg entry count` over the BTFL ranks the family already uses for its range walks, and `order entry = key` declared. LANDED. Detail below |
| R15 | a keyless count reporter on a source with no `order` (OQ54): the reporter call is not offered and the count folds, instead of i64-typed bounds that do not compile against a non-i64 reporter. LANDED. Detail below |
| R16 | the R11 statistic on the multimap (OQ53): `statistics (key[, val])` on `kind multimap`, rebuilt from the pair walk, its estimate declared on `entry`; a value box priced in a join. Detail below |
| R17 | one meaning for the multimap's `size()` (OQ56): `size` counts keys on every surface, as C++ Memoria's `sizes()[0]`; the row count is `rows()`; the statistic is told which member counts its population. LANDED. Detail below |
| R18 | a tuple key's integer components as statistic columns (OQ46): `statistics (key.0, key.1)` on a tuple-keyed ordered map, its estimate declared on `entry(key.0, key.1)`, the planner reading `x.key.N` bounds. The parse of `c.N` in a column list is main's (compiler). LANDED. Detail below |
| R19 | the leading component of a tuple key as an access path (OQ57): `op entry.key.0 eq/ge/le` on a tuple-keyed ordered map, a range over the key's byte order; the planner narrows `x.key.0 <cmp> a` with it. The parse of `op <rel>.c.N` is main's (compiler). LANDED. Detail below |
| R20 | a compound prefix of a tuple key as an access path (OQ58): `op entry.(key.0, key.1) eq/ge/le` on a tuple-keyed ordered map, `key.0 == a && key.1 <cmp> b` as one range over the key's byte order. The pair's parse with components and with `ge`/`le` is main's. LANDED. Detail below |
| R21 | a two-ended range as an access path (OQ59): `op entry.key between`, `op entry.key.0 between` and `op entry.(key.0, key.1) between` on the ordered maps, `lo <= c <= hi` (and `key.0 == a && b1 <= key.1 <= b2`) as one range over the key order instead of one bound and a filter. The `between` comparison and its two-bound signature are main's (compiler). LANDED. Detail below |
| R22 | a user type as a key (OQ27): a struct or enum key with a `RowKey` impl, `#[derive_row_key]` writing one in field order (the order `#[derive_ord]` gives), admitted by asking metaprog (`has_trait_named`); any other named key refused with `key_order`. Detail below |
| R23 | a float key as data (OQ16/OQ48, User option A): `F64Data`/`F32Data` as keys and tuple components through `RowKey` by `f64_data_key`; bare `f64` stays refused; `DView` orders f64/f32 by the same key; float statistic columns. Detail after R22 |
| R24 | the sequence and the vector as Deem DML targets (OQ36): append in query order, delete as retain, update as set; the statement reads the snapshot before it. Detail after R23 |
| R25 | the tree as a Deem DML target (OQ39): a leaf under a parent, delete of a leaf, label update; parent ids from the snapshot before the statement. Detail after R24 |

## Recorded, not fixed

Recorded for User under the float rule; D6 (key order from the type's algebra) removes the mechanism behind both:
- `DView::compare` orders an f64 as the unsigned compare of its LE bytes (from the code), and a DView map stores an f64 key as raw LE bytes, which the tree compares bytewise. Both misorder negative floats.
- A bounded `Map<f64, V>` does not compile: `delta_since` needs `Hash`/`Eq` on the key (run). The emitter would otherwise write the key as `key as u64`, a saturating conversion, but that path is unreachable. The first-letter signed test the older text named was removed in R3a (eb094cfb1). See OQ16.

Status after R23:
- `DView::compare` orders f64/f32 by the data key since R23b (`writ_dview_compare_float`). The DView map's storage of an f64 key was not re-measured, so it stays recorded.
- Under option A a bare `f64` key stays refused, and `F64Data`/`F32Data` are the keys (R23a). The bounded `Map<f64, V>` path is therefore refused by design and is not a defect to fix.

## R1 detail

Module `logos.mem.algebra.measure` (`stdlib/mem/core/algebra/measure.logos`). LANDED (ABI 0.118.0). No consumer changes; the trees keep their own code until R2/R3 route them through it.

- **Traits.**
  - `Monoid: Clone`: `empty()` and `combine(&self, &Self)`.
  - Marker classes over it: `Commutative`, `Idempotent` (with `Commutative`, a join-semilattice).
  - `Group`: `inverse(&self)`, with `a ⊕ inverse(a) = e`.
  - `OrderedMonoid: Monoid + PartialOrd`: `x ≤ x ⊕ y`.
  - `Measure<E>`: `type M: Monoid` and `measure(&E) -> M`, the element map.
  - `Predicate<M>`: `holds(&self, &M) -> bool` over an accumulated prefix.
- **Instances.**
  - `Max<T: Ord>` over `Option<T>` (`None` is the bottom): BTSS's `max(key)` for any ordered `T`, idempotent, commutative and ordered.
  - `Count` (`u64`): the subtree counts of btvec and BTSS branches, ordered, a group under wrapping arithmetic.
  - `SumU64`: BTFL's gap sum, ordered and a group.
  - `SumI64`: a group, not ordered.
  - `Counts`: `count^σ` as a vector of counts with implicit zeros, which is what rank/select needs.
  - Pairs `(A, B)` take the classes both components have.
- **Laws as checks.** `law_associative`, `law_identity`, `law_commutative`, `law_idempotent`, `law_inverse`, `law_ordered` over samples. `is_monotone` checks a predicate over a sequence of summaries.
- **Reference search.** `prefix_search(ms, p)` is the first index whose prefix summary satisfies `p`. It is the oracle that the trees' descents are checked against from R2 on.
- **Fixture** `pass/mem_algebra_laws`:
  - every instance against every law it claims, on generated samples;
  - `prefix_search` with `Max ≥ k` over sorted keys against a hand-written lower bound;
  - `Count > pos` gives the position;
  - `Counts` rank/select against a naive scan of a symbol string.
  - Controls inside the fixture: subtraction is reported non-associative; a non-monotone predicate is reported by `is_monotone`. A checker that always says yes fails.
- **Budget, declared before the code.** About 220 library lines, a 180-line fixture, this section. No compiler change, no emitter change.
- **As landed.**
  - 243 library lines and a 205-line fixture. No compiler or emitter change.
  - A law a type does not claim is a type error, not a runtime NO: `law_idempotent(&Count)` is refused because `Count` does not implement `Idempotent`. So the runtime controls are subtraction (not associative, no identity), a signed sum that makes `prefix ≥ k` non-monotone, and odd-count parity.
  - The ABI bump to 0.118.0 is not this module's surface. Adding the module renames existing `Debug for Vec<T>` instances in `liblogos-mem.a`; with the module parked the ABI diff is zero. This is a mono defect (symbol ownership depends on the tier's other modules) and has been reported to main. Fixed on main 70d6b999c (ABI 0.119.0): a generic impl's methods attach to the struct template regardless of module order; gate logos_09_tier_order.
  - Grammar gap vs rustc: `<(A, B)>::empty()` does not parse. Code reaches a pair's identity through a generic parameter (`M::empty()` in the law checks) until main fixes the grammar. Fixed on main 70d6b999c: `<T>::m()` takes any type.

## R2 detail (accepted; LANDED)

Today a declaration passes through five stages: the declaration, a spec line (`spec.logos:ContainerSpec`, every field a raw string), the facts doc (`container_facts`), the verdicts doc (`canon_verdicts`), and the CFG doc (ADR 0021, `<Name>Cfg`, family identity `@hs`). The CFG is written by about 12 hard-coded `quote_item!` variants in `emit_cfg_doc`/`emit_cfg_doc_multimap`. No stage says what the container IS in the terms of D1–D4: form, measures with their algebra, searches with their predicate class, encodings. R2 adds that stage and changes no emission.

- **MIR is a Writ document**, relational like the facts doc, so R4's Datalog rules read and write it directly. Its sections, one row per item:
  - `container{name, form, family}`. `form` is `sequence | interleaved`; `ordered` is a property of a key column, not a form. `family` is today's name (vector, ordered_map, ordered_map/unbounded, multimap), kept only for the round trip.
  - `streams{idx, name}`: one stream for a BTSS family; BTFL's streams plus `structure{enc: ssrle, symbols}`.
  - `cols{stream, idx, name, ty, role: key|value, enc: fse|vle|none}`. `none` is the unit value of a set.
  - `measures{stream, mfn, arg, instance, commutative, idempotent, group, ordered}`. `instance` names the R1 type: `max` → `Max`, `count` → `Count`, `sum` over an unsigned key → `SumU64`, over a signed key → `SumI64`. The class flags are that type's traits, read from one table that sits beside the R1 instances.
  - `searches{stream, verb, measure, predicate: monotone|pruning, path: single|two}`. `find`/`lower_bound`/`seek` on `max` are monotone single-path. `rank`/`select` are on `count`; `select(sym, k)` on BTFL is on a stream's count. `range` is two descents.
  - `surface{dview, writ, codec, bound}`: today's flags, carried as-is until R5/R7 replace them.
- **Built from facts plus verdicts** (`canon/mir.logos:mir_of(facts, verdicts)`). Nothing reads MIR yet except the check below.
- **The check is the acceptance, and it runs on every container in every compile.**
  - `mir_cfg(mir)` re-derives the CFG doc from MIR alone.
  - `__container_item` compares its `@hs` with the CFG it emits the old way. A mismatch is an ICE naming the container and both documents ("unresolved ⇒ ICE": an MIR that cannot say what the old path says is a compiler bug, not a fallback).
  - The whole corpus (204 ordered_map, 27 vector, 14 multimap declarations, plus the generic instances) therefore checks R2 on every run, with no new population to maintain.
- **A fixture with hand-written expectations**, `pass/canon_mir_families`, prints the MIR of one container per family: vector, map, set, str map with dview, writ map, unbounded map with sum gaps, multimap. Its `.expected` is written from D1–D4 before the code (facts → expectations → rules). Fail twins: a measure with no instance, and a search on a measure whose class does not admit it (`select` on `max`) are refused with named diagnostics.
- **Out of scope.** `node`/`branch` are single nodes, not containers; they belong to LIR (R3). Library layers over families (zset, rowtable, rowindex, adapter) are not families.
- **Budget, declared before the code.** About 450 lines in `canon/mir.logos`, 30 lines of hook in `container_item.logos`, a 150-line fixture and two fail twins. No emitter change, no compiler change. If the round trip needs a compiler change, I stop and report.

Open questions:
- OQ7 RESOLVED (User): MIR is a Writ doc.
- OQ8 RESOLVED (User): the check runs in every compile.

As landed:
- **Where the check runs.** It runs in the factory, not at the declaration, and compares canonical text, not `@hs`. The declaration emits its CFG as a quoted item, and metaprog has no primitive to read a quoted item back. The factory is handed sema's canonical CFG document (`logos_wstatic_cfg`), and the cfg helpers already read it.
- **What the check compares.** `mir_check_cfg` folds the CFG's flags back into the declaration they stand for: `dview` becomes `DView` columns, `writ` becomes a `WritObjectData` value, `measure: "sum"` becomes `sum(key)`, and `bound` plus `codec` come back as `value unbounded` and the codec. That declaration then goes through facts, layouts and MIR. `mir_cfg_text`, which reads MIR only, must equal the printed canonical document. A mismatch is an ICE that prints both. The check runs once per generated family. The declaration path builds MIR as well, and reports its class errors there.
- **Control.** Mutating the `writ` flag in `mir_cfg_text` turns `memoria_ctr_writ_unbounded` into the ICE with both documents. Reverted.
- **Search class rule.** `seek` and `range` need an ordered measure; `rank` and `select` need an ordered group. `select(max(key))` is refused (`fail/container_select_on_max_fail`). Today's corpus declares only `seek(max(key))` (×21) and `select(count)` (×14).
- **Not reachable from source.** A measure with no instance is unreachable, because sema refuses an unknown measure first. It stays an MIR error row, and the fixture does not twin it.
- **Price.** Compile CPU time (user+sys), interleaved, minimum of 5 runs, with and without the two hooks: `memoria_ctr_writ_unbounded` 4.64/4.63 s, `memoria_row_index_deem` 22.07/22.79 s, `deem_dml_multimap` 5.09/5.05 s, `memoria_set` 8.13/8.20 s. That is within noise.
- **Size.** 589 lines in `canon/mir.logos` against a budget of 450; 121 lines in `container_item.logos` (MIR error reporting, the CFG printer and the check) against a budget of 30, because the factory-side reconstruction was not foreseen; a 46-line fixture (its expectations are 79 lines) and one fail twin. No compiler or emitter change.

## R3 detail (ACCEPTED, «согласен, начинай R3»; LANDED)

Today Canon decides little that is physical: the leaf split policy, CoW on/off, and tree assembly. Everything else is decided inside the emitters by comparing type names:
- value or key VLE: `str_eq(ty, "str")`;
- the unit-value slot count;
- key signedness: the first letter `i`;
- the fast-insert kernels;
- the alg-kernel schema string (`"fse8o,vle"` …), which is chosen in `emit_leaf_node`;
- the branch slots;
- the frame guard;
- BTFL key codes (VLE, SUM64 or FSE64 from the codec);
- the vector's cell conversion.

`container_shape` carries the shape of the stack, not the layout. `col_modes` is computed and read by nobody. The runtime has the right vocabulary already: `mem/bt/alg.logos:NodeSchema`/`StreamDescr {kind: FSE|VLE|SSRLE|CHILD, width, alphabet, ordered}` in slot order. Emitters never build one; `alg_kernel` receives it as a string and drops width and order.

- **LIR is a Writ document**, one row per physical item, lowered from MIR by rules (`canon/lir.logos:lir_of(mir, store_cfg)`):
  - `nodes{role: leaf|branch, header: cow|plain, bytes, split: fast|volume|volume_cols}`;
  - `slots{node, idx, col, kind: fse|vle|ssrle|child, width, ordered}`: the `NodeSchema` of that node, in slot order;
  - `access{node, key_cmp: u64|i64|bytes, insert: fse1|fse2|generic, frame_guard}`;
  - `family{assembly: tree|btfl, versioning: cow, streams, key_code, value_form: by_value|view}`.
  
  The rules replace the type-name tests:
  - FSE/VLE/none come from MIR `cols.enc`;
  - `key_cmp` comes from the key type's order class. R3 reads a signed/unsigned/bytes table beside the MIR encoding table; R5/R7 replace it with the type's algebra (D6);
  - the kernel spec string is printed from `slots`, not chosen.
- **Emitters read LIR and decide nothing.** One family per commit, smallest blast radius first:
  - R3a: `kind node`/`kind branch` and the bounded ordered_map leaf/branch (`emit_leaf_node`, `emit_branch_node`, the bt impls, `emit_cow_map`'s key access);
  - R3b: the vector (btvec);
  - R3c: the unbounded map (`emit_btfl_bytes_family`);
  - R3d: the multimap (`emit_btfl_family`).
  
  Each step deletes the type-name tests it replaces.
- **Acceptance: the emission is byte-identical.**
  - For a fixed set of about 40 container fixtures (the node/map/set/str-key/frame/vector/BTFL/meta lists in the survey), the `--dump-metaprog` output before and after each step must be identical. This is an A/B on the generated Logos source, the strongest statement that the emitters only changed where they read from.
  - The set and the runner are a script in `tests/logos/`. Its baseline is regenerated at each step from the previous commit, never edited by hand.
  - Plus the normal gates, and `canon_mir_families` extended with the LIR print of each family, expectations written from the rules first.
- **A runtime cross-check for the leaf schema.** A fixture reads the `NodeSchema` of a live leaf back (`btfl_leaf_schema` for BTFL, the btss twin for BTSS) and compares it with the LIR `slots` of its family. This is the one place where LIR meets the bytes.
- **Out of scope.** Geometry stays in `StoreCfg`; LIR records the value it read. The multimap's two-stream / u64 limits stay as they are; LIR states them, and lifting them is R6. Row/col layout stays physically inert, as today.
- **Budget, declared before the code.**
  - R3a: about 350 lines of `lir.logos`, the emitter edits net negative or near zero (they lose their tests), and the A/B script about 60 lines.
  - R3b–d: about 100 lines each.
  - No compiler change. If byte-identical emission needs a compiler change, I stop and report.

Open questions:
- OQ9 (resolved: yes): is byte-identical `--dump-metaprog` output the right acceptance for R3? It forbids incidental cleanups in the emitters during R3. Proposed: yes; cleanups wait for a later row with their own fixtures.
- OQ10 (resolved: yes): is the signed/unsigned/bytes order table in R3 acceptable as a stand-in until D6 traits (R5/R7)? Proposed: yes. It is the same knowledge the `i`-prefix test encodes today, in one table instead of scattered across the emitters.

### R3a as landed

- `logos.lcm.canon.lir` (`stdlib/lcm/canon/lir.logos`): `lir_of(mir, policy, cow, leaf_bytes, branch_bytes)`, the readers, `lir_kernel_spec` (the alg-kernel schema printed from `slots`) and `lir_print`. The `family` section is not built yet; R3a reads no family-level item. Canon's assembly and versioning verdicts are read as before.
- `mir_of` also describes a bare `kind node`/`kind branch`: family `node`/`branch`, columns only.
- Emitters switched: `emit_leaf_node`, `emit_branch_node`, `emit_bt_leaf_impl`, `emit_bt_branch_impl`, `emit_tree`, and the key access, value form, unit test, signedness and geometry of `emit_cow_map`. Deleted: about a dozen `str_eq(kty|vty, "str")` and `i`-prefix tests, the chosen schema string, `ty_is_unit`.
- Left in `emit_cow_map`: the `c8` tests (the key or value is exactly a 64-bit integer) and `kstr && vty == "i64"`. They are about the cell's value domain, a type property, so they wait for D6 (R5/R7). `cell_to_value_expr`'s `bool` read-back is also a type property and stays.
- Acceptance: `scripts/canon-emit-ab.sh` (a tool, not a ctest gate: it needs the previous commit's compiler) compiles every pass fixture that declares a container or a node or branch (138; 4 do not compile, alike on both sides) with the previous commit's compiler and with the new one. All 2587 `--dump-metaprog` documents are identical. The script drops the dump's `// ast index:` counter. For R3a, `AB_IGNORE='^use logos\.lcm\.canon\.lir;$'` also drops the dump header's new import line, because the header carries the metafn module's `use` list. Control: making the order table answer u64 for every key changes 27 documents (`btss_lower_bound_i64` → `_u64`); reverted.
- `pass/canon_lir_layouts` prints the LIR of four bounded maps, a node and a branch. Its expectations were written from the rules first and passed on the first run; a changed expectation fails.
- Gap recorded, not fixed (OQ9): a CoW leaf with a VLE key and an FSE value has no frame guard at `with_entry`. Today's emitter splices the guard only on the VLE-value path, and LIR states exactly that (`frame_guard = cow && value VLE`). The surface writers do refuse such an entry (`framed = vol || kstr`). The fix belongs to a later row with its own fixture.

### R3b as landed

- `lir_of` lowers a vector: a leaf with one value slot and no key slot (`cmp=none`), and a `(count, child)` branch. `emit_btvec_family` reads its geometry from LIR.
- The declaration hook refuses a vector whose LIR value slot is not FSE, because btvec stores one u64 cell per element: `fail/container_vector_vle_elem_fail` (`entry { elem: str }`). Before, that declaration failed inside the generated CFG constant: "`<type:str>`: 'str' is not a known type".
- Acceptance: `scripts/canon-emit-ab.sh` against R3a (eb094cfb1): all 2587 documents identical, with nothing ignored. Control: a vector leaf one byte larger in LIR changes 7 documents (`4097u32`); reverted.
- `pass/canon_lir_layouts` gains the vector line, written first.

### R3c as landed

- LIR gains the `family` row (`assembly`, `key_code`). `lir_of` lowers an unbounded map to a BTFL tree whose splits are btfl's own:
  - the key slot holds the codec's output: VLE bytes for OrdRow, an ordered u64 cell for OrdU64;
  - the value slot is VLE and spans leaves, so there is no frame guard;
  - the key code is `vle`, `sum64` (a `sum(key)` measure) or `fse64`.
- The factory builds the family's MIR once (`cfg_mir`). It checks that MIR against the CFG and passes it to `lir_of`. `emit_btfl_bytes_family` reads the key code, its bytes-or-u64 choice, the `shift` surface of a sum key, and its geometry from LIR. It no longer receives `sum` or compares the codec name.
- Acceptance: A/B against R3b (9399a418b), all 2587 documents identical, nothing ignored. Control: a key code that never says `sum64` makes `memoria_ctr_sum_keys` stop compiling, because its `shift` surface is no longer emitted. The A/B reports that as a status difference; reverted.
- `pass/canon_lir_layouts` gains three unbounded maps, written first. `lir_print` omits the slot and access fields of a node that has none (a BTFL branch).

### R3d as landed

- `lir_of` lowers a multimap to a BTFL tree: a data slot per column in stream order, then the SSRLE structure stream (`ssrle<N>`, slots gain `alphabet`). Only an FSE slot 0 keeps an order index. The key code is `fse64`, or `vle` for a VLE key. The unbounded map's leaf gains the same structure slot, which R3c had left out; its kernel schema is now `fse8o,vle,ssrle2` or `vle,vle,ssrle2`, as `btfl_leaf_schema` builds it.
- `emit_btfl_family` reads its geometry from LIR. Its v0 limits (two streams, one `u64` column each) stay as written, as the out-of-scope note says; they are surface limits, lifted in R6. `StoreCfg` is now read in one place in `container_item` (`store_leaf_bytes`/`store_branch_bytes`), and every family's geometry passes through LIR.
- Acceptance: A/B against 39c56dd20 (R3c plus main), all 2587 documents identical, nothing ignored. Control: a multimap leaf one byte larger in LIR changes 4 documents (`4097u32`); reverted.
- `pass/canon_lir_layouts` gains the multimap, written first.

### R3 runtime schema check as landed

- `mem.bt.alg::node_schema_spec` spells a `NodeSchema` the way LIR prints its kernel schema. `mem.bt.btfl::btfl_leaf_spec::<N>(node)` reads a live BTFL leaf's schema in that spelling. Both are additive (ABI preserving).
- `pass/canon_lir_runtime_schema` covers four BTFL shapes: an OrdU64 map, a sum-keyed map, an OrdRow map and the u64 multimap. For each, it builds the LIR, creates the tree the way the generated family does (key code from LIR), inserts a key, and prints the LIR schema beside the live leaf's. All four agree. The expectations were written from `btfl_leaf_schema` before the run; a changed expectation fails.
- BTSS (the bounded map and `kind node`) has no schema read-back: its leaf is formatted by the alg kernels generated from `lir_kernel_spec` itself, so the two cannot disagree. Adding a BTSS reader would test the kernel generator, not LIR.

## R4 detail (DONE; accepted «согласен, начинай R4»: OQ11 and OQ12 as proposed)

Today MIR is built by hand: `mir_of` reads the spec line and decides the family, the form, the implicit count, the searches and the column encodings in Logos code. Canon's Datalog rules (`canon.logos`) decide only the split policy, the shape plan and the stream layouts. Two more copies of one decision sit beside them: the fixed-primitive list in `canon.logos:mode_value`, `mir.logos:fixed_width` and LIR's order table. R4 moves the MIR decisions into rules over properties. Each decision then has one copy, and it is a rule.

- **HIR is the facts document plus a `props` section**, one row per property: `{ctr, prop, stream, arg}`. The first words are the ones today's declarations already imply:
  - `ordered_by(col)`, `unique_by(col)`: an ordered map's key;
  - `positional`: a vector;
  - `persistent`: every store-backed family (snapshots);
  - `streams(n)` and `many_per_key(stream)`: a multimap;
  - `value_spans(col)`: `value unbounded`;
  - `search(verb, measure)`: a declared op;
  - `fixed_width(col)`, `variable_width(col)`: from the column type, the one copy of the primitive list.
- **The desugaring of today's clauses is a table, not rules.** `kind`, `measure`, `ops` and `value unbounded` lower to HIR words in `container_facts`:
  - `kind ordered_map` gives `ordered_by(key)`, `unique_by(key)` and `persistent`;
  - `kind vector` gives `positional` and `persistent`;
  - `kind multimap` gives `streams(n)`, `ordered_by(<first stream key>)` and `many_per_key`;
  - a declared measure stays a fact: the rules may add measures, never drop one.
- **Rules derive MIR rows from HIR** (a `CanonHir` mapping beside `CanonFacts`, which is at the 8-rel cap):
  - form: `positional` or `ordered_by` with `unique_by` and no `value_spans` gives a sequence; `value_spans` or `many_per_key` gives interleaved;
  - measures: `ordered_by(k)` needs a seek measure on `k`, the declared one (`max` or `sum`) or else `max(k)`; `positional`, and an ordered map whose plan is a sequence, need `count` (today's implicit count);
  - searches: `ordered_by(k)` gives `seek` and `range` on k's measure, `positional` gives `seek`/`range(count)`, a `count` measure on an ordered sequence gives `rank`; a declared `search` is kept. R2's class rule stays as the check;
  - encodings: `fixed_width` or a type parameter gives FSE; unit gives none; otherwise VLE, and a `value_spans` column is VLE.
- **`mir_of` becomes assembly.** It runs the rules and copies their rows into the MIR document. Its hand decisions are deleted, and `fixed_width`'s two other copies read the HIR word.
- **Acceptance.** First a check commit: in the decl hook and the factory, rule-derived MIR printed with `mir_print` must equal hand-built MIR on every compile. A mismatch is an ICE, as in R2. Then the hand code goes. Byte-identical emission is checked with `scripts/canon-emit-ab.sh`. `canon_mir_families` keeps its text. A new `canon_hir_rules` fixture prints HIR words and derived rows, with expectations written from the rules first.
- **An unsatisfiable property** (OQ5) is an error row at the declaration: `hir_unsatisfied: <prop>(<arg>): no rule derives a plan`, plus the words that were derivable. Today no declaration can state one, because every word comes from the desugaring table. The report becomes reachable when properties get surface syntax (OQ11).
- **Out of scope:** new families, new measures, cost (OQ7), and surface syntax for properties.
- **Budget, declared before the code:** about 250 lines of rules and desugaring, `mir_of` shrinking by about 150 lines, the check commit about 40 lines. No compiler change; if the 8-rel cap or the rule engine needs one, I stop and report.
- **As landed, R4a (the check step).**
  - Desugaring: `spec.logos:hir_desugar`, called at the end of `container_facts`. Words in use: `positional`, `ordered_by`, `unique_by`, `many_per_key`, `value_spans`, `fixed_width`, `variable_width`, `unit`. `persistent`, `streams(n)` and `search(verb, measure)` are not emitted: no rule reads them (a multimap's declared ops are read from the `ops` section directly). `ty_fixed_width` in spec.logos is the primitive list the HIR words use; R4b makes the other copies read it.
  - Rules: `logos.lcm.canon.hir`, two mappings (`CanonHir` 6 rels, `CanonHirOps` 3) and 13 deems. `hir_derive(facts) -> Result<Writ, String>` returns `forms`, `implicit`, `searches` and `encs`. A rule that fails to run is an Err, raised as an ICE naming it, never "no decision".
  - Conflicts (OQ12): a decision is a set. Two rules giving one column the same encoding make one row (an unbounded value is both `variable_width` and `value_spans`); two different encodings, or both forms, are an Err `hir_conflict: …` and the declaration is refused. Today's kinds produce none. `canon_hir_rules` builds two conflicting HIR documents by hand.
  - Check: `container_item.logos:mir_checked` builds MIR both ways (`mir_of`, `mir_of_hir`) at every MIR site (decl hook, factory CFG, node, branch, vector, map, multimap) and compares `mir_print`; a mismatch is an ICE printing both. Found on the way: `mir_cfg_text` read a second column for a bare node or branch (a one-column branch panicked once MIR was printed); a node or branch now has no CFG text. The hand path's map searches named the literal `key` instead of the key column.
  - Acceptance: `canon_hir_rules` expectations written from the table above before the run; the one mismatch was the duplicate `vle` row, fixed as above. `canon-emit-ab.sh`: 138 fixtures, 2587 documents byte-identical (ignored line: the dump header's `use logos.lcm.canon.hir;`).
  - Control: a rule that never gives a vector its implicit count stops the build at the first vector declaration (`conuco/memoria/src/ctr/vec.logos`, `tests/logos/ctr_mod`) with the R4 ICE; reverted.
  - Price: callgrind on `memoria_gen_map` (a node and a branch), 11.38 G → 11.72 G instructions (+3.0%), against a compiler from before R3c. Part of it is building MIR twice, which R4b removes. Wall time at load 34 was within noise.
  - ABI: 197 records ADDED (the `hir` module and its deems), abi-analyze ABI-PRESERVING; no version change.
  - Price, re-measured with main: the +6.2% was not the rules. 674M of the 684M Ir went to `Jit::lookup`, where LLVM's StaticLibraryDefinitionGenerator re-hashed whole archive members for each requested symbol. Fixed separately (fb2876c41, an address-keyed ArchiveGenerator: −1.5% / −2.0% on every compile). R4a then cost +0.14%.
- **As landed, R4b (the hand path deleted).**
  - `mir_of` derives HIR and assembles MIR from the rules' decisions; `mir_build`'s hand form, implicit count, searches and encodings, `mir_of_hir`, mir.logos's `fixed_width`/`col_enc` and the R4a comparison are gone.
  - Conflicts are rows, not Errs: `hir_derive` returns an `errors` section ({code: hir_conflict, detail}), copied into MIR's errors and reported at the declaration like R2's. A rule that fails to run is still an Err; `mir_of` turns it into a `container item: ICE — …` row, which the decl hook reports and every other MIR site (`container_item:mir_built`) raises.
  - One primitive list: Canon's `mode_value` reads the HIR word `fixed_width` from `props` instead of its own list. Facts built by hand (`canon_split_policy`, `canon_verdicts_basic`) add their width words with `spec.logos:hir_width_props`, the same table `hir_desugar` uses. LIR's order table stays (OQ10, until D6).
  - `mir_cfg_text` tested an unbounded map's `sum` on a column literally named `key`; it now uses the key column's name.
  - Acceptance: `canon-emit-ab.sh`, every document byte-identical; the one difference is `canon_split_policy`, whose source now calls `hir_width_props` (absent from the base stdlib). Control: a rule that never yields `seek`/`range(max(k))` fails `canon_mir_families` and `canon_hir_rules` and nothing else. No emitter reads MIR searches yet, so those two texts are their only guard until R6 uses them; reverted.
  - Price (callgrind Ir, against the same tree without R4a and with the new JIT generator): memoria_gen_map 10.887G → 10.900G (+0.12%); wql_incr_eligibility_matrix --emit-mlir 40.714G → 40.715G. The emitted object is byte-identical.

Open questions:
- OQ11 (resolved: as proposed): surface syntax for properties. R4 keeps HIR internal: today's clauses desugar into it. R6's searchable symbol sequence needs a word no `kind` implies, such as `rank_select(sym, σ)`. Proposed: R4 adds no syntax; R6 proposes `property <word>(<args>);` inside `container`, with its first use.
- OQ12 (resolved: as proposed): should HIR words be checked against each other (for example, `unique_by(k)` together with `many_per_key`)? Proposed: yes, as `hir_conflict` error rows. R4 adds only the conflicts today's kinds can produce, which is none, plus a fixture that builds a conflicting HIR document by hand.

## R5 detail (ACCEPTED: OQ13–OQ16 answered as proposed; LANDED, R5a–R5e)

What exists (read from the code, deem 0573155ca):
- **Tags** (`lang/writ/anyval.logos`): inline i56, bool, i8..u24; objects i64, u64, f32, f64, decimal, string, array, map (a hash map with string keys), tinymap, row, typed value, parameter. Null is the zero word.
- **Order:** `DView::compare` (`htag_cmp`) assumes both sides share a tag. i64 is signed; strings are bytewise; every other tag is the unsigned compare of up to 8 LE bytes. That is wrong for floats and decimals and meaningless for arrays and maps. `WAny` has equality and hash, but no order.
- **DView map:** both K and V are `DView`, with one tag pair per map. The first insert records the pair in user metadata (`dvmap.logos:DvTags`); a different pair is `KeyType`/`ValueType`. Keys are stored as order-encoded bytes (big-endian, i64 sign flip) for i64/u64/bool, and raw bytes otherwise. The tree compares bytes (LIR `key_cmp bytes`). Values are VLE and are read in place as a `DView` into the leaf.
- **Mixed tags already exist as values:** a `WritObjectData` value is a VLE cell holding tag + run (`writcell.logos`), but `get_obj` copies (`wod_from_raw`). Table rows go `TableRow::row` → `get_obj` → `RowBuf`, which also copies. `RowRef` (borrowed) has no container producer.
- **Arithmetic:** only `decimal.logos:hdec_add`; no sum over Writ values anywhere.

Proposed steps, each with its own fixtures and an A/B of the emission it does not mean to change:
- **R5a: the Writ order**, an R1 `Order` instance over `DView`. It is total and agrees with `writ_equal`:
  - tags ranked: null < bool < number < string < array (lexicographic by element);
  - numbers compared by value across i8..i64, u8..u64, f32, f64 and decimal. Ties between different tags break by tag, so 1 and 1.0 are ordered but not equal, as `writ_equal` has it. Floats follow the FP-as-data rule (all NaNs equal and last, −0.0 == +0.0);
  - map, tinymap, row, typed value and parameter are not keys: no order, refused at insert (OQ15).
  - Fixtures: order laws as property tests (R1 harness) over mixed tags, plus the negative-float and NaN rows.
- **R5b: the key under that order.** LIR gains `key_cmp writ`: the leaf compares keys as `DView`s in place, with no re-encoding (D6, "compared on the zone representation"). `dv_key_bytes` goes. The alternative is an order-preserving byte encoding, which keeps `key_cmp bytes` (OQ13).
- **R5c: mixed-tag DView maps.** Once the order is total, the per-map tag pair and `KeyType`/`ValueType` go. A map holds any orderable key and any value. This is a behaviour change: today's `KeyType` refusals become admissions.
- **R5d: numeric sum.** An R1 `Additive` instance over numeric Writ tags, which gives the `sum` measure on a DView column (OQ14 for the result type).
- **R5e: in-place reads.** `get_obj` and the table row path return a borrowed view (`RowRef`/`DView`) into the leaf instead of a copy, bounded by the leaf frame guard. Deem reads row fields through it.

Budget, declared before the code: R5a about 250 lines plus tests; R5b about 150 in LIR and the DView emitter; R5c deletes about 80; R5d about 120; R5e about 200 and touches Deem's row source. R5a–c land first, R5d and R5e after. No compiler change; if one is needed I stop and report.

Open questions:
- OQ13 (resolved: in place, `key_cmp writ`): key order on the leaf: compare `DView`s in place (`key_cmp writ`, proposed, as D6 says), or an order-preserving byte encoding (memcomparable) so the tree keeps byte compares? In-place compare dispatches on the tag per comparison; the byte form costs an encode per insert and a decode per read.
- OQ14 (resolved: as proposed): the type of a sum over Writ numbers. Proposed: all integers give i64 with checked overflow (an error row, not wrap); any float gives f64 in canonical order (the Deem f64 rule); any decimal gives decimal; integers mixed with decimals give decimal; floats mixed with decimals are refused.
- OQ15 (resolved: arrays yes, maps refused): are arrays keys (proposed: yes, lexicographic), and are maps refused as keys (proposed: yes, a hash map has no cheap order; a key that needs one uses a row or array)?
- OQ16 (resolved: a clear refusal at the declaration now; admission through `F64Data` is a later step) (float rule): a bounded `Map<f64, V>` does not compile today. `delta_since` needs `Hash`/`Eq` on the key (run on 0573155ca), so the emitter's saturating `key as u64` is unreachable. Should an f64 key be admitted through `F64Data` (data semantics), or keep failing with a clear refusal at the declaration?
- **As landed, R5a (scalars).** `logos.mem.writ.order` (`stdlib/mem/core/writ/order.logos`): `writ_order(&DView, &DView)` and `WritKey { v: DView }` with `Ord`, the key of `Max<WritKey>`. It lives in `mem`, beside `writ_equal`/`writ_hash`, because the exact numeric compare allocates.
  - Numbers compare exactly across classes. A finite number is ±N/D with D = 1, 10^s or 2^k, and two of them compare as N1·D2 against N2·D1 over u64 limbs (only multiplications by powers of ten and shifts, no general big-integer product). Same-scale pairs take the direct path. Equal values break int < decimal < float.
  - Floats are data: −0.0 == +0.0, NaNs equal and after all other numbers, ±inf at the ends. This is where the order departs from `writ_equal`, which follows IEEE for NaN.
  - Its first consumer is the DView map (R5b).
  - `pass/writ_order_laws`: 31 values of mixed tags. Antisymmetry, transitivity and equality-as-tie are checked over every pair and triple, then the values are printed sorted. Expectations were written from the rules first and passed on the first run. Control: −0.0 given sign −1 fails it; reverted. ABI ADDED 18. Pins: registry 12903/8343, corpus 5202/nonglob 4898.
- **As landed, R5a (arrays).** Arrays compare lexicographically by element under the same order, with a proper prefix first. The view points at the `WArray<WAny>` object, either live or in a tagless run, and elements are read in place: a `*zoned` read yields absolute refs, and inner objects keep their tags. An inline integer element goes straight to the exact compare; a boxed number is viewed in place; strings compare bytewise; nested arrays recurse. If the first difference is a map or another unordered object, the order panics (OQ15: maps are never keys), because ordering a map by its slot-order bytes would make equal maps unequal.
  - `pass/writ_order_laws` gains 12 arrays: empty, null, bool, an inline u8 that ties an inline i56, a boxed i64, a float that follows the equal integer, prefixes and nesting. The laws hold over all 43 values. The expected order was written first; the one mismatch was the tie line, whose order the stable sort takes from the input. Control: making a longer array sort first fails it; reverted.
  - `pass/writ_order_map_in_array_panics`: arrays that differ before a map order without touching it; arrays that reach the map panic with the OQ15 message.
  - ABI unchanged (all helpers are private). Pins: registry 12907/8347, corpus 5205/nonglob 4901.
- **As landed, R5b + R5c (one commit).** A DView map's keys order under the Writ order, and the map holds keys and values of mixed types.
  - Cells. A key or value is stored as tag (8 bytes), meta (8) and its object bytes (`dvmap.logos`: `dv_cell_bytes`, `dv_cell_view`). `dv_key_bytes` (the order-preserving prefix), `DvTags` with its user-metadata record, and the `KeyType`/`ValueType` refusals of the DView surface are gone. A key equal under the order to a stored one (i64 1 and u64 1, −0.0 and +0.0, f32 2.5 and f64 2.5) is the same key: the insert replaces the value and keeps the stored key. An array key is a Writ run, compared in place.
  - LIR. `key_cmp_of` gives `writ` for a DView key. The factory now tells the family its key is `DView` (it used to say `str`, which hid the key type from MIR and LIR). The emitters read `writ` and emit leaf `lower_bound`/`key_eq_at`/`key_le_at`, branch `find_child` and the handle's `check` over `dv_lower_bound`/`dv_key_cmp`. Each goes in its own quote blob, so only a DView family imports dvmap (ADR 0046).
  - The leaf owns the key order. The generic B-tree ops compared keys with `K`'s `Ord` (`lf.key_at(p) == key`, `key <= lf.key_at(last)`), which for `&str` is bytewise. `BtLeaf` gains `key_eq_at` and `key_le_at`, and the six sites call them. The only `BtLeaf` impl is generated, and it delegates to the node. This changes the `BtLeaf` vtable: an ABI break, 0.121.0.
  - The checker takes the order. `check.logos` threads a `KeyOrd { signed, bytes }` in place of `signed`, with `check_tree_counted_by` and `MemorySnapshot::check_ctr_report_by` added; a DView family checks under `dv_key_ord()`. Without this, `check(Full)` on a Writ-ordered tree reports false key-order violations.
  - A DView family no longer emits the `str` Deem source: `OrderedBy<&str>` would state a false order. A DView map's removal goes through the Writ search (`dv_find`, then `remove_range`); `btss_remove_bytes` searches bytewise.
  - Tests. `pass/memoria_dview_map` turns its two refusals into admissions. `pass/memoria_dview_map_writ_order` (new) does 16 inserts over null, bool, integers, floats, a decimal, strings and two arrays, four of them ties; it covers point reads across types, removal by an equal key of another type, `check(Full)`, commit and reopen. The expected order was written first and passed on the first run. Controls, both reverted: comparing cells bytewise fails it (ties stay apart, len 16); checking with the bytes order fails `check(Full)`.
  - Budget: declared ≤ 260 changed stdlib lines; landed about +260 / −200, over R5b's 150 because the leaf-owned order and the checker were not in the estimate. Pins: registry 12910/8350, corpus 5210/nonglob 4906.
- **As landed, OQ16 (the float key refusal).** A seek column (one a `max` or `sum` measure orders the tree by) whose type holds f32 or f64 is refused at the declaration. Code `float_key`; the reason says a float has no total order (as in Rust, f32/f64 are not `Ord`, nor a tuple or array holding one) and names the ways out: integer or decimal keys, or a `DView` key under the Writ order.
  - The property, not the spelling. `spec.logos:hir_width_props` adds the HIR word `float_bearing(col)` when the column's type names f32 or f64 as a whole word (`ty_has_float`). Canon's verdict rule `canon_float_key` joins it with the seek measures. A struct key with a float field is outside this check: it reaches a tree only through a user `Ord` impl, as in Rust.
  - Before: a bare f64 key failed later, in `delta_since` (Hash/Eq on the key). A key `(i64, f64)` or `[f64; 2]` was accepted without a word (run on 5e0de4eaf).
  - `fail/container_value_key_type_fail` tested the unbounded codec's refusal with an f64 key, which the verdict now refuses first. It keys by `char` (ordered, no codec) and keeps testing the codec.
  - New: `fail/canon_float_key_fail` (f64) and `fail/canon_float_tuple_key_fail` (`(i64, f64)`). Control: `ty_has_float` returning false fails both; reverted. Pins: registry 12918/8358; the corpus (pass fixtures) is unchanged.
- **As landed, R5d.** `logos.mem.writ.sum` (`stdlib/mem/core/writ/sum.logos`): `WritSum`, a `Monoid + Commutative` over Writ numbers, and `WritSumOf: Measure<DView>`, the element map. The result type is OQ14's: integers give an integer read back as i64, decimals (integers enter at scale 0) give a decimal, floats give canonical f64 (−0.0 is +0.0, one NaN), a float with a decimal is `WS_MIXED`. Null is the identity; a non-number is `WS_NOTNUM`; errors absorb, and of two errors the larger code wins, so combine stays commutative.
  - The checked overflow sits at the read, not at each step. Integers and decimal coefficients accumulate in i128 bounded by 10^37, which integer sums of fewer than 2^64 elements never reach, so the integer sum is exact and associative; `as_i64` refuses a sum outside i64. A per-step i64 check is not associative (MAX + MIN + 2^63+5 overflows or not by grouping), which the control shows. Decimal alignment past the bound is a sticky overflow.
  - A float sum is associative only up to rounding (MAX + MIN + 0.5 differs by grouping), as in Deem's f64 rule; the law sample for floats uses small dyadic values.
  - `pass/writ_sum_laws`: 18 sums printed, then identity, commutativity and associativity over every pair and triple of two samples (10 exact measures with i64 MAX, MIN and u64 2^63+5; 9 float measures). Expectations were written from OQ14 first and passed on the first run. Controls: a per-step i64 check fails 46 associativity triples and line `c`; dropping the −0.0 canonicalisation fails line `j`; reverted.
  - Scope: the instance and the element map. Canon's `measure: sum` is the SUM-key prefix descent (ADR 0027 S14) over typed keys; a tree measured over a DView value column is not wired here.
- **As landed, R5e.** A table row is read in the leaf, without a copy, where the map keeps it in one leaf.
  - `WritMap::wm_cell(key) -> CellAt<'a>` (`Absent`, `At(&'a [u8])`, `Spans`). A bounded map's cell is one VLE value in one leaf, and its `get_or` already hands back that slice, so it answers `At`. A `value unbounded` map answers `Spans`, because its value may cross leaves.
  - `writcell::row_ref_of_cell` views the cell's run as a `RowRef` (`row::row_ref_at`). The run is position-independent and its 8-byte tag sits where an assembled run's root has its tag slot, so the row's accessors read it unchanged.
  - `rowtable::RowRead<'a>` is `Ref(RowRef<'a>)` or `Buf(RowBuf)`, with the row accessors and `in_place()`. `ClusteredTable::get_ref`, `HeapTable::get_ref` and `TableRow::read` return it. The owned `get`/`row` stay.
  - There is no separate leaf frame guard: the borrow is the guard. `RowRead` borrows the table and every write takes `&mut`, so a write while a read lives is refused (E0502). `fail/row_read_across_write_fail` shows the refusal.
  - `pass/memoria_row_read_in_place` compares each in-place read with the owned read: 40 rows of a bounded clustered table plus a miss and a scan, 10 rows of an unbounded one (one of them 9000 bytes), and 5 rows of a heap table over a bounded map. The expectations were written first and matched on the first run that compiled (the first draft built the heap table over an i64-keyed map, which a heap table cannot take). Control: viewing the row at the cell start instead of after its tag gives 0 of 40 equal; reverted.
  - Scope: a Deem query over a table still yields `TableRow`, and the caller reads fields through `read()` or `row()`. Field access inside the query (`e.val.qty`) is a Deem feature, not part of this row.

## R6 detail (ACCEPTED, «согласен, начинай R6»: OQ17–OQ20 as proposed)

What exists (read from the code, deem e60d0cb54):
- **Leaf:** `PkdSsrle` (`mem/bt/pkd/ssrle.logos`, `sseq.logos`), the packed SSRLE sequence at 1..8 bits per symbol: `access`, `rank_eq`/`rank_op`, `select_fw_eq`/`select_fw_op`, `plan_insert`/`plan_remove`. It is the C++ `ssrle` port.
- **Tree:** BTFL (`mem/bt/btfl.logos`) keeps an SSRLE structure stream with per-symbol counts `CNT<sym>` in branches. `btfl_count`, `btfl_select` (the C++ select shuttle) and `btfl_access` exist. They exist only as `multimap`'s structure stream, where the alphabet is the stream count N, and every symbol owns a data stream.
- **Algebra:** R1 `Counts` is `count^σ`, and its rank/select are checked against a naive scan.
- **C++ floor:** `SequenceApi` (`containers-api/.../sequence_api.hpp`) has `size`, `seek_entry`, `rank(pos, sym, op)`, `rank(start, end, sym, op)`, `select(sym, rank, op)` forward and backward, `insert(at, runs)`, `append`/`prepend`, `remove(from, to)`/`remove_from`/`remove_up_to`, and `read(start, len)` as runs. `SeqOpType` is EQ, NEQ, LT, LE, GT, GE.
- **Missing:** a standalone sequence family, its HIR words, and the rule that derives it.

Proposed rows, each a commit with its fixtures:
- **R6.1: HIR and the rule.** The declaration `container S { kind sequence; entry { sym: u8 } alphabet 4; }` gives the HIR words `form(sequence)`, `alphabet(sym, σ)` and `op(rank|select|access)`. One rule derives measure `count^σ` (the `Counts` instance), leaf encoding `ssrle<bps>` with bps = ⌈log2 σ⌉, and branch `CNT^σ`. MIR and LIR rows print as for R2/R3. The refusals are a missing alphabet, σ < 2 or σ > 256, and a `val` column; each has a code and a fail fixture.
- **R6.2: the family.** A new LIR layout `ssrle_seq`: the leaf is one `PkdSsrle`, and the branch is the BTFL branch shape with σ counts and no key stream. The descent reuses BTFL's select/rank/access walk, generalised from "alphabet = stream count" to "alphabet = σ, no data streams". BTFL then becomes the case σ = N with data streams attached. The multimap fixtures must stay byte-identical, checked by an A/B of its emission.
- **R6.3: the surface (C++ parity).** `size`, `access(pos)`, `rank(pos, sym, op)`, `rank_range(start, end, sym, op)`, `select_fw`/`select_bw(sym, rank, op)`, `insert(at, runs)`, `append`, `remove(from, to)`, `read(start, len) -> runs`, `check`. `revert_updates`/snapshots behave as for other families.
- **Fixtures.** The first is a differential against a naive `Vec<u8>`: random inserts, removes, ranks and selects for σ ∈ {2, 4, 256}, across leaf splits and merges, under every op type. Then a `check` that the branch sums are the leaves' `Counts`, and the R6.1 refusals. As with R5, the expectations are written first.

R6.1 as landed:
- **Compiler (User, option 1, «вариант 1, делай на deem»).** The grammar has `IDENT INTEGER ;` as a container clause (the number under `INDEX`). Sema records `alphabet N` as written and appends `|alphabet=N` to the spec line only when declared, so every other spec line is byte-identical. Sema no longer judges which kinds and measures exist or a measure's arity; it records shape only, as it already did for `ops` and `value`. Canon's `cv_vocab` gives those verdicts: `unknown_kind`, `unknown_measure`, `measure_arity`. Three fail fixtures changed their text to Canon's, and one (`container_item_count_arg_fail`) now imports the handler.
- **HIR.** `kind sequence` desugars to `positional` and `alphabet(sym, σ)`; σ rides the props row. The rule: `counts(c)` is implicit and the plain count is not; the searches are `seek`, `rank` and `select` over `counts(c)`, where seek-by-position replaces positional's count searches; the symbol column encodes as `ssrle`, and `fse` excludes it. `access` is the seek; no `op(...)` words were needed.
- **MIR/LIR.** The family is `sequence`, the column role is `symbol`, the measure instance is `Counts`, and the CFG is `{"kind":"sequence","alphabet":"σ"}`. LIR assembles as `ssrle_seq` with no key. The leaf is one SSRLE slot over σ, kernel `ssrle<σ>` (the kernel spelling carries σ; bps = ⌈log2 σ⌉ is derived by `ssrle_bps_for_alphabet`). The branch is `cnt<σ>` and `child`. Both split as BTFL.
- **Refusals,** each a code and a fail fixture: `sequence_no_alphabet`; `alphabet_range` (σ < 2, σ > 256, or not a plain decimal; fixtures for 1 and 257); `sequence_value_column`; plus `sequence_symbol` (the symbol column is an unsigned integer) and `alphabet_kind` (`alphabet` on another kind), both added here.
- **Fixtures.** `canon_sequence_rules` prints HIR, MIR and LIR for σ = 2, 4 and 256 and compiles a source declaration; its expected text was written before the code and matched on the first run.
- **Cost and budget.** About +180 stdlib lines for the row (over the 150 declared), about +105 for the vocabulary verdicts moved from sema, and about −30 net in the compiler. ABI unchanged (`abi-analyze`: preserving). A declared sequence emits nothing until R6.2.

R6.2 as landed, steps (a) and (b):
- **(a) The walks.** `logos.mem.bt.symwalk` holds count, select, access and rank over per-symbol subtree counts, parameterised by a runtime geometry (σ, the counts' column group, the leaf's sequence slot, the branch's count and child slots). BTFL calls them with σ = N, one group, the symbols in leaf slot N and the counts in `BR_PDT`; its emission is untouched. A `PdtBuf` takes at most 64 slots (its `PkdAlloc` bitmap is one word), so a branch keeps σ counts in groups of 32 columns, one slot per group. The new group field changed `SymGeom`'s layout: ABI minor bump to 0.123.0.
- **(b) The tree.** `logos.mem.bt.symseq` is the B+tree over σ symbols. The leaf is one `PkdSsrle`; the branch is ⌈σ/32⌉ SUM count slots plus the child slot, with no key. Writes are positional, as in btvec: an insert descends in chunks of 32 symbols, and a full leaf splits at its middle. A remove that would grow a full leaf (cutting a run) splits it and retries. An emptied child loses its row, a changed leaf merges into its right neighbour when the union fits, and the root collapses while it has one child. Copy-on-write is btvec's. A branch must hold three rows (checked at creation). `symseq_check` compares every branch row with its child's counts.
- **Fixture.** `memoria_symseq_differential` checks σ ∈ {2, 4, 256} against a `Vec<u64>`: 3000/3000/2000 random ops (inserts of symbol runs, range removes), `symseq_check` after every op, and a full access/count/rank/select comparison every 100 ops. Each tree grows to two branch levels and is then drained. The expected sizes came from an independent Python model of the op stream (outside the tree), and the first run that completed matched them. EQ ranks only; the other `SeqOpType`s are R6.3.

R6.2 step (c), the family:
- **CFG.** A `kind sequence` declaration emits `<Name>Cfg = @{ "kind": "sequence", "alphabet": "σ", "symbol": <type:T> }`. MIR re-derives the symbol slot (the factory's ICE check), so `canon_sequence_rules` gains it in its three `cfg` lines.
- **Factory.** It reads σ and T back, rebuilds the spec, and emits the handle over `logos.mem.bt.symseq`: create/open/open_read as in the vector family, `size`, `count(sym)`, `access(pos) -> T`, `rank(pos, sym)`, `select(sym, rank) -> Option<u64>`, `insert(pos, &Vec<T>)`, `append`, `remove(from, to)`, `check`, `level`, and `Ctr`. The node sizes are the LIR's. The branch doubles until it holds three rows of σ counts (`symseq_branch_floor`, the probe `symseq_create` asserts with), and open recomputes the same size. `container_item` imports `symseq` as a module-graph edge, like `btfl`.
- **Compiler.** `typeof` over a container no longer checks a kind list. Which kinds have a config document is the handler's answer, and the refusal fires when `<Name>Cfg` was not emitted: «typeof over container 'N': kind 'node' carries no config document ('NCfg' was not emitted)» (`fail/typeof_container_node_kind_fail`). Before, that branch said «declaration lowering incomplete?». This is a compiler change (−11/+5 in `sema.cpp`). The declared budget said none, but this is the same class as R6.1's kind whitelist, which was moved out of sema by the same decision.
- **Fixture.** `memoria_ctr_sequence_family`: Dna (σ = 4, u8) with hand-computed counts, access, rank and select, through insert, remove and a read-only reopen. Bytes (σ = 256, u8): 20000 symbols (7·i mod 256) with counts and select from the arithmetic, a branched tree, then 300 random edits against a `Vec<u8>`. The expected text was written before the family compiled, and the first run matched it.

R6.3 as landed, the surface:
- **Ops.** `SeqOp { Eq, Neq, Lt, Le, Gt, Ge }` (C++ `SeqOpType` without `EQ_NLT`) lives in `symwalk`. A branch row's count for (op, sym) sums the counts of the symbols in the op's range [lo, hi), excluding `sym` for `Neq`, so `Lt`/`Gt` cross the count slots of a large alphabet. The leaf uses `PkdSsrle`'s `rank_op`/`select_fw_op`. `Eq` keeps the SUM-index select and `rank_eq`, so BTFL's walks are unchanged.
- **Walks.** `sw_count_op`, `sw_rank_op` (`sw_rank_at` is its `Eq` case), `sw_select_op`, and `sw_locate` (the leaf and local index of a position).
- **Tree.** `symseq_{count,rank,select,select_bw}_op`. `select_bw` is `select_fw` of count − 1 − rank. `symseq_read(start, len) -> Vec<SymRun>` makes one descent per leaf and expands the leaf's SSRLE runs into maximal `(sym, len)` runs. `symseq_insert_runs` inserts in chunks of 512 symbols.
- **Family.** `count_op`, `rank_op`, `rank_range`, `select_fw`, `select_bw`, `read`, `insert_runs`; `clear` and `revert_updates` (ADR 0042 §2, as the multimap family), checked in `memoria_ctr_sequence_family` (a committed sequence written in a fork and reverted; one created in the fork and reverted). `SymRun.sym` is a `u64` index, not the declared symbol type, as in C++.
- **Fixture.** `memoria_ctr_sequence_ops`: a σ = 4 block with hand-computed answers for every op, then branched trees with σ = 5 (30000 symbols) and σ = 256 (12000, loaded through `insert_runs`) against a `Vec` model. The checks cover counts, ranks, `rank_range`, `select_fw`/`select_bw` and random `read` windows. ABI is preserving (+30 records).
- **Budget.** R6.3 was declared at about 250 lines and landed at about 250 in the stdlib (symwalk +120, symseq +98, the emitter +35). R6.2 was declared at about 500 and landed at +1001/−136: symseq alone is 541 lines, and the sequence family emitter about 250. The overrun was not reported before the code.

Budget, declared before the code: R6.1 about 150 lines (vocab, spec, the rule); R6.2 about 500 in the emitter and `mem/bt`, of which the BTFL generalisation is about 150; R6.3 about 250. No compiler change; if one is needed I stop and report. ABI: additive (a new family).

Open questions:
- OQ17 (proposed: `kind sequence` + `alphabet σ`): the spelling. The alternative is properties only: `entry { sym: u2 }`, with σ taken from the symbol type's width. That ties σ to a power of two and needs `uN` types.
- OQ18 (proposed: all six `SeqOpType`s in R6.3, as C++ has them; EQ first inside the row): the op set.
- OQ19 (proposed: generalise BTFL's walk, no second descent): reuse the BTFL descent with σ ≠ stream count, or write a separate SSRLE-only tree. Reuse keeps one select walk. Its risk is multimap's emission, which the A/B guards.
- OQ20 (proposed: no, after R6.3): a Deem source over a sequence (rows `(pos, sym)`), and rank/select as Deem predicates. Not in R6.

R6b (LOUDS, the staging row) follows on R6's surface: the tree is a bit sequence (σ = 2), and navigation is rank/select on it.

## R6b detail (ACCEPTED, «согласен, начинай R6b»: OQ21–OQ25 as proposed)

What exists (read from the code, deem 85bc9d2db):
- **The inner sequence.** `logos.mem.bt.symseq` at σ = 2 has `access`, `rank`, `select`, `insert`, `remove`, `append` and `check`, each one descent. The sequence family's handle exposes the same operations.
- **C++ floor.** C++ Memoria had only a packed, single-block `PackedLoudsTree` (`root`, `parent`, `left_sibling`, `right_sibling`, `first_child`, `last_child`, `children`, `insert(idx, bits, nbits)`, `next`), with no container over it. It was removed as unused in c2ff505ff; only its tests remain. The floor is therefore this API inside one block. A B+tree-backed LOUDS is beyond it.

The encoding (Jacobson LOUDS):
- B = `10`, then for every node in BFS order, `1^d 0`, where d is its child count. For n nodes, B holds n ones and n + 1 zeros.
- Node v (root = 0) is the 1 at `select1(v)`. Its children's bits run from `select0(v) + 1` up to `select0(v + 1)`.
- From this:
  - `child_count(v) = select0(v + 1) − select0(v) − 1`
  - `first_child(v) = rank1(select0(v) + 1)` when that bit is 1
  - `child(v, i) = first_child(v) + i`
  - `parent(v) = rank0(select1(v)) − 1` (none for the root)
  - `next_sibling(v) = v + 1` when bit `select1(v) + 1` is 1, and `prev_sibling(v)` likewise
  - `is_leaf(v)` is `child_count(v) = 0`

  Each operation costs one to three descents of the inner sequence.

Proposed rows, each a commit with its fixtures:
- **R6b.1: HIR and the rule.** `container T { kind tree; }` gives `form(ordered_tree)`. One rule encodes it over `form(sequence)` with `alphabet(bit, 2)` and reuses R6's rule for the inner sequence. MIR prints the composition (family `louds`, inner `sequence` with σ = 2), and LIR is the inner `ssrle_seq` with σ = 2. CFG: `{"kind":"tree","encoding":"louds"}`. Refusals, each with a code and a fail fixture: an `entry` on a tree (`tree_entry`, until labels, see OQ23) and `alphabet` on a tree (the existing `alphabet_kind`). This is D4's composition, and OQ6's second half.
- **R6b.2: `logos.mem.bt.louds`.** Navigation as above, as free functions over a `SymSeq`. Updates:
  - `insert_leaf(v, i) -> u64`: one 1 inserted in v's block, and one 0 inserted after the new node's predecessor's terminator.
  - `remove_leaf(v)`: the inverse; it refuses a node with children.
  - `append_node(d)`: bulk BFS load, appending `1^d 0`.
  - `check`: ones = zeros − 1, and every proper prefix has rank0 ≤ rank1.

  Nothing in symseq changes.
- **R6b.3: the family.** The handle has create/open/open_read, `nodes`, `root`, the navigation above, `insert_leaf`, `remove_leaf`, `append_node`, `children(v) -> Vec<u64>`, `clear`, `revert_updates`, `check` and `Ctr`. The factory emits it over the symseq family's code at σ = 2, with no second tree.
- **Fixtures, expectations written first.**
  - The oracle is an independent model: a Python pointer tree that renumbers by BFS after every edit and knows nothing of LOUDS.
  - The differential takes random trees (bulk-loaded from degree sequences, up to two branch levels of the inner tree) and random `insert_leaf` and `remove_leaf` operations. After every K operations it compares parent, first_child, next_sibling, child_count and child(v, i) for every node.
  - Hand cases: a single root, a path, a star, and a complete binary tree.
  - The R6b.1 refusals.

Budget, declared before the code: R6b.1 about 120 lines in Canon (vocabulary, rule, MIR/LIR rows); R6b.2 about 200 in `mem/bt`; R6b.3 about 200 in the emitter. Compiler 0; if a compiler change is needed I stop and report before writing it, which R6.2 did not do. ABI: additive (a new module). An overrun past 1.5× of a row is reported before the row's commit.

Open questions:
- **OQ21** (proposed: `kind tree`): the spelling. LOUDS is the only rule for a tree form today, so the encoding is Canon's answer, not a word. Writ stays the hand-chosen pointer encoding (D4). The alternative, `kind louds`, names an encoding in the HIR, which D5 avoids.
- **OQ22** (proposed: BFS ranks, as LOUDS has them): node identity. A node id is its BFS rank and shifts on insert and remove before it, as in the C++ packed tree. Stable ids would need a side map and are out of R6b.
- **OQ23** (proposed: not in R6b; a later row): labels. An ordered *labelled* tree (D2) needs a label per node, indexed by BFS rank. The proposed shape is a second positional stream updated with the bit sequence. That is the interleaved-sequences (BTFL) shape, so it arrives with the same composition and not as a separate container.
- **OQ24** (proposed: leaf insert/remove plus bulk append): the update set. Subtree insert and remove (moving a BFS-scattered block) are O(subtree · log n) and come later, with a use.
- **OQ25** (proposed: no): a Deem source over a tree (rows `(node, parent, rank)`). It is the same question as OQ20.

R6b.1 as landed:
- **Compiler (User: the check moves to Canon).** sema no longer refuses a container without `entry` (−5 lines in `sema_expr.cpp`). Whether a kind needs columns is Canon's verdict `missing_entry` (`fail/container_missing_entry_fail`). No fixture carried sema's old text.
- **The encoding rule** is `spec.logos:tree_encoding`, run by `parse_container_spec`, so every consumer of the spec sees the same thing. A tree with no clauses of its own becomes the sequence `entry { louds: u8 }` with `alphabet 2`, and `encoding = "louds"` rides the container row. A tree that declared an entry, a measure or an alphabet keeps what it wrote and is refused: `tree_entry` (`fail/tree_entry_fail`), and `alphabet_kind` for an alphabet (`fail/tree_alphabet_fail`).
- **HIR.** The desugar adds `ordered_tree` before the inner sequence's words. A new rule gives the form `ordered_tree over sequence` in place of `sequence`. R6's rules derive `counts(louds)`, seek/rank/select and `ssrle` unchanged.
- **MIR/LIR.** The family is `tree`, and the container row carries `over`. The CFG is `{"kind":"tree","encoding":"louds"}`. LIR is R6's `ssrle_seq` at σ = 2. The declaration emits `<Name>Cfg`; the factory family is R6b.3.
- **Fixture.** `canon_tree_rules` prints HIR, MIR and LIR, and compiles a source declaration. Its expected text was written before the code and matched on the first run, and a mutated expectation fails it. `container_kind_unknown_fail` now lists `tree`.
- **Budget.** About +100/−25 in Canon, against 120 declared. ABI preserving.

R6b.2 as landed:
- **`logos.mem.bt.louds`** holds free functions over a `SymSeq` at σ = 2:
  - `louds_create`, `louds_nodes`, `louds_child_count`, `louds_is_leaf`, `louds_child(v, i)`, `louds_first_child`/`louds_last_child`, `louds_parent`, `louds_next_sibling`/`louds_prev_sibling` and `louds_children`;
  - the updates `louds_append_node(d)` (a bulk load in BFS order; the first call makes the root), `louds_insert_leaf(v, i) -> id` (on an empty tree it makes the root) and `louds_remove_leaf(v)` (it traps on a node with children; removing the last node empties the tree);
  - `louds_check`.

  Navigation is one to three rank/select descents. An insert is two one-bit inserts: the 1 at `select0(v) + 1 + i`, and then a 0 at `select0(c) + 1` for the new id c. A remove deletes the node's 0 first, then its 1. Nothing in symseq changed.
- **`louds_check`** requires n ones and n + 1 zeros, and, for every node u, its 1 before its block (the zero with index k < n has at least k + 1 ones before it), checked over `symseq_read`'s runs. It also runs `symseq_check`.
- **Fixture: `memoria_louds_differential`.**
  - Hand cases: the root alone, a path, a star, a complete binary tree with one insert and one remove, and a tree emptied and refilled.
  - Two random runs against the BFS parent array: 4000 nodes bulk-loaded and then 3000 ops; one root grown through 2500 ops. Both branch the inner tree. Parent, child count, first and last child, and siblings are compared for every node every 250 ops, and `louds_check` holds after every op.
  - The counts and the parent checksum came from an independent pointer-tree model in Python (`sandbox/r6b/louds_model.py`). It and the hand answers were written before the module ran, and the first complete run matched them. A control with `parent` off by one gives 56369 and 2716 mismatches.
- **Budget.** The module is 184 lines, against 200 declared. ABI preserving (a new module).

R6b.3 as landed, the family:
- **Factory.** A tree CFG (`encoding` = `louds`) rebuilds the bare spec `kind=tree|entry=`, and the encoding rule re-derives the bit sequence from it. The handle is emitted over `logos.mem.bt.louds` (`emit_louds_family`). The node sizes are the LIR's, and the branch floor is symseq's at σ = 2. `container_item` imports `louds` as a module-graph edge.
- **Handle.**
  - create/create_with/open/open_read;
  - `nodes`, `root`, `parent`, `child_count`, `is_leaf`, `child(v, i)`, `first_child`/`last_child`, `next_sibling`/`prev_sibling`, `children`;
  - `append_node(d)`, `insert_leaf(v, i) -> Result<u64, StoreError>`, `remove_leaf(v)`, `clear`, `revert_updates` (ADR 0042 §2), `check`, `level` and `Ctr` (size = nodes).
- **Fixture: `memoria_ctr_tree_family`.**
  - A hand-built seven-node tree: navigation, one insert and one remove (with the BFS id shifts), and a read-only reopen.
  - 20000 nodes by LCG degrees against the BFS parent array built during the load. The bit sequence branches.
  - Revert: a committed tree written in a fork and reverted, and a tree created in the fork and reverted.

  The expected text was computed by hand before the family compiled, and the first run matched it.
- **Budget.** About +225 lines in the emitter, against 200 declared, within 1.5×. ABI preserving. R6b is complete: R6b.1–R6b.3.

## R7 detail (ACCEPTED, «согласен на раздел R7 detail»; OQ26–OQ29 as proposed)

What exists (read from the code and runs, deem e09bc5ddb):
- **Bounded families (BTSS) and a tuple key.** `container S { kind ordered_map; entry { key: (u32, i64), val: () } measure max(key); }` compiles, and the family it gets is wrong.
  - A tuple is not in `ty_fixed_width`, so the key is `variable_width`, encodes as VLE, and lands on the `str`-key path.
  - The handle speaks `&str` (`insert(&str)`, `contains_key(&str)`, `first` returns the str item), so the declared tuple type never reaches the surface (probe run).
  - This is a silent wrong admission. Every non-scalar key type takes the same path.
- **Unbounded families (BTFL).** These take tuple keys properly, through a key codec (ADR 0027 S5(e)). `KeyCodec<K, F>` with `OrdRow` maps any `RowKey` type to order-preserving bytes, and the handle speaks the declared `K`. `codec` applies to a `value unbounded` map only.
- **`RowKey`** (`mem.collections.rowkey`) is the existing order-preserving byte encoding: FoundationDB-style, big-endian integers with the sign bit flipped, `bool` as one byte, strings 0-escaped and 00 00-terminated, a tuple as its components concatenated, tuples up to 10 components. It has no `char`, `usize`/`isize` or f32/f64 impls.
- **S12's unique index** (`rowindex::UniqueIndex<V, I, M: BytesMap<(V, I)>>`) is a set emulated on an unbounded map `entry { key: (V, I), val: str } value unbounded` with empty values. The set family (6e10e860c, `val: ()`, no value storage) is not used, because it cannot take the pair key.
- **C++ floor.** `DataTypeTraits` has scalars, decimals, dates, `FixedArray` and the container types, and no tuple. C++ Memoria has no composite keys, so R7 is above the floor.

Proposed rows, each a commit with its fixtures:
- **R7.1: the algebra and encoding of a tuple, from its components (Canon).**
  - HIR. A tuple column `(T1, …, Tn)` is ordered when every component is: an integer, `bool`, `char`, `str`, or a tuple of these. A float component keeps today's `float_key` refusal. Any other component is refused at the declaration with a new code `key_order` (see OQ27 for user types). The new HIR words are `tuple(col, n)` and the components' own width words.
  - The encoding rule: an ordered tuple key encodes as `rowkey`, one VLE column of `RowKey` bytes, `key_cmp bytes`. MIR gives the column encoding `rowkey` and LIR the key code `rowkey`. Scalar keys are unchanged.
  - `RowKey` gains `char`, `usize` and `isize`.
  - The silent `&str` family becomes this refusal or this admission.
  - Fixture: `canon_tuple_key_rules` (HIR/MIR/LIR printed for `(u32, i64)`, `(str, u64)`, `((u8, bool), str)`), plus fails for `(i64, Foo)` and `(i64, f64)` (the existing `canon_float_tuple_key_fail`).
- **R7.2: the tuple surface on the bounded families.** The set and map handles over a `rowkey` key take and return the declared tuple.
  - Methods: `insert(k: (A, B))`, `contains`, `remove`, `first`/`last`, the ranges, `find`/`get_or`, the Deem source `OrderedBy<(A, B)>`, and DML.
  - Each boundary calls `rk_encode` on the way in and `rk_decode` on the way out. The tree is the existing BTSS bytes-key path, so no leaf or branch changes.
  - A key whose bytes exceed the bounded key reserve (`STR_KEY_RESERVE`, 255) is refused as a long `str` key is today.
  - Fixture: `memoria_set_tuple_key`. Two sets, `(i64, u64)` and `(str, i64)`, against a `Vec` model sorted by Rust's tuple `Ord`, over random inserts and removes, across leaf and branch splits. The checks cover first/last, ranges, contains, a reopen and a fork. The expected text is written first; the order comes from the model, not from `RowKey`.
- **R7.3: ADR 0027 S12's unique index onto the set.**
  - Every set family gets a `KeySet<K>` face (`ks_insert -> Result<bool, _>`, `ks_has`, `ks_remove`, `ks_len`, `ks_keys`/`ks_keys_ge`/`ks_keys_le`, `ks_snap`, `ks_ctr_id`), as `BytesMap<K>` is emitted on every BTFL bytes family.
  - The index becomes `UniqueIndex<V, I, S: KeySet<(V, I)>>`, and its base is `entry { key: (V, I), val: () } measure max(key);`, bounded. `MultiIndex` stays on BTFL, since a run of identities is a value.
  - The three S12 fixtures (`memoria_row_index`, `memoria_row_indexed_table`, `memoria_row_index_deem`) switch their unique-index declarations and keep their expected text byte for byte. That is the acceptance.
  - The stored form of a unique index changes (BTFL → BTSS). That is pre-release, so there is no migration, but a store with a unique index written before R7.3 does not reopen it. `UniqueIndex`'s bound changes, which is an ABI break and a minor bump in that commit.

Budget, declared before the code: R7.1 about 120 lines in Canon plus about 20 in `rowkey`; R7.2 about 200 in the emitter; R7.3 about 60 for the face, about 60 changed in `rowindex`, and the fixture declarations. Compiler 0; if a compiler change is needed I stop and report before writing it. Any row past 1.5× its budget is reported before its commit.

Open questions:
- **OQ26** (proposed: one `rowkey` byte column now; columnar later): the encoding of an all-fixed-width tuple. The alternative splits it into one FSE column per component, compared lexicographically across columns, which is faster to compare, compresses per column, and is Memoria's columnar leaf. It needs a multi-column key in the leaf, the branch separators and the checker. The byte column reuses the existing path and makes one form for both BTSS and BTFL. Proposed: bytes in R7; columnar as a later row, as the cost model's (OQ7) first real choice between two encodings of one key.
- **OQ27** (proposed: not in R7): a user type as a key (a struct with `Ord` and `RowKey` impls). Canon sees type spellings and cannot ask whether a type implements a trait. One option needs no new mechanism: admit any non-scalar key as `rowkey`, and let the compiler check `Ord`/`RowKey` where the family calls them, as Rust checks a bound at its use. That removes an admission list (D6), but the error appears in emitted code. R7 admits scalars and tuples of them, and refuses the rest with `key_order`. **Corrected ** the premise is wrong. Canon can ask: metaprog's `has_trait_named(trait, type)` (`logos.mem.core.compiler.metaprog.ast`) answers it, and the wql planner already asks it nine times. Taken as R22.
- **OQ28** (proposed: not in R7): the six traits of the Problem section (`KeyCodec`, `RowKey`, `IndexValue`/`IndexId`, `BatchMapEntry`, `DmlOwn`, `Datum`) as instances of D6's two families. R7 uses Rust `Ord` as the order and `RowKey` as the order-preserving encoding, and leaves the other four as they are. Consolidating them is its own row, after R7, with a census of their users.
- **OQ29** (proposed: yes): `char`, `usize` and `isize` as key components, added to `RowKey` (`char` as its u32 code point, `usize`/`isize` as u64/i64).

R7.1 as landed, the algebra and encoding:
- **HIR.** `hir_width_props` adds `tuple(col, n)` to a tuple column, after its width word, and `unordered(col)` when `spec.logos:ty_key_ordered` sees no order for a component. The ordered components are the fixed-width scalars (floats included; `float_key` refuses them), `str`/`String` and tuples of these.
- **Encoding.** The rule `rowkey ← tuple(c, n) ∧ ordered_by(c)` (`hir_enc_rowkey`). `hir_enc_vle` anti-joins it, so a tuple key derives one encoding. A tuple value stays `vle`. MIR prints the key column as `key rowkey`.
- **LIR.** The key slot is a VLE slot with the byte form `rowkey` (`LK_FORM`), printed `key:vle(rowkey)` in the leaf and the branch, `cmp=bytes`. This differs from the detail's "key code `rowkey`": the emitters read the slot kind `vle`, so they keep the bytes path unchanged until R7.2 gives the handle its tuple surface. The BTFL key code still comes from the codec.
- **Verdict.** `canon_key_order`: a seek column with `unordered`, error `key_order`. An admitted tuple key still gets the `&str` handle until R7.2; R7.1 removes the silent admission of unordered components only.
- **RowKey** gains `char` (u32 code point), `usize` and `isize` (u64/i64).
- **Fixtures.** `canon_tuple_key_rules` prints HIR/MIR/LIR for `(u32, i64)` and `(str, u64)` sets, `((u8, bool), str) → i64`, a `u64 → (i64, i64)` map and a scalar control; the expected text was edited by hand from the pre-R7 output before the rules existed, and the first run matched it. A control against the pre-R7 output fails. `canon_key_order_fail` (`(i64, Foo)`); `canon_float_tuple_key_fail` keeps its text. `memoria_rowkey_scalars` checks byte order = value order (`'a' < 'é' < '€'`, `-5 < 3`, `-9 < -5`) and round trips, alone and in a tuple.
- **Budget.** About 133 lines in Canon against 120, and 17 in `rowkey` against 20. ABI preserving (6 symbols added). Compiler 0.

R7.2 as landed, the handle (part of the row; the rest is open, below):
- **Shape.** A family whose LIR key slot is `vle(rowkey)` is emitted as the `str`-key family under `{N}Raw`, and `{N}` is a handle over it that speaks the declared tuple (`emit_rowkey_surface`). The leaf, branch and tree are the existing BTSS bytes-key path. A `str` component is an owned `String` at the surface (`codec_key_type`). The CFG document of a bounded map spells a tuple key holding `str` as a string, as the unbounded one already did (a `<type:(str, i64)>` literal is E0277).
- **Handle.** create/open/open_read; `size`/`len`/`is_empty`, `clear`, `revert_updates`, `check`; `contains_key(&K)`, `remove(&K)`, `key_at(i)`, `first`/`last`, `range(&lo, &hi)` (keys in [lo, hi)); a set adds `insert(K) -> Result<bool, _>` (new or not, as `BTreeSet::insert`) and `contains(&K)`; a map adds `insert(K, V)`, `value_at(i)` and, for a fixed-width value, `find(&K)`; `Ctr`. Each boundary encodes with `row_bytes` and decodes with `row_of`.
- **Fixture: `memoria_set_tuple_key`.** `(i64, u64)`: 20000 random inserts and removes over negative and positive first components, past leaf and branch splits, against a bool grid walked in tuple order; size, first, last and a range at four checkpoints, every key read back by position, `check(Full)`. A commit, a fork that removes every key with a negative first component, the parent unchanged. `(str, i64)` with names that are prefixes of each other; `(i32, bool) -> u64` with `find`. The printed numbers come from an independent Python oracle (`sandbox/r7/r72/oracle.py`), written before the handle; the first run that compiled matched them. A control with one number changed fails.
- **Found, rowed.** squeue `ctr_handle_last_resolves_iterator`: on a local holding a factory handle, `t.last()` resolves to `Iterator::last(self)`, not the inherent `last(&self)`; through a `&Handle` parameter it resolves right. A sema change, so rowed with reason 3. The fixture calls `last` through a parameter.
- **Deem source and DML target (landed after R7.3).** `OrderedMapSource<K, V>` and `DmlMap<K, V>` over the decoded keys (`emit_rowkey_source`): the raw family's leaf walk, with key and value column views that decode one key per row; `eq`/`ge`/`le` encode the bound; `DmlOwn` for pairs. The earlier "source `t` is not a slice" was the emitter's, not the compiler's: `Ident::new(bf_name(..).as_str())` borrowed a dropped `String`, so the generated names were garbage. Each name is now bound to a local first. A neighbour found on the way: Deem's `select e.key` of a key that is neither `Copy` nor a `String` (a tuple holding one) moved it out of the borrowed row (E0507). The unbounded codec family's `(str, i32)` key failed the same way, with no fixture. `emit_proj_value` now clones a non-`Copy`, `Clone` field read. Fixtures: `memoria_deem_tuple_key` (set `(i64, u64)`: scan, `eq`/`ge`/`le`, insert, delete; set `(str, i64)`; map `(i32, bool) -> u64` with a value filter; expectations by hand); `memoria_ctr_unbounded_str_keys` adds a scan and a `ge` over `Pairs`. A control with one expected key changed fails. About 140 lines in the emitter, 13 in `codegen`, 4 in `dml`. ABI preserving. Compiler 0.
- **Budget.** About 170 lines in the emitter against 200. ABI preserving. Compiler 0.

R7.3 as landed, the unique index onto the set:
- **Face.** `KeySet<K>` (`writcell`, beside `BytesMap`): `ks_insert -> Result<bool, _>`, `ks_has`, `ks_remove`, `ks_len`, `ks_keys`/`ks_keys_ge`/`ks_keys_le` (`type KKeys: Iterator<Item = K>`), `ks_snap`, `ks_ctr_id`. Emitted on every tuple-keyed set (`emit_rowkey_keyset`); the key iterator walks the raw family's cursor and decodes one key per step. A scalar-keyed set does not get it: no consumer takes a scalar `KeySet`, and the index's key is always a pair.
- **Index.** `UniqueIndex<V, I, M: KeySet<(V, I)>>`; its base is `entry { key: (V, I), val: () } measure max(key);`, bounded (BTSS). `MultiIndex` stays on `BytesMap` (BTFL), since a run of identities is a value.
- **Acceptance.** `memoria_row_index`, `memoria_row_indexed_table` and `memoria_row_index_deem` switch their six unique-index declarations and keep their expected text byte for byte. A control with `ks_keys_ge` starting at position 0 fails two of them.
- **ABI.** Preserving, against the detail's "break and minor bump": the bound change is on generic items only, which the ABI spec does not list (`abi-analyze`: 0 records changed). The stored form of a unique index changed (BTFL → BTSS); a store written before R7.3 does not reopen it (pre-release, no migration).
- **Budget.** About 61 lines in the emitter and 19 for the face against 60, and 28 changed in `rowindex` against 60. Compiler 0. With the R7.2 source and DML target, R7 is complete.

## R8 detail (ACCEPTED, OQ33 «PARTS slot»; OQ30–OQ32 as proposed): the labelled ordered tree (OQ23)

What exists (read from the code, deem 8a38e5223):
- **The tree.** `kind tree` is LOUDS over the bit sequence `logos.mem.bt.symseq` at σ = 2 (R6b). A node id is its BFS rank (OQ22). A tree that declares an `entry` is refused with `tree_entry` ("labels are a later row").
- **A positional stream.** `logos.mem.bt.btvec` is a B+tree of u64 cells with count-only branches: `get`, `set`, `insert_at`, `remove_at`, `append`, a cursor and `check`, each one descent. The `kind vector` family is a handle over it, and its value is any fixed-width scalar stored in a u64 cell (`memoria_ctr_vec_bool`).
- **A container owning another.** The only case today is ADR 0027 D5. A client document too large for the root goes to a NESTED container: its id is minted from `CTR_NESTED_BASE`, the directory flags it not top-level, and the root's user slot holds a `CtrRef` to it. `remove_ctr` removes it recursively, `revert_ctr` reverts it, and a fork keeps its own copy through the directory's CoW (`ctrmeta.logos`, `memstore.logos`).
- **C++ floor.** `PackedLoudsCardinalTree` (fc1f7d325, removed as unused in c2ff505ff):
  - a packed LOUDS plus a packed array of `BitsPerLabel`-bit labels, indexed by `rank1 − 1` (the node id), all in one block;
  - `label(node)` and `insertNode(at, label)`;
  - `find_child(node, label)`, a linear scan of the children, which are kept in label order;
  - `insert_path`, `query_path` and `remove_path` over a fixed-length path of labels: a trie.

  `LblTreeNode<Data, Labels...>` (`core/tools/labeled_tree.hpp`) is a pointer tree used only by tests. The floor is therefore the cardinal tree's API, inside one block.

The encoding. A label belongs to a node, so its index is the node's BFS rank. The bits and the labels are two streams with different positions: the bits have 2n + 1 entries and the labels n. A seek in one stream does not give the position in the other. This is D2's product over streams, but it is not BTFL, where the streams share one order. The two streams are kept as two trees:
- the bit sequence, as in R6b, is the container itself;
- the labels are a positional vector, the `kind vector` encoding, in a nested container that the tree owns.

The handle writes both streams in one operation: `insert_leaf(v, i, ℓ)` inserts the bits and then calls `insert_at(c, ℓ)` for the new id c. Navigation reads only the bits; `label(v)` reads only the vector. One snapshot holds both, so a commit, a fork and a revert see both.

The alternative I measured on paper and do not propose is to fold the labels into the bit sequence as symbols: 0 stays 0, and "1 labelled ℓ" becomes 1 + ℓ, so σ = 1 + L. It needs no store work. But rank1 and select1 become range queries over σ − 1 symbols, and a branch row's cost is O(σ) (R6's `SeqOp` sums the counts in the range). That is σ = 257 for a byte label, and σ ≤ 256 caps it anyway. A wide label (u32, u64) is out of reach. It stays a possible later encoding for small alphabets, chosen by Canon, not by the user.

Proposed rows, each a commit with its fixtures:
- **R8.1: HIR, the rule and the refusals.**
  - A tree may declare `entry { label: L }`, with exactly one column of a fixed-width scalar (an integer, `bool` or `char`). The rule gives `form(ordered_tree)` with `labels(L)`, and the encoding is the R6b bit sequence plus `parts(vector over L)`.
  - MIR prints the part: family `tree`, `over sequence`, `part labels: vector`. LIR adds the vector's slot row. The CFG is `{"kind":"tree","encoding":"louds","label":<type:L>}`.
  - Refusals, each with a code and a fail fixture:
    - a `measure` on a tree: `tree_measure`. This replaces `tree_entry` for that case.
    - two or more label columns: `tree_label_arity` (OQ31).
    - a label that is not fixed-width (`str`, a tuple, a struct): `tree_label_width`.
  - `fail/tree_entry_fail` is rewritten into `tree_label_width_fail`, since its `entry { label: u64 }` becomes legal. Its old expected text goes with it.
- **R8.2: parts in the store (`mem/bt`).**
  - The root gets a third slot, PARTS, after the system and user slots: a Writ document listing `CtrRef { ctr_id, role }`. It is written and read like the user slot, `meta_handover` carries it across root changes, and the root law counts it as metadata.
  - `remove_ctr` removes the parts recursively, as it does the user spill. `revert_ctr` reverts each part with its owner, and a part created in the snapshot is removed. `check` checks each part and that it is flagged nested.
  - The minting moves from `ctrmeta` to one shared `mint_nested_id`.
  - This is the general mechanism the multi-tree forms will need (a labelled tree today; wavelet trees and multi-stream indexes later). It is not tree-specific.
- **R8.3: the labelled family.**
  - The R6b handle plus:
    - `label(v) -> L` and `set_label(v, ℓ)`;
    - `append_node(d, ℓ)`, `insert_leaf(v, i, ℓ) -> u64` and `remove_leaf(v)`, each moving the label with the node;
    - `find_child(v, ℓ) -> Option<u64>`, a full scan of v's children, so it is correct in any child order;
    - the trie operations `insert_path(&[L]) -> u64` (it creates the missing nodes, each inserted before the first sibling with a larger label), `find_path(&[L]) -> Option<u64>` and `remove_path(&[L]) -> bool` (it removes the path's leaf and then every ancestor left without children, as C++ does).
  - An unlabelled tree emits exactly what R6b emits.
- **Fixtures, expectations written first.**
  - The oracle is an independent Python model: a pointer tree with a label per node, renumbered by BFS after every edit, that knows nothing of LOUDS or of the parts.
  - Differential: random labelled bulk loads and random `insert_leaf`/`remove_leaf`/`set_label` operations, past splits of both trees. Every K operations, compare parent, child count, children and label for every node.
  - Trie: N random byte paths of length 4 (the C++ test's shape) inserted, every path queried, half removed, the rest queried again, and the node count compared with the model's.
  - Store: a fork that edits labels while the parent is unchanged; `revert_updates` on a tree created in the fork and on a committed one; `remove_ctr` leaves no nested container in `all_container_ids`.
  - The R8.1 refusals.

Budget, declared before the code: R8.1 about 120 lines in Canon; R8.2 about 150 in `mem/bt`; R8.3 about 250 in the emitter. Compiler 0; if a compiler change is needed I stop and report before writing it. ABI: R8.2 changes the root layout (a third slot) and the store's metadata functions, so it is a break with a minor version bump in that commit. A store written before R8 does not open: every node, not only a root, reserves `META_SLOTS` = 2 trailing slots, and `node_ncols`, `node_meta_slot` and `node_user_slot` count from the end, so a third slot moves every column count (`node.logos`, read). This is a stored-form break, as in R7.3 (pre-release, no migration). Each node pays one more empty slot in its allocator's table. An overrun past 1.5× of a row is reported before the row's commit.

Open questions:
- **OQ30** (proposed: two trees, a nested part): the encoding, as above. The alternatives are the σ = 1 + L fold (small alphabets only), or a new two-stream leaf with independent positions in one tree, which is a new leaf layout and about 400 lines of `mem/bt` for no gain in descents.
- **OQ31** (proposed: one column): the label arity. `entry { a: u8, b: u32 }` would be one part per column, or a vector of rows. It waits for a use; C++ had one label.
- **OQ32** (proposed: no order clause): child order. The trie operations keep children in label order, `insert_leaf` puts a node where it is told, and `find_child` scans. A declared `children ordered by label` would let `find_child` stop early and let Canon refuse an out-of-order insert. That arrives with a use.
- **OQ33** (proposed: the PARTS slot): where the owner records its parts. The slot is in every node (see the budget), not in roots only. The alternatives are an owner word in the directory entry (a layout change of the directory, and a part found by a scan or a derived key), or the part list folded into the system document (which is the family's static CFG, the same bytes the family id is hashed from, so it would stop being static).

R8.1 as landed:
- **Rule.** `spec.logos:tree_encoding` now admits one declared column on a tree. The column becomes `label` (raw `name:ty:p`), and the tree is LOUDS as in R6b. A tree with a measure, an alphabet or two or more columns keeps what it wrote and is refused. The facts' container row carries `label` and `label_ty`, and the desugar adds the HIR word `label(c)`.
- **HIR.** The rule `parts: labels(c) vector ← ordered_tree ∧ label(c)` (`hir_label`) adds a `parts` section. The HIR line ends `; part labels(tag) vector`.
- **MIR/LIR.** The container row carries the label column and type. MIR prints `part labels: vector of tag: u32`, and the CFG becomes `{"kind":"tree","encoding":"louds","label":<type:u32>}`. LIR prints the part as `lir part labels: vector slots=tag:fse`. The part's own nodes are the vector family's and are not repeated (a narrowing of "the vector's slot row").
- **Refusals.** `tree_measure` (`fail/tree_measure_fail`), `tree_label_arity` (`fail/tree_label_arity_fail`), `tree_label_width` (`fail/tree_label_width_fail`, the former `tree_entry_fail`). A float label is admitted, since `ty_fixed_width` is the one width list (a widening of the detail's "an integer, `bool` or `char`").
- **Fixture.** `canon_tree_label_rules` prints a labelled tree and an unlabelled one. The unlabelled output is byte for byte `canon_tree_rules`'s. The expected text was written before the code, and the first run matched it; a mutated expectation fails.
- **Budget.** +106/−10 in Canon, against 120. ABI preserving. Compiler 0.

R8.2 as landed:
- **Slot.** `META_SLOTS` is 4: system, user, the new PARTS, and one unused. `node_meta_slot`, `node_user_slot` and `node_parts_slot` count from the end. The fourth keeps the slot count's parity. The allocator pads an even count by one slot, and `node_ncols` reports that pad as a column. With 3, a set's one-column leaf got a phantom value column (`pack.logos`'s "has a value column" test), and five fixtures crashed. That reporting is a latent defect of `node_ncols`, recorded here and not fixed in R8.2. The PARTS record is `(ctr_id, role)` u64 pairs read in place (`parts_count`, `part_at`, `parts_write`). It is raw words, not a Writ document as the detail said: a fixed-width record needs no tags.
- **Root changes.** `meta_handover` copies the record and `meta_clear_if_owned` strips it, so splits and collapses carry it. `user_meta_take`/`user_meta_restore` carry it across an emptying and `clear` as `[u64 user len][user][parts]`, so no emitter call site changed.
- **Store.** `MemorySnapshot::mint_nested_id` (moved from `ctrmeta`, with `CTR_NESTED_BASE`), `ctr_part(owner, role)`, `ctr_parts(owner)`, and `ctr_part_attach(owner, part, role)`, which privatizes the root, writes the record and flags the part nested. `remove_ctr` removes the parts. `revert_ctr` reverts each part the parent's root lists and removes the others, before its own early return when the owner's root is unchanged, so a change to a part alone is reverted.
- **Fixture: `memoria_ctr_parts`.** A vector owner with a part: the record survives growth past a split, an emptying by removal, and a user document beside it. A map owner keeps its part through `clear`. In a fork, reverting the owner reverts the part when only the part changed and when both did. Removing the owner removes the part, and the parent keeps both. The expected text was written before the store code, and the first run matched it. A control without the parts revert fails it.
- **Capacity.** Each node gives up 8 more bytes of layout. Two trees on a capacity edge print one more level: `memoria_btfl_bytes_keys` (wide keys, level 2 → 3) and `memoria_ctr_writ_unbounded` (the fork after two value replacements, 1 → 2). Their entries and full checks are unchanged, and the expected levels are updated.
- **ABI.** `abi-analyze` reports 10 added records and calls the change preserving, because it does not see a constant's value or the node layout. A program built against 0.124 would misread a 0.125 node, so the version is 0.125.0. A store written before R8.2 does not open.
- **Budget.** +138/−25 in `mem/bt`, against 150. Compiler 0.

R8.3 as landed:
- **Family.** A labelled tree emits the R6b family under `{N}Bits`, unchanged, and a handle `{N}` that wraps it (`emit_louds_labelled_family`). An unlabelled tree emits exactly what R6b emits. The handle adds `label`, `set_label`, `append_node(d, ℓ)`, `insert_leaf(v, i, ℓ)`, `remove_leaf(v)`, `find_child`, `insert_path`, `find_path` and `remove_path`. Navigation is forwarded to `{N}Bits`. Each edit writes the bits first and then the label vector at the node's id. `clear` empties both and keeps the part. `revert_updates` relies on the store reverting the part with its owner (R8.2). `check` checks both trees and that there is one label per node.
- **The part.** `create` mints a nested id, creates an empty `btvec` there and attaches it at role 1. Every access finds the part through `ctr_part(owner, 1)` instead of caching its id, so a revert or a clear never leaves a stale id in the handle. The part carries no schema document.
- **CFG.** `emit_cfg_doc` adds `"label": <type:L>`, and the factory rebuilds `entry=label:L:0` from it, so R8.1's rule sees the same declaration again.
- **Fixture: `memoria_ctr_tree_labels`.** The expected text for the hand, trie and differential parts came from an independent Python model, written before the family: a pointer tree renumbered by BFS after every edit, with no LOUDS and no parts. The store part (a fork editing labels while the parent reads the old ones; `revert_updates` on a committed tree and on one created in the fork; `remove_ctr` removing the part) was written by hand. The first run matched, and a mutated expectation fails.
- **Budget.** +216/−3 in the emitter, against 250. ABI preserving. Compiler 0.

The `node_ncols` defect R8.2 recorded, fixed after R8.3:
- **Cause.** `PkdAlloc::init` gives s and s + 1 slots the same layout when s is even (the layout cells are rounded to an even count), so `elements()` cannot tell a pad slot from a column. `node_ncols` = `elements() − META_SLOTS` therefore reported one phantom column whenever the node's total slot count was even, and the metadata slots counted from the end landed one past it.
- **Fix.** `MemNode` keeps the column count it was made with: `level` becomes `u16` and the freed half holds `ncols: u16`, so the header stays 32 bytes. `node_ncols` reads it, and the metadata slots are `ncols`, `ncols + 1` and `ncols + 2`. The allocator's pad, when there is one, comes after them and nothing reads it. `META_SLOTS` goes back to 3, which saves one layout cell per node. `pack.logos`'s "has a value column" test reads the header (`node_ncols_of_pkd`).
- **A first try** added a separate `u32` field plus an alignment `u32`. That grew the header by 8 bytes, and the narrow-branch BTFL fixtures refused to fit three rows (`memoria_btfl_vle`, `_multimap`, `_spanning`, `memoria_gen_multimap`).
- **Fixture: `memoria_node_ncols`.** Nodes with 1 to 6 columns print their column count and metadata slots, expected by hand. The old formula gives 3 for 2 columns at `META_SLOTS` = 4 (6 slots, padded to 7). This is arithmetic; the fixture was not run against the old build.
- **ABI.** The node header and the metadata slot positions change, so the version goes to 0.126.0. A store written before this does not open. `abi-analyze` sees one added record (`node_ncols_of_pkd`). Compiler 0. Budget: about 40 lines declared; +29/−22 in `mem/bt`.

## R9 detail (ACCEPTED, «согласен, пиши R9 в ADR»; OQ34 by User, OQ35/OQ36 as proposed; LANDED, R9.1–R9.3b.2): a Deem source over a sequence (OQ20)

What exists (read from the code, deem fb23326df):
- **Hub traits** (`mem/core/wql/source.logos`). A Deem query binds a container class, and its columns come from the hub trait the generated family implements, not from the declaration:
  - `MapSource<K, V>` / `OrderedMapSource<K, V>`: `rel entry(key, val)`;
  - `PositionalSource<V>`: `rel row(pos: i64, val: V)`, implemented by the `kind vector` family.

  An impl names a producer for the rel (`rel row = f`), optional pushdowns (`op row.pos eq|ge|le = f exact`), `order row = pos`, and for the ordered map, `size`. The planner (`access_plan`, `plan_walker`) records one access per rel: a scan, a point (`eq`), or a range (`ge`/`le`), with the constant and the column. Every `op` in stdlib and tests today is on the order column. Nothing in the plan's shape ties an op to that column, but no run has shown it.
- **The vector's producer** (`emit_btvec_family`, ADR 0025 §5). One batch is a leaf window over btvec's FSE64 slot, borrowed through `NodeView`. `pos` has no cell; it is `p0 + i`. The batch API that Deem's codegen calls is `len`, `col_<c>()` with `at(i)`, `<c>_at(i)`, plus the stream's `next_batch`/`advance`/`retreat`, `OrderedBy<i64>`.
- **The sequence family** (R6.2c/R6.3) has no source. Its handle has `size`, `count(_op)`, `access`, `rank(_op)`, `rank_range`, `select_fw`/`select_bw`, `read(start, len) -> Vec<SymRun>` (one descent per leaf, maximal runs), the inserts and removes. `symseq_select` returns a `SymLoc`.
- **Deem has no bound-only relation.** Every rel has a scan producer; an op narrows it. A relation that exists only with given inputs (`rank(pos, sym) -> r`, `select(sym, r) -> pos`, Datalog's built-ins with a required adornment) has no declaration form, no planner rule and no refusal.
- **C++ floor.** C++ Memoria has no query plane over `SequenceApi`. The floor for this row is the handle R6.3 already has; R9 is above it.

Proposed rows, each a commit with its fixtures:
- **R9.1: the hub trait and the scan.**
  - `pub trait SequenceSource<S> { rel row(pos: i64, sym: S); }` in `source.logos`, beside `PositionalSource`. It is a separate trait and not `PositionalSource<S>`, because its second column is `sym` and its pushdowns differ (R9.2). A query written over a vector does not run over a sequence, and a sequence query names `r.sym`.
  - The sequence family implements it: `rel row` is a window stream, `order row = pos`, `OrderedBy<i64>`.
  - A batch is a window of W positions, decoded from `symseq_read` into an owned `Vec<u64>` of symbols, plus its base `p0`. W is the leaf capacity, so a scan costs about one descent per leaf. The batch is owned and holds no `NodeView`: an SSRLE leaf has no FSE column to borrow, and decoding a run once is cheaper than `PkdSsrle::access` per row. `sym_at(i)` converts the u64 cell to the declared symbol type, as `access` does.
  - The scan reads windows forward, and `retreat` reads backward (`Bidirectional`, as the vector).
- **R9.2: the pushdowns.**
  - `op row.pos eq|ge|le = … exact`, as the vector's: the window starts or ends at the bound.
  - `op row.sym eq = … exact`, select-driven. It starts at `p = select(s, 0)`, decodes the window at p, and emits the rows with `sym == s`. Then it continues at `select(s, r)`, where r is the occurrences seen so far. A window holds at least one match, a stretch without s is skipped by one descent, and the cost is O((windows holding s) · log n) instead of O(n). This is select as a Deem access path: `where r.sym == s` is the select walk.
  - If the planner refuses or ignores an op on a column that is not the order column, that is a `wql` change in stdlib. I measure it first; it is not a compiler change, and if it turns out to be one, I stop and report.
- **R9.3: rank, select and count from the prefix sums (OQ34).**
  - How Memoria does it (C++, `packed_ssrle_seq.hpp`, `ssrleseq_reindex_fn.hpp`, `packed_datatype_buffer.hpp`). Three tiers of prefix sums over the one sequence, each a separate array beside the data it indexes:
    1. B+tree branches: per-symbol counts per child.
    2. In the leaf, beside the `SYMBOLS` segment: `SIZE_INDEX` (symbols per block of 256·Bps bytes) and `SUM_INDEX` (σ counts per block). `ReindexFn` builds both, and only when the stream exceeds one block.
    3. Each of those is a `PackedDataTypeBuffer` with `DTOrdering::SUM`, which carries its own `INDEX`, a buffer of the same type with one row per 32 values (`IndexSpan`), recursively.

    `rank` sums the index up to the position's block and scans one block. `select` is `find_fw_ge` over the index, then one block scan. `count` is the index total.
  - Logos has tiers 1 and 2: `CNT^σ` in symseq's branches, and `SLOT_SIZE_INDEX`/`SLOT_SUM_INDEX` in `PkdSsrle`. The port replaced tier 3 with flat per-block arrays and a linear locate (`idx_locate_pos`, `idx_rank_prefix`): "blocks stay small at leaf scale". That is at most about 32 blocks at Bps = 1 in an 8 KiB leaf. It is recorded, not changed here; a larger leaf would need tier 3.
  - What R9.3 adds is the Deem side: a query whose answer is a prefix sum is answered from the index, not from rows.
    - **count.** The source declares an aggregate member next to its ops, `agg row count = f exact`. When a query's only aggregate is `count()` and its filter is answered exactly by declared ops, the plan calls f with the bounds instead of walking. For the sequence, f is `rank_range(lo, hi, s)`: O(log n), one or two descents, no rows. `rank(p, s)` is this count with `pos < p`.
    - **select.** The row gains `rk: i64`, the occurrence rank of its symbol, so `rel row(pos, sym, rk)`. The walk carries it: one `rank` at the window start, then +1 per match. `where r.sym == s && r.rk == k` is `select(s, k)`, declared as a point op on the pair (sym, rk) that makes one descent.
  - The mechanism is the measure's (D3), not the sequence's. A source whose measure is a group or an ordered monoid gets the same declaration: a vector's `count()` over a pos range is hi − lo, and a map with `measure count` gets rank by key. R9.3 implements the sequence and the vector, and leaves the others to their own rows.
  - Risk: `agg` is a new member kind in the hub vocabulary and a planner rule in `wql`. The trait members (`rel`/`op`/`size`/`order`) are resolved in sema (`sema_expr.cpp`, the hub binding), so a new member kind may be a compiler change. I measure that first, and if it is one, I stop and report before writing it. The same applies to an op on a column pair.
- **Fixtures, expectations written first.**
  - The oracle is an independent Python model of the LCG-generated symbol stream and its edits. It produces, per query, the row count and a checksum Σ (pos · σ + sym).
  - Queries: the full scan; `pos ==`, `>=`, `<=` and `>`, the last with a residual filter; `sym ==` for a frequent symbol, a rare one (a few occurrences scattered over many leaves) and an absent one (no rows; the root count is 0, so no descent); and `sym == s && pos >= p` (one access plus a residual).
  - Data: a σ = 4 hand block with answers by hand; σ = 5, 30000 symbols; σ = 256, 12000 symbols. Each is queried, edited by `insert`/`remove` across leaf splits, and queried again.
  - The same plan over two sequence families with different symbol types (u8 and u16), as `memoria_ctr_gen_vector_deem` does.
  - R9.3: `count()` under `sym == s` and a pos range, and `rk == k` for every k of a rare symbol, against the model. The plan trace names the `agg` access, and a callgrind gate in the style of `ctr_leaf_descent_gate.sh` counts the descents (`symseq` locate calls by caller): the count's stay constant as n grows from 12000 to 120000, and it calls no row producer.
  - A control: an expected checksum changed by one must fail the run.

Budget, declared before the code: R9.1 about 10 lines in `source.logos` and about 180 in the emitter; R9.2 about 80 in the emitter; R9.3 about 150 in `wql` (the `agg` member, the plan rule, the pair op) and about 60 in the emitter. Compiler 0; if a compiler change is needed I stop and report before writing it. ABI: additive (a new trait and new generated items). An overrun past 1.5× of a row is reported before the row's commit.

Open questions:
- **OQ34** (User: rank/select/count go through the prefix sums, as in Memoria; see R9.3).
- **OQ35** (proposed: the measure, not `rk`): how a query names select. `rk` is a column the walk computes; the alternative is a select-shaped Deem predicate, which is OQ34's original question (a rel with required inputs), and it waits for a use.
- **OQ36** (proposed: no DML in R9): the sequence as a Deem DML target (`insert into s …`). The vector family has none either.
- **OQ25** (proposed: after R9, its own row): a source over a tree. In BFS order a node's parent is non-decreasing in its id, so `rel edge(parent: i64, child: i64)` ordered by `child` is also ordered by `parent`. A full scan is one pass over the bits: each 1 is a child of the current parent, and each 0 advances it. `parent eq v` is a contiguous id range, `[first_child(v), last_child(v)]`, which is two descents. A labelled tree adds the label column, read from its part in parallel windows. It reuses R9's window stream and is a row of its own.

R9.1 as landed:
- **Trait.** `SequenceSource<S> { rel row(pos: i64, sym: S); }` in `source.logos`.
- **Source.** `emit_symseq_source` emits a row-major stream (`RowMajor`, `SizedStream`, `OrderedBy<i64>`). Each pull reads the next window of up to 1024 positions through the handle's `read` and decodes its runs into an owned `Vec<(i64, S)>`. The family implements the trait with `rel row` and `order row = pos`.
- **Fixture: `memoria_deem_sequence`.** It covers 34 queries over Dna (σ = 4, answers by hand), Seq5 (σ = 5, 30000 symbols), Seq5w (the same data at u16) and Bytes (σ = 256, 12000 symbols), before and after 200 edits. The counts and Σ(pos·σ + sym) came from `sandbox/r9/seq_model.py`, and the first run that compiled matched them. A control with one checksum changed by one fails the run. In R9.1 every position or symbol filter is a residual over the scan.
- **Deviation.** A generic sequence (`Seq5<S>`) is refused by Canon (`sequence_symbol`: the symbol column must be an unsigned integer), so the u16 family is its own declaration with its own queries, and "one plan over two families" is not tested.
- **Budget.** +72 in the emitter and +8 in `source.logos`, against about 190. ABI preserving. Compiler 0.

R9.2 as landed:
- **Pushdowns.** The family declares `op row.pos eq|ge|le` (a position window) and `op row.sym eq`, all exact. The `sym eq` producer is the select walk: each window starts at `select(s, seen)`, decodes up to 1024 positions and keeps the matches. A stretch without s costs one descent, and an absent symbol answers `None` from its first `select`. Its `size` is `count(s)`, read from the root.
- **Planner.** An op on a column that is not the order column needed no `wql` change. `sym == s && pos >= p` lands on the `sym` walk and keeps the `pos` conjunct as a filter ("exact for ONE conjunct"), and `pos > p` lands on `ge` and keeps its filter.
- **Gate: `logos_09_seq_access_path`** (`seq_access_path_gate.sh`). The fixture's answers are the same under a full scan, so they cannot catch a pushdown that degraded to one. The gate compiles `memoria_deem_sequence` under `LOGOS_TRACE_PLAN=1` and counts the producer each of the 34 queries landed on: 4 scans, 4 `at`, 8 `from`, 4 `upto`, 14 `sym`. A control without `op row.sym eq` fails it: 14 scans and no `sym` walk.
- **Budget.** +89 in the emitter against about 80, plus the gate (+35 lines of test script). ABI preserving. Compiler 0.

R9.3a as landed (the sequence; the vector and the descent gate are R9.3b):
- **Split with main** (User: «делаем (а), но договоритесь с main, кто что делает»). Main wrote the compiler side (4c071bd61, kSemaVersion 10). It covers `agg <rel>.<col> count = <fn> [exact];` → natspec `` `<col> count <fn>%<ret-ty> `` last before `;`, and `op <rel>.(<c1>, <c2>) eq = <fn>;` → op column `c1+c2`, along with the collect-time refusals. Deem wrote the reader, the planner and the emitter.
- **Reader** (`plan_walker.logos`, `register_native_rels`). Every section ends at the backtick. Before this, a `size`'s `%<ret-ty>` swallowed the agg section, so it compiled silently and never registered. Each agg section registers on the rel and is traced as `count reporter on <col>   (<fn>)`. `logos_09_source_agg_natspec` now asserts that the plan line appears both with and without a `size`.
- **Planner.**
  - `plan_agg_reporter` takes a grouped query when all of these hold: one source, a literal key, `count()` alone with no argument and no `having`, one `==` on the agg column, and at most one lower and one upper bound on the order column (`<` and `>` are made inclusive).
  - A strict bound steps the inclusive bound by one. At the end of i64 (`pos > i64::MAX`, `pos < i64::MIN`) the bound admits no row, so the call is guarded to 0 rather than stepped past the end.
  - On such a query it sets `AccessPlan.agg_call`, and `emit_aggregate` replaces the fold with one call. The call pushes one group when the answer is above 0 and no group otherwise, the same "none" a fold over no rows gives. It is traced as `count by reporter`.
  - `plan_pair_op` takes a conjunction whose two `==` conjuncts cover a declared pair op, and the residual filter is dropped.
- **Source.** The row is `(pos, sym, rk)`.
  - A position walk learns each symbol's rank on first sight with one `rank`; a walk from position 0 starts every rank at 0. After that it counts.
  - The `sym` walk carries the occurrence rank it started at.
  - `__seq_select_{N}(s, k)` is `select(s, k)`: one descent, at most one row.
  - `__seq_count_{N}(s, lo, hi)` is `rank(hi+1, s) − rank(lo, s)`, clamped.
- **Fixture: `memoria_deem_sequence_rank`.** It runs 14 queries over the R9.1 data (Seq5, Bytes): count, rank, range, select at 0, c/2, c−1 and c, `rk` by symbol, `rk` from n/2, and count by symbol, for a frequent, a rare and an absent symbol. It also checks `pos > n/2` and the two i64-end bounds.
  - The expectations come from `sandbox/r9/rank_model.py`, written before the reporter. The first run differed only in the order of the groups in "count by sym", which is the hash table's order, so the fixture now prints the groups by symbol.
  - A control with one rank changed by one fails the run.
  - `logos_09_seq_access_path` now also counts the rank fixture's plans: 7 by the reporter, 2 by the pair select, 2 by the `sym` walk, 2 by `from`.
- **Budget: OVER.** `wql` is +259 lines of code (+293 with comments) against about 150, which is past 1.5×. The parts: the reader, about 60 (the backtick in 7 terminators, the section parse, the registry); `pw_conj_bound`, about 50, a reading of one conjunct without `plan_narrow_rel`'s facts; the pair op, about 45; the reporter rule with its i64-end guard, about 85; and the emit arm, about 20. The emitter is +59 against about 60. Compiler 0 on deem's side. ABI additive (one record).

R9.3b.1 as landed (the descent gate; the keyless count and the vector follow):
- **No producer for a reporter plan.** The first measurement found that every count query answered by the reporter still constructed the source's row stream (`__seq_rows_`), though nothing pulled it. The construction is O(σ), since it allocates the per-symbol rank vector. `emit_prelude_oneshot` no longer binds the producer when the plan carries an agg call.
- **Gate: `logos_09_seq_count_descent`** (`seq_count_descent_gate.sh`, over `pass/memoria_seq_count_descent`).
  - The fixture runs six count queries each over n = 12000 and n = 120000 (σ = 5), and its answers come from `sandbox/r9/descent_model.py`.
  - Two families with one declaration are one generated type, because the family is content-hashed. So the two lengths are told apart by the calling query, not by the reporter.
  - Callgrind call edges show 6 reporter calls from each length's queries, and exactly 24 `rank` calls from the reporter, i.e. 2 per call at either length. No row producer, stream `next*` or handle `read` is entered.
  - The same gate before the prelude change failed with 12 producer entries.

R9.3b.2 as landed (the keyless count; R9 closes):
- **Compiler** (main, 17c3ac279 + 3b8e7252f, User: "keyless agg via main"). `agg <rel> count = <fn> [exact];` is spelled in the natspec as `` `* count <fn>%<ret-ty> ``, after the keyed sections. There is at most one per rel, and a keyless `op` is refused.
- **Reader.** It needed no change: R9.3a already ends every section at the backtick, so `*` registers as an agg column, and the merge flipped main's known state. The gate asserts that keyed and keyless sections, side by side, both register.
- **Planner.**
  - With no `==` on a keyed reporter's column, `plan_agg_reporter` takes the keyless one and calls fn(src, lo, hi).
  - A query with no `where` is the full range.
  - A conjunct on any other column still refuses, so `count()` over `val > 100` is folded over a scan.
- **Sources.** The vector declares `agg row count = __ctr_count_{N}` and the sequence declares `agg row count = __seq_width_{N}`. Both compute the clamped width of [lo, hi] from the size, with no descent.
- **Fixture: `memoria_deem_count_keyless`.**
  - Vector, 5000 elements: count all, a pos range (also past the end and below 0), `>` and `<`, including the i64 ends; a value filter; and an empty vector.
  - Sequence, 30000 symbols: count all, a pos range, and a keyed range.
  - The expectations come from `sandbox/r9/keyless_model.py`, and the first run matched them. A control with one count changed by one fails the run.
  - `logos_09_seq_access_path` counts the plans: vector keyless 4, sequence keyless 2, keyed 1, the value filter folded 1.
- **Budget.** `wql` +5 lines of code, the emitter +22. Compiler 0 on deem's side. ABI additive.

## R10 detail (ACCEPTED, «согласен, начинай R10»; OQ37–OQ40 as proposed): a Deem source over a tree (OQ25)

What exists (read from the code, deem e8c8b9496):
- **The tree** (`mem/bt/louds.logos`, R6b). LOUDS over `symseq` at σ = 2: `B = 1 0`, then `1^d 0` per node in BFS order. Node v is the v-th 1, and its block starts at `select0(v) + 1`.
  - `child_count(v)` is two `select0`.
  - `first_child(v)`/`child(v, i)` are a `select0`, an `access` and a `rank1`.
  - `parent(v)` is `rank0(select1(v)) − 1`.
  - `children(v)` is two `select0` and a `rank1`, then a range of ids.
  - A node id is its BFS rank (OQ22).
- **The families** (`emit_louds_family`, `emit_louds_labelled_family`). The handle exposes the navigation above, plus `append_node`, `insert_leaf`, `remove_leaf`, `clear`, `check`. The labelled tree (R8) has its labels in a nested btvec part, indexed by node id, with `label(v)`/`set_label`. Neither family implements a hub trait, so a Deem query cannot bind a tree.
- **What R9 left to reuse.**
  - The window stream of `emit_symseq_source` (owned windows from `symseq_read`, which returns maximal runs).
  - Ops on a column that is not the order column, which needed no `wql` change.
  - The keyed and keyless `agg … count` reporters, the pair op, and the prelude that binds no producer under a reporter plan.
- **Multi-rel traits.** A hub trait may declare several rels (`deem_rel_col_hashable` declares ten). No pass fixture queries a source through a second rel, so R10 keeps one rel per trait.
- **C++ floor.** C++ Memoria has no query plane over a tree. The floor is the navigation API, which R6b already matches; R10 is above it.

The shape. In BFS order a node's parent is non-decreasing in its id, so the edges ordered by child are also ordered by parent. Three consequences:
- A full scan is one pass over the bits. Each 1 is a child of the current parent, and each 0 advances the parent. With runs, a run of d ones gives d consecutive children of one parent.
- `parent == v` is the contiguous child range `[first_child(v), first_child(v) + child_count(v))`, which takes two `select0` and one `rank1`, whatever the fan-out.
- A count of children is that range's width, with no rows read.

Proposed rows, each a commit with its fixtures:
- **R10.1: the hub trait and the scan.**
  - In `source.logos`: `pub trait TreeSource { rel edge(parent: i64, child: i64); }` and `pub trait LabelledTreeSource<L> { rel edge(parent: i64, child: i64, label: L); }`, where `label` is the child's.
  - The root is no child, so it is no row (OQ37). An empty tree and a root-only tree have no rows.
  - `order edge = child`, `OrderedBy<i64>`, row-major and sized (`size` = nodes − 1, clamped at 0).
  - The producer reads windows of the bit sequence through `symseq_read`. The window that starts at child c starts with parent `rank0(select1(c)) − 1`, which is one `parent(c)`. It then walks runs: a run of ones emits children, and a run of zeros advances the parent. A window ends at a whole child, and its bits are about one leaf.
  - The labelled family reads the label part in step: one btvec cursor positioned at the window's first child, advanced per row (as the vector source's leaf window).
  - `op edge.child eq|ge|le = … exact`: the window starts or stops at the bound.
- **R10.2: parent pushdown and counts.**
  - `op edge.parent eq = … exact`: the child range above, then the same window walk restricted to it, so the cost is O(log n + fan-out). The producer's `size` is `child_count(v)`. A v that is not a node (v < 0 or v ≥ nodes) answers no rows with no descent.
  - `agg edge.parent count = __tree_fanout_{N} exact` (keyed): `count()` under `parent == v` is `child_count(v)`, two descents. With a child bound the reporter intersects the child range with [lo, hi]. These are R9.3's planner rule and emit arm, with no `wql` change.
  - `agg edge count = __tree_width_{N} exact` (keyless): the clamped width of [lo, hi] ∩ [1, nodes), with no descent. The child ids of the edges are exactly 1..nodes−1.
  - What the planner does with `parent >= a` (a range of parents is also a contiguous child range) is measured first. If it needs a `wql` rule, it is recorded and left to a use, not added here.
- **Fixtures, expectations written first.**
  - The oracle is an independent Python model (`sandbox/r10/tree_model.py`) that holds the tree as parent and child-order arrays. It is not LOUDS bits, so it shares no algorithm with the source.
    - Data: a hand tree of 7 nodes with answers by hand; then an LCG tree of 20000 nodes (fan-out 0–8, with a few nodes of fan-out 500 that span leaves); then the same tree after 200 `insert_leaf`/`remove_leaf` edits, which shift ids.
    - For each query the model gives the row count and a checksum Σ (parent · n + child), plus Σ label for the labelled tree.
  - Queries:
    - the full scan;
    - `child ==` for the root (no row), node 1 and the last node;
    - a `child >= / <=` range;
    - `parent ==` for the root, a leaf (no rows), a wide node, the last node, and v = nodes (no rows);
    - `parent == v && child >= c` (one access plus a residual);
    - `count()` by the keyed reporter for the same v's, and the keyless count over all and over a child range;
    - group by parent with a count (a fold; it checks the scan's parent column against the model);
    - labelled: a label filter as a residual, and `parent == v` with labels.
  - One query over the source in a recursive Deem rel, the descendants of v, if a rule can read a source rel. This is measured first: if it cannot, that is recorded and not built here.
  - Gates:
    - `logos_09_seq_access_path` (or a sibling `tree_access_path_gate.sh`) counts the producer or reporter each query lands on under `LOGOS_TRACE_PLAN=1`.
    - A callgrind gate counts the descents of `parent == v` and of its count by caller, at n = 20000 and at 200000. Both must stay constant in n, and the count must enter no producer.
  - A control: an expected checksum changed by one must fail the run.

Budget, declared before the code: R10.1 about 15 lines in `source.logos` and about 170 in the emitter (the run walk, the label cursor, the child ops); R10.2 about 90 in the emitter; `wql` 0 (if R9.3's rule does not take a source other than the sequence and the vector, its change is reported before it is written); the gate scripts about 80. Compiler 0; if a compiler change is needed I stop and report before writing it. ABI: additive (two traits and new generated items). An overrun past 1.5× of a row is reported before the row's commit.

Open questions:
- **OQ37** (proposed: no row): the root. In `edge` the root is no child, so it has no row and a labelled tree's root label is not in the relation. The alternatives:
  - a `node(id, parent: Option<i64>, label)` rel, where the root is the row with no parent; it costs an Option column in every join on parent;
  - a second rel `root(id, label)`, which needs the first query through a second rel of one trait (see What exists).

  Proposed: `edge` only, with `root(id)` as a later row and a use.
- **OQ38** (proposed: no): stable node ids. The edges use BFS ids, which shift on insert and remove (OQ22), so a relation read in one snapshot does not join with one read in another after an edit. The same holds for a sequence's `pos`.
- **OQ39** (proposed: no DML): the tree as a Deem DML target (`insert into t …`), as OQ36 for the sequence.
- **OQ40** (proposed: later, with a use): `depth` and subtree size as columns. In LOUDS neither is a prefix sum of the bits: depth needs a level walk, and a subtree is not contiguous in BFS order. They need another encoding (DFUDS, or a balanced-parentheses sequence), which is a new rule in the frame, not a column on this source.

R10.1 as landed:
- **Traits.** `TreeSource { rel edge(parent: i64, child: i64); }` and `LabelledTreeSource<L> { rel edge(parent, child, label: L); }` in `source.logos`.
- **Source.** `emit_louds_source` emits `{N}Edges`, a row-major stream (`SizedStream`, `OrderedBy<i64>`).
  - A walk that starts at child c costs one `select1` and one `rank0`.
  - It then reads windows of up to 1024 bits through `symseq_read`, in maximal runs. A window of zeros only (a stretch of leaves) is read through, not handed out as an empty batch.
  - `op edge.child eq|ge|le` start or stop the walk at the bound, and `order edge = child`.
- **Labelled.** `emit_louds_labelled_source` wraps the bits family's stream. A window's children are consecutive ids, so its labels cost one `btvec_seek` and then cursor steps.
- **Fixture: `memoria_deem_tree_source`.**
  - Trees: a hand tree of 7 nodes (plain and labelled), an empty tree, a root-only tree, and two 20000-node LCG trees (plain, labelled `u32`), before and after 200 leaf edits.
  - It runs 27 queries per tree. The expectations come from `sandbox/r10/tree_model.py`, a pointer tree renumbered by BFS. The first run matched all 187 lines.
  - A control with one checksum changed by one fails the run.
  - In R10.1, `parent ==` and the counts are folded over a scan.
- **Gate: `logos_09_tree_access_path`** (`tree_access_path_gate.sh`). It counts the producers: `child ==` 2, `child >=`/`>` 10, `child <=` 4, full scans 6, and scans under an uncovered filter 5.
- **Budget.** Emitter +228 against about 170 (1.34×), `source.logos` +13, `wql` 0, compiler 0. ABI preserving.

R10.2 as landed (R10 closes):
- **Parent run.** `op edge.parent eq = __tree_par_{N} exact`.
  - v's block of ones starts after its zero, and its first child is the rank of the ones before it. That is two `select0` and one `rank1`.
  - The walk starts there with no further descent, at a known parent and bit position.
  - A v that is not a node answers no rows with no descent.
- **Counts.**
  - Keyed: `agg edge.parent count = __tree_fan_{N} exact`. With no child bound it is two `select0`, and a cutting bound adds one `rank1`.
  - Keyless: `agg edge count = __tree_width_{N} exact`, the clamped width of [lo, hi] ∩ [1, nodes), with no descent.
  - Both are R9.3's planner rule and emit arm, with no `wql` change.
- **The labelled family** forwards all three to its bits family.
- **Gates.**
  - `logos_09_tree_access_path` now counts `parent ==` 4 (2 with a conjunct), the fan-out reporter 4 and the width reporter 4.
  - `logos_09_tree_parent_descent` (`tree_parent_descent_gate.sh` over `pass/memoria_tree_parent_descent`) runs trees of 2000 and 20000 nodes. The expectations come from `sandbox/r10/descent_model.py`. From callgrind call edges it asserts:
    - 3 fan-out calls per size, with 12 `symseq_select` and 2 `symseq_rank` in all;
    - 2 parent runs per size, with 8 `select`, 4 `rank` and 4 `symseq_read` (one window per query);
    - no other producer entered.
  - Controls: without `op edge.parent eq` the gate fails (the queries scan through `__tree_rows_`), and a changed expected count fails the fixture.
- **Deviation.** The descent gate uses 2000/20000 nodes, not the 20000/200000 of the detail, because a 200000-node bulk load under callgrind took 9.5 minutes. The ratio is the same 10×.
- **The recursive query (descendants of v)** was not built. It is left to OQ37's row together with `root`.
- **Budget.** Emitter +66 against about 90; gate scripts +16 and +70 against about 80. `wql` 0, compiler 0. ABI preserving.

- **OQ41** (recorded; User's lead: memoria-framework.dev, data-zoo, "associative memory", parts 1 and 2): the multiscale cardinal LOUDS tree as a function approximator, with a count per node. The tree is a D-column relation stored as a 2^D-ary trie over bit-interleaved keys, with a bitmap label per node.
  - User: as a relation index it is heavy to read and to write, so that is not the point.
  - The candidate use is OQ7: an adaptive multi-column histogram for the planner, refined only where the data are. The selectivity of a box predicate over several columns is one descent of O(H log N), and the inverse (the value that cuts a given fraction) is the same walk.
  - The planner has no cost model today: its trace prints `ORDER AXIS NOT ENTERED`.
  - Its parts in this ADR are R6b (LOUDS), R8 (labels) and R10 (a Deem source over a tree).
  - It becomes a row after R10, when there is a use.

## R11 detail (ACCEPTED, «согласен, начинай R11»; OQ42–OQ45 as proposed): a multiscale count tree as the planner's filter statistic (OQ41)

What exists (read from the code, deem 2c636adf4):
- **The join cost model** (`wql/join_cost.logos`, ADR 0024 S4k). It counts row events over a left-deep nest (SCAN 2, BUILD 4, PROBE 1, RESCAN 2, PIN 1 per row).
  - It needs n(o_j) per position. That is the rel's declared `size` (`join_order::size_expr_of`), measured by `prepare`, or `len()` on a slice parameter.
  - An equality step emits |L|·|R| / max(V(L.k), V(R.k)) over declared `distinct <rel>.<col>` counts, and EQ_DIV = 10 without them (System R).
- **What it does not see.** A position's own filter (`where a.x > c`, a range, a box over two columns) leaves n(o_j) at the size of the whole rel. The model has no fact for a filter's fraction, and none for a pinned step's output either (named in `join_cost.logos`). A large rel filtered to a few rows is priced as large, and the order can come out backwards.
- **Exact counts that already exist.** R9.3/R10.2's `agg … count` reporters answer an exact count under `==` and an order-column range: sequence, vector and tree. The planner uses them only to answer a `count()` query, never as a position's size.
- **Single-source queries** have no order axis (`ORDER AXIS NOT ENTERED`); a statistic changes nothing there. The use is in joins.
- **C++ floor.** None. C++ Memoria has the packed LOUDS cardinal tree (tests only; the type was removed in c2ff505ff) and no statistic over it. The data-zoo page calls the multiscale tree experimental and "not yet ready".

The structure (User's lead, the data-zoo "associative memory" pages, used as a statistic, not an index):
- Each of D columns is mapped to an H-bit unsigned key by an order-preserving map (the integers, as `RowKey` orders them). A row is the point whose Z-order key interleaves the D keys bit by bit, top bit first.
- The tree is the 2^D-ary trie of those keys, cut ADAPTIVELY: a cell is split only while it holds more than T rows. It therefore has about N/T leaves and refines only where the data are.
- Each node stores its row count and a bitmap of its non-empty children (2^D bits). The encoding is LOUDS over the bit sequence (R6b) plus one label per node (R8). With D ≤ 4, the bitmap (16 bits) and the count (48 bits) pack into one u64 label, so this needs neither OQ31's label arity nor RLE bitmaps.
- **estimate(box)** returns bounds `[lo, hi]` on the number of rows in a box, one bound pair per column.
  - A cell inside the box adds its count to both.
  - A cell that straddles the box is descended. At a leaf it adds its count to `hi` only.
  - The point estimate is lo plus the straddling leaves' counts scaled by their overlap (uniform within a leaf). Its cost is O(H · 2^D · log n) node visits at worst; in practice it is the number of cells the box boundary crosses.
- **quantile(col, q)** is the inverse: the value v at which the count of rows with `col ≤ v` reaches q·N. It is one walk ordered by that column's bit, with counts as the measure (an ordered-monoid search, D3). It is the "f⁻¹" of the page, used as an equi-depth bound.

Proposed rows, each a commit with its fixtures:
- **R11.0: exact reporters as filtered sizes** (wql only).
  - When a join position's filter is answered exactly by the source's `agg … count` reporter (the R9.3 rule: `==` on the keyed column, bounds on the order column), the position's n(o_j) becomes that reporter's answer, measured by `prepare` beside the sizes.
  - The trace names it: `size from count reporter`.
  - This is the half of OQ41 that needs no new structure, and it fixes the backwards order for sequence, vector and tree sources today.
- **R11.1: the structure in `mem`.**
  - `logos.mem.bt.zhist`: build from a stream of D-tuples of u64 (D ≤ 4, leaf threshold T), `estimate`, `quantile`, `check`.
  - The build sorts by Z key and appends nodes in BFS order (`louds_append_node`).
  - Static: no insert or remove (OQ43).
- **R11.2: the statistic on a container** (Canon). A declaration `statistics (c1, …, cD);` on a container makes the family own a `zhist` as a nested part (the R8 PARTS slot). `analyze()` rebuilds it from a scan, as SQL's ANALYZE does; writes do not maintain it (OQ43). The handle gets `estimate` and `quantile`.
- **R11.3: the statistic in the planner.**
  - The source declares an estimate reporter. The member is new (spelling in OQ44), so this is a compiler change for main, done as R9.3's `agg` was.
  - A join position whose filter is a conjunction of ranges and `==` over the statistic's columns takes n(o_j) = the point estimate, measured by `prepare`. With no `analyze()` yet, it keeps the size.
  - The trace names the estimate and its `[lo, hi]`.
- **Fixtures, expectations written first.**
  - The oracle is an independent Python model that builds the same adaptive tree from the rows with plain lists. It shares no bits, rank or select with the code; its estimate is exact arithmetic over cell rectangles.
  - Data:
    - uniform 2-D, 100000 rows;
    - skewed 2-D (90% of the rows in 1% of the square);
    - correlated 2-D (y ≈ x), where a one-column histogram is wrong by the product of two marginals;
    - 3-D and 4-D, 20000 rows each.
  - Queries: a cell-aligned box, where `lo == hi ==` the true count; an unaligned box, where the true count from the model must lie in `[lo, hi]` and the point estimate matches the model; and quantiles at 0.1, 0.5 and 0.9 per column.
  - The planner side:
    - a three-source join, where the large rel filtered to 1% must move to the outer loop;
    - the trace before and after R11.0/R11.3 (an access-path-style gate);
    - the row events of the chosen order, from `explain()`, below those of the query's order.
  - Controls: a changed expectation fails the run, and the join gate fails with the estimate member removed.

Budget, declared before the code:
- R11.0: `wql` about 80.
- R11.1: `mem` about 350 (build 150, estimate 100, quantile 60, check 40).
- R11.2: emitter about 150 and Canon about 40.
- R11.3: `wql` about 120; the compiler side is main's.
- Gates: about 100.

If a compiler change is needed beyond the R11.3 member, I stop and report before writing it. ABI: additive. An overrun past 1.5× of a row is reported before the row's commit.

Open questions:
- **OQ42** (proposed: D ≤ 4, packed labels): wider D. D = 6 needs a 64-bit bitmap and a separate count part (OQ31's label arity), and D > 6 needs RLE bitmaps. Both wait for a use. The page itself warns that D > 16 rarely makes sense.
- **OQ43** (proposed: rebuilt by `analyze()`, not maintained): updates. Maintenance on each write would update H counts per row, which is the cost User rejected for the index form. The alternatives are maintenance on a sample of the writes, or a delta tree merged at `analyze()`.
- **OQ44** (proposed: `estimate <rel>(c1, …) = <fn>;`): the member's spelling and signature, `fn(src, lo1, hi1, …) -> (u64, u64, u64)` giving lo, point and hi. The alternative reuses `agg` with an `approx` flag, which would put an approximate answer one flag away from a query result. Proposed: a member of its own, so that a `count()` query can never be answered by it.
- **OQ45** (proposed: no): the statistic for a pinned step's output (an anti join's kept fraction, a traversal's fan-out). It is the other unpriced fraction the model names, and it is not a box over a source's columns.

R11.0 as landed:
- **Filtered sizes.** `pw_filtered_sizes` (`plan_walker.logos`) gives, per join slot, the call of the source's `count` reporter over the `where` conjuncts that read that slot's row var and no other. `decide_over_set` (`join_order.logos`) takes it as the position's n(o_j) in place of the whole rel's `size`, measured by `prepare` with the sizes. The trace line is `size from count reporter`.
  - A conjunct the reporter cannot take is left out, so the number is an upper bound on the filtered rows.
  - The reporter rule moved into one function, `pw_reporter_call`. Its strict form answers a `count()` query, as before; the non-strict form gives a position's size.
- **Sizes declared.** The vector, sequence and tree sources had no `size` (a comment on the vector said the trait had no slot for one; the map families declare theirs in the impl, and so do these now). Without it a container source in a join had no number at all.
- **Fixture: `memoria_join_filtered_size`.** A vector of 100000 joins a hand-written source of 1000 on the value. Costs, orders and rows come from `sandbox/r11/join_model.py`, and the first run matched them.
  - With Big filtered by `pos` to 100 or to 10 rows, the order flips to Small as the base: cost 3400 vs 4300.
  - Unfiltered, and filtered to the whole range, Big stays the base: 304000 vs 403000.
  - The rows are the same in every case.
  - Control: with the R11.0 branch disabled, the filtered cases print n 100000 and order 0.
- **Recorded, not fixed (compiler, main's).** A deem binds at most ONE container class (`sema_expr.cpp`: "two class sources … join across classes is not a wave-0 surface"), so a join of two container sources cannot be written; the fixture's small side is a hand-written source.
- **Budget.** `wql` +81 against about 80; the emitter +17 for the three `size` declarations. Compiler 0. ABI preserving.

R11.1 as landed:
- **`logos.mem.bt.zhist`**: `zhist_build`, `zhist_estimate`, `zhist_quantile`, `zhist_check`, `zhist_drop`, `zhist_nodes`.
  - The build sorts the row indices in Z order (a bottom-up merge sort with an interleaved-bit comparison: the highest differing bit across columns decides, and column 0 wins a tie).
  - It walks the cells in BFS order. A cell with more than T rows is split into its non-empty quadrants, which are contiguous runs of the sorted order.
  - The LOUDS bits go to the sequence in one append, and the labels (`bitmap << 48 | count`) are appended to a btvec.
  - The estimate scales a straddling leaf in 32-bit fixed point with u128 arithmetic. The quantile is a binary search over the estimate.
- **Fixture: `memoria_zhist`.** It covers five sets: uniform, skewed and correlated 2-D with 100000 rows each, and uniform 3-D and 4-D with 20000 each; T = 64. Per set it checks:
  - the node and leaf counts;
  - six boxes (a level-2-aligned one, four random ones and the skewed corner), each with its true count from a scan and lo ≤ true ≤ hi;
  - the 1/10, 5/10 and 9/10 quantiles per column;
  - the tree's check.

  The expectations come from `sandbox/r11/zhist_model.py` (nested dicts by recursive partition), and the first run matched all 74 lines. A changed estimate fails the run.
- **Measured.**
  - Aligned boxes are exact (lo = est = hi = true).
  - On random 2-D boxes the point estimate is within a few percent of the truth: uniform 10696 vs 10741, skewed 1962 vs 1992. In 3-D and 4-D, with 20000 rows and T = 64, the leaves are coarse and the error grows: uni3 5085 vs 5207, uni4 983 vs 1278 (−23%).
  - The correlated set's off-diagonal box answers 0, which a product of one-column histograms cannot.
- **Budget.** `mem` +230 lines of code against about 350 (no Canon yet). ABI additive (the new module).

R11.2 as landed:
- **Compiler (main, 40028876e).** The clause `statistics (c1, …, cD);` travels as the spec segment `|statistics=…`. The source member `estimate <rel>(c…) = fn;` travels as the natspec segment `/c…=fn%ret`. OQ44 is settled as proposed, with `/` as the sigil (`@` is the module list).
- **Canon verdicts** (`cv_vocab`):
  - `statistics_kind`: a statistic belongs to `kind vector` only, for now.
  - `statistics_column`: each column is one of the vector's rel `row(pos, val)`.
  - `statistics_type`: `val` is an integer (`ty_integer`, beside `ty_fixed_width` in `spec.logos`).
  - The columns ride the fact row, the MIR container row and the vector's CFG document. The factory rebuilds the spec from that document, and the MIR re-derives it (R2), so a vector with a statistic is a family of its own.
- **The family** (`emit_btvec_statistics`, emitted only when declared):
  - `analyze()` scans the leaf batches and builds a zhist over the declared columns' keys. The leaf threshold is T = max(64, N/4096).
  - The zhist is kept as two parts of the container: role 2 holds the LOUDS bits and role 3 the labels. They are created on the first `analyze()`; a later one replaces them and drops the old ones after `write_entry`, as `clear()` does for a label part.
  - `estimate(lo0, hi0[, lo1, hi1])` returns `(lo, point, hi)` over an inclusive box, in the columns' own types and in declaration order. This is the shape of the R11.3 source member. Before the first `analyze()` it returns `(0, size, size)`.
  - `quantile_<col>(num, den)` returns `Option` of the column's type.
  - A key is order-preserving: an unsigned value as is, a signed value with its sign bit flipped.
  - `logos.mem.bt.zhist` gains `zhist_at`, the statistic read back from its two roots.
- **Fixture: `memoria_vector_statistics`.** Expectations from `sandbox/r112/vstat_model.py` (the nested-dict model of R11.1 over the same keys). They matched on the first run that compiled; a changed line fails it.
  - Pts holds 40000 rows of i64 that rise with pos and are negative below row 20000, with statistics (pos, val):
    - before `analyze()`: (0, 40000, 40000);
    - boxes: a quarter by pos (est 9966, true 10000), the negative values (exact: 19997), the off-diagonal box (0, true 0), a band (4782 vs 4996), and an empty box;
    - quantiles of both columns;
    - after 1000 appended rows the statistic is stale (OQ43): est 490 for 1000 new rows. After `analyze()` again: 757 ≤ 1000 ≤ 2110. A reopened handle reads the same parts.
  - Ups holds 20000 random u32 values with statistics (val): a half box is exact; a narrow one gives 452 against 454.
- **Fail fixtures:** `container_statistics_{kind,col,type}_fail`. Main's `pass/container_statistics_clause` declared the clause on an ordered map, which Canon now refuses; it now declares it on a vector, and the map case is `container_statistics_kind_fail`.
- **Recorded, not fixed.** Small keys, such as positions below 2^16 in a 64-bit key, give the trie a chain of one-child nodes down to the first differing bit, about 47 levels for 2 columns. Path compression would remove the chain; it is not done.
- **Budget.** Emitter 198 lines of code against about 150 (1.32×); Canon 50 against about 40 (1.25×); `mem` +7. Compiler 0 on deem's side. ABI preserving: generic fns are not in the spec.

R11.3 as landed:
- **The planner.** `register_native_rels` records a source's estimate on the rel (`rel_est_cols`, `rel_est_fn`). `pw_estimate_call` builds the call over the conjuncts of a join position that bound one of the estimate's columns:
  - per column, the first lower and the first upper bound; `>` and `<` are moved by one, and a bound at the type's edge empties the box;
  - a column with no bound spans its type;
  - its `.1`, the point estimate, is the position's n(o_j).

  In `pw_filtered_sizes` an exact reporter that takes every conjunct wins. Otherwise the estimate wins when it takes any conjunct. Otherwise the reporter applies to the conjuncts it can take. The trace line is `size from box estimate`.
- **The vector source.** With a statistic it declares `estimate row(…) = __ctr_est_N`. The column list takes no antiquote, so the forms (pos), (val) and (pos, val) are written out. Two columns are listed in the rel's order, and `__ctr_est_N` reorders them for the declared statistic.
- **Fixture: `memoria_join_box_estimate`.** A three-source chain: Big (a vector of 100000 values with statistics (val)) ⋈ Small (1000) ⋈ Tag (3000). The filter on `Big.val` is a box that no exact reporter answers.
  - The model, `sandbox/r113/join3_model.py`, gives the sizes, the costs of the four admissible orders (printed sorted, since their numbering is the planner's), a check that the chosen order is the cheapest, and the rows.
  - At 1% of Big, n is 1000 and the cheapest cost is 119000, starting from Big or Small. Unfiltered, n is 100000 and the cheapest is 713000, starting from Tag.
  - `>`/`<` bounds give the same estimate as the `>=`/`<=` box.
  - Control: with the estimate branch disabled the fixture fails (Big priced at 100000 for every box).
  - The planned trace-diff gate was not added: the fixture asserts the measured sizes and costs, which the trace only names.
- **Found and fixed on the way (its own commit).** `order by` was an O(n²) insertion sort in the generated code: the fixture's two 60000-row answers took 17 s each. It is now a bottom-up merge sort of a permutation, with the same total comparison, so the result is the same; `join_order_gate.sh`'s sensor was re-aimed.
- **Budget.** `wql` 128 lines of code against about 120. Emitter +73 for the source forms and the reporter fns. Compiler: main's 40028876e. ABI preserving.

## R12 detail (ACCEPTED, User «согласен, пиши R12: статистика для ordered_map», «согласен, начинай R12»): the R11 statistic on an ordered map

What exists after R11:
- The statistic: `statistics (c…)` is judged by Canon (`cv_vocab`), rides the facts, the MIR and the CFG document, and is emitted by `emit_btvec_statistics`. The vector family only; Canon refuses it on any other kind (`statistics_kind`).
- The planner side is generic. Any source that declares `estimate <rel>(c…) = fn` has a box over those columns priced by the point estimate (R11.3, `pw_estimate_call`). The planner needs no change for a map.
- A container's parts survive a change of its root: `ctr_publish_meta_static` copies the parts record from the old root (R8.2). This holds for a map as for the vector.
- An ordered map's source is `entry(key, val)`, with exact `op entry.key eq/ge/le` producers and a `size`. It has **no count reporter**: a key range is priced at the whole map's size today. So for a map the statistic helps on the key too, not only on the value.

The families, and which take a statistic:
- The fixed-width map (`emit_cow_map`, an FSE leaf: an integer key and an integer value, or a unit value as Canon's set): **yes**, over `key` and `val` (a unit value: `key` only).
- A `str` key or a VLE (`value unbounded`) value: **no**, since a byte string has no order-preserving u64 key. Refused by name.
- A tuple key (R7.2, `emit_rowkey_source`): **no** in this row. The rel's `key` is one column of a tuple type; using the components as statistic columns needs a planner bound on `x.key.0`, which `pw_conj_bound` does not read (OQ46).
- A DView key (R5b) and a multimap (BTFL): **no**. Their rels are not `entry(key, val)` over integers (OQ47).
- Float columns: **no** in this row (OQ48).

Proposed rows, each a commit with its fixtures:
- **R12.1: Canon.**
  - `statistics_kind` admits `kind ordered_map` beside `vector`.
  - The columns are judged against the map's rel `entry(key, val)` (`statistics_column`), each an integer (`statistics_type`).
  - New refusals, each with its reason: a `str` key, an unbounded value, a tuple key, a statistic on `val` of a unit (set) map.
  - The map's CFG document carries `statistics`, the factory rebuilds the spec from it, and the MIR re-derives it (R2).
- **R12.2: the family.**
  - `emit_btvec_statistics` becomes one emitter for both kinds, parameterized by the rel's column names, their types and the batch accessors (`pos_at`/`val_at` for the vector, `key_at`/`val_at` for the map).
  - The surface is the same: `analyze()`, `estimate(lo, hi, …)`, `quantile_<col>`, and parts with roles 2 and 3. The map has no node sizes on its handle, so the statistic's nodes take the store's defaults.
  - The map's source impl declares `estimate entry(#c…) = __ctr_est_N` (the antiquote of ad1c05ad4), in one form per column count.
- **Fixtures, expectations written first.** The oracle is the nested-dict model of R11, over the same keys.
  - `memoria_map_statistics` is an i64-keyed map with u32 values correlated with the key.
    - The estimate before `analyze()` is (0, size, size).
    - Boxes: a key range, a value box, an off-diagonal box, and an empty box.
    - Quantiles of both columns.
    - Stale after inserts and removes (OQ43). After `analyze()` again, it is fresh.
    - A reopened handle reads the same parts.
    - A set (unit value) with `statistics (key)`.
  - `memoria_join_map_estimate`: a map of 100000 entries joined with a hand-written source. A key range of 1% moves the map to the cheapest order, which today's whole-size pricing does not do. The sizes, the sorted costs and the rows come from the model.
  - Fail fixtures: a statistic on a `str`-keyed map, on an unbounded value, on a tuple-keyed map, and on `val` of a set.
  - Controls: a changed expectation fails the run, and the join fixture fails with the map's `estimate` member removed.

Budget, declared before the code:
- R12.1: Canon about 40.
- R12.2: emitter about 120 (the shared emitter's parameters, the map's batch scan, the impl forms).
- `wql` 0. Compiler 0: the clause, the member and the antiquote exist.
- Fixtures and the model about 250.

An overrun past 1.5× of a row is reported before the row's commit. If a compiler change turns out to be needed, I stop and report before writing it. ABI: preserving (generic fns and generated families only).

Open questions:
- **OQ46** (proposed: later, on a use): a tuple key's components as statistic columns (`statistics (key.0, key.1)`), the classic multi-column statistic. It needs the planner to read a bound on `x.key.0` (`pw_conj_bound` reads a bare column) and the R7 key codec's per-component order.
- **OQ47** (proposed: later): multimap (BTFL) streams and DView keys. Their rels are not two integer columns.
- **OQ48** (proposed: later): float columns. An order-preserving u64 key exists (`f64_data_key`'s order: NaNs last, −0.0 = +0.0). The planner's bound literals for floats and the quantile's inverse map would come with it.
- **OQ49** (proposed: no, recorded): an exact count reporter for a map's key range. A b+tree with a `count` measure answers it in two descents. That is a different row, a measure on the map family, and it would outrank the estimate exactly as the vector's reporter does (R11.3's preference).

R12.1 as landed (Canon, 38 lines against about 40):
- `cv_vocab` admits `kind ordered_map`. The map's columns are `key` and `val`, typed from the entry; the vector's stay `pos` and `val`. The type message now lists the integer types, and the kind message names both kinds.
- The four refusals fall out of the type check, with no separate rule: a `str` key, an unbounded (`Vec<u8>`) value, a tuple key and a unit value are each a column that is not an integer. Each has a fail fixture whose message names the column and its type.
- `container_statistics_kind_fail` now uses a `kind sequence`, since a map is admitted. `container_statistics_clause` declares the clause on a map (key, val) and on a set (key).
- Found while doing it: container_item has **two** spec-from-CFG builders, the factory's spec and the MIR's `full` spec. Both must carry `|statistics=`, otherwise the R2 check ("MIR does not re-derive the CFG") fires on the first `create_ctr` of a map with the clause. The map's CFG document gets a text form when the clause is present, as the vector's does.

R12.2 as landed (emitter, +83 −18 against about 120):
- `emit_btvec_statistics` is now `emit_ctr_statistics`, one emitter for both kinds. It takes the rel's two columns (name, type and batch accessor: `pos`/`i64`/`pos_at` and `val`/`val_at` for the vector; `key`/`key_at` and `val`/`val_at` for the map) and the node sizes. The vector passes its handle's sizes; the map handle has none, so it passes the store's defaults as literals. The free fn `__ctr_est_N` takes the bounds in the rel's column order and reorders them when the declaration does not follow it.
- `emit_cow_map` takes the statistics list. A map that declares it gets an `OrderedMapSource` impl with `estimate entry(#e0)` or `estimate entry(key, val)`; without it, the impl is unchanged. A tuple key's `{N}Raw` family gets none (Canon refuses the clause there).
- The fixtures' text is the models' output (`sandbox/r122/mstat_model.py`, `joinmap_model.py`), written before the code, and matched on the first run.
  - `memoria_map_statistics`: 30000 i64→u32 entries and a 10000-key u64 set. After 1000 removes and 500 inserts, the stale lines are printed and not judged (OQ43). After `analyze()` again, they are judged.
  - `memoria_join_map_estimate`: Big is priced at 995 for a 1% key range, 586 for a value range and 58 for both, against 100000 before. The chosen order is the least in every case. The unfiltered case keeps 100000.
- Controls: a changed expectation fails the run. With the map's `estimate` member removed, Big is priced at 100000 in every case, and the join fixture fails.
- Two quote findings, sent to main, with workarounds here:
  - An antiquoted method name in call position (`bt.#acc(i)`) is read as a field read. Here the call was built with `parse_expr` instead. Main fixed it in 7830f6913, and the emitter now uses `bt.#ac0(i)`.
  - A `parse_expr` of a comma list (`"a, b"`) yields an empty blob. The enclosing `quote_item!` was then dropped without an error: the only trace was the log line `blob[0] empty`, and the build stayed green until a caller looked for the dropped methods. Since 7830f6913 a failed parse or splice is a compile error.


## R13 detail (User «согласен, пиши R13: OQ49»; «согласен, начинай R13»; LANDED): an exact key-range count on the ordered map

What exists:
- The fixed-width map's b+tree already carries subtree counts. `seek(i)` lands by ordinal, and `rank_of(key)` is one descent that returns the number of entries before `key` (`bt_descend_rank`). So OQ49 needs **no new measure**: the count of keys in [lo, hi] is `rank_of(hi + 1) − rank_of(lo)`, two descents with no rows. At hi = the key type's maximum, the upper term is `size()`.
- The planner reads a keyless reporter `agg <rel> count = f exact` (R9.3b) for two things:
  - a `count()` query answered exactly (`plan_agg_reporter`);
  - a join position's filtered size (R11.0). R11.3's preference applies here: a reporter that takes every conjunct first, then the estimate, then a partial reporter.
- The map's source declares `order entry = key`, so a key bound is a bound on the order column, the one a keyless reporter takes.
- The gap: `pw_reporter_call` writes the bounds as **i64** (defaults i64::MIN/MAX, `+ 1i64` for a strict bound, and the at-the-end guard against i64's ends). Every reporter so far is over an i64 order column (`pos`, a tree's child id). A map's key is any integer type.

Proposed rows, each a commit with its fixtures:
- **R13.1: wql.** `pw_reporter_call` types the order-column bounds by the column's declared type (`relc_ty`):
  - the defaults come from `pw_ty_bound`;
  - a strict step is `+ 1<ty>` / `- 1<ty>`;
  - the guard compares with that type's ends.
  - For an i64 column the generated code is the same up to parentheses, so sequence, vector and tree reporters do not change.
- **R13.2: the family.**
  - `emit_cow_map` emits `__ctr_kcount_N(c, lo: K, hi: K) -> u64`: 0 when lo > hi; else `rank_of(lo)` against `rank_of(hi + 1)`, or `size()` at K::MAX.
  - Every fixed-width map's `OrderedMapSource` impl declares `agg entry count = __ctr_kcount_N exact`, with or without `statistics`.
  - Out of scope: a VLE value (no `rank_of` on that arm today), a `str` key (no source projection yet, M4b), a tuple key (its source is `emit_rowkey_source`; with OQ46) and DView.
- **Behaviour change, on purpose.** Today every fixed-width map is priced at its whole size whatever its key filter. After R13.2 its key-range position is priced by the exact count, and a `count()` over a key range becomes one reporter call instead of a fold. A fixture whose output depends on the join order (rows without an `order by`) can see its row order change. Each such case is read and classified before any expectation is touched.
- **Fixtures, expectations written first** (an independent Python model: a sorted list and `bisect`):
  - `memoria_map_key_count`: an i64-keyed map with negative keys and a u64-keyed set reaching u64::MAX.
    - `count()` under `>=`, `>`, `<=`, `<`, `==`, both bounds, an empty range, no filter, a strict bound at each end of both types, and a key absent from the map.
    - Each count is checked against a walk.
    - The plan trace names `count reporter`.
  - `memoria_join_map_estimate`: the key-range case becomes the exact 1000 (was the estimate's 995). The key-and-value box stays priced by the estimate (the reporter takes only the key conjuncts).
  - A map without `statistics` in a join: a 1% key range priced exactly, which before R13 was 100000.
  - Controls:
    - with the `agg` member removed, the trace loses `count reporter` and the join prices go back to 100000;
    - a changed expectation fails the run.

Budget, declared before the code:
- R13.1: `wql` about 30.
- R13.2: emitter about 30.
- Compiler 0: a keyless `agg` is generic over the source trait. If an `OrderedMapSource` refuses it, I stop and report.
- Fixtures and the model about 200.

An overrun past 1.5× of a row is reported before the row's commit. ABI: preserving (generated families only).

Open questions:
- **OQ50** (proposed: later): a keyed count over a multimap (BTFL), i.e. `count()` under `key ==`, as the values of one key. Its rel is not `entry(key, val)` (OQ47). Closed by R14: `key ==` is a one-key range of the same reporter (`memoria_multimap_key_count`, `c_eq`).
- **OQ51** (proposed: no, recorded): a count reporter that also takes a value bound. A b+tree keyed by `key` cannot count by `val` without a scan. That is the estimate's job (R12), and the preference already routes it there.

R13.1 as landed (wql, +15 −6 against about 30): `pw_reporter_call` reads the order column's type from the rel's columns and takes the defaults, the strict step and the end guards from `pw_ty_bound`; a non-integer order column gets no reporter call. An i64 column generates the same text up to the parentheses of the lower default. Fixture `memoria_map_key_count` (37 answers, each against a walk; model `sandbox/r13/kcount_model.py`), green before the reporter by the fold.

R13.2 as landed (emitter +56 against about 30, past 1.5×, reported before the commit; wql +12):
- `__ctr_kcount_N(c, lo, hi)` on the fixed-width arm: two `rank_of` descents, `size()` at `sum_key_max`; a non-integer key (bool) counts `rank_of(hi) + find(hi)`. It is declared `agg entry count = … exact` in all three `OrderedMapSource` impls (no statistic, a one-column and a two-column statistic).
- The overrun: a tuple key's `{N}Raw` goes through the same arm with a byte key. It gets its own impl without the `agg` member (17 lines), since its source is the row surface's (`emit_rowkey_source`) and a count over the raw bytes would be unused.
- A neighbour closed in the same commit: `pw_conj_bound` read a negative literal bound (`r.key >= -3500i64`) as no bound, because the parser gives `Un(NEG, Lit)`. It now takes a negated non-negative integer literal on a signed column. This is shared by every reporter and estimate call; before, such a `count()` fell back to a fold.
- Correction to the detail above: `memoria_join_map_estimate` does **not** change. Every one of its four cases carries a value conjunct, so the strict reporter refuses, the estimate prices it, and 995 stays. Exact key-range pricing is shown by a new fixture, `memoria_join_map_count`: Plain, 100000 entries, no statistic. A 1% range at either end prices 1000 (closed) and 1001 (open), the whole range 100000. All four were 100000 before. Model `sandbox/r13/joincount_model.py`; its rows equal the pre-R13 run.
- Gate `logos_09_seq_access_path` takes the map fixture as its fifth argument. It requires 17 `count by reporter on __ctr_kcount_` and no map range producer.
- Controls:
  - with the three `agg` members removed, the trace has 0 reporter calls and the join prices are 100000 again;
  - a changed expectation (`u64 eq max: 2`) fails the run.
- No existing expectation moved. ABI unchanged (generated families and private wql fns only).

## R14 detail (PROPOSED, User «согласен» after R13): an exact key-range count on the multimap

What exists:
- The BTFL multimap (`kind multimap`, two streams, u64 key and u64 value) projects `rel entry(key, val)`, one row per (key, value) pair. Its source declares `op entry.key eq/ge/le … exact` and `size entry`. It declares no `order` and no `agg`.
- The family already computes the row count of a key prefix without reading rows. `__ctr_mmbefore_N(h, r)` gives the values before the key of rank `r` with one `btfl_select` on the key stream and one `btfl_rank_at` on the value stream; `seek_key(k)` gives a key's rank and whether it is present. The `ge`/`le` walks use them for their sizes (`SizedStream`).
- The rows arrive in key order, and every producer's type is `OrderedBy<u64>`. Only the declaration is missing.
- R13 made the reporter call typed by the order column, and the key is u64. So **wql needs no change**.

Proposed: one row, one commit with its fixtures.
- **R14.1: the family (emitter, about 25 lines).**
  - `__mm_kcount_N(c, lo: u64, hi: u64) -> u64`: 0 when lo > hi. Otherwise `before(e) − before(r0)`, where `r0` is `seek_key(lo).rank` and `e` is `seek_key(hi).rank`, plus 1 when `hi` is present. That is two key seeks and two select+rank pairs, with no rows read.
  - The source declares `order entry = key;` and `agg entry count = __mm_kcount_N exact;`. `count()` under `key ==` is the number of values of that key (OQ50), and a range is the rows in it.
- **Behaviour change, on purpose**, classified before any expectation is touched:
  - a key-filtered `count()` over a multimap becomes one reporter call;
  - a join prices a multimap's key range exactly;
  - with an `order` fact, a multimap can be a merge-join side and can have `order by key` elided.
- **The first order fact on a non-unique column.** Every `order` so far is unique (`pos`, `child`, a map's `key`). Two checks:
  - the merge step keeps the current key's run (`__mr`/`__mk`) and replays it for a repeated base key, so duplicates on both sides look handled; a fixture checks it;
  - an elided `order by key` keeps the stream's order within a key (whatever order the BTFL stores a key's values in), and a sort keeps it only if stable; a moved tie order would show as a changed expectation, and is classified rather than re-blessed.
- **Fixtures, expectations written first** (an independent Python model: the sorted (key, value) list and `bisect`):
  - `memoria_multimap_key_count`: keys with 0..6 values each (k has k % 7 values), key 0 and u64::MAX present. `count()` under `==` (present, absent, a key with 1 and with 6 values), `>=`, `>`, `<=`, `<`, both bounds, an empty range, no filter, and a strict bound at each end. Each count is checked against a walk, and the plan trace names the reporter.
  - `memoria_multimap_merge_dup`: multimap ⋈ multimap on `key`, both sides with repeated keys, the rows checked by comprehension and the trace naming the merge step. If the merge is not chosen, the fixture states which rule declined.
  - The `logos_09_seq_access_path` gate counts the multimap's reporter calls.
  - Controls:
    - without the `agg` member, the counts fold;
    - without `order`, the trace loses both the reporter (no order column for the bounds) and the merge;
    - a changed expectation fails the run.

Budget, declared before the code:
- R14.1: emitter about 25.
- wql 0. Compiler 0; if either is needed, I stop and report.
- Fixtures and models about 250.

An overrun past 1.5× is reported before the commit. ABI: preserving (a generated family only).

Open questions:
- **OQ52** (proposed: no): a value-bound count over a multimap. If a key's values are kept sorted inside its run (not yet checked), `key == k && val in [a, b]` is two searches inside the run. It waits for a use. OQ51's answer for maps (the estimate's job) would not carry over, because here it could be exact.
- **OQ53** (proposed: later, with OQ47): `statistics` on a multimap. Its columns are integers, but the estimate's box would need the R11 statistic built from the pair walk.

R14.1 as landed (emitter +12 against about 25; wql 0, compiler 0):
- The fn is `__ctr_mmkcount_N` (the family's `__ctr_mm` prefix, not `__mm_kcount_N` as written above): 0 when `lo > hi`, else `__ctr_mmbefore_N(e) − __ctr_mmbefore_N(seek_key(lo).rank)` with `e = seek_key(hi).rank + found`. `OrderedMapSource<u64, u64>` declares `order entry = key;` and `agg entry count = … exact`. ABI unchanged.
- `memoria_multimap_key_count`: 28 answers (8 deems: none, `==`, `>=`, `>`, `<=`, `<`, a closed and an open range, at 0 and u64::MAX, a key with 0 values, an absent key), each against a walk of the inserted (key, value count) list. All 8 deems go by the reporter, including the unfiltered count.
- `memoria_multimap_merge_dup`: A ⋈ B on `key`, both sides with repeated keys (600 rows over 120 keys). Every row is checked against the rule, no (x, y) pair repeats, and the count equals Σ |A(k)|·|B(k)| by point lookups. The planner picks the merge join, and the `__mr` run replay gives the full cross product per key. The same fixture has `sorted`, `order by key` over one multimap: the sort is elided, and a key's values still come in ascending stored order (800 rows strictly ascending by (key, value)). No existing query ordered a multimap, so this is the only witness of the elision.
- Model `sandbox/r14/mm_model.py` (sorted rows and bisect; the join by comprehension); expectations written before the first run.
- Gate `logos_09_seq_access_path` takes both as its sixth and seventh arguments: 8 `count by reporter on __ctr_mmkcount_`, no multimap range producer under a count, one `merge join` on the pair, one elided sort.
- Controls:
  - without `agg`: the gate fails, the counts fold over `__ctr_mm(at|from|upto)_`, and the answers stay the same;
  - without `order`: the merge join is gone (hash join) and the ranged counts lose the reporter; a changed expectation (`eq 6000: 5`) fails the run.
- Finding from the `order` control, recorded as OQ54: with `agg entry count` and no `order`, the unfiltered count still takes the reporter, but `pw_reporter_call` defaults the bound type to i64, and the call does not compile against a u64 reporter ("expected u64, got i64"). It fails loudly at compile time, and no shipped family declares `agg` without `order`.
- No existing expectation moved over `/memoria_|canon_|deem_|wql_/` (626). Door census: +1 door (`sorted`), named in CLAUSE 4.

Open questions (R14):
- **OQ54** (proposed: refuse it in the source checker, with a wql row): a keyless `agg … count` with no `order` declared. A source without an order column has nothing to type the reporter's bounds by. Either the source trait refuses the declaration or the reporter call is not offered. Today it is an ICE-free compile error in the generated query.

## R15 detail (PROPOSED): no keyless count reporter without an order column (OQ54)

What exists:
- `pw_reporter_call` types a keyless reporter's bounds by the source's order column (R13.1). When the source declares no `order`, it falls back to i64 bounds (`i64::MIN`, `i64::MAX`), and with no order column it takes no conjunct as a bound, so only the unfiltered `count()` reaches the reporter.
- Every keyless `agg … count` in stdlib also declares `order`: the vector (`order row = pos`), the sequence (`pos`), the tree and labelled tree (`child`), the map and the multimap (`key`). The fallback is reached only by a source written by hand, or by an emitter that drops `order`. The R14 control did that, and the generated query failed to compile with "expected u64, got i64".
- A keyless reporter counts a range of the order column. Without that column the declaration has no meaning to the planner, and the i64 range is a guess at the reporter's parameter type.

Proposed, one row:
- **R15.1 (wql, about 5 lines):** `pw_reporter_call` returns no call when the rel has no order column; the i64 fallback goes away. The count is then folded over the scan, so the answer is unchanged and only the plan changes. A keyed reporter (`agg rel.col count`) is not touched; its bound is the keyed column.
- Not proposed: refusing the declaration in the source checker. That is a compiler change, and it would turn a source that answers correctly (by fold) into a compile error. If the refusal is wanted, it is a separate row for main's session.
- **Fixture, expectation written first:** `deem_source_count_no_order`, a hand-written `PositionalSource`-shaped source over a `Vec<u64>` that declares `rel`, `size` and a keyless `agg row count` over u64 bounds, but no `order`. The unfiltered `count()` answers the row count and the trace shows a fold, not `count by reporter`. Before R15.1 it does not compile; that run is recorded as the red.
- Control: restoring the fallback makes the fixture fail to compile again.

Budget, declared before the code: wql about 5, fixture about 60, compiler 0. ABI: preserving (a private wql fn).

R15.1 as landed (wql +3 −1 against about 5; fixture 47 lines against about 60; compiler 0; ABI unchanged):
- `pw_reporter_call` returns no call when the rel has no order column. The i64 default is kept only for an order column whose name is not among the rel's columns, which no source produces.
- The red before the fix: `deem_source_count_no_order` failed to compile with "call to 'no_count' arg 2: expected u64, got i64". After it, both counts fold over the scan (500 and 300). The reporter answers 999, so a call to it would show in the output.
- Gate `logos_09_seq_access_path` takes the fixture as its eighth argument: 0 `count by reporter`, 2 scans. The `count reporter on *` trace line still appears; it lists the declaration and is not a call.
- Controls: with the fallback restored, both the fixture and the gate fail (compile error); a changed expectation (`all: 999`) fails the run.
- Census: the fixture is in the glob half (`deem_` name). The plan-ground census re-derived +2 on each of query output, `already a buffer`, group frame, accumulator, refused door and the `aggregate` first reason, and 304 → 305 fixtures. No door.

## R16 detail (ACCEPTED, User «согласен, начинай R16»; OQ55 as proposed): the R11 statistic on the multimap (OQ53)

What exists after R14/R15:
- The multimap's source is `entry(key, val)`. It has two u64 columns and `order entry = key`, and its exact key-range reporter is R14's `agg entry count`. A `count()` and a join position filtered on `key` alone are priced exactly.
- A filter with a `val` conjunct is not priced. The strict reporter refuses it (it takes only the key), and the multimap declares no `estimate`, so the position is priced at its whole size (R13's preference: an exact reporter that takes every conjunct, then the estimate, then a partial reporter).
- The statistic itself is generic. `emit_ctr_statistics` (R12.2) takes the rel's two columns with their types and batch accessors, plus node sizes. It emits `analyze()`, `estimate`, `quantile_<col>` and parts with roles 2 and 3, and the estimate member `__ctr_est_N`. The planner side (`pw_estimate_call`) needs no change.
- What the multimap lacks:
  - **The scan.** `analyze()` reads `self.leaf_batches()` and calls `bt.key_at(i)` / `bt.val_at(i)` on a batch. The multimap's producer is the pair walk, whose batch is a `&[(u64, u64)]` slice: there is no `leaf_batches` and no accessor methods.
  - **Canon.** `cv_vocab` admits only `kind vector` and `kind ordered_map`, and takes the column types from the entry's columns. A multimap declares two streams, and its rel's columns are fixed by the family (both u64).
  - **The spec.** R12 found two spec-from-CFG builders (the factory's and the MIR's `full`), and both must carry `|statistics=`. The multimap has its own CFG document (`emit_cfg_doc_multimap`), which does not carry the clause yet.

Proposed: two rows, each a commit with its fixtures.
- **R16.1: Canon (about 20).**
  - `statistics` admits `kind multimap`. Its columns are judged against `entry(key, val)`, and both are u64 by the family, so the only refusal is an unknown column name.
  - The multimap's CFG document carries `statistics`, the factory and the MIR spec carry `|statistics=`, and the R2 check holds.
  - Fail fixture: `statistics (pos)` on a multimap ("not a column of the multimap's rel `entry(key, val)`"). `container_statistics_kind_fail` keeps its `kind sequence`.
- **R16.2: the family (about 60).**
  - A batch adapter for the pair walk: `{N}PairBatches`, with `next_batch()` handing out a view with `len()`, `key_at(i)` and `val_at(i)` over the walk's `(u64, u64)` window, and `leaf_batches()` on the handle. `emit_ctr_statistics` is called unchanged with (`key`, `u64`, `key_at`, `val`, `u64`, `val_at`) and the store's default node sizes, as the map does.
  - `size()` on the handle is the row count (`count(1)`), which the statistic's "(0, size, size) before analyze()" uses.
  - The source impl gets `estimate entry(#e0)` or `estimate entry(key, val)` beside R14's `order` and `agg`. A multimap without `statistics` is unchanged.
  - If `emit_ctr_statistics` needs a change beyond its parameters (for example a batch that is not a method receiver), I report it before the commit.
- **Fixtures, expectations written first.** The oracle is R11's nested-dict model (`sandbox/r11/zhist_model_lib.py`: a recursive partition with no sort, LOUDS or BFS ids). True counts are by brute force, and every estimate is checked to lie in its [lo, hi].
  - `memoria_multimap_statistics`: 3000 keys, key k with k % 7 values correlated with k.
    - The estimate before `analyze()` is (0, size, size).
    - Boxes: a key range, a value box, both, and an empty box. Quantiles of both columns.
    - Stale after inserts and removes, printed and not judged (OQ43); fresh after `analyze()` again.
    - A reopened handle reads the same parts.
    - A `statistics (key)` multimap.
  - `memoria_join_multimap_estimate`: a 100000-row multimap joined with a hand-written source.
    - A value range moves the multimap to its estimated size, where today it is priced at the whole size, and the chosen order follows.
    - A key-only range stays priced exactly by R14's reporter (the preference), and the unfiltered case keeps the whole size.
    - Sizes, sorted costs and rows come from the model.
  - Controls: a changed expectation fails the run, and with the `estimate` member removed the value-range prices go back to the whole size.

Budget, declared before the code:
- R16.1: Canon about 20.
- R16.2: emitter about 60.
- wql 0. Compiler 0; if either is needed, I stop and report.
- Fixtures and models about 300.

An overrun past 1.5× of a row is reported before its commit. ABI: preserving (generated families only).

Open questions:
- **OQ55** (proposed: no, recorded): an exact count of `key == k && val in [a, b]`. It needs a key's values to be sorted inside its run, which is not yet checked (OQ52). With the statistic, the estimate prices it, and R13's preference keeps the order "exact if it takes every conjunct, else estimate".

### R16.1 as landed
- Canon, +21 (budget 20):
  - `cv_vocab` admits `kind multimap`, judged against `entry(key, val)` with the two streams' first columns' types.
  - MIR keeps the multimap's statistic and its CFG text carries it.
  - `emit_cfg_doc_multimap` writes `statistics` into the document, and the factory's multimap spec carries `|statistics=`.
  - For a multimap, the MIR side of the R2 check reads the factory's spec (`cfg_mir`), so one builder covers both.
- The kind refusal now names the three kinds. `container_statistics_kind_fail.expected` is updated, and the new `container_statistics_multimap_col_fail` covers `statistics (pos)`.
- Control: with the factory's `|statistics=` line removed, a multimap with `statistics (key, val)` that is instantiated stops at the R2 ICE ("Canon's MIR does not re-derive the CFG document"). An uninstantiated declaration never reaches the factory (ADR 0046), so the control has to instantiate it.

### R16.2 as landed
- Family, `container_item.logos` +93/−9 (net +84; budget 60, so 1.4×, under the 1.5× report line). The overrun is the source impl: a quote cannot splice an optional `estimate` member, so the impl comes in three forms (none, one column, two columns), 28 lines, as the map's does.
  - `{N}PairView` (`len`/`key_at`/`val_at` over a copied window) and `{N}PairBatches` over the pair walk.
  - `leaf_batches()`, and `size()` = `count(1)`, the row count.
  - The source impl declares `estimate entry(c)` or `estimate entry(key, val)` when a statistic is declared.
  - The dispatch calls `emit_ctr_statistics` unchanged with (`key`, `u64`, `key_at`, `val`, `u64`, `val_at`) and the store's node sizes.
  - wql 0, compiler 0.
- Fixtures, expectations from the models before the code:
  - `memoria_multimap_statistics` (`sandbox/r16/mmstat_model.py`): before analyze, four boxes plus empty, quantiles of both columns, stale and again, reopened, the row count, and a one-column `Mk`.
  - `memoria_join_multimap_estimate` (`sandbox/r16/joinmm_model.py`): three `boxed` cases are priced by the estimate; two `keyed` cases are priced exactly by R14's reporter, and each line prints the estimate it did not use (2500 vs 2495, 25000 vs 24991); `plain` is priced at 100000.
- Controls:
  - A changed expectation fails both fixtures.
  - With the two-column `estimate` member removed, the value box goes back to 100000, and key+value to the partial key reporter's 25000 (R13's preference).
- Found on the way: a hazard that is not a defect of this row. `Ident::new(s)` keeps `s`'s pointer and has no lifetime, so `Ident::new(bf_name(..).as_str())` compiles and dangles. My first draft did that, and the planner printed the estimate member as `D4}   t_Hs…`. Fixed by binding the String. A grep of stdlib for `Ident::new(<call>(..).as_str())` finds no other site.
- **OQ56** (recorded, not decided): the multimap handle now has an inherent `size()` that counts rows (`count(1)`), while its `Ctr::size()` (the uniform plane, `&dyn Ctr`) counts keys (`count(0)`). An ordered map's two agree. Proposed: make `Ctr::size` count rows too, in a row of its own, after a census of its `dyn Ctr` callers (one today, `memoria_example_multimap`'s `report`). Superseded by R17, which checks the C++ floor and proposes the opposite.

## R17 detail (ACCEPTED, User «согласен»; LANDED): one meaning for the multimap's `size()` (OQ56)

**Defect.** R16.2 put an inherent `size()` that counts rows (`count(1)`) on the multimap handle, but only when a `statistics` clause is declared, because `emit_ctr_statistics` calls `self.size()` for the population size before `analyze()` (`zh_est`). Without the clause, `h.size()` resolves to `Ctr::size`, which counts keys (`count(0)`). So the same call on the same family returns keys or rows depending on a clause about planner statistics. OQ56 recorded the split as a mismatch between two surfaces. It is worse than that: one surface, and its meaning depends on an unrelated declaration.

**The floor.** C++ Memoria's multimap `size()` (`multimap_cr_api.hpp`) returns `sizes()[0]`, the key stream's count. `Ctr::size` = keys therefore matches the floor. The R16.2 inherent `size()` is the outlier. This reverses OQ56's earlier proposal (make `Ctr::size` count rows), which was written before I checked the floor.

**Decision (proposed).**
- `size()` on a multimap counts keys on every surface: the trait (`Ctr::size`) and the handle. The stats-only inherent `size()` is deleted.
- The row count gets its own name, an inherent `rows()` = `count(1)`, emitted for every multimap, not only one with statistics. C++ exposes the same count through `sizes()[1]`; a named member reads better than an index.
- `emit_ctr_statistics` takes one more parameter, the name of the member that counts the statistic's population. The vector and ordered map pass `size` (their size is their row count). The multimap passes `rows`. No other use of `size` inside the statistic.
- The wql source's size member (`__ctr_mmsize_*`, `count(1)`) is unchanged: a join prices rows, and it already says so.

**Census of callers.**
- `dyn Ctr` over a multimap: `memoria_example_multimap` (`report`, expects the key count, `n + 60`), `memoria_dyn_boundary` (`total`, 51). Both keep their meaning.
- The inherent row-count `size()`: one caller, `memoria_multimap_statistics` (`mm rows:` line). It becomes `rows()`, and its expected value stays.

**Budget.** container_item.logos about 10 lines: the parameter and its three call sites, `self.#popm()` in `zh_est`, the `rows()` member moved out of the stats quote into the family quote, and the deleted `size()`. Fixtures: one line in `memoria_multimap_statistics`, plus a new check in the same fixture that `size()` with a statistic declared returns the key count (expected from `sandbox/r16/mmstat_model.py`, before the code). ABI: the handle is emitted at instantiation, so `abi/` may not move; if `git diff --stat abi/` shows a change, the commit carries a minor version bump.

**Control.** Restore the inherent `size()` = `count(1)` in the stats quote, and the new key-count line fails.

### R17 as landed
- `container_item.logos` +8/−6 (budget about 10).
  - The multimap family emits `rows()` = `count(1)` for every handle. The stats-only inherent `size()` is gone, so `size()` is `Ctr::size` = `count(0)`, the key count, with or without a `statistics` clause.
  - `emit_ctr_statistics` takes `popm`, the member counting the statistic's rows, used by `zh_est` before `analyze()`. The vector and ordered map pass `size`, the multimap `rows`.
  - ABI: `git diff --stat abi/` empty (the handle is emitted at instantiation). wql 0, compiler 0.
- Fixture `memoria_multimap_statistics`: `mm rows:` reads `rows()` (9027, unchanged); a new `mm keys: 3100` line reads `size()`. Expected from `sandbox/r16/mmstat_model.py` (`len(pairs)`; a key with no values stays a key, as C++ `upsert` appends the key run with no value run) before the code. By hand: 3000 keys − 100 removed + 200 inserted.
- Control: the old inherent `size()` = `count(1)` restored in the stats quote fails the fixture; reverted, it passes.
- OQ56 closed by this row.

## After R17: what is left, and why no row follows on its own
- **OQ46** (tuple-key components as statistic columns) needs `key.0` in the column lists of `statistics (…)` and `estimate <rel>(…)`. The parser takes a bare name there (`render_col_list_` reads `NAME`; the `estimate` check in `sema_collect.cpp` compares names to rel columns). That is a compiler change, so it is main's, and it still has no use.
- **OQ47** has a multimap half closed by R16; the DView-key half has no use.
- **OQ48** (float columns) falls under the float rule: recorded for User, not fixed.
- **OQ42, OQ52, OQ55** wait for a use; **OQ43, OQ45** are answered no.
- **`EQ_NLT`** (C++ `SeqOpType`): `select_fw_eq_nlt` returns the earlier of the rank-th `== s` and the rank-th `< s`. In `~/cxx/memoria` it is called only inside `core/packed` (the SSRLE sequence and the datatype buffer); no container calls it. Logos's `SeqOp` stays without it until a container needs it.

## R18 detail (ACCEPTED, User «согласен на OQ46, согласуй правку разбора с main»): a tuple key's components as statistic columns (OQ46); LANDED

**Today.** A tuple-keyed ordered map (`key: (A, B)`, R7) is the `{N}Raw` byte-key map plus a typed wrapper (`emit_rowkey_surface`) and its source (`emit_rowkey_source`: rel `entry(key, val)`, `key` one column of the tuple type, `order entry = key`, `unique entry = key`, no `estimate`, no `agg count`). Canon refuses `statistics (key)` on it (`ERR_STATISTICS_TYPE`: a statistic column is an integer; fixture `container_statistics_tuple_key_fail`). The rowkey path passes `""` as statistics and returns before the `emit_ctr_statistics` call.

**Spelling.** `statistics (key.0, key.1);` in the container, `estimate entry(key.0, key.1) = <fn>;` in the source. A column `c.N` names component `N` of column `c`. One level only.

**Parts.**
- **Compiler (main).** `rel_col` in `logos.peg` accepts `IDENT . <tuple index>` as one NAME `"c.N"`, so the statistics clause, `render_col_list_` and the persisted estimate columns carry it as text. The `estimate` member check accepts `c.N` when `c` is a rel column. Requested from main; R18 code on deem waits for it.
- **Canon** (`cv_vocab`'s statistics check). On an ordered map whose key is a tuple: `key.N` is admitted when `N` is below the arity and component `N` is an integer type. Refusals, each with its own message: `key.N` on a non-tuple key; `N` out of range; a non-integer component. `val` keeps its R12 rule. Bare `key` on a tuple key keeps its refusal. At most two columns (the statistic takes two).
- **Family.** The rowkey path passes the statistics on. The wrapper gets the members the statistic reads (`ms()`, `ctr_id` access, `leaf_batches()` over the raw map's walk with per-component accessors `key<N>_at(i)` that decode the key once per row), then `emit_ctr_statistics` with those accessors and the component types, `popm = size`. The source impl declares `estimate entry(key.0[, key.1])` when a statistic is declared, in the same three forms as the map's.
- **Planner** (`plan_walker.logos`). `pw_conj_bound` reads `x.c.N` (a field of a field) as column `c` component `N`, typed by the tuple's component `N`; `pw_estimate_call` matches an estimate column `c.N` to it. A component bound never reaches a reporter or an access path in this row: `op entry.key` stays a whole-key operation.

**Not in this row.** A key-prefix range as an access path (`key.0 == a` as a range over the byte order) is a separate question (OQ57, recorded): the statistic prices it, but the scan stays a scan.

**Budget.** Canon 25, family 50, planner 45: about 120 code lines on deem, excluding main's part. Fixtures, expected from a model before the code:
- `memoria_map_tuple_key_statistics`: a `(i64, u64)`-keyed map, estimates over component boxes against brute force, quantiles of both components, before and after `analyze()`.
- `deem_join_tuple_key_estimate`: a join whose size for a tuple-keyed source is priced by the component estimate (trace `size from box estimate`), and the unpriced control without the clause.
- `container_statistics_tuple_component_fail` (+ two more refusals in the same family of fixtures).

**Controls.** Drop the `estimate` member: the join's size goes back to the full row count. Swap the component accessors: the estimate fixture fails.

### R18 as landed
- **Compiler (main), three commits.** 61234d12d: `rel_col` takes `c.N`, read as the text `c.N` by the statistics clause, `render_col_list_` and the `estimate` check. 99c1b7795: a Writ literal's `<type:T>` takes any `type_ref`, so a tuple key can be written in a cfg document. 12350d0e9: the `estimate` check reads a trait-parameter column at the impl's trait argument (`K` → `(i64, u64)`). The second and third were found by this row's fixtures, not foreseen in the detail.
- **Deem, +222/−32 in stdlib (net 190, 15 of them comments; budget 120, so 1.58×, reported before the commit).** Without the comments and the neighbour below, about 163 lines (1.36×). The overrun:
  - the source impl in three forms (no estimate, one column, two columns), as for the map and the multimap;
  - per-component batch accessors `key_N_at`, and `leaf_batches()` on the wrapper;
  - `emit_ctr_statistics` gained `hs`, the store handle expression (`self`, or `self.raw` under the tuple-key wrapper); its 8 `ms()` and 6 `ctr_id` reads go through it;
  - `quantile_key_N` names (`.` → `_`), written with a byte loop because `String::replace` added an ABI symbol;
  - the cfg document of a tuple key holding `str` (its own text branch) carries `statistics` too.
  - Canon 12, spec helpers 26 (`cf_parse_index`, `ty_tuple_comp`), planner 48 (`pw_conj_bound_c`, `pw_field_comp`, `pw_col_is`; the old `pw_conj_bound` refuses a component, so reporters and access paths are unchanged).
- **Neighbour fixed in the same commit** (`rexpr_walk.logos`, `base_only_conjunct`). A conjunct over a nested path (`x.key.0`) was judged "base only", because `root_ident_name` of the base `x.key` is "". So it was hoisted to the outer loop of a join where `x` is not bound, and the query did not compile ("undefined variable 'x'"). This was so before R18 too: same failure with the HEAD planner and no statistic. The fix walks the path to its root name.
- **Fixtures**, expected from models written before the code (`sandbox/r18/tkstat_model.py`, `jointk_model.py`). Both matched on the first green run.
  - `memoria_map_tuple_key_statistics`: Tk `(i64, u64)`, estimates over component boxes, quantiles of both components; Sk `(str, u32)` with `statistics (key.1)`.
  - `memoria_join_tuple_key_estimate`: the three component boxes price Big at 24710, 9998 and 2471; no filter prices it at 100000.
  - Refusals: `container_statistics_tuple_component_range_fail`, `_type_fail` (a `str` component), `container_statistics_scalar_component_fail`. main's pinned refusal `container_statistics_tuple_component_fail` is removed: Canon now admits `key.0`.
- **Controls.**
  - The two-column `estimate` member dropped: the join's boxed lines go back to n 100000 (fixture red).
  - Tk's `key_1_at` reading component 0: the estimates go wrong ("BAD" on two boxes) and so do the quantiles (fixture red).
- ABI: `git diff abi/` empty. Store ledger mem.bt 2778 → 2791 (the fixtures' calls).

## R19 detail (User «согласен, пиши OQ57»): the leading component of a tuple key as an access path (OQ57)

**Today.** A tuple-keyed ordered map's source (`emit_rowkey_source`) declares `op entry.key eq/ge/le` on the whole key only. A filter on a component (`x.key.0 == a`) is priced by the R18 statistic, but the plan scans: `plan_narrow_rel` reads the column with `pw_field_col`, which for `x.key.0` gives the name `0`, no column of the rel, so the rule is `AR_SCAN_FOREIGN`.

**Why a range.** The row codec (`rowkey.logos`) writes a tuple as its components' encodings concatenated, each prefix-free and order-preserving (fixed-width integers; a string escaped and ended by `00 00`). So with `p = row_bytes(&a)`:
- `key.0 == a` ⇔ the key's bytes start with `p` ⇔ `p <= bytes < succ(p)`;
- `key.0 >= a` ⇔ `bytes >= p`;
- `key.0 <= a` ⇔ `bytes < succ(p)`.

`succ(p)` is `p` with its trailing `FF` bytes dropped and the last byte incremented; none when `p` is all `FF` (`u64::MAX`, `i64::MAX`), and then the upper end is the end of the map. No stored key equals `succ(p)`: a stored key holds at least one more component, so it is longer than `p`. Only component 0 is a range by itself; a bound on `key.1` is a range only under an equality on `key.0` (not in this row).

**Spelling.** `op entry.key.0 eq = <fn> exact;` (and `ge`, `le`), the column written `c.N` as R18 writes it in `statistics` and `estimate`.

**Parts.**
- **Compiler (main).** `rel_op` accepts `<rel>.<c>.<N>` as the op's column, carried as the text `c.N` (as `rel_col` does since R18). Sema checks the base `c` is a column of the rel and `N` below the arity of its type, with the messages of the R18 `estimate` check. The natspec already carries the column as text. Requested from main; deem's part waits for it.
- **Codec** (`rowkey.logos`). `row_prefix_end(p: &Vec<u8>) -> Vec<u8>`: `succ(p)`, empty for none. An added symbol (ABI spec regenerated in the same commit).
- **Family.** The `{N}Raw` byte map gets `__ctr_bin_<raw>(c, lo, hi)`: the entries of `[lo, hi)`, the third walk beside `bfrom` and `bupto` (only on a tuple key's raw map). The wrapper gets three fns over component 0's type: `eq` = `bin(p, succ(p))` (`bfrom(p)` when none), `ge` = `bfrom(p)`, `le` = `bin("", succ(p))` (all rows when none). Every source impl form (plain, volume value, one- and two-column estimate) declares the three ops.
- **Planner** (`plan_walker.logos`, `plan_narrow_rel`). The column is read with `pw_field_comp`: a component `N` of column `c` looks up the op column `c.N`, typed by the tuple's component (`tuple_component_ty`); a parameter bound must have that type. The rest of the rule (cover, exactness, retiring the filter) is unchanged, so `>`/`<` take `ge`/`le` with the filter kept, as on any column.

**Not in this row.** A bound on `key.1` under `key.0 == a` (a compound prefix); component ops on a tuple-keyed set (its face has no source ops) or multimap; a component bound as a join's probe.

**Budget.** Codec 10, family 45, planner 20: about 75 code lines on deem, excluding main's part. Fixture expected from a model written before the code:
- `memoria_map_tuple_key_prefix`: Tk `(i64, u64)` and Sk `(str, u32)`; `==`, `>=`, `<=`, `>`, `<` on `key.0` with a literal and a parameter, against brute force; edges: a value absent, `i64::MIN`/`i64::MAX` (all-`FF` prefix), strings where one is a prefix of another (`"ab"` / `"abc"`), an empty string; the plan line for each query names the op, not a scan.

**Controls.** Drop the three `op entry.key.0` declarations: the plan lines go back to a scan (fixture red, rows equal). `succ(p)` = `p` (no increment): `==` and `<=` return no rows of `a` (fixture red).

### R19 as landed
- **Compiler (main), b16d62f1b.** `rel_op` takes `<rel>.<c>.<N>`; `so.col` is the text `c.N`, checked by the R18 `estimate` check (trait-parameter column included); 5 refusal fixtures and 4 admits on main's side.
- **Deem, +77 code lines in stdlib (budget 75).** Codec `row_prefix_end` (12, one added ABI symbol; additions do not move the version). Family 55: `__ctr_bin_<raw>` on a tuple key's raw map, the wrapper's `__ctr_bpeq_`/`__ctr_bpge_`/`__ctr_bple_`, and the three `op entry.key.0` lines in each of the four source impl forms. Planner 10 (`plan_narrow_rel` reads the column with `pw_field_comp`, types it with `tuple_component_ty`).
- **Side effect, recorded.** A component filter on a source without a component op now reads as its own column with no covering op (`AR_SCAN_NO_COVER`) instead of a foreign column (`AR_SCAN_FOREIGN`). The ground census gates stay green. The eq op's card is `[one key]`, the card of any `eq`; it is used only to pick among covering ops.
- **Neighbour fixed in the same commit** (`rexpr_walk.logos`, the streamed walk's state). A query parameter is re-bound once per packet from `&mut self`; a non-Copy one (`a: String`) was moved out (`let a: String = self.p_a;`, E0507), so a deem with a `String` parameter in its filter did not compile. Same failure on HEAD with no R19 code. It is now cloned when its type is not `Copy`; a `Copy` parameter's code is unchanged.
- **Fixture** `memoria_map_tuple_key_prefix`, expected from `sandbox/r19/prefix_model.py` (comparisons on component 0 by brute force, no codec), written before the code. It matched first time. 11 queries; edges `i64::MIN`, `i64::MAX` (all-`FF` prefix, no successor), absent values, `""`/`"a"`/`"ab"`/`"abc"`. The plan lines are counted in `logos_09_seq_access_path`: `==` 3, `>=`/`>` 4, `<=`/`<` 4, no scan.
- **Controls.**
  - The three `op entry.key.0` declarations dropped: the gate goes red with 11 scans, and the fixture's rows stay equal.
  - `row_prefix_end` without the increment: the fixture goes red.
- Store ledger mem.bt 2791 → 2797 (the fixture's calls).

## R20 detail (User «согласен, пиши OQ58»): a compound prefix of a tuple key as an access path (OQ58)

**Today.** R19 narrows `x.key.0 <cmp> a`. In `key.0 == a && key.1 >= b` the planner tries each conjunct alone (ADR 0026 F1), lands on R19's `key.0 eq` and keeps `key.1 >= b` as a filter over every row of `a`. The pair op of R9.3 (`op <rel>.(c1, c2) eq`, carried as `c1+c2`, taken by `plan_pair_op`) takes only two plain columns and only `eq`.

**Why one range.** With the codec of R19, `p0 = enc(a)` and `p01 = enc(a)·enc(b)` (concatenation; each encoding is prefix-free and order-preserving):
- `key.0 == a && key.1 == b` ⇔ `p01 <= bytes < succ(p01)`;
- `key.0 == a && key.1 >= b` ⇔ `p01 <= bytes < succ(p0)`;
- `key.0 == a && key.1 <= b` ⇔ `p0 <= bytes < succ(p01)`.

An empty `succ` (all-`FF` prefix) means the end of the map, as in R19.

**Spelling.** `op entry.(key.0, key.1) eq = <fn> exact;` (and `ge`, `le`): the pair of R9.3 with components as columns. On a pair, the comparison is the second column's; the first is always `==`. For `eq` this is today's meaning, so existing pair ops are unchanged.

**Parts.**
- **Compiler (main).** The pair's two columns may be components `c.N` (checked by `rel_col_bad_` as a single `op` column is since R19), and a pair takes `ge`/`le` besides `eq` (the "a column pair answers only `eq`" refusal narrows to `gt`/`lt`). The natspec column stays `c1+c2`, now e.g. `key.0+key.1`. Requested from main; deem's part waits for it.
- **Family** (`emit_rowkey_source`). Three wrapper fns over the types of components 0 and 1: `eq` = `bin(p01, succ(p01))`, `ge` = `bin(p01, succ(p0))`, `le` = `bin(p0, succ(p01))`, with `p01` the concatenation of `row_bytes(&a)` and `row_bytes(&b)`. Every source impl form declares the three ops.
- **Planner** (`plan_pair_op`). Each pair op `c1+c2 <cmp>` is a candidate when the conjuncts hold `c1 == a` and a bound `c2 <cmp2> b` that the op covers (`ap_covers`); the columns are read with components (`pw_conj_bound_c`). The narrowest candidate wins (`eq` before `ge`/`le`), exactness breaks a tie. The op is exact for the query when its comparison is the conjunct's (`>`/`<` take `ge`/`le` and keep the filter), and the filter is dropped only when the query is these two conjuncts alone, as today.

**Not in this row.** Both bounds on `key.1` under `key.0 == a` (`b1 <= key.1 <= b2`, one range with two ends): the planner takes one of them and keeps the other as a filter. Three components or more, or a prefix not starting at component 0; tuple-keyed sets and multimaps; a join probe.

**Budget.** Family 35, planner 30: about 65 code lines on deem, excluding main's part. Fixture expected from a model written before the code:
- `memoria_map_tuple_key_compound`: Tk `(i64, u64)` and Sk `(str, u32)` as in R19; `key.0 == a` with `key.1` under `==`, `>=`, `<=`, `>`, `<`, by literal and parameter, against brute force; edges: `a` absent, `b` absent, `b` at `u64::MAX` (all-`FF` `p01`), `a = i64::MAX` (all-`FF` `p0`), a string `a` that is a prefix of another (`"ab"` / `"abc"`), the empty string; the plan line for each query names the pair op.

**Controls.** Drop the three pair declarations: the plan lines go back to R19's `key.0 eq` with the `key.1` filter kept (gate red, rows equal). `ge` built as `bin(p01, succ(p01))`: `key.1 >= b` returns only `b` (fixture red).

### R20 as landed
- **Compiler (main), d8e697e3c + e30cea86e.** A pair's columns are `rel_col` nodes read by `rel_col_text_` and checked by the shared `rel_col_bad_`; a pair answers `eq`, `ge`, `le` (`gt`/`lt` refused); natspec `key.0+key.1 <cmp>`, mixed pairs (`key.0+ts`) too. e30cea86e closed an ICE in `agg <rel>.(c1, c2)` the node change opened.
- **Deem, +69 −18 code lines in stdlib (budget 65).** Family 34: `__ctr_bqeq_`/`__ctr_bqge_`/`__ctr_bqle_` (the prefix bytes are `row_bytes(&(a, b))`, the tuple codec's concatenation) and the three `op entry.(key.0, key.1)` lines in each of the four source impl forms. Planner 35 − 18: `plan_pair_op` reads both conjuncts with components (`pw_conj_bound_c`), takes a second-column bound the op covers, and chooses the narrowest pair op, exactness breaking a tie; a pair `eq` over plain columns plans as before.
- **Neighbour fixed in the same commit** (`plan_narrow_rel`, `pw_conj_bound_c`). A non-Copy query parameter given to an op as its bound was passed by value, so a filter or a streamed walk's state that read it after the call did not compile (`use of moved value: 'a'` in `sk_eq_run`, R19's `key.0 eq` under a kept filter, on HEAD before any R20 code). It is passed as `a.clone()` when its type is not `Copy`.
- **Fixture** `memoria_map_tuple_key_compound`, expected from `sandbox/r20/compound_model.py` (brute force, no codec), written before the code; it matched on HEAD through R19's op and the kept filter, and again with R20. 11 queries over 178 lines; edges `u64::MAX` and `u32::MAX` as `b` (all-`FF` tail), `(i64::MAX, u64::MAX)` (all-`FF` key, no successor), `i64::MIN`, absent `a` and `b`, `""`/`"ab"`/`"abc"`/`"abd"`. The plan lines are counted in `logos_09_seq_access_path`: `eq` 3 (exact), `ge` 4, `le` 4, none on R19's `key.0` walk, no scan.
- **Controls.**
  - The three pair declarations dropped: the gate goes red (all 11 back on `key.0`), the fixture's rows stay equal.
  - `ge` built as `[p01, succ(p01))`: the fixture goes red.
- Store ledger mem.bt 2797 → 2803. ABI unchanged (no new symbol).

## R21 detail (User «согласен, пиши OQ59»): a two-ended range as an access path (OQ59)

**Today.** An op answers one bound: `eq`, `ge` or `le` (`gt`/`lt` through `ge`/`le` and a kept filter). In `lo <= key <= hi` the planner (ADR 0026 F1, `plan_narrow_rel`) narrows by one conjunct and keeps the other as a filter, so `key >= lo` walks from `lo` to the end of the map and filters every row after `hi`. The same holds for `key.0` (R19) and for `key.1` under `key.0 == a` (R20, "Not in this row"). R13's count reporter already takes both ends; a walk does not.

**OQ59** (User: an op with two bounds): `between`, inclusive at both ends, as SQL's `BETWEEN`. The op's fn takes the two bounds after the handle: `fn(c, lo, hi)`; on a pair, `fn(c, a, b1, b2)` (the first column `==`, the second between). `lo > hi` is an empty walk, not an error. The alternative, a planner that intersects a `ge` walk with an `le` end, needs no new comparison, but the walk types have no common "stop at" face across families, and a declared op keeps the family the only one that knows its order.

**Ranges.**
- Fixed-width ordered map (`emit_cow_map`, the `kid` key form): land at `seek_key(lo)` as `ge` does; the end is the `le` end of `hi` (`seek_key(hi)`, +1 when it lands on `hi`); `endr = max(st, e)`.
- Tuple-keyed map (`emit_rowkey_source`), with `enc` = `row_bytes` and `succ` = `row_prefix_end` (empty = the end):
  - `key between`: `[enc(lo), succ(enc(hi)))`;
  - `key.0 between`: `[enc(lo), succ(enc(hi)))` over component 0;
  - `(key.0, key.1) between`: `[enc(a)·enc(b1), succ(enc(a)·enc(b2)))`.
  - `bin(p, q)` with `p >= q` (as bytes, `q` non-empty) is an empty walk; checked in the fixture, not assumed.

**Parts.**
- **Compiler (main).** `between` is a comparison of a single `op` column (plain or `c.N`) and of a pair; the op's fn takes one more bound than for `eq`/`ge`/`le`. Sema reads no other op fn's parameters (natspec carries only the return type), so the check is `between`'s alone: arity `fn(c, lo, hi)` / `fn(c, a, b1, b2)`, both ends of one type, not compared with the column's type. Natspec cmp `between`. `gt`/`lt` stay refused on a pair. Requested from main; deem's part waits for it.
- **Family.** One `between` wrapper per form above and the op lines in every source impl form of those two families (the cow map's `kid`-keyed forms and the rowkey source's four).
- **Planner.** `ap_covers("between", want)` is false for every single bound: `between` is taken only when the conjuncts give both ends on the same column (or on `key.1` under `key.0 == a`). A new step before F1's one-conjunct narrowing: for each `between` op, find a lower conjunct (`>=`/`>`) and an upper one (`<=`/`<`) on its column (`pw_conj_bound_c`); argb `lo, hi`. Exact when both are non-strict; the two conjuncts are dropped only when they are the whole conjunction, as R20 does. A `between` beats one bound (`ap_card_of_cmp`: narrower than `ge`/`le`, wider than `eq`); `eq` on the same column still wins.

**Not in this row.** The str-keyed map, the multimap (BTFL), the bytes-keyed BTFL family, the sequence's `pos`; a three-component prefix; a join probe; `between` with a strict end as its own comparison (strict ends take `between` and keep the filter).

**Budget.** Family 40, planner 45: about 85 code lines on deem, excluding main's part. Fixture expected from a brute-force model written before the code:
- `memoria_map_between`: an `i64 → u32` map (fixed-width) and the R20 maps Tk `(i64, u64)`, Sk `(str, u32)`; `lo <= c <= hi` with every mix of `<`/`<=` at each end, by literal and parameter, on `key`, `key.0` and `key.1` under `key.0 == a`; edges: `lo > hi`, `lo == hi`, `lo`/`hi` absent, `hi` at `MAX` (no successor), `lo` at `MIN`, strings sharing a prefix (`"ab"`/`"abc"`), `""`; the plan line of each query names the `between` op.

**Controls.** Drop the `between` declarations: the plan lines go back to one bound with the other kept (gate red, rows equal). Build `between`'s end as `succ(enc(lo))`: the fixture goes red.

### R21 as landed
- **Compiler (main), 432ec21c9 (fix of babfccbec).** `op <rel>.c between` (c or `c.N`) and `op <rel>.(c1, c2) between`; natspec cmp `between`; only `between`'s fn is checked (arity, both ends one type).
- **Deem, +93 −15 lines in stdlib (budget 85; comments included).**
  - Family 56 (budget 40): `__ctr_bbtw_` on the cow map (`seek_key(lo)` to the `le` end of `hi`, clamped to an empty walk when `lo > hi`) and on the tuple key, `__ctr_bpbt_` on `key.0`, `__ctr_bqbt_` on `(key.0, key.1)` over `__ctr_bin_` (which already clamps `p >= q` to empty); 17 op lines (five cow map forms, four rowkey forms × 3). Over budget by the op lines, which the budget did not count per form.
  - Planner 37 − 15 (budget 45): `CARD_SPAN` ("a bounded range") between `CARD_ONE` and `CARD_PART`; `plan_pair_op` takes a `between` op on one column or on a pair's second, with a lower (`>=`/`>`) and an upper (`<=`/`<`) conjunct; exact when both are non-strict; the filter is dropped when the conjunction is exactly those conjuncts.
- **Fixture** `memoria_map_between`, expected from `sandbox/r21/between_model.py` (brute force, no codec), written before the code; it matched on HEAD by one bound and a kept filter, and again with R21. 26 queries over 362 lines. Plan lines counted in `logos_09_seq_access_path`: `bbtw` 4 exact + 6 with a strict end, `bpbt` 2 + 6, `bqbt` 2 + 6, no one-sided walk, no scan. 23 direct doors (the 3 whole-key queries with a strict end take a tuple parameter and are buffered).
- **Controls.**
  - The `between` declarations dropped: the gate goes red (all 26 back on one-sided walks), the fixture's rows stay equal.
  - `key.0 between` ending at `succ(enc(lo))`: the fixture goes red.
- **Corrected (run, not read):** a conjunction with `==` and both bounds on the same column took `between` (pair candidates are tried before ADR 0026 F1): right rows, a range walk where a point would do, on `key` and `key.0`. `plan_pair_op` now leaves a `between` candidate under an `==` on its column; `bat`/`bpeq` answer. memoria_map_between +2 queries (9 rows from the model), the gate counts both points; control: the guard removed → those 2 wants red, rows unchanged. +4 −1 in the planner.
- Store ledger mem.bt 2803 → 2810. ABI unchanged.

## After R21: `between` on the other ordered families

- **OQ60** (recorded, User «запиши как OQ60 и не делай»; waits for a use): `op … between` on the families R21 left out: the u64 multimap (`emit_btfl_family`: `[seek_key(lo).rank, e(hi))`, the rows from R14's `mmbefore`), the bytes-keyed BTFL map, the str-keyed cow map, the sequences' `row.pos` (symseq, btvec). Each needs only a wrapper and its op lines; `plan_pair_op` takes `between` on any declared column. Today `lo <= c <= hi` there walks from one bound to the end of the container and filters the rest: the right rows, priced by the tail instead of the range. No query in the corpus reaches that cost, and C++ Memoria offers no `between` either (a seek and a hand-written stop), so the floor holds. Not taken now: no consumer, results unchanged.

## R22 detail (User «делать»): a user type as a key (OQ27)

**Today (run,, logosc 0.144.0+deem-g75b128af).** A tuple key with a struct component is refused (`key_order`, R7). A bare struct key is not: `container S { kind ordered_map; entry { key: Foo, val: u64 } … }` compiles, Canon takes the non-scalar column as variable width and builds a `&str`-keyed map, and the errors appear in emitted code (`expected &str, got Foo`; `no field a on type &str`). Over-acceptance with the error in the wrong place.

**The question.** The tree compares stored bytes, so a key type needs an encoding whose byte order is its order. A tuple has one by construction (R7). For a user type the encoding is `RowKey` (`logos.mem.collections.rowkey`), whose contract is that byte order equals the type's order. Whether a type has an `Ord` does not answer it: a hand-written `Ord` (one field reversed, say) and a field-order encoding disagree, and the tree would return wrong ranges silently. So the rule asks for `RowKey`, not `Ord`.

**Parts.**
- **`#[derive_row_key]`** (stdlib metaprog handler beside `derive_ord`): `impl RowKey for T` over the fields in declaration order, each through its own `RowKey`; an enum writes its variant index (u32 BE) and then the variant's fields, which is `#[derive_ord]`'s order. A field with no `RowKey` is a compile error in the impl, as Rust's derive reports a missing bound.
- **Canon.** `hir_width_props`: a key column whose type is a named type (not a scalar, `str`, a tuple, or a type parameter) gets `P_ROWKEY_TYPE` when `has_trait_named("logos.mem.collections.rowkey::RowKey", ty)`, else `P_UNORDERED`. A tuple component is judged the same way, so `(i64, Foo)` is admitted when `Foo` has `RowKey`. `P_ROWKEY_TYPE` takes the `ENC_ROWKEY` encoding, as a tuple does. The `key_order` refusal names the way out: `#[derive_row_key]` or an `impl RowKey`.
- **Family.** `emit_rowkey_surface`/`emit_rowkey_source` with a non-tuple key: the whole-key ops only (`key eq/ge/le/between`); `key.N` forms are not emitted. A field condition (`e.key.a == 3`) stays a filter.
- **Order of facts.** `has_trait_named` sees the impls lowered so far; the derive handler's impl must be a fact when the container handler runs. Checked by a probe before the code, with the impl written by hand and by the derive, before and after the container in the file.

**Not in this row.** A key field as an access path (`key.a == x` as a prefix range, as R19 does for `key.0`); generic user key types (`Foo<T>`); `F64Data` (R23).

**Budget.** Derive 70, Canon 30, family 20: about 120 lines on deem. Fixtures, with the expected output from a model written before the code (Python, sorting by the field tuple):
- `memoria_map_struct_key`: a struct key `{ a: i32, s: String }` with `#[derive_row_key]` (negative `a`, strings sharing a prefix, `""`), an enum key (unit and data variants), a tuple `(Foo, u64)`, and a type with a hand-written `RowKey` that orders `a` descending (the scan follows its encoding). Ops `eq/ge/le/between` by parameter; a field filter; the plan line of each query in `logos_09_seq_access_path`.
- `canon_struct_key_order_fail`: a struct key without `RowKey`, refused with `key_order` naming the derive.

**Controls.** The derive writing the fields in reverse: the fixture goes red. `P_ROWKEY_TYPE` without the `has_trait_named` test (every named type admitted): the fail fixture goes green → its gate red.

### R22 as landed
- **`#[derive_row_key]`** (`stdlib/mem/core/compiler/metaprog/derive_row_key.logos`, 107 lines with comments): named, tuple and unit structs and fieldless enums; an enum writes its variant index (u32) first. Decoding builds each form with field syntax (`T { 0: … }` for a tuple struct), so each `rk_decode` is typed by its field. An enum with fields is refused by name: a tuple variant has no field syntax, and the compiler does not type a ctor argument from the variant (reported to main with the let-inference gap; main fixes both). `memoria_derive_row_key`: on every pair of values, byte order equals `#[derive_ord]`'s, and each value decodes to itself (named, tuple, unit, enum, nested).
- **Canon.** The handler asks metaprog (`has_trait_named`, by the bare name or the last path segment) which named types in the key implement `RowKey`, before the facts are built (`container_item_run`), and passes the list in the spec line (`rowkey=`). The key column gets `P_ROWKEY_TYPE` (encoding `rowkey`, as a tuple) or `P_UNORDERED` (`key_order`, whose text now names the derive). A tuple component is judged the same way. `DView` and type parameters are not named types.
- **Family.** The CFG document names a user key type from its package as a string (`"key": "test.Foo"`, as a `str` tuple key is spelled): the family is emitted into `logos.gen`, where the bare name does not resolve, and a `<type:…>` slot takes no path; the MIR re-derivation spells it the same way. The rowkey source emits the component ops (`key.0`, `(key.0, key.1)`) only for a tuple; a user type gets `key eq/ge/le/between`.
- **Neighbour fixed.** `value_at` on a rowkey map with a `str` value returned a view of a local cursor and did not compile, on any tuple key (`(i64, u64) -> str`, main and deem alike); it reads through the map now.
- **Found, main's:** derive handlers fire twice when a container and a deem query over it share the file (duplicate impls; also on main 0.129.0). The container fixture writes its impls by hand until main's fix lands; then it moves to the derives, and the derive takes enums with fields.
- **Fixtures.** `memoria_map_struct_key` (struct `P`, `Desc` ordered descending by its own `RowKey`, fieldless `Color` with a `str` value, `(P, u64)`; 13 deems), expected from `sandbox/r22/struct_key_model.py` (orders by the type's order as a Python tuple, no codec), written before the fixture ran. `canon_struct_key_order_fail`, `derive_row_key_enum_fields_fail`. `logos_09_seq_access_path` counts the 13 plan lines (bat 1, bfrom 3, bupto 2 + 1 covering, bbtw 1, the field filter scans, 4 full scans).
- **Controls.** The derive writing the variant index reversed: `memoria_derive_row_key` red. Every named type admitted: `canon_struct_key_order_fail` red. The `bbtw` line removed from a copy of the facts: the gate red.
- **Budget: 120, landed +219 −38 in stdlib plus the 107-line derive (2.7×).** Over by three things the detail did not foresee: the facts must be asked in the handler, not in Canon (the spec plumbing, ~40); the family lives in `logos.gen`, so the key is named from its package through the CFG document and the MIR check (~45); the tuple-only component ops had to be split from the whole-key ones in the rowkey source (~40). Reported to User.
- Store ledger mem.bt 2810 → 2818 (the fixture's store). ABI +1 symbol, no break.

## R23 detail (option A, User «(A). И по остальным пунктам -- делать»): a float key as data

What exists:
- `F64Data`/`F32Data` (`logos.lang.num.float`): `Ord` by `f64_data_key`/`f32_data_key` (PostgreSQL data semantics: all NaNs one value and last, −0.0 == +0.0), `Eq`/`Hash` by `*_canon_bits`. No `RowKey`.
- Canon refuses a float seek column (`float_key`, OQ16), and the refusal stays for bare `f32`/`f64`, as in Rust.
- After R22, a named key type with a `RowKey` impl takes the rowkey encoding. But the family is emitted into `logos.gen` and names the key from the user's package (`test.F64Data`), which is wrong for a stdlib type. Metaprog has no query that answers which package declares a name.
- The "Recorded, not fixed" DView item is half stale. The DView map orders its keys by the Writ order since R5a–R5c, and that order already treats floats as data (`memoria_dview_map_writ_order`: −0.0 and 0.0 are one key). Only `DView::compare` (`htag_cmp`) still compares an f64 as unsigned LE bytes, so negatives misorder.

Rows, each a commit with its fixtures:
- **R23a: keys.**
  - `impl RowKey for F64Data/F32Data`: the i64 encoding of `*_data_key`. The decode inverts the total key (`b = k ^ m(k)`), so it returns the class's canonical member (+0.0, the quiet NaN), as `*_canon_bits` does.
  - Canon names the two types in its vocabulary, as it names `DView`: the key and tuple components take `P_ROWKEY_TYPE` with no metaprog question, are not qualified by the user's package, and the rowkey families import `logos.lang.num.float`.
  - Fixtures: `memoria_map_f64data_key` (−0.0/+0.0 one key, NaN last, ±inf, subnormals, a `(F64Data, i64)` tuple, `F32Data`; eq/ge/le/between), with expected from a Python model; `canon_float_key_fail` stays as is.
  - About 50 lines.
- **R23b: `DView::compare`.**
  - `htag_cmp` takes W_F64/W_F32 arms by `*_data_key`.
  - `htag_size`/`htag_align` know the two widths.
  - Fixture: `writ_dview_compare_float` (pairs across sign, zeros, NaN, inf), checked against the Writ order on the same pairs.
  - About 20 lines.
- **R23c: statistic columns (OQ48).**
  - `statistics_type` admits `F64Data`/`F32Data`.
  - The zhist key is `*_data_key` flipped to u64, and its inverse goes through the total key.
  - Scope is the families that already store such a column (the rowkey map's key and its key components). A family that does not store floats stays refused by name.
  - About 40 lines.
- **Budget: about 110 lines of stdlib in all.** An overrun past 1.5× of a row is reported before that row's commit.
- **Canon naming the two types is a vocabulary choice, as for `DView`.** A user type named `F64Data` would shadow it. The general cure is a metaprog query for a name's declaring package; that is main's compiler, and I ask only if a use needs it.

### R23a as landed
- `impl RowKey for F64Data/F32Data` (rowkey.logos), as the detail says. Canon names the two types from their own package (`logos.lang.num.float.F64Data`), through the R22 path: the CFG string tag, the MIR spelling, and `has_trait_named` by the last segment.
- **Found and fixed (deem's wql).** `ElTypes::class_of_name` read a type name the module view does not declare as INT. A deem over a source whose column is a struct from another module (`F64Data`) typed its output `(i64, u64)`, and the build failed. A struct the compiler knows (`struct_field_count > 0`) is NAMED now. An imported enum still falls to INT: main adds a host query `type_decl_kind` and makes an unknown name loud (main's).
- Fixture `memoria_map_f64data_key`: ±inf, ±subnormal min, ±0.0 (one key), two NaNs of different sign and payload (one key, last), `F32Data`, `(F64Data, i64)`; eq/ge/le/between/lt. Expected from `sandbox/r23/f64key_model.py` (order from the rule, no codec), matched on the first run. Control: the encoding switched to raw `f64_to_bits` turns it red.
- Budget: about 50, landed about 35 stdlib lines. ABI +4 symbols, no break. Store ledger mem.bt 2818 → 2825.

### R23b as landed
- `htag_cmp` (`DView::compare`) compares W_F64/W_F32 by `*_data_key`, the Writ order's float rule. `htag_size`/`htag_align` know the two widths. The "Recorded, not fixed" DView item is closed: the map half had been closed since R5a–R5c (Writ order), and this closes the compare half.
- Fixture `writ_dview_compare_float`: `compare` agrees with `writ_order` on all 144 f64 pairs and all 100 f32 pairs (sign, zeros, subnormals, infinities, NaNs of both signs and two payloads). Control: the float arm disabled turns it red.
- `f64` has no `Datum` impl, so `DView::from(&x)` does not take a float; a view is built from its parts. Not changed here.
- Budget: about 20, landed 18 lines. ABI unchanged.

### R23c as landed (OQ48 closed for keys)
- `statistics_type` admits an ordered map's `F64Data`/`F32Data` key or key component (`key`, `key.N`). A value column and every other non-integer type are still refused, the message naming the new case.
- The zhist key of such a column is its data key flipped as an i64 is. The inverse is the new `f64_from_data_key`/`f32_from_data_key` (logos.lang.num.float), which the R23a decode now uses as well.
- The R22 non-tuple rowkey source declares `estimate entry(key)` when a statistic is declared; it had no statistic.
- Fixture `memoria_map_f64data_statistics`: whole `F64Data` key (2000 values, -0.0 merged into +0.0, two NaNs as one, ±inf) and `(F64Data, i64)` with `statistics (key.0, key.1)`. True counts come from `sandbox/r23/fstat_model.py` (the data rule); each estimate brackets its truth and the quantiles are monotone. `canon_statistics_struct_key_fail`: a struct key's statistic is refused by name.
- Control: the zhist key switched to the raw bits makes the first range's estimate miss (`BAD`).
- Budget: about 40, landed +71 −13 (1.45×). The non-tuple estimate wiring was not in the detail. R23 in all: about 110 planned, about 111 landed. ABI +2 symbols, no break. Store ledger mem.bt 2825 → 2831.

## R24 detail (OQ36, User «по остальным пунктам — делать»): the sequence and the vector as Deem DML targets

What exists:
- A DML statement is a query plus a write (`logos.std.wql.dml`). The handler (`wql.logos`, `deem_dml`) picks the write by the target's natspec. A unique `key` gives `DmlMap` (insert/upsert/delete/update by key). Otherwise it is `DmlBag` (by (key, val) pair). `crewrite::core_desugar_dml` sets the query's head: delete → `e.key` or `(e.key, e.val)`; update → old and new key and value.
- The vector family's source is `rel row(pos, val)`, `order row = pos`. Its handle has `append`, `insert(pos, &buf)`, `insert_at`, `remove_at` and `set`.
- The sequence family's source is `rel row(pos, sym, rk)`, `order row = pos`. Its handle has `append(&Vec)`, `insert(pos, &Vec)` and `remove(from, to)`, and no `set`.
- Neither family implements a DML trait, so `insert into v …` on either is refused today: "not unique, not a bag", and no impl.

Rule:
- A target whose source is ordered by `pos` is positional. Its statements are:
  - `insert into s <query>`: the query's rows are values (`val` or `sym`), appended in query order. A row is not a position.
  - `delete from s e where P`: the query yields `e.pos`. The positions are removed in runs, from the highest down, so each position refers to the snapshot before the statement. That is delete as retain, in O(runs) tree edits.
  - `update s e set val = E where P` (`sym` for the sequence): the query yields `(e.pos, E)`, and each position is set. Setting `pos` is refused: a position is not a column a row owns.
  - `upsert into` is refused: there is no key to replace at.
- The statement's query runs to completion before the first write, except the streaming insert, and that one does not read the target (E3's `dml_reads` check stays). So every position is in the snapshot before the statement.

Parts:
- `dml.logos`: trait `DmlSeq<V>`, with `dml_size`, `dml_fits`, `dml_append_run(&Vec<V>)`, `dml_remove_range(from, to)` and `dml_set(pos, &V)`; and `dml_seq_insert/delete/update` with the same refusal-before-write checks as the map writes: a position past the end, a position set twice, a row too large. About 70 lines.
- `crewrite`: the positional head (`e.pos`, `(e.pos, E)`) and the refusals (setting `pos`, upsert). About 35.
- `wql.logos`: the positional branch, picked by the natspec order `^pos`. About 30.
- Families: `impl DmlSeq` for the vector (bulk append through its buffer; ranges through `remove_at`) and the sequence (`append`; `remove`; set as remove plus insert at the position). About 50.
- **Budget: about 185 lines.** Split into R24a (traits, desugar, handler and the vector) and R24b (the sequence), each with its fixtures.

Fixtures:
- `memoria_vector_dml` and `memoria_sequence_dml`: insert from a query, delete with a predicate over `val` and over `pos` (adjacent and scattered positions), update `val`/`sym` from an expression of the row; then a statement over a target its own query reads. Expected comes from a Python list model written first.
- `deem_dml_update_pos_fail` and `deem_dml_upsert_positional_fail`.
- Controls: deleting positions in ascending order (the shift must turn the fixture red), and an update that reads the target after the first write.

### R24a as landed (the vector)
- `DmlSeq<V>` and `dml_seq_insert/insert_packet/delete/update` (dml.logos). The positional head and its refusals are in `crewrite::core_desugar_dml`. The handler picks the positional branch by the natspec order `^pos` (`dml_natspec_order`), for a target whose key is not unique. `deem_in` takes the flag beside `key_unique`.
- A delete sorts its positions and removes maximal runs from the highest down. A position found twice is removed once. A position outside the target is an ICE: the statement's own scan produced it. An update refuses a repeated position (`KeyRepeated`).
- The vector family implements `DmlSeq`: an append run is one buffered splice at the end, and a range is removed by `remove_at` from its top.
- Fixture `memoria_vector_dml`: 3000 values, a delete by value (scattered), a delete of one position run, an update by value, an insert that reads its own target, and a delete with no predicate; size, sum, head and tail after each statement. Expected from `sandbox/r24/vdml_model.py` (a Python list), matched on the first run. `deem_dml_update_pos_fail`, `deem_dml_upsert_positional_fail`.
- Control: runs removed from the lowest up (no shift correction) trap past the end (red).
- The planned second control (an update that reads its target after the first write) has no code to break: every positional statement but the streaming insert runs its query whole first, and the streaming insert reads no target. Not run.
- Budget: about 160 for these parts, landed +198 −6 (1.2×). ABI +3 symbols, no break. Store ledger mem.bt 2831 → 2836.

### R22 follow-up (after main ce50d61f3)
- `#[derive_row_key]` takes enums with tuple and struct variants. A struct variant decodes with field syntax. A tuple variant decodes its fields into untyped locals, typed by the constructor's formals (main's inference fix). The variant index is compared with one local per variant, `__rkx_<V>`, emitted at one quote level: the same `let` under two repetition levels fails substitution, a compiler defect main took.
- `memoria_derive_row_key` adds a data enum (unit, tuple and struct variants, a `String` field): byte order equals `#[derive_ord]` on all 100 pairs, and each value decodes to itself. Control: a tuple variant whose fields are not encoded makes the round trip fail.
- `memoria_map_struct_key` uses the derives for `P` and `Color` beside its container and deem queries (main's derive-once fix). `Desc` keeps its hand-written order. `derive_row_key_enum_fields_fail` is removed: the refusal it tested is gone.

### R24b as landed (the sequence)
- The sequence family implements `DmlSeq`. A symbol fits when it is below σ, checked before any write: the statement is refused `TooLarge` and the sequence is unchanged. The tree has no in-place write, so a set is a remove and a one-symbol insert at the position. An append is `append`, a range is `remove(from, to)`.
- Fixture `memoria_sequence_dml`: 3000 symbols, alphabet 5. It runs a delete by symbol, a delete of one position run, an update by symbol and position, an insert reading its own target, a refused insert (symbol 5), and a delete with no predicate. After each step it prints size, a position-weighted sum, the per-symbol counts, the head and the tail. Expected from `sandbox/r24/sdml_model.py`; matched on the first run.
- Controls (both red): `dml_fits` always true makes the over-σ insert abort; a set that inserts one position too far moves the stdout.
- Budget: R24 about 185 planned, landed +225 −6 in stdlib (R24a +198 −6, R24b +27), 1.2×. ABI unchanged. Store ledger mem.bt 2836 → 2841.

## R25 detail (OQ39, User «по остальным пунктам — делать»): the tree as a Deem DML target

What exists:
- The tree's source is `rel edge(parent, child)`, and the labelled tree's is `rel edge(parent, child, label)`, both `order edge = child` (R10). A node id is its BFS rank (OQ22). The root is no child, so it has no row (OQ37).
- The handles have `insert_leaf(v, i[, ℓ])` (a new leaf as the i-th child of v; later ids shift up), `remove_leaf(v)` (a node with children traps; later ids shift down), `degree`, `children`, `is_leaf`, and on the labelled tree `set_label(v, ℓ)`.
- R24's positional branch is picked by the order `^pos`. A target ordered by `child` gets neither branch today and is refused.

Rule. A target whose source is ordered by `child` is a tree. Every id in a statement is the snapshot's before the statement.
- `insert into t <query>`: the query's rows are `parent` (unlabelled) or `(parent, label)`. Each row adds a leaf as the last child of `parent`, and the leaves of one parent keep query order. A parent that names no node refuses the statement before any write (`NoParent`). The insert runs its query whole first, so it may read its target.
  - The rows are applied by descending parent. A new child of p has an id above p, so it shifts only ids above p, and every parent not yet applied is below p and keeps its id.
- `delete from t e where P`: the query yields `e.child`. A node is removed only with all its children: a found node with a child that was not found refuses the statement before any write (`HasChildren`), so a whole subtree goes when its query finds all of it. The nodes are removed by descending id: a child's id is above its parent's, so every node goes as a leaf, and each removal shifts only ids already removed.
- `update t e set label = E where P` (the labelled tree): the query yields `(e.child, E)`, and each node's label is set. Setting `parent` or `child` is refused, as setting `pos` is. An update on an unlabelled tree is refused: it has no column to set.
- `upsert into` a tree is refused, as on a positional target.
- The root is neither inserted nor deleted by a statement. An empty tree has no parent to insert under (`NoParent`). A root as a row is OQ37's later row.

Parts:
- `dml.logos`: `DmlErrorKind::NoParent` and `HasChildren`. Trait `DmlTree<L>` with `dml_nodes`, `dml_degree(v)`, `dml_children(v)`, `dml_add_leaf(v, &L)`, `dml_remove_leaf(v)` and `dml_set_label(v, &L)`. `dml_tree_insert/delete/update`, with the refusals checked before the first write. An unlabelled tree is `DmlTree<()>`. About 95 lines.
- `crewrite`: the tree heads (`e.child`, `(e.child, E)`) and the refusals (setting `parent` or `child`, update on an unlabelled tree, upsert). About 30.
- `wql.logos`: the tree branch, picked by the natspec order `^child`, which feeds the unlabelled rows as `(parent, ())`. About 35.
- Families: `impl DmlTree<()>` for the tree and `impl DmlTree<L>` for the labelled tree. About 40.
- The five fixtures that match `DmlErrorKind` exhaustively gain the two arms. About 10.
- **Budget: about 210 lines.** ABI: two new variants of a public enum, a break: minor version bump in the same commit.

Fixtures:
- `memoria_tree_dml` (labelled) and its unlabelled twin `memoria_tree_dml_bits` (or one fixture with both trees):
  - inserts under scattered parents, several rows per parent, including a parent that gains its first child;
  - a delete of leaves found by label, and of a whole subtree found by a range of ids;
  - an update of labels by an expression of the row;
  - an insert that reads its own target;
  - refusals: a delete that finds a node and not its child (`HasChildren`), and an insert under a parent past the last id (`NoParent`), each leaving the tree unchanged.
  - Expected from a Python model written first: a pointer tree (parent array, child lists in order), renumbered by BFS after the statement, with no LOUDS.
- `deem_dml_update_tree_parent_fail`, `deem_dml_update_unlabelled_tree_fail`, `deem_dml_upsert_tree_fail`.
- Controls: inserts applied by ascending parent, and deletes applied by ascending id, must each turn the fixture red.

### R25 as landed (the tree)
- `DmlErrorKind::NoParent` and `HasChildren`. `DmlTree<L>` and `dml_tree_insert/delete/update` (dml.logos), with `dml_tree_unit_rows` for an unlabelled insert's parents. The tree heads and their refusals are in `crewrite::core_desugar_dml` (a `tree` argument: 1 unlabelled, 2 labelled). The handler picks the tree branch by the natspec order `^child`, and `dml_natspec_has_col` tells labelled from unlabelled by the `label` column of the parameter's natspec entry (`(<name> <ty>,…)`).
- Both tree families implement `DmlTree`. A leaf goes in by `insert_leaf(v, child_count(v)[, ℓ])`. On an unlabelled tree, `dml_set_label` is an ICE: the desugar refuses that update first.
- Fixture `memoria_tree_dml`, on a labelled and an unlabelled tree of 300 nodes each:
  - inserts under scattered and repeated parents, one of them a leaf;
  - a delete of those leaves by label, which restores the built tree exactly;
  - a node and its children deleted by `child == v || parent == v`;
  - a relabel;
  - an insert reading its own target;
  - `HasChildren` and `NoParent` refusals, each leaving the tree unchanged.
  - After each step it prints n, Σ(parent·n + child), Σ label·(id+1), the leaf count and the max degree, read through the handle. Expected from `sandbox/r25/tdml_model.py` (a pointer tree renumbered by BFS); it matched once the handler read the natspec's column spelling (`name ty`, not `name: ty`).
- `deem_dml_update_tree_parent_fail`, `deem_dml_update_unlabelled_tree_fail`, `deem_dml_upsert_tree_fail`.
- Controls (both red): inserts by ascending parent move the stdout; deletes by ascending id remove a node with a child (abort).
- ABI: the detail expected a break from the two new variants. The spec records no layout for `DmlErrorKind` (it is not among its type records), and the regenerated spec shows +37 symbols only, from the `(i64, ())` rows. So there is no break and no version bump.
- Budget: about 210 planned; landed +245 −6 in stdlib, plus the new match arms in five fixtures (1.15×). Store ledger mem.bt 2841 → 2847.
