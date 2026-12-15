# ADR 0027 — row-store tables and indexes: Memoria as an OLTP engine

Status: IMPLEMENTED except S15 (SUM keys on BTSS, User: later) and OPEN-2 for map- and array-valued keys (checked). Accepted as direction (User + Claude PAIR); OPEN-1 resolved by `WritObjectData` (3dfbfa91c). Landed: S1 `WRow` (e4563ce91, `writ/row.logos`), S3 `RowRef`/`RowBuf` (9167660b1), S4 relation widening (#322 closed: dfc32bbc6, 0f3063975; `nullable` became an `Option<T>` column), S4.5 (3dfbfa91c). S2 `TableMetadata`. S5(a) BTFL runs across leaves (note S5(a)). S5(b), (c) `value unbounded;` (note S5(b)). S5(d1) global multimap cursors, S5(d2) the Deem source with a lazy value handle, S5(d3) the same handle over the BTSS `str` and Writ maps (notes S5(d1), S5(d2), S5(d3)). S5(e1) integer and `bool` keys through a key codec (note S5(e1)). S5(e2a) the BTFL branch separators in their own slot, S5(e2b) the BTFL bytes key form, S5(e2c) the codec bytes form `OrdRow`, S5(e2d) the explicit codec choice (note S5(e2)). S9 the dirmap `top_level` flag (note S9). S8 metadata modes 2/3, with removing a container (note S8). S13 the per-wrapper instance pool, the snapshot on `Rc` (note S13). S6/S7 the two tables as library wrappers, with a key-ordered scan and a Deem source (note S6/S7). S11 the mutation protocol: (a) the one-step replace of a bounded map's variable-length value, (b1) the in-place same-length overwrite and (b2) the one-splice replace of an unbounded map's value, (c) column edits on both tables (note S11). S12 indexes: a unique index as a Set and a non-unique one as a Multimap (User), kept by the tables, read as Deem sources (note S12). S14 SUM keys on the unbounded maps, with `shift` (note S14); S15 (SUM keys on BTSS) open. S5 decided and landed in steps (a)–(e), see the re-derivation. OPEN-2 (canonical key bytes) is open only for map- and array-valued keys: `logos.mem.collections.rowkey` (ADR 0039 M8/M9) encodes integers, bool, strings and tuples of them canonically.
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

## OPEN-2 — the row type a query sees

Blocks ADR 0020 step 5 (an index as an access path).

- **Decision so far (User).** The table's Deem view is typed. Its row type is not a Logos `struct`, which is too poor for the job. The candidate is a dedicated schema in the Writ format. It needs a design stage of its own.
- **The mechanism (User).** The same as a container's configuration (ADR 0021): a Writ document embedded in Logos, which may hold language types as values (`@type(T)`), and a type parameterized by a `WritStatic` document is identified by the document's byte hash (`type.identity.wstatic-config`). The difficulty is that a table's metadata then comes in two fragments:
  - a TYPE-level fragment, which makes the type the query is checked against;
  - an INSTANCE-level fragment, which describes one table and does not make a new type.
- **Today's fields against the two fragments** (a starting point for the design, not a decision):
  - plainly instance-level: `next_oid` and each index's `ctr`;
  - what a query reads, so candidates for the type: the kind, each column's id, name, type and nullability, and which columns are indexed and whether uniquely;
  - in tension with a fixed type: `add_column`, `drop_column` and `retype` change the schema at runtime, and `retype` gives the column a new id (D3). If the type fragment names only the columns a query reads and is checked against the instance's schema at open, schema evolution does not make a new type, and a dropped or retyped column the type names fails at open.
- **Why the view must change.** The table's source is `entry(key, val)`, and `val` is a `TableRow` handle. A query cannot name a column, so `where r.qty == 4` cannot be written and the planner has no predicate to answer with an index. The planner side exists: a source may declare `op entry.<col> eq|ge|le = f exact` on any column, and `access_plan` prefers a point probe over a range over a scan.
- **What the schema holds today** (`logos.mem.writ.table`):
  - a `Column` has `name`, `ty: ColType` (`int`, `bool`, `float`, `string`, `array`, `map`, `row`), `nullable` and `live`;
  - a dropped column stays as `live = false`, so an absent cell (the column is not in the row's era, D3) differs from a present null (SQL NULL);
  - an `IndexDef` has `col`, `unique` and `ctr`;
  - `array`, `map` and `row` carry no element or field types;
  - the schema is runtime data, but a Deem plan is fixed at macro expansion.
- **Questions for the design stage.**
  - How a query names the schema at compile time, and how the schema is checked against `TableMetadata` at open.
  - How the absent-versus-null distinction reaches a column's type.
  - Whether the schema declares the indexed columns, so that the view declares their `op`s, and how that is checked against the attached indexes.
  - Element and field types of `array`, `map` and `row` columns.

---

## Slices

Dependencies are real; the order below is the dependency order, and the two
groups marked ∥ are independent of each other.

| # | slice | depends on | note |
|---|---|---|---|
| S1 | `Row` object type + popcount access | — | ✅ LANDED (e4563ce91, `WRow`) — format only; no container |
| S2 | `TableMetadata` as a Writ container | — ∥ | ✅ LANDED (5f1f7e644, ledger c5d3330c0): `logos.mem.writ.table`, fixture `writ_table_metadata`; row-end corpus run 1124 (12227 passed, 4 disabled), `logos_09_*` run 1125 (5031 passed). See note S2 |
| S3 | `RowRef` / `RowBuf` + the assembly path | S1 | ✅ LANDED — D11; borrow-carrying; residency is the holder's own borrow (the §7 pin ladder still has no caller) |
| S4 | relation widening (`entry(c1..cN)`, `unique`, `nullable`) | — ∥ | ✅ LANDED (#322 closed; `nullable` = `Option<T>` column) — closed 0026 F8; F6 (`order` on BTreeMap) closed later (a357cfbec) |
| S4.5 | `WritObjectData` (tagless run + external tag) | — | ✅ LANDED with OPEN-1's resolution |
| S5 | base arm: `Map<K,V>` over BTFL, K/V = `WritObjectData` | S1, S4, S4.5 | Memoria-level; no table kind; ✅ LANDED as re-derived (bounded value → BTSS, unbounded → BTFL byte stream; steps (a)–(e), see the re-derivation table) |
| S6 | `ClusteredTable` wrapper | S5, S13 | LIBRARY, not a kind; PK = the base's key; ✅ LANDED (rows by key, schema, scan, Deem source), see note S6/S7 |
| S7 | heap-table wrapper (`Map<u64, Row>`, OID) | S5, S13 | LIBRARY; next-OID in metadata; ✅ LANDED (scan, Deem source), see note S6/S7 |
| S8 | metadata modes 2/3 | S2 | D5; ✅ LANDED, see note S8 |
| S9 | dirmap `top_level` | S4 or a packing decision | D7; ✅ LANDED: a third leaf column (User), see note S9 |
| S11 | mutation protocol reconciliation | S3, S6/S7 | the real work; ✅ LANDED: (a), (b1), (b2), (c); see note S11 |
| S12 | indexes | S6, S7 | D12; `key -> identity`, two descents; ✅ LANDED: (a) unique (Set) and non-unique (Multimap) wrappers, (b) tables keep them, (c) Deem sources; see note S12 |
| S13 | instance pool (`CtrID -> wrapper`) + metadata cache | S2 | D6; per snapshot wrapper; ✅ LANDED, see note S13 |
| S14 | SUM keys: `measure sum(key)` | S5 | User (a separate row) and (semantics, scope); ✅ LANDED for unsigned keys on `value unbounded` maps: BTFL storage, remove, `shift`, Canon admission, the map's surfaces; see note S14 |
| S15 | SUM keys on the bounded BTSS families | S14 | OPEN; User: later. Priced: a SUM key column in the BTSS algebra kernels (`alg_kernel_with_entry`), the `child_key`/base hooks in the generic descents and cursors (`mem/bt/ops.logos`), the gap handed across leaves on remove and merge, the surfaces: ~600–1000 lines touching every BTSS family. The alternative priced with it, a `measure sum(key)` map always backed by BTFL with FSE value streams (~150 lines), departs from D1's bounded → BTSS and was not chosen |

## Re-derivation (after ADR 0039 / 0040)

The slices were written before Canon, the store vocabulary and the block level. Checked against the tree at f5da11af8:

| slice | as written | now |
|---|---|---|
| S2 | valid | a Writ document in the container's user-metadata slot (`MemorySnapshot::set_ctr_user_meta`, mode 1 of D5). LANDED, see note S2 |
| S5 | premise moved; DECIDED (User): a key always fits one block. A value bounded by the block (a block may be large, 1 MB and more) is a `Map<K, V>` over BTSS, today's Writ cell. A value of unbounded size is a `Map<K, V>` over BTFL whose value is a variable-length byte array crossing block boundaries; a large object is written into it. A Writ value then has no zero-copy read: its bytes are assembled into one contiguous buffer (`RowBuf`) first. A type that admits chunking may keep a zero-copy read per chunk. Steps: (a) BTFL: a key's value bytes continue across blocks (v0 asserts "spanning inserts land later in 8a2"), with remove and merge over the byte stream: LANDED, note S5(a); (b) the factory chooses BTFL for an unbounded value at the same branch point that chooses BTSS: LANDED, note S5(b); (c) Writ over it: write the run, read by assembly: LANDED, note S5(b); (d) a cursor and a Deem source: (d1) the multimap cursors over spanning runs LANDED, note S5(d1); (d2) the Deem source, the value a LAZY HANDLE (User) LANDED, note S5(d2); (d3) the same handle over the BTSS `str` and Writ value maps LANDED, note S5(d3); (e) keys other than `u64`: (e1) integer and `bool` keys through the codec `OrdU64` LANDED, note S5(e1); (e2) a bytes key form in BTFL with a `rowkey` codec: (e2a) the branch separators in their own slot LANDED, note S5(e2); (e2b) the key kind LANDED, note S5(e2); (e2c) the codec's bytes form LANDED, note S5(e2); (e2d) an explicit codec choice LANDED, note S5(e2) | the Writ value plane landed on BTSS, not BTFL: an `ordered_map` with `val: WritObjectData` is a `str`-value family whose cell is the type tag plus the tagless run (`lcm/canon/writcell.logos`), bounded by `frame_limit()` (a quarter of an empty leaf's free space), not by a u16 frame. The Canon `multimap` family over BTFL holds two `u64` streams only. A row larger than `frame_limit` therefore needs one of: a BTFL value stream (D1 as written), or BTSS cells that span leaves. Keys: `logos.mem.collections.rowkey` (ADR 0039 M8/M9) is an ordered, canonical encoding of integers, bool, strings and tuples of them, so OPEN-2 remains open only for map- and array-valued keys. The tag is per cell, not one fact per column (OPEN-1); the column's domain in `TableMetadata` is the INSERT gate's input either way |
| S6, S7 | valid | library wrappers over S5; the handle is `Rc<dyn Snapshot>` `Arc` before (Workspace is implemented only by the reference model) |
| S8 | valid | user metadata is mode 1 only, capped by `META_MAX_BLOCK`; promotion must also be in the device publication image (ADR 0040 B2/B5). LANDED, see note S8: the nested container is an ordinary directory entry, so publication and save carry it |
| S9 | premise moved | the registry is `mem/bt/dirmap.logos`, a hand-written two-column CoW map (`DIR_KEY`, `DIR_REF`), not a Canon `ordered_map`; a `top_level` bit is a dirmap node and publication-format change, not a lift of the emitter's two-column rule. DECIDED (User): a third leaf column of flags. LANDED, see note S9 |
| S11 | valid | `insert_obj` re-serializes a whole cell; no in-leaf row edit exists |
| S12 | valid | index keys can be `RowKey` bytes |
| S13 | valid | LANDED, per wrapper rather than per snapshot entry (User: a snapshot is single-threaded; each wrapper has its own pool), see note S13; `create_ctr_rc` / `open_ctr_rc` still allocate a handle per call, which is correct because the handle is a value |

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

### Note S5(a): BTFL runs across leaves

- **Shape.** A key fits a leaf; its run does not have to. Rows that do not fit continue in leaves that hold no key. Such a leaf's parent row has CNT0 = 0 and has no max of its own (the C++ `Optional` max); its MAX cell holds the FILL, the previous row's MAX (0 at row 0), so the column stays non-decreasing and a lower bound for a key past the run passes over it. `br_refill_from` re-derives the fills after every branch write (insert, split, update, splice, merge, removal) and scans to the end of the branch: one write can insert several keyed rows.
- **Append.** `btfl_append_rows(key, s, rows)` adds rows of stream `s` to the end of `key`'s run. The descent routes AFTER the key (the first row whose max exceeds it, `btfl_find_child_after`; `BtflBranchRef<N, P, 1>` under the shared `bt_ins_rec`), so it lands on the leaf that holds the next key, the run's end lying just before it. The leaf step places the longest prefix that fits (bisection over the exact dry-run price); if none fits, it splits at the run's end and places into the left end, else the right start. A split that placed nothing is progress; the caller descends again.
- **Insert.** A leaf with two keys or more still splits key-aligned at the middle key; one with fewer (one key and a long run, or only a run's tail) splits at the entry's position. A split that left the entry out is reported and the insert descends again (`BtflEntry.done`).
- **Read.** `btfl_key_stream` reads in global terms: the run is the symbol range [key, next key), projected into the stream by global rank (`btfl_rank_at`) and read leaf by leaf (`btfl_stream_rows`).
- **Remove.** `btfl_remove` removes the symbol range [key, next key) leaf by leaf, descending by position (`bf_child_at_pos`). Removing the last entry leaves one empty leaf made like the old leaves (FSE or VLE) carrying the root's documents; before, the root was rebuilt as an FSE leaf without them. Leaf merge prices each stream by its own descriptor and payload and moves VLE spans; before, it priced and copied every stream as FSE cells, which lost VLE bytes.
- **Batch.** A batch landing in a leaf that starts with a run's tail goes in entry by entry (the splice's repack is entry-aligned).
- **ABI.** `BtflEntry` gained fields: a break, so 0.86.0.
- **Acceptance.** `memoria_btfl_spanning`, against a model (sorted keys, run lengths, values a function of key and index) after every mutation: btfl_check, per-stream totals, every key's run, seek rank, select(0, i). Sections: FSE (appends up to 300 rows onto random keys of 768-byte leaves, new keys between and past spanning keys, batches, removals; longest run 1531), edge (keys 0 and u64::MAX with spanning runs, append to a missing key refused, emptying), VLE (byte spans; every row read back through the global select), wide (a run of 8000 rows, removed in one call).
- **Controls** (each red; inlined copies, tree untouched): K1 no refill (code 103, the check); K2 `find` reads only the key's leaf (110); K3 removal stops at the key's leaf (102); K4 leaf merge copies VLE as FSE cells (abort in the VLE section).
- **Not covered.** The Canon multimap's key and value cursors were leaf-local (`btfl_entry_stream_count`, `btfl_entry_seek`); step (d1) replaced them. CoW: the new descents own their paths (`bf_own_path` after the key, `bf_own_path_pos`), exercised only by single-snapshot trees here.

### Note S5(b): `value unbounded;`

- **Surface.** A container body clause, `value unbounded;`, next to `kind`, `entry`, `measure`: `container Docs { kind ordered_map; entry { key: u64, val: WritObjectData } value unbounded; measure max(key); }`. Sema records it in the spec line as a trailing `|value=unbounded` segment, written only when the clause is present, so every existing spec line is unchanged. Sema refuses another word (`value takes unbounded`), a second clause, and the clause inside a stream block. Canon refuses it on a kind other than `ordered_map`, on a key other than `u64` (until step (e)), and on a value other than `str` or `WritObjectData` (a fixed-size value is always bounded).
- **Branch point.** The decl site's CFG document carries `"bound": "unbounded"` (and `"writ": "1"` for a Writ value); the value slot is the `"str"` VLE tag either way. `__container_factory` reads `bound` and emits the BTFL family (`emit_btfl_bytes_family`) where it would otherwise run the BTSS one; the CFG differs, so the family hash differs from the bounded map of the same entry.
- **Family.** `Btfl<2, _>` made by `btfl_create_shaped` with stream 1 VLE. `insert(key, &[u8])` replaces: it removes a present key, inserts the key alone, then appends the value as rows of at most an eighth of a leaf (`btfl_append_rows`). `get(key, &mut Vec<u8>)` finds the run's global row range (`btfl_run_of`: the stream-1 ranks at the key's position and at the next key's) and copies the payload leaf by leaf (`btfl_vle_rows_bytes`). Also `contains_key`, `remove`, `len`/`size`, `check`, `level`, `create`/`open` through `CtrFamily`.
- **Writ.** `insert_obj` writes the cell bytes (`writ_cell_bytes`: tag ++ run) as the value; `get_obj` assembles the run and reads it back (`writ_of_cell`): an owned copy, no zero-copy read. There is no frame limit and no `try_insert_obj`.
- **Acceptance.** `memoria_ctr_writ_unbounded` (4 KB leaves): five Writ objects from 8 bytes to 200 KB (a 120 KB string, an array of 4000 strings) through a commit, read back byte-equal; a fork replaces a large value by a small one and a small one by a large one and removes one, its parent unchanged; emptying, then a value again; byte strings of 0, 1, 511, 512, 513, 4096, 65537 and 400000 bytes (lengths around the row cut), replacement of the longest; `btfl_check` after each step. Refusals: `container_value_{bounded,duplicate,in_stream,kind,key_type,type}_fail`.
- **Not covered.** A cursor and a Deem source (step (d)); keys other than `u64` (step (e)); the value is rewritten whole on every insert (S11).

### Note S5(d1): multimap cursors over spanning runs

- **Engine.** `btfl_key_run(n, s)` is the `n`-th key's run in stream `s` as a global row range (the stream-`s` ranks at the key's position and at the next key's or the end); `btfl_run_of(key, s)` is it at the key's rank. `btfl_row_at(s, row)` is a global row's leaf and local index. The leaf-local `btfl_entry_stream_count` and `btfl_entry_seek` are deleted (generic, so the ABI spec does not change).
- **Canon multimap.** `seek(n)` keeps the run's range and the container in the key cursor; `val_count` is the range's length; `key_cur.seek(m)` selects row from + m, invalid at m >= count. New `append(key, vals)` grows a run past a leaf (`btfl_append_rows`); before it no Canon path created a spanning run.
- **Acceptance.** `memoria_multimap_spanning_cursors`: twelve keys on 512-byte leaves, six rounds of appends of 150 to 350 values onto every third key (longest run 592 values, level 2); after each round every key is read by `find`, `val_count` and the value cursor at every m, past-the-end cursors invalid; append to a missing key refused.
- **Controls** (each red through `lt run`): K1 a run ends at the tree's end; K2 `btfl_row_at` returns the symbol index, not the stream row; K3 the value seek drops the run's start. `memoria_example_multimap` and `memoria_gen_multimap` also go red under K3.
- **Harness.** The S5(a) and S5(b) acceptance files ended their expected output with an `exit: 0` line, which made the file keyed, and `run_test.sh` dropped every other line: `memoria_ctr_writ_unbounded` (its main returned 0) asserted only that it ran. `run_test.sh` now refuses a line outside a `stdout:` body that is neither a key nor a `#` comment (over the 8611 registered pass tests, only these three tripped it); the three files carry `exit: 0` and a `stdout:` body, and the mains return 1 on a failure.

### Note S5(d2): the Deem source of an unbounded map

- **Decision** (User). A row's value is a lazy handle, not the bytes: a key-only query reads no value bytes, and a value is assembled only when the handle is read.
- **Handle.** The family emits `{N}Value<'a> { c: &'a Fam, k: u64 }`, `Copy`: the value of key `k` in one container. It borrows the container, not the leaf batch it was read from, so a query's result holds it as long as the container and no longer. `key()`, `len()` (`btfl_vle_rows_size`: row lengths, no payload read), `read(&mut Vec<u8>)`, `to_vec()`; with a Writ value also `obj()`.
- **Source.** `impl<'a> OrderedMapSource<u64, {N}Value<'a>> for Fam`: a leaf batch is the keys of one leaf, from the leaf of the walk's next key rank (`btfl_seek_nth`, one descent per leaf; a leaf that holds only a run's tail is never landed on). The key column reads the leaf; the value column builds the handle from the key. Producers for all rows, `key ==`, `key >=`, `key <=` (ranks by `btfl_seek`), all exact; the size; `order entry = key`.
- **Query plane.** Three changes made the region-carrying column work:
  - a result type that names the query region `'a` is a borrowing result, so the direct fn and the public fn declare `<'a>` as they do for an elided `&`;
  - the direct `_stream` door declines a borrowing element (a region), as it declines `&`;
  - a `Copy`/`Clone` question drops lifetime arguments before asking the compiler.
  Each failed to compile before its fix: undeclared `'a`, `'a` in the door's struct, and `must be Copy` on `{N}Value<'a>`.
- **Found on the way.** The direct `_stream` door spliced the residual `where` into its state struct's `next_batch` with the query's parameters as free names, so `where e.key >= lo && e.key <= hi` (the second bound residual) did not compile for any source. The door now holds the parameters its clauses read (`p_<name>`) and re-binds them under their own names; a parameter whose type is not a plain name declines the door. Acceptance `deem_direct_stream_reads_params`.
- **Found on the way (2).** A join `on x.k == y.k` over a key type without `==` (a `Copy` struct with no `PartialEq`, or the value handle) panicked with the join cascade's ICE: pass 1 decides the entry's join strategies before `core_typecheck` runs, and the cascade treats an equi-key's `==` as given. The entry's `on` operators are now checked before pass 1 (`dplan::plan_ons_ok` → `codegen::check_operators`). Rels are decided after the type check and were never affected. Fixtures: `wql_join_key_no_eq_fail`, `memoria_ctr_unbounded_value_eq_fail`, and the admit twin `wql_join_named_key_eq`. Control: without the call both fail fixtures ICE.
- **Acceptance.** `memoria_ctr_unbounded_deem`: forty byte values of 1 to 30000 bytes on 4 KB leaves (level 2); a full scan of handles (key, length and bytes of each against a model), `>= && <=`, `>=`, `<=`, `==` hit and miss, past the last key, key-only, `(key, value)` pairs; Writ values through `obj()`.
- **Controls** (each red through `lt run`): K1 the value column ignores the row index; K2 the walk ignores the range end; K3 the stream door does not re-bind the parameters. A fourth control showed that marking a native column's plain type as named was not needed (the handle's type names a region), so that change was removed.
- **Not covered.** Comparing or ordering by the value (`where e.val == …`, a join on it) is refused (the handle has no `PartialEq` or `Ord`); the BTSS `str` and Writ maps: step (d3), note S5(d3).

### Note S5(d3): the Deem source of a BTSS `str` or Writ map

- **Decision.** The lazy handle of S5(d2) over the bounded value plane: an `ordered_map` whose value is `str` (the volume family) or `WritObjectData` (a `str` family underneath) is a Deem source, and its `val` column is `{N}Value<'a>` (container + key). The surface matches S5(d2) (`key`, `len`, `read`, `to_vec`, `obj` for Writ) plus `bytes() -> &'a [u8]`: a bounded value is one VLE cell of one leaf, so the handle lends it without a copy.
- **Shape.** The volume arm reuses the FSE arm's leaf walk, its four landings and its traits; only the batch differs (the key column's `ColsBatch` and the container pointer, no value slot), and the batch constructor takes the container for both arms. The source declaration is the FSE one over `#valid<'a>`. Every value access descends once by key; a key-only scan reads no value.
- **Leaf family.** The volume family now produces leaf batches and so implements `CtrLeafFamily`. `fail/ctr_leaf_family_volume_refused` asserted the opposite; as at S1b, the refusal moved to a family that still has none, a `str`-keyed map: `fail/ctr_leaf_family_str_key_refused`.
- **Acceptance.** `memoria_ctr_volume_deem`: 2000 keys over 180 leaves through `leaf_batches` and through Deem (full scan, ge / le / both, eq hit and miss, key-only, pairs), an `i64` key, and 300 Writ objects through `obj`; bytes checked against a model that differs per key and position.
- **Controls** (each red through `lt run`, `memoria_ctr_unbounded_deem` green beside it): K1 the value column ignores the row; K2 the batch window ignores its start; K3 `read` drops the last byte; K4 `obj` reads the next key's cell.
- **Not covered.** A `str`-keyed map still emits no source (M4b S4). Comparing or ordering by the value is refused, as in S5(d2). A projection `<typeof(C) as CtrLeafFamily>::LeafWalk` resolves to `<error>` with an mlir_gen warning for every family, FSE included, before mono resolves it (recorded in the leaf-family fixtures, unchanged here).

### Note S5(e1): integer and `bool` keys through a key codec

- **Decision** (User: «кодировать ключи как угодно, лишь бы не одна единственная кодировка»). A tree orders a stored key FORM and knows no key type; a codec maps a declared key to that form and back, order preserved. A codec is a type implementing `KeyCodec<K, F>` (`logos.mem.bt.keycodec`), so one key type may have several codecs, and a family records the one it uses (the CFG document's `codec`). The forms: `u64`, the BTFL key stream (this step), and bytes (S5(e2)).
- **Codec `OrdU64`.** Every integer type up to 64 bits and `bool` into `u64`: unsigned values zero-extended; signed values sign-extended with the sign bit flipped, so negative keys sort first. A `value unbounded;` map takes any of them as its key; every surface takes and returns the declared type (insert / get / contains_key / remove, the value handle's `key`, the Deem key column, the eq / ge / le landings). Generated code calls `kc_enc::<C, K>` / `kc_dec::<C, K>`, generic helpers over `<C as KeyCodec<K, u64>>::…`, because a quote cannot antiquote the type in `<T as Trait>`. The qualified call needed the trait arguments to pick the impl (e25d01d33, 7612ab75e).
- **Found on the way.** A BTFL branch summed its max-key column into the span index, so u64 keys near 2^63 trapped (1fba3b3bb, fixture `memoria_ctr_unbounded_top_keys`). `btfl_check` never ran `PdtBuf::check`; it does now.
- **Acceptance.** `memoria_ctr_unbounded_int_keys`: 60 `i64` keys from -300 to 290 inserted scrambled, values spanning leaves; the Deem key order, between / negative / point queries, the handle's key and bytes, remove. Plus `i8` over its whole range, `u32` near its top, `bool`. `fail/container_value_key_type_fail`: a `str` key is refused, naming S5(e2).
- **Controls** (each red through `lt run`): K1 / K2 the `i64` codec without its sign flip, on encode and on decode; K3 / K4 / K5 the eq / ge / le landing seeks without its encoded bound (K5 was green until the fixture gained a pure `<=` query); K6 the handle's `key` stops decoding.
- **Not covered.** The codec is chosen by the key type, not by the declaration; the gate `ord_u64_key` is a hand copy of `OrdU64`'s impl list. `str` and tuple keys wait for the bytes form, S5(e2), with a `rowkey` codec and an explicit codec choice.

### Note S5(e2): a bytes key form in BTFL (landed)

- **Constraint.** pdtbuf admits no VLE column in an ordered or SUM buffer (`pdt_descr_check` LAW 3, LAW 4). A bytes key is therefore a VLE column kept in order by its writers, the BTSS `str` model (`btss_lower_bound_bytes`, `bytes_cmp`), and its separators cannot share the branch's SUM count buffer.
- **e2a, LANDED (4f6a8ff29).** A BTFL branch keeps its separators in their own slot 0 (FSE MAX for `u64`; the C++ MAX tree beside the SUM counts), the child refs in slot 1, the counts in slot 2, pure SUM. Every separator access goes through `br_sep` / `br_sep_get` / `br_set_row`. `PdtDescr::sum_from` (1fba3b3bb) lost its only user and is gone (0.88.0). The extra slot costs a branch about 64 bytes; a branch size that does not hold two rows is refused at creation (`memoria_btfl_branch_too_small_abort`).
- **e2b, the key kind, LANDED (e2b.1 9acaf4cf6, e2b.2).** Leaf column 0 and the separator slot are FSE `u64` or VLE bytes, and the blocks themselves say which (`btfl_key_vle`). `btfl_create_keyed(.., kcode, ..)` picks the form at creation. The key travels as `BtflKey`, a Copy value that OWNS its bytes in an inline `[u8; 255]`; the bound is `STR_KEY_RESERVE`, shared with BTSS. A view into a block would go stale when the block mutates: `bf_try_merge` reads the sibling's separator and then removes that parent row. Key columns are read and written only through `kcol_*`: get, lower bound, a strict upper bound that replaced `key + 1` and the `u64::MAX` sentinel, price and commit insert, and replace. A bytes column is bisected with `bytes_cmp`. A bytes branch admits a row only if every separator could grow to the reserve (`br_sep_price_row`, the BTSS law); the merge admission prices the merged separators at the reserve as well. A separator replace is a remove plus an insert at the same row. The `_k` entry points are seek, insert_entry, append_rows, remove, key_stream, run_of and leaf_key; the `u64` names wrap them. Batch asserts a `u64` tree; bulk build and the Canon multimap stay `u64`. Acceptance is `memoria_btfl_bytes_keys`. Its keys are 1 to 255 bytes long and sort in a different order from their ids. It runs inserts, appends spanning leaves and removes that merge, checks the laws after every step, and checks every rank and value every 8th step. Four controls turn it red: a wrong bisection bound, no row reserve, a dropped separator replace, and a dropped merge reserve. **Not covered:** the generic `bt/check.logos` reads slot 0 as `u64`, so a bytes key column (BTSS `str` included) aborts it, and BTFL fill rows would read as violations; it is not run on BTFL trees. A bytes key costs a branch 255 bytes per row. The 15 levels this fixture recorded over 1 KiB branches were a chain, not depth: e2d found it and raised the least branch to three rows.
- **e2c, the codec's bytes form, LANDED.** The bytes form is `Vec<u8>`: `KeyCodec<K, Vec<u8>>`, with the doors `kc_enc_bytes` and `kc_dec_bytes` (the latter from a stored slice). Codec `OrdRow` (named so it does not collide with the trait `RowKey` under a glob `use`) takes every `logos.mem.collections.rowkey` row type: the integers, `bool`, `String`, and tuples of them. rowkey gained `u8`, `i8`, `u16` and `i16`, so every integer key has two codecs. Acceptance is `memoria_keycodec_ordrow`. First, `i64` under `OrdU64` and `OrdRow` orders every pair as the integers do, and both round-trip. Second, `u8`, `i8`, `u16` and `i16` keep their order and round-trip across their ranges. Third, `(String, i32)` keys, including strings with an embedded NUL, go into a bytes-keyed BTFL tree and decode by rank in tuple order, each one an inserted row. Three controls turn it red: no `i8` sign flip, no NUL escape, no `i16` sign flip.
- **e2d, an explicit codec choice, LANDED.** A container names its codec with `codec NAME;` (body only, once). The clause applies to a `value unbounded` map only, the family with a BTFL key column; elsewhere it is refused (`fail/container_codec_bounded_fail`). The default by key type is `OrdU64` for the integers and `bool`, `OrdRow` for `str` and tuples. Admission is the codec's own list: `OrdU64` takes the integers and `bool`; `OrdRow` takes those, `str`, and tuples of them. A key no codec admits (`f64`, `fail/container_value_key_type_fail`) and a key the named codec does not admit (`str` under `OrdU64`, `fail/container_codec_key_fail`) are refused at the declaration. The CFG carries the codec as a type slot (`"codec": <type:OrdRow>`). The bytes family encodes through it into `BtflKey` and decodes on the way out, so `key_at` returns the key type (`String` for `str`). Acceptance is `memoria_ctr_unbounded_str_keys`. `str` keys of 1 to 200 bytes, in an order different from their ids, with values spanning leaves, go through insert, get, contains_key, remove and key_at, then thinning and refilling, which moves separators to other keys. `(str, i32)` keys come back in tuple order. `(i32, u64)` keys go through the Deem key column and an eq landing. `i64` keys under `codec OrdRow;` agree with the `OrdU64` default on 50 keys through Deem. Found on the way, each with a control that turns the fixture red:
  - ADR 0059 R3a: the codec names a type, resolved at the declaration as written code resolves it, so the declaring module imports it (`use logos.mem.bt.keycodec;` for `OrdRow` / `OrdU64`); a name not in scope is "unknown type".
  - A BTFL leaf split kept the left half's column capacity (`PDT_CAP_KEEP`). The emptied left then could not take a long key after a value run ("entry exceeds an empty leaf"). It is now `PDT_CAP_EXACT`, the B-tree node default.
  - The wql natspec scans cut a tuple column type at its comma, and the Deem param reader dropped a tuple type. Both scans are depth-aware (`natspec_col_ty_end`).
  - The facts-mode gen dump resolved a `<type:…>` literal with no type pool and crashed on `(str, i32)`. It now prints the syntactic type.
  - A BTFL branch had to hold two rows, so a full branch split 1 + 2: one-child branches piled up, and the height grew with the operation count. `memoria_btfl_bytes_keys` sat at level 17 over 39 leaves. The law is now three rows (`btfl_assert_branch_size`): a `u64` tree needs a 432-byte branch, a bytes key 1280. `memoria_btfl_branch_too_small_abort` (416, refused) and `memoria_btfl_branch_three_rows` (1280 admitted, 1152 refused) hold the two bounds. `memoria_btfl_bytes_keys` checks that the height is logarithmic in the entries. Five fixtures that used 400-byte or 1 KiB branches moved to the least admitted size.
- **Two kinds of key (User).** A key either supports order only (the branch keeps the child's MAX) or order and a sum (the branch keeps the child's SUM, and the descent runs on prefix sums). Both codecs today preserve ORDER: `a < b ⇔ enc(a) < enc(b)`. A sum key needs a codec that preserves ADDITION, `enc(a) + enc(b) = enc(a + b)`. Under it the prefix sums the branches keep are the encoded prefix sums, and the descent stays monotone only over non-negative terms. `OrdU64` on a signed type adds a bias, so a sum of two keys carries the bias twice: it is order-only. `OrdRow` (bytes) has no sum at all. Admission therefore keys on the pair (key measure, codec). Today every key is a MAX key: `measure` knows `count` and `max(col)`, and `sum(key)` is refused as an unknown measure.
- **Not covered (e2d).** Deem does not project a `String` key: a select copies the key out of its row, the same gap as the BTSS `str` maps. The `str` maps are therefore read through `key_at`. The ge / le landings over decoded keys are not exercised; the eq landing is. Sum keys do not exist yet; when they do, `OrdRow` and the biased `OrdU64` forms are not admitted for them.

### Note S9: the dirmap `top_level` flag (landed)

- **Decision (User).** A third column in the dirmap leaf, `DIR_FLAGS`, bit 0 = `DIR_TOP_LEVEL`. Rejected: a reserved CtrID range, a bit packed into the root reference, a parallel set of nested ids. The flag is stored, not derived.
- **Shape.** A leaf is key, root reference, flags; a branch keeps its two columns. A first registration is top-level. A repoint (`dir_set` over an existing key) keeps the flags, so a container's role does not change when its root moves. `dir_set_flags` changes the role over the same CoW path as a mutation. `dir_flags` reads it. `dir_keys` lists every id, `dir_top_keys` the top-level ones.
- **The store.** `MemorySnapshot::container_ids` lists the top-level containers (Memoria's `container_names`); `all_container_ids` lists every one; `ctr_top_level` and `set_ctr_top_level` read and set the role. Every container created today is top-level, so no caller's listing changed.
- **Format.** The leaf layout is part of both stored forms: `STORE_FORMAT` and `DEV_IMG_FORMAT` go from 2 to 3, and an image of an older version is refused. The ABI change is additive (six symbols). The version goes to 0.89.0, since stored data does not carry over.
- **Acceptance.** `memoria_dirmap_top_level`: 600 containers, the upper half registered ascending and the lower half descending, so leaves split many times with the new row landing in each half; every third is nested. A write to every container repoints its root and keeps its role; a late registration is top-level. A fork flips two roles, and its frozen parent still reads its own. Both snapshots keep their roles through a device publication and reopen, and through a save and load. Seven controls turn it red: a new row without the flag, a split that leaves the flags column behind, a listing that ignores the flag, a repoint that resets it, a flag write that does nothing, and a split's new row without the flag in either half. A first version of the fixture registered ascending only, so the left-half insert never ran; that control stayed green and the fixture was changed.
- **Not covered.** No container is nested yet: S8's mode-2 metadata container is the first user. The `logos_09_devstore_*` reruns are not registered in `lt`, so only `memoria_store_device_publish`, `memoria_store_file_device` and `logos_09_store_file_device_crash` exercise the device path here.

### Note S8: metadata modes 2/3 (landed)

- **Step A, removing a container, LANDED.** Mode 2 replaces a nested container when a document shrinks, so the directory needs a remove. `dir_remove` walks the CoW path as `dir_set` does. In the leaf it removes the key, root and flags cells and releases the container root; the privatized leaf holds this snapshot's share of it. The check law (separator = the child's max, slot 0 strictly increasing) is kept: an emptied child leaves its branch and is released, any other child's separator becomes its new max, and a root branch with one child collapses into it, level by level. A root branch always has two children or more, so one removal cannot empty it, and `dir_remove` asserts that. The store gains `MemorySnapshot::remove_ctr` (asserts the snapshot is writable and the id registered) and `directory_level`.
- **Acceptance.** `memoria_dirmap_remove`: 600 containers committed (upper half ascending, lower half descending, every third nested). A fork removes 580: odd ids ascending, then even ids descending. The directory is checked after every removal and ends at level 0. The 20 survivors keep their values and roles, and a removed id registers again as a top-level container. The frozen parent still reads all 600. The device's live blocks are exactly those reachable from the two snapshots, and every counter matches its references (`store_verify_counters`). Both snapshots survive a device publication and reopen, and a save and load.
- **Controls** (each red through `lt run`): no separator update; an emptied child kept; an emptied child dropped but not released (a leak); no root collapse; the container root not released (a leak); the flags column left behind; a collapse without the child's share.
- **Not covered (A).** A branch below the root emptying (a directory of level 2 or more takes tens of thousands of containers); the same branch row handles it.
- **Step B, modes 2 and 3, LANDED.** `logos.mem.bt.ctrmeta`: `ctr_meta_set(ms, id, doc)` stores the client document inline when it fits the root block at `META_MAX_BLOCK` (`user_meta_fits_max`, mode 1). Otherwise it writes the document as u64 words into a new positional vector (btvec, leaves doubling from 4 KiB up to `META_MAX_BLOCK`), registers it under a minted id, marks it not top-level, and points the root's user slot at it. The slot then holds a one-object Writ document of user datatype `CtrRef { ctr_id, len }` (`#[type_code=190]`, `logos.mem.bt.meta`), 32 bytes, written by hand. A reader tells the modes apart by the slot's CONTENT, as D5 decided: `ctr_meta_get` returns a `CtrMetaDoc`, read in place from the root (mode 1) or from the vector's only leaf (mode 2), or assembled from its leaves (mode 3). `.view()` is the Writ reader. Nothing records a mode.
- **Ownership.** Replacing a spilled document, inline or spilled, removes its nested container first; so does removing the owner (`remove_ctr`). A frozen snapshot keeps its own nested container through the directory's CoW. `MemorySnapshot::ctr_user_meta` asserts that the document is inline, so a spilled one is never read as its 32-byte reference.
- **Minted ids.** Ids from `CTR_NESTED_BASE` (2^63) up: one past the largest registered id at or above the base. The range is a convention. The role is the directory flag (S9), and `container_ids` hides a nested container by its flag, not by its id. Minting walks the directory (O(D)).
- **Found on the way.** `user_meta_write` reserved room by the size of the SYSTEM document (`meta_fits` compared `meta_size`), so a user document smaller than the schema never grew the block, and when the root was full `slot_write` failed and the write was silently dropped. Reservation is now per slot (`slot_fits` / `slot_reserve`), and a user write that still does not fit asserts.
- **A finding for D5 (User).** A device store places no block larger than its segment (1 MiB for `DEV_RAM_SEGMENT`), which equals `META_MAX_BLOCK`. A nested leaf is therefore capped at the size the root may grow to, and mode 2 covers only documents that miss the root because of what else it holds: the schema document (360 bytes for a two-column map) and its entries. For a small container that is a window of a few hundred bytes below 1 MiB. Mode 1's threshold is D5's decision (`META_MAX_BLOCK`). A smaller root bound would give mode 2 its range; it is left as decided.
- **Acceptance (B).** `memoria_ctr_meta_spill`: three TableMetadata documents of 3992 bytes (mode 1), 1048344 bytes (mode 2) and 3012200 bytes (mode 3), each read back byte-equal and decoded to its columns. The nested containers are not top-level and have ids from the base. A fork replaces both documents: each replaced container is removed, and the parent reads its own. Removing an owner removes its container. Live blocks equal reachable blocks, and `store_verify_counters` holds. Both snapshots survive publication and reopen, and save and load. A root leaf filled to its last row takes a document longer than its free space and shorter than its schema (the found defect).
- **Controls (B)** (each red through `lt run`): the document never spills; the nested container left top-level; a replaced document keeps its nested container; mode 3 read from the first leaf only; the user reservation measured by the system document; the same with the old silent drop instead of the assert; removing an owner keeps its nested container; minting always from the base. The first version of the full-leaf case used a 2 KB document, larger than the 360-byte schema, so the old reservation grew the block and its control stayed green; the document is now chosen between the leaf's free space and the schema's size, and the fixture checks that it is.
- **Not covered (B).** The Deem plane does not read a spilled document yet (S6/S7 own the table's metadata reads). Callers keep `set_ctr_user_meta` for mode 1 and use `ctrmeta` for any size; S6/S7 move the table onto `ctrmeta`.

### Note S13: the instance pool (landed)

- **Decision (User).** A snapshot is strictly single-threaded: no locks inside, and no `Arc`: `Rc` is enough. A thread that wants the same snapshot opens its own wrapper, and each wrapper has its own resource pool. Only the Store may be multithreaded, and messages are preferred over shared-state concurrency there. The snapshot handle is therefore `Rc<dyn Snapshot>` (`store_fork_rc`; 0.92.0, landed before this step). The entry's wrapper count stays atomic, since wrappers of one entry may sit on different threads.
- **Shape.** D6's own resolution of aliasing: the POOL owns what must be one per container, and the handle stays a value. `MemorySnapshot` holds `pool: RefCell<HashMap<u64, Rc<CtrInstance>>>`. `ctr_instance(ctr_id)` returns the same `Rc<CtrInstance>` on every call (the bijection). A `CtrInstance` holds slots keyed by `TypeId` (`slot::<T>()`, `put_slot::<T>(Rc<dyn Any>)`): this is the general hook D6 and D8 ask for, and the cached metadata is its first client. Pooling the handles themselves was rejected: a handle holds its snapshot, so a pooled handle would be a reference cycle (snapshot → pool → handle → snapshot), and a handle is a cheap value.
- **Cached metadata.** `ctrmeta::ctr_meta_cached(ms, id) -> CtrMetaRef` reads the client document once per wrapper, copies its bytes out of the blocks (`CtrMetaDoc::owned`), and keeps it in the instance's `CtrMetaDoc` slot. A copy, not a pointer into the root block, because a block's slots move as its columns grow, without a root change to signal it.
- **Invalidation.** Writing the metadata (`set_ctr_user_meta`, `set_ctr_user_spill`) empties the instance's slots: what was derived from the old document is stale. D6 expected refresh-in-place for append-only evolution; emptying is simpler, and the next read refreshes. `remove_ctr` drops the instance. A reader holding a `CtrMetaRef` keeps its copy.
- **Scope.** Per wrapper: a fork, a second `store_find` of the same snapshot, or another thread gets its own pool. A clone of the `Rc<dyn Snapshot>` is the same wrapper and shares it. Dropping the wrapper drops the pool. A write through one wrapper does not reach another wrapper's cache. That is sound under the single-threaded rule, since an active snapshot is written through one wrapper, and a committed snapshot does not change.
- **Acceptance.** `memoria_ctr_instance_pool`: one instance per container, and a second read is the same document; a state slot is found by its type and not by another type's; an inline write and a spilled write each empty the instance; removal drops it, and a new registration starts empty; a fork caches its own document, and its write leaves the parent's cache alone; two wrappers of one committed snapshot keep separate pools, and a clone shares one; dropping the wrappers drops the derived state (a probe's strong count). Seven controls turn it red: no bijection, the cache unused, an inline write without reset, a spilled write without reset, a removal keeping the instance, a no-op reset, a slot lookup ignoring the type.
- **Not covered.** No caller uses the cache yet: S6/S7 make the table wrappers its first users. The schema document (`ctr_meta`) is not cached; it is read from the root block as before. `create_ctr_rc` / `open_ctr_rc` still allocate a fresh handle per call, which is correct now that the handle is a value.

### Note S6/S7: the two tables (landed)

- **Shape (D1, D8).** `logos.lcm.canon.rowtable`: library code, no container kind and no emitter arm. `ClusteredTable<K, M>` keys rows by the user's primary key, the base map's key (S6). `HeapTable<M>` keys them by a `u64` OID (S7). `M` is the family handle of a container declared `entry { key: K, val: WritObjectData }`, bounded (BTSS) or `value unbounded` (BTFL), with any key codec. One shape, as D1 says: the heap table is the clustered one with the key supplied by the metadata.
- **The base's face.** A family's handle type carries its config hash and cannot be named by hand, so the wrapper reaches it through a trait. `WritMap<K>` (`logos.lcm.canon.writcell`) has `wm_put`, `wm_get`, `wm_has`, `wm_remove`, `wm_len`, `wm_snap` and `wm_ctr_id`. The factory implements it on both Writ surfaces. `K` is the key as the codec reads it back: `String` for a `str` key of an unbounded map. A bounded map with a `str` key has no implementation, since its methods take `&str` and there is no owned form to pass. A table over a family without the trait is refused at compile time (`M: WritMap<K>`), so a heap table over an `i64`-keyed map does not build.
- **Schema.** The `TableMetadata` document lives in the container's client metadata through `ctrmeta`, so it may be any size (S8). `table_meta` decodes it once per snapshot wrapper into the container's instance (S13 slot `TableMetadata`); `meta()` returns a `TableMetaRef`. `add_column` / `drop_column` / `retype` load a fresh copy, change it, and write it back, and the write empties the instance. `clustered_new` / `heap_new` write the schema over an EMPTY container and refuse a schema of the other kind. `clustered_open` / `heap_open` refuse a container with no schema and a table of the other kind.
- **Rows.** `insert` admits an object whose tag is `W_ROW` and whose row passes `check` (D3's INSERT gate), so a non-row and a schema violation leave the table unchanged. A bounded base refuses a row over its frame limit, and the table maps that to a `TableError`. `get` returns the owning `RowBuf`. `RowBuf::from_obj` takes the object's arena as its own, with no copy (`WritObjectData::into_arena`). `contains`, `remove`, `len`, and `base()` for the map.
- **OIDs (D1).** `HeapTable::insert` loads the schema, checks the row, takes the next OID, writes the row, and only then writes the schema back. A refused row (the schema, the frame limit) therefore takes no OID. Emptying the table does not restart the sequence. `update(oid, row)` replaces only an existing row. A fork's inserts take OIDs in the fork; its parent keeps its own next OID.
- **Found on the way.** A container's client document did not survive emptying. Removing the last key of a bounded map rebuilt the root as a fresh leaf from the family's constant, and the client document has no constant: a heap table emptied by its last removal came back with no schema and no next OID. The same held for the last element of a vector and for `clear()`. BTFL already carried its documents (S5(a)). Fixed: the client document is copied out before the engine frees the old root (`user_meta_take`) and written into the fresh leaf (`user_meta_restore`). For the bounded map this happens only when the removal empties the container (every branch on the path has one child and the leaf one key), so other removals copy nothing. The root law in `meta.logos` is amended to say so. Acceptance `memoria_ctr_meta_survives_emptying`: the last key of a bounded map removed at level 0 and after a 3000-key tree, `clear()`, the last element of a vector at level 0 and after 5000 elements, an unbounded map, a spilled document whose nested container survives, and a fork that empties while its parent keeps its entries.
- **Acceptance.** `memoria_row_tables`. Clustered over an unbounded `i64` map: 60 scrambled keys including negatives, a 50 KB row replaced by a small one, the four INSERT refusals, the schema cached and rewritten by `add_column` (a row in the new column reads back) and `drop_column` (a dead column is no longer checked), remove, the kind and emptiness refusals. Clustered over a `str` key: 40 keys. Heap over a bounded map: OIDs 1 to 30, a row over the frame limit and a schema refusal take none, update, emptying then OID 31, a fork's OIDs 32 and 33 with its parent unchanged, and another wrapper of the committed snapshot with its own decoded schema. Twelve controls, each reverted in source and run through `lt`, turn a fixture red: no schema check on insert; a non-row value admitted; the schema not cached in the slot; the schema not written on create; the next OID not written back; the next OID written before the put; the table kind unchecked; the bounded-map `wm_has` always true; heap `update` of a missing OID admitted; and the client document dropped by the bounded-map last removal, the vector last removal, and `clear()`.
- **Scan.** `WritMap<K>` grows a key walk: `type Keys: Iterator<Item = K>` and `wm_keys`, `wm_keys_eq`, `wm_keys_ge`, `wm_keys_le`. The factory implements it on both arms over the family's own leaf-batch walk (`{N}LeafWalk`, the producer the family's Deem source already declares), one descent per leaf; a batch borrows its walk, so `{N}KeyWalk` copies a leaf's keys out and lets the batch go. `rows`, `rows_eq`, `rows_ge` and `rows_le` on both tables yield `(key, TableRow)` in key order, and `TableRows` is `OrderedBy<K>`. A `TableRow` is the map and the key, `Copy`; `row()` reads the row by one descent by key, as the base's value handle does (User, the lazy handle). Rows of a clustered table with a non-`Copy` key (`String`) have no scan yet. Acceptance `memoria_row_table_scan`: 1500 rows of an unbounded `i64` map inserted scrambled, each read in key order and checked; `eq` hit and miss; `ge` and `le` at a key, between keys, before the first and past the last; a heap table over a bounded map with every seventh OID removed, `ge` from a removed OID, `eq`, `le`. Nine controls turn it red: a leaf's first key dropped; a leaf's keys handed out in reverse; on each arm, `ge` ignoring its bound, `le` answered by `ge`, `eq` answered by `ge`; a row handle reading another key.
- **Deem source (D8).** `ClusteredTable<K, M>` is `OrderedMapSource<K, TableRow<'a, K, M>>` and `HeapTable<M>` is `OrderedMapSource<u64, TableRow<'a, u64, M>>`, hand-written in `rowtable` like `BTreeMap`'s: `rel entry` is the scan, `eq` / `ge` / `le` are exact landings on the key walk, `size` is the base's count, and the source declares `unique entry = key; order entry = key;`. No emitter arm is involved. It needed a compiler fix, made by the main session (d66e7149f): the source spec now substitutes a generic impl's parameters into its rel columns, and the metaprog `Copy` check reads a generic impl by its bounds. Acceptance (in `memoria_row_table_scan`): a full scan of 1500 row handles, a range, an `eq` hit and miss, and a strict bound over the clustered table; `<=` and `>=` over the heap table, each row read and checked. Six controls turn it red: on the clustered table, `ge` ignoring its bound, `le` ignoring its bound, `eq` answered by `ge`, and a scan that skips its first row; on the heap table, `ge` and `le` ignoring their bounds. The first two stayed green until the fixture had a lone `>=` and a lone `<=`. Over a range or a strict bound the plan filters the rows after the landing, so a wrong landing does not show there.
- **Not covered.** S11 owns row edits in place: a row is rewritten whole. S12 owns indexes. `HeapTable::insert` rewrites the whole schema document per row to persist the next OID, which is O(schema) per insert.

### Note S11: the mutation protocol (landed)

- **Decision (Claude,, for User's review).** The two protocols of D11 do not meet inside a leaf. A Writ document grows by appending to its arena, and a leaf admits only an edit whose size is known before it starts (`prepared == consumed`). So a row edit is built OUTSIDE the container, as a new row in a scratch arena (`materialize`, edit, serialize), and the container receives a sized VALUE UPDATE of one key: the new bytes replace the old in one prepared step, priced net of what they replace. An edit that keeps the row's length (a `Pod` column overwritten in place) becomes a byte patch of the range it touches. No step writes a Writ arena inside a leaf.
- **(a) A bounded map replaces a variable-length value in one step (landed).** The generated kernel's replace-on-hit for a VLE column was a removal followed by an insert priced on the state before the removal, so a leaf had to hold the old and the new value at once. A leaf too full for that split, even when the new value was no longer than the old. The kernel now prices and commits `PdtBuf::prepare_update_vals` / `commit_update_vals` (same, smaller or larger in one step), which the branch `update_child` path already used. Every bounded `str` and Writ map gets it, and with it every row table over a bounded map. Acceptance `memoria_ctr_vle_replace`: one leaf filled until the next 200-byte value would split it, each value replaced by one of the same length, then shorter, then grown back, and the tree stays one leaf; 3000 keys with 20000 replacements of 1 to 400 bytes against a model, with the tree's invariants checked; a fork's replacements leave its parent alone. Control: the previous kernel fails at the first same-length replacement (code 12).
- **(b1) An unbounded map overwrites a same-length value in place (landed).** `btfl_vle_rows_overwrite` writes new bytes over rows [from, from + cnt) of a VLE stream. Each leaf is privatized first (`bf_own_path_pos`), so a leaf a frozen snapshot holds is copied, never written. Every row keeps its length, so no row, count, separator or payload boundary moves. The run's bytes are the concatenation of its rows, so only the total must match, and a different total writes nothing and returns false. The unbounded map's `insert` tries it before the remove-and-rewrite. Acceptance `memoria_ctr_unbounded_overwrite`: 120 values of 0 to 60000 bytes. Writing the same bytes over every value leaves the container's dump unchanged, block addresses included. New same-length bytes, then other lengths (the general path), are checked against a model with both tree checks; a fork's overwrites leave its frozen parent unchanged. Five controls turn it red: the in-place path skipped, so the remove-and-rewrite moves blocks (code 11); no privatize, so the frozen parent's bytes change (18); the source offset not advanced (12); a shorter value admitted to the overwrite (12); the checker's keyless-child law replaced by "separator 0" (13).
- **Found on the way (b1).** The generic checker `check_tree` (`ms.check_ctr`) predated S5(a). On a correct unbounded map it reported a continuation leaf's separator, the fill, as "not strictly increasing" and "!= child subtree max", because it read a keyless rightmost leaf as max 0. It now reads the ground-truth max as the last key of the rightmost leaf that has one. It requires a keyless child's separator to be the fill, and every other separator to be its subtree's max and above the previous one, so a BTSS tree is held to the same law as before.
- **(b2) A replace of any length is one splice of the run (landed).** `btfl_vle_run_splice_k` keeps the key's row. It overwrites in place the leading rows whose total fits within the new length (b1), removes the rows after them (`btfl_remove_rows`, one contiguous symbol range, privatized leaf by leaf), and appends the rest of the bytes as rows of at most an eighth of a leaf. A value that grows by a few bytes therefore rewrites nothing and appends a row; a value that shrinks removes its tail. The unbounded map's `insert` of an existing key is this splice; only a new key takes the insert-and-append path. Acceptance (in `memoria_ctr_unbounded_overwrite`): 4000 replacements in a fork that grow and shrink values across row boundaries, to and from empty, checked against the model with both tree checks every 500, then the frozen parent reread against its own model. Four controls turn the fixture red: the splice removes no rows; it appends no rows; it removes from one row late; the row removal does not own its path first.
- **(c) Column edits on both tables (landed).** `set_col(key, col, v)` and `clear_col(key, col)` on `ClusteredTable`, the same by OID on `HeapTable`. The edit is built outside the container: a fresh arena takes a deep copy (`try_clone`) of every other present column and of `v`, wherever `v` lives, and the row is serialized. It is installed through the table's own checked put (`insert` / `update`), so a row the schema refuses leaves the stored row as it was. The base receives the result as (a) or (b2). An edit that keeps the row's bytes therefore lands on them: a column set to the value it holds leaves the container unchanged block for block. `clear_col` stores a PRESENT null, which only a nullable column admits. An absent column means that the column is not in this row's era (D2), so an edit never produces one. The first version made the column absent and was caught by its own fixture: `check` admits an absent non-nullable column by design. Acceptance `memoria_row_col_edit`: on a clustered table over an unbounded `i64` map (rows of 40 and 20000 bytes), an int column set on 200 rows, a string column grown by 3000 bytes and shrunk, a nullable column cleared, and the other columns reread each time. Refused with the row unchanged: a value outside the type, a non-nullable column cleared, a column never allocated, a missing key. An array from another arena goes into a column added later, and an unchanged value leaves the dump identical. On a heap table over a bounded map, set and clear by OID, refusals, and the next OID unmoved by edits. Controls: the other columns not copied (code 14), the edit put past the schema check (21), `clear_col` writing something other than a null (19), a heap edit appended under a new OID (43). One control stays green by construction: setting `v` without the deep copy. `wod_serialize` copies everything a reference reaches before `set_col` returns, so the scratch row's reference into the caller's arena is never observed. The copy stays so that the scratch row never refers into another arena, the class #437 guards against.
- **What S11 leaves.** No edit runs inside a leaf, by the decision above. A same-length edit of a row in an unbounded map rewrites the bytes of every row of its run (b1); a patch of only the rows the change touches needs the edit's byte range, which a serialized row does not yet report.

### Note S12: indexes (landed)

- **Decision (User).** Both shapes: a UNIQUE index is a Set, and a NON-UNIQUE index is a Multimap. Uniqueness is a property of the shape, not a check added to one shape.
- **Shapes (D8, D12).** Both are library wrappers over a BTFL map with codec keys (the unbounded map of S5, any key type the codecs take: integers, `bool`, `str`, tuples). Neither is a container kind.
  - *Unique, a Set.* The base is keyed by the pair `(value, identity)` and stores an empty value. The identity lives in the key, so the set is ordered by value and then identity. An insert refuses a value that already has an identity: the first key at or after `(value, MIN)` decides.
  - *Non-unique, a Multimap.* The base is keyed by the value, and its run is the identities (D10: `K -> sequence`). The value is stored once per distinct value. Adding an identity appends to the run (the S11 splice), and removing one rewrites the run without it.
  - The identity is the table's: the primary key of a clustered table, the OID of a heap table. In this row an identity is a fixed-width integer (`u64`, `i64`), 8 bytes in a run.
  - Memoria's `Multimap` family is not the base, because it holds `u64` keys and values only and has no removal of one value from a run.
- **Slices.** (a) The face of the base (`BytesMap<K>`, emitted on every BTFL bytes family) and the two index wrappers, standalone: add, remove, lookup, scan by value. (b) The table keeps its indexes: their definitions in `TableMetadata` (column, unique, container), insert / update / remove maintaining them, and a unique index refusing a row before the row is written. (c) Deem sources over the indexes.
- **Diff budget (a).** About 60 emitter lines, 220 library lines, a 200-line fixture.
- **(a) landed.**
  - *Base face.* `BytesMap<K>` (`writcell`) is emitted on every BTFL bytes family, writ or not. It covers put / get / has / remove / len and key walks over all keys, `>= lo` and `<= hi`, reusing the S6 key walk.
  - *Wrappers.* `UniqueIndex<V, I, M>` and `MultiIndex<V, I, M>` (`rowindex`) take a value type `V: IndexValue` (`i64`, `bool`, `String`; a cell is read by `from_cell`, null or absent gives none) and an identity `I: IndexId` (`u64`, `i64`, 8 bytes little-endian in a run; `id_min` is the least identity, so `(v, id_min())` starts `v`'s pairs).
  - *Unique.* `lookup` is the first key at or after `(v, MIN)`, kept only if its value is `v`. `add` refuses a value another identity holds; the same pair again is a no-op.
  - *Multi.* `add` appends to the run (a repeat is a no-op), `remove` rewrites the run without the identity, and the key goes with its last identity.
  - *Fixture.* `memoria_row_index`:
    - unique: 1500 i64 values added scrambled, with both extremes and negative identities; a str column where a value that is a prefix of another misses;
    - non-unique: 9000 identities over 400 values, one value holding more than 3000 (its run spans leaves), each checked against a model in insertion order; a fork's changes leave its parent alone.
  - *Found on the way.* A compiler defect: a generic-typed value placed in a tuple literal was not marked moved, so `(v, id)` with `v: V = String` freed `v` twice (`UniqueIndex<String, …>::add`). The peer session fixed it in sema at 10c738f65, with its own fixture `generic_value_into_tuple_moves`. Nothing in the library works around it.
  - *Controls.* Each turns the fixture red with its own code:
    - a held value not refused (15);
    - lookup not comparing the value (10);
    - `id_min` of `i64` taken as 0, which hides negative identities (23);
    - a repeated add appended (30);
    - remove dropping the first identity, not the named one (34);
    - an emptied run kept as a key (37);
    - a run prepended instead of appended (31).
- **Design (b).**
  - *Definitions.* `TableMetadata` gains `indexes: [ { col, unique, ctr } ]`, where `ctr` is the base container's id. A document without the field reads as no indexes, so the change is additive.
  - *Maintenance.* The table holds its attached indexes as `Box<dyn RowIndex<K>>`, where `K` is the identity. Both wrappers implement `RowIndex<K>`, reading their column through `IndexValue::from_cell`. A null or absent cell is not indexed.
  - *Attaching.* `add_index` records the definition and fills the index from the rows already present. `attach_index` re-attaches a defined index after open, checked against its definition (column, shape, container id).
  - *Write order.* Every write refuses while a defined index is unattached. A unique index is asked before anything is written. After the row is written, each index drops the old value and adds the new one. Remove drops the old value.
- **Diff budget (b).** About 120 lines in `rowindex` (the trait and two impls), 90 in `rowtable`, 40 in `mem.writ.table`, a 200-line fixture.
- **(b) landed.**
  - *Size against the budget.* `rowindex` +77, `mem.writ.table` +71, `rowtable` +240. `rowtable` is 2.7× over budget. What it did not plan for:
    - the lookup surface (`lookup(col, v)` and `index_len(col)` on both tables, through `RowIndex::ix_lookup`), which the fixture needs and S12(c) reads;
    - the undo of a refused fill;
    - every index method written twice, once per table, since the heap table's identity is fixed to `u64`.
  - *Definitions.* `IndexDef { col, unique, ctr }` lives in `TableMetadata.indexes`, and `add_index` refuses a dropped or unknown column and a container already holding an index. The document gains `indexes: [ { col, unique, ctr } ]`, and one written before S12 reads as having no indexes. `drop_column`, and so `retype`, refuse an indexed column.
  - *The trait.* `RowIndex<K>` exposes the definition (column, shape, container, the column type it reads), the entry count, `ix_admits`, `ix_lookup`, `ix_add` and `ix_drop`, all on a cell. A cell its `IndexValue` does not read, null or absent, is not indexed.
  - *Write order.* Every write refuses (`remove` panics) while the attached indexes are fewer than those the schema defines. Unique indexes are asked before the put. A heap insert asks after taking its OID and before writing the schema back, so a refused row takes no OID. After the put, each index drops the old row's cell and adds the new one's. `set_col` / `clear_col` go through the same path.
  - *Key bound.* `ClusteredTable<K, M>` now needs `K: Clone`, because a key is used by the put and once per index. `Copy` would have broken the `String`-keyed table of `memoria_row_tables`.
  - *Fixture.* `memoria_row_indexed_table`:
    - clustered: 300 rows present before the indexes are added; every email and qty lookup against a model; refusal before the write; replace, `set_col`, `clear_col` and remove; three refused definitions; an indexed column not dropped; after open, writes refused until both indexes are attached; a mismatched attach refused; a fork apart;
    - heap: indexes defined on an empty table; 200 inserts; a refused badge takes no OID; update and remove; a row without a badge is not indexed.
  - *Neighbour.* `memoria_ctr_meta_spill` went red in the Deem scope, with code 103, a broken precondition of the fixture itself. With an always-written `indexes: []`, an empty table's document grew to 456 bytes. That is past the 360-byte system document the fixture fits a document under. Now a table without indexes writes no `indexes` field, so its document is byte-identical to the one written before S12.
  - *Found on the way.* Three compiler defects, each fixed by the peer session with its own fixture, and none worked around in the library:
    - a container handle named through `<typeof(C) as CtrFamily>::Handle` could not be proved `'static` or unsized into `Box<dyn …>` before the factory had emitted its impl (222795342);
    - `!=` on a generic `T: PartialEq` was an internal compiler error in the borrow checker, while `==` worked (e21f604cf);
    - two gaps where rustc accepts: inference of `K` through `&Vec<Box<dyn RowIndex<K>>>`, and `v[i].m()` for a `&mut self` method (e21f604cf). The helpers are written in the plain form.
  - *Controls.* Each turns the fixture red:
    - unique indexes not asked before the put: the unique index's own `ix_add` panics (exit 134), a second line of defense ahead of check 16;
    - the old row's entry kept (19);
    - a new index not filled (13);
    - a refused fill not emptied (27);
    - writes admitted while an index is unattached (31);
    - an attach not checked against its definition (32);
    - an index's type not checked against its column's (29);
    - a heap insert writing its OID back before the indexes are asked (44);
    - an indexed column dropped (30).
  - *ABI.* `TableMetadata` gains a field, a layout change, so this is a break: 0.94.0 → 0.95.0.
- **Design (c).** Each index is an `OrderedMapSource<V, I>`: `entry(key, val)` is (value, identity), and the rows come in value order.
  - *Unique.* It also declares `unique entry = key` and a `size`. The `eq` / `ge` / `le` landings are key walks from `(v, MIN)` and up to `(v, MAX)`, so `IndexId` gains `id_max`.
  - *Non-unique.* Its rows flatten each value's run into one row per identity, so it declares neither `unique` nor `size`.
  - *Reading.* A query reads an index through its own wrapper over the index container, alongside the table that keeps it. "Rows whose column is v" is a join of the index with the table on the identity.
- **Diff budget (c).** About 110 lines in `rowindex` (two row iterators, eight source functions, two impls), a 150-line fixture.
- **(c) landed.**
  - *Size against the budget.* `rowindex` +115, plus 14 lines in `wql/rexpr_walk`.
  - *Found on the way.* A Deem query whose parameter is owned and not `Copy` (`e: String`) did not compile: the direct fn handed each parameter to `prepare` and then to `run`, so `e` was used after a move. The direct fn now passes a by-value parameter to `prepare` as a clone. A `Copy` parameter's clone is its copy, so every existing query is unchanged.
  - *Fixture.* `memoria_row_index_deem`: a clustered table keeps a unique index on a string column and a non-unique one on a nullable int column, with 400 rows inserted scrambled. Readers over the index containers in the writer's snapshot give:
    - the unique index: a point lookup, a miss, a prefix that is not a value, both ranges;
    - the non-unique index: all rows in value order and then insertion order, a point lookup, a miss, both ranges;
    - the rows whose qty is 4: the index joined with the table on the identity.
  - *Controls.* Each turns the fixture red:
    - the unique point walk not stopped after its value (12);
    - the unique range up to `(hi, MIN)` rather than `(hi, MAX)` (15);
    - the non-unique point walk not stopped (17);
    - a run's first identity skipped (16);
    - the parameter moved into `prepare`: the fixture does not compile, "use of moved value".
  - *What S12 leaves.*
    - An index is read by a second wrapper over its container. The table does not hand out its attached index as a source.
    - A query over a table does not choose an index by itself. The join is written by hand.
    - Identities are `u64` / `i64`. A clustered table keyed by a string or a tuple cannot have an index yet; that needs a variable-width identity in the run.
    - The clone of a by-value parameter into `<q>_prepare` costs one allocation per call for an owned `String` / `Vec` parameter. The generated `prepare` bodies looked at do not read their scalar parameters at all. Dropping those parameters from `prepare`, or taking `&T` there, would avoid the clone, but either changes the public prepared-plan surface (`qm_prepare(.., 2i64)`), so it is a Deem API decision, open.

### Note S14: SUM keys

- **Decision (User).** A SUM-keyed map stores each key as the gap from the previous one. A branch keeps its subtree's SUM of gaps, and the key a reader sees is the prefix sum, the absolute key.
  - `insert` and `remove` leave every other key where it was: they correct the next entry's gap.
  - A new operation, `shift(from, by)`, moves every key `>= from` by `by` in O(log n), because it rewrites one gap and the sums on its path. A MAX map cannot do this. It generalises the vector's position shift from a count of 1 to an arbitrary gap.
  - Scope first: unsigned integer keys (`u64`, `u32`, `u16`, `u8`) on unbounded (BTFL) maps. Signed keys and the bounded BTSS families are refused with a named diagnostic; they are later rows.
- **Why unsigned (superseded, see Signed keys below).** The prefix-sum search (`find_fw_sum`) compares unsigned and is monotone only over non-negative terms. Gaps between sorted keys are non-negative, but a signed key's first term may not be, and `OrdU64` biases a signed key by 2^63 once per term. `OrdU64` on an unsigned key is the identity, so it is additive. `OrdRow` has no sum.
- **Admission keys on the pair (measure, codec).**
  - `measure sum(key)` is admitted by sema next to `count` and `max(col)`.
  - Canon gains `MFN_SUM`. A seekable stream needs `max` or `sum`. `sum` requires `value unbounded`, an unsigned integer key and an additive codec.
  - The family's configuration document records the measure, instead of the hard-coded `max(key)`.
- **Storage (BTFL).**
  - The leaf key column holds gaps.
  - Branch slot 0 (`BR_SEP`) holds the per-child SUM of gaps, with a SUM index, in place of the MAX separator. Its descriptor is the shape of the count slot, `pdt_descr_fse(1, 8, PDT_ORD_SUM, true)`.
  - The descent by key carries the prefix and chooses a child by `find_gt` / `find_ge` over slot 0.
  - Every writer that sets a separator writes a sum instead: the branch row writers, split, absorb, splice, remove and the bulk paths. An insert or remove corrects the next entry's gap, which may be the first entry of the next leaf.
  - The checker learns the SUM law: a child's slot-0 cell equals the sum of its gaps.
- **Slices.**
  - (a) Admission: sema (the compiler peer), Canon, the codec pairing, the configuration document; fail fixtures for each refusal.
  - (b) BTFL storage and the descent by prefix sum: insert, find, remove, the scan, the checker.
  - (c) `shift(from, by)`, refusing a shift that would move a key below its predecessor.
  - (d) The key walks, the Deem source and `BytesMap` over a SUM map: they read absolute keys, so the existing surfaces carry over.
- **Diff budget, slice (b1)** (insert, find, the checker; a library fixture driving BTFL directly): `btfl.logos` ~150 lines, `ops.logos`/`map.logos`/`view.logos` ~15, `check.logos` ~30, fixture ~200. Remove, the bulk paths and splice refuse a SUM map until (b2).
- **Signed keys (User chose the row).** The reason above was wrong: a gap is the difference of two codes, and `OrdU64`'s bias cancels in a difference, so a gap is exact for every integer type; the bias rides the first key's term alone, and the prefix sum is the code itself (no overflow). `sum_key` admits `i64` … `i8`; the map's `shift` takes `by: u64` and also refuses moving the first key below the type's least value or the last past its largest, only when that key moves. `container_sum_keys_signed_fail` became `container_sum_keys_bool_fail`.
- **What S14 leaves**: SUM keys on the bounded BTSS families, row S15 (open). `btfl_batch_insert` over a SUM tree checks the batch by seeks and inserts it entry by entry (no leaf repack).
- **Landed (b1), (b2), (c), (a), (d).**
  - (b1): `BTFL_KIND_SUM64`; the descent by prefix sum (`BtBranch::child_key`, applied by `bt_ins_rec`, the seek and the path owning); an insert writes its gap and takes it from the next key's gap; both checkers know the SUM law.
  - (b2): `btfl_remove_k` hands the removed key's gap to the next key first (`bf_gap_add`: one gap and the sums on its path, the primitive `shift` reuses); a merged branch row adds the two sums; `btfl_remove_rows` admits a SUM tree. `btfl_batch_insert` and `btfl_vle_run_splice_k` still refuse one (`bf_refuse_sum`).
  - Found on the way, not SUM-specific: a merge with the LEFT neighbour priced the structure runs joined as (child, left); the absorb joins (left, child). Another seam, one run more, and an admitted merge panicked ("admitted structure merge rejected"). Reproduced on MAX keys at 1024-byte leaves; the admission now takes the leaves in key order.
  - (c): `btfl_shift_k(from, by, down)` moves every key `>= from` through `bf_gap_add` at the lower bound's rank. A shift down onto or below the previous key is refused with nothing moved (the first key of the tree may reach 0), and so is a shift up past the largest u64; a MAX tree has no shift (assert).
  - (a): Canon counts `sum` as a seek measure (`seek_meas`, so `missing_measure` and `can_seek` take it). The declaration refuses `measure sum(key)` on a bounded map, on a key other than `u64`/`u32`/`u16`/`u8`, and under a codec other than `OrdU64`, with named diagnostics (`container_sum_keys_{bounded,ordrow}_fail`; the third was `_signed_`, now `_bool_`). The CFG document records `"measure": "sum"`, so a SUM map is its own family; a MAX map's document is unchanged.
  - (d): the map's tree is `BTFL_KIND_SUM64`; `key_at` and the Deem source's key and value columns read absolute keys (`BtflEntryCur.base`, `btfl_leaf_key_abs`); the value replace (the run splice) admits a SUM tree. A SUM map gains `shift(key, by, down)`, which also refuses moving a key past the key type's largest value. `memoria_ctr_sum_keys` runs every surface against a model through inserts, shifts, removes and replaces.
  - `memoria_btfl_sum_keys` drives insert, run append, remove, run-tail cut, shift and a full drain against a model, over SUM keys and over MAX keys. Seven shift edges carry verdicts written by hand: onto the previous key, one short of it, the first key to 0 and below, past every key, up across leaves. Controls: 7 for (b1), 5 for (b2), 4 for (c) and 7 for (a)/(d) (through `lt`), all red (the `OrdRow` half of the codec refusal has no control of its own); one more, `PDT_CAP_EXACT` in the absorb, stayed green, so the absorb was not changed.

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
