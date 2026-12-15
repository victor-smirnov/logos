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
