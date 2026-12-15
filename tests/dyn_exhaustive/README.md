# `tests/dyn_exhaustive`: the trait-object generator

**Status: a measuring tool, not a gate.** Nothing registers it with `lt`. Run it with `run.sh`.

## Why it exists

`Box<dyn Tr>` has historically had more defects than any other construct, and new ones keep appearing. About 11% of all commits mention dyn, trait objects or vtables. Hand probes have not converged:
- The ADR 0043 R5 acceptance battery found 3 holes that the hand-written probes had missed.
- One R4 defect had only "worked" because two wrong loads cancelled each other out.

This directory takes the approach of `tests/exhaustive`: nobody picks the cases and nobody writes an expectation. The axes of trait-object use are enumerated, and every program runs under both compilers.

## The oracle

- One MODEL (`R` in `dyngen.py`) renders one text in Rust syntax.
- The Rust program is that text plus a header.
- The Logos twin is the same text with a different header (`package` + `use` lines) and one path spelling (`std::mem::replace` becomes `replace`).
- rustc 1.98.1, run as `--edition 2024`, compiles and runs the Rust program. Its stdout and exit code are the expected answer.
- The comparison is stdout PLUS exit code.

Every implementor prints its drop, so drop order and drop count are part of stdout. A leak or a double drop is therefore a wrong answer, not a silent pass.

Nothing is hand-written. A program that rustc refuses in a valid tier is reported as `GEN_INVALID`, a generator defect, and is never trusted.

## Axes

| axis | values |
|---|---|
| handle | `Box<dyn>`, `&dyn`, `&mut dyn`, `Rc<dyn>`, `Arc<dyn>` |
| pos | local, struct field, `Vec<H>`, `[H; 2]`, `Option<H>`, tuple element, enum payload |
| mark | none, `+ Send`, `+ Sync`, `+ Send + Sync` |
| trait | plain (`&self`/`&mut self`), default method, supertrait method through the subtrait object, `where Self: Sized` method (called on the concrete type only), generic `Tr<i64>`, assoc `dyn Tr<Out = i64>`, `Tr: Display`, `Tr: Debug`, `dyn Fn`, `dyn FnMut`, `dyn FnOnce`, `dyn Iterator<Item = i64>` |
| impl | struct with a printing `Drop`, non-Copy payload (`String`), ZST, generic `S<T>` with `Drop`, a struct of align 16 (`u128` field) with `Drop`; for the Fn traits also a fn item and a fn pointer (ADR 0052 R1), and closures of three kinds (ADR 0053 R1): `cl0` capture-free, `clref` an `i64` by reference (only behind `&dyn`/`&mut dyn`: `Box`/`Rc`/`Arc<dyn Fn*>` are `+ 'static`), `clstr` an `S { s: String, n }` with a printing `Drop` by `move`. The pre-R1 corpus is unchanged: the new values form their own pairwise set (smoke) plus 400 sampled programs (full) |
| origin | unsize at `let`, inside the aggregate literal itself (`lit`), at an argument, at a `return`, `as`, a generic fn returning the handle |
| op | method call, `g<T: Tr + ?Sized>(&T)`, through a forwarding impl (`impl Tr for Box<T>`/`&T`/`&mut T`/`Rc<T>`/`Arc<T>` for user traits; std's `&F: Fn`, `&mut I: Iterator`, `Box<F>: FnOnce` for std traits) plus a direct call (probe order), move out of the container, `drop(x)`, `mem::replace`, `Option::take`, reassign (old value dropped), `match` on `Option<H>` by ref and by value, return from a closure, iterate (`iter_mut`, `iter`, by value), `clone` (Rc/Arc/&), upcast to the supertrait object, method call on a temporary, `Rc`/`Arc::downgrade` with `upgrade` before and after the last strong drop, a call through `*const`/`*mut dyn` in `unsafe`, `size_of` of the handle and of `Option<handle>` (the last three: ADR 0052 R1) |

Changes from the brief, with the reason for each:
- **Added the `array` position.** Array literals have their own element-store path in mlir-gen, separate from `vec!`.
- **Added the `temp` op.** A temporary receiver has its own drop schedule. It was found by hand while minimizing (R05) and is now enumerated.
- **Added the `clone` and `upcast` ops.** Rc/Arc identity, and trait upcasting (stable since Rust 1.86).
- **Folded "Debug/Display through a supertrait" into the trait axis** as `display` and `debug`. Every op then prints through it.
- **Replaced `mem::take` with `Option::take`.** `Box<dyn Tr>` is not `Default`, so `mem::take` does not apply to it.

`infeasible()` holds the combinations that are not valid Rust. Each comes with a Rust rule:
- FnMut and `Iterator::next` need `&mut` access.
- Only `Box<dyn FnOnce>` can be called.
- `&&mut dyn Fn` is not `Fn`.
- `Box<dyn>` and `&mut dyn` are not `Clone`.
- And so on.

The axis product is 1,199,520 programs, of which 639,404 are feasible (ADR 0052 R1; before it 564,480 and 407,936).

## Tiers

| tier | programs | how chosen | time (32 jobs) |
|---|---|---|---|
| `smoke` | 203 | greedy all-pairs over the FEASIBLE set: every value pair that occurs in some feasible program occurs in at least one chosen program (1,323 pairs) | ~15 s |
| `full` | 1,803 | `smoke` plus 1,600 feasible programs drawn with a fixed seed (`20261107`) | ~80 s |
| `refuse` | 81 | one template per Rust refusal rule (Self: Sized method on dyn, missing Send/Sync per handle and marker, move out of index, use after move, not dyn-compatible, unsized local, FnMut/FnOnce through `&`, assoc type unspecified/mismatched, …); rustc's refusal is checked at run time | ~5 s |

Everything is deterministic: two `full` runs gave identical verdicts per program.

## Verdicts

Valid tiers:
- `AGREE`: same stdout and exit code.
- `DIFFERS`: both ran, with different output.
- `CRASH`: the Logos binary died on a signal.
- `REFUSES`: logosc gave a diagnostic.
- `ICE`: logosc failed with a backend, `internal:` or signal failure.
- `GEN_INVALID`: rustc refused (`_LOGOS_ADMITS` when Logos accepted it anyway).

`refuse` tier:
- `BOTH_REFUSE`;
- `ADMITS`: an unsound admit;
- `ICE`: refused by accident, not by a diagnostic;
- `GEN_ACCEPTED_BY_RUSTC`: a template that is not actually invalid.

## Running

    tests/dyn_exhaustive/run.sh smoke --jobs 32 --workdir /tmp/dx --json /tmp/dx.json
    tests/dyn_exhaustive/run.sh full  --jobs 32 --workdir /tmp/dx --json /tmp/dx.json
    tests/dyn_exhaustive/run.sh refuse
    python3 tests/dyn_exhaustive/dyngen.py --stats                           # covering numbers
    python3 tests/dyn_exhaustive/dyngen.py --emit box_vec_send_super_drop_genfn_fwd   # one program, both texts
    python3 tests/dyn_exhaustive/dyngen.py --minimize /tmp/dx.json --workdir /tmp/dm   # shrink each failure cluster

How to read a run:
- **Program ids.** An id is the axis values joined by `_`, in the order handle, pos, mark, trait, impl, origin, op.
- **What stays on disk.** `--workdir` keeps the `p.rs`/`p.logos` pair, both binaries and the outputs of every program that did not agree. `--keep` also keeps the ones that agreed.
- **The summary.** It clusters failures by the first diagnostic line, or by the first differing stdout line, with paths and numbers blanked.
- **What `--minimize` does.** It moves each axis toward the simplest value (box, local, none, plain, drop, let, call) for as long as the program fails with the same verdict and signature. It shrinks the MODEL, so every step is a program the generator could emit.

Toolchain:
- The defaults are `build/bin/logosc` and `/home/logos/.cargo/bin/rustc`. `LOGOSC`, `LOGOS_LIB_DIR` and `RUSTC` override them.
- rustc's answers are cached in `~/.cache/logos/rustc-oracle` (`cached_rust`). The key is `rustc -vV`, the runner's own source, `RUSTC_BOOTSTRAP` and the program text. A timeout, a signal or a non-diagnostic refusal (linker, resources, rustc ICE) is never stored. `LOGOS_RUSTC_CACHE=<dir>` moves the store; `=off` bypasses it. The logos_27..33 generators all share this.
- When another session may rebuild `build/`, copy `bin/logosc` and `lib/logos/*.a` to a directory of your own and point `LOGOSC` at the copy. logosc finds `../lib/logos` next to itself.

## First census

Measured with `logosc 0.117.0-preview+main-g0506945d-dirty.10de0e71fd91` (a frozen copy of build/) against `rustc 1.98.1 (48a229cea)`.

| tier | programs | agree | differ | refuses valid | ICE | crash | admits invalid |
|---|---|---|---|---|---|---|---|
| smoke | 161 | 124 | 5 | 30 | 0 | 2 | – |
| full | 1,761 | 1,342 | 36 | 339 | 33 | 11 | – |
| refuse | 81 | 67 both refuse | – | – | 4 | – | 10 |

The root-cause clusters, their minimal repros and the compiler sites are in the report that accompanied the commit that added this directory. This README describes the tool, not the defects, which will close.

### Found on the way: not dyn defects, so the generator avoids them

- **`(*p) = v` (parenthesised deref place) never drops the old value.** This happens for every Drop type: `S`, `Box<S>`, `Rc<dyn Tr>`. `*p = v` is correct. The generator spells assignments `*p = v`.
- **A static call in the argument list of a package-qualified call does not resolve.** `logos.lang.mem::replace(&mut h, Box::new(..))` fails with "call to undefined static method 'Box::new'", and `i64::from` fails the same way. The Logos twin uses the bare `replace`.
- **A struct whose fields are all Copy is auto-Copy in Logos.** That is a divergence, not a dyn defect. The refusal templates give `S` a `Drop` impl, so a move is a move in both languages.
