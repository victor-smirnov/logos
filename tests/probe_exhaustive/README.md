# `tests/probe_exhaustive`: the method-probe generator

A gate: `lt` runs it as `logos_28_probe_exhaustive_{smoke,full,refuse}` (`run_gate.sh`).

## Why it exists

The method probe chooses which `get` a receiver calls: autoderef steps, and at each step by value, then `&`, then `&mut`; bound (param-env) methods count as inherent candidates. A wrong choice compiles and runs the wrong method. Nothing prints an error, and only a value betrays it. Hand matrices found three such silent runs (squeue rows `generic_mut_ref_forwarding_impl_skipped_run`, `mut_ref_of_mut_ref_forwarding_impl_skipped_run` and `projection_forwarding_impl_other_trait_skipped_run`). This directory turns those matrices into the axes of one generator, in the manner of `tests/dyn_exhaustive`.

## The oracle

- One model (`render` in `probegen.py`) renders one text. The Rust program and the Logos twin differ only in the header.
- rustc 1.98.1, run as `--edition 2024`, decides. Its stdout plus exit code is the expected answer, and a refusal is one too.
- Every impl answers with a digit, so stdout is the call path:
  - the base `impl Tr for S` returns 5;
  - a forwarding impl returns `10 * inner + tag`, with `&U` 1, `&mut U` 2 and `Box<U>` 3, when it can delegate, and its tag alone when it can't.
- `S` has a printing `Drop`. That keeps it move-only in both languages, since Logos makes a Drop-free all-Copy struct Copy (DIVERGENCES A16). It also makes a double or missing drop a wrong stdout.
- The harness comes from `../dyn_exhaustive/dyngen.py`: running both compilers, verdicts, the corpus digest and ledger drift.

## Axes

| axis | values |
|---|---|
| `recv` | the receiver around the bound type X, outermost first: `v` (X itself), then every word of 1 to 3 layers over `r` = `&_`, `m` = `&mut _`, `b` = `Box<_>` (40 shapes) |
| `impl` | the forwarding impls beside `impl Tr for S`: every subset of {`&U`, `&mut U`, `Box<U>`} (8) |
| `src` | where X comes from: `gen` (T param, `T: Tr`), `proj` (`G::A` with `type A: Tr`), `conc` (S), `field` (a generic struct's field, called through `&mut self`, or `self` when `selfk` is `val`) |
| `selfk` | `&self`, `&mut self`, `self` |

The product is 3840 programs. It holds programs that rustc refuses, for example `&mut self` through `&` or `self` out of a borrow. Such a program is "mixed": it is judged as valid when rustc compiles it, and as a refusal when rustc refuses it. Its ID is the four axis values joined by `_`, e.g. `rm_rmb_proj_ref`.

## Tiers

| tier | programs | how chosen |
|---|---|---|
| `smoke` | 320 | greedy all-pairs over the product: every value pair of two axes occurs in at least one program |
| `full` | 3840 | the whole product (about 140 s at 16 jobs) |
| `refuse` | 12 | one template per Rust rule of the probe: E0034 ambiguity (two traits, two bounds), E0599 (no bound; a forwarding impl's unproven bound for a param and for a projection), E0596 (`&mut self` through `&`, on an immutable binding), E0507 (`self` out of `&T`, out of a field), E0382, E0119, E0592 |

## Verdicts

- Valid (rustc compiled):
  - `AGREE`;
  - `DIFFERS`;
  - `CRASH`;
  - `REFUSES` (Logos gave a diagnostic);
  - `ICE`.
- Refused by rustc:
  - `BOTH_REFUSE`;
  - `ADMITS` (Logos compiled it);
  - `ICE`;
  - in the `refuse` tier only, `GEN_ACCEPTED_BY_RUSTC` (the template is not invalid after all).

`failures.ledger` lists every program that fails today. The gate is red in four cases:
- a failure that isn't in the ledger;
- a row whose program now passes (delete the row in the fixing commit);
- a row whose verdict changed;
- a row that names no program.

## Open clusters

None. P01, a by-value `self` moved out of a borrow through a bound, and P02, a `&mut` receiver place moved instead of reborrowed, closed with their fixing commits.

## Running

    tests/probe_exhaustive/probegen.py --tier full --jobs 32 --workdir /tmp/px --json /tmp/px.json
    tests/probe_exhaustive/probegen.py --emit rm_rmb_proj_ref                # both texts of one program

`LOGOSC`, `LOGOS_LIB_DIR` and `RUSTC` override the toolchain, as in dyn_exhaustive. When `build/` may be rebuilt during a run, measure a copy.

## The `rcv_*` family: declared receiver types (ADR 0057 G0)

`rcvgen.py` generates methods whose receiver is a declared type, `self: R[Self]`, and calls them at every receiver site. The oracle is rustc 1.98.1 with `RUSTC_BOOTSTRAP=1` and `#![feature(arbitrary_self_types, derive_coerce_pointee)]`. Logos accepts the attribute and ignores it (DIVERGENCES A5). The family has its own ledger, `rcv_failures.ledger`, and its own digests, `corpus.rcv_<tier>.sha256`. lt runs it as `logos_28_probe_exhaustive_rcv_{smoke,full,refuse}`. Program id: `rcv_<decl>_<wrap>_<site>_<shadow>_<ctx>`.

| axis | values |
|---|---|
| `decl` | `inh` (inherent), `trm` (trait method), `trd` (trait default body), `tsz` (`where Self: Sized`) |
| `wrap` | `box`, `rc`, `arc`, `pinm` (`Pin<&mut _>`), `pinb` (`Pin<Box<_>>`), `rbox` (`&Box`), `rrc` (`&Rc`), `bbox` (`Box<Box>`), `deref` (user `Deref`), `recv` (user `Receiver`), `hdl` (`#[derive(CoercePointee)]` with `Receiver`); invalid: `vec`, `di32` (`D<i32>`), `ptr` (`*const Self`), `tpar` (a method type parameter) |
| `site` | `own`, `ref` (`(&r).m()`), `boxed` (`Box<R[S]>`), `plain` (`S`), `dyn` (`R[dyn Tr]`), `gen` (`T: Tr`), `path` (`S::m(r)` / `Tr::m(r)`), `twice` |
| `shadow` | `none`; a same-named method on the wrapper by value (`sv`), by `&` (`sr`), by `&mut` (`sm`), as a trait method on a std wrapper and inherent on a user one; `st`, a trait method on a user wrapper |
| `ctx` | `conc` (in `main`), `gfn` (in a generic `fn go<U>`) |

- The full tier is the product after `redundant()` and `infeasible()`; smoke is all-pairs. `hdl` at `dyn` is infeasible until ADR 0055 R4p.
- The refuse tier has one template per rule: E0307 (two), E0801, E0658, E0053, E0034 (by value and by `&`), E0038 (no `DispatchFromDyn`; `&Box<Self>`), E0382, E0507, E0599 (a second receiver step; a plain value) and E0119. Each template's rustc code is written by hand in `NEG` and checked on every run.
- Valgrind, definite leaks included, runs on the `dyn` and `twice` cells that agree.
- A ledger row's third column is the row that closes it: ADR 0057 R1, R2, R3 or R4, or ADR 0055 R4p.
