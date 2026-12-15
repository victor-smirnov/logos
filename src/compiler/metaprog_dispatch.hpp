// metaprog dispatch loop — JIT-fires #[derive_*] / handler hooks and
// processes item-position metacalls, splicing synthesised items into
// the asts vector. Shared between the user-facing main path
// (logosc <foo.logos>) and the stdlib build path (logosc --emit-module).
#pragma once

#include <cstddef>
#include <optional>
#include <set>
#include <tuple>
#include <string>
#include <unordered_set>
#include <vector>

#include <logos/writ/compat.hpp>  // writ::Writ (= Own<WritView>)
#include <logos/compiler/str_map.hpp>
#include <logos/compiler/unit_graph.hpp>  // UnitOrderFacts — the edge SOURCE

namespace logos::compiler {

// M5: forward decl — full type in sema.hpp.
class SemaCache;


// Per-emitted-doc provenance tracked when --dump-metaprog is on.
// Sized parallel to `asts` (sparse; entries stay nullopt for docs
// that weren't emitted by a metafn).
struct EmitProvenance {
    std::string  src_file;     // file containing the metacall/trigger site
    int          src_line = 0; // 1-based line; 0 = unknown
    std::string  callee_name;  // metacall callee, or hook fn name (for triggers)
    std::string  trigger;      // empty for `metacall`; #[derive_clone]→"derive_clone"
    std::string  target_name;  // for triggers: name of the annotated item
                               // (struct/fn/etc.); empty for `metacall`
    int          iter_seq = 0; // metaprog discovery-loop iteration (informational)
};

// Per-phase timing accumulator for --stats. Cumulative across all
// iterations of the metaprog dispatch loop + the metacall-thunk loop.
struct CompileStats {
    // Each entry is one slice of CPU work (in ms). Ordered chronologically
    // (caller-set order at sample time) so the summary can render a clean
    // breakdown. label is informational; value is wall-clock ms for the
    // slice it terminates. iter < 0 means "user-side / top-level" — used
    // for the final pipeline that's not inside a dispatch iteration.
    struct Sample {
        std::string label;
        int64_t     ms;
        int         iter;   // -1 = top-level, 0+ = metaprog iter index
        bool        count = false;   // `ms` holds a count, not a time
    };
    std::vector<Sample> samples;
    void add(std::string label, int64_t ms, int iter = -1) {
        samples.push_back({std::move(label), ms, iter});
    }
    void add_count(std::string label, int64_t n, int iter = -1) {
        samples.push_back({std::move(label), n, iter, true});
    }
};

struct MetaprogDispatchOpts {
    bool                     trace = false;
    std::string              dump_dir;       // --dump-metaprog: empty disables
    std::string              dump_filter;    // optional callee/file filter
    std::vector<std::string> archive_paths;  // .a files for JIT lookup (Mode B)
    // Optional output: when non-null + dump_dir non-empty, the dispatcher
    // appends provenance entries for each metaprog-emitted AST. Caller
    // owns the vector and reads it after dispatch returns.
    std::vector<std::optional<EmitProvenance>>* provenance_out = nullptr;
    // Phase 2-4: cfg flags propagated to every sema_lower call inside the
    // dispatch loop. Each entry is `feature=name` or a bare flag.
    std::vector<std::string> cfg_flags;
    // Symbols already provided by the JIT's archive_paths (and the final
    // link archives) — copy onto meta_prog.binary_symbols so mlir_gen
    // skips body emission for fns whose pre-baked impl is in those .a
    // files. Empty disables the skip (legacy behaviour).
    SharedStrSet binary_symbols;
    int opt_level = 0;   // SemaOptions::opt_level: the discovery pass fills the M5 bundle the final pass reuses
    // Source files whose functions the final pass does not borrow-check (an
    // emit-module's ast_only files): the round checks them.
    std::unordered_set<std::string> round_only_files;
    // Optional: when non-null, dispatch records its per-phase timings here.
    CompileStats* stats_out = nullptr;
    // M5: persistent sema cache shared across every sema_lower in this
    // compile session (metaprog iters + metacall iters + final). Caller
    // owns it; outlives all sema_lower invocations.
    SemaCache* sema_cache = nullptr;
    // Implicit prelude package injected into every non-binary user file that
    // doesn't carry `#![no_implicit_prelude]` (empty disables). Threaded into
    // the metaprog-mode sema_lower calls so unqualified prelude names resolve
    // during discovery the same way they do in the final pass.
    std::string implicit_prelude;
    // Module system: per-AST owning-module id, parallel to from_binary. A
    // pointer (not a copy) because metaprog hooks GROW asts mid-dispatch and
    // the dispatcher appends matching ids (stamped self_module_id) so the
    // discovery-pass mangle stays consistent with the final pass. Null disables
    // module-qualified mangling (legacy). self_module_id is the id stamped onto
    // hook-appended asts (they belong to the module being compiled).
    std::vector<std::string>* module_ids = nullptr;
    std::string               self_module_id;
    // UnitGraph §1.2: per-AST compile-unit key, parallel to module_ids. A
    // POINTER for the same reason module_ids is: hooks GROW asts mid-dispatch
    // and the dispatcher must append the key the emitter declared. Null
    // disables unit attribution (every fn lands in Common — the pre-arc
    // behaviour, which is why slice 1 changes nothing).
    std::vector<std::string>* ast_unit_key = nullptr;
    // SemaOptions::ast_home, GROWN here: a doc a handler emits for a
    // block-local target gets that target's home. Null disables.
    std::vector<std::string>* ast_home = nullptr;
    // UnitGraph §1.4: WHERE THE ORDER EDGES COME FROM. metacall_sites is a
    // WORKLIST this loop drains — a case-1 site exists only in the round that
    // dispatched it, and the final post-sema program has none. Handing the
    // accumulator in is how the facts survive the drain. Null = the caller
    // does not build a unit graph; a caller that DOES and forgets this gets an
    // order marked unestablished (total order), never a silent "no edges".
    logos::compiler::UnitOrderFacts* order_facts = nullptr;
    // §3/§B-coex: module canonical-NAME → id, for resolving `use pkg from <name>`
    // during the discovery passes (else cross-module same-name types mis-resolve).
    std::unordered_map<std::string, std::string> module_name_to_id;
    // Module id -> the prelude its archived files were resolved in (the
    // archive's `@prelude`). Files compiled in this run use implicit_prelude.
    std::unordered_map<std::string, std::string> module_prelude;
    // The (ast, item, trigger) targets whose handler has already run. A round
    // that re-collects every ast (a deferral retry, a re-entered dispatch after
    // a factory or plan drain) sees the same annotations again; a target fires
    // ONCE. Caller-owned so it spans every dispatch over the same asts; null =
    // this call's own set.
    std::set<std::tuple<size_t, uint32_t, std::string>>* fired_targets = nullptr;
};

// Run the metaprog discovery loop:
//   - sema_lower in metaprog_mode (entry-file fn bodies skipped)
//   - JIT-invoke each #[derive_*]/metaprog-handler trigger; hooks may
//     append items to `asts` via logos_emit_item_blob_subst
//   - process item-position metacall thunks (`metacall foo();` items)
//   - iterate until no new emissions, capped at 16
//
// Returns 0 on success, !=0 on failure (diagnostics printed to stderr).
//
// Sets g_asts/g_filenames/g_from_binary/g_user_root_idx/g_emit_seen/
// g_any_emitted/g_metaprog_diags/g_ast_provenance globals from the
// args; restores prior values on exit. Caller need only own the
// asts/filenames/from_binary vectors (which may grow).
int run_metaprog_dispatch(
    std::vector<writ::Writ>& asts,
    std::vector<std::string>&    filenames,
    std::vector<bool>&           from_binary,
    std::size_t                  entry_ast_idx,
    const MetaprogDispatchOpts&  opts);

} // namespace logos::compiler
