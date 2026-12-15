// compile_pipeline — shared lowering tail used by main.cpp + emit_module.cpp.
// Takes a mono'd + borrow-checked LProgram and drives:
//
//   LProgram → mlir_gen → MLIR→LLVM lowering → opt → object file
//
// Pre-pass divergences (metacall-thunk-drop, per-file
// filter, etc.) stay with the caller; the helper just covers the MLIR/LLVM
// stretch that was duplicated character-for-character between the two
// pipelines.
#pragma once

#include <logos/compiler/lir.hpp>

#include <algorithm>
#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace llvm { class Module; }
namespace mlir { class ModuleOp; }

namespace logos::compiler {

// MLIR's per-context thread pool (hardware_concurrency threads, a task and two
// gettid syscalls per function) only when LOGOS_MLIR_THREADS is set: a
// compile is one of many running at once — the test corpus runs 32 — and the
// pools oversubscribed the box.
bool mlir_multithreading();

// The threads of a module compile (ADR 0049): half the hardware threads, the
// measured knee, or LOGOS_EMIT_WORKERS=<w>. Codegen units and the borrow check
// share it; no output depends on it. Under an inherited jobserver the pool is the
// bound and the ceiling is the hardware threads (ADR 0051 D3).
int knee_workers();
// The machine's physical cores (ADR 0051 Rn+1: the default codegen-unit count at -O1+);
// hardware threads when the OS does not say.
int physical_cores();
int emit_workers();

// f(0..n-1) on up to `workers` threads; each index runs once, on one thread. The
// calling thread runs on the process's own token; each other thread starts when it
// gets a jobserver token and gives it back when it finds no work (ADR 0051 D3).
void on_pool_impl(int n, int workers, const std::function<void(int)>& f);
template <class F> void on_pool(int n, int workers, F&& f) {
    on_pool_impl(n, workers, std::function<void(int)>(std::forward<F>(f)));
}

struct LowerEmitOpts {
    int  opt_level         = 0;     // 0 = no opt-pipeline, 1..3 → O1/O2/O3
    bool function_sections = true;  // per-fn / per-data sections (--gc-sections)
    bool debug_info        = false; // -g: emit DWARF (line tables, subprograms,
                                    // locals, types) via MLIR LLVM-dialect DI attrs.
    std::string source_path;        // primary input path → DWARF compile-unit file.
    bool emit_mlir         = false; // print MLIR text to stdout, return 0
    bool emit_llvm         = false; // print LLVM IR to stdout, return 0 (PRE-opt)
    bool emit_llvm_opt     = false; // print LLVM IR to stdout AFTER the opt
                                    // pipeline (honors opt_level), then return 0
    bool overflow_checks   = true;  // trap on int +/-/* overflow; false = wrapping
                                    // (`-C overflow-checks=off`, vectorizable arith)
    bool rtti              = true;  // `-C rtti=off` (ADR 0060 R9): the unit registers no type document and
                                    // its vtables carry none; explicit `<type:T>` / type_of values remain
    std::string target_cpu = "native"; // backend CPU (`-C target-cpu=`): the host CPU by
                                    // default; "generic" = the portable x86-64 baseline
    // When set, the LLVM module is moved into *jit_module_out instead of
    // being emitted as an object file — caller (main.cpp --jit) takes
    // ownership and drives JIT compilation themselves. Bypasses the whole
    // target-machine + object-emission tail.
    std::unique_ptr<llvm::Module>* jit_module_out = nullptr;
    // --dump-metaprog snapshots: when non-empty, write _global_post_mono.mlir
    // and _global_post_mlirgen.ll under this dir.
    std::string dump_metaprog_dir;
    // Emit only the bodies of codegen unit `shard_index` of `shard_count` (a
    // hash of the link name); the others are declarations. < 0 = every body.
    int shard_index = -1;
    int shard_count = 1;
    // When set, receives the symbols the lowered module defines before any
    // optimisation (ADR 0049 R3 P1): in defined_out every non-local definition
    // the optimiser keeps; in discardable_out a linkonce variable (a constant each
    // user re-emits), which it may drop.
    std::vector<std::string>* defined_out = nullptr;
    std::vector<std::string>* discardable_out = nullptr;
};

// Resolve `-C target-cpu=` to the concrete backend CPU name: "" → the host,
// "native" → the host CPU (llvm::sys::getHostCPUName). SINGLE SOURCE for both
// the TargetMachine construction and codegen-time feature decisions — the two
// must never diverge (mlir_gen emitting an instruction ISel then rejects).
std::string resolve_target_cpu(const std::string& target_cpu);

// Whether the resolved target CPU enables BMI2 (hardware pdep/pext).
// "generic" (the portable x86-64 SSE2 baseline) → false. Feeds mlir_gen's
// pdep_u64/pext_u64 lowering choice: inline llvm.x86.bmi.* vs rt-fallback call.
bool target_cpu_has_bmi2(const std::string& target_cpu);

// MLIR (func/arith/scf/cf/llvm) → the LLVM dialect: the ONE lowering every
// pipeline runs — the object build, the metaprog round and the metacall JIT.
// Unreachable blocks are erased first: the dialect conversion visits a
// region's blocks in dominance order, so a block with no predecessors keeps
// its `cf.br` / `arith.constant` unconverted and LLVM-IR translation refuses
// it. Then each placeholder vtable gets its initializer from the module's
// `logos.vtable_specs`, so a JIT'd module dispatches as an object does.
// False on a failed pass.
bool lower_mlir_to_llvm_dialect(mlir::ModuleOp module);

// The BACKEND's data layout for the resolved target, as an LLVM datalayout
// string. SINGLE SOURCE for "how many bytes does a value occupy": mlir-gen
// attaches it to the MLIR module (dlti.dl_spec + llvm.data_layout) so that
// `mlir::DataLayout` answers with the SAME numbers ISel will use.
//
// Without it MLIR falls back to `getDefaultABIAlignment`, whose integer rule is
// `width < 64 ? PowerOf2Ceil(bytes) : 4` — i64/i128 get ABI ALIGNMENT 4, so
// `{i32, i64}` sized 12 instead of 16 and every value copy of such a struct
// dropped its last 4 bytes. Returns "" if the target cannot be looked up (the
// caller then leaves the module unannotated, as before).
std::string target_data_layout_string(const std::string& target_cpu);

// Lowers prog → object file at `output_path`. On --jit, returns the JIT'd
// main()'s exit code instead. Returns 0 on success / non-zero on failure.
//
// Caller invariants:
//   - prog has been mono'd + borrow-checked
//   - prog.binary_symbols set as needed (per-file mode, link from archives)
//   - prog.functions cleaned (e.g. metacall thunks removed if undesired)
int lower_and_emit_object(
    lir::LProgram&     prog,
    const std::string& output_path,
    const LowerEmitOpts& opts);

// ADR 0049 R1: prog as out_paths.size() codegen units with ThinLTO across them,
// one object per unit, on `workers` threads. The objects depend on prog, opts,
// module_id and the unit count only. Every external symbol stays external and
// defined; only locals an import reaches are promoted (hidden, `.llvm.<hash>`).
// ADR 0049 R3: in two halves. lower_codegen_units runs mlir_gen per unit and keeps
// the unoptimised LLVM modules (the exported symbols are known then); with
// jit_paths it also emits each unit at -O0, the JIT object a dependent's
// metaprograms run before this module's codegen ends. finish_codegen_units
// optimises the kept modules into out_paths and never reads prog.
struct LoweredUnits;
struct LoweredUnitsDeleter { void operator()(LoweredUnits*) const; };
using LoweredUnitsPtr = std::unique_ptr<LoweredUnits, LoweredUnitsDeleter>;
LoweredUnitsPtr lower_codegen_units(
    lir::LProgram&                  prog,
    const std::vector<std::string>& out_paths,
    const LowerEmitOpts&            opts,
    const std::string&              module_id,
    int                             workers,
    const std::vector<std::string>& jit_paths);
int finish_codegen_units(LoweredUnits& units);

} // namespace logos::compiler
