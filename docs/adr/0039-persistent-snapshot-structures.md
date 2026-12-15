# ADR 0039. Memory models, persistence and atomic commitment (Memoria)

Status: ACCEPTED (User,; O2, O4, O6 decided, O1, see Open; the inventory amendments D12 and rows M2g, M3v, M9 added). Proposed. Part of the set under [0032](0032-logos-core-composition.md). Refines [0032](0032-logos-core-composition.md) D7 / row C7 and [0033](0033-incremental-deem-dbsp-translator.md) D6 / row I8; relates to [0034](0034-hest-core-graph-layer.md) D2 / D7 (radii, placement). Inputs: [0017](0017-deem-storage-engine.md), [0018](0018-memoria-port.md), [0020](0020-memoria-container-interface-plane.md), [0027](0027-row-store-tables.md).

Victor, 2026-10-10: «Я не против сделать уровень инкрементности снэпшотами Мемории, но тогда Меморию нужно будет универсализировать… логический концептуальный уровень персистентных снэпшотируемых структур данных и множество возможных реализаций.» And, on the framing: «за системообразующий принцип возьми модели и иерархии памяти, и рассматривай Меморию как систему абстракций над ними. Модель памяти является частью модели вычислений. В обычных ЯП обе модели идут в качестве аксиом, производных от одной-двух целевых архитектур (x86_64/ARM). Logos от этого уходит… есть Rust-bias, наследующий x86_64 (одноранговое адресное пространство, когерентные кэши), но это просто артефакт исторической преемственности. Logos не зависит от аппаратной модели, хотя и для своего удобства структурирует предпочтительную модель в виде LCM.» And: «неизменяемые CoW-узлы, снапшоты, коммиты и дельты — это просто способ организовать персистентность. А последняя нужна для организации распределенного режима, так как предоставляет ценный atomic commitment, на котором можно удобно строить более сложные уровни изоляции.» And: «Writ как частный случай Мемории. Ограниченный по размерам перемещаемый объект с функциями иммутабельности. Writ не персистентен, но Мемория добавляет персистентность и снимает ограничения на размер над Writ данными, организуя последние в контейнеры.»

## Problem

### The memory model is an axiom in other languages; in Logos it is not

A conventional language takes its model of computation, and the memory model inside it, as axioms derived from one or two target architectures: one flat address space, caches kept coherent by hardware, volatile RAM, persistence reached only through IO calls. Rust inherits exactly this (raw pointers into one address space; `&mut` uniqueness and `Send` / `Sync` stated against coherent memory). Logos targets machines where these axioms fail: LCM (internally synchronous xPUs, distributed memory and function blocks, no cache coherence, possibly unreliable channels, ADR 0034), devices with their own memory and storage (a storage device running its own logic), hosts where RAM is a cache over durable media. The x86-host model is one instance among these, not the definition.

### Distributed execution needs atomic commitment; Memoria supplies it, but is described as a library

Once memory is distributed and not coherent (LCM, devices, RAM over durable media, several hosts), a state change that spans more than one agent or level is not made visible by a store instruction; it needs ATOMIC COMMITMENT: a set of writes becomes visible and durable as a whole, or not at all. Persistence is what provides it, and isolation levels (snapshot isolation, serializability, the consistency of a replicated or incremental computation) are built on top of it. Memoria is Logos' persistence framework, so it is the supplier of atomic commitment; ADR 0033 D6 depends on exactly this (a tick is a commit; the parent version is the circuit's z⁻¹). Today the code presents it as a container library with one store and the memory model implicit, and the commitment it provides is local to one RAM level.

### Measured state (2026-10-10)

- **Two persistent stacks, neither stated against a memory model.**
  - `logos.mem.bt` (11 631 lines): `trait Snapshot` (`map.logos:72-135`) — id plane (`snapshot_id`, `snapshot_uid` → `Uid256`), lifecycle (`commit`, `remove`, `status`), lineage (`snapshot_parent`, `has_parent`, `set_as_branch`, `set_as_master`), and residency pins whose leaf form takes a block address (`leaf_pin(*const u8)`, `:132`). `trait Store` is an empty marker (`:52`); no trait says "fork" or "open a container". `Ctr` has `size` only (`:143`). `BtLeaf` / `BtBranch` (`:242-335`) are node-layout traits. `MemoryStore` / `MemorySnapshot` (`memstore.logos`): CoW nodes in RAM, a snapshot DAG with ONE parent per snapshot (`:95`), named branches, status ACTIVE / COMMITTED / DROPPED (`:81-83`), history queries (`:920-1019`), `store_pack`, whole-store `store_save` / `store_load` (`:1196,1281`). There is no transactional backing store under RAM.
  - `logos.lcm.deem.data` (ADR 0017 survivor): `trait IStore` (`store.logos:63`) with multi-parent merge commits (`:80`; `Store::merge` select-one, `handle.logos:409-423`), labels, first-parent `log`; `Arc<dyn BTreeNode>` nodes; no save / load, no pack. Consumers: 28 `data_*` / `derive_branch_node_*` pass fixtures, 1 fail fixture, two examples, `derive_branch_node.logos`.
- **Node placement is a downcast to one concrete store.** Node allocation, child-ref resolution and the directory (`root_of` / `set_root`) are inherent methods of `MemorySnapshot`, reached by a `dyn_data` downcast in every Canon-generated family (`container_item.logos:1228,1231,2688,2695,3055,3062`); `map.logos:70-71` anticipates "a `trait NodeStore: Snapshot` once a second store lands".
- **No difference between snapshots** is computed anywhere (ADR 0017 P1 deferred it; ADR 0020 `:97` asks for `changes(since) → Z-set`; ADR 0033 D6 assumes it).
- **No description of a memory model exists in the language.** The tiers (`module_manifest.cpp:50-62`: lang "synthesizable, static memory", mem + malloc, lcm + virtualised IO / threads / fibers, std + processes / OS IO) are the closest thing, enforced by link order only (ADR 0035 D5 restates them as effect bounds).
- **Writ already is the bounded, relocatable, non-persistent case.** A Writ document lives in a never-move segment arena (`writ/allocator.logos`); references inside data are self-relative. `compactify` copies a document into one contiguous block, "relocatable + serializable as one unit" (`writ/compactify.logos`). `WritObjectData` (`writ/objdata.logos`, ADR 0027 OPEN-1) is one object frozen into a position-independent run, read-only by API (views are `&`), changed by materialise → edit → re-serialize. Nothing in Writ commits, versions or survives the process. Memoria stores Writ data only at one point: `WritObjectData` is the planned key/value cell of a container column (ADR 0027), framed by a u16 in the key column (≤ 64 KiB); `row.logos` and `compactify.logos` are its only users outside `objdata.logos`. ADR 0034 D2 already requires cross-radius payloads to be Writ-representable (`Reloc`).
- **The relational interface of a structure is already model-free.** The source traits (`MapSource`, `OrderedMapSource`, `PositionalSource`, `logos.std.wql.source`) and members (`rel` / `op` / `size` / `order` / `unique`) say what a structure computes, not where its bytes live.
- **Consumers of the current store API**: 104 pass and 19 fail fixtures name `store_new`, `create_ctr`, `memstore` or `Snapshot` (32 `memoria_*`).

## Decisions

### D1. The memory model is an explicit part of the model of computation

A memory model is described, not assumed. It is a hierarchy of LEVELS and the EDGES between them:

- a level states its addressing (byte-addressed / block- or page-addressed / key-addressed), its coherence domain (which agents observe a write, and when; coherent, incoherent, single-agent), volatility, access and failure-atomicity granularity (byte, line, block, page, object), and a cost class (latency, bandwidth);
- an edge states how data moves between two levels (fill, write-back, copy, replication, publication) and with what guarantee (none, atomic per unit, transactional per commit).

The x86-host model is one description (a coherent byte-addressed RAM level; durable storage reachable by IO). LCM is Logos' preferred structured model: per-xPU synchronous local memory, distributed memory without global coherence, message edges. A device that runs logic beside its media is another description. The description is data the compiler and the runtime read (placement, ADR 0034 D7; effect and capability bounds, ADR 0035 / 0036); its surface form is O1.

The Rust-inherited parts of the language (raw pointers, `&mut` aliasing rules, `Send` / `Sync`) are the semantics INSIDE one coherence domain. State that crosses a level boundary or a coherence domain is published by an atomic commit (D2) and read as a committed version, never through a pointer.

### D2. Persistence supplies atomic commitment; isolation is built on it

The primitive Memoria contributes to the model of computation is ATOMIC COMMITMENT over a memory model: a workspace's writes are published as one version, on a level and to the agents of that level, all or nothing. Everything distributed is built on it:

- **Isolation levels** are policies over versions: snapshot isolation (a reader holds one committed version), serializability (commit validates against versions committed since the fork), select-one or relational merge (D8). They are layered above the commit, not inside the structures.
- **Replication and movement between levels** move committed versions; what is committed does not change, so a replica or a cached copy of it needs no coherence protocol.
- **Change** between two versions (`delta_since`) is what a consumer must receive to catch up: a replica, a remote radius (ADR 0034), an incremental circuit (ADR 0033).

How a model REALISES persistence is an implementation choice, not part of the abstraction: copy-on-write trees of immutable nodes with snapshots (today's `logos.mem.bt`), a log of writes replayed over a base, shadow paging, or an existing transactional store behind a seam. The vocabulary (D4) and the laws (D5) say what a committed version promises; D6 records how each covered model keeps that promise.

A program writes against the vocabulary; the same structures run under any memory model Memoria covers, and choosing one is a binding decision, not a rewrite.

### D3. Writ is the bounded case; Memoria lifts the bound and adds persistence

A Writ object is the unit of data in one memory model's terms: BOUNDED in size (one contiguous run, one arena), RELOCATABLE (self-relative references; a frozen run moves between levels and coherence domains as bytes, without fix-up), and IMMUTABLE when frozen (`WritObjectData`: read in place, changed only by producing a new run). It is NOT persistent: freezing gives an immutable value, not a committed version, and there is no lineage.

Memoria is the same data with the two limits removed:

- **Size.** A container organises Writ data into a structure over many bounded runs (a tree of blocks); no single run has to hold the whole value, and a reader touches only the runs on its path.
- **Persistence.** A container lives in a version (D2): its writes are published by an atomic commit, so the data gains durability, lineage and isolation, which Writ alone does not have.

Consequences:

- One data model across both: an element of a container is Writ data; a value read from a container is a Writ view; a value too large or too long-lived for one run becomes a container. The choice is size and persistence, not a different type system.
- Movement: a bounded value crosses a level or a radius as a frozen Writ run (ADR 0034 `Reloc`); an unbounded or persistent one crosses as a committed version and, to catch up, its delta (D2). Both are pointer-free.
- Immutability is shared: Writ's frozen run and Memoria's committed version are the same promise at two scales, so a reader holding either needs no coherence.

### D4. The logical vocabulary

| Trait | Promise |
|---|---|
| `Version` | an identity of a state, ordered within a lineage (`Uid256` remains its boundary representation) |
| `Snapshot` | an immutable cut: reads only; `version()`, `parents()` (≥ 0; more than one after a merge) |
| `Workspace` | a mutable state forked from a snapshot: writes; `commit() -> Snapshot`, `abort()` |
| `VersionStore` | the lineage: `fork(&Snapshot) -> Workspace`, `heads()`, named branches, `log`, `merge` (D8), `release` |
| `Ctr` | a named structure `S` in a cut's directory: opened by id, read through `&Snapshot`, written through `&mut Workspace` (O6: the notion stays; `Persistent<S>` is not introduced) |
| `Versioned` | `delta_since(&Version)`, `version()`: the change between two versions of one lineage, PER SNAPSHOT (O4) — one delta per cut, carrying a `Delta<Row>` for every container of the cut that changed; ADR 0033's `DeltaSource` is this trait |

A persistent structure's relational face is its source declaration (ADR 0032 D4): a persistent ordered map is an `OrderedMapSource` with its members, plus `Versioned`. Node-layout traits (`BtLeaf`, `BtBranch`, `NodeProfile`, `BlockStore`) and residency pins belong to D7, not to the vocabulary.

### D5. Laws

Checked by one law suite run under every memory model (row M6):

1. A committed snapshot never changes: every read of it returns the same answer, on every level it has been published to.
2. A fork's writes are invisible to its parent and to sibling forks.
3. Change capture is exact: for versions `v ≤ w` of one lineage, `state(w) = state(v) ⊕ delta_since(v)` at `w`, as Z-sets over the structure's relation.
4. `delta_since(version())` is empty.
5. Composition: for `u ≤ v ≤ w`, `delta_since(u)` at `w` = `delta_since(u)` at `v` + `delta_since(v)` at `w`.
6. Fork cost is not proportional to the state (the cost class is declared per memory model).
7. A released snapshot is reclaimed once nothing holds it; reading a released snapshot is impossible by construction (lifetimes), not a runtime error.

### D6. Memory models Memoria covers, and how more are added

| Model | Levels and edges | Fork | Diff | Durability |
|---|---|---|---|---|
| **in-memory** | one coherent RAM level; nodes in RAM, shared between snapshots (today's `MemoryStore`) | O(1) (shared directory root) | tree diff skipping shared subtrees by snapshot-id stamp | none beyond an explicit save / load |
| **external memory** | RAM as a cache level over a block device or KV level; fill and eviction edges; a transactional publication edge (commit makes the cut durable on the backing level; eviction writes nothing a committed cut does not already hold) | O(1) | the same diff, over resident or filled nodes | the backing level's |

One framework provides both: tree code, Canon families and the vocabulary are shared; the models differ in the level a node lives on and in what a commit does. A further model (distributed memory without coherence, a device-resident store) is added by describing its levels and edges (D1) and implementing the node-placement seam (D7) for them — not by a new library. The backing level of the external model is itself such a seam (block device, page file, an existing KV store), so existing storage systems are covered by implementing it.

### D7. Node placement is a trait of the model

The `dyn_data` downcast to `MemorySnapshot` is replaced by a placement trait (`NodeStore: Snapshot`, as `map.logos:70-71` anticipates): allocate, resolve, release a node on a level; read and write the directory of a cut. Canon families are generated against it; each memory model implements it. Residency pins (ADR 0025 §7) are a capability of a model with a cache level (`Resident`), asked for only by code bound to such a model.

### D8. Merge

The vocabulary admits multi-parent snapshots (`parents()`): `logos.lcm.deem.data` already has merge commits and branch workflows need them. The merge OPERATION is a policy, not a law: `select_one` (ADR 0017 D2 v0) first; a relational merge (three-way over a structure's relation, ADR 0017 v1) later, with conflicts reported as data. A model that cannot merge declares it. Schema-divergent merge (ADR 0020) stays open.

### D9. Incremental Deem and Hest bind to this layer

- ADR 0033: a circuit's state lives in a `Workspace`; a tick is a commit; the circuit's z⁻¹ is the parent snapshot; input deltas of `Versioned` sources are read by `delta_since`. Checkpoint, fork and replay are vocabulary operations under every model; under the external model a checkpoint is durable. ADR 0033 I8 runs one circuit under both models and requires equal answers per tick.
- ADR 0034: a synchrony radius lies inside one coherence domain; a cross-radius edge carries values that are not pointers (`Reloc`, ADR 0034 D2), typically snapshots and deltas of D2's structures. Placement (ADR 0034 D7) reads the memory-model description (D1).

### D10. What happens to the two stacks

- `logos.mem.bt` becomes the framework: `Snapshot` / `Ctr` split into the vocabulary (D4) and the placement trait (D7); `MemoryStore` is the in-memory model and implements `VersionStore` (single-parent today; `parents()` returns one).
- `logos.lcm.deem.data`: its multi-parent merge and labels are ported into the vocabulary and the framework (ADR 0032 O3), then the package is deleted with its consumers moved (ADR 0032 C7). It does not survive as a model: its tree duplicates `mem.bt` without persistence or pack.

### D12. Amendments from the 2026-10-15 inventory

A census of every persistent implementation in the tree (2026-10-15) found three facts the decisions above did not state:

- **Law 1 is not held by `logos.mem.bt` today.** `Snapshot::commit` flips a status; the generated writers (`insert`, `with_entry`, `remove`, `insert_batch`) do not read it and the nodes keep the writer's stamp, so a handle on a COMMITTED snapshot writes in place. `logos.lcm.deem.data` holds the law by construction (`Snap::commit(self)` consumes). Under D4 a write needs `&mut Workspace` and `commit(self)` consumes it; until that split lands, the writers refuse a non-ACTIVE snapshot (row M2g).
- **Every family is copy-on-write** (row M3v, landed 2026-10-16). `btvec` and `btfl` used to mutate shared nodes in place (their "v0 restriction"), so a fork did not isolate them (law 2); their write walks now own the path first (`node_privatize` per node) and run the in-place algorithm on owned nodes. A refused write (a duplicate multimap key) owns nothing.
- **The element model does not hold a Deem relation.** Keys are fixed-width primitives of at most 8 bytes, values fixed-width or `str`; there is no weight per entry and `insert_batch` admits only a batch that lands whole between two adjacent keys. An incremental circuit's integrals (ADR 0033) need composite row keys (M1w), a Z-set weight and a sorted merge-apply write (`apply_delta`, ADR 0020 requirement 9) (row M9).

### D11. Placement in tiers

The vocabulary and the in-memory model are in the `mem` tier (a persistent structure is a data structure, not IO). The backing-level seam of the external model, and any model whose edges do IO, live in `lcm` / `std` and carry the effects and capabilities of ADR 0035 / 0036.

## Rows

| Row | Content | Acceptance |
|---|---|---|
| M0 | memory-model description (D1): a declaration form for levels and edges; the x86-host and LCM descriptions written; the two D6 models described in it | the descriptions parse and are readable as data (a fixture queries a level's coherence domain) — LANDED (1298e947f, pins 5beeb8dbb): `logos.mem.model.describe`, fixture `memory_model_describe`; row-end corpus run 1118 (12216 passed, 4 disabled) and `logos_09_*` run 1119 (5012 passed). See note M0 |
| M1 | census: every use of `Snapshot` / `Ctr` / `Store` / `store_*` / `create_ctr` / the `MemorySnapshot` downcast / `logos.lcm.deem.data`, mapped to D4 / D7 | ledger file, pinned by a gate — LANDED 2026-10-15: `logos_00_store_api_census`, ledger `tests/logos/store_api.ledger` (95 rows; uses: mem.bt 1029, deem.data 219, compiler 1; 13 downcast sites, 7 of them in 5 tests). The `Snapshot` trait methods are not counted (shared spelling); M2 prices them with the compiler |
| M1w | Writ ↔ Memoria (D3): container cells are `WritObjectData` runs (ADR 0027 OPEN-1 completed); reading a cell yields a Writ view; the frame limit stated per container | a container of Writ objects round-trips; a value over the frame limit is refused at INSERT, not truncated — LANDED: the frame limit is stated per container (`frame_limit()` = a quarter of an empty leaf's free space minus 64 bytes, the bound under which a volume-half split always lands the retried row); `insert` asserts and `try_insert` returns `InsertError::FrameLimit` before any mutation (`memoria_ctr_frame_limit`). Two laws it rests on were broken and are fixed: a leaf split now gives the moving rows' bytes back (`PDT_CAP_EXACT`), and a `str`-key branch reserves for every separator growing to `STR_KEY_RESERVE`. `entry { key: K, val: WritObjectData }` stores an object per cell (tag ++ tagless run, `logos.lcm.canon.writcell`); `insert_obj` / `try_insert_obj` / `get_obj` (an owned copy, read in place by the typed views) — every root kind round-trips across commit and fork (`memoria_ctr_writ_cells`). Open: reading a cell in place without the copy (the leaf's VLE bytes are not 8-aligned) |
| M2 | vocabulary (D4) and laws (D5) in the `mem` tier | trait fixtures; the law suite compiles against a reference model — LANDED 2026-10-15: `logos.mem.version.{vocab,laws,reference}`. `Snapshot` / `Workspace` (`commit(self)`, `abort(self)`) / `VersionStore` (`type Ws: Workspace<Snap = Self::Snap>`, `release` consumes, `fork_cost`); versions are `u64` in this step, with the `Uid256` boundary unchanged. The law suite (laws 1, 2, 6 and lineage) runs against the reference model (full copy on fork, a sorted `Vec`, no shared algorithm with `mem.bt`) and against a canary whose forks share rows, which must violate laws 1 and 2 (`version_laws_reference`). Law 7 and law 1 by construction are pinned by refusals (`version_read_after_release_refuse`, `version_snapshot_write_refused`). Laws 3–5 arrive with `Versioned` (M5); `MemoryStore` becomes an instance at M3 |
| M2g | write-after-commit refused by `logos.mem.bt` writers (D12); retired by the D4 type split in M3 | a write through a handle on a committed snapshot is refused; fixture pair (refused / admitted on a fork) — LANDED by [ADR 0042](0042-memoria-error-resolutions.md) E4b: every generated writer checks `write_entry` before it writes and a committed snapshot refuses with `StoreErrorKind::ReadOnly` (`Retry`); `create_ctr` / `remove_ctr` refuse with `CtrError::ReadOnly`. Fixture `pass/memoria_write_refused_readonly` holds both halves (refused on the committed snapshot, admitted on a fork). |
| M3 | the in-memory model as an instance: `logos.mem.bt` split into vocabulary and placement; `NodeStore` replaces the downcast in Canon (D7) | every `memoria_*` / `ctr_*` / `deem_*` store fixture green with unchanged answers; downcast census → 0 — M3a LANDED: `trait NodeStore: Snapshot` (`root_of`, `root_of_mut`, `set_root`, `assert_writable`, `as_any`) and `Snapshot::node_store()`; Canon and the tests recover the in-memory snapshot through the checked `memory_snapshot_of` (store API census MSDOWNCAST 13 → 0; `memoria_node_store_absent_refused`). M3b LANDED: `trait StoreProfile: NodeProfile { type Store: BlockStore + NodeStore }` binds a node profile to its model (Memoria's profile carries its store types); `CowProfile::Store = MemorySnapshot`. The engines (btvec, btfl, the map splice in pack) take `&P::Store`; the Canon families recover `<P as StoreProfile>::Store` through the checked `store_of` and name no model (`memoria_store_of_other_model_refused`). `memory_snapshot_of` remains for the in-memory model's own tools and engine tests. Open: the `vocabulary` / `placement` module split of `logos.mem.bt` |
| M3v | `btvec` / `btfl` copy-on-write (D12) | a fork isolates a vector and a multimap: writes to the fork leave the parent's answers unchanged — LANDED 2026-10-16: `memoria_fork_isolates_{vector,multimap}` (every write kind, one container each; both leaked before) |
| M4 | merge and labels ported from `deem.data` (D8, D10); `deem.data` deleted, its fixtures ported | `data_merge_heads`, `data_dag_topology` ported and green; package gone — M4a LANDED 2026-10-16: the in-memory model's lineage carries merge parents and labels (`store_merge` select-one, `store_parents`, `store_set_label` / `store_label`, `store_log` first-parent, `store_roots`; save format 2 keeps them; pack keeps a dropped snapshot a merge still names); ported as `memoria_merge_heads` and `memoria_dag_topology`. M4b LANDED 2026-10-17: Canon gained what the remaining `data_*` fixtures used — `is_empty` / `contains_key` / `clear` on `ordered_map`, a `str` KEY (VLE key column kept in byte order, VLE branch separators, `btss_remove_bytes`), `try_open_ctr`, and the runtime-typed `entry { key: DView, val: DView }` map (`logos.lcm.canon.dvmap`: order-preserving key bytes, tags in the user-metadata slot, `InsertError`); the uncovered fixtures ported as `memoria_ctr_map_edges`, `memoria_ctr_str_key`, `memoria_dview_map`, the examples moved to Canon; `logos.lcm.deem.data`, `derive_branch_node` and the covered/internal fixtures deleted. |
| M5 | `delta_since` (shared-subtree skipping diff) | laws 3-5 on randomized histories; diff cost measured against state size — LANDED (27a81b955; the row note was left out then): `bt_delta` (mem.bt ops, generic over the node traits) walks one container's trees in two cuts as two frontiers in key order, each subtree carrying a fence (the max key before it); the lagging side advances, and when both sides' next subtree is the same block (copy-on-write shares what a write did not touch) the block is skipped whole. The answer is the Z-set state(next) − state(base): +1 added, −1 removed, a changed value both. Canon families with FSE values get `delta_from(&self, base)`; a container the base cut lacks counts as empty. `memoria_delta_laws`: a randomized 4-cut history (20000 entries, then 300 / 300 / 5 random inserts / replaces / removes): law 4 for every cut, law 3 for every ordered pair, law 5 for every u ≤ v ≤ w; cost: five point changes open 12 nodes where the full state is 127 (asserted ≤ 60). Valgrind clean. |
| M6 | the law suite run under every model | a planted law violation in a test model turns it red — LANDED: laws 3-5 joined the suite (`MapDelta` probe, compared as Z-sets); the suite runs under the reference model (`version_laws_reference`, `delta_since` by a sorted merge) and under the in-memory model (`version_laws_memory`: MemoryStore, a Canon map as the probe, `delta_from` as `delta_since`). Planted violations: a shared-rows model violates laws 1-2, a lossy-delta model (drops replaced values) violates laws 3 and 5, under both models. The external model joins with M7 |
| M7 | the external memory model: backing-level seam, fill / eviction / transactional publication; a block-device / page-file backend first. Specified by [ADR 0040](0040-block-level.md) (ids, stores, reclamation, history; rows B0-B5). Seam (B0) LANDED (deem 4fb5cb57c, 1bee22d93, a4efbc16b). LANDED with ADR 0040 B5 (deem 22c831f5e): the law suite and every store fixture green on the RAM device (B2, `logos_09_devstore_*`) and under a bounded cache (B4, `logos_09_devcache_*`); a committed checkpoint survives restart and injected crashes (B3, `memoria_store_file_device`, `logos_09_store_file_device_crash`) | law suite green; a committed snapshot survives a process restart; store fixtures run unchanged under both models |
| M9 | element model for relations (D12): composite row keys over Writ cells (M1w), a weight per entry, `apply_delta(sorted batch)` | a Z-set of struct rows round-trips; an interleaving delta batch merges; weights cancel to absence — LANDED: a persistent Z-set is an `entry { key: str, val: i64 }` ordered_map (Canon emits `impl ZStore`, lcm.canon.metaclass); a row is a `RowKey` (lcm.canon.zset): a tuple encoding whose byte order is the row order (big-endian integers, sign bit flipped for signed, strings with NUL escaped and a 00 00 terminator), at most STR_KEY_RESERVE bytes. `zset_apply(sorted batch)` adds weights and removes a row whose weight cancels, after checking the whole batch (unsorted, too long: refused, nothing applied); `zset_apply_rows` sorts and coalesces typed rows; `zset_rows` reads them back (`memoria_zset_rows`: random batches with repeats, negative weights and interleaving rows across commits and a fork, against a model kept on the struct's fields). Open: the apply is one point write per row, not a leaf-batch merge; a Writ row (`WRow`) as a key needs canonical key bytes for Writ values (ADR 0027 OPEN-2) |
| M8 | ADR 0033 binds to this layer (D9): circuit state in a `Workspace`, I8 under both models | one circuit, two models, equal per-tick answers. LANDED (deem 3854771bb, 9a2536036, a0caca782): `memoria_circuit_stored`; corpus runs 1100+1101 (1100 died on an lt sqlite lock after 8800 passed; 1101 ran the other 3402): 12198 passed, 4 disabled. See note M8 |

Ordering (2026-10-15): M2g first (a soundness hole, independent); M3v with M3; M9 before M8 (not before ADR 0033 I2: the academic translator's integrals are written against D4 over a reference model, M2). Ordering against the set: M1-M3 (with M1w) before ADR 0033 I2 (so the translator's state model is written against D4); M4 with ADR 0032 C7; M5, M6, M8 before ADR 0033 I8 (M8 needs M7 for the second model). M0 runs alongside and feeds ADR 0034 D7 and ADR 0035 / 0036. ADR 0033 I2-I7 do not wait: they run on caller-provided deltas.

### Note M0: memory-model descriptions

- **Form (O1).** A description is a Writ-SDN document: `model`, `levels`, `edges`. `logos.mem.model.describe` reads it into `MemoryModel { name, levels: Vec<Level>, edges: Vec<Edge> }`; it lives in `mem`, since a description is data and reading one does no IO (D11).
- **A level** has a name, `addressing` (byte, block, page, key), a coherence `domain`, `volatile`, `atomicity` (byte, line, block, page, object), and a cost class: `latency` (ns, us, ms) and `bandwidth` (GB/s, MB/s, KB/s). A domain has a name, `coherence` (coherent, incoherent, single-agent), `agents` (who observes a write: one, group, all) and `visible` (when: immediate, fence, commit). Levels that name the same domain share it.
- **An edge** has `from`, `to`, `movement` (fill, write-back, evict, copy, replication, publication, message) and `guarantee` (none, atomic-unit, transactional). D1's list gains `evict` (D6: the external model's eviction writes nothing) and `message` (LCM's edges between xPUs).
- **Refusal.** A document is refused, never read in part: a missing or ill-typed field, a value outside its enum, an unknown key, a duplicate level, or an edge naming an undeclared level. `ModelError` names the reason.
- **Built-in descriptions** (the `.writ` files beside the module, read by `include_str!`):
  - `x86_host()`: coherent byte-addressed RAM (domain host); durable block storage (domain io) reached by copy.
  - `lcm()`: per-xPU local memory (domain xpu, a group of agents); distributed key-addressed memory without coherence (domain cluster, visible at commit); a message edge between local memories, transactional publication local → distributed, fill back.
  - `memoria_in_memory()`: D6's in-memory model, one coherent RAM level.
  - `memoria_external()`: D6's external model, a RAM cache over a block backing level; fill, evict (guarantee none), transactional publication.
- **Queries.** `level(name)`, `domain(name)` (a level's coherence domain), `edges_from(name)`.
- **Acceptance.** `memory_model_describe`: the four descriptions print back field by field, against an expectation written from the documents. Four domains are queried, and an undeclared level answers none. A fifth document spells every enum value the built-ins leave out. Seven malformed documents are each refused with their reason.
- **Controls** (each red, tree restored): K1 `lcm.writ`'s distributed level made coherent; K2 the unknown-key check removed; K3 the undeclared-level check on an edge's `to` removed.
- **Not covered.** No consumer reads a description yet: placement (ADR 0034 D7) and effect/capability bounds (ADR 0035 / 0036) are their own rows. A description is not tied to the store that implements it (`MemoryStore`, the device store): the binding is D7's seam.

### Note M8: a stored circuit

Decided (User): the workspace is the truth and the circuit's heap state is a cache, and the truth is the sources' integrals plus the output's, not each state field.

- **What is stored.** A circuit's state is a function of its sources' integrals; the D9 oracle checks exactly that. Each stored circuit keeps one persistent Z-set (M9) in the workspace. A row is a u32 tag followed by the row: the tag is the source's index, or the source count for the output. A tick is one commit: `circuit_tick` (lcm.canon.zset) steps the circuit and applies the tick's input deltas and output delta as one sorted batch. Every circuit shape works unchanged, Fix included; no state field has a codec.
- **Open.** `circuit_open` steps the stored integrals once into a new circuit (`StoredCircuit::replay`), then compares the output with the stored output integral. A difference is `false`: rows tampered with, or a translator whose answers changed since the rows were written. Open costs O(state) of recompute. Checkpoint, fork and replay are store operations: open at any snapshot, fork it, tick on.
- **Which circuits.** `impl StoredCircuit` is emitted for a top-level circuit whose source rows and output rows all have a row codec (`logos.mem.collections.rowkey`: integers, bool, String, and tuples of them up to arity 12). A circuit with another row has no impl, and storing it fails to compile. f64 has no codec, since a circuit row is a Z-set key and f64 is not one; the translator refuses an f64 row before this point. A member's previous round (Rec) is not a caller's source and is not stored.
- **Failure.** On `TickError::Store` (a row longer than STR_KEY_RESERVE), the circuit has stepped and the Z-set has not. The caller aborts the workspace and reopens the circuit from the parent.
- **Codec move.** `RowKey` moved from lcm.canon.zset to logos.mem.collections.rowkey, which circuit.logos imports, so that emitted code can name it; a metaprogram's `use` loads no module.
- **Acceptance.** `memoria_circuit_stored` has three circuits: a join with a group, a recursive rel grouped by nested time, and rows with a String containing a NUL plus a bool. They run 24 random ticks under the heap store and the RAM-device store, and every tick's output equals a plain circuit's. The plain circuit equals the one-shot query over the integrated inputs (D9). The fixture also checks:
  - checkpoint: the tick-10 snapshot opens as the tick-10 outputs;
  - replay: a fork of it steps the recorded ticks to the same outputs;
  - fork: a tick on the fork only gives the plain circuit's delta, and the master head still opens as before;
  - restart: a published, reopened device store opens as the final outputs;
  - tampered: a stored row refuses to open.
- **Controls.** Each makes the fixture fail:
  - tick_rows stores no source: checkpoint, replay, fork and restart are false;
  - replay does not compare the output: `tampered false`;
  - circuit_tick stores nothing: checkpoint, replay, fork and restart are false;
  - every source has tag 0: the program traps.
- **Not covered.** Per-field write-through, which would remove the open recompute, is open until that recompute is measured as too slow. `Versioned` sources (`delta_since` as the tick's input) are ADR 0033 I8.

## Open

- ~~O1~~ DECIDED (User): Writ documents (data, not syntax), with the x86-host and LCM descriptions as the first instances. The alternatives were a manifest section and a `memory_model` item.
- ~~O2~~ DECIDED 2026-10-15 (Victor): `Workspace` and `Versioned`.
- O3. `delta_since` across branches: within a lineage only (`v ≤ w`), or also between siblings through the common ancestor.
- ~~O4~~ DECIDED 2026-10-15 (Victor): PER SNAPSHOT — all containers of a cut are one workspace and share one logical history, so a delta is a cut's.
- O5. Concurrency inside a level (SWMR, ADR 0018 M5): a property of the model or a law.
- ~~O6~~ DECIDED 2026-10-15 (Victor): `Ctr` stays (a named structure in a cut's directory).
- O7. Whether a Memoria block (node) is itself a frozen Writ run, making D3 literal at the node level (one relocation and view machinery for both), or only a container's cells are Writ data.
- O8. Positioning of a walk: by ordinal or by key. The generated `LeafWalk` is bounded by ordinals (`at`/`endr`), so a key-bounded window pays the rank (`Branch::size_prefix` in `seek_key`) even when it holds at most one row. On a Deem point get over `Map<u64,u64>` that is about 295 of 12,134 instructions at `-O2` and 1,261 of 14,571 at `-O0`, against `find`, which descends without a rank (ADR 0026 F4, `bench/deem_point_get`, measured 2026-10-13). The walk vocabulary should let a key-bounded window carry a leaf position without an ordinal.
