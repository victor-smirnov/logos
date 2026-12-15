# `tests/visibility_exhaustive`: the visibility generator

A gate: `lt` runs it as `logos_30_visibility_{smoke,full}` (`run_gate.sh`). It is ADR 0054's R0: the census every later step of that ADR is measured against. The oracle is rustc 1.98.1 `--edition 2021`, run on the Rust twin of every program at every gate run: its verdict (compiles or not) is the expectation, and when both sides compile, stdout and exit code are compared (`dyngen.verdict_valid`). Nothing records what Logos "should" do.

The mapping (ADR 0054): a Logos package is a Rust module, a Logos module is a Rust crate. Each program is a library module (`m.module`, `--emit-module`, five packages `a`, `a.b`, `a.b.d`, `a.c`, `x`) and a consumer `main.logos` linked with `-l libvism.a`. The twin is `pub mod a { pub mod b { pub mod d {} } pub mod c {} } pub mod x {}` in one crate (`main.rs`), or that tree as a library crate `vlib` (`lib.rs`) read by `main.rs` with `--extern`. The harness helpers (`sh`, `ICE_PAT`, `TOOLCHAIN_PAT`, `pairwise`, the ledger) are `tests/dyn_exhaustive/dyngen.py`'s; the runner is this generator's own, since a program is several files.

## Axes (the grid)

| axis | values |
|---|---|
| kind | `fn`, struct literal, struct type, tuple ctor, `enum`, named field read / literal / pattern, tuple field read / ctor, method, associated fn, associated const, trait by UFCS or method call, trait implemented at the site, trait as a bound at the site, `const`, `static`, type alias, `extern "C"` fn; type privacy (ADR 0054 R4): a private type reached through a pub fn's result (`tpriv_method`) or as a generic argument (`tpriv_generic`), a private trait behind `Box<dyn>` (`tpriv_dyn`) |
| vis | private, `pub(self)`, `pub(super)`, `pub(in a)` (Rust `pub(in crate::a)`), `pub(crate)`, `pub` (`pub(module)` was an axis until ADR 0054 R1 deleted it, Q2) |
| site | `same` package `a.b`, `child` `a.b.d`, `parent` `a`, `sibling` `a.c`, `unrel` `x`, `other` module |
| form | `q` the item by a qualified path (`a.b::f()`, `a.b.T`), `g` bare after `use a.b;` (Rust: a glob `use crate::a::b::*;`) |

A kind has no `q` or no `g` form where the shape has none (a struct literal is bare only); `same` is bare only. That is 1428 programs. Values are distinct per kind (11, 12, ...), so stdout tells which item ran.

The 143 hand-written programs (`HAND`) are the deviations outside the grid: re-exports (`pub use` of a private / `pub(crate)` item, package re-export), globs (a private and a pub `f`, against a local `f`), `pub(in)` naming a non-ancestor or no path, visibility on a trait-impl item / variant / trait item, type privacy, a private type or bound in a pub signature, a grandchild reading a private item, `ab` vs `a` (prefix is not a child), private tuple field in a pattern, struct update past a private field, a `pub(crate)` field read from another module, `dyn` and `impl Trait` of a private trait (ADR 0054 R2); type privacy shapes (R4, x24..x35): a private-typed pub field, an alias in an annotation, a `None` argument, a closure result, a pattern binding, a generic fn's result, a method returning `&P`, and the controls that compile (another field, a whole value, a body-only use, an `impl Trait` result); restricted re-exports (R4 neighbour, x36..x47): `pub(crate|super|in a) use` of an item or a glob, read inside and outside the re-export's scope, and E0364 where it reaches wider than the item; the lints `private_interfaces` / `private_bounds` (R5, x48..x67): under `#[deny]` a pub fn's result or parameter, a pub field, an alias, a const, a trait method, an `impl Trait` result's bound, a fn bound and where clause, a supertrait, an inherent impl's header bound, a struct bound, and the controls that compile (a private fn, a private field, a `pub(crate)` fn of a `pub(crate)` type, a pub trait as the bound, a bound under `private_interfaces`, and the warn-level twins); a body checked where it is WRITTEN (class XDEF, y01..y38, 74 programs, every one compiles in rustc): an item of package `a.b` whose body names a.b's private items (field, fn, const, static, method, associated fn and const, struct literal, tuple field and ctor, type, trait, enum, closure, field pattern, alias) or a name the site also declares (`h`, `C`: the body's own wins), used from an unrelated package `x` (`_x`) and from another module (`_other`). The members: a trait's default method (generic or not, its body and its signature) and default associated const, an inherent and a trait-impl associated const's value (lowered, matched as a pattern, folded as an array length), and the controls that always agreed: a generic fn and method, a blanket impl, a const and a static, a default body whose `Self` is the site's private type (y38).

## Tiers

| tier | programs | how chosen | time (16 jobs, loaded machine) |
|---|---|---|---|
| `smoke` | 281 | greedy all-pairs over the grid (138) + the 143 hand-written | ~35 s |
| `full` | 1571 | the whole grid + the 143 hand-written | ~6 min |

rustc is run every time, not cached, as `logos_27`..`logos_29` do: the twin is three rustc invocations at most, under 1 s each, and a cache keyed by twin source would have to be keyed by the rustc binary too to stay an oracle.

## Refusal

A Logos program is refused when a compile exits non-zero OR prints any line matching `\berror\b`. The second test is a guard: `--emit-module` exits 0 and writes the archive when one of several files fails to parse (ADR 0054 §Out of scope). Once that fix lands, the guard can go (the verdicts must not change when it is dropped; re-run `full`).

## Classes (failures.ledger, R0: 358 rows; 335 once the `pub(module)` axis went; R1: 198; R2: 59 after fields, consts, aliases; 7 after traits; 6 after E0449; R3: 1; R4: 0)

| class | rows | what (ADR 0054 §Census) | closed by |
|---|---|---|---|
| V1 | 0 (65) | a restricted field (named, tuple, ctor, pattern, struct update) is `pub` | R2 (closed) |
| G_SELF | 0 (63) | `pub(self)` admitted at parent / sibling / unrelated | R1 (closed) |
| V5 | 0 (52) | a trait unchecked by UFCS, method call, bound | R2 (closed) |
| V4 | 0 (26) | associated const with `pub(self/super/in/crate)`: syntax error | R2 (closed) |
| G_CHILD_PRIV | 0 (28) | a child (or grandchild) refused a private item of an ancestor | R1 (closed) |
| V6 | 0 (26) | a type alias unchecked | R2 (closed) |
| G_IN | 0 (21) | `pub(in a)` admitted at an unrelated package | R1 (closed) |
| G_SUPER | 0 (21) | `pub(super)` admitted at an unrelated package | R1 (closed) |
| V2 | 0 (14) | tuple field with `pub(in a)`: syntax error | R2 (closed) |
| V3 | 0 (8) | private associated const admitted beyond its package | R2 (closed) |
| V7 | 0 (2) | `pub use` re-export of a private / `pub(crate)` item admitted | R3 (closed) |
| V8 | 0 (2) | `pub(in)` of a non-ancestor / no path admitted | R1 (closed) |
| V11 | 0 (2) | a glob of an invisible `f` makes `f` ambiguous | R3 (closed) |
| V12 | 0 (2) | a child's bare read of a private const / static: "undefined variable" | R1 (closed by the predicate) |
| V9 | 0 (1) | `pub fn` in a trait impl admitted (E0449) | R2 (closed) |
| V10 | 0 (1) | pub method of a private type reached through a pub fn (type privacy) | R4 (closed) |
| XDEF | 0 (53) | a default body or an associated const's value judged at the package that lowers it: 47 refused ("private to package 'a.b'"), 6 ran the site's own `h` / `C` (999) | `DefaultBodyScope` sets the package and module (closed) |
| DFLT_CLOSURE_ICE | 1 | `--emit-module` of a trait whose default body holds a closure, no impl of it in the module: ICE "writes LProgram state ... the LIR document does not carry" (`y14_dflt_closure_other`); no visibility class | open |
| PKG_REEXPORT | 0 (1) | `pub use a.b;` in `a.c`, then `a.c::h()` from another module: "cannot find type `c`". Not in the ADR's table: a qualified path through a package re-export (spec `module.use.pub-reexport` covers bare names only) | R3 (closed) |

`class_of` labels rows (grid: from the kind, the marker, the site and the message; hand-written: `HAND`); a row's class is compared, so a failure that changes class is drift. V13 (the two lints, R5) warns by default, which no verdict sees (`x16`, `x66`, `x67` agree by compiling); x48..x65 put the lint under `#[deny]`, which rustc's `-A warnings` leaves in force, so its verdict is compared. The warning's text is pinned by the fail fixtures `private_interfaces_warns`, `private_bounds_warns`, `private_interfaces_deny_fail`. V14 (containers) has no Rust twin; R2 pins it by the fail fixture `container_private_from_module_fail` (a `pub(crate)` container of the ctr_mod archive named by `typeof` from another module).

Grid alone, on logosc 0.131.0 (main eecee2cf6): agree 1088 (the census's 1060 + 28, below), over-accept 269, over-refuse 78 (29 by a privacy or name error, 49 by a syntax error). The census's "77 syntax" counted 28 programs that rustc refuses as well (a restricted associated const or tuple field read out of scope): by verdict they agree, so they are not rows.

## Running

    tests/visibility_exhaustive/visgen.py --tier full --jobs 16 --workdir /tmp/visx --json /tmp/visx.json
    tests/visibility_exhaustive/visgen.py --emit fn.self.parent.q     # every file of one program, both sides
    tests/visibility_exhaustive/visgen.py --tier full --write-ledger /tmp/rows   # rows of today's failures
