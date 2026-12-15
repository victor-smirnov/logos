# bench/

Runtime benchmarks. Each program is either **live** or **stale**.

- **Live**: compiles and runs at HEAD. The gate `logos_09_bench_compiles`
  (`tests/logos/bench_compiles_gate.sh`) compiles each one and checks its output.
- **Stale**: left broken on purpose. Its source is kept unchanged as a record. The
  gate skips it by name, and the list in the gate must equal the table below.

**Cut-off.** A bench is stale if it has been broken for more than a month and nobody
has used it since. A bench is live if an open ADR step names it or it was used in
the last month. That covers `parity/` and `deem_point_get/`, which ADR 0049 R1
used .

A new `.logos` file under `bench/` turns the gate red until it is added to one of
the two lists.

## Live

| bench | how to run | gate check |
|---|---|---|
| `parity/*.logos` (12 programs, each with a `.rs` twin) | `parity/run.sh` (perf, rustc) | compiled `-O2 -C overflow-checks=off`; stdout at R=3 equals the value its rustc twin prints |
| `deem_point_get/{btree,memoria}.logos` | `deem_point_get/run.sh` (callgrind) | modes 0, 1 and 2 compiled `-O2`; each exits 0 (the program checks its own sum) |

Fixed (branch `bench-rot`). These breaks were all intended language
or stdlib changes; none was a compiler regression:

| bench | broke at | class | fix |
|---|---|---|---|
| parity arith, dot, fannkuch, knuc, nbody, revcomp, spectral, structsum | da9488a41: built-ins count in `usize`, so an array index must be a `usize` | (a) | `a[i as usize]`, as in the Rust twins; nbody's loop counters are `usize`, as in its twin's `for i in 0..5` |
| parity fnv | da9488a41: `.len()` returns `usize` | (a) | `buf.len() as i64` |
| parity knuc | d6e321c68: a method call does not autoderef a raw pointer; 00018832d: `HashMap::get_or_insert` was renamed to `get_or_insert_ptr` | (a) and (b) | `m.entry(code).or_insert(0)`, which is the Rust twin's code and also probes once |
| parity nbody | 9b4c7cd84: an unsized `str` local is E0277 | (a) | `let f: &str` |
| deem_point_get btree, memoria | da9488a41: `Vec::len` / `get` take and return `usize` | (a) | `1usize`, `0usize` |
| deem_point_get memoria | ace6e5606: `unused_must_use` is an error (DIVERGENCES A19) | (a) | `let _ = led.insert(..)` |

The parity programs print the kernel's result. Before this change they returned
`result & 1` as the exit code, which is too weak to compare against the Rust twin.

## Stale

Each was checked at HEAD 2279c496d. In every case the first break was a removed or
renamed package. The module loader has treated a missing package as fatal since
55292f4f8. None of these is a compiler regression. With the imports
renamed, the remaining errors are all intended language changes, listed below.

| bench | broke at | class and cause | behind the first break |
|---|---|---|---|
| `http_hello.logos` | 809df5cf8 / ccf612c3b | (b) `std.lang.text` was split into `logos.lang.str` + `logos.mem.string`; `std.collections.vec` became `logos.mem.collections.vec` | (a) d6e321c68: `buf.push` on a `*mut Vec<u8>`; (a) da9488a41: an `i64` array index |
| `http_hello_mt.logos` |, as above; f326b26d4 | (b) as above, and `logos.mem.mem` became `logos.lang.mem` | (a) d6e321c68, as above |
| `garden/origin.logos` |, as above | (b) as above | (a) 9b4c7cd84: a `str` parameter |
| `mpsc_stress.logos` | f326b26d4 | (b) `logos.mem.mem` became `logos.lang.mem` | none: with `use logos.lang.mem;` it compiles and exits 0 |
| `persistent_map_bench.logos` | and, as above; 320c739c6 | (b) `logos.std.data.persistent.map` was absorbed into Deem (ADR 0017) and moved to the lcm tier in 756ea4c1d; `logos.mem.hermes.fabric` moved to lang | no drop-in replacement. The nearest is Memoria's ordered map (`logos.mem.bt.map`, as used by `deem_point_get/memoria.logos`) |
| `make.sh` | b390a9958 | it calls `build/src/compiler/logosc` with `build/stdlib_bin`; the archives moved to `build/lib/logos` | it builds the four stale programs above |
| `run.sh` | with `make.sh` | it drives `bin/http_hello` | |
| `rust_hyper/` | not a Logos program | the Rust/hyper twin of `http_hello`; it needs crates.io and is not built here | |

Nothing compiled `bench/`, so no gate caught any of these breaks. Several
corpus-wide migrations rewrote these files as text and never compiled the result.
For example, edbf6506a (`unsafe fn main`) edited the HTTP programs
five months after they had stopped compiling.
