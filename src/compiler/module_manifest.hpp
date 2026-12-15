// Logos project — module manifest parser for `logosc --emit-module`.

#pragma once
#include <string>
#include <string_view>
#include <vector>
#include <optional>

namespace logos::compiler {

// Parsed logos.module manifest.
struct ModuleManifest {
    std::string name;      // e.g. "stdlogos" — CANONICAL module name (human-facing
                           //   identity; what consumers write in `use … from <name>`).
                           //   Unique within a project's declared module set.
    std::string version;   // e.g. "0.1"

    // Module IDENTIFIER — the token baked into symbol mangling so same-named
    // packages from different modules (or versions) don't collide. DISTINCT
    // from `name`: `name` is the human handle, `id` is the mangle key.
    //   - explicit (`id <value>` directive): a stable, location-independent ID;
    //     REQUIRED for binary-distributed modules (a published, stable ABI).
    //   - empty: derived as a hash of the module's target install path (see
    //     module_effective_id). Fine for source distribution, where the whole
    //     artifact is compiled coherently against one known install layout.
    std::string id;

    std::string root;      // directory containing .logos files (relative or absolute)
    std::vector<std::string> depends;  // other module names (for future use)
    std::vector<std::string> excludes; // path-prefixes to drop from the archive entirely (no .o, no .writ0)
    std::vector<std::string> ast_only; // path-prefixes included as .writ0 only — codegen skipped (host-extern bodies invalid for user link)

    // Multi-arena IR Phase 6 — hybrid lazy mode.
    //
    // eager (default): emit_module runs full sema+mono+codegen, writes
    //   NAME.o + .writ0 (with parsed AST + LIR blob). Consumer-side
    //   compile uses pre-built .o for linking and the LIR blob for
    //   cross-arena generic instantiation (Phase 5.B).
    //
    // lazy: emit_module writes ONLY .writ0 with parsed AST. No .o, no
    //   LIR blob, no exports trailer. Consumer-side sema loads the AST
    //   and lowers any referenced items into the consumer's own arena
    //   on demand (item bodies become user-code-equivalent in the
    //   consumer's emit). Smaller archive; per-consumer compile cost
    //   trade-off for libraries with many items but sparse consumer
    //   reference patterns.
    //
    // Manifest directive: `lowering eager` / `lowering lazy`.
    bool lazy = false;

    // Three-layer split (Phase 3) — `tier` and `prelude` directives.
    //
    // tier: declares the availability tier of this module.
    //   "lang" → no-alloc, no-OS. Loads only against logos.lang.*.
    //   "mem"  → heap, no-OS. Loads against lang + mem.
    //   "std"  → full (default). Loads against all three.
    // Empty string means "tier not declared" (legacy behaviour — module
    // sees whatever's on the search path, no enforcement). Phase 6.A wires
    // sema enforcement; Phase 3 stores the value only.
    std::string tier;
    // ADR 0050: `group <g>` makes this module a member of the stdlib group
    // logos-<g> (and sets tier g). Empty for a module that is not a member.
    std::string group;

    // prelude: dotted package name to inject as implicit `use <pkg>;` at
    // the head of every file in this module that doesn't carry
    // `#![no_implicit_prelude]`. ABSENT (empty) means the tier's default —
    // logos.lang.prelude for tier lang, logos.mem.prelude for mem and lcm,
    // logos.std.prelude otherwise — as a Rust crate gets core's or std's.
    // `prelude none` parses to "-": no prelude at all, written down on purpose.
    std::string prelude;
    // The package to inject, with the default and the opt-out applied.
    std::string effective_prelude() const {
        if (prelude == "-") return {};
        if (!prelude.empty()) return prelude;
        if (tier == "lang") return "logos.lang.prelude";
        if (tier == "mem" || tier == "lcm") return "logos.mem.prelude";
        return "logos.std.prelude";
    }
};

// Parse a logos.module manifest file.  Returns nullopt + message on error.
std::optional<ModuleManifest> parse_module_manifest(const std::string& path,
                                                    std::string& err_out);

// Effective module identifier used in symbol mangling: the explicit manifest
// `id` if set, otherwise a short stable hash derived from `target_path` (the
// path the module's compiled `.a` is destined for). `target_path` is ignored
// when an explicit id is present. The result is a mangle-legal token
// ([A-Za-z0-9_]).
// ADR 0050: a group's rank, lang < mem < lcm < std; -1 for anything else.
int group_rank(std::string_view g);

std::string module_effective_id(const ModuleManifest& m,
                                std::string_view target_path);

} // namespace logos::compiler
