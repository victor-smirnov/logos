# ADR 0016 — Deem mappings as first-class objects

- Status: **PARTIALLY IMPLEMENTED** (checked). Accepted. The following landed statically: M1a, a graph param as a native rel (acf38a0f); M2a, path sugar (d0c82fff); M2b, the `mapping` item (843505c8b) with fusion (05a22025f); §6 T1–T3, source traits and generic mappings (323806aea, 4d265c04a); scalar binding (d2e2f3948); case 2b static, `#[derive_graph_source]` (4f0d713c); M6 demand, now the core rewrite `crewrite.logos` `core_magic` (bea7992a1). Mappings are static-only and emit no items (4e690a747). M5 (engine as a source) and the runtime binding time were deleted at P5 (e1dd0ac5e); `bind_source_erased`/`bind_source_tree` were removed in e5c6be369. The M4 dynamic half (dyn/TypeId) LANDED (`GraphWalk`, `Box<dyn GraphWalk>` fields). Still open: M3 (per-relation materialization annotation; waits for a profile), rules-backed impls. M4 `Rc` fields and Rc cycles through `Rc<RefCell<_>>` landed. Incremental mappings closed by the ADR 0033 circuit: a mapping's rules fuse into the consuming query, so its circuit maintains them (`deem_circuit_unit_source_e2e`).
- Date: 2026-07-08
- Builds on: ADR 0012 (runtime query engine), ADR 0013 (incremental engine), ADR 0015 (self-applicable reasoner — the S-case below), the virtual graph sources (commits `da86fddf`, `64dd1286`), the no-gratuitous-materialization rule.
- Companion threads: reasoning-in-large (ADR 0015 §9 — mappings are its first motivating instance), Gellish ontologies (relation-type vocabularies = mapping libraries), the tag-system user-type integration (the traverse seam).

---

## 0. Context

One day of work produced five ways to get data in front of Deem: `bind_source` (schema'd arrays), `bind_source_erased` (lenient rows), `bind_source_tree` (virtual graph edges), `deem!` slice params (static), and a hand-written walk materializing edge rows (the static bridge). These are five instances of ONE thing that currently has no name in the system: the **mapping** — a declarative object taking a *data shape* to a *set of relations*.

The governing rule (feedback, 2026-07-08): the store is the fact base; queries read THROUGH it; materialization is a targeted, per-relation, profile-proven optimization — never the data model.

## 1. Decision

A **mapping** is a first-class object:

```
mapping M over <source shape> {
    <relation>(<typed columns>) from <enumeration rule>;
    ...
}
```

It declares (a) the source shape, (b) the relations it exposes — names + typed columns, exactly what the checker needs for hash-tier joins and rel columns — and (c) the enumeration semantics producing the rows. Three orthogonalities define the design:

1. **Mapping ⊥ binding time.** The same mapping object compiles statically (`deem!` emits inline loops), interprets at runtime (`bind_mapping(env, M, root)`), and — later, systemically — participates in incremental maintenance (mapping + delta events at the fact boundary). Today's per-API split (`bind_source_*` vs `deem!` param kinds) is the un-generalized residue. [2026-10-11: only the static binding time exists — no `bind_mapping` in `stdlib/` or `src/`; the runtime engine was deleted at P5 (e1dd0ac5e) and mappings emit no items (4e690a747).]
2. **Mapping ⊥ engine.** Domain mappings LOWER to Deem rules over generic-structural relations (§3); there is no second engine. A mapping is a named, typed, reusable **rule module** — the first concrete instance of reasoning-in-large's module system.
3. **Mapping ⊥ optimization.** Demand-driven evaluation (magic sets) applies to mapping bodies (don't walk what the query doesn't touch); materializing a specific exposed relation is a per-relation ANNOTATION on the mapping (the CREATE-INDEX posture), not a code change at use sites.

## 2. The case taxonomy

| case | source shape | enumeration | status |
|---|---|---|---|
| **1 — tabular** | array of homogeneous rows | scan; mapping ≈ column typing (degenerate: one rule) | shipped statically: `deem` slice params; the runtime `bind_source_erased` was removed in e5c6be369, and `QEnv::bind_source` now serves only `Tpl` |
| **2a — structural: Writ graph** | tag-dispatched object graph | the generic EDGE vocabulary: `(parent, key, idx, child, kind, tag, vi, vs)`; edges always emit, containers expand once (DAG/cycle safe); container id = handle, leaf id = synthetic FNV(parent, ordinal) | shipped statically: `g: &Writ` (`writ_graph.logos` `writ_graph_edges`, acf38a0f); the runtime `bind_source_tree` (`64dd1286`) was removed in e5c6be369, and the walker `graphsrc.logos` `dyn_graph_edges` survives |
| **2b — structural: Logos graph** | native language objects (structs, Box/Rc, Vec, references) | same edge vocabulary; key = field name, idx = element position, child id = address (stable while alive; cycles legal via Rc) | static half shipped: `#[derive_graph_source]` (4f0d713c, `stdlib/mem/core/compiler/metaprog/derive_graph_source.logos`); dynamic half (dyn/TypeId) open |
| **3 — domain** | any 2x source | user-declared path-pattern rules → domain relations: `port(svc, p) ⇐ svc.ports[*]`, `engine(owner, n) ⇐ **.engine` | shipped: the `mapping` item plus path sugar (843505c8b, d0c82fff, 05a22025f) |
| **S — self-applicability** | a Deem engine instance | the engine's own state as EDB: trace, residual descriptor, journal | deleted at P5 (e1dd0ac5e), together with ADR 0015 S1–S3 and M5 |

### 2b — the shared traverse seam

Writ had one dispatch point (`WAny::type_code`); native objects have none — but both halves already exist in the language:

- **static**: field enumeration via reflection/metaprog (derive-style generation of the walk per type at compile time);
- **dynamic**: the user-type/tag-system integration — `#[datatype]` objects carry tags; the per-tag **traverse protocol** documented in the graph walker (enumerate `(key, idx, child)`; dispatched through the same table as `#[tag_dispatch]`) serves BOTH 2a and 2b: Writ containers and Logos objects register in one table. One walker, open dispatch — not two walkers.

Identity in 2b: the address, stable under the re-scan contract (source immutable for the duration of a query) — the same contract 2a already carries.

### 3 — domain mappings lower to Deem

A path rule is sugar for a rel over the structural vocabulary:

```
port(svc, p) ⇐ svc.ports[*]
   ≡  from edges e1 join edges e2 on e2.parent == e1.child
      where e1.key == "ports" select (e1.parent, e2.vi)
```

`**` (descendant) lowers to the recursive `dsc` rel. Consequences: the checker/planner/incremental machinery apply unchanged; Gellish relation-type vocabularies become mapping LIBRARIES; demand-driven evaluation is the optimization story for large documents. Case 1 is the degenerate single-scan mapping — the whole taxonomy is one object.

### S — the engine as a source

ADR 0015's S1–S3 built by hand exactly what this case gives for free: `TraceStep`/`TruncatedTail`/journal accessors + per-test materialization (`tail_edb(...)` in the L0/L1 tests) are a hand-rolled `mapping EngineState over deem_engine`. Under the mapping frame:

- **I1 becomes a mapping-class contract** (sensor facts about the completed past, append-only) — a checkable property of the source class, not a code discipline;
- **S5 (the self-ontology) IS this mapping's declaration** — the slice reduces from "write accessors + vocabulary" to "declare the mapping";
- the Nous Observer reads the engine through the SAME first-class object as any data — νόησις νοήσεως with no special cases.

## 3. Language integration

`mapping` is an item at the `schema` level — **LANDED 2026-07-09** (grammar-level; supersedes the `mapping!` macro, `mapping` is now a keyword):

```
pub mapping Services(g: &Writ) {
    pub rel engine(owner: i64, name: str) { from g ** .engine e select (e.parent, e.vs); }
    rel big_port(p: i64) { from port r where r.p >= 8443 select r.p; }   // non-pub
}
…  Services::engine(&doc)?   // ordinary static-call resolution; pub enforced
```

[2026-10-11: the direct per-rel call is retired (§4 "Direct per-rel calls RETIRED"); a mapping emits no fns (4e690a747) and is consumed only by fusion, `deem!(g: Services)`.]

Architecture of the lift (the front/back cut): **C++ owns text, names and signatures; the Logos stdlib owns Datalog semantics and emission.**

- Grammar: `MAPPING_DEF`/`REL_DEF` items (logos.peg + ast.hpp mirror); `rel` is a CONTEXTUAL keyword (validated in sema — a global keyword would clash with the `rel` identifier throughout the WQL stdlib itself); rel bodies stay token-level (`RAW_GROUP_BRACE`) — they are rule text for the deem pipeline, not Logos expressions.
- Sema (`lower_mapping_def`): validates the item (param forms, contextual `rel`, duplicate rels, typed columns restricted to i64/str/bool = the joinable/Eq set), reconstructs CANONICAL `(name, params, body)` text from the CHECKED nodes (syntactic type render), and routes it through the shared token-macro item seam (`emit_token_macro_item_site` — the factored tail of `lower_fn_macro_call_item`) to the `__mapping_item` handler (`logos.std.wql.mapping_item`, requires that `use`).
- Handler: same pipeline as deem! (parse_program → gpath desugar → walk_program_params), per rel one generated fn mangled `<M>__<rel>` — `M::rel(args)` resolves through the ordinary `Type::method` static-call path (mangled-name concatenation + flat fn registry) with ZERO new resolution code; per-rel `pub` maps to generated-fn visibility (a `-` fn-name marker consumed at the emit sites), enforced by the ordinary cross-package fn check.
- No marker TYPE is minted yet (nothing needs the nominal type until mappings become values/generic — the functor slice).

Static consumption `deem!(g: M)` (M2b-2) and runtime `env.bind_mapping("g", M, root)` stand as designed; [2026-10-11: only the static half exists; `bind_mapping` was never built and the runtime binding time was deleted at P5 (e1dd0ac5e).] note the registry problem M2b-2 was deferred on is now DISSOLVED — rel signatures are Sema-owned, so consumption needs only a collect-phase mapping table + deem!-param enrichment, no macro-to-macro registry.

## 4. Slices

| slice | content | gate |
|---|---|---|
| M1 | `mapping` item + case-1/2a lowering (subsume today's APIs; both binding times) — **M1a LANDED** (`deem!(g: &Writ)` = the graph source as a native rel, `acf38a0f`; the `mapping` item proper arrives with M2b) [2026-10-11: one binding time only, static; the runtime one was deleted at P5 (e1dd0ac5e).] | `wql_writ_graph_e2e` (recursion over the graph param, graph ⋈ slice, two docs, hand-walk oracle) |
| M2 | case-3 path-rule DSL → rel lowering (`.` / `[*]` / `**` / kind filters) — **M2a LANDED** (`d0c82fff` + `**`): path steps as query-surface sugar (`from g .db .pool [*] {kind} ** v`), ONE shared plan→plan desugar for both binding times, anchored at the VIRTUAL ROOT EDGE (parent = 0 — both walkers emit it; root queryable, no root-handle plumbing); `**` = a reach hop through an INJECTED ordinary Datalog rel (`__reach_<src>`, descendant-or-self; both engines evaluate it with existing rel machinery — no new evaluator code); `{kind}` = filter, not movement; named errors for bind-less last step / binder-on-filter / dangling or consecutive `**`. NOTE: the sugar generalized beyond the mapping layer — it works in ANY deem body/entry, which is the language-level directive done right | `wql_gpath_e2e` (static: every step kind, mid-path bindings, gpath in rel bodies, aggregate heads, path+join) + `query_gpath_e2e` (runtime: sugar ≡ hand-written classic AND `**` ≡ hand-written reach rel — differential parity, exactly this row's gate) [2026-10-11: `query_gpath_e2e` was deleted with the runtime engine (e1dd0ac5e); the `**` ≡ hand-written closure parity is now held statically by `wql_gpath_magic_e2e`.] |
| M2b | mapping packaging — **v1 LANDED** (`mapping!` macro), **v2 LANDED 2026-07-09: the language ITEM** (§3): grammar+Sema own the item and rel signatures, `Services::engine(&doc)` path calls, per-rel `pub`→fn visibility, canonical-text seam to the stdlib pipeline; the `mapping!` macro is REMOVED (`mapping` = keyword). **M2b-2 consumption LANDED 2026-07-09**: `deem!(g: Services)` — a param TYPED by a mapping name splices that mapping's rules into the consumer's program (FUSION, not materialization: one program, shared SCC/fixpoint). Mechanics: a `mappings_` pre-scan registers every mapping's signature + canonical rule text before lowering (item order irrelevant); at the deem! site the mapping's rel list is prepended and parsed as ONE program, the param's type rewrites to the mapping's source type in the emitted fn, and the handler renames the mapping's own source param to the consumer's inside just the spliced rels (`old=new@lo-hi;` beside the IR — enabled by the now-IDEMPOTENT walk_program_params, whose `__rel_<r>_sl` rewrite is accepted as an alias on re-walk). v1 = single-source mappings only (scalar mapping params = named error; binding surface is a later slice); same-module only (cross-module = decl-export slice). Deferred: per-call dep-rel rematerialization (M6 pairs) | `wql_mapping_e2e` (ITEM form: paths+`**`, cross-rel through a NON-pub rel, scalar param, two mappings per module, rel doc-comments); `wql_mapping_consume_e2e` (fusion: rename real, mapping rel ⋈ graph param ⋈ consumer slice, consumer rel over a spliced rel, hand-written parity, consumer declared BEFORE the mapping); fail `wql_mapping_consume_scalar_fail` |
| M3 | per-relation materialization annotation — **OPEN until a profile asks for it** (User): no annotation syntax before a measured query needs one | plan inspection + perf smoke; semantics unchanged |
| M4 | case 2b: static (reflection walk) + the per-tag traverse protocol shared with 2a — **static half LANDED** (`#[derive_graph_source]`, 4f0d713c, `stdlib/mem/core/compiler/metaprog/derive_graph_source.logos`; no tags needed, §6 T4); **dynamic half LANDED ** (deem, User approved). `GraphWalk` (`writ_graph.logos`) is the object-safe walk, and the derive implements it for each annotated struct. A `Box<X>` / `Vec<Box<X>>` field, with `X` a derived struct or `dyn GraphWalk`, is walked through the vtable, and the child's `struct` row carries tag = the low half of the concrete type's `TypeId` (a statically typed child keeps tag 0). `pass/derive_graph_source_dyn_fields`; controls: a constant tag reds it (exit 5), and an unwalked Box reds it (exit 1). **Rc / DAG LANDED ** (User approved): `Rc<X>`, `Vec<Rc<X>>`, `Option<Box<X>>`, `Option<Rc<X>>`, walked like Box; the walkers thread a `seen` set of node ids, so a shared node emits one edge row per reference and expands once (case 2a's convention). Node id is now `gs_node_id(address, salt)` (FNV; salt = struct TypeId.lo, GS_LEAF, GS_ARR): the bare address was NOT unique — a first field shares its struct's address, and `.inner .m` answered the parent's `m` (measured 1 row, honest 0). `pass/derive_graph_source_rc_shared`; controls: no seen set, a seen set keyed by address alone, and address-only ids each red it (exit 1). **Rc CYCLES LANDED ** (User «делай (b)»: copy out from under the RefCell, no unguarded borrow): `Rc<RefCell<X>>`, `Vec<Rc<RefCell<X>>>`, `Option<Rc<RefCell<X>>>`, X walked under its `borrow()` guard; the `seen` set ends the cycle. The copy costs nothing: a derived struct has no lifetime parameters, so its string fields are `&'static str` and its rows borrow nothing of a node — the walkers and `GraphWalk::gs_walk` take the node for `'g` and emit rows of `'a`. `pass/derive_graph_source_rc_cycle` (a ring of three; an `&str` answer held across a `borrow_mut()`); control: one lifetime for both — `'__b' does not live long enough` | graph tests over native object graphs (incl. Rc cycles) |
| M5 | case S: `EngineState` mapping replacing the hand-rolled S1–S3 accessors — **WITHDRAWN at P5** (`e1dd0ac5e`, "DELETE THE DEEM INTERPRETER"): `IncrRec`, `mapping_state.logos` (trait `EngineState` + the four `deem_state_*` materializers) and the IncrRec half of sema's `seed_builtin_source_impls` were deleted with the engine; nothing implements `EngineState`, and the source-trait seam (§6) is what survives. It had LANDED (static form): a `deem!` param typed `&IncrRec` registers four native relations — `<p>_trace(epoch,kind,step,delta,total,ns)` / `<p>_epochs` / `<p>_tail(epoch,converged,pending,bound,cutr)` / `<p>_controls(epoch,kind,val)` — materialized by `logos.std.deem` state materializers (`mapping_state.logos`); I1 is now a mapping-class contract (rows = sensor facts about the completed past); the chunk pulls `use logos.std.deem` CONDITIONALLY (unconditional = module cycle, wql must not import deem). The runtime twin (`bind_engine` for the self-applicable loop proper) pairs with ADR 0015 S5 | `wql_engine_source_e2e` — DELETED at P5 (that commit's single class-D fixture: its subject is gone). It was: the Encounter rule as a static deem! query over `<p>_tail` (one row at the cut, ZERO after raise+converge — the §6 honesty pair through this path), Σδ consistency AS A DEEM AGGREGATE over `<p>_trace` (the S1 oracle expressed in Deem itself), controls audit, epochs ledger |
| M6 | demand-driven mapping bodies (magic sets on the lowered rules) — **`**` LANDED 2026-10-03** (#349): the reach relation is the magic-sets rewrite of `reach^bf`, as Soufflé's MST does it. One magic predicate per adorned predicate (`__mreach_<src>(c)`), one magic rule per `**` occurrence: the path PREFIX to its left (anchor, steps, key/idx/kind residuals), projecting the node the `**` stands on. `__reach_<src>` seeds from `__mreach_<src>` instead of from every node; the step body keeps `a`, so reach is the naive closure restricted to the demanded `a`. The user's WHERE is not pushed into the seed (it only widens the demand). A prefix crossing an earlier `**` reads reach in its seed body, so the two rels are one SCC. **User rels LANDED 2026-10-03** (#349, E9b): the entry's base rel with a column bound to a literal or scalar parameter is rewritten the same way (`__m_<rel>` seeded by a fact, base bodies join it, recursive bodies pass the column through or, in the two-atom moving shape, add a recursive magic rule: right-linear closures and ancestors); a mapping rel consumed with a binding is the M6 case proper (`pg_owner(w: Net) { from engine e where e.name == "pg" … }`). Declined with a named rule otherwise (`MS_*`). Join-key seeds LANDED (the entry's first step `join R x on x.c == y.f` seeds `from <base> y select y.f`). Propagation through the rel graph LANDED (E9e: a demanded rel's occurrences of another user rel each add a magic rule to it, when every occurrence is bound on one column — `wql_rel_demand_chain_e2e`). **General MST LANDED 2026-10-05** (`lower::magic_program`): adorned copies `R__b<γ>`, one magic rule per bound occurrence, a max-bound SIPS order — covering what the shapes above did not: non-linear and mutual recursion, bodies of any width (same generation), several bound columns, any join position, a rel read both bound and free (`wql_rel_sips_e2e`). Remaining: a clause with a traversal step is left as written | oracle: results ≡ full walk; visit counts strictly smaller — `wql_rel_demand_e2e` (a naive twin read unbound; a `static mut` tick in the recursive select counts derivations, strictly fewer under demand) and `wql_gpath_magic_e2e`: three `**` shapes (anchored prefix, empty prefix, two `**` in one path) answer what the same queries over a HAND-WRITTEN naive closure answer, and the derived reach for `.db **` holds 5 tuples (the db subtree from its one seed), strictly fewer than the hand-written closure of the document |

Ordering notes: M1/M2 unblock Gellish; M4 gates on the tag-system user-type feature maturing (the traverse seam is designed, not blocked); M5 pairs naturally with ADR 0015 S5; M6 belongs to the reasoning-in-large opening.

**Direct per-rel calls RETIRED 2026-07-09 (user: definition ≠ executable).** The v1 packaging emitted one fn per rel (`Services::engine(&doc)`) because fusion did not exist yet; with fusion (static + runtime) shipped, the direct form conflated the vocabulary with a query, re-materialized dependency rels per call (the v1 cost note), and split mappings into two natures (generics never emitted fns). All mappings are now uniformly PURE rule modules: the handler emits only the runtime artifacts; rel bodies validate at first consumption. Per-rel `pub` re-reads as "consumer-visible vocabulary member" (seam enforcement = named follow-up).

## 5. Deferred / out of scope

- Incremental mappings (mapping + delta events) — CLOSED by ADR 0033: a mapping fuses into the query, and the query's `<Q>Circuit` takes the mapping parameter's delta (`deem.exec.incremental`).
- Cross-mapping composition (mappings importing mappings' relations) — reasoning-in-large's module system proper.
- Writ-core changes: none (additive throughout; the no-materialization rule stands).

## 6. Sources as relational interfaces (design; user directive 2026-07-09 «не забудь про impl Trait потом»)

**Problem.** Every native source flavor is a hardcoded triple in `register_native_rels` (plan_walker.logos): DETECTION is a string compare on the param's syntactic type (`str_eq(prm.tys[p], "Writ")` / `"IncrRec"`), the rel VOCABULARY (column names/types, row tuple) is inlined per flavor, and the MATERIALIZER is an `nkind` integer switched over five function names in the emitted prelude. Adding a source type (the user's motivating case: a `map` type in Writ, or any user type once the tag system opens) means editing the walker. That is a closed dispatch where the language already owns the open one: traits.

**Decision.** A trait may declare `rel` members; an impl binds each rel to a materializer; a deem!/mapping param typed by an implementing type carries that trait's relations. One declaration surface replaces all three hardcoded heads:

```logos
pub trait GraphSource {
    /// One row per edge of the object graph (the M1a/64dd1286 vocabulary).
    rel edge(parent: i64, key: str, idx: i64, child: i64,
             kind: str, tag: i64, vi: i64, vs: str);
}
impl GraphSource for Writ {
    rel edge = writ_graph_edges;      // fn(&Writ) -> Vec<(i64, str, …)>
}

pub trait EngineState {
    rel trace(epoch: i64, kind: i64, step: i64, delta: i64, total: i64, ns: i64);
    rel epochs(epoch: i64, ins: i64, del: i64, rounds: i64, ns: i64);
    rel tail(epoch: i64, converged: i64, pending: i64, bound: i64, cutr: i64);
    rel controls(epoch: i64, kind: i64, val: i64);
}
impl EngineState for IncrRec {
    rel trace = deem_state_trace;   rel epochs = deem_state_epochs;
    rel tail  = deem_state_tail;    rel controls = deem_state_controls;
}
```

- **Rel naming at the use site**: rel `r` of param `p` is addressable as `p_r`; when the trait declares exactly ONE rel, `p` alone aliases it. This preserves both existing surfaces verbatim: `from g ** .engine e` (GraphSource's single `edge`) and `from e_trace t` (EngineState's four).
- **Impl member contract (v1 = native impls)**: `rel r = f;` where `f: fn(&T) -> Vec<RowTuple>` and RowTuple matches the declared columns positionally. Column types stay i64/str/bool — the same Hash+Eq rule as mapping rel columns (`val_f64` cannot be a rel; the honest boundary stands). RULES-backED impls (`impl GraphSource for MyMap { rel edge { from … } }`) are the M4/2b pairing — they need a primitive access trait beneath them (the per-tag traverse protocol) and arrive with it.
- **Architecture cut — same as fusion (M2b-2)**: Sema owns detection and signatures; the walker consumes a SPEC. Sema keeps a `source_impls_` registry (type → [trait, rels, materializer fn names]), filled by a pre-scan like `mappings_`. At a deem! site, each param whose type has source impls contributes `p:rel=fn(cols…);…` to the `extra` slot beside the rule IR. `register_native_rels` reads the spec instead of comparing type strings; `emit_prelude_oneshot` prints the materializer NAME from the spec — `nkind` and both `str_eq` heads die. `deem!(g: &Writ)` / `deem!(e: &IncrRec)` keep working through blessed built-in impls of these two traits, declared in the stdlib where the materializers live (writ_graph.logos / deem's mapping_state.logos — the latter deleted at P5 with `IncrRec`, so `Writ` is the only built-in left) — the built-ins become the FIRST registrations of the open mechanism, not a parallel path.
- **Generic mappings**: `mapping M<S: GraphSource>(g: &S) { … }` — the bound names the rel vocabulary `g` carries inside the body; Sema checks body sources against it (possible now that rel signatures are Sema-owned); the consumption site (`deem!(w: M)` with `w`'s actual type) instantiates. This is what makes a mapping reusable across Writ and any future graph-shaped type without edits — the user's original ask.

**T4 REFRAMED AND (STATIC HALF) SHIPPED 2026-07-09 (4f0d713c).** The "T4 gates on M4 tag-traverse" premise was WRONG, per the language's own design: native objects are deliberately UNTAGGED — types are known statically or through dyn Trait/TypeId; the tag system is a Writ-style special case. So case 2b's static form needs NO tags: `#[derive_graph_source]` (stdlib metaprog handler) generates the traversal by compile-time reflection — walker + materializer + `impl GraphSource for T` per annotated struct, the same eight-column vocabulary, node id = address, tag = 0. `**`/[*]/{kind}/joins/generic mappings apply to native objects unchanged. Ordering: the pre-scan seeds the natspec BY CONVENTION from the annotation one metacall round before the emitted impl collects; identical re-registration = confirmation (the idempotence discipline spans all three registries, which now ride the sema state snapshot across rounds). f64 leaves: vi = IEEE-754 bits (d9c96eb7), both walkers — bit identity is the honest Eq for floats; the same fix ended the Writ walker's silent f64-value drop. Remaining T4 dynamic half: dyn-Trait fields through the VTABLE + TypeId — the dyn alternative to tags; plus rules-backed impl sugar over the generated base relation if ever wanted (generic mappings already cover the derived-vocabulary case better).

**Slicing**: (T1) grammar+Sema: `rel` members in trait/impl items, signature validation, `source_impls_` registry + pre-scan; (T2) spec through the seam, walker de-hardcoded, stdlib built-in impls, gates = existing wql suites stay green with the switch flipped; (T3) `mapping M<S: Bound>`; (T4, with M4) rules-backed impls. Follows the mapping-item playbook: C++ owns text/names/signatures, Logos stdlib owns Datalog semantics/emission.

**T1+T2 LANDED 2026-07-09.** REL_SIG (262) / REL_BIND (263) parse in trait/impl bodies (contextual `rel`, ordered before the keyword-led members — costless); collect_trait/collect_impl fill `trait_rels_` / `source_impls_`; the natspec (`<regname>=<matfn>[@<module>]:<param>(<col> <ty>,…);`) travels as slot 3 of the unified 5-slot rule-IR ABI `(name, params, extra, natspec, ir)`. The walker is source-type-blind: `register_native_rels` parses the spec (no type-name compares), the prelude prints the spec's materializer, and the chunk imports each distinct materializer module (`native_use_text` — writ_graph and deem imports are now conditional BY CONSTRUCTION, replacing has_engine_param). The Writ/IncrRec built-ins are seeded registrations of the same registry — zero hardcoded source types remain in stdlib/mem/wql. [2026-10-11: the `IncrRec` seed went with the interpreter, e1dd0ac5e; the Writ registration remains.] Deviation from the sketch above, deliberate: a single-rel vocabulary registers under the param name ONLY (no additional `p_r` alias) — one rule, no double registration against the 8-rel cap. Gates: wql_source_trait_e2e (user type + recursion over it + slice join + multi-rel vocabulary), fail unknown-rel / f64-column; entire wql/deem/trama suite green on the de-hardcoded path.

**T3 LANDED 2026-07-09.** `mapping M<S: Bound>(g: &S)` — one type param, one source-trait bound; the source param's type must BE the type param (`g: &S`); scalars = later slice. A generic mapping is a PURE rule module: lower_mapping_def registers it and emits nothing (its rule bodies are validated at first consumption, like templates). Instantiation = fusion: `deem!(w: Reach<Chain>)` checks the bound per-trait (every rel of `trait_rels_[bound]` bound in `source_impls_[concrete]` — by trait, not by name accident), substitutes `&S → &Chain` in the ONE place S appears (the emitted signature), and the standard post-substitution natspec supplies the concrete materializers to the spliced rules. Gates: wql_mapping_generic_e2e (ONE closure mapping over TWO unrelated source types, consumer rel on top, consumer-before-mapping), fail wql_mapping_generic_unbound_fail (missing rel binding named at the site).

**Scalar binding LANDED 2026-07-09.** `mapping Limits(g: &Writ, floor: i64)` consumed as `deem!(w: Limits, floor: i64)` — a mapping's scalar params bind at the consumption site by NAME IDENTITY: the consumer declares a param with the same name and type, and the spliced rule bodies resolve the scalar exactly as the mapping wrote it. No EL rename, no new syntax; missing scalar = named error. Works for generic mappings too (`Far<Chain>(g, min_b)` — the T3 source-param-only restriction is lifted); params after the source must be scalars (i64/f64/str/bool). An explicit-binding sugar (`w: Limits(floor = my)`) remains possible later if two instances of one mapping ever need different bindings in one query. Gates: wql_mapping_scalar_e2e (same query, different bound per call; generic + scalar over a user source), fail wql_mapping_consume_scalar_fail.
