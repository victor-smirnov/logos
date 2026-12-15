# ADR 0056. Allocators as Rust

Status: ACCEPTED (U1–U3 as recommended). PROPOSED. User decided the direction `Box<T: ?Sized, A: Allocator = Global>` as in rustc, `#[global_allocator]` + `GlobalAlloc` supported, the `allocator_api` surface brought in, landing with ADR 0055 R2b. This text is R0. Open questions resolve as rustc does, under the standing ruling of. The ABI may break (minor bump and `abi/logos.abi` regenerated in the implementing row's commit).

**Which rustc.** The local oracle is rustc 1.98.1 (48a229cea). There, `allocator_api` is unstable: `Box::new_in` is E0658 without the feature. On rustc master (1.102.0, read), the following are `#[stable(feature = "allocator_api", since = "1.100.0")]`:
- `Allocator` (declared `pub const unsafe trait Allocator`) with `allocate`, `allocate_zeroed`, `deallocate`, `grow`, `grow_zeroed` and `shrink`;
- `AllocError` and `impl Allocator for &A`;
- `Box`'s `A: Allocator = Global` parameter;
- `Box::new_in`, `from_raw_in`, `from_non_null_in`, `into_raw_with_allocator`, `into_non_null_with_allocator` and `allocator`.

The rest is `#[unstable(feature = "allocator_ext", issue = "163177", implied_by = "allocator_api")]`: `try_new_in`, `new_uninit_in`, `try_new_uninit_in`, `pin_in`, `StaticAllocator`, `AllocatorClone`, `GlobalAllocator` and `AllocatorNightly`. `Layout::for_value_raw` is stable since 1.99.0 (`layout_for_ptr`). Sources: `library/core/src/alloc/mod.rs`, `library/core/src/alloc/layout.rs` and `library/alloc/src/boxed.rs` on master.

This ADR is therefore a catch-up to **stable** Rust, and `allocator_ext` is a separate later row (R5). Under DIVERGENCES A5 (no stability tracking), the stable surface is available without a gate. `#![feature(allocator_api)]` is accepted and ignored, as every `#![feature]` is today. Semantics were checked by a RUN on 1.98.1 with `RUSTC_BOOTSTRAP=1`, where the nightly surface contains master's stable one. Where 1.98.1 and master differ, master decides, and §Open questions names each point.

This ADR extends ADR 0055 (D3: `Box<T>` is the lang struct for every `T`; D6: drop elaboration drops `*b`, then Box's `Drop` only frees) and ADR 0046 (compile cost ∝ use).

## Problem

**Box has one type argument, and the compiler is written for that.** A census by property over src/compiler and include/logos/compiler, on main 753cdc598 with probes excluded:
- 77 code lines test for a Box: `is_box(`, `"owned_box"`, `is_builtin_box_deref(` or `OwnBox`.
- 37 of them read Box's arity within the next three lines:
  - 26 are **arity gates**: `type_args().size() == 1` / `!= 1`, plus `TypeRef::handle_kind`'s `ta.size() != 1` on its Box/Rc/Arc arm.
  - 36 read `type_args()[0]` (or `.front()`).
  - 10 read `type_args().empty()`.

At arity 2 a `[0]` read stays right, because `T` is still first. An arity gate does not fail: it **silently answers no**, so the Box arm is skipped and the site falls to the generic path. Of these 26, 12 sit in sema_expr.cpp, 6 in mlir_gen_expr.cpp and 6 in borrow_bir.inc.

No site builds a Box from a literal one-element argument list. `make_synth_generic_struct("Box"…` has 0 hits, and every `make_generic_struct` over a Box copies the argument vector. So the builders do not depend on arity; the readers do.

The arity is also in the **names**. A type mangles with its argument count (`Box$Mb92…$G1$i64`). `abi/logos.abi` holds 67 `sym` records naming the stdlib Box, and 2 `type` records: Box itself, and `DevSpace`'s `Box<dyn BlockDevice>` field. `HandleKind::Form::OwnBox` (9 lines) is set only through the arity gate in `handle_kind`.

**There is no allocator interface.**
- `logos.lang.mem` exposes `alloc(size)` (malloc), `dealloc(ptr)` (free, lang item `dealloc`) and `realloc_buf(ptr, size)`. None of them takes an alignment, and `dealloc` takes no size.
- Callers in stdlib: `alloc(` 84 lines in 40 files, `dealloc(` 125 lines in 38 files, `realloc_buf(` 13 lines in 9 files.
- Alignment is malloc's (16 on x86_64), and nothing checks an over-aligned `T`.
- A ZST `Box` uses `align_of::<T>()` as its dangling pointer and frees nothing. That much is already rustc's.
- libc is called directly, bypassing any hook:
  - stdlib: `lang/mem`, `lang/fabric/string_store` and `lang/writ/allocator` (Writ's segments);
  - mlir_gen: `call_malloc` (one caller, `gen_field_write`'s enum heap slot) and `call_free` (one caller outside `free_box_block_`); `free_box_block_` has 9 callers, which ADR 0055 R2b mostly deletes.

`#[global_allocator]` is refused in `unknown_attribute_` on purpose: compiling without its effect would compile a different program. The refusal has the fixture `fail/attr_global_allocator_unsupported_fail` and the backlog row `global_allocator_hook_absent`. That row names the blocker: Rust's way needs a `Layout` at every dealloc.

**The name `Allocator` is taken.** `synth_owner_pkg_` (sema_impl.hpp) maps the synthesised struct name `Allocator` to `logos.lang.writ.allocator`. That is Writ's zone allocator, a **struct**, `Allocator { head, current, seg_size }`, used through `allocator_new` / `allocator_alloc(a, size, align)` / `allocator_owns` / `allocator_free`.
- Its users are 24 `.logos` files (89 code lines): 13 in lang/writ, 2 in mem/core/writ, `mem/wql/ir`, 7 tests and `tools/peg_gen_logos/schema_test/demo_ir`. 3 more files mention it only in comments.
- On the compiler side there are 2 sites: the table row, and `make_synth_struct("Allocator")` in sema_stmt.cpp's to_wany/from_wany lowering. Two comments in mlir_gen describe `#[zone_mut]` as `{data, zone=*mut Allocator}`.
- The deem branch (origin/deem, `/home/logos/devel/logos-wt/deem`) has the same 24 + 3 files and the same 2 sites.
- No stdlib file defines `Layout`, `AllocError`, `Global` or `GlobalAlloc`. The 13 `Layout` hits are comments.

**Struct default type parameters work today. The ZST argument does not.** Logos twins of rustc probes, on `logosc 0.142.0-preview+worktree-agent-a5f0d22903730d219-g1d866cc7` (clean):

| probe | rustc 1.98.1 | Logos |
|---|---|---|
| `struct W<T, A = G>`; `let w: W<i32>` (elision in type position) | runs | agrees |
| `impl<T> W<T> { fn new }` then `W::new(2)` (the default selects the impl) | runs | agrees |
| `W { t: 3, a: 7u8 }` (A inferred from the field) | runs | agrees |
| `fn take(w: W<i32>)` given `W { a: 1u8 }` | E0308 | refused (field `a`: expected G, got u8) |
| `impl<A> Get for W<i32, A>` used at `W<i32>` | runs | agrees |
| `struct W<T, U = T>` (a default naming an earlier parameter) | runs | agrees |
| `struct B<T: ?Sized, A = G>` at `B<[i64]>` (Box's shape) | runs | agrees |
| `W { t: 1, a: Default::default() }` with no annotation: a default does not drive inference | E0790 | refused (a different message) |
| `size_of::<W<i64>>()` with `A = G` a ZST | 8 | 8 |
| `size_of::<Option<P<'static, G>>>()`, `P { p: *const i64, g: &'a A }` | 16 | **24** |
| `fn take_g(_g: G, x: i64)` with a ZST `G`, emitted signature | `(i64 %x)`, even at -O0 | **`(ptr %0, i64 %1)`** |

The last two rows are neighbours this ADR needs.
- **The niche.** Logos never takes the niche of a reference field inside a struct (`Option<{i64, &i64}>`, `Option<{&i64, i64}>`, `Option<{*const, &G}>`: 24 bytes each, rustc 16). `Option<Box<T, &Bump>>` still keeps its niche, because `#[non_null]` is on Box's `ptr`. The general gap is a layout defect in its own right, rowed by G0.
- **The ZST argument.** It is passed as a pointer where rustc passes nothing (`PassMode::Ignore`). `Global` by value (`Box::new_in(x, Global)`, any non-inlined fn generic over `A`) would cost an argument. R3 closes it, and the gate asserts it.

## Decision

D1. **`logos.lang.alloc` is `core::alloc` + `alloc::alloc`.** It holds:
- `Layout` (`new`, `for_value`, `for_value_raw`, `from_size_align`, `from_size_align_unchecked`, `array`, `size`, `align`, `dangling_ptr`, `pad_to_align`, `extend`, `repeat`);
- `LayoutError` and `AllocError`;
- `unsafe trait Allocator` with rustc's stable methods and default bodies (`allocate_zeroed`, `grow`, `grow_zeroed` and `shrink` over `allocate` / `deallocate` / copy);
- `unsafe impl<A: Allocator + ?Sized> Allocator for &A`;
- `unsafe trait GlobalAlloc` (`alloc`, `dealloc`, with defaults for `alloc_zeroed` and `realloc`);
- `Global`, a unit struct implementing `Allocator` over the shims of D3;
- the free fns `alloc`, `alloc_zeroed`, `dealloc`, `realloc` (Layout-carrying, as `alloc::alloc`) and `handle_alloc_error`.

It lives in the lang tier because `Rc`/`Arc` live there, and the Rust paths `core::alloc`, `alloc::alloc` and `std::alloc` name it. `System` (`logos.std.alloc`, the std tier) implements `GlobalAlloc` and `Allocator` over `malloc` / `posix_memalign` / `free` / `realloc`: `malloc` when `align <= 16 && align <= size`, as rustc's `System`. `const unsafe trait` is plain `unsafe trait` (DIVERGENCES A2: no const fn).

D2. **The name `Allocator` is core's.** Writ's zone struct becomes `WritZone`, matching `WritStatic`, `WritArr` and `WritMap`. Its free fns keep their names. The `synth_owner_pkg_` row and the sema_stmt synth site rename with it. Canon's `BlockStore` is not an allocator (§Open questions U1).

D3. **One heap entry, and `#[global_allocator]` as rustc.** Every heap allocation goes through `Global`, which calls the four shims `__logos_alloc(size, align)`, `__logos_dealloc(ptr, size, align)`, `__logos_realloc(ptr, size, align, new_size)` and `__logos_alloc_zeroed(size, align)`. These are rustc's `__rust_alloc` family, declared with LLVM `allockind` / `allocalign` / `allocptr` as rustc declares them.
- With no `#[global_allocator]`, the shims are weak definitions in `liblogos-lang` that forward to `System`.
- `#[global_allocator] static G: T = …` requires `T: GlobalAlloc` (E0277). The module that defines it emits strong definitions forwarding to `G`'s methods (rustc's `__rg_*`).
- A second global allocator in one program is refused: "cannot define multiple global allocators". The module manifest records which module defines one, so the refusal also fires across archives.

The call sites follow: `lang.mem`'s `alloc` / `dealloc` / `realloc_buf` carry a `Layout` at all 222 call lines, and the direct libc users (string_store, Writ's segments) call `Global`. mlir_gen's `call_malloc` / `call_free` call the shims with size and align. A `dealloc` without a layout no longer exists.

D4. **`#[lang = "owned_box"] pub struct Box<T: ?Sized, A: Allocator = Global> { ptr: *const T, alloc: A }`**, with `#[non_null]` on `ptr`. This is rustc's `Box<T, A>(BoxRaw<T>, A)`. `Box<T>` **is** `Box<T, Global>`: one type, which prints as written (`Box<i64>`) and mangles with both arguments (rustc's v0 names `Global` too).
- Its layout is `ptr`'s plus `A`'s: `Box<T>` is exactly one pointer (thin or fat, by ADR 0055 D2), `Box<T, &Bump>` one more word, and `Option<Box<T, A>>` takes the niche of `ptr`.
- The compiler asks `is_box(t)` and reads `T` as `type_args()[0]` and `A` as `type_args()[1]`. The 26 arity gates go: a Box has exactly two arguments after `resolve_type` fills the default.
- A ZST argument is passed as nothing, rustc's `PassMode::Ignore`: no parameter, no load, no store.

D5. **Box's drop is written once, for every `A` (with ADR 0055 R2b).** Drop elaboration drops the place `*b` (`drop_in_place` by `pointee_meta`), then `Drop for Box<T, A>` runs:

```
let layout = Layout::for_value_raw(self.ptr);
if layout.size() != 0 { self.alloc.deallocate(NonNull(self.ptr as *mut u8), layout); }
```

then `A`'s own drop. Moving out of `*b` (`box_take`, sized `T`) deallocates with `b.alloc` and drops `A`. Order, as measured: content drop, then `deallocate`, then the allocator.

D6. **Box's impls take `A` as rustc's do.**
- **Generic over `A: Allocator`:** `Deref`, `DerefMut`, `Drop`, `Debug`, `Display`, `Pointer`, `PartialEq` / `Eq` / `PartialOrd` / `Ord` (both sides the same `A`), `Hash`, `Borrow`, `BorrowMut`, `AsRef`, `AsMut`, `Iterator` / `DoubleEndedIterator`, the `Fn*` family, `Unpin`, `CoerceUnsized<Box<U, A>> for Box<T, A>`, and `Send` / `Sync` when `T` and `A` are.
- **Needs `A: Allocator + Clone`:** `Clone`.
- **Global only:** `Default`, `From<T>`, `FromIterator`, `Box::new`, `Box::pin`, `DispatchFromDyn` (a `self: Box<Self, A>` method of a `dyn` trait is E0038 for any other `A`), `From<Box<str>> for Box<[u8]>`, and `From<E> for Box<dyn Error>`.
- **Stable surface:** `new_in`, `from_raw_in`, `from_non_null_in`, `into_raw_with_allocator`, `into_non_null_with_allocator`, `allocator`, and `leak` with `where A: 'a`.
- **`into_pin`:** `A: StaticAllocator` on master, so Global only until R5.

D7. **Cost ∝ use (ADR 0046): the default costs nothing, measured.** At `A = Global`:
- (a) every `size_of` / `align_of` / niche of `Box<T>` equals ADR 0055's for each pointee class: 8 thin, 16 fat, `Option` the same;
- (b) at -O2, a `Box::new(x)` of a sized `T` emits exactly one call, `__logos_alloc(size, align)` with constants;
- (c) no emitted `define` has a parameter for a ZST (`Global`, a ZST allocator, any unit struct);
- (d) over a fixed program set (the `logos_31` `conc` cells at A = default, about 1100 programs), the -O2 LLVM IR is identical before and after R3, compared function by function and instruction by instruction after name normalisation (`$G1$…` → `$G2$…$Global`);
- (e) a callgrind A/B of `logosc` on `logos_09_dep_scaling` and the `logos.mem` archive, in one build dir, stays within ±0.5%.

(a)–(c) are hard gate facts in `logos_32`. (d) and (e) are the record of R3.

The language does not change for a program rustc accepts, except that it now compiles where it was refused and prints rustc's output where it printed something else.

## Rows

Budgets count compiler sources and headers, comments included. Fixtures, generators, ledgers and `abi/logos.abi` are not counted, and stdlib is budgeted separately. A row that reaches 2× its budget stops and reports. Each row: neighbours close in the same commit, or become squeue rows with a named reason; the `logos_32` ledger falls monotonically.

| row | content | budget | gate | deletes |
|---|---|---|---|---|
| R0 | this text | — | L0, `/^logos_00_/` | — |
| G0 | generator `logos_32_alloc_exhaustive` + ledger, measured on main; squeue rows: struct reference-field niche (`Option<{i64, &T}>` 24, rustc 16), ZST argument passed as a pointer | generator ~700 py | logos_32 ×3 | — |
| R1 | D1 + D2: `logos.lang.alloc`, `logos.std.alloc::System`, Writ's `WritZone` | compiler +30 −10; stdlib +550 −90 | logos_32 LAYOUT/API cells, `writ_*` full | Writ's `Allocator` name, its `synth_owner_pkg_` row |
| R2a | D3, stdlib: `alloc` / `dealloc` / `realloc_buf` → Layout-carrying at the 222 call lines; string_store and Writ segments through `Global` | compiler +15 −5; stdlib ±700 | valgrind on the logos_31 DROP cells, logos_09, logos_10..25 | the sizeless `dealloc(ptr)` (lang item `dealloc` re-signed) |
| R2b | D3, mlir_gen: `call_malloc` / `call_free` → the shims with size and align | +60 −40 | valgrind DROP cells, logos_27/29 | direct `malloc` / `free` declarations in mlir_gen |
| R2c | D3: `#[global_allocator]`, the shims, the manifest record, one-per-program refusal | +160 −10; stdlib +60; rt +30 | logos_32 GA family, `fail/attr_global_allocator_*` re-expected | the `global_allocator` row of `unknown_attribute_`; backlog row `global_allocator_hook_absent` |
| R3 | D4 + D5, **landing with ADR 0055 R2b**: `Box<T, A>`, the arity gates, mangling, `handle_kind`, `box_new` / `box_take` / Drop over `A`, ZST arguments ignored | +300 −150 over R2b's own; stdlib ±80 | logos_31 ×3 unchanged, logos_32 ×3, D7 (a)–(e) | the 26 arity gates; `box_new` / `box_into_raw` / `box_leak` free fns (methods instead) |
| R4 | D6: the stable surface and the impls by `A` (`into_raw` / `leak` written once, ADR 0055 R7) | +80 −20; stdlib +250 | logos_32 TRAITS/API/COERCE, logos_27, logos_28 | — |
| R5 | `allocator_ext` (#163177): `try_new_in`, `new_uninit_in`, `try_new_uninit_in`, `pin_in`, `StaticAllocator`, `AllocatorClone`, `GlobalAllocator`; `into_pin` at `A: StaticAllocator` | +40; stdlib +200 | logos_32 EXT | — |

Total ≈ +685 / −235 compiler, stdlib ≈ +1,900 (±50%). Every row from R1 on breaks the ABI: R1 renames Writ's type, R2a re-signs `dealloc`, R2c adds the shims, and R3 renames every Box instance (69 records) and drops ZST parameters. Each bumps the minor version in its own commit. Order: G0, R1, R2a, R2b, R2c, then R3 at ADR 0055 R2b's commit series (0055 R3, `builtin_deref`, lands first: `*b` is a place for every `A`), then R4 with 0055 R7, then R5.

**Later rows, listed and not designed here.** Each is a separate ADR row with its own `logos_32` family, and each breaks the ABI:
- `Vec<T, A>` and its iterators, `VecDeque<T, A>`, `BinaryHeap<T, A>`, `LinkedList<T, A>`;
- `Rc<T, A>`, `Arc<T, A>` and `Weak<T, A>` (lang tier);
- `BTreeMap<K, V, A>` / `BTreeSet<T, A>`, `HashMap<K, V, S, A>` / `HashSet<T, S, A>`;
- `impl Allocator for &WritZone` (allocate = `allocator_alloc`; deallocate = a no-op, as bump arenas do);
- Memoria / Canon containers parameterised by an allocator;
- `String` is not generic over `A` in rustc (master), and is not a row.

## Gate: `logos_32_alloc_exhaustive`

A generator in the style of `logos_31` (tests/alloc_exhaustive). It imports `boxgen.py`'s pointee table and op templates, so the axes and their `redundant()` / `infeasible()` rules are shared, not copied. Program id: `<alloc>_<t>_<op>_<ctx>`.

| axis | values |
|---|---|
| alloc | `dflt` (`Box<T>`), `glob` (`Box<T, Global>` written), `bump` (`&Bump`, a stateful counting arena by reference), `own` (an owned stateful `Pool` by value, `Clone`), `zsta` (a user ZST allocator by value, not `Clone`), `ga` (`dflt` under a counting `#[global_allocator]`) |
| t (pointee) | boxgen's 12: `sized`, `zst`, `arr`, `slice`, `slicea`, `str`, `dyn`, `dynfn`, `sdyn`, `sslice`, `bbdyn`, `bbslice` |
| op | boxgen's 43 (a Box-building op uses `new_in` at a non-default `alloc`); and the allocator ops: `newin`, `rawrt` (`into_raw_with_allocator` → `from_raw_in`), `nnrt` (the `NonNull` pair), `getal` (`allocator()`), `leakal` (`leak`, `A: 'a`), `clonea` (`A: Clone` or not), `layout` (each `deallocate` prints `size align`: `for_value_raw` per class), `count` (allocations = deallocations at exit, per allocator), `zstnoalloc` (a ZST pointee calls neither), `coa` (`Box<T, A>` → `Box<dyn Tr, A>`, `Box<[T; N], A>` → `Box<[T], A>`), `dispatch` (`self: Box<Self, A>` through `dyn`), `send`, `dflta` (`Default` at non-Global), `eqmix` (`Box<T, A1> == Box<T, A2>`), `fail` (allocation failure: `handle_alloc_error`, abort, stderr text); R5 adds `trynew`, `uninit`, `pinin` |
| context | `conc`, `gfn` (`fn<T: ?Sized, A: Allocator>`), `gst` (`W<T: ?Sized, A: Allocator> { b: Box<T, A> }`) |

The oracle is rustc 1.98.1 with `RUSTC_BOOTSTRAP=1` and `#![feature(allocator_api)]`, which Logos accepts and ignores. The output compared is stdout plus the exit code; abort is 134 on both sides. A program that uses an item outside master's stable surface is `infeasible()` until R5, which names the item.

Hard facts are asserted before any verdict, and a failure is GATE BROKEN, not a ledger row:
- D7 (a): `size_of` / `Option` niche per pointee class at `dflt` = `glob` = ADR 0055's, and `bump` = that plus 8;
- D7 (b): the -O2 IR of the canary `Box::new(5i64)` has one call, to `__logos_alloc(8, 8)`;
- D7 (c): no `define` in the canary's IR has a ZST parameter;
- `inv_expect()`-style hand-written rustc codes for the refuse tier (`dispatch` E0038, `dflta` E0277, `eqmix` E0308, `clonea` at a non-Clone A E0308 when typed, `leakal` at a local allocator E0597, `send` at a `!Sync` allocator E0277, two `#[global_allocator]` statics, a static that is not `GlobalAlloc` E0277), checked against rustc on every run.

Tiers are smoke (all-pairs), full and refuse. The ledger drifts in three directions (NEW, CLOSED, CHANGED, ORPHAN), as logos_31's does. Each run checks valgrind on the `layout`, `count` and DROP cells. Merge tier: logos_32 ×3, with logos_27–31.

Acceptance: the `logos_32` ledger is empty at R4; D7 (d) and (e) are recorded at R3; the merge tier is green.

## G0 record

**Generator** `logos_32_alloc_exhaustive` (tests/alloc_exhaustive, README there). It imports boxgen's pointees, op templates and `redundant()` / `infeasible()`, and adds the allocator axis, 12 allocator ops, the D7 facts and a refuse tier. Program id `<alloc>_<t>_<op>_<ctx>`; boxgen's `wrap` axis is fixed at `bare`. `dflt` × a Box op is logos_31's cell, so `dflt` crosses only the allocator ops. `coa`, `dflta` and `leakal` are not separate ops: they are boxgen's `co*`, `default` and `leak` at a non-default alloc. Tiers: full 6711 programs (about 75 s at 24 jobs), smoke 635 (all-pairs), refuse 18 (9 templates + 9 legal twins). Oracle rustc 1.98.1 (48a229cea), `RUSTC_BOOTSTRAP=1`, `--edition 2024`.

Of the full 6711:
- rustc compiles 5552: 5543 exit 0, and the 9 `fail` cells that allocate abort (SIGABRT);
- rustc refuses 1159, all intended negatives: T without the trait; `Default` / `dispatch` at a non-Global A; a `!Send` allocator or pointee; `&Box<dyn Tr, A>` to `&dyn Tr`; `gmv` of an unsized U.

rustc refuses each refuse-tier template with the hand-written code, and runs each twin.

**Measured on main dbc5f92bf** (`logosc 0.142.0-preview+…-gd156224c`):

| | count |
|---|---|
| full: REFUSES | 5552 |
| full: MASKED (rustc refuses; Logos refuses, but the cell's row has not landed) | 1159 |
| refuse: MASKED (the twin does not compile) / REFUSES (the twins) | 9 / 9 |
| ledger by class: R3 / R4 / R2c / R1 | 3684 / 2629 / 325 / 73 (+ refuse R4 12, R2c 4, R3 2) = 6729 |

Logos compiles no program that names an allocator. The first refusals are:
- `struct 'Box': expected 1 type arg(s), got 2` (5057, at the `W` / `pass` items);
- `unknown trait 'GlobalAlloc'` (304);
- `unknown trait 'Allocator'` (191, the `dflt` cells, which use boxgen's own `W` / `pass`).

Behind them, R1 meets `NonNull<[u8]>`, since `NonNull`'s `T` is `Sized` today.

`#![feature(allocator_api)]` is accepted, but only **before** `package`; after it, it is a syntax error. Logos has no `use std::…` paths, so the Logos header imports by package, and R1 adds `use logos.lang.alloc;` to `LOGOS_HEADER`.

**Facts, and how they turn on.** Each fact names a row. A row lands when its probe (README §Hard facts) compiles and agrees with rustc; for the shim, when a lib archive defines `__logos_alloc`. Until then the fact is `PENDING`: it runs and prints today's value. From the landing on, the fact holds or the gate is BROKEN. No ledger or flag edit is involved: the commit that lands the row turns the fact on.

| fact | today | on from |
|---|---|---|
| D7 (a) at `dflt`: `Box<T>` and `Option<Box<T>>` 8 thin / 16 fat, 12 pointees | holds | now |
| D7 (a) at `glob` = `dflt`, `bump` = +8 | refused | R3 |
| D7 (b) one call in `mk()`'s -O2 IR | holds (`logos.lang.mem::alloc(i64 8)`) | now |
| D7 (b) the call is `__logos_alloc(i64 8, i64 8)` | pending | the shim (R2a–R2c), or R3 |
| D7 (c) no ZST parameter (`G`, `Global`, `Zs`) | refused; `G` alone emits `(ptr %0, i64 %1)` | R3 |

**What each row flips.** The ledger falls monotonically; a closing row is CLOSED drift until its row is deleted.
- **R1:** adds `use logos.lang.alloc;` to `LOGOS_HEADER` and re-digests, which turns the probe on. The 73 R1 rows close: `layout`, `dispatch` and `send` at `dflt`, which use boxgen's own `W` / `pass` and need no `Box<T, A>`.
- **R2c:** the 325 `ga` cells, and `gatwo` / `ganot` (MASKED → BOTH_REFUSE).
- **R3:** turns on D7 (a)-glob, D7 (b)-shim and D7 (c), and closes the 3684 R3 rows: every `Box<T, A>` cell of a place, move, drop, size, `newin`, `count`, `zstnoalloc` or `fail` op.
- **R4:** the 2629 R4 rows (traits, coercion, methods, `rawrt` / `nnrt` / `getal`, `clonea`, `eqmix`, `send`, `dispatch`); every MASKED product cell becomes BOTH_REFUSE once its row has landed.

The ledger is empty at R4.

**squeue rows** (re-measured on dbc5f92bf, rustc by a run):
- `struct_ref_field_niche_unused_run` (tier 1, `run 7`): `Option<{i64, &i64}>`, `Option<{&i64, i64}>` and `Option<{*const i64, &G}>` are 24 bytes; rustc gives 16.
- `zst_argument_passed_as_ptr_ir` (tier 4): `take_g(ptr %0, i64 %1)` at -O0 and -O2; rustc emits `(i64 %x)`. Its observation is a new squeue kind, `ir <ERE>`: the row stays open while a line of the pre-optimization IR matches. When it closes, D7 (c) keeps the fact.

squeue TOTAL 12 → 14.

**Budget.** Declared: generator ~700 py. Actual:
- allocgen.py 633, run_gate.sh 26;
- lt registry +21, squeue gate `ir` kind +7;
- compiler 0.

## R1 record

**Landed** (ABI 0.143.0):
- `logos.lang.alloc` (stdlib/lang/alloc): `Layout` (`new`, `for_value`, `for_value_raw`, `from_size_align`, `from_size_align_unchecked`, `array`, `size`, `align`, `dangling_ptr`, `pad_to_align`, `extend`, `repeat` with rustc 1.98.1's unpadded last element), `LayoutError`, `AllocError`, `unsafe trait Allocator` with rustc's default bodies, `impl Allocator for &A`, `unsafe trait GlobalAlloc` with the `alloc_zeroed` / `realloc` defaults, `Global`, the free fns `alloc` / `alloc_zeroed` / `dealloc` / `realloc`, `handle_alloc_error` (stderr `memory allocation of N bytes failed`, `abort`, 134).
- `logos.std.alloc::System`: `GlobalAlloc` over `malloc` / `calloc` when `align <= 16 && align <= size`, `posix_memalign` otherwise, `realloc` or allocate-copy-free; `Allocator` over the same (a zero size is the dangling pointer).
- `NonNull<T: ?Sized>` as rustc: `new`, `new_unchecked`, `from_ref`, `from_mut`, `as_ptr`, `as_ref`, `as_mut`, `cast` at `?Sized`; `dangling`, `add`, `sub`, `offset` at `Sized`; `NonNull<[T]>::slice_from_raw_parts` / `len` / `is_empty`. `Option<NonNull<[u8]>>` is 16, as rustc.
- D2: Writ's zone struct is `WritZone` (24 `.logos` files, the `synth_owner_pkg_` row, the sema_stmt synth site, two mlir_gen comments, three spec pages). Its free fns keep their names.
- Grammar: inner attributes are accepted after `package` and before the first `use`, as rustc takes a crate's `#![..]` before its first item. Before `package` they already were.
- The generator's Logos header imports `logos.lang.alloc` and `logos.std.alloc`, and the three corpora are re-digested.

Not landed in R1: `Debug` / `Display` of `Layout`, `LayoutError` and `AllocError` (std.fmt is a higher tier; rustc derives `Debug`). `impl Error for AllocError` is not landed either. Each lands with the first program that formats one of them.

**What R2a must change.** Today `Global` and the four free fns go through `logos.lang.mem`:
- `alloc(layout)` calls `mem::alloc(size)` (malloc);
- `alloc_zeroed(layout)` calls `mem::alloc(size)` and then memset;
- `dealloc(ptr, layout)` calls `mem::dealloc(ptr)` (free);
- `realloc(ptr, layout, n)` calls `mem::realloc_buf(ptr, n)`.

The layout's **alignment is dropped**. `Global.allocate` of a layout with `align > 16` returns malloc's 16-aligned block, so it does not fit the layout. `System` is right; `Global` is not. R2a points the four free fns at the shims `__logos_alloc(size, align)` / `__logos_dealloc(ptr, size, align)` / `__logos_realloc(ptr, size, align, new_size)` / `__logos_alloc_zeroed(size, align)`. Until R2c, these are weak definitions forwarding to `System`'s `GlobalAlloc` methods (logos.std.alloc). `Global`'s `Allocator` impl is unchanged: it calls the free fns. The shims' bodies are `System`'s, so R2a moves no allocation logic. It moves only the call target.

**Found.**
- A trait's default method body is checked against the **implementing** package's privacy. A default body of `Allocator::grow` that read `old_layout.size` (a private field of `logos.lang.alloc`) was refused in a user's `impl Allocator`: "'size' is private to package 'logos.lang.alloc'". rustc checks a default body once, in the trait's module. The stdlib bodies now call `size()`. No row: the defect needs a trait in another package with a default body, and the soundness queue's single-file reader has no second package. Recorded here for the visibility owner (ADR 0054). Fixed (ADR 0054 §Follow-ups, class XDEF): a default body, and an associated const's value, is judged in its own package and module. The stdlib keeps `size()`: rustc's own `Allocator::grow` default calls `old_layout.size()` (core's `Layout` fields are private to `core::alloc::layout`), so the method form is the original text, not a workaround.
- `self: Box<Self>` called through `Box<dyn Dsp>` segfaults; on main as well. squeue `dyn_box_self_receiver_call_crash_run` (tier 1, run 139). logos_32 `dflt_sized_dispatch_conc` and `negok_dispatch` are `CRASH WRONG` rows until it closes.

**logos_32 ledger** 6729 → 6655: 72 R1 rows closed (`layout` / `send` at `dflt`: AGREE, or BOTH_REFUSE for a `!Send` pointee) and 2 R4 refuse rows closed (`neg_dflta`, `negok_dflta`: the twin `Box<i64>: Default` was refused only for the header). 2 rows changed REFUSES → CRASH (WRONG). By class: R3 3686, R4 2638, R2c 329, WRONG 2, R1 0.

squeue TOTAL 14 → 15.

**Census** base vs fix over 13556 files (tests pass / fail / spec / imported, conuco, examples, bench, tools): the only differences are the 7 renamed Writ fixtures and the 4 new ones, which compile only on fix.

**Budget.** Declared: compiler +30 −10, stdlib +550 −90. Actual:
- compiler +10 −8: the 5 renamed lines in src/compiler and the grammar's 5;
- stdlib +510 −117: lang.alloc 287, std.alloc 89, ptr +31 −14, and the rename ±103.

## R2a record

**Landed** (ABI 0.144.0):
- **The shims land in R2a**, not R2c: `__logos_alloc(size, align)`, `__logos_alloc_zeroed(size, align)`, `__logos_dealloc(ptr, size, align)` and `__logos_realloc(ptr, size, align, new_size)` are `#[no_mangle]` weak definitions in `logos.lang.mem`. R2a needs a call target that carries the alignment, and R2c only adds the strong definitions a `#[global_allocator]` emits. Their bodies are `System`'s (`malloc` / `calloc` / `realloc` when `align <= 16 && align <= size`, `posix_memalign` otherwise), copied rather than forwarded: `logos.lang` cannot import `logos.std`. The LLVM `allockind` / `allocalign` / `allocptr` attributes of D3 are not emitted yet; they belong with R2b, where mlir_gen calls the shims.
- `#[linkage = "weak"]` is rustc's attribute (`FnHint::HintWeak`, LLVM `weak` linkage), nightly-only in rustc (feature `linkage`). It is admitted only by package provenance, in `logos.lang.*` and `logos.std.*`. A user package is refused with rustc 1.98.1's E0658 text: "the `linkage` attribute is experimental and not portable across platforms" (`fail/attr_linkage_user_package_fail`; its twin `pass/attr_linkage_stdlib_shims_admit` reaches the stdlib's weak shims through `logos.lang.alloc`). In the stdlib, any value other than `"weak"` is refused: "`#[linkage]` is supported only as `#[linkage = \"weak\"]`".
- `logos.lang.alloc`'s free fns `alloc` / `alloc_zeroed` / `dealloc` / `realloc` call the shims with the layout's size and alignment, and are `#[inline]` (with `Layout::new` / `from_size_align_unchecked` / `size` / `align`), so `mk()`'s -O2 IR calls `__logos_alloc(i64 8, i64 8)` once: D7 (b)-shim holds. `dealloc` is null-tolerant and carries `#[lang = "dealloc"]`. No compiler code reads that lang item, so the re-signature forced no compiler change.
- **`logos.lang.mem`'s `alloc(size)`, `dealloc(ptr)` and `realloc_buf(ptr, size)` are deleted**, not re-signed in place as D3 reads. Re-signed, `mem::alloc(layout)` and `alloc::alloc(layout)` have one signature, and a file importing both packages (most of the stdlib) gets "ambiguous call to 'alloc'". Every caller now calls `logos.lang.alloc`'s Rust fns, `unsafe` as in rustc.
- Call lines converted, by property (every call of the three fns outside comments and strings, by a scan of the tree; the sizes at the free were then checked at run time, below): stdlib 225, conuco 472, tests 192, tools 13, bench 2. string_store and Writ's segments (`segment_layout(cap)`) call the same fns that `Global` calls, so they reach the shims.
- The layout at a free is the layout allocated: typed blocks use `Layout::new::<T>()` or `n * size_of::<T>()` at `align_of::<T>()`; Box's and Rc's / Arc's drops use `Layout::for_value` / `for_value_raw` before `drop_in_place`; Memoria's packed blocks use `pkd_block_layout(block_size)` (align 16) and `pkd_block_layout_at(mem)`, which reads the block size off the `PkdAlloc` header; byte buffers use align 1, serialized streams align 8. Containers that freed by pointer alone keep their capacity: `VecIntoIter` (its unused `len` field becomes `cap`), `BTreeMapIntoIter` (a `cap` field), Vec's `push` (the old layout before growing).

**Found.**
- `String::into_bytes` handed `Vec::from_raw_parts` the capacity `cap`, but String's block is `cap + 1` bytes (the terminator). The size passed at the free was one byte short. Fixed: `cap + 1`.
- The proof is a checking allocator: strong `__logos_*` definitions that record every block's (size, align) and abort when a free or realloc names another, or when a block is misaligned, linked into every test link through a `cc` wrapper on PATH. Over the r2a task's 268 tests and logos_31 / logos_32 full it found one wrong layout, in a fixture: `box_dst_owning` allocated at align 8 what `Box<Buf>` frees at align 4. None in stdlib, conuco or tools. A converted line that named another function's size variable (`memoria_store_file_device`) was refused at compile time and fixed by hand; every other free names a layout built in its own function or read from the owner's capacity.
- `Layout::for_value::<dyn Tr>(r)` and `Layout::for_value_raw::<dyn Tr>(p)` are refused: the written type argument `dyn Tr` is taken as `&dyn Tr`. `Layout::for_value_raw(p)` at `*const dyn Tr` cannot infer `T`. squeue `layout_of_dyn_type_argument_refused` (tier 3), reason 1: ADR 0055 R5b. CLOSED by ADR 0055 R5c (`dyn Tr` is its own pointee): pass/layout_of_dyn_type_argument.
- In an impl over a const parameter, `sz(&*self.p)` with `p: *mut dyn Tr<C>` is a BIR ICE; main fails the same way. squeue `const_generic_dyn_raw_deref_arg_ice` (tier 3), reason 3. `zz_btree_dyn_probe` reads its block's layout off the node header instead.

squeue TOTAL 16 → 18 (16 after XDEF's array_len_imported_const_ice).

**Gates.** valgrind and the checking allocator on logos_31's 264 DROP cells (full tier): 263 AGREE, valgrind 0 errors, no mismatch; 1 REFUSES is the ledgered `bbdyn_reasg_conc_vec`. logos_32: the gate's own valgrind on the layout / count / DROP cells is clean; the ledger is unchanged (no R2a row: R2a's ledger rows are 0); D7 (b)-shim turns on and holds. An `align > 16` fixture (`pass/alloc_global_overaligned`, stdout rustc's): base printed `16`, `16 0`, `112 8`, `1008`.

**Census** base vs fix over 15170 files (tests pass / fail / spec / imported / soundness, stdlib, conuco, examples, bench, tools): no verdict changed. The differences are the 3 new files and line numbers shifted by an added `use`.

**Budget.** Declared: compiler +15 −5, stdlib ±700. Actual:
- compiler +17 −2: `HintWeak`, the `linkage` attribute in `attr_builtin_targets` and `fn_hint_of_` with its provenance gate, mlir_gen's `weak` linkage;
- stdlib +375 −265: the shims +45, the call lines and their `use` / `unsafe`.

Not budgeted (fixtures and users): conuco ±472, tests +256 −194, tools and bench ±20.

## R2b record

**Landed** (no ABI change: `abi/logos.abi` regenerates identical):
- **The sites, by property** (every LLVM declaration or call in src/compiler that reaches libc's allocator): mlir_gen's `malloc` / `free` declarations (`ensure_malloc_free`, declared in every module at pass 0), `call_malloc`'s one caller and `call_free`'s two (inside `free_box_block_`, and `gen_drop_owning_dst`'s block free). No other: no `realloc` / `calloc` / `posix_memalign` is emitted, sema synthesizes no source that calls them, and the JIT binds none. main.cpp's `std::malloc` / `std::free` are the host's metaprog buffers, allocated and freed by the host (`logos_qib_free_*`), never by the program; stdlib/rt's `env.c` keeps `argv` for the process. Neither reaches an allocation the program frees.
- **Every free carries its layout.** `free_box_block_(ptr, pointee, meta)` calls `__logos_dealloc(ptr, size, align)`: a sized pointee's `layout_of`; an unsized one's `size_and_align_of_dst` under its metadata (`size_align_of_val_`, the body of the `size_of_val` / `align_of_val` intrinsic, now shared): a `dyn`'s vtable slots, a slice's length times its element, a custom DST's prefix and tail rounded to the whole's alignment. A zero size frees nothing (ADR 0053 R5b). Its eight call sites: `Box<dyn Tr>` drop and `dyn FnOnce` call-once (vtable), the owning slice (twice) and the custom DST (`S<[T]>`, `S<dyn Tr>`, nested; before, a DST with a sized prefix freed without a size), a `Box` whose content moved out, and `Box<F>` / `Box<fn>` call-once. Rc / Arc and the `Drop for Box` path are the stdlib's (R2a).
- **Declared as rustc declares `__rust_alloc`**: `allockind` (`alloc,uninitialized,aligned` / `alloc,zeroed,aligned` / `realloc,aligned` / `free`), `allocsize`, `"alloc-family"="__logos_alloc"`, `nounwind`, `noalias` on the result, `allocalign` / `allocptr` on the arguments, on every declaration of the four shims (a binary module's, an extern's, or mlir_gen's own `__logos_dealloc`), never on lang.mem's definitions.
- `call_malloc`'s caller, `gen_field_write`'s heap promotion of a tagged enum written into a pointer-typed field (B106), is dead since tagged enum fields are embedded inline; it now reports instead of allocating (mlir_gen_exit_code pin `mlir_gen_stmt.cpp` 15 → 16, and `mlir_gen_fn.cpp` 0 → 1 for an unsized pointee with no layout). The census found no program that reaches either.

**The canary.** `tests/logos/ir/heap_shim_elision` (FileCheck, -O2): `loc(x) = { let b = Box::new(x); *b + 1 }` and its `Box<[i64]>` twin call no shim at all (base: `__logos_alloc(8, 8)` then `__logos_dealloc`), and `mk()` keeps one `__logos_alloc(i64 8, i64 8)`, so D7 (b) still holds.

**Gates.**
- valgrind and the checking allocator (R2a's strong `__logos_*`, every free's (size, align) against its allocation's) on logos_31's 264 DROP cells: 263 AGREE, valgrind 0 errors, no mismatch; 1 REFUSES is the ledgered `bbdyn_reasg_conc_vec`. logos_27 full: 2315 AGREE; logos_29 full: 3982 AGREE; valgrind 0 errors and no mismatch on each.
- The checking allocator over the r2b task's L0 (129) and logos_31 / logos_32 full: green, but for `a53_r8_no_mangle_malloc_interpose`, which counts `malloc` calls the checker's shims do not make (green without it). logos_32: D7 (a)-dflt, (b)-one-call and (b)-shim hold; (a)-glob-bump and (c) stay PENDING for R3; the ledger is unchanged.
- callgrind A/B in one build dir, `logosc -O2 -c` Ir: `tests/scale/vp` 1,913,748,172 → 1,914,881,615 (+0.06%), `a53_r6b_precise_capture_sizes` 2,597,597,375 → 2,600,167,826 (+0.10%), `fat_elem_in_aggregates` 6,547,959,912 → 6,414,127,224 (−2.0%, spread over LLVM's backend: less code), `memoria_row_index` 130,568,055,315 → 130,526,731,694 (−0.03%). Run time of a Box-heavy loop (2M × `Box<dyn Sh>`, `Box<[i64]>`, `Box<dyn Fn>` returned from `#[inline(never)]` makers and dropped): 1,148,193,624 → 1,148,193,629 Ir, same stdout.

**Census** base vs fix (`--emit-mlir`: exit code and first error line) over 15174 files (tests, stdlib, conuco, examples, bench, tools): no difference.

**Budget.** Declared: +60 −40. Actual: compiler +102 −135 (code without comments +88 −117), of which 36 lines moved from the `size_of_val` intrinsic into `size_align_of_val_`. The IR snapshot, the exit-code pin and the registry pins are not budgeted.

squeue TOTAL 23 → 23 (on 4ddd5828b).

## R2c record

**Landed** (no ABI change: `abi/logos.abi` regenerates identical; the `__rg_*` helpers are generic, and the spec lists no generic fn):
- **The expansion is rustc's, as a builtin macro.** `module_loader` expands `#[global_allocator] static G: T = …;` where it parses the file: the module gets strong `#[no_mangle]` definitions of `__logos_alloc`, `__logos_dealloc`, `__logos_alloc_zeroed` and `__logos_realloc`, each calling `logos.lang.alloc::__rg_alloc` / `__rg_dealloc` / `__rg_alloc_zeroed` / `__rg_realloc` on `&G` (rustc's `__rg_*`). Those are `#[inline]` generic fns over `G: GlobalAlloc` that build the `Layout` and call G's method, so GlobalAlloc's `alloc_zeroed` / `realloc` defaults hold. The text is appended past the file's last line, so the file's own spans do not move. The same module is in a `--emit-module` archive, and its `.wr0` holds the expanded AST.
- **A weak definition yields to a strong one of its bare symbol**, as at link. sema (`collect_fn`): a strong `#[no_mangle]` definition replaces a weak one of the same symbol instead of "duplicate function". If the program's own source defines a bare symbol that a linked archive's index lists (the archive's entry may not be collected in that sema pass), the definition carries the new hint `HintOverWeak`. mono keeps it as a root, and its index entry replaces the archive's stub; mlir_gen emits its body. Before this, a user `#[no_mangle] fn` whose name a stdlib archive defined (`__logos_alloc`, `logos_fiber_done`) was compiled to a declaration only, with no diagnostic. That was the comment's own stated intent ("the user's `.o` definition wins") broken for bare names.
- **rustc's refusals and texts** (each probed on rustc 1.98.1):
  - "allocators must be statics": on a fn, a const, a struct, an extern static;
  - "malformed `global_allocator` attribute input": `#[global_allocator = "x"]` / `(x)`;
  - "cannot define multiple global allocators": a second in the program;
  - E0277 "the trait bound `T: GlobalAlloc` is not satisfied": a static whose type is not GlobalAlloc (`&C` too). This is a concrete-where obligation on the static (`check_concrete_where_`).
  - `static mut` and a generic `T` are accepted, as rustc accepts them.
- **The crate graph.** An archive whose sources define one carries `@global_allocator` in its `.pkgi`. A compile (program or `--emit-module`) over the archives it loaded refuses a second with rustc's text:
  - "the `#[global_allocator]` in galloc-a conflicts with global allocator in: galloc-b" (two dependencies);
  - "the `#[global_allocator]` in this crate conflicts with global allocator in: galloc-a" (a dependency and the program's own).
  rustc's texts were measured with two rlibs and `--extern`. A program that uses galloc-a allocates through galloc-a's allocator (its Box is counted). Gate `logos_09_global_allocator_graph` (tests/logos/galloc).
- `unknown_attribute_` no longer lists `global_allocator`. Backlog row `global_allocator_hook_absent` is closed. `fail/attr_global_allocator_unsupported_fail` is renamed `attr_global_allocator_not_globalalloc_fail` (E0277), with new `_two_`, `_on_fn_`, `_on_const_`, `_malformed_` and `_block_local_fn_` fixtures. `pass/alloc_global_allocator_counting` (rustc's stdout) shows: a Box counted once and freed once, `Box<()>` not counted, and the free fns `alloc_zeroed` / `realloc` / `dealloc` counted 2 / 2 through GlobalAlloc's defaults.

**Block-local** (a second commit, before the merge tier): rustc accepts `#[global_allocator] static` in a fn body, of a block-local type too. module_loader inserts the shims into that block right after the static's `;`, on its line, so no line moves. They are plain `fn`s, since the grammar has no block-local `unsafe fn` yet. Their bare symbols needed a neighbour fix: a block-local `#[no_mangle] fn` kept its hoisted `outer$name` symbol, and now gets the bare one, as in Rust (and as at module level). sema checks a block-local item's `#[global_allocator]` as a module item's. `fail/attr_global_allocator_block_local_fail` becomes `pass/alloc_global_allocator_block_local` (rustc's stdout `5 3 2`). New `fail/attr_global_allocator_block_local_fn_fail` covers the attribute on a block-local fn ("allocators must be statics"). A module-level and a block-local allocator together are refused "cannot define multiple global allocators" (rustc's text).

**cfg, and what the parse-time expansion cannot see** (a third commit):
- `#[cfg(p)]` on the static, and `#[cfg_attr(p, global_allocator)]`, guard its shims with `#[cfg(all(p, ..))]`, so sema's cfg evaluation decides the shims as it decides the static. Every `#[global_allocator]` static of a file is expanded, one shim set per distinct guard. Two live ones are refused "cannot define multiple global allocators" with no follow-on "duplicate function". `pass/alloc_global_allocator_cfg` has a cfg'd-out static and a cfg_attr-activated one; its stdout is rustc's `5 3 2`. Before this commit, `#[cfg_attr(all(), global_allocator)]` compiled and ran **without its effect** (0 allocations counted).
- **Backstop.** module_loader records each static it expanded (name and line). sema refuses any `#[global_allocator]` static it would accept that module_loader did not expand: "`#[global_allocator]` on a static produced by an expansion is not supported yet". So no path that bypasses the expansion compiles the attribute silently. The parse-time scan skips quote templates (their items are an expansion's), and it walks only a file whose text spells `global_allocator`; that check is now only a cost filter. The path that cannot spell the attribute in the file being parsed, a `metacall` of a `quote_item!` that emits the static, is refused loudly. rustc accepts a proc macro's `#[global_allocator]`, so this is squeue row `global_allocator_from_expansion_refused`; its program asserts the refusal until the row closes.
- An `allocators must be statics` on a fn reported a stale line; it now names the attribute's line.
- squeue rows (their own commit): `block_local_unsafe_fn_refused` (the grammar's `nested_fn_stmt` takes no `unsafe`; rustc accepts an `unsafe fn` in a fn body) and `global_allocator_from_expansion_refused` (above). squeue TOTAL 21 → 23 (on 02f5caaad).

**Found.**
- The refuse tier's `negok_gatwo` printed `live()` at the start of main. That value counts rustc's own 2 pre-main allocations (Logos: 0), so the twin could not agree on any compiler. Its template and twin now allocate a Box and print `live() > 0`, as `ganot`'s do, and the refuse corpus is re-digested.
- The 36 `ga_*_leak_*` cells fail on `Box::leak`, which is refused at `dflt` too (logos_31's MOVE rows). They are R4's surface (D6), and `need_row` now classes them R4.

**logos_32 ledger** 6655 → 6362: 293 rows closed. Of them, 289 are `ga` cells (AGREE), and 4 are refuse-tier rows (`neg_ganot` / `neg_gatwo` MASKED → BOTH_REFUSE, their twins AGREE). 36 rows moved R2c → R4. By class: R3 3684, R4 2665; refuse R4 8, R3 2; R2c 0.

**Gates.**
- valgrind and the checking allocator on logos_31's 264 DROP cells (full tier): 263 AGREE, valgrind 0 errors, no mismatch; 1 REFUSES is the ledgered `bbdyn_reasg_conc_vec`.
- logos_32: full / smoke / refuse green against the edited ledger. The R2c probe lands. D7 (a)-dflt, (b)-one-call and (b)-shim hold; (a)-glob-bump and (c) stay PENDING for R3.
- Commit tier: L0 16, `--plus 10` 1373 (1 disabled), `/^logos_00_/` 66, all green. The first `--plus 10` had 20 reds; all were archives under build/tests stale after a `--target logosc` build ("built against another version of `logos-std`"). All 20 pass after the full build.
- No callgrind A/B: codegen is unchanged, and the sema / mono additions are a hint-bit test per fn plus one symbol-index lookup per `#[no_mangle]` definition.
- Merge tier on 02f5caaad (rebased, logosc gde7f11cb):
  - L0 123, `--plus 10` 1368, `/^logos_00_/` 66, `_fail_` 4279, census / population_pin / corpus_registration 5551;
  - `logos_01..08` + dl / jit / lint / peg / writ: 12896 passed, 4 disabled;
  - logos_09 5689, logos_10..25 634, logos_26 full + smoke 2;
  - logos_27..33 ×3: 23, 22 + 1 timeout, 23.
- The one red: `logos_31_box_exhaustive_full` timed out at 1200 s in the second pass. That whole pass took 2621 s against 1818 s / 1843 s, at a machine load of ~35. The test passed in the other two passes (579 s, 751 s) and alone (758 s). Compile wall time over 60 of its programs is unchanged base vs fix (8.5 / 8.2 s, then 8.2 / 8.2 s).

**Census** base vs fix (`--emit-mlir`: exit code and first error line) over 15193 files (tests, stdlib, conuco, examples, bench, tools): the only differences are the 9 new or renamed files (the fixtures and tests/logos/galloc).

**Budget.** Declared: compiler +160 −10, stdlib +60, rt +30. Actual:
- compiler +161 −17: module_loader's expansion and `.pkgi` check +80, sema +60, mono / mlir_gen / lir_schema +12, emit_module / main +9;
- stdlib +26 −1: the `__rg_*` helpers;
- rt 0.
- the block-local commit: compiler +58 −25 (the scanner becomes a walk over bodies, skipped when the source does not spell `global_allocator`; block-local `#[no_mangle]`). The cfg / backstop commit: compiler +64 −14. R2c in all: compiler +283 −56; the declared +160 −10 is exceeded 1.8×, within the 2× stop.
- Commit tier after the block-local commit: L0 63, `--plus 10` 1369, `/^logos_00_/` 66, all green.

squeue TOTAL 21 → 23 on 02f5caaad (ADR 0058 R1 closed two): two rows found by R2c, refusals of legal Rust.

## R3 record

**Landed** (with ADR 0055 R2b; ABI 0.145.0 -> 0.146.0, and `abi/logos.abi` regenerated in the same commit: 72 records renamed `Box$G1$X` -> `Box$G2$X$Global`, and the `box_new` / `box_into_raw` symbols are gone):

**Box.**
- `struct Box<T: ?Sized, A: Allocator = Global> { ptr, alloc: A }`.
- `new_in` allocates through the private `block_in(&A)`. Drop and `box_take` deallocate with the box's own allocator.
- `Box::new`, `Box::into_raw` and `Box::leak` are methods: `leak` is over `A`, with `where A: 'a`. The free fns are deleted.
- Clone is `impl<T: Clone, A: Allocator + Clone>`. It clones the allocator, allocates, then writes the clone, in rustc's order.
- `Borrow`, `BorrowMut`, `AsRef`, `AsMut`, `Debug`, `Display` and `Iterator` for Box are over `A` (D6).

**The 26 arity gates.** Each read `is_box(t) && type_args().size() == 1`.
- 24 are deleted: mlir_gen_fn 1, mlir_gen_dyn 2, mlir_gen_expr 7, mlir_gen_stmt 1, mono_clone 1, mono_scan 1, sema.cpp 1 (`handle_kind`), sema_expr 7, sema_stmt 1, sema_impl 2.
- 2 are widened (`size() == 1 || is_box(t)`): sema_expr's generic one-argument wrapper peelers.
- `coerce_unsized` takes rustc's rule (`coerce_unsized_info`): exactly one field changes type and the others are equal. A struct unsize cast (`Box<X, A>` -> `Box<dyn Tr, A>`) is therefore cast whole. mlir-gen moves the other fields and casts the changed one (`gen_cast_value_`'s struct arm; exit-code pin mlir_gen_expr 24 -> 25 for its report).

**D5: zero-width arguments.** A parameter of zero width (unit, a ZST struct, tuple or array, `Global`) has no ABI input. Every caller skips the argument and keeps its effect:
- a free call;
- a method call;
- a by-value ZST `self`;
- the primitive-receiver path.

The census found the by-value `self` case: 15 pass fixtures with `fn m(self: Unit)` failed verification until it was covered.

**Niche.** `nonnull_wrapper_size` is `size >= 8`: rustc's niche is the data pointer at any Box size. `Box<[T], &A>` is 24 bytes, and `Option` of it is 24.

**Diagnostics.** A Box type prints without its default allocator argument (`type_display`), in:
- the cast E0277;
- the auto-trait errors;
- the `?` conversion E0277;
- the meet lifetime message.

**Facts (D7).**
- (a)–(c) hold in the logos_32 header: D7a-dflt, D7a-glob-bump, D7b-one-call, D7b-shim and D7c-zst-param.
- (d): -O2 IR of logos_31 full's 12198 `conc` cells, R2b snapshot vs R3, with names normalised:

  | category | cells |
  |---|---|
  | both refuse | 7232 |
  | identical | 442 |
  | attribute, metadata, string or symbol numbering only (a template symbol now spells its `A` parameter) | 4207 |
  | Clone through the allocator (`Global::clone`, `block_in`, the alloc-failure check, then the clone) | 177 |
  | a ZST `new` parameter removed (D7c, intended) | 88 |
  | a dead weak_odr `ptr::read::<Global>` in `box_take` | 12 |
  | value naming only | 4 |
  | `Box::leak` cells that now compile | 36 |

  No other function body differs.
- (e): callgrind A/B in one build dir, `logosc -O2 -c` Ir, R2b -> R3 (logosc 0.146.0 gd57b298e-dirty, the source of 578774259):

  | program | R2b | R3 | change |
  |---|---|---|---|
  | memoria_ssrle_algebra | 5,059,976,554 | 5,070,785,801 | +0.21% |
  | deem_incr_diff_harness | 42,266,323,494 | 42,412,209,871 | +0.35% |
  | a43_box_dyn_iterator | 5,274,724,656 | 5,355,361,820 | +1.53% |

  **Deviation from D7(e): a43_box_dyn_iterator +1.53%, outside the ±0.5%.**
  - The instance count is equal. `LOGOS_MONO_STATS`, R2b -> R3: fn_clones 117 -> 118, method_inst 487 -> 489, struct_inst 148 -> 149 (`Global`), fn_inst 160 -> 160.
  - The emitted defines map 1:1 after name normalisation (286 -> 285: −2 `box_new::<T>`, +1 `Global::deallocate`). Every Box instance is keyed `Box$G2$X$Global`, and no (T, Global) instance is cloned twice.
  - The cost is per instance, in type-name length: every Box type carries a second argument, `Global$M…`. Self cost, R2b -> R3:

    | function | change |
    |---|---|
    | `type_module_suffix` | +4.8M (+21%) |
    | `concrete_struct_name` | +2.8M |
    | `type_vec_via_mirror` | +2.8M |
    | `ostr_via_mirror` | +4.5M |
    | `ObjectMap::find_slot` | +2.2M |
    | `_Hash_bytes` | +1.7M |
    | malloc / free / memcpy / operator new (the longer strings) | +23M |

  - Mono inclusive is +50.4M of 964.7M (+5.2%), of which `subst_block` is +47.8M.
  - The fix is a separate compile-time row: cache `concrete_struct_name` and the module-suffixed names per TypeRef. String-keyed type naming is a cost for every program, not only Box.
- Run time: a Box-heavy program at -O2 executes 1,403,564,282 -> 1,403,564,306 Ir (+24), with the same output.

**Found.**
- `b.sum()` on a `Box<dyn Iterator>` failed under `impl<I> Iterator for Box<I>`, which now reads `Box<I, Global>`. R3 writes that impl as rustc's `impl<I, A> Iterator for Box<I, A>`. The defect itself is general: a method with its own type parameter, on an impl whose self type fixes or defaults a struct argument, is never instantiated. It is on the R2b base too; it is now squeue `generic_method_on_impl_with_fixed_self_arg_refused`.
- Deleting `box_take` was tried and reverted. That is the remaining special case, ADR 0055's R2b record; rows `box_deref_move_frees_at_the_move` and `box_deref_reinit_after_move_refused`.
- `Box::leak` over `A` with `where A: 'a` showed that a method's `where` on its impl's parameter is dropped. This is squeue `method_where_impl_param_outlives_admitted`, tier 1, unsound, and logos_32's ADMIT `neg_leakal`.
- A user `struct Box` shadows the bare `Box::new`, as in rustc. Two fixtures that relied on falling through to the stdlib's now name `logos.mem.boxed.Box`.

**Ledgers.**
- logos_31: 1751 rows (METHOD 1582, GENERIC 100, MOVE 36, TRAITS 32, DROP 1) -> 1667 rows (METHOD 1582, GENERIC 52, TRAITS 32, DROP 1). The 84 leak rows are closed.
- logos_32: 6359 rows (R3 3686, R4 2673) -> 1733 rows (R4 1710, WRONG 22, ADMIT 1). The R3 class is closed. WRONG and ADMIT are the squeue rows above.

**Census** R2b vs R3 (exit code and first error line) over 15221 files: only the added or removed fixtures, a temporary's number in one borrow message, and a mangled name in one open squeue ICE.

**Commit tier:** L0 380 (task r3_alloc), `--plus 10` 1340, `/^logos_00_/` 69. All green.

**Budget.**
- Compiler: declared +300 −150, actual +156 −54.
- stdlib: declared ±80, actual +93 −66; the D6 impls over `A` exceed it by 13 added lines, within the 2× stop.

squeue TOTAL 27 -> 30 (on 64a9be0e4; 23 -> 26 on the original base 06643db4f): `zst_argument_passed_as_ptr_ir` closed (now `pass/zst_argument_ignored_at_abi`), and four rows added.

## Open questions (resolved as rustc)

Each was asked of rustc 1.98.1 by a RUN. A "master" answer cites rustc master's source where 1.98.1 differs.

- Q1. **The name.** `Allocator` is `core::alloc::Allocator`; Writ's zone is `WritZone` (D2).
- Q2. **Stability.** `allocator_api` is stable on master (1.100.0), so it is available, and `allocator_ext` is R5. DIVERGENCES A5: no gate, and `#![feature(..)]` is ignored.
- Q3. **`const unsafe trait Allocator`** (master): plain `unsafe trait` (A2).
- Q4. **Default type parameter.** `Box<T>` ≡ `Box<T, Global>`. A default fills an elided trailing argument in type position and selects `impl<T> Box<T>`; it never drives inference (rustc E0790 for `W { a: Default::default() }`).
- Q5. **`Box::new`, `Default`, `From<T>`, `pin`** are Global only: `let b: Box<i32, A> = Box::new(1)` is E0308, and `Default` at `A` is E0277.
- Q6. **`Clone`** needs `A: Allocator + Clone`. `let c: Box<i32, A> = b.clone()` at a non-Clone `A` is E0308: the probe falls to `&Box`, and an untyped `b.clone()` clones the reference.
- Q7. **`PartialEq` / `Ord`** compare the same `A`: `Box<i32, A> == Box<i32>` is E0308, and `*a == *b` works.
- Q8. **`CoerceUnsized`** is generic over `A` (`Box<S, &Bump>` → `Box<dyn Tr, &Bump>` runs). **`DispatchFromDyn`** is Global only: `self: Box<Self, A>` in a trait used as `dyn` is E0038, while a concrete call runs.
- Q9. **`Send` / `Sync`** need both `T` and `A` (`&Bump` with a `Cell` is not `Send`: E0277).
- Q10. **`leak`** is `where A: 'a`. A local allocator cannot give `&'static mut` (E0597).
- Q11. **ZST pointee:** `new_in(())` calls neither `allocate` nor `deallocate` (counted: 0 / 0). Drop deallocates iff `Layout::for_value_raw(ptr).size() != 0`.
- Q12. **Order:** the content's drop, then `deallocate(ptr, layout)`, then the allocator (`drop S 5`, then `dealloc 4 4`). Moving out of `*b` deallocates at the end of the moving statement, before the moved value's own drop (`dealloc 4 4`, `moved 7`, `drop S 7`). A consumed `Box<dyn FnOnce, A>` deallocates when the call returns.
- Q13. **Layout per class**, as `for_value_raw`: `Box<[i64], &Bump>` from `[1, 2, 3]` deallocates `24 8`; `dyn` deallocates the vtable's size and align.
- Q14. **Sizes:** `Box<i32, &Bump>` 16, `Box<dyn Tr, &Bump>` 24, `Box<[i64], &Bump>` 24, `Option<Box<i32, &Bump>>` 16, `Box<i32>` = `Box<i32, Global>` = 8.
- Q15. **Allocation failure:** `Box::new` / `new_in` call `handle_alloc_error`, which aborts with `memory allocation of N bytes failed` on stderr (rustc exit 134; Logos's must be 134 too, SIGABRT, not a panic: A7 does not apply). `try_new_in` (R5) returns `Err(AllocError)`.
- Q16. **`#[global_allocator]`:** the static's type must be `GlobalAlloc` (E0277), and two are refused ("cannot define multiple global allocators"). A `Box<u64>` + `vec![1, 2, 3]` + `Box<()>` program allocates 2 and frees 2 through it. `GlobalAlloc`'s `alloc_zeroed` and `realloc` defaults hold.
- Q17. **`Layout::from_size_align(8, 3)`** is `Err`; `Layout::array::<u32>(4)` is 16 / 4; `Layout::for_value(&[1u8, 2, 3][..])` is 3 / 1.
- Q18. **`into_pin`** (master) is `where A: StaticAllocator`: Global only until R5.

## Open questions NOT resolved as rustc (User)

User accepted all three recommendations .

- U1. **Do Writ's zone and Canon's `new_in<S: BlockStore>` map onto `Allocator`?** Recommendation: **Writ's zone yes, BlockStore no.**
  - Writ's zone is a heap arena: `alloc(size, align) -> *mut u8`, `owns`, free-all. That is exactly a bump `Allocator`, and the later row `impl Allocator for &WritZone` lets `Box<T, &WritZone>` / `Vec<T, &WritZone>` place values in a zone.
  - A `BlockStore` hands out block **ids** with persistent identity (`id_at` / `cell_of` / `resolve`), reports copy-on-write version events (`share` / `retire` / `drop_tree`) and has transactional provisional blocks. That is storage, not memory. Its addresses are handles valid "for the operation", and its lifetime policy is the store's, not the owner's.
  - Making it an `Allocator` would give `Box<T, &Store>` a `deallocate` that frees a block a snapshot still references. The fitting relation is the reverse: a `MemoryStore` may be built *over* an `A: Allocator` for its blocks.
  - Canon's `new_in` keeps its name (the `_in` suffix means "placed in", as in rustc), with a `BlockStore` parameter.
- U2. **`Allocator::by_ref`.** It is present in 1.98.1 (a run printed 5) but is not on master's stable `Allocator`. Recommendation: omit it, following master's stable surface. `&a` is the same allocator through `impl Allocator for &A`.
- U3. **The oracle's version.** The gate runs 1.98.1 with `RUSTC_BOOTSTRAP=1` and pins master's differences by hand (U2, Q18, R5's items). Recommendation: move the oracle to rustc ≥ 1.100 when it is installable, and re-measure every generator then.
- U4. **The shims' symbol names** (`__logos_alloc` …) are a Logos ABI choice, not a rustc question. Mixing with Rust-compiled objects (`__rust_alloc`) is out of scope (below).

## Out of scope

- `allocator_ext` before R5; `AllocatorNightly`; const heap (`const_heap`, #79597).
- Allocator-generic collections beyond Box (listed in §Rows as later rows).
- Interop with Rust-compiled objects' `__rust_alloc` shims, and `#[alloc_error_handler]` (unstable).
- `may_dangle` on Box's `Drop` (dropck eyepatch: Logos's borrow checker treats Box's drop as ADR 0028 does).
- `Box<T, A>` in a `const` / `static` initializer (ADR 0055 Q2: refused).
