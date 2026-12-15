# ADR 0044. `#[inline]` makes a body available to every calling module

Status: DONE (ACCEPTED, User). D7 (rustc's automatic `cross_crate_inlinable`) added. R0, R1, R2a, R2b, R3 done; the D6 census closed (6fe3e1502). D6 added to scope by User the same day. The semantics are Rust's, under the standing ruling "open questions resolve as Rust" (User). User asked for cross-module inlining of small stdlib functions (relayed by the deem session). This ADR goes before ADR 0043 R1 (User).

## Problem

A call from a user module, or from one stdlib layer into another, to a non-generic stdlib function is always a real call. The deem session measured this on the 200k fresh-insert BTSS bench (1.97G Ir):

- `logos.lang.panic::assert(bool, &str)` is ~5% of Ir by self cost, one call per assert;
- small accessors pay the same: `PdtBuf::values` (~122 Ir per call), `PkdAlloc::get` / `element_offset` / `element_size` across the pkd module boundary.

`#[inline]` and `#[cold]` are accepted and dropped. `attr_builtin_targets` (sema_impl.hpp) says code-generation hints "have no observable effect". No key carries them into LIR, and mlir_gen emits no function attribute at all: no `inlinehint`, `alwaysinline`, `noinline`, `cold` or `noreturn`. There is no LTO, and each stdlib archive is `-O2` per module.

How a body reaches a module today (module_loader.cpp, sema_decl.cpp skeleton skip, emit_module.cpp):

- An archive's `.wr0` member carries the AST, an exports trailer and an LIR arena.
- The arena holds the bodies of generic templates only, which mono instantiates into the user's object.
- A non-generic function in `binary_symbols` (the archives' `nm`) is lowered signature-only (`skel_skip_body`) and forward-declared private in mlir_gen (`is_binary_skip`).
- `emit_module.cpp` has the code to publish non-generic bodies (`try_publish`), switched off. The comment: the consumer skips re-lowering them and "links them from this layer's .o".

In Rust a non-generic function is inlinable across crates only when it is `#[inline]`, or, since 1.75 at opt-level ≥ 1, when rustc judges it a small leaf (`cross_crate_inlinable`). `#[inline]` makes the body available to every downstream codegen unit; `#[inline(always)]` / `#[inline(never)]` are stronger hints; `#[cold]` marks a function unlikely to be called.

## Decision

### D1. The attributes, as Rust

- `#[inline]` → LLVM `inlinehint`;
- `#[inline(always)]` → `alwaysinline`;
- `#[inline(never)]` → `noinline`;
- `#[cold]` → `cold`, and the call sites of a cold function are themselves cold through LLVM's own propagation;
- a function returning `!` → `noreturn` on its definition and on every declaration of it. Each call to it is followed by `unreachable`. This is not an attribute in Rust source, but rustc emits it from the type. The deem session found the gap: after a call to `panic` the hot path re-merges and reloads fields LLVM had in registers.

Malformed forms (`#[inline(sometimes)]`, `#[inline]` on a non-function) are refused, as rustc does: E0535 and E0518.

The hints ride one sparse Func decl key, `FN_HINTS`, holding a small bitset. The decl key space is full at 52, so the key reuses an Enum-only code, as `MENTIONS_OPAQUE` did (ADR 0041). R0 names the code.

### D2. A published body is available, not defined

Corrected (R1, with the deem session): there is no LIR arena to publish into. A layer archive holds `<mod>.o`, `<mod>.wr0`, `<mod>.pkgi` and `<mod>.imp`. The `.wr0` is the module's own parsed AST and carries every body. The consumer's sema re-runs over it as a `from_binary_module` module, and the skeleton skip (`sema_decl.cpp`, gated on `binary_symbols_`) drops a non-generic body whose symbol the dep's `.o` defines. The LIR blob is no longer emitted.

So the body of an `#[inline]` function already reaches every consumer, and the archive format does not change. The skeleton skip exempts a function with the `inline` or `inline(always)` hint. Its body is lowered in the consumer, and mlir_gen emits it with linkage **`available_externally`** plus its D1 attributes.

LLVM may inline it and may not emit it. A call LLVM leaves in place goes to the archive's one strong definition. This rules out three things:

- a second definition of the symbol;
- any dependence on `-Wl,--allow-multiple-definition`;
- a change to the ABI symbol set.

Rust emits a local copy per codegen unit instead. That has the same observable behaviour, and `available_externally` is the form that fits a model where the archive already defines the symbol.

### D3. What an available body may reference

An `available_externally` body is compiled in the caller's module, so every symbol it names must be linkable from there:

- the private, non-`pub` functions and statics of its own module;
- string constants and vtables, which today are `Internal` / `Private` globals of the defining module.

Rust has the same requirement, and resolves it by making everything an inline body reaches externally reachable.

D3:
- A function reachable from a published `#[inline]` body keeps external linkage in its archive.
- Its `internal` / `private` constants are re-emitted locally in the caller as `linkonce_odr` / `private` copies, the way `mlir_gen_dyn.cpp` already emits constant static data `LinkonceODR`.
- An `#[inline]` body that reaches something that cannot be named from outside is refused at `--emit-module` with an ICE (ADR 0028: unresolved ⇒ ICE). It never silently falls back to a call.

### D4. stdlib annotations

`panic` is `#[cold]` and `-> !`. `assert` is `#[inline]`, so its `if !cond { panic(msg) }` inlines into a branch and a cold call: Rust's `assert!` expansion. The accessors the bench names are `#[inline]`: `PdtBuf::values`, `PkdAlloc::get`, `element_offset`, `element_size`. Every further annotation is priced on a bench, not added on sight.

### D5. Generic functions

A generic instance is local to the caller only when no archive already defines it. When one does (R0: `PkdAlloc::get<u8/u16/u32/u64/…>` in `logos-mem.o`), mono gives the consumer a signature only (`clone_fn_signature`), and the call crosses the boundary like any non-generic call. An `#[inline]` generic whose instance is in `binary_symbols` is therefore still instantiated in the caller, `available_externally` (D2). The template body is already in the arena.

### D6. One symbol encoding (User)

Every Logos symbol is `<module>..<pkg>$<item>`, where `<item>` is `<fn>` or `<Owner>__<m>`. `..` ends the module, which is unambiguous because a package segment is never empty, and `$` ends the package. With no module the symbol is `<pkg>$<item>`.

- The module and package prefix comes from the item's DEFINING unit and package, never from a prefix test on the name.
- The signature encoder is TOTAL: every type kind has an encoding in `[A-Za-z0-9_$.]`, and a kind without one is an ICE, never a display string.

`sym::mangle` and `sym::link_name` become one function. Every consumer that parses or prefix-matches a symbol is re-keyed, found by grepping the symbol shape, not a sample: `is_binary_skip`, the sema skeleton skip (`module_id + ".." + name`), `.abi-pub`, `binary_symbols` / `.nm` caches, `abi/logos.abi`, the shard hash, runtime code naming a Logos symbol, and tests that grep symbols. It breaks every stdlib symbol and lands in R2 with the publication change, so the ABI breaks once.

### D7. A small leaf is published without the hint

As rustc's `cross_crate_inlinable` at opt-level ≥ 1. A non-generic function with a body is published as if it were `#[inline]` when:
- its body has at most 48 AST nodes;
- it calls nothing: no call, method call, macro, closure or `for`, and holds no items. A call whose every candidate is `#[rustc_intrinsic]` (the `wrapping_add` / `wrapping_sub` / `wrapping_mul` of `logos.lang.arith`, which codegen expands) is not a call, as in rustc. The attribute is refused outside `logos.lang.*` (E0658);
- it names no `dyn` type: a coercion to `dyn` names a vtable, so the trait's methods and the drop glue;
- it has no `#[inline]`, `#[inline(always)]`, `#[inline(never)]` or `#[cold]`.

The producer marks its own function with `HintCrossCrate` at its `-O` level (`SemaOptions::opt_level`), so the hint rides the archive's persisted LIR. The bit is not `HintInline`: it keeps the body and emits it available_externally, but adds no `inlinehint`, so the producer's own inlining is unchanged (rustc's `cross_crate_inlinable` does not add one either). Every sema pass of one compile gets the same level: the metaprog discovery pass fills the M5 LIR bundle that the final pass reuses, and the archive's consumer-view pass writes the persisted state. A consumer that re-lowers an archive's AST marks the function the same way. Nothing else changes: the body is emitted available_externally (D2), and the archive's symbol set and ABI spec are unchanged.

Two rules came with it, each one a place where an upstream body used to be lowered where nothing reached it:
- At `-O0` (generics shared) mono keeps an upstream body only for `#[inline(always)]`; an `#[inline]` or `HintCrossCrate` function is cloned as its signature. Only the AlwaysInliner runs at `-O0`, so the body would never be used.
- A library build's mono roots are its own functions. An upstream function is cloned only where a root reaches it; before, every upstream function with a body was a root, because a library build fills `binary_symbols` after mono.

Price (`logosc` 0.193.0, callgrind Ir, all at `-O2`):
- run time, Logos/rustc Ir per rep on a stdlib-heavy bench: `HashMap` entry/get 0.65 → 0.31, `to_string` + `push_str` 1.59 → 1.45, `sort` 1.53 → 1.40, `Vec<Vec<u64>>` build + clone 1.09 → 0.96; `bench/parity` unchanged or better (knuc 0.68 → 0.62). Primitive `Step` (every `for` over a range), `wrapping_*` methods and field accessors stop being calls.
- compile time of a user program: hello world 3.926G → 3.964G Ir (+1.0%), the bench 8.206G → 8.326G (+1.5%). Building `logos-mem-core`: within noise (perf stat, ±0.5%).

## Out of scope

- rustc's automatic `cross_crate_inlinable` for small leaf functions. Landed later as D7.
- ThinLTO over the archives. Only if D1 to D4 leave a measured gap.
- `#[track_caller]` (panic.logos notes it is not wired).

## Implementation steps

- **R0 census.**
  - The `FN_HINTS` key code.
  - What a published body can reach in the four stdlib layers: the private functions and the internal / private globals per D3, counted from the arena.
  - A first price of the bench before any change, with `logosc --version` recorded with every number.
  - Diff budget, declared before R1.
- **R1 (D1).** Parse and check the attribute forms, carry `FN_HINTS`, emit the LLVM attributes for locally defined functions. Fixtures:
  - pass: an `#[inline(always)]` / `#[cold]` program runs;
  - fail: E0535 and E0518;
  - an IR-level gate that greps `-emit-llvm` output for the attributes.
- **R1 landed .** `FN_HINTS` = Func decl key 14 (`FnHint` bits), read in collect for free fns, inherent and trait-impl methods, and trait default bodies, and carried by mono's two clone paths. mlir_gen sets `passthrough` on every `func.func`; a `!` return adds `noreturn`. One module pass ends each call to a `noreturn` callee with `unreachable`, splitting off what followed into a block with no predecessors. That covers all 28 `func::CallOp` construction sites without editing any of them. Fixtures: `pass/fn_hints_run`, `fail/fn_inline_bad_arg` (E0535), `fail/fn_inline_on_non_fn` (E0518, top level and an impl const), `ir/fn_hints`. The IR snapshot was controlled by deleting `inlinehint`, the `unreachable` and `noreturn` from the IR: each deletion fails it. Diff: +106 net against a +150 ceiling. ABI spec unchanged. Not covered: hints on fns nested in a body are not read (collect_nested_fns_ has no annotation loop).
- **R2a landed (D2, D3, D5).**
  - sema: the skeleton skip exempts an `inline` / `inline(always)` fn.
  - mono: the nine archive-stub sites (`binary_has_link` / `binary_symbols.has` before `clone_fn_signature`) clone a hinted fn with its body instead; this is also the D5 generic case.
  - mlir_gen: `is_binary_skip` does not skip such a fn; it is defined with `llvm.linkage = available_externally`.
  - D3 needed no change: a non-`pub` fn of the archive is an external symbol of its `.o` (`private_twice` links from the consumer), and a static is re-emitted `linkonce_odr`.
  - Fixtures: archive `tests/logos/inline_lib` (-O2), `pass/inline_cross_archive` (-O0 caller links to the archive), `ir/inline_cross_archive` (`.args`: `--emit-llvm-opt -O2`: no call to a hinted callee is left, and the unhinted `add_far` call stays). The control is the same check over `--emit-llvm` (calls present): it fails.
  - Diff +17 net. ABI spec unchanged.
- **R2b landed (D6).** One link symbol for every non-extern item:
  - free fn `[<mid>..]<pkg>$<fn>`; static `[<mid>..]<pkg>$<NAME>`;
  - method `[<mid>..]<pkg>$$<Owner>__<m>`. The second `$` is NOT in D6 as first written: without it `impl a { fn b }` and a free fn `a__b` of the same package spell one symbol (`sep_free_fn_dunder`). An identifier never starts with `$`, so the marker cannot be forged.
  - `sym::link_symbol` / `link_symbol_by` / `link_name` (lir.hpp) are the one conversion. sema's skeleton skip, mono's `binary_has_link`, mlir_gen's `link_name_str` / `is_binary_skip` and emit_module / unit_graph all call it. mlir_gen records each declared fn's name → symbol (`link_of_name_`), so a callee named by its name finds the symbol it was declared under.
  - Prefix from the DEFINING package: a blanket-impl instance is named under its TYPE's package (`<tpkg>.<T>__m`), so its package is the longest dotted prefix of the name's head that has a module, or, when none has one, the head up to its last dot. A head without a package (`u8__to_string__g__T`) takes the item's package.
  - An owner keyed by its display string (`impl … for *mut T`, slice and tuple targets) is escaped byte-wise as `$_XX` at this boundary. sema's dispatch keys are unchanged.
  - The signature encoder is total: AssocType, FnPtr / FnItem / Closure, the borrowed trait objects, TaggedPtr, ImplTrait, Generic, `!`, the cfg slot type and FloatLit each have an encoding. A TypeVar / ConstVar KEY (an ADR 0041 opaque `impl Tr@pkg::f`, `__sizeof_pack:N`) is `$_XX`-escaped. `<error>` is `err`: a pre-expansion sema pass keys signatures over a type a macro has not generated yet, and those keys are dropped. Any other kind whose name leaves `[A-Za-z0-9_$.]` is an ICE.
  - A written `dyn Fn*` and a closure literal's type keep ONE encoding (`cl$…`), as their old display string did. `Box<|| -> R>` → `Box<dyn Fn() -> R>` relies on it; 17 fixtures went red when they differed.
  - Census after (`nm --defined-only` of the four layer archives): every symbol is in `[A-Za-z0-9_$.]`. The only heads outside the encoding are the extern `logos_fiber_done` and 14 bodies `<Iter>$M…__max` / `__min`. Those are not Ord defaults, as the R0 census said: they are the Iterator defaults emitted by lower_fn's "Door 2" (no SemaFuncInfo: no package, no signature, body `ret`), the same defect as squeue row `iter_max_min_shadowed_by_ord_refused` (`"abzc".chars().max()` refused; rustc: exit 25).
  - Symbol-shape gates moved with the shape: `sep_symbol_shape`, `trait_homonym_symbol`, `ctr_leaf_descent` (`[.]gen[$][$]Hs`), `rc_seam` (an entry is a FREE fn, `(?<!\$)\$<q>_run__f`: a method `…$$Hs…__insert_run__f` had become an entry), IR checks `fn_hints`, `metacall_instantiate`, `struct_method_dispatch`, `param_attrs_freeze_declare`.
  - ABI 0.106.0 (every stdlib symbol). Diff +89 net in src/compiler + include; R2 total +106 against the +250 ceiling.
- **R3 (D4).** Annotate `panic` / `assert` / the bench's accessors. Acceptance:
  - the deem BTSS bench's Ir A/B against the R0 price;
  - compile time A/B of the stdlib build and of the corpus. A published body is lowered in every consumer; no gate measures compile time otherwise.
- **R3 landed (D4).** `panic` is `#[cold]` (it was `-> !` already, so R1 had made it `noreturn`). `assert`, `PdtBuf::values`, `PkdAlloc::get<T>`, `element_offset` and `element_size` are `#[inline]`.
  - **Bench** (`bench_fresh`, 200k fresh BTSS inserts, `-O2`, callgrind Ir). Base `logosc 0.106.0-preview+main-gdb2de8c9` (merge 7769a4695): **825,063,345**. With R3: **805,249,154 (−2.4%)**.
    - `PkdAlloc::get<u8>` (34.0M self) is inlined into its consumer-side callers. Its callee `PkdAlloc::base` (unhinted, 23.8M) now shows as a separate call.
    - `PdtBuf::values` keeps its 104.8M self cost. It carries `inlinehint` in the consumer's IR, but LLVM declines to inline a body with four panic checks.
  - **Priced and declined.** Making `values` `#[inline(always)]` and adding `#[inline]` to `base`, `buffer` and `cells`: 802,305,262 (a further −0.4%). `values` then disappears, but its cost moves into its callers (`PdtBuf::get` 31.8M → 68.2M, `find_child` 37.2M → 59.5M). The work inside `values` (four validity checks and the metadata loads on every call) is the cost, not the call. Halving it is a structure change (hoist the checks out of the per-cell path), not an annotation.
  - **Compile time.** Measured on an idle box (load < 4); "user" is user CPU. The R3 column is with the annotations.
    | measure | base | R3 | Δ |
    |---|---|---|---|
    | the four layer archives' `--emit-module`, user (lang + mem + lcm + std) | 195.47 s | 196.49 s | +0.5% |
    | 100 sampled pass fixtures, user | 110.32 s | 110.06 s | noise |
    | Ir, compiling `hw` | 4,998.2M | 5,031.9M | +0.7%: the published bodies are lowered in the consumer |
    | Ir, compiling `vp` | 5,755.8M | 5,758.5M | +0.05% |
  - ABI spec unchanged (the hints are not part of it). `ir/fn_hints` now pins `panic` as `{ cold noreturn }`, apart from a user `-> !` fn's `{ noreturn }`. Diff: stdlib +6 lines, compiler 0.

- **D6 census closed (the 14 Door-2 bodies).** User flagged `SplitWhitespace$M…__max` / `__min` in `liblogos-lang.a`. Two causes, both an order dependence of collect:
  - an impl before its trait's declaration saw no trait methods (`ResultShunt` / `OptionShunt` precede `trait Iterator` in `iter.logos`): none of its ~40 defaults was registered;
  - a `where Self::Item: Ord` default was registered only if `impl Ord for <item>` had been collected already (str, iter and cmp are one package SCC; `char`'s Ord comes after the str iterators).
  - Lowering decides both with complete tables and synthesised the bodies anyway, and `lower_fn` gave a body with no function an empty named one ("Door 2").
  - Fix: phase 1 of collect keeps source order, but an impl whose trait is not collected yet is collected when phase 1 ends, in its module's scope, and a bound phase 1 meets is checked then, once every impl is collected. (Three sweeps over all modules, types, impls, fns, were tried and refused: a struct's array length names an impl's associated const, a union's field needs its type's `Copy` impl, and a derive's block-local doc needs its fn collected first.) A `where Self::Item: B` default is registered on every impl, as in Rust: unmet, its signature is vacuous (no diagnostic), a call refuses with E0277, and lowering skips the body. Door 2 is an ICE.
  - After: no symbol head outside the encoding but `logos_fiber_done`. The 14 symbols became `logos.lang.str$$Chars$M…__max__f__…` etc. (ABI break: 0.108.0). New pass fixture `impl_after_its_users`: a fn signature and a struct field naming `Wrap<A>` before `impl Tr for A` (refused before, as in Rust admitted). Squeue row `iter_max_min_shadowed_by_ord_refused` closed.

Acceptance of the ADR is the R3 numbers plus the full merge gate.

## R0 findings

### FN_HINTS

One sparse i64 Func decl key at code 14, the slot `BACKING_TYPE` has on an Enum. The Func decl keys reuse NAME 1, DOC 3, IS_EXTERN 7, PKG 9 and TYPE_PARAMS 13 from that range, never 14. Bits:

| bit | hint |
|---|---|
| 0 | inline |
| 1 | inline(always) |
| 2 | inline(never) |
| 3 | cold |

`noreturn` is not stored: it is the return type `!`. R1 makes mono copy the key onto instances, so a generic `#[inline]` fn's instances carry it.

### Where the calls are (main 4b9a4e60c, `liblogos-mem.a` / `liblogos-lang.a`, `objdump -dr`)

A layer is ONE object: `logos-mem.o`, `logos-lang.o`, and so on. Calls in the layer object, counted by relocations:

| callee | sites in `logos-mem.o` | boundary |
|---|---|---|
| `PdtBuf::values` | 137 | none: same module, and LLVM -O2 chose not to inline (no hint) |
| `panic::assert` | 686 | mem → lang |
| `panic::panic` | 4154 | mem → lang. The overflow checks and every `if !c { panic }` call it, and it is not `noreturn` (deem's disassembly: the hot path re-merges after the call and reloads fields LLVM had in registers) |

So D1 matters inside a layer, not only across one: `inlinehint` raises LLVM's threshold for `values` where caller and callee already share a module. `noreturn` / `cold` on `panic` touches 4154 sites in mem alone.

### D5 as first written was wrong

`PkdAlloc::get` is generic, and its instances `__get__g__…__u16/u32/u64/PdtMeta/SsrleMeta` are already defined in `logos-mem.o`. A consumer (the lcm layer, a user program) finds the instance in `binary_symbols`, so mono gives it a signature only (`clone_fn_signature`), and the call goes to the archive's copy across the boundary. A generic instance is local only when no archive already has it.

D5 becomes: an `#[inline]` generic whose instance is in an archive is still instantiated locally, `available_externally` (D2). The template body is in the arena already.

### D3: what the candidates reach

Named references from the D4 candidates' bodies:

| function | references |
|---|---|
| `panic` | `write`, `abort`, `logos_panic_maybe_longjmp`: global, in the C runtime archives |
| `assert` | `panic`: global |
| `values` | `assert`: global |
| `element_offset`, `element_size` | none (leaves) |

Unnamed references:
- `panic` references two `.rodata..str.N` constants;
- `values` references five.

These are string literals of the body. A consumer that lowers the body from LIR emits its own copies, so they need no D3 linkage at all. D3 only concerns NAMED items, functions and statics. No candidate reaches a private one.

The census over the whole stdlib (every function a future `#[inline]` could take) is left to R2, from the LIR arena: count the non-`pub` functions and statics each published body names. R2 refuses (ICE) any it cannot name.

### D6: today's encodings

Today's two encodings, from main 4b9a4e60c:

| what | built by | shape | `logos-mem.o` |
|---|---|---|---|
| free fn | `sym::mangle` (module `.` pkg `$`) | `logos_mem.logos.mem.bt.btvec$bv_cnt__f__…` | 3354 |
| method | `sym::link_name` (module `..` pkg `.` Owner) | `logos_mem..logos.mem.collections.vec.Vec$M…__push__g__…` | 11056 |

A user program has no module id: `my.pkg$free_one__f__i64`, `my.pkg.S$M…__get__f__…`.

Both encodings are ambiguous:

- **Free fn.** The module / package boundary in the single-dot form is found only because no module id contains a dot today. That is a convention, not an encoding.
- **Method.** The package / owner boundary is one `.`, like the package's own segments; only the owner's capital letter tells them apart.

The `mangle` comment's planned "flip" (drop the method exemption) would spread the single-dot form to methods.

D6: every symbol is `<module>..<pkg>$<item>`, where `<item>` is `<fn>` or `<Owner>__<m>`. `..` ends the module, which is unambiguous because a package segment is never empty, and `$` ends the package. No module: `<pkg>$<item>`.

What has to change, by grepping the symbol shape and not a sample:
- `sym::mangle` and `sym::link_name` become one function;
- every consumer that parses or prefix-matches a symbol: `is_binary_skip`, the sema skeleton skip (`module_id + ".." + name`), `.abi-pub`, `binary_symbols` / `.nm` caches, `abi/logos.abi`, the shard hash, runtime C/C++ code that names a Logos symbol, tests that grep symbols.

It breaks every stdlib symbol: ABI regen, minor bump. It lands in R2 with the publication change, so the ABI breaks once.

### R0 price

`bench_fresh/run.sh` (200k fresh inserts into an i64→i64 ordered map on a forked MemorySnapshot, `-O2`, callgrind). Binary: `logosc 0.102.0-preview+main-g4b9a4e60` (merge b2e4513e0). **1,965,371,238 Ir.** Profile kept at `~/.claude/jobs/3202196e/work/a44/cg_r0.out`.

Self cost, top D4-relevant entries:

| function | Ir | share |
|---|---|---|
| `PdtBuf::values` | 394.6M | 20.1% |
| `PdtBuf::reserve_geom` | 208.1M | 10.6% |
| `Branch::total_size` (generated) | 191.0M | 9.7% |
| `panic::assert` | 98.1M | 5.0% |
| `PdtBuf::set` | 96.0M | 4.9% |
| `PdtBuf::block_of` | 95.2M | 4.8% |
| `PdtBuf::get` | 40.1M | 2.0% |
| `PkdAlloc::get<u8>` | 33.7M | 1.7% |
| `PdtBuf::descr` | 29.9M | 1.5% |

The deem session's uncommitted PdtBuf rewrite (inline `if !c { panic }`, incremental branch total) measures 1.61G on its side. R3's A/B is taken against whichever main carries it, and is re-priced then.

### Diff budget (declared before R1)

`src/compiler` + `include`, net lines; a step that exceeds its ceiling stops for a re-plan.

| step | ceiling | what it buys |
|---|---|---|
| R1 | +150 | attribute forms and checks; `FN_HINTS` through sema, mirror and mono; LLVM function attributes; `noreturn` plus `unreachable` after a call to `!` |
| R2 | +250 | publish and consume `#[inline]` bodies, `available_externally`, the D5 generic case. D6 one encoding: `mangle` + `link_name` merge, which should be net negative in `lir.hpp`, the consumers re-keyed |
| R3 | ≈0 | stdlib annotations, and the measurements |

### D6 census: symbols outside the encoding (main 4b9a4e60c, `nm --defined-only` of the layer objects)

| defect | `logos-lang.o` | `logos-mem.o` | example |
|---|---|---|---|
| no module prefix, package-qualified | 200 | 694 | `logos.lang.str.Chars$M…__from__g__T`, `…__type_id__g__ref_T`, `…__into_iter__g__I`, `…__fmt`, `…__to_string`: blanket-impl instances, where `link_name` keys the prefix on the FN's package (the trait's) and the name starts with the TYPE's |
| no package at all, type-headed | 14 | 0 | `Chars$M52ee1cb1744c7040__max` / `__min` (Iterator defaults emitted with no SemaFuncInfo, see R2b) |
| no package at all, primitive-headed | 90 | 14 | `u8__store_set__g__pmut_PrimVec…`, `i32__new_store__g__void` |
| spaces / `&` / `(`/`)` / `->` / `::` / `*` in the signature part (the type's DISPLAY string leaks into the mangle) | 379 | 344 | `…__max_by__g__…__fn(&T, &T) -> i32`, `any_is__g__&dyn Any__…`, `cmp_views__g__pcst_DT__DT::Prim__DT::Prim`, `$&dyn NodeStore`, `P::Store` |

A user program's primitive impl is qualified (`col.i64__A__f__f__ref_i64`), so the package-less shape is a stdlib / mono-instance path, not the general rule. The kinds that fall back to the display string are fn pointers, trait objects, associated-type projections and raw pointers.

D6 therefore also requires:
- the signature encoder is TOTAL: every type kind has an encoding in `[A-Za-z0-9_$.]`, and a kind without one is an ICE, never a display string;
- the module and package prefix comes from the item's DEFINING package and unit, never from a prefix test on the name.
