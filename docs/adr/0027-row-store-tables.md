# ADR 0027 — row-store tables and indexes: Memoria as an OLTP engine

Status: PARTIALLY IMPLEMENTED (checked). Accepted as direction (User + Claude PAIR); OPEN-1 resolved by `WritObjectData` (3dfbfa91c). Landed: S1 `WRow` (e4563ce91, `writ/row.logos`), S3 `RowRef`/`RowBuf` (9167660b1), S4 relation widening (#322 closed: dfc32bbc6, 0f3063975; `nullable` became an `Option<T>` column), S4.5 (3dfbfa91c). S2 `TableMetadata`. Not started (no code in the tree): S5–S9, S11–S13; S5 decided (see the re-derivation); OPEN-2 (canonical key bytes) still open (`objdata.logos` comment).
Scope: two new container kinds (clustered and heap tables), the `Row` /
`TableMetadata` pair they store, the container-registry and dispatch extensions
they need, and the Deem-side consequences. Builds on ADR 0020 (container plane),
0023 (node-stream CRUD), 0024 (typed plan IR), 0025 (batch/cursor plane).

## Problem

Memoria today can hold a document collection — `Vector<Writ>` is roughly
MongoDB's model — and cannot hold a table. Every row carries its own schema, so
a fixed-schema workload pays document overhead on every row, and Deem has no
source whose relation is wider than two columns.

**MEASURED, not asserted.** A Writ row is an `ObjectMap`: open addressing,
initial capacity 8, grows x2 above load 0.75, slot = 2 AnyVal = 16 B, header
`{count, cap, data}` = 24 B.

| fields | geometry | bytes/row | payload | overhead |
|---|---|---|---|---|
| 4 | cap 8 | 24 + 128 = 152 | 32 | x4.75 |
| 6 | cap 16 | 24 + 256 = 280 | 48 | x5.8 |

And the decomposition is NOT "the schema is repeated": key strings are already
interned per arena, so a field costs one 8-byte key reference, not its name. What
repeats per row is the 24-byte header, the key word per field, and — the
dominant term — **the empty slots of a per-row hash table**: a power-of-2 table
at load <= 0.75 wastes 25-50%. Every row carries a hash index over its own
fields.

## Why not the packed column buffer

`PdtBuf` (the port of `PackedDataTypeBufferT<DataType, Indexed, Columns,
Ordering>`) is a vectorised columnar format oriented to READS, and it is the
wrong substrate for a write-oriented wide table for three reasons, two of them
hard:

1. **A hard width ceiling.** `pdtbuf_format` asserts
   `slots <= 64` ("slot count exceeds the PkdAlloc bitmap word"), and a VLE
   dimension takes TWO slots. So ~64 FSE columns or ~32 VLE columns — a wider
   table does not format, at all.
2. **It must fit one block.** At the default `leaf_bytes = 4096`, a 2-column map
   holds ~250 rows/leaf; a 50-column table at 8 B/cell holds ~10, before
   per-dimension metadata and the SUM index. Fanout collapses and every insert
   splits.
3. **Write cost is linear in width.** One row insert is N dimension insertions,
   each pricing and shifting its own payload under the exact-prepare law
   (`prepared_bytes == consumed_bytes`, asserted per mutation). The row store
   writes one byte range, one prepare/commit.

`Row` and `TableMetadata` are zones, not packed buffers: no block-fitting
constraint, no slot ceiling.

## The substrate is already named

`stdlib/mem/bt/btfl.logos`, the N-DataStream free-layout B+tree prototype
(Memoria `bt_fl`), states its own client list:

> bt_fl stays the reusable substrate (**vector-of-structs, queue, table-rows**
> sit on the same prototype without multimap baggage)

Multimap is its only client today. Both tables here are further clients, so
neither is a new subsystem: records of N streams ordered relative to each other,
layout carried by an SSRLE symbol sequence as the last stream of every leaf, a
cut at any structure position projecting into each stream via `rank_eq`. A
record whose runs do not fit a leaf is the prototype's ordinary case — which is
exactly the "zone spans blocks" mechanism the row store needs, already built.

---

## D1 — two tables, not one

**`ClusteredTable`** — over `Multimap`-shaped bt_fl: stream 0 is the ordered
navigation key (MAX measure in branches). Every clustered table has a primary
key.

**Heap table** — keyed by a SYSTEM identity, not by ordinal. An ordinal is a bad
row identifier: it does not survive a deletion. The fix is a system `u64` column,
an OID, so the heap table is logically `Map<u64, Row>` — a monotone synthetic key
where the clustered table has the user's. Insertion takes `max(OID) + 1`, which
means appends at the end only; for a non-clustered table that is not a
constraint.

⚠ **BOTH TABLES ARE THEREFORE ONE SHAPE**, and the emitter arm's parameter is
narrower than D1 first said: stream 0 is an ordered key in both cases, and the
only difference is WHO SUPPLIES IT — the user's primary key, or a generated OID.
That makes S5's "one arm, parameterised" nearly free rather than a discipline to
maintain.

⚠ **`max(OID) + 1` IS CHEAP BUT MUST NOT BE DERIVED FROM THE TREE.** Cheap:
stream 0 already carries a MAX measure in branch nodes for navigation, so the
maximum is O(1) from the root — the measure the clustered table needs anyway is
the one that allocates OIDs. But an empty table has no maximum, so deleting the
last row would restart the sequence and RESURRECT retired identifiers, which is
exactly what an OID exists to prevent. The next OID is therefore state, and it
belongs in the container's metadata document (D5) where it costs nothing — the
same discipline as D3's monotone column IDs, for the same reason.

**The base container is `Map<K, V>`** (D8), with one nuance: for `V == Writ` it
is a Map over **BTFL**, not over BTSS as today. That is expressible without a new
mechanism — the factory generates per CONFIG and the config carries the value
type, so the substrate is chosen by the same arm that chooses the key supplier.
⚠ It must be the SAME branch point, not a second one: ADR 0026 measured what
divergent branches in this emitter cost (a `bool` read-back rule present in three
sites of four, and a whole container kind that could not be built).

The two differ in stream 0 (ordered key vs ordinal) and share everything else:
the row format, the metadata pair, the assembly path, the Deem relation.

## D2 — `Row` is a structure inside Writ, not a container

A dedicated container for `Row` would cost its own root overhead. Instead `Row`
is an object type inside a Writ document and `TableMetadata` is an ordinary Writ
container (a map over columns). The price is uniformity's: 16 bytes per row — the
8-byte document header plus the tag's padded 8-byte slot (D4). Everything else — arena, `AnyVal`,
tags, `ArenaString`, arrays, nested objects, the copy/clone/serialize kernel,
self-relative anchoring — is reused unchanged.

Access is through the metadata, by design:

```logos
let meta: TableMetadata = table.get_metadata();
let row:  Row           = table.get_row(0);
let v                   = meta.get(row, 0);   // value of column with ID 0
```

## D3 — the `Row` format

Same IDEA as `TinyObjectMap` — presence bitmap, popcount indexing, values
compacted in key order — and a separate object type, not a generalisation of it.
(TOM's `schema_type_code_` word discriminates schemas built OVER a TOM —
`LirArenaRoot`, `ImportTable`, AST node classes, `match` variant dispatch — 60+
live sites. A row needs no discriminator: it has one schema and it is external.)

```
[DocumentHeader]  8 B  — an at-rest AnyVal (D4: it stays 8)
[TypeTag]         8 B  — variable-length, padded to the 8-byte boundary
[Row, 8-aligned:]
    atom 0        : bits[0:47] presence bitmap | bits[48:63] size   (<= 64K columns)
    atoms 1..M-1  : presence bitmap
    AnyVal[]      : inline, compacted in column-ID order, present columns only
                    (large values ride the Ref arm into the same arena)
```

Consequences, each load-bearing:

* **`M` is derived from the ROW's own highest set bit, not from the table's max
  column ID.** Column IDs only grow and are never reused, so a long-lived table's
  ID space is sparse and high; sizing `M` from the table would make every row pay
  for the schema's whole history. Reading a column above a row's own maximum is
  "absent" by bounds.
* **No `version_tag`.** Monotonic IDs plus NULL-as-absent give schema evolution
  directly: a row predating a column simply has no bit for it, a dropped column
  is marked dead in metadata and its stale bits are ignored. This holds under one
  rule, which is therefore part of the format: **a column's type change allocates
  a NEW ID.** (Values are self-describing, so a reader would SEE a wrong type —
  but reuse must still be forbidden.)
* **NULL is free.** `AnyVal`'s zero word is null and the bitmap bit is 0, so an
  absent value occupies nothing. What the bitmap and the null word distinguish —
  SQL NULL versus "this column did not exist in this row's era" — is a semantic
  decision for the metadata, not the format.
* **Self-description survives.** `AnyVal` is one 8-byte word: `word & 1 == 1` is
  a Pod carrying a 7-bit type code and an i56 value; otherwise a self-relative
  Ref to a tagged object. A scalar column carries its own type inside the word we
  already pay for — no per-value `TypeTag`, no per-row schema redundancy, and a
  row remains decodable without its metadata. Metadata carries names, order,
  declared types and liveness — not decodability.
* **Projection becomes meaningful.** Column i's slot is `popcount(bitmap below
  i)`, i.e. `ceil(i/64)` popcounts — not a decode of columns 0..i-1. `select (a,
  b)` over a 50-column table does not cost `select *`. No Deem source has had a
  reason for projection pushdown before; this is the first.

| 4-column row | bytes | payload | overhead |
|---|---|---|---|
| `ObjectMap` today | 24 + 8x16 = 152 | 32 | x4.75 |
| **`Row` as a Writ structure** | 8 hdr + 8 tag + 8 atom + 32 = **56** | 32 | **x1.75** |

(With D4's withdrawn 4-byte header it would have been 44 / x1.375. The 12 bytes
are the price of not forking the document format; see D4.)

## D4 — WITHDRAWN: `DocumentHeader` stays 8 bytes

An earlier draft shrank `DocumentHeader` from 8 bytes to 4, on the reading that
it holds a root OFFSET: the tag would then fit the remaining 4 bytes of the same
8-byte slot and a row would save 8 bytes.

**It does not hold an offset. It holds an `AnyVal`** — checked on both sides:

```cpp
struct DocumentHeader { AnyVal root; };      // include/logos/writ/document.hpp
```
```logos
pub root: UnsafeCell<i64>,                   // stdlib/lang/writ/container.logos
// "the top-level WAny stored as its raw 8-byte word (0 = null/unset)"
```

and an `AnyVal` has three arms: null, a **Pod** carrying a 7-bit type code with an
i56 value INLINE, and a self-relative Ref. So a document whose root is a scalar
holds it in the header with no arena allocation at all, and 4 bytes cannot carry
an i56.

Shrinking would therefore mean choosing one of: kill the Pod arm (every scalar
root costs an allocation plus a tag — a silent regression across all of Writ),
shrink Pod to ~i24 (a third behaviour class where there is one today), or fork
the format so only `Row` has the short header (no breakage elsewhere, but two
document shapes to tell apart).

WITHDRAWN. The 8 bytes are not worth any of the three today. `Row` pays the
ordinary Writ overhead — 8-byte header plus the tag's 8-byte slot — and the
format question can be reopened if the per-row bytes ever start to matter.

## D5 — container metadata, three modes — for EVERY container

**A container may carry a `CtrMetadata` document, and what the container IS is a
fact in that document, not a property of its type.** If the metadata is a
`TableMetadata`, the container is a Deem table; the table's kind — clustered or
not — is a field there too. So "is this a table?" is answered by READING, which
is the same discipline `ctr_meta` already serves ("needs NO compile-time
knowledge of the container's type: `container_ids()` + this is a full catalog of
an opened store").

⚠ This collapses D1 one step further. The two tables were one emitter shape, then
one library shape; they may be ONE WRAPPER reading a discriminator, since
clustered and heap differ in who supplies the key and that is a metadata fact.
Decide when S6/S7 are written, not before — but do not build two types out of
habit.

The mechanism is not the table's. Every container gets the same one: a small Writ
document that lives in the root block while it is small and spills to its own
container when it is not. For a table that document happens to be
`TableMetadata`; for anything else it is whatever that container needs. The
table's requirement is therefore satisfied by generalising a facility the store
already half has, not by adding a table-specific one.

1. **In the root block** — for small metadata. This mode largely EXISTS: a
   container root already carries two Writ metadata slots, the schema slot
   (`ctr_publish_meta`) and a client slot (`set_ctr_user_meta`); both survive
   root changes and the block grows to fit.
2. **In an associated container** (`Vector<u64>`-shaped), fitting entirely in a
   leaf, read in place from it.
3. **Same, assembled into a buffer/zone** when it spans leaves.

**DECIDED: the mode is DERIVED FROM SIZE, never recorded.** The input is a
`TableMetadata` (a Writ container); its size chooses where it goes. Nothing
stores a mode number, so nothing can drift out of agreement with the bytes.

The reader needs no mode field either, because the root slot's CONTENT
discriminates: it holds either the metadata document inline (mode 1) or a
reference to the container holding it (modes 2/3) — the same self-description
the rest of Writ relies on, applied one level up.

Mode 1's threshold is not a new constant, it exists: `META_MAX_BLOCK` = 1 MB
(`stdlib/mem/bt/meta.logos`), "nodes grow by doubling up to 1 MB", and the
comment there already names the overflow destination — "a metadata fragment past
that belongs in a store-side `Map<str, Writ>`, not in the node". Mode 2 is that
sentence, implemented.

Modes 2 and 3 are not a stored property either: they are the SAME
in-place-versus-assemble decision as `RowRef`/`RowBuf` (D10/D11), taken at read
time from whether the document fits one leaf. One mechanism, three users — rows,
metadata, and any future large value.

⚠ 1 -> 2 promotion is automatic but STRUCTURAL: it allocates a container and
registers it in the dirmap with `top_level = 0` (D7). A metadata write can
therefore create a container, and the promotion must be transactional with the
write that triggered it — a half-promoted table has its metadata in neither
place.

## D6 — metadata is cached in a per-snapshot instance pool

Re-reading metadata on every table access is too expensive. When a container's
wrapper is first opened its metadata is read and kept IN the wrapper; opening the
same container again in the same snapshot reuses it.

That requires a **bijection `CtrID -> wrapper`**, held by the snapshot wrapper.
Without it "the same container" is not a well-defined thing and two wrappers
would hold two copies of one document.

THE ORACLE HAS THIS, and the port should follow it
(`~/cxx/memoria/containers/include/memoria/core/container/ctr_instance_pool.hpp`):

```cpp
std::unordered_map<CtrID, CtrRefHolder*> instances_;          // the bijection
CtrPtr get(const CtrID& ctr_id, StoreT store)                 // reuse or miss
CtrPtr put_new_instance(const CtrID&, std::unique_ptr<CtrT>&&)
```

held per snapshot as `std::shared_ptr<CtrInstancePool<Profile>> instance_pool_`
(`stores/.../memory_cow/common/snapshot_base_cow.hpp`), constructed in the
snapshot's constructor.

⚠ THE DETAIL THAT MAKES IT A CACHE rather than a registry: `release_ctr_instance`
does NOT erase the entry when the last handle dies. It moves the holder,
detaches the instance from the store, and keeps it in the map; a later `get`
finds `!is_in_use()` and REATTACHES it. So reopening a container in the same
snapshot is a reattach, not a re-read — which is precisely the property that
makes the metadata read amortised.

WHAT THE PORT MUST DECIDE, because Logos is not C++ here:

* **Aliasing.** Our container handle is a VALUE (`{snap, ctr_id}`). A bijection
  to a shared wrapper introduces aliasing, and two `&mut` paths to one wrapper is
  exactly what the borrow checker refuses. The shape that survives: the POOL owns
  the wrapper and the cached metadata, the handle stays a value carrying a
  counted reference, and every mutable path goes through the pool. C++ solves it
  with `shared_ptr`; we cannot copy that verbatim.
* **Invalidation.** Metadata evolves APPEND-ONLY (monotone column IDs, D3), so a
  mutable snapshot refreshes a cached document rather than invalidating it. No
  reader can be looking at a column that stops existing.
* **Scope.** The pool is PER SNAPSHOT, which is not an implementation detail but
  the correctness condition: a fork must see its own metadata, and a cache shared
  across snapshots would hand it the parent's.
* **The API already anticipates this.** `create_ctr_rc` / `open_ctr_rc`
  (`stdlib/lcm/canon/metaclass.logos`) return `Rc<RefCell<C::Handle>>` on a thread-local
  Rc plane, and the comment beside them names the destination outright: "the
  design destination is a pool of ready handles inside the snapshot (Drop ->
  pool — open question), which these signatures already permit". So the pool
  needs no API change, and the Rc plane answers the aliasing question above by
  construction: the pool owns, handles are counted clones.
  The oracle answers the flagged open question too — `release_ctr_instance` does
  NOT erase on last release; it detaches and keeps the entry, and the next `get`
  reattaches.
* **What it saves, measured against the current path.** `ctr_meta(ctr_id)` today
  is `root_of(ctr_id)` — an O(log D) dirmap descent — plus reading the document
  out of the root block, on EVERY access. That is the per-call cost the cache
  removes.
* **It is also the applied layer's hook (D8).** An application-level wrapper —
  a table, an index — needs somewhere to keep derived state, and the container
  wrapper is where it belongs: the bijection already makes "the same container" a
  single object, so anything hung on it is shared by construction and released
  with the snapshot. The wrapper therefore offers a general interface for that,
  not a table-specific field. `TableMetadata` is then simply the first client of
  a facility every applied wrapper will want.

## D7 — `top_level` in the container registry

The registry is the **dirmap**: a CoW `Map<CtrID, root>` whose leaf values are
container roots. Listing must distinguish roles — `ClusteredTable` is top-level,
its metadata container is nested — so the registry grows a bitmap column, one
bit per container, `1` = top-level. Memoria upstream has this.

⚠ The dirmap is a `Map`, and wave-0 admits **exactly two** entry columns
("wave-0 `kind ordered_map` supports exactly two entry columns"). A third column
is the same declaration-plane restriction the tables themselves need lifted, so
either it is lifted first, or the bits are packed into the existing value cell,
or the flags live in a parallel container. Lifting it is the honest fix and is
shared work with D9.

## D8 — the applied layer lives ABOVE Memoria, and Memoria does not learn about it

An earlier draft of this ADR extended block-level dispatch so a superstructure
could reuse a base container and still be recognised: a second type code beside
the base's, in the block header or in root metadata.

**That is rejected, and the oracle rejected it first.** The pair that once
carried it (`container_type_hash_` for the base, `owner_type_hash_` for the
applied) is gone from Memoria, and the reason is not an accident of refactoring:
pushing APPLIED containers down to Memoria's level is overengineering. Memoria's
business is base containers — `Map<K, V>` and the rest — and what a container is
FOR belongs to the layer that has a purpose.

So:

* `ClusteredTable` and the heap table are APPLICATION-LEVEL wrappers over a base
  container and its cursors. Memoria stores `Map<K, Writ>`; that it is a table is
  not a fact Memoria holds, checks, or dispatches on.
* No second type code. No block-header change. No dispatch extension. The
  question that OPEN-2 asked — whether dispatch ever starts at a block with no
  root in hand — dissolves, because there is no applied code to recover.
* Where an applied wrapper needs to cache state, it does so through an interface
  ON the Memoria container wrapper (D6), which already exists to hold exactly
  that: the per-snapshot instance pool makes "the same container" a single
  object, so state hung on it is shared by construction and dies with the
  snapshot.

⚠ CONSEQUENCE THIS ADR MUST FOLLOW THROUGH ON, and it is structural: if the
table is a wrapper rather than a container kind, then it needs no `kind` arm in
`container_item.logos` at all. What the factory must learn is only the base —
`Map<K, V>` over BTFL when `V` is a Writ — and the table becomes library code
plus a hand-written Deem source declaration, exactly the shape
`impl OrderedMapSource for BTreeMap` already has for a hand-written type. That
shrinks S5 to the base arm and turns S6/S7 into library slices. It also removes
the drift surface ADR 0026 warned about, because no new emitter arm appears.

## D9 — the relation widens

No source today declares a relation wider than two columns: `OrderedMapSource`
is `entry(key, val)`, `PositionalSource` is `row(pos, val)`, and the container
emitter states the wave-0 restriction outright. A table's relation is
`entry(c1..cN)`. This ADR needs that lifted, and lifting it also closes ADR 0026
F6 and F8 (`order`, `unique` — capabilities a source has and cannot state), so
the declaration vocabulary should grow once, for all of them:

    rel entry(c1: T1, …, cN: TN);
    op  entry.<col> <cmp> = <producer> exact;
    size entry = <fn>;
    order entry = <col>;
    unique entry = <col>;          -- new; closes 0026 F8
    nullable entry.<col>;          -- new; the table's own need

**Amended 2026-10-09 (#322).** The relation was never two-column outside the
Canon `ordered_map` emitter, whose leaf is a (key, val) pair: a hand-written
source declares `entry(c1..cN)` today (`pass/deem_source_wide_e2e`), and the
emitter's error now says so. `unique` landed (ADR 0026 F8 closed). `nullable`
is NOT a keyword: a column that may be absent is typed `Option<T>`, as in Rust
— the decision is the column's type, and the type system already carries it.

## D10 — a key's value sequence IS the row's buffer

For a clustered table, `K -> sequence` is not "many rows per key": the sequence
is the BUFFER holding that row's Writ document.

* **fits a block** — the in-block buffer is used DIRECTLY, no copy. It is 8-byte
  aligned, which is exactly what a Writ document needs: objects are 8-aligned and
  every reference resolves self-relatively from its own address, so the document
  is readable where it lies;
* **spans blocks** — it is read into a memory buffer first, and only then is it a
  document.

So "a zone split across blocks" needs nothing new — it is bt_fl's existing run
mechanism — and the two cases ARE D11's `RowRef` / `RowBuf`, which makes that
split a consequence of the storage model rather than a choice this ADR makes.

## D12 — a secondary index points at the row's IDENTITY

For a clustered table a secondary index entry is `indexed value -> PRIMARY KEY
value`, not a physical address: rows move under CoW and split, so nothing else is
stable. A lookup is therefore two descents — the index's, then the table's — and
that is the cost of the design, accepted.

The heap table takes the same shape with its OID in place of the primary key, so
indexes are uniform over both tables: `key -> identity`, where identity is
whatever stream 0 holds. One mechanism, and it needs no knowledge of which table
kind it indexes.

## D11 — four consequences that are decisions, not details

**Row-view provenance.** "Fits a block — read in place; spans — assemble into a
buffer" gives one `Row` behind two ownerships: a borrow of a leaf, or ownership
of a temporary. One type over two provenances is the class the D1 borrow-checker
arc spent thirteen rounds on and the reason `#[borrow_carrying]` exists (ADR
0025). DECISION: two types — `RowRef` (holder borrows the leaf, residency
applies) and `RowBuf` (holder owns the assembled arena) — with an explicit
constructor from the first to the second. The fast path stays a borrow and says
so in the type.

**Two mutation protocols meet.** A Writ object grows by appending to its arena; a
row inside a leaf grows under the container's byte budget with `prepared ==
consumed`. This is the one place where reuse ends and real work begins; it is its
own slice and does not block the format.

**What a batch is.** ADR 0025's pull unit is a LEAF and its access is columnar
(`key_at` / `val_at`). For a row store a batch is a set of ROWS and `val_at`
becomes "address the row, popcount to the column". The declaration does not move
(`rel entry = <producer>`), but the natspec `b` flag comes to mean a second
thing. Decide before the emitter arm exists — ADR 0026 measured what happens when
emitter arms diverge (a `bool` read-back rule present in three sites of four,
and `kind vector` with a bool column could not be built at all).

**A third emitter arm costs drift, not just code.** Each `kind` is an arm in
`container_item.logos`, and arms demonstrably drift. Both tables should share one
arm parameterised by stream 0's role, not become two.

---

## OPEN-1 — RESOLVED: neither. `WritObjectData` — a tagless object run, the
## type a fact in container metadata

**The question dissolved instead of being answered.** OPEN-1 asked whether the
comparable-key type set is closed (generate a dispatch) or dynamic (metadata the
only source). The resolution (Victor + Claude PAIR, 2026-08-18) is a third
shape that needs NO per-type generation and still leaves Deem statically typed:

**`WritObjectData`** (`stdlib/lang/writ/objdata.logos`): one Writ object
serialized as a contiguous, position-independent byte run — the object starts at
byte 0 and carries **no in-band type tag**. The tag is externalised: for a
container column it is ONE fact in the container's metadata (D5), shared by
every entry of the column. This works because Writ object code never reads its
own `obj[-1]` — the in-band tag is read only by the `WAny` dispatch layer — so a
typed view (`&WString`, `&WArray<WAny>`, …) reads a tagless root in place.
Inner objects keep their tags; only the root's is externalised.

* **Bytes.** A scalar entry is 8 raw bytes — parity with today's `u64` cell, no
  regression; an object entry is its arena image, root at 0, references
  self-relative, size padded to a multiple of 8, base 8-aligned (zone-compatible).
  The earlier sketch — key as a one-value Writ document, 16 B/scalar — is
  SUPERSEDED by this: strictly fewer bytes and no per-entry header at all.
* **Homogeneity is structural, not checked.** One tag per column means there is
  nothing to compare type-wise per comparison: the comparator is chosen ONCE
  when the wrapper opens (dispatch on the metadata tag), and the per-compare
  type-mismatch error the dynamic option implied disappears from the design.
  Type errors exist only at the two gates: INSERT (value's dynamic type vs the
  column's declared tag) and OPEN (the wrapper's declared type vs `ctr_meta` —
  filling a documented hole: today's generated `open` checks nothing).
* **Deem stays statically typed.** The relation column types live in the
  wrapper's `impl … Source<K, V>` declaration; the open-time gate pins them to
  the metadata, after which the generated plan uses the fast path
  unconditionally. Dynamics in the representation, statics in the plan.
* **Mutation protocol.** The run is read-only by API; mutation is
  materialise → edit the document → re-serialize (`wod_serialize` /
  `materialize`), which is D10/D11's `RowRef`/`RowBuf` split applied to any
  object, not just rows.
* **The key column caps the FRAME, not the type.** The Memoria key column
  frames a `WritObjectData` with a u16 length (keys ≤ 64 KiB, 2 bytes of
  framing); the type itself carries no limit — a value column or an array
  element stores any length.
* Implementation facts the resolution rests on: `compactify` gained a
  `compactify_obj(dst, p, tc, depth)` entry (the type code supplied by the
  caller, for tagless roots) and a **root-first allocation law** — every arm
  allocates the object header before its buffers, so an exact-size second pass
  lands the root at the fresh arena's first allocation and the tag slot is
  dropped by taking the run from `data+8`.
* Hardening this points at (small, separate): `WAny::ref_to` is safe-by-
  signature but unsound-by-contract (accepts any pointer; over a tagless run it
  would read foreign memory at `base-1`) — it should go behind `unsafe`.

Consequently S5's base container is keyed and valued by `WritObjectData` runs
over BTFL; the factory needs ONE configuration, not a dispatch over a type set.

**OPEN-2 — canonical bytes for byte-compared keys.** `wod_serialize` is
DETERMINISTIC (the exact-fit arena is zeroed before the copying pass, so the
same value serializes to identical bytes — pinned by test) but NOT CANONICAL
across differently-built equal values: a `W_MAP` is copied in the source
table's slot order, so two logically equal maps built in different insertion
orders (colliding keys placed oppositely) produce different runs; and the copy
keeps growth-friendly capacity (arrays: next power of two ≥ 8; maps: 2× slots),
so the run is larger than minimal. Byte EQUALITY is therefore a sound "equal";
byte INEQUALITY is not yet a sound "different". This does not block the key
plane's common cases — a scalar run (8 raw bytes) and a string run
(vlen + payload) ARE canonical — but before a map- or array-keyed column
compares or hashes RUNS as key identity, one of: (a) a canonicalising
serialize for keys (key-ordered rehash + exact-size copies — a cost decision
inside the ONE shared clone walker), or (b) a structural comparator that walks
the two runs instead of `memcmp`. Decide at S5.

---

## Slices

Dependencies are real; the order below is the dependency order, and the two
groups marked ∥ are independent of each other.

| # | slice | depends on | note |
|---|---|---|---|
| S1 | `Row` object type + popcount access | — | ✅ LANDED (e4563ce91, `WRow`) — format only; no container |
| S2 | `TableMetadata` as a Writ container | — ∥ | ✅ LANDED (5f1f7e644, ledger c5d3330c0): `logos.mem.writ.table`, fixture `writ_table_metadata`; row-end corpus run 1124 (12227 passed, 4 disabled), `logos_09_*` run 1125 (5031 passed). See note S2 |
| S3 | `RowRef` / `RowBuf` + the assembly path | S1 | ✅ LANDED — D11; borrow-carrying; residency is the holder's own borrow (the §7 pin ladder still has no caller) |
| S4 | relation widening (`entry(c1..cN)`, `unique`, `nullable`) | — ∥ | ✅ LANDED (#322 closed; `nullable` = `Option<T>` column) — closed 0026 F8; F6 (`order` on BTreeMap) still open |
| S4.5 | `WritObjectData` (tagless run + external tag) | — | ✅ LANDED with OPEN-1's resolution |
| S5 | base arm: `Map<K,V>` over BTFL, K/V = `WritObjectData` | S1, S4, S4.5 | Memoria-level; no table kind; u16 key framing |
| S6 | `ClusteredTable` wrapper | S5, S13 | LIBRARY, not a kind; PK = the base's key |
| S7 | heap-table wrapper (`Map<u64, Row>`, OID) | S5, S13 | LIBRARY; next-OID in metadata |
| S8 | metadata modes 2/3 | S2 | D5 |
| S9 | dirmap `top_level` | S4 or a packing decision | D7 |
| S11 | mutation protocol reconciliation | S3, S6/S7 | the real work |
| S12 | indexes | S6, S7 | D12; `key -> identity`, two descents |
| S13 | instance pool (`CtrID -> wrapper`) + metadata cache | S2 | D6; per snapshot |

## Re-derivation (after ADR 0039 / 0040)

The slices were written before Canon, the store vocabulary and the block level. Checked against the tree at f5da11af8:

| slice | as written | now |
|---|---|---|
| S2 | valid | a Writ document in the container's user-metadata slot (`MemorySnapshot::set_ctr_user_meta`, mode 1 of D5). LANDED, see note S2 |
| S5 | premise moved; DECIDED (User): a key always fits one block. A value bounded by the block (a block may be large, 1 MB and more) is a `Map<K, V>` over BTSS, today's Writ cell. A value of unbounded size is a `Map<K, V>` over BTFL whose value is a variable-length byte array crossing block boundaries; a large object is written into it. A Writ value then has no zero-copy read: its bytes are assembled into one contiguous buffer (`RowBuf`) first. A type that admits chunking may keep a zero-copy read per chunk. Steps: (a) BTFL: a key's value bytes continue across blocks (v0 asserts "spanning inserts land later in 8a2"), with remove and merge over the byte stream; (b) the factory chooses BTFL for an unbounded value at the same branch point that chooses BTSS; (c) Writ over it: write the run, read by assembly; (d) a cursor and a Deem source; (e) keys other than `u64` | the Writ value plane landed on BTSS, not BTFL: an `ordered_map` with `val: WritObjectData` is a `str`-value family whose cell is the type tag plus the tagless run (`lcm/canon/writcell.logos`), bounded by `frame_limit()` (a quarter of an empty leaf's free space), not by a u16 frame. The Canon `multimap` family over BTFL holds two `u64` streams only. A row larger than `frame_limit` therefore needs one of: a BTFL value stream (D1 as written), or BTSS cells that span leaves. Keys: `logos.mem.collections.rowkey` (ADR 0039 M8/M9) is an ordered, canonical encoding of integers, bool, strings and tuples of them, so OPEN-2 remains open only for map- and array-valued keys. The tag is per cell, not one fact per column (OPEN-1); the column's domain in `TableMetadata` is the INSERT gate's input either way |
| S6, S7 | valid | library wrappers over S5; the handle is `Arc<dyn Snapshot>` (Workspace is implemented only by the reference model) |
| S8 | valid | user metadata is mode 1 only, capped by `META_MAX_BLOCK`; promotion must also be in the device publication image (ADR 0040 B2/B5) |
| S9 | premise moved | the registry is `mem/bt/dirmap.logos`, a hand-written two-column CoW map (`DIR_KEY`, `DIR_REF`), not a Canon `ordered_map`; a `top_level` bit is a dirmap node and publication-format change, not a lift of the emitter's two-column rule |
| S11 | valid | `insert_obj` re-serializes a whole cell; no in-leaf row edit exists |
| S12 | valid | index keys can be `RowKey` bytes |
| S13 | valid | nothing landed; `create_ctr_rc` / `open_ctr_rc` still allocate per call; `ctr_meta` / `ctr_user_meta` are inherent `MemorySnapshot` methods, so the pool is per snapshot of that store |

### Note S2: TableMetadata

- **Where.** `logos.mem.writ.table` (`mem`: it holds a `Vec` and `String`s). `TableMetadata { kind, columns, next_oid }`; a column is `{ name, ty, nullable, live }` and its ID is its index.
- **IDs (D3).** `add_column` allocates the next ID and refuses a duplicate live name or an empty one; the ID space is capped at 65535 (`WRow`'s span field). `drop_column` marks a column dead and keeps it; `retype` drops and re-adds the name under a NEW ID. IDs are never reused.
- **Types.** A column's type is a value DOMAIN (`int`, `bool`, `float`, `string`, `array`, `map`, `row`), not a Writ type code: an `int` value is an inline i56 or a boxed i64/u64, a `float` a boxed f32/f64, so one code per column (OPEN-1's sketch) would refuse half of an `int` column.
- **Reads.** `get(row, id)` is null for a dead or unknown column and for a column absent from the row.
- **INSERT gate.** `check(row)`: every present live column holds a value of its domain; a present null only where the column is `nullable`; no bit past the ID space. Bits of dead columns are ignored (D3's stale bits).
- **OID (D1).** `take_oid` on a heap table returns the next identity from metadata (from 1, monotone); a clustered table refuses it.
- **Document.** `{ table, next_oid, columns: [ { name, type, nullable, live } ] }`. `to_writ` builds it, `from_writ` reads it from any root and refuses a missing or ill-typed field, an unknown kind or type, a non-positive `next_oid`, a duplicate live name. `blob()` writes the store's `[u64 size][root word][tag][run]` currency from `wod_serialize`, the first producer of a run-time document for the metadata slots (every earlier caller passed an `@`-literal).
- **Acceptance.** `writ_table_metadata`: IDs, the gate's admissions and three refusals, drop / retype / stale bits, heap OIDs, document round trip, the blob through a Memoria container's user slot (the frozen parent does not see it), eight documents read or refused.
- **Controls** (each red, tree restored): K1 the domain check removed; K2 `drop_column` does not mark the column dead; K3 `blob` writes no tag.
- **Not covered.** The table does not yet own a container (S5-S7); metadata past `META_MAX_BLOCK` (S8); the pool (S13).

## What this ADR does not do

It does not retire `Vector<Writ>`, and it does not compete with it. Since `Row`
is a Writ structure, the document container and the table share the ENTIRE value
machinery — they differ in the root object type and in where the schema lives.
Heterogeneity stays available where it is wanted and stops being charged to rows
that do not want it, from one codebase.

**It does not make a table a Memoria concept** (D8). Memoria gains one base
capability — `Map<K, V>` over BTFL when the value is a Writ — and nothing that
knows the word "table". The tables are wrappers above it.

It does not specify indexes beyond D12 and S12. A secondary index needs the
relation widening (S4) and the registry roles (S9) before it can be stated at
all, and it too is a wrapper: `key -> identity` over a base container.
