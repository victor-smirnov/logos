# ADR 0048: Memoria as data-structure algebra, Canon as inference over it

Status: DRAFT. User confirmed the basis the same day («да, верна в этом приближении») and chose the first acceptance structures (OQ6). R1, R2, R3 and R4 landed; R5 onward is not implemented. First committed as ADR 0047 (deem 39391d3e3, 205e23d7b); renumbered 0048 because main's 0047 is trait objects. It extends ADR 0020 §C (measures are monoids; find, rank, select, range and seek are one predicate descent) and does not restate it.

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

## Recorded, not fixed

Recorded for User under the float rule; D6 (key order from the type's algebra) removes the mechanism behind both:
- `DView::compare` orders an f64 as the unsigned compare of its LE bytes (from the code), and a DView map stores an f64 key as raw LE bytes, which the tree compares bytewise. Both misorder negative floats.
- A bounded `Map<f64, V>` does not compile: `delta_since` needs `Hash`/`Eq` on the key (run). The emitter would otherwise write the key as `key as u64`, a saturating conversion, but that path is unreachable. The first-letter signed test the older text named was removed in R3a (eb094cfb1). See OQ16.

## R1 detail

Module `logos.mem.algebra.measure` (`stdlib/mem/algebra/measure.logos`). LANDED (ABI 0.118.0). No consumer changes; the trees keep their own code until R2/R3 route them through it.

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

## R5 detail (ACCEPTED: OQ13–OQ16 answered as proposed)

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
- **As landed, R5a (scalars).** `logos.mem.writ.order` (`stdlib/mem/writ/order.logos`): `writ_order(&DView, &DView)` and `WritKey { v: DView }` with `Ord`, the key of `Max<WritKey>`. It lives in `mem`, beside `writ_equal`/`writ_hash`, because the exact numeric compare allocates.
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
- **As landed, R5d.** `logos.mem.writ.sum` (`stdlib/mem/writ/sum.logos`): `WritSum`, a `Monoid + Commutative` over Writ numbers, and `WritSumOf: Measure<DView>`, the element map. The result type is OQ14's: integers give an integer read back as i64, decimals (integers enter at scale 0) give a decimal, floats give canonical f64 (−0.0 is +0.0, one NaN), a float with a decimal is `WS_MIXED`. Null is the identity; a non-number is `WS_NOTNUM`; errors absorb, and of two errors the larger code wins, so combine stays commutative.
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
