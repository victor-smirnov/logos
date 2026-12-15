# ADR 0057. Arbitrary self types: rustc's model

Status: ACCEPTED (User; U1/U2 resolved as recommended). Rows G0 and R1 landed (records below). User approved adopting `arbitrary_self_types` (#44874, RFC 3519) ; this text is R0. Open questions resolve as rustc does, under the standing ruling of. The ABI may break: a minor bump, with `abi/logos.abi` regenerated in the implementing row's commit.

**Which rustc.** The oracle is rustc 1.98.1 (48a229cea), run with `RUSTC_BOOTSTRAP=1` and `#![feature(arbitrary_self_types)]`. There the feature is unstable: `use std::ops::Receiver` is E0658 without it (as02). It is still unstable on master, per the survey. DIVERGENCES A5 applies: there is no gate, and `#![feature(..)]` is accepted and ignored. Stable rustc already accepts these receivers: `self`, `&self`, `&mut self`, `self: Box<Self>`, `Rc<Self>`, `Arc<Self>`, `Pin<P>`, and nestings of them such as `&Box<Self>`. Those are in scope as parity fixes.

This ADR extends ADR 0047 (one trait-object model), ADR 0052 (handles as Rust) and ADR 0055 (D6: the probe walks `builtin_deref`, then `Deref`). With ADR 0055 D8 (`#[derive_coerce_pointee]`), it lets a Memoria handle be a receiver and be dispatched through `dyn`: `self: BlockRef<Self>` called on `BlockRef<dyn Tr>`.

## Problem

**No receiver rule exists.** A census by property over src/compiler and include/logos/compiler, on origin/main dbc5f92bf, found these:
- **Declaration.** A declared `self: T` is never classified or checked:
  - `has_self_receiver` is a bool, and the type is just `param_types[0]` (`sema_collect.cpp`);
  - the one comparison of receiver shapes, between an impl and its trait (`_self_shape_artefact`), is dead by tautology (round `probes/2026-09-09k-selfrecv`);
  - there is no E0307, E0801 or E0658-for-receivers anywhere.
- **The probe.** `probe_method_` (sema_expr.cpp, about 250 lines) builds steps from `&` / `&mut` / the `deref` lang item (`deref_target_type_`) / array unsize / DstRef. A candidate applies when `probe_self_head_match_` matches its `param_types[0]` against the step type, autoref'd 0, `&` or `&mut`.
  - A `self: Box<Self>` method is therefore found at the `Box<S>` step structurally: the RFC 3519 shape exists by accident.
  - No receiver site is special-cased by a type name. Box, Rc, Arc and Pin are named by lang item elsewhere (`is_box` 66 sites, `type_is_lang_item` 11), and none of those sites is in the probe's receiver matching.
- **dyn.**
  - `dyn_incompatibility_` (sema.cpp) never looks at the receiver's type.
  - `gen_dyn_dispatch` (mlir_gen_dyn.cpp) always passes the thin data pointer as `self`.
  - `try_method_on_dyn`'s slot matching asks only `Ref` vs `MutRef`.
  - Nothing plays the role of `DispatchFromDyn`.
- **Borrow check.** `self_kind` / `self_kind_from_key` (borrow_bir.inc) and `method_self_kind` (borrow_check.cpp) classify a receiver by the callee key's prefix (`ref_`, `refmut_`, `pmut_` / `pconst_`). A `Box<Self>` / `Rc<Self>` receiver is 0 (by value), and 0 also means "unresolved".
- **Stdlib.** `Receiver`, `LegacyReceiver`, `DispatchFromDyn` and `CoerceUnsized` exist nowhere; `deref` / `deref_mut` are lang items in `lang/ops`.
- **Gate.** `logos_28_probe_exhaustive` has no axis for the declared receiver type. Its `selfk` is `&self` / `&mut self` / `self` only.
- **Corpus.** `self: Box<Self>` / `Rc<Self>` / `Arc<Self>` / `Pin<&mut Self>` with `Self` a user type appear 0 times uncommented in tests/ and stdlib/. Imported tests that had them were rewritten to `self: Type` (`tests/imported/notes/B141-ui-surfaced-gaps.md`).

**Measured.** The battery was 49 programs, with expectations written before the run. Logos ran on origin/main dbc5f92bf (`logosc 0.142.0-preview+worktree-agent-af3574c9cf8a66b7d-gd156224c`, fresh build).

| program | rustc 1.98.1 | Logos |
|---|---|---|
| `self: Box<Self>` / `Rc<Self>` / `Arc<Self>` / `&Box<Self>` / `Pin<&mut Self>`, concrete call | runs | agrees |
| `Rc<dyn Tr>`.m() with `fn m(self: Rc<Self>)` (stable) | runs, 5 | **CRASH** (SIGSEGV) |
| `Box<dyn Tr>`.m() with `fn m(self: Box<Self>)` (stable) | runs, 6 | **CRASH**: valgrind, invalid read at address 0x6, the field read as the box pointer |
| `Arc<dyn Tr>`.m() with `fn m(self: Arc<Self>)` (stable) | runs, 5 | **CRASH** |
| `fn g<T: Tr>(r: Rc<T>) { r.m() }`, `m(self: Rc<Self>)` (stable) | runs, 5 | refused: "cannot move out of `_t3`, which is behind a reference" |
| `impl S { fn m(self: D<i32>) }` (`D: Deref`; the target is not `Self`) | E0307 | **ADMITS** (`S::m(d)` runs) |
| `fn m(self: Vec<Self>)` | E0307 | refused, but as "no method `m`" |
| `S::m` with `self: Rc<Self>` called on a plain `S` | E0599 | agrees |
| `r.m(); r.m()` with `self: Rc<Self>` | E0382 | agrees |
| an inherent `self: Rc<Self>` beside a trait method of the same name on `Rc<T>` | runs (inherent) | agrees |
| user `Receiver` (`impl<T> Receiver for BlockRef<T>`), `self: BlockRef<Self>` | runs (feature) | refused: unknown trait `Receiver` |
| user `Deref` `D<T>`, `self: D<Self>` | E0658 stable; runs with the feature | refused: no method |
| `d.k()` through a generic user `Deref` `D<T>` to `S::k(&self)` (stable, no receiver feature) | runs | **refused**: "`D<S>` has no method `k`" (ADR 0055 R2i's METHOD class; non-generic `D` agrees) |

The rustc-only battery (feature on) fixes the rules this ADR adopts:
- **Shapes that run:**
  - `self: &BlockRef<Self>` (as04);
  - `S::m(b)` as a path call (as18);
  - `Box<BlockRef<S>>`.m(), by Deref then the Receiver step (as20);
  - a bound `T: Tr` with `self: BlockRef<Self>` (as11);
  - `D<Self>` with `Deref`, picked by value before the autoref'd `&self` method of the target (as14 prints `recv`).
- **Shadowing:**
  - `BlockRef::m(self)` beside `S::m(self: BlockRef<Self>)` is E0034 (as05);
  - `BlockRef::m(self)` beside `S::m(self: &BlockRef<Self>)` is E0034 (as05c);
  - `BlockRef::m(&self)` beside `S::m(self: BlockRef<Self>)` picks `S::m` (as05b).
- **Refusals:**
  - a chain of two user receivers `BlockRef<Wrap<S>>` to `self: Wrap<Self>`: E0599 (as06; the probe does not apply a receiver at a non-first step);
  - `self: BlockRef<Self>` in a trait used as `dyn` without `DispatchFromDyn`: E0038 (as07); with `where Self: Sized` the trait stays dyn-compatible (as07b);
  - `self: *const Self`: E0658 `arbitrary_self_types_pointers` (as08);
  - a generic `fn m<R: Deref<Target = Self>>(self: R)`: E0801 (as17);
  - `self: BlockRef<i32>`: E0307 (as12);
  - `impl Receiver` beside `impl Deref` for one type: E0119 (as13: the blanket);
  - by-value `b.m()` twice: E0382 (as10);
  - through `&b`: E0507 (as19);
  - a `self: BlockRef<Self>` method on a plain `S`: E0599 (as21).

## Decision

D1. **`Receiver` in `logos.lang.ops`** (`core::ops::Receiver`):
- the trait is `pub trait Receiver { type Target: ?Sized; }`;
- a blanket `impl<P: ?Sized + Deref> Receiver for P { type Target = P::Target; }`, as on master, so every `Deref` type is a receiver, and a user type that cannot `Deref` (a block handle that needs a store to resolve) implements `Receiver` alone;
- `DispatchFromDyn<T>` in `logos.lang.ops`, with rustc's impls: `&'a T`, `&'a mut T`, `*const T`, `*mut T`, `Box<T>` (Global only, ADR 0056 D6), `Rc`, `Arc`, `Weak` (both), `NonNull`, `Pin<P>` where `P: DispatchFromDyn`, and the impls `#[derive_coerce_pointee]` emits (ADR 0055 D8);
- a user impl of `DispatchFromDyn` is refused (E0658, ADR 0055 D8).

D2. **A receiver is valid by the Receiver chain** (rustc `check_method_receiver`). `self: R` in an impl or trait whose `Self` is `S` is valid iff walking `R` by `Receiver::Target` (including `&`, `&mut`, and `Box` by D4 of ADR 0055) reaches `S`. Otherwise:
- E0307 `invalid self parameter type: R`;
- E0801 if `R` is a type parameter of the method;
- E0658 (`arbitrary_self_types_pointers`, U1) if the chain passes a raw pointer.

A trait's method and its impl's method must agree on the receiver after substituting `Self` (rustc E0053). This replaces the dead `_self_shape_artefact`.

D3. **The probe walks the Receiver chain** (rustc `probe.rs`, RFC 3519).
- The autoderef steps of the receiver expression are by `builtin_deref`, then `Deref` (ADR 0055 D6). Candidate assembly also walks `Receiver::Target`, so a type that is a `Receiver` but not a `Deref` contributes the candidates of its target, and only the first step's receiver type is matched against `self: R`.
- A candidate's `self` type is unified with the step type: by value, then `&`, then `&mut`, as today.
- **Shadowing.** When the pick is a by-value or `&` candidate, the next autoref tiers of the same step are checked for a candidate with the same name whose `self` type is reached through a different step. If one is found, the result is E0034 (as05, as05c). A by-value pick on the inner type over a `&self` method of the outer one is no error (as05b).
- `probe_self_head_match_` stays the matcher. The new parts are the steps contributed by `Receiver::Target` and the shadowing check.

D4. **dyn dispatch by `DispatchFromDyn`.**
- A method is dyn-callable iff its receiver `R[Self]` satisfies `R[Self]: DispatchFromDyn<R[dyn Tr]>`, or it has `where Self: Sized`. Otherwise the trait is not dyn compatible (E0038), and `dyn_incompatibility_` asks this.
- The vtable slot takes the receiver in the concrete method's ABI, `R[S]`. The call site converts the fat receiver `R[dyn Tr]` by keeping its value and dropping the metadata (rustc's DispatchFromDyn codegen: the one non-ZST field, recursively down to the pointer, made thin).
- Today's thin data pointer equals that only for `&` / `&mut`, so the three CRASH rows above are this defect: an owned receiver struct is handed over as its pointee.

D5. **Borrow check by the receiver's type.** A call's receiver use is the use of the declared `self` type after substitution:
- by value moves the handle (`Rc<Self>`: E0382 on reuse);
- `&R` borrows it, and `&mut R` borrows it mutably.

`self_kind_from_key`'s key prefixes and "0 = unresolved" go, and an unresolved receiver is an ICE (the standing rule). The generic `Rc<T>` refusal above is this defect: the receiver of `r.m()` was autoref'd and then moved out of the reference.

The language does not change for a program rustc accepts, except that it now compiles where it was refused and prints rustc's output where it crashed.

## Rows

Budgets are compiler sources and headers, comments included. Fixtures, generators, ledgers and `abi/logos.abi` are not counted, and stdlib is budgeted separately. A row that reaches 2× its budget stops and reports. Each row: neighbours close in the same commit or become squeue rows with a named reason; the `rcv_*` ledger falls monotonically.

| row | content | budget | gate | deletes |
|---|---|---|---|---|
| R0 | this text | — | L0, `/^logos_00_/` | — |
| G0 | the `rcv_*` family of `logos_28` + its ledger, measured on main. squeue rows: the dyn dispatch CRASH through `self: Box<Self>` / `Rc<Self>` / `Arc<Self>` (stable Rust, tier 1), the generic `Rc<T>` receiver refusal, the E0307 admit | generator ~400 py | logos_28 ×3 | — |
| R1 | D4 + D1's `DispatchFromDyn`: dyn compatibility by the receiver, vtable slots in the receiver's ABI, the fat-to-thin receiver conversion; **closes the CRASH** | +180 −40; stdlib +40 | logos_27, logos_28 `rcv` DYN cells, valgrind on them | the thin-data-pointer assumption of `gen_dyn_dispatch` for non-reference receivers |
| R2 | D1's `Receiver` + D2 validity (E0307 / E0801 / E0658 / E0053) | +140 −40; stdlib +15 | logos_28 `rcv` refuse tier, `fail/*` re-expected | `_self_shape_artefact` |
| R3 | D3: Receiver steps and shadowing (E0034) | +200 −60 | logos_28 full ×3 (all families) | — |
| R4 | D5 receiver kinds by type | +60 −50 | BIR ledger, logos_28 `rcv` MOVE cells, logos_29 | `self_kind_from_key`, `method_self_kind`'s key reading |

Total ≈ +580 / −190 compiler, stdlib ≈ +55 (±50%).

**Order.**
- G0 comes first.
- R1 comes next, because it closes a silent crash in stable Rust. It needs no other row.
- R2 comes after R1.
- R3 comes after ADR 0055 R6 (D6 probe). The generic user-`Deref` autoderef refusal above (`D<T>` with no method `k`) is ADR 0055's METHOD class, and R3's steps are built on R6's.
- R4 can go any time after G0.
- Dispatch through a derived handle (`BlockRef<dyn Tr>`) needs ADR 0055 R4p as well. Those `rcv` cells are `infeasible()` until then, and they name R4p.

**ABI.**
- R1 changes the vtable slot signature of every dyn-callable method whose receiver is not `&` / `&mut`. stdlib has no trait method with such a receiver today (its 9 `self: Box<..>` / `Pin<..>` receivers are inherent methods of `Pin`, `[T]` and `str`, which D2 keeps valid), so `abi/logos.abi` is expected to regenerate identical. The row checks it, and bumps the minor version if the file changes beyond additions.
- R2 adds `Receiver` and `DispatchFromDyn`: additions only.

## Gate: the `rcv_*` family of `logos_28_probe_exhaustive`

The family lives in tests/probe_exhaustive, beside the existing families. It uses the same harness (`dyngen.py`), oracle and digit-path output. Program id: `rcv_<decl>_<wrap>_<site>_<shadow>_<ctx>`.

| axis | values |
|---|---|
| `wrap` (the declared receiver `R[Self]`) | `Box`, `Rc`, `Arc`, `Pin<&mut _>`, `Pin<Box<_>>`, `&Box`, `&Rc`, `Box<Box>`; `D` (user `Deref`); `R` (user `Receiver`, no `Deref`); `H` (`#[derive_coerce_pointee]` handle with `Receiver`); invalid: `Vec<Self>`, `D<i32>`, `*const Self`, a method type parameter |
| `decl` | `inh` (inherent), `trm` (trait method), `trd` (trait default body), `tsz` (trait method `where Self: Sized`) |
| `site` (the receiver expression) | `own` (`R[S]`), `ref` (`&R[S]`), `boxed` (`Box<R[S]>`), `plain` (`S`), `dyn` (`R[dyn Tr]`), `gen` (`T: Tr`, `R[T]`), `path` (`S::m(r)` / `Tr::m(r)`), `twice` (two calls) |
| `shadow` | `none`; a same-named method on the wrapper by value, by `&`, by `&mut`; a trait method on the wrapper |
| `ctx` | `conc`, `gfn` |

Expected verdicts come from rustc only: stdout plus exit code, or the refusal code. There are about 3,500 programs before `redundant()` / `infeasible()`. Smoke is all-pairs, and full is the product. The refuse tier has one template per rule: E0307, E0801, E0658 (pointers), E0053, E0034 (both shadowing forms), E0038 (no `DispatchFromDyn`), E0382, E0507, E0599 (a non-first receiver step, a receiver method on a plain value) and E0119 (`Receiver` beside `Deref`). A hand-written `inv_expect()` per refuse template is checked against rustc on every run. Valgrind runs on the `dyn` and `twice` cells, where a double drop or a lost drop through an owned receiver would show. The ledger drifts in three directions (NEW, CLOSED, CHANGED, ORPHAN). Merge tier: logos_28 ×3, as today.

Acceptance: the `rcv_*` ledger is empty; the merge tier is green.

## G0 record

**Generator** `rcvgen.py` in tests/probe_exhaustive (README §`rcv_*`), on dyngen.py's harness. The oracle is rustc 1.98.1 (48a229cea), `RUSTC_BOOTSTRAP=1`, with `#![feature(arbitrary_self_types, derive_coerce_pointee)]`. The `wrap` axis spells the table's `D`, `R` and `H` as user types `D` (`Deref`), `R` (`Receiver` only) and `Hd` (`#[derive(CoercePointee)]` + `Receiver`). The `shadow` axis puts the same-named method on the wrapper by value, `&`, `&mut`, and as a trait method on a user wrapper (`st`). Tiers: full 2853 (the product after `redundant()` / `infeasible()`), smoke 116 (all-pairs), refuse 14 (one template per rule; E0307 and E0034 have two). lt runs them as `logos_28_probe_exhaustive_rcv_{smoke,full,refuse}`. The ledger is `rcv_failures.ledger`, and the digests are `corpus.rcv_<tier>.sha256`.

**Measured on main e089e3c36** (`logosc 0.143.0-preview`):

| | count |
|---|---|
| full: AGREE / BOTH_REFUSE | 584 / 1397 |
| full: REFUSES / ADMITS / DIFFERS / ICE / CRASH | 662 / 79 / 78 / 33 / 20 |
| refuse: BOTH_REFUSE / ADMITS | 9 / 5 |
| ledger by row: R1 / R2 / R3 / R4 / ADR 0055 R4p | 33 / 159 / 467 / 74 / 144 = 877 |

- The R1 rows are every `dyn` cell of a by-value handle receiver (`Box`, `Rc`, `Arc`, `Pin<..>`, `Box<Box>`), plus `rcvneg_e0038_refbox`. These cells CRASH (12), ICE in BIR ("callee of method call not resolved", 8), or are ADMITTED where rustc says E0038 (13: `&Box<Self>` / `&Rc<Self>` / `Box<Box<Self>>` receivers, which do not implement `DispatchFromDyn`).
- The 144 R4p rows are the `Hd` cells: `#[derive(...)]` is not Logos syntax. The 144 `R` cells are R2 rows (`unknown trait 'Receiver'`).

**squeue rows** (rustc measured by a run; on main the crash row `dyn_box_self_receiver_call_crash_run` already exists, ADR 0056 R1):
- `generic_rc_self_receiver_refused` (tier 3): `self: Rc<Self>` through `T: Tr` is refused, "cannot move out of `_t3`". Closed by R4.
- `generic_ref_box_self_receiver_crash_run` (tier 1, run 139): `self: &Box<Self>` through `T: Tr` segfaults, because the TypeVar arm of the probe autoderefs past the `Box`. Found by G0 (`rcv_trm_rbox_gen_none_conc`). Closed by R3/R4.
- `invalid_self_type_admitted` (tier 2): `self: D<i32>` / `self: Vec<Self>` is admitted where rustc says E0307. Closed by R2.
- `pin_rc_self_field_read_refused` (tier 3): `self.n` through `Pin<Rc<S>>` is E0609. Closed by ADR 0055 R6.

squeue TOTAL 15 → 19.

**Budget.** Declared: generator ~400 py. Actual: rcvgen.py 371, run_gate.sh +9, lt registry +2.

## R1 record

**Landed**:
- **Dyn compatibility by the receiver (D4).** `dyn_incompatibility_` refuses (E0038) a method whose declared receiver is neither `Self` nor a type implementing `DispatchFromDyn` at `Self`. Concretely: `&Self` / `&mut Self` / raw pointers to `Self`; a struct whose lang `dispatch_from_dyn` impl forwards through its parameter (`Pin<P>` with `P: DispatchFromDyn`) or names `Self` there. stdlib: the lang trait `DispatchFromDyn<T: ?Sized>` (logos.lang.ops), with rustc's impls for `&T`, `&mut T`, `Box`, `Rc`, `rc::Weak`, `Arc`, `sync::Weak`, `NonNull` and `Pin<P>`. The raw-pointer impls are not written: a raw pointer is not parsed as a trait's generic argument, so `dispatch_from_dyn_` answers `*const Self` / `*mut Self` itself. `Box::pin` (rustc's alloc API) was added while closing a battery neighbour.
- **The vtable slot in its receiver's ABI.** Per slot, sema records whether the receiver is taken by value (`v`: a handle, `self: Box<Self>` …) or by reference (`r`: `&`, `&mut`, raw), in the trait decl's `VTABLE_SLOT_RECV` (LIR). `gen_dyn_dispatch` keeps passing the data pointer for `r`. For `v`, it spills the data pointer into a slot of the handle's own layout and passes that slot's address, as the concrete method takes its handle parameter. This is rustc's `DispatchFromDyn` lowering: the callee gets `R[S]`, the receiver with its metadata dropped. A handle not passed by pointer is reported, not guessed (`bug_null`). The check is keyed to the receiver's TYPE (HandleKind, the lang impls), never to the name `Box`, so `Box<T, A>` (ADR 0056) needs no change here.
- **Method probe.** At the step that is the handle over the object (`Rc<dyn Tr>`, `Pin<Box<dyn Tr>>`, and at `&Box<dyn Tr>` one step up), the object's method with a handle receiver is a by-value candidate, as rustc's object candidates. `try_method_on_dyn` passes the handle and moves it: a second use is E0382, and a receiver behind a reference is "cannot move out", where rustc says E0507. BIR's `resolve_dyn_decl_` reads the object through the same `dyn_object_in`, gated on a vtable index.
- **The bound arm** (the neighbour G0 found, closed in this row, because it is the same class: the receiver is matched by its declared type). The probe's TypeVar arm read a bound's receiver as by value, `&` or `&mut` only. So `self: &Box<Self>` through `r: &Box<T>` autoderef'd past the `Box` (segfault, `generic_ref_box_self_receiver_crash_run`), and `self: Rc<Self>` through `r: Rc<T>` autoref'd and moved out of the borrow (`generic_rc_self_receiver_refused`). A bound's method whose receiver is a type over `Self` now applies only at the step that is that type at `Self` = the parameter, by value or autoref'd. It is lowered as the path call `<T as Tr>::m(recv)`. At `Self = dyn Tr` (a `?Sized` parameter), mono calls the object's vtable slot (`vtable_slot_of_`, one helper for both of mono's arms).

**Receiver kinds measured against rustc** (battery of 38 programs, expectations written before the run; valgrind `--leak-check=full`, definite leaks are errors). These all agree, and each that runs is valgrind clean:
- `&self` / `&mut self` through `&dyn` / `&mut dyn` / `Box<dyn>`;
- `self: Box<Self>` / `Rc<Self>` / `Arc<Self>`, with refcounts before and after the call and `drop` order;
- `self: Pin<&mut Self>` and `self: Pin<Box<Self>>`;
- supertraits and default bodies;
- `where Self: Sized` methods excluded from the vtable;
- E0038 for `&Box<Self>` / `&Rc<Self>` / `Box<Box<Self>>`;
- E0382 and E0507 on a moved or borrowed handle.

Writ / Memoria handles are not dispatched through `dyn` today; that is the `Hd` cells, ADR 0055 R4p. Two programs do not agree; each is a squeue row: b22 `pin_rc_self_field_read_refused` (G0), and b28 `pin_box_unsize_coercion_refused` (new: `Pin<Box<S>>` does not coerce to `Pin<Box<dyn Tr>>`; ADR 0055 R4's `CoerceUnsized`).

**Through a bound** (17 more programs, against rustc, valgrind on each run): `&Box<Self>` / `Box<Self>` / `Rc<Self>` / `Arc<Self>` / `&Rc<Self>` / `Pin<Box<Self>>` receivers through `T: Tr`, owned and by reference, the latter at `T = dyn Tr` (`T: ?Sized`) and as a path call. Rc / Arc strong counts and drop order agree. E0382 on a second call; E0507 for `&Rc<T>` into `self: Rc<Self>`. All agree, all clean.

**rcv ledger** 877 → 736 → 640. The dyn arm closed 141 rows, and none was NEW or CHANGED:
- R1 33: every `dyn` cell of a handle receiver, and `rcvneg_e0038_refbox`;
- R3 106 and R4 2: the shadowed and `Box<Self>` cells that the handle candidate now picks as rustc.

Valgrind ran on every `dyn` / `twice` cell that agrees; no VALGRIND verdict.

**logos_32 ledger** 6655 → 6652: `dflt_sized_dispatch_conc` and `negok_dispatch` CRASH → AGREE, and `neg_dispatch` MASKED → BOTH_REFUSE (its twin now compiles).

Then the bound arm closed 96 more (R3 72, R4 24): every `gen` cell's CRASH, ICE or refusal. None was NEW. Now: R2 159, R3 289, R4 48, ADR 0055 R4p 144.

**squeue**: closed `dyn_box_self_receiver_call_crash_run`, `generic_ref_box_self_receiver_crash_run` and `generic_rc_self_receiver_refused` (each moved to pass/, exit 0, rustc's output); added `pin_box_unsize_coercion_refused`. TOTAL 19 → 17.

**ABI**: `abi/logos.abi` gains one line, `vtable logos.lang.ops.DispatchFromDyn slots=[]`. That is an addition only, so there is no bump (0.143.0). No stdlib trait has a by-value handle receiver, so no existing slot changed.

**Rebased** onto main 2cf445856 (ADR 0056 R2a, ABI 0.144.0). `abi/logos.abi` was regenerated; it still differs from main by the one `DispatchFromDyn` line, so there is no bump. The pins were recomputed from both parents:
- squeue TOTAL on main is 18. It becomes 22 at G0, stays 22 at the dyn arm, and is 20 after the bound arm;
- census REGISTRY 13756 / 9196 / 147;
- direct_door 5534 / 5229.

**What it subsumes (dyn churn: trend 0.98 over 12 weeks, 299 commits, symptomatic).** Before R1, `gen_dyn_dispatch` assumed one receiver ABI: the thin data pointer. The fixes in that family patched which pointer reached it:
- G168-A 318752a91 (for-each over `Vec<Box<dyn>>`);
- fb0fb661c (`HashMap<_, Box<dyn>>::get` dispatch SIGSEGV);
- ADR 0030 S8's `&mut` reborrow 30bba94a3 (now the `r` slots' branch).

Those stay correct, because each is an `r` slot. The `v` slots had no path, and the stable-Rust crash came from that. The crash is not patched at its sites: the slot's ABI is now part of the trait's declaration, and that decision covers the class. Any later receiver kind (`Receiver` types, R2) chooses `v` or `r` by its type at one place, `dyn_slot_owns_receiver_`.

**Census** base (e089e3c36) vs fix over 14908 files (tests, conuco, examples, bench, tools), each compiled by both:
- 2 imported pass fixtures newly refused with E0038: `dyn-trait-object-coercion-3794-b146` and `trait-object-mut-to-shared-b147`. Their import had rewritten the trait's `&self` as `self: &S`, which rustc refuses (E0307, R2's class). They now carry rustc's `&self` / `&mut self` again, and pass.
- `pin_box_unsize_coercion_refused` refuses at the coercion, not at `Box::pin`.
- 6 fail fixtures keep their error, under a different item label (`[impl Display for str]` becomes `[impl Display for u32]`).
- No other file differs.

**Budget.** Declared: compiler +180 −40, stdlib +40. Actual: compiler +259 −25 (the dyn arm +178 −8; the bound arm +81 −17, which takes the row over its budget but under 2×); stdlib +24 (DispatchFromDyn 11 lines, its 8 impls, `Box::pin` 5).

## Ledger movement outside the rows: trait-path `Self` inference

Not a row of this ADR. A sema change elsewhere moved the `rcv_*` ledger. `Tr::m(recv)` with `Self` unfixed by any expectation, argument or bound now gets an inference variable for `Self` (rustc's `<_ as Tr>::m`); the declared receiver's formal solves it (`self: Rc<Self>` at an `Rc<S>` gives `Self = S`).
- Closed: 202 `*_path_*` cells (`trm`, `trd`, `tsz`) now AGREE, R3 154 and R4 48.
- Added: 6 cells `rcv_{trm,trd,tsz}_vec_path_none_{conc,gfn}`, ADMITS R2. They are the E0307 `self: Vec<Self>` class that their `rcv_inh_vec_path_none_*` siblings were already admitting. The call now resolves, so the invalid declaration is no longer hidden behind a refused call. Squeue row `invalid_self_type_admitted`, closed by R2.
- Ledger by row now: R2 / R3 / ADR 0055 R4p = 165 / 135 / 144 = 444 (R1 0, R4 0). It was 159 / 289 / 48 / 144 = 640.

## R2 record

**Landed**:
- **D1 `Receiver`.** `#[lang = "receiver"] pub trait Receiver<Target: ?Sized> {}` in logos.lang.ops, with the blanket `impl<P: ?Sized + Deref<T>, T: ?Sized> Receiver<T> for P`, as on master. `Target` is a trait parameter, as `Deref`'s is. A user `impl Receiver for D<T> { type Target = T; }` beside `impl Deref for D<T>` is E0119 by the blanket.
- **D2 validity.** A declared `self: R` (inherent, trait declaration, trait impl, default body) is recorded at collection and checked once every impl is known. `check_receivers_` walks `R` by `deref_target_of_` (`&`, `&mut`, a fat borrow, Box, a `Deref` impl) and by a `Receiver` impl's `Target` until `R` is `Self`. Otherwise E0307. A method's own type parameter is E0801.
- **Not landed: E0658 for raw-pointer receivers (U1 reopened).** U1 assumed no program declares `self: *const Self`. The census says otherwise. stdlib declares them in the `#[tag_dispatch]` and DST protocols (`dst_len(self: *const Self)`, `Rc`'s `*mut Rc<T>` helpers). Outside stdlib there are 100 sites in 18+ files, among them deliberate pass tests (`s8_probe_raw_self_not_autoref`, `raw_ptr_user_is_null_wins`) and `examples/writ_container_showcase`. So the walk steps through a raw pointer, as `arbitrary_self_types_pointers` does. The 9 `ptr` cells stay R2 rows until User rules on U1 again.
- **Not landed: E0053.** `_self_shape_artefact` stays. The refuse tier's `rcvneg_e0053_mismatch` is already BOTH_REFUSE.

**Neighbours, closed in the row:**
- **A trait parameter spelled only in the impl's body.** `impl Deref for D<T> { type Target = T; }`, with no argument in the header, had no trait argument. The mapping ran only inside `if (header names some)`. So a generic user `Deref`'s Target was read off `deref`'s return type at the impl's own `T`, and a bound `S: Unit<bool>` held vacuously.
- **`(*r).f` lost an unsized tail's metadata.** The place `*r` of `r: &S<T>` in a generic body, at T = dyn Tr or [i64], read `size_of_val(&(*s).t)` as garbage, or crashed with SIGSEGV; this happens on main too. The autoderef step of a user `Deref` (`q.t` of `D<S<T>>`) built the same place. Both now read through the borrow, as `r.f` does.
- **The old "mismatched `self` parameter type" check** now owns only the region half. A different type (`self: &Pair<u8, i64>` in `impl Pair<i64, i64>`) is E0307, as rustc 1.98.1 says.
- **13 imported pass fixtures had rewritten rustc's receiver** in a trait declaration (`&self` as `self: &Foo`, `self` as `self: X`). rustc refuses that with E0307. They carry rustc's `&self` / `self` again.

**Ledgers:**
- **rcv: 444 → 271.**
  - 210 CLOSED: every user-`Receiver` cell, and the E0307 cells.
  - 35 NEW ADMITS R3: the shadowed cells, where rustc says E0034, were masked until the receiver resolved.
  - `need_row` now gives a `recv` cell to R3 / R4.
  - Now R2 9 (`ptr`, U1), R3 107, R4 11, R4p 144.
- **box (logos_31): 1667 → 371.**
  - 1296 METHOD rows CLOSED; none NEW.

**ABI:** one line added, `vtable logos.lang.ops.Receiver slots=[]`. Additions only, so no bump.

## Open questions (resolved as rustc)

- Q1. Stable receivers (`Box`, `Rc`, `Arc`, `Pin<P>`, their nestings) are parity, not part of the feature. They work without the feature in both compilers.
- Q2. A user `Deref` type is a valid receiver (via the blanket `Receiver`). Stable rustc refuses it (E0658), the feature admits it (as03), and DIVERGENCES A5 means no gate.
- Q3. `Receiver` and `Deref` cannot both be implemented for one type (E0119, the blanket).
- Q4. A receiver applies only at the first step. `BlockRef<Wrap<S>>` does not reach `self: Wrap<Self>` (E0599, as06), while `Box<BlockRef<S>>` reaches `self: BlockRef<Self>` by `Deref` (as20).
- Q5. Dyn compatibility needs `DispatchFromDyn` on the receiver (E0038, as07); `where Self: Sized` exempts the method (as07b).
- Q6. A by-value receiver moves the handle (E0382, as10); calling it through `&R` is E0507 (as19).
- Q7. Shadowing: E0034 when an outer by-value or `&` pick hides an inner candidate reached through a different step (as05, as05c). The inner by-value pick wins over an outer `&self` (as05b).

## Open questions put to User (resolved)

- U1. **Resolved (User), as recommended:** raw-pointer receivers are refused with rustc's E0658 text. **Raw-pointer receivers** (`self: *const Self`, the separate feature `arbitrary_self_types_pointers`) were not in the approved set. Recommendation: refuse them with rustc's E0658 text, and adopt them later only if Memoria needs a raw handle receiver.
- U2. **Resolved (User), as recommended:** Canon / Memoria handles get `Receiver` and the derive, no `Deref`. **Memoria handles: `Receiver` only, or `Deref`?** A `BlockRef<T>` that needs a store context to resolve cannot `Deref` soundly, and `Receiver` alone makes `self: BlockRef<Self>` legal without pretending to deref. Recommendation: Canon / Memoria handles implement `Receiver` (and `#[derive_coerce_pointee]` where they unsize), not `Deref`. This is a Canon design decision, so it is recorded here and not decided.

## Out of scope

- `arbitrary_self_types_pointers` (U1).
- `DispatchFromDyn` by a user impl (ADR 0055 D8: only the derive).
- Receivers in `async` positions (DIVERGENCES A4).
