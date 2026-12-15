
#pragma once
#include "module_manifest.hpp"
#include <string>
#include <utility>
#include <vector>

namespace logos::compiler {

namespace lir { struct LProgram; }

struct EmitModuleOptions {
    // --stats. It used to be accepted and silently ignored on this path (main
    // returns at the --emit-module branch, long before the stats block), so the
    // ONE build that takes minutes had no phase breakdown at all.
    bool stats = false;
    // --pipeline <meta>: ADR 0049 R3. Write the metadata archive (.wr0, .pkgi, .imp,
    // .symx, .abi-*, the -O0 JIT objects) at <meta> before codegen, then detach:
    // the process exits 0 and a forked child finishes the archive.
    std::string pipeline_meta;
    // --notify (ADR 0051 D5 a, under lforge): no fork; print `logosc: artifact metadata
    // <meta>` on stdout once it is in place, then finish the archive in this process.
    bool pipeline_notify = false;
    // -C codegen-units=N (ADR 0051 Rn+1): beats LOGOS_EMIT_SHARDS; 0 = not given.
    int codegen_units = 0;

    std::vector<std::string> extra_search_paths;  // -I flags: source dirs
    std::vector<std::string> lib_dirs;            // -L, then the stdlib dir: by-name archive lookup only
    std::vector<std::pair<std::string, std::string>> externs;  // --extern NAME=PATH
    bool emit_mlir = false;
    bool emit_llvm = false;
    // --emit-docs: in addition to the normal module artifacts, walk the post-sema
    // decl views and write <output_path>.docwr — a Writ-SDN container of
    // documentation facts (items + impl edges) that `lforge doc` loads as a Deem
    // EDB. Sibling of the .abi-layout member; reads the `.doc()` accessors that
    // sema already populates from /// //! /** */ comments (ADR 0014).
    bool emit_docs = false;
    // --emit-units: write <output_path>.units — the UnitGraph as Writ-SDN
    // (nodes, order edges with provenance, SCC ids, levels, the order the
    // driver actually walked, and a census). The graph is BUILT regardless;
    // this only decides whether it is written where a gate can read it, and it
    // changes no compilation decision.
    bool emit_units = false;
    // ⚠ The PATH was missing, so `--emit-units=<path>` was accepted on the
    // command line and then silently ignored on this route: only the bool
    // crossed the boundary and the sidecar always landed at
    // "<output_path>.units". Measured: `--emit-units=.../mem.units.sdn`
    // produced `det.A.a.units`. A flag parsed and dropped is worse than an
    // absent one — it answers "I wrote it where you asked" with silence.
    // Empty + emit_units → the derived "<output_path>.units" default.
    std::string emit_units_path;
    // Per-file emit mode (B1.7). When non-empty, emit_module produces only
    // the artifacts for THIS source file:
    //   <output_path>.o       — object code with body emission filtered to
    //                           items whose lir::LFunction.source_file
    //                           matches this path; all other fns become
    //                           forward-decls so the linker can resolve
    //                           them later from sibling per-file objects.
    //   <output_path>.writ0 — binary AST containing only this file.
    // No `ar` step is run. The orchestrator (lforge) parallelises N such
    // invocations and merges their outputs into the final library archive.
    std::string only_file;

    // External archives whose .writ0 modules should be loaded so `use
    // <pkg>;` statements in this module can resolve symbols from other
    // already-built lforge projects (B3 transitive deps).
    std::vector<std::string> extra_lib_files;

    // LLVM optimization level (-O0..-O3) for the emitted package object(s).
    // 0 = skip the opt pipeline (fast build, unoptimized code). Threaded down
    // to the shared lowering tail so `logosc -O2 --emit-module` actually
    // optimizes package/library code (without this the package path is always
    // unoptimized regardless of -O, while the single-file `-c` path optimizes).
    int opt_level = 0;

    // Trap on integer +/-/* overflow (default) vs wrapping (`-C overflow-checks=off`).
    // Threaded to the lowering tail so package/stdlib arithmetic honors the policy.
    bool overflow_checks = true;

    // `-C rtti=off` (ADR 0060 R9): the archive's units register no type document; its vtables carry none.
    bool rtti = true;

    // Backend target CPU (`-C target-cpu=`); "native" = host CPU (AVX…).
    std::string target_cpu = "generic";
};

// Build a binary module (.a archive) from a module manifest.
// Returns true on success.
bool emit_module(const ModuleManifest& manifest,
                 const std::string& output_path,
                 const EmitModuleOptions& opts);

// ADR 0046 R0c: the `.symx` symbol index, then the `.dig` record over the
// finished archive at `path` (it covers `.symx`), as members `<stem>.symx` and
// `<stem>.dig` (replaced, or appended); both are then checked. `--seal-archive`
// runs it over an archive another tool assembled (lforge's `ar`).
// `exports` are the names `.symx` holds (ADR 0049 R3 P1); without them, the armap's.
// ADR 0049 R3 (P6). The child of a pipelined --emit-module records its result;
// --wait-archive waits for that child (the edge that produces the archive) and
// returns its result, printing its output.
void pipeline_finish(bool ok);
int wait_archive(const std::string& archive, const std::string& meta);

bool seal_archive(const std::string& path, const std::string& stem,
                  const std::vector<std::string>* exports = nullptr);

} // namespace logos::compiler
