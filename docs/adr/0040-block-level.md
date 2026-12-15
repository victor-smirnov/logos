# ADR 0040. The block level: identifiers, stores, reclamation, history

Status: IMPLEMENTED in every row, B0–B5 (checked; O1 stays deferred by User). Proposed. Decisions D1-D6 were taken by User (quoted below). The composition and order of the history operations (§G) were confirmed together with allocation and free through the store instance (B1). Refines [0039](0039-persistent-snapshot-structures.md) row M7, which links here. Inputs: [0018](0018-memoria-port.md), [0020](0020-memoria-container-interface-plane.md), [0033](0033-incremental-deem-dbsp-translator.md) D6 / D9 / I8. Sources: Memoria C++ `stores/.../swmr`, `stores/.../oltp`, `MemoryStore`.

User,: «Это надо делать обобщенно. Мы оперируем идентификаторами блоков, и в частном случае BlockID может быть прямым адресом в памяти, представленым в виде целого числа. Но это исключительный случай, который нужно отдельно защищать через запрет на прямое создание идентификаторов.» — «BlockID должен быть отдельным типом. И защищаться через обертку.» — «ARC не транзакционны. С этим ничего реально не поделать. Ну, кроме как амортизировать счетчики через использование их только в холодных данных.» — «блокировки — это чрезвычайная ситуация.» — on CoW history: «узел истории является с точки зрения управления памятью фасадом для всей своей предистории.»

## Problem

ADR 0039 M7 asks for an external memory model: fill, eviction, transactional publication, and a block-device or page-file backend first. Before the seam (deem 4fb5cb57c..a4efbc16b), `mem.bt` could not express any of it:

- child slots held raw addresses;
- about 400 node accesses and 23 `child_addr` sites dereferenced them;
- engines bumped reference counts directly (`inc_rc`, `node_privatize`) and freed through `tree_release`.

A block that is not in RAM had no representation, and a store that does not count references had no hook.

The three Memoria stores span the space this level must cover:

| store | history | reclamation | small writes | state |
|---|---|---|---|---|
| MemoryStore | branches, DAG | ARC over the whole store | RAM | ported (`memstore.logos`) |
| SWMRStore | branches, commits, consistency points | block counters (`SWMRBlockCounters`) | slow (counter churn) | C++; transactional allocator; mmap cache not to be ported |
| OLTPStore | one transient branch, truncated from the back | none: LMDB-style freelist by transaction id and oldest reader | fast | C++; no block level |

## Decisions

### D1. A stored reference is a BlockId, minted only by its store

Each store declares `type BlockId: Copy + PartialEq`. The id is a wrapper type that only the store constructs. A child column holds the id's CELL encoding, a `u64`.

- The store converts in both directions: `id_at(cell)` and `cell_of(id)`.
- A handle (`MemBlockPtr`, `*mut u8`) is valid within one operation. It is obtained only by `resolve(id)` or `resolve_at(cell)`, and it becomes a reference again only by `id_of(handle)`.

The in-memory store's id is the address (`MemBlockId { addr }`). The bijection is worth having there, and it is the guarded special case: no code outside the store builds a `MemBlockId`.

### D2. Lifetime is a store event, not a counter operation

Engines report what happened and the store decides what that costs:

- `share(id)`: a new stored reference;
- `retire(id, level)`: one stored reference given up;
- `drop_tree(id, level)`: a whole tree dropped.

`block_privatize(s, …)` is the CoW copy: the node layer copies the region, and the store is told about every shared child. No engine touches a counter. This keeps ARC, tracing and LMDB-style reclamation equally expressible (D4).

### D3. External ids are physical; checksums later

The first external store's `BlockId` is `(position, size class)`, as in Memoria's Lite profile, with no BlockMap indirection. Uncommitted blocks have PROVISIONAL ids, and publication replaces them with physical ones. The id type carries the distinction from the start, so parallel writers (A3) and dirty-block eviction (F3) do not reopen the engines. Block and superblock checksums are deferred.

### D4. Reclamation is a policy per region: hot snapshots trace, cold history counts

ARC is not transactional: after a crash, counters must be rebuilt by traversal. So crash correctness never depends on counters.

- **Hot region.** The recent snapshots are reclaimed by tracing from the published roots. The trace stops at cold blocks.
- **Cold region.** Older history is under ARC, and its counters live in a store-side TABLE (or an on-disk section), not in block headers. Cooling a snapshot sets the counters once, so blocks that did not change are not dirtied.
- **Recovery.** Cold counters are a rebuildable cache. A block whose counter reaches zero is freed only after the next durable point, so a crash can leak but never corrupt.

MemoryStore gets the same scheme. Its default mode is ARC over the whole store, which is today's behaviour.

### D5. One writer per store; no locks inside the block level

One write transaction per store at a time, as SWMR does today; this is an implementation limit, not a theoretical one. Locks are an emergency: the allocator takes its pool by `&mut`, never a lock inside. Parallel writers, when they come, get per-writer extent pools that are refilled rarely (a message to the owner of the allocation map) or deferred placement at commit.

### D6. Handles live inside an operation; eviction happens at quiescent points

A handle is not pinned. The first external store evicts only at quiescent points, where no operation holds a handle. Pin and unpin in the handle type come later, if a scenario needs them.

## Theory: the facade lemmas

Let β(b) be the snapshot in which block b was born and δ(b) the first snapshot that no longer reaches it. Pre(h) is the prehistory of snapshot h, and blocks(v) is the set of blocks reachable from snapshot v.

- **L1. No old→young pointers.** For every edge p→c, β(c) is an ancestor of β(p) or equal to it. CoW never writes into a published block.
- **L2. Facade.** For every v that descends from h: blocks(v) ∩ Pre(h) ⊆ blocks(h). A history node is a facade for its whole prehistory: the only way into older blocks passes through h's tree.
- **L3. Liveness is connected.** The snapshots that reach a block form a connected subtree of history rooted at β(b). On a linear history this is an interval [β, δ), which is the basis of the LMDB freelist and of ZFS birth-time deadlists.

Consequences for a cut C between the hot and cold regions:

- the cold side needs one root reference per boundary node, so sharing across the cut costs nothing;
- the hot side traces and stops at cold blocks, with no remembered set (L1);
- cooling snapshot c' sets counters only for the blocks born in c'.

A merge commit has one facade per parent, and L3 then weakens from a subtree to a union of subtrees.

Literature: Blackburn & McKinley, Ulterior Reference Counting (OOPSLA 2003); Deutsch & Bobrow, deferred RC (1976); Rodeh, B-trees, shadowing and clones (TOS 2008); ZFS deadlists.

## Scenarios

[now] = the first implementation supports it. [allow] = the architecture must not exclude it, but it is not built.

- **A. Writers.**
  - A1 [now]: one write transaction per store.
  - A2 [allow]: writers on different branches, committing in turn.
  - A3 [allow]: a transaction's blocks are kept in RAM and placed at commit, which needs provisional ids (D3).
  - A4 [allow]: an allocator shared by writers.
- **B. Readers.**
  - B1 [now]: many readers, each with its own snapshot.
  - B2 [now]: a long reader. Under OLTP it holds reclamation back; under SWMR it holds its snapshot's facade.
  - B3 [allow]: a reader in another process or on another LCM node.
- **C. Reclamation.**
  - C1 [now]: ARC over the whole store.
  - C2: hot tracing plus cold ARC, with cooling (D4).
  - C3 [allow]: a transaction-id queue plus the oldest reader (OLTP).
  - C4: rebuilding cold counters after a crash.
- **D. Durability.**
  - D1: none.
  - D2: explicit save/load (exists).
  - D3: consistency points; commits between them may be lost.
  - D4: every commit durable.
  - D5: recovery at any step of publication.
- **E. Devices.**
  - E1 [now]: a RAM region.
  - E2: a file through the OS, with fsync.
  - E3 [allow]: an LCM device with no OS.
  - E4 [allow]: asynchronous IO (a command graph, io_uring).
- **F. Cache.**
  - F1 [now]: everything resident.
  - F2: a bounded cache that evicts clean blocks.
  - F3 [allow]: dirty blocks spilled to a provisional place (with A3).
- **G. History operations.** Composition and order confirmed; the order follows incremental Deem (ADR 0033 D6 / I8):
  1. a tick is a commit: fork from the head, commit after; the history is mostly linear, with frequent small commits;
  2. aborting a tick is cheap and frees the tick's blocks without traversal, from a born-in-this-transaction list (OLTP `my_blocks_`);
  3. z⁻¹ is the parent snapshot, readable cheaply while the tick writes;
  4. `delta_since` for `Versioned` sources (exists, ADR 0039 M5);
  5. a checkpoint is the durable point (D3) plus a label; a plain tick commit is not durable;
  6. truncation from the back: old ticks are freed as readers leave, and checkpoints cool into the cold region;
  7. replay from a checkpoint;
  8. fork from a past tick, and merge by `select_one`;
  9. restart: open the store and find the last checkpoint and the head.

  Items 1-5 and 9 are needed for ADR 0033 I8 under both models. Items 6-8 bound the store's growth and serve Hest. Branch and snapshot removal and labels stay as MemoryStore has them.
- **H. Blocks.** Size classes; resizing a block; checksums (deferred, D3).
- **I. Consumers.**
  - I1: Deem/I8, one small commit per tick plus checkpoints, an OLTP-like load.
  - I2: analytics over history, read-mostly, a SWMR-like load.
  - I3 [allow]: shipping a snapshot or a delta to another store (ADR 0034 `Reloc`).

## Layers

1. **Engines** (`mem.bt` ops, btfl, btvec, pack, dirmap, Canon families): they see handles within an operation and cells in columns, and they emit lifetime events. They never see an address as a reference.
2. **The seam** (`BlockStore`: id codec, `resolve`, `share` / `retire` / `drop_tree`; `block_cell`, `block_retire`, `block_privatize`). The `logos_00_blockstore_seam` gate holds this boundary.
3. **The store:** id minting (provisional and physical), the transactional allocator (a CoW allocation map in the snapshot plus a pool serialized per superblock, as in SWMR, with postponed frees), region policy (D4), the cold counter table, and publication (two header slots that ping-pong).
4. **Cache:** residency, plus eviction at quiescent points (D6).
5. **Device:** blocks in and out, and a durability barrier. RAM is one device and a file with fsync is another; neither assumes an OS (E3).

## Rows

| row | content | acceptance |
|---|---|---|
| B0 | the seam: BlockId per store, cell codec, lifetime events, engines and Canon through the store | LANDED (deem 4fb5cb57c, 1bee22d93, a4efbc16b): `logos_00_blockstore_seam` clean with 3 canaries, red at 21 sites on the pre-seam stdlib; memoria/store fixtures and the version laws green; ABI 0.81 |
| B1 | blocks are allocated, resized and freed only through the store instance; provisional blocks (`is_provisional`); abort frees a transaction's born blocks (G2) | LANDED (deem cab047966, d1c2eb76f, S2b): `logos_00_blockstore_seam` clause A also forbids `node_alloc`/`node_free`/`node_grow`/`tree_release_tracked`; `logos_09_store_abort_born_valgrind` clean, red under both controls (abort without the set: 1 block lost; untracked release plus the set: invalid free). See note B1 |
| B2 | the device trait plus a RAM device; the transactional allocator; publication by header switch | a store on the RAM device passes the store fixtures and the law suite unchanged. LANDED (deem f83caf51f, 187cedf25; ABI 0.83): `logos_09_devstore_*` (95: every pass fixture that builds a store, rerun with `LOGOS_MEM_STORE_DEVICE=ram`, the law suite among them) green; `memoria_store_device_publish` green, red when frees are immediate; `memstore_smoke` corrected (it read a raw address as a cell). See note B2 |
| B3 | the file device with fsync; consistency points; restart (G5, G9) | a committed checkpoint survives a process restart; a crash injected at each publication step recovers to the last checkpoint. LANDED (7272f8243, 1731e2154, deaffa0c9, 021fe1332): `memoria_store_file_device`, `logos_09_store_file_device_crash`. See note B3 |
| B4 | the bounded cache, with eviction at quiescent points | the fixtures pass with a cache smaller than the working set. LANDED (20cea8467, e65e8e09e, 29642d0e5, e4b721832, 70a7a3797, 74095c10e): `logos_09_devcache_*`, `memoria_store_file_device`; row-end corpus run 1077 12163/12163. See note B4 |
| B5 | hot/cold regions: tracing, cooling, the cold counter table, counter rebuild (G6, C2, C4) | truncation frees exactly the blocks the facade lemmas predict (an independent oracle: reachability by traversal). LANDED (1853ff010, 2a007d94e, f41ae1cd8, 0fad331af, 2c357fb85, c1a4aac3f, 2ceaf1354): `memoria_store_regions`, `logos_09_store_file_device_crash`; row-end corpus run 1084 12164/12164 (4 disabled). See note B5 |

### Note B1: what "without traversal" means under ARC

The MemoryStore abort keeps the release from the snapshot's root and adds the born set rather than replacing one with the other. Giving back the shares a born block holds on older blocks needs each born block's child cells AND their level, and engine nodes do not stamp their level in every header (only roots and directory nodes do). The release from the root supplies the levels and visits only blocks whose count reaches zero (the transaction's private blocks) plus one decrement per boundary edge, so its cost is that of the born list. The set adds exactness for blocks that were allocated and never linked; such a block's own shares are leaked (a counter too high), never corrupted. A store without counters (OLTP, C3) frees from the set alone. Stamping every node's level would make the set sufficient under ARC too; it is not a B1 item.

In the MemoryStore a provisional block keeps its address at commit, so the distinction lives in the store's set, not in the id bits. An external store's id carries it (D3).

### Note B2: the device store

- **Ids.** On a device the store places blocks in size classes of 256 << c bytes, each aligned to its class size (buddy placement, no coalescing yet), none crossing a device segment. The id is physical: position | class, so a cell is not an address. `LOGOS_MEM_STORE_DEVICE=ram` makes `store_new` build such a store, and `logos_09_devstore_*` reruns every pass fixture that builds a store on it, with the same `.expected`. A reference followed or minted anywhere but through the store breaks there. The first run found one: `memstore_smoke` wrote a block address into a child column and asserted that a cell equals the address. Both lines now go through the store; D1 makes the address the heap store's private choice.
- **The allocator across publication.** A block placed since the last publication is reused as soon as it is freed. A block placed before it may still be reached through the current header, so its extent waits until the next switch. Abort is B1's born set.
- **Publication.** The image holds the committed history (each directory root as a physical cell), the branches, the id sequence, and the allocation state at the cut: the device size and every extent free at that moment. That is the free lists, the extents waiting for this switch, the born blocks of open write transactions, and the image being retired. The image is written into a freshly placed extent, then a barrier, then the header slot not holding the current publication (sequence, image cell and length, device size, check word), then a barrier. A torn header fails its check word and the other slot stands.
- **Open.** The valid header with the highest sequence wins. Counters are rebuilt by traversal from the published roots (D4). The open panics if a published block lies inside an extent the cut lists as free, or if two published blocks overlap.
- **Departure from layer 3 as written.** The allocation state is published whole with each image, not as a CoW allocation map inside each snapshot (SWMR). The semantics match: state versioned with the data and published by the same switch, postponed frees, nothing published on abort. Only the encoding differs, and its cost is O(free extents) per publication. The incremental map is due when open must avoid the traversal, which is B5 with its persisted cold counters.
- **Known leak.** Blocks reachable only from a removed snapshot that still has an open handle at publication count as live in that image. After a crash they leak; they are never corrupted.

### Note B3: the file device, checkpoints, restart

- **The device.** `FileDevice` (`logos.std.io.fs`) is a file through the OS. Its barrier is an fsync, issued through io_uring like every other std file operation. It lives in std, beside `File`, because the block level below std assumes no OS (E3). Every block stays resident (F1): open reads the file whole into segments, and a write goes to the resident copy and to the file.
- **What a publication writes.** A block reaches the device at the publication that first needs it: every block not on the device yet (`fresh`) is written before the image. That is the blocks placed since the last switch, plus the blocks of a write transaction that was open at an earlier switch. Those were free in that image, and the transaction may still rewrite them in place, so they stay unpublished until the publication that commits them. Each such block lies in an extent free at the last cut, so the writes never touch a published block.
- **Checkpoint and restart.** A checkpoint (G5) is a publication; its label is the snapshot label. Commits between checkpoints live only in memory (D3). Restart (G9) is `store_open` on the file: the head is master's tip at the last checkpoint.
- **Crash injection.** `logos_09_store_file_device_crash` publishes a checkpoint through a device that ends the process at its K-th write or barrier, for every K and in two modes. In `kill`, writes issued before the crash survive and the crashing write is torn. In `lose`, only writes followed by a completed barrier survive. A fresh process must find exactly the checkpoint that the gate's durability model predicts from the logged device operations. That model is independent of the store: the header slots are the writes below 4096, and a publication counts once its header write is durable. The fresh process then publishes around an open transaction and commits it, and a fourth process must find the result. Three controls each make it fail: no data-block writes; open transactions' blocks not kept for the next publication; the header written before the image.
- **Not covered.** A newly created file is not made durable in its directory (no fsync of the parent). Checksums stay deferred (H).

### Note B4: the bounded cache

- **Residency left the device.** The store's cache (layer 4) holds a copy of each resident block, keyed both ways (cell → copy, copy → cell). A device only moves bytes in and out (`read`, `write`) and orders them (`barrier`); `map` and `locate` are gone, and `FileDevice` holds no copy of its file. ABI 0.84.
- **Quiescent points.** Store-level forks, finds and merges, the end of a publication, and the end of an open. Each sheds resident copies until the cache is within its bound (`store_set_cache`). Only a descriptor's directory root stays, because the descriptor holds it by address. A handle is not pinned (D6): a block address kept past a quiescent point reads freed memory, or fails the reverse lookup (`dev_cell_at`). The zero-bound runs found two such addresses, both in `memstore_smoke`, each held across a fork: a committed container root and an open transaction's block. The fixture now keeps ids and resolves them after the fork.
- **Write-back.** A block not yet on the device is written when it is evicted, into its own extent. That extent is free at the last cut, so the write is crash-safe, whether the block is committed or still an open transaction's: an evicted transaction block is reread with its latest bytes. This is F3 without a provisional place. The ids are physical already (D3). The next publication writes only the unpublished blocks that are still resident.
- **Counters.** Block counters never reach the device: open rebuilds them (D4). An evicted block's counter is kept in a store-side table and restored when the block is read back. The table is the seed of B5's cold counter table.
- **Controls.** Each of these makes the zero-bound family or `memoria_store_file_device` fail:
  - an evicted block's counter not kept, and reread from the device instead (`shared false`);
  - no write-back (26 of 98 failed);
  - directory roots not kept (29 of 98 failed).
  Poisoning an evicted copy before freeing it was tried and dropped: without it, the stale read in `memstore_smoke` failed all the same.
- **Acceptance.** `LOGOS_MEM_STORE_DEVICE=ram-evict` bounds the cache at zero bytes, so every quiescent point evicts every block it may. In that mode each evicted clean block is also checked against its device copy, counter aside. No control was run for that check. `logos_09_devcache_*` reruns every device-store fixture that way, against the same `.expected`. `memoria_store_file_device` runs every store on the file with a 4 KiB cache, so the crash gate reads blocks back from the file, and it checks that a zero bound leaves exactly the two directory roots resident.
- **Not covered.** Open still loads every published block once to rebuild counters. Persisted cold counters (B5) remove that. Eviction order is arbitrary, with no recency.

### Note B5: hot and cold regions

- **The cold table.** A device store keeps a table from cell to count, outside the block headers (D4). A cold block's count is the number of references cold blocks hold to it plus the cold entries rooted at it. `store_cool(id)` cools a committed entry: the walk from its root stops at cold blocks, every block it enters becomes cold, and each reference such a block holds counts on its target. The cold set stays closed under references, so no cold block refers to a hot one (L1). Cooling costs the blocks not yet cold; it is not limited to the oldest entry.
- **Counters at runtime.** Every block, hot or cold, keeps its counter in memory, and every free goes by it (ARC). A block whose counter reaches zero leaves the table, and the references it held are given up there before its children are released; a cold block freed while its cold count is not zero panics. The table follows ARC; it does not decide frees. **Departure from D4 as written:** the hot region is not reclaimed by a runtime trace. A counter in memory costs nothing and never reaches the device (B4), so tracing is how open rebuilds hot counters, not how frees are decided.
- **Truncation (G6).** `store_truncate(id)` removes a committed entry that is neither a branch tip nor open, although later entries descend from it. Its children take its parent, a merge commit drops it from its further parents, and its tree is released. On a device the freed extents are reusable after the next publication, so a crash leaks and never corrupts (D4).
- **Publication and open.** The image (format 2) carries the cold entries and the cold table, behind the same header switch as the blocks. Open takes cold counts from the table, traces the hot region from the published roots, stopping at cold blocks, and adds one for each reference a hot block holds and for each hot entry's hold. It reads the hot blocks and the cold roots, no other cold block. A cold entry may be truncated while hot entries still share its blocks: those blocks stay cold, counted by the cold blocks still holding them (possibly zero), and the trace at open finds the hot references to them.
- **Counter rebuild (C4).** `store_verify_counters` recounts every counter and every cold count by a full traversal from the roots and compares them with the store's own. The table is published with its image, so a crash leaves the table that matches the image that survives.
- **Acceptance.** `memoria_store_regions` builds a linear history of twelve ticks, cools two checkpoints, and truncates from the back: hot ticks before a checkpoint, hot ticks between two cold checkpoints, a cold checkpoint, and after a reopen a cold checkpoint that hot ticks still share. The oracle is the fixture's own walk over the blocks. Each truncation's freed cells, from the store's free log (`store_log_frees`), must equal two predictions: the lemmas' prediction from the neighbours alone (on a linear history a block lives in an interval, L3, so removing s frees what s reaches and neither neighbour does), and global reachability before and after. The cold table and every counter are checked against counts from the same walk, before and after a reopen, and the reopened store must read exactly the hot region and the cold roots from its device. The crash gate cools cp1 before the crashed publication, truncates it under a recovered cp2, and requires a full recount at every recovery.
- **Controls.** Each of these makes the fixture and the crash gate fail:
  - a freed cold block keeps its references' cold counts (the store's own assert fires);
  - open traces the cold region too (open's overlap check fires);
  - open reads every cold block, nothing else changed (`reopen true true false`: the read count);
  - open ignores the table's counts (`reopened counters false false`);
  - truncation does not release the tree (every truncation check false);
  - cooling does not recurse (`cool t4 false`, then the store's assert).
- **Not covered.** The cold table is published whole, like the allocation state (B2): O(cold blocks) per publication, and bounded by a device segment. An incremental section is due. Nothing cools or truncates by itself; the caller names the entry. The known leak of B2 extends to an open removed entry's cold hold. The heap store has no cold region.

## Open

- O1. The SWMR pool on rollback. In C++, `allocation_pool_` is a store member that is loaded only at open, and `do_rollback` only unlocks it. Deferred by User ; to be verified by a run.
- O2. OLTP as a second external store (C3, D4): its order relative to B4/B5.
- O3. CLOSED: §G confirmed as written.
