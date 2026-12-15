# ADR 0066. A view into a snapshot's blocks borrows its source (mem.bt handles, cursors, column views, Writ readers)

Status: ACCEPTED (O1 and O2 decided by User as deem advised). Refines [0039](0039-persistent-snapshot-structures.md) (snapshots), [0020](0020-memoria-container-interface-plane.md) (the container plane); relates to [0063](0063-logos-memoria-codesign.md) (Logos ↔ Memoria co-design) and [0028](0028-datalog-engine-borrowck-traits.md) (the borrow checker that enforces it).

## Problem

### Four squeue rows in a row are one defect

Between and four soundness-queue rows had the same shape. In each, a value that points into memory owned by something else carries a raw pointer and no lifetime. A safe producer answers it from a borrow, and a safe reader dereferences it after the owner is gone:

| row | type | owner | closed by |
|---|---|---|---|
| container_element_views | `Container::ViewInStore` | the fabric `Buffer` | GAT `ViewInStore<'s>` (0c1172f04) |
| dview_and_cursor_element_views | `DView`, Canon DView map `get`, `BTreeRows` | the viewed bytes, the map | `DView<'a>`, `BTreeRows<'a, K, V>` (034f19fc5) |
| memoria_bt_views | `MemBlocks` | the snapshot / the store | `MemBlocks<'s>` (e06fe6c3c) |
| memoria_bt_column_views_and_cursors | `CtrMetaDoc`, block handles, column views, cursors, tree handles | the snapshot | R2, R5, R4, R3, R6 (…) |

Each closure found the next member. The class has to be enumerated by property and closed by one rule, not one row at a time (the symptomatic-churn rule).

### Measured class

Enumerator: `~/.claude/jobs/3202196e/tools/rawview_borrow_census.py`. It lists every `pub struct` in stdlib that meets all of:
- it has a raw-pointer field;
- it has no lifetime parameter;
- it is not `#[borrow_carrying]`;
- it is not an owner (Vec, Rc, Box …);
- a SAFE `pub fn` that takes a `&` returns it.

The run found 22 types. Those in mem.bt, with their safe producers:

- **Tree handles** `{root: *mut u8, level, …}`:
  - `Btvec<P>`: `btvec_create`, `tree`;
  - `Btfl<N, P>`: `btfl_create*`, `btfl_bulk_build`, `tree`;
  - `SymSeq<P>`: `symseq_create`, `louds_create`.

  A Canon family holds one in a field, next to its `Rc<dyn Snapshot>`.
- **Cursors and locations** `{leaf: *mut u8, idx, …}`:
  - `BtvecCur`: `btvec_seek`, `_cur_next`, `_cur_prev`, `_cur_skip`;
  - `BtflSeek`: `btfl_seek`, `btfl_seek_k`, Canon `seek_key`;
  - `BtflLoc`: `btfl_select`, Canon `select`;
  - `BtflEntryCur`: `btfl_seek_nth`;
  - `BtflValCur`: `btfl_row_at`;
  - `BtflPairWalk`: `btfl_walk_pairs[_from]`;
  - `SymLoc`: `symseq_select*`.

  Each navigation fn takes `snap: &P::Store` and `cur` separately, and it dereferences `cur.leaf`.
- **Column and node views**:
  - `PdtBuf`: `ColRef::as_buf`, `PdtBuf::index`;
  - `PkdSsrle`: `NodeView::ssrle`;
  - `PkSrc`: `BtssBuf::src`;
  - `NodeView`: `node_view`.
- **Directory and blocks**:
  - `DirEntry`: `MemorySnapshot::root_of`, `root_of_mut`;
  - `MemBlockPtr`: `MemorySnapshot::alloc_block`, `alloc_branch_block`.
- **Writ readers over snapshot blocks**:
  - `CtrMetaDoc`: `ctr_meta_get`;
  - `WView2`: `CtrMetaDoc::view`, `MemorySnapshot::ctr_user_meta`, `ctr_meta`;
  - every `WAny` a `WView2` reader answers (`WAny` is a value word, and a Ref is an absolute pointer).

The enumerator also finds members outside mem.bt. Each needs its own verdict, by a run:
- `SplitPair<T>` (`slice_split_at(&[T])`);
- `Slot<T>` (`Writ::put(&mut self)`);
- `Type` (`type_of_val(&T)`, `OView::as_type`);
- `Ident` (`Template::name(&OView)`);
- `StringView` (RTTI names: rodata, likely `'static`, sound).

### Cost constraint

btfl is the multimap find hot path for deem (`btfl_seek_k`, `btfl_key_stream_k`, `select_span_eq2`, `pdt_lower_bound_u64`). `logos_09_mm_find_cost` measures 5236 Ir/find at -O2 (ceiling 8926, the C++ floor). A lifetime costs nothing at run time. An added re-resolve or copy does cost, and deem asks that the price not move by more than ~3%.

## Decisions

### D1. A handle into a snapshot's blocks borrows the snapshot (as Rust)

A type that points into blocks another value owns takes that value's lifetime:
- `T<'s>`, with `PhantomData<&'s Owner>`;
- its safe producers take `&'s Owner` (or `&'s self`) and answer `T<'s>`;
- the `unsafe` raw constructors (`from_raw`, `*_adopt`, `wview2_from_ptr`) answer a caller-chosen `'a`;
- use sites name the type without `<'_>` where Rust elides it (`let`, `&T` params, turbofish). Logos accepts this, as measured on `MemBlocks`.

The type keeps the same fields, so the layout and the generated code do not change.

### D2. A cursor borrows the snapshot it was taken from

- `BtvecCur<'s>`, `BtflSeek<'s>`, `BtflLoc<'s>`, `BtflEntryCur<'s>`, `BtflValCur<'s>`, `BtflPairWalk<'s>`, `SymLoc<'s>`.
- A navigation fn ties its arguments together: `btvec_cur_next<'s, P>(snap: &'s P::Store, t: &Btvec<P>, cur: BtvecCur<'s>) -> BtvecCur<'s>`. A cursor from another snapshot, or one that outlived its snapshot, is refused at compile time.
- The cost is zero by construction. The gate is `logos_09_mm_find_cost`, measured before and after.

### D3. Column views borrow their node or column

`ColRef::as_buf(&'a self) -> PdtBuf<'a>`, `NodeView::ssrle(&'a self, …) -> PkdSsrle<'a>`, `BtssBuf::src(&'a self) -> PkSrc<'a>`.

`ColMut` / `ColRef` / `PdtCol` / `PdtColVar` stay `#[borrow_carrying]`. That is sound but coarse; replacing it with a lifetime parameter is a separate, later row.

### D4. Writ readers over borrowed bytes

- `WView2<'a>`. A rodata blob (`WritStatic`) answers `WView2<'static>`; a snapshot's document answers `WView2<'s>`.
- `CtrMetaDoc<'s>`. Its `owned()` (mode-3 bytes copied out) answers `CtrMetaDoc<'static>`.
- How `WAny` Refs are read: D6.

### D5. A tree handle borrows its snapshot (O1)

- `Btvec<'s, P>`, `Btfl<'s, N, P>`, `SymSeq<'s, P>`: the safe producers take `&'s` the snapshot and answer `'s`. A write takes `&mut`, so a handle held across a COW root move is refused.
- A Canon family keeps its raw root fields beside its `Rc<dyn Snapshot>` and opens the view per call with `unsafe fn …::from_raw(&'s snap, root, level, …) -> Btfl<'s, …>`. SAFETY: the family's `Rc` hold plus its root refresh after a write.
- The view is NOT opened by re-resolving the root cell per call (`dir_get` costs ~1% of the find misses).

### D6. A Writ Ref is read through its view (O2)

- A value-form Ref in `WAny` stays a lifetime-free id; an owned `WAny` stays `'static`.
- A Ref is dereferenced only by `WView2<'a>` (`get(…)` answering an `'a` value). Before the deref the view checks, with one range compare, that the Ref lies inside its bytes.
- If that check cannot be made cheap and total, the fallback is `WAnyRef<'a>`.

## Decided (formerly open)

- **O1 → D5.** Tree handles borrow the snapshot; no `Rc` hold on the hot path.
- **O2 → D6.** Refs are read through `WView2<'a>`; `WAnyRef<'a>` only if the range check cannot be cheap and total.

deem's argument, accepted by User the same day:
O1, borrowed `Btfl<'s, N, P>`:
- Only a borrow ties the handle to the snapshot's MUTATION. A write takes `&mut`, so a handle held across a COW root move is refused. An `Rc` hold keeps the blocks alive but still lets a stale root outlive a write: it fixes the free, not the move.
- No refcount on the hot path.
- A Canon family keeps its raw root fields and opens the view per call through `unsafe fn …::from_raw(&'s snap, root, level, …) -> Btfl<'s, …>`. The SAFETY argument is the family's `Rc` hold plus its root refresh after a write.
- The view must NOT be opened by re-resolving the root cell per call: `dir_get` already costs about 1% of misses in the find profile.

O2, Refs read only through the view (`WView2<'a>::get(…)` answering an `'a` value):
- A Ref stays a lifetime-free id, the same shape as D5's id.
- An owned `WAny` stays `'static`, and far fewer of the 93 sites change.
- Condition: the view checks that the Ref lies inside its bytes before the deref, with one range compare. If that check cannot be cheap and total, use `WAnyRef<'a>` instead.
- deem holds no `WAny` / `WView2` code outside stdlib and tests.

## Rows

Each row closes with:
- a fail fixture per shape (the escape refused with E0515 / E0597);
- a control: the producer answering `'static` admits the fixture again, checked with a full stdlib build in both directions;
- the full gate, plus `logos_09_mm_find_cost` measured before and after (D2 and D3 rows).

| row | scope | depends |
|---|---|---|
| R1 | `MemBlocks<'s>` | DONE e06fe6c3c |
| R2 | `CtrMetaDoc<'s>`, `WView2<'a>` producers in mem.bt (D4, without `WAny`) | DONE 0a77cc99c |
| R3 | cursors and locations (D2): btvec, btfl, symseq, Canon `seek_key` / `select` | DONE: `BtvecCur<'s>` (btvec_seek / _cur_next / _prev / _skip), `BtflLoc` / `BtflSeek` / `BtflEntryCur` / `BtflValCur` / `BtflPairWalk<'s>` (btfl_select / _seek[_k] / _seek_nth / _row_at / _walk_pairs[_from]), `SymLoc<'s>` (symseq_select*) borrow the snapshot; Canon `seek_key` / `select` answer `BtflSeek<'_>` / `BtflLoc<'_>` (the container's borrow); Canon's pair walk (`#[borrow_carrying]`) holds `BtflPairWalk<'static>` via `unsafe fn detach`. `BtCur` stays the `unsafe` ops layer's (its producers take a raw root). Fixtures fail/memoria_btvec_cursor_outlives_snapshot_fail, memoria_btfl_cursor_outlives_snapshot_fail, memoria_symseq_loc_outlives_snapshot_fail |
| R4 | column views (D3): `PdtBuf<'a>`, `PkdSsrle<'a>`, `PkSrc<'a>`, `NodeView<'a>` | DONE: `NodeView<'a>` (`node_view(MemBlockPtr<'a>)`), `ColRef<'b>` / `ColMut<'b>` (the view's borrow, no longer `#[borrow_carrying]`), `PdtBuf<'a>` (`as_buf() -> PdtBuf<'b>`; `PdtHolder::view(&self)`, its buffer private), `PkdSsrle<'b>` (`NodeView::ssrle`), `PkSrc<'_>` (`BtssBuf::src`); the raw adopters (`pdtbuf_adopt`, `pdtbuf_format`, `pkd_ssrle_adopt`, `pk_src_cells`, `node_view_at`) are `unsafe` with an unbounded lifetime. Fixtures fail/memoria_node_view_outlives_snapshot_fail, memoria_pdtbuf_outlives_column_view_fail, pdt_holder_buffer_outlives_holder_fail, memoria_ssrle_outlives_node_view_fail. `ColsBatch` and Canon's LeafBatch / LeafWalk hold detached `'static` views under `#[borrow_carrying]` / `unsafe` until R3 |
| R5 | `MemBlockPtr<'s>`: a handle borrows the block plane it came from (`BlockStore` producers answer `MemBlockPtr<'_>`, `MemBlocks<'s>` `plane_handle` / `plane_alloc` / `plane_grow` answer `MemBlockPtr<'s>`); dirmap's functions and `DirRoot` / `DirPriv` carry `'s`; a snapshot descriptor's directory root is `MemBlockPtr<'static>` read under `unsafe` (`into_static`). `DirEntry` needs none: its `root` is read only under `unsafe` | DONE; fail/memoria_block_ptr_outlives_snapshot_fail |
| R6 | tree handles (D5) | DONE: `Btvec<'s, P>`, `Btfl<'s, N, P>`, `SymSeq<'s, P>`, `ZHist<'s, P>`; `*_create` / `louds_create` / `btfl_bulk_build` / `zhist_build` take `&'s` the snapshot; `btvec_at` / `btfl_at` / `symseq_at` / `zhist_at` are `unsafe` with an unbounded `'s`; Canon's `tree()` / `tree_mut()` / `labels()` / `zh()` answer `'_` (the container's borrow). Tests that passed `&mut snap` where `&P::Store` is taken now pass `&snap` (rustc E0502 otherwise). Fixtures fail/memoria_bt_tree_handle_outlives_snapshot_fail, memoria_btfl_symseq_handle_outlives_snapshot_fail; control both ways. Closes squeue memoria_bt_column_views_and_cursors_without_snapshot_lifetime_admits |
| R7 | Ref reads through `WView2<'a>` (D6) | R2 |
| R8 | outside mem.bt: `SplitPair`, `Slot`, `Type`, `Ident`. A run decides each verdict; each needs its own squeue row if admitted | — |
