// Logos project — https://github.com/victor-smirnov/logos
//
// Module loader — resolves `use` declarations by finding and parsing
// dependent .logos files on disk.

#pragma once
#include <span>

#include <logos/writ/compat.hpp>
#include <logos/compiler/str_map.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace logos::compiler {

// Parsed module: source path + Writ AST.
struct ParsedModule {
    std::string    path;
    std::string    package;               // dotted package name (e.g. "std.io"); may be empty
    writ::Writ ast;
    bool           from_binary_module = false;  // loaded from a .writ0 in a .a archive

    // Owning MODULE identity (the unit of distribution this file belongs to).
    // module_id is the mangle key (module_manifest.module_effective_id);
    // module_name is the canonical human handle. For binary modules both come
    // from the archive's `@module` .pkgi header; for the module currently being
    // compiled, emit_module stamps them from the manifest. Empty for a plain
    // user program (no module → no module-qualified mangling).
    std::string    module_id;
    std::string    module_name;

    // Phase 6 (multi-arena IR): lazy-mode archive. When true, the consumer
    // must lower this module's items locally (sema/mono/mlir-gen treats
    // them as user code) even though they came from a binary archive —
    // because the lazy archive ships only the parsed AST, no .o text, no
    // LIR blob. Default false (eager — current behaviour).
    bool           is_lazy = false;

    // The prelude the module's files were resolved in (its manifest's
    // `prelude`), read from the archive's `@prelude` .pkgi line. A name in an
    // archived file must resolve in the scope it was compiled in.
    std::string    prelude;
};

// M3: stdlib exports payload carried in the .writ0 v3 trailer.
// Populated by emit_module from the post-sema LProgram before mono runs;
// future mono-side hookup will use it to skip iterating in_.structs/enums/
// functions for stdlib content and instead seed templates_/struct_templates_/
// enum_templates_ directly. For now it's a name catalog only — entries here
// are precisely the items whose type_params is non-empty in sema's output.
//
// Trailer format (inside the u64-prefixed exports section of the .writ0):
//   u16 trailer_version    // 1 = templates only; 2 = +blanket/concrete impls
//   u16 reserved (0)
//   u32 num_struct_templates
//   for each: u32 pkg_len, pkg bytes, u32 name_len, name bytes
//   u32 num_enum_templates
//   for each: u32 pkg_len, pkg bytes, u32 name_len, name bytes
//   u32 num_fn_templates
//   for each: u32 name_len, name bytes (already pkg-mangled)
//   // v2 additions (absent in v1):
//   u32 num_blanket_impls
//   for each:
//     u32 trait_len, trait bytes
//     u32 bound_len, bound bytes
//     u32 num_extra_bounds
//     for each: u32 b_len, b bytes
//   u32 num_concrete_impls
//   for each:
//     u32 trait_len, trait bytes
//     u32 target_len, target bytes
//   // v3 additions (absent in v1/v2): G156-1 all-nominal-decls
//   u32 num_all_struct_decls
//   for each: u32 pkg_len, pkg bytes, u32 name_len, name bytes
//   u32 num_all_enum_decls
//   for each: u32 pkg_len, pkg bytes, u32 name_len, name bytes
//
// Forward-compat: v3 readers that don't know about a future trailer_version
// must skip the section (the outer u64-length prefix lets them do so). The
// in-trailer fields are read top-down: a v2 reader against a v3 trailer
// reads through the v2 fields and stops (outer length prefix bounds the
// scan).
struct StdlibExports {
    // (pkg, name) — pkg may be empty for items without a package decl
    std::vector<std::pair<std::string, std::string>> struct_templates;
    std::vector<std::pair<std::string, std::string>> enum_templates;
    // G156-1 (trailer v3): ALL exported nominal declarations (struct + enum,
    // plain AND generic) as (pkg, name). struct_templates/enum_templates above
    // are the generic SUBSET (for mono's fast-path); these carry every exported
    // nominal so a higher tier's ambiguity universe can see a lower archive's
    // plain-struct decls (e.g. mem.bt.memstore.DirEntry) that are otherwise
    // invisible when the dep module is loaded lazily. Consumed by sema's
    // ambiguous-type-name set. Empty for v1/v2 archives.
    std::vector<std::pair<std::string, std::string>> all_struct_decls;
    std::vector<std::pair<std::string, std::string>> all_enum_decls;
    // Mangled name (already pkg-qualified per the unconditional-mangling epic).
    std::vector<std::string> fn_templates;
    // v2: blanket impls — `impl<T: Bound + Extra...> Trait for T`.
    // target_type is always the typevar by definition.
    struct BlanketImpl {
        std::string trait_name;
        std::string bound_trait;            // primary bound; "" for unbounded
        std::vector<std::string> extra_bounds;
    };
    std::vector<BlanketImpl> blanket_impls;
    // v2: concrete impls — `impl Trait for Target`. Negative impls + DST
    // target patterns are dropped (catalog is for fast-path lookups only).
    struct ConcreteImpl {
        std::string trait_name;
        std::string target_type;
    };
    std::vector<ConcreteImpl> concrete_impls;
};

// Decode the exports trailer from a .writ0 blob. Returns empty exports on
// v2 archives or when the trailer is absent/zero-length. Returns nullopt on
// a malformed trailer (caller should treat that as a fatal load error).
struct StdlibExportsOpt {
    bool present = false;
    StdlibExports value;
};
StdlibExportsOpt extract_writ0_exports(std::span<const uint8_t> data,
                                          const std::string& archive_path);

// M3 step 3: extract + merge StdlibExports across a set of archive paths.
// For each archive, reads its .writ0 member(s) and unions any present
// exports trailer into the result. Archives without a v3 trailer (e.g.
// non-stdlib libraries that haven't been re-emitted) contribute nothing.
// Order is preserved as given; later archives win on duplicate fn_templates
// (rare — only happens if a project redefines a stdlib mangled symbol).
StdlibExports load_archive_exports(const std::vector<std::string>& archive_paths);
// ADR 0046 R3: the catalog of a compile's archives, read on its first use.
class LazyStdlibExports {
    std::vector<std::string> paths_;
    mutable std::optional<StdlibExports> v_;
public:
    explicit LazyStdlibExports(std::vector<std::string> paths) : paths_(std::move(paths)) {}
    const StdlibExports& get() const {
        if (!v_) v_ = load_archive_exports(paths_);
        return *v_;
    }
};

// M4 step 1: extract the raw LIR-mirror blob from a .writ0 v3 archive.
// Returns the bytes as written by emit_module (a complete Writ arena
// segment — load via writ::from_bytes_copy to wrap as a Writ view).
// Returns empty for v2 archives, archives without the lir_blob section
// (M3-era writes), or zero-length blobs. Returns nullopt on truncation.
struct LirBlobOpt {
    bool present = false;
    std::span<const uint8_t> bytes;   // a view into the archive image
};
// Where the payload of an archive's one member ending in `member_suffix`
// (inside its ELF `section`) starts in the file; -1 when not exactly one.
int64_t archive_member_payload_offset(const std::string& archive_path, const std::string& member_suffix,
                                      const char* section);
// ADR 0046 D4 (amended by ADR 0049 R3 P2). The digest an archive's `.dig` member carries:
// SHA-256 over the SHA-256s of its metadata, each kind in member order: every `.wr0`
// payload without its placement pads, then `.pkgi`, `.imp` and `.symx`. The objects are
// not covered (as rustc's SVH). Empty without a `.wr0`, a malformed one, or with two of
// another kind (an archive of `--only-file` outputs has a `.wr0` per file).
std::string archive_metadata_digest(std::span<const uint8_t> archive);
// ADR 0046 R0c. The `.dig` payload of a finished archive: magic, that digest, and a
// checksum per 4 KiB of each checked member; empty without the metadata members.
std::string archive_digest_record(std::span<const uint8_t> archive);
// The checked members of `a` and `b` (all of `.dig`'s input) are equal byte for byte, in
// order: `archive_digest_record` then answers the same for both, without a hash.
bool same_checked_members(std::span<const uint8_t> a, std::span<const uint8_t> b);
// ADR 0046 D4. `module` names the archive at `path` for this compile, with its
// digest (hex; empty without a `.dig`). A dependent's recorded digest must equal
// it: a user error otherwise, checked now or when `dep` binds.
void bind_archive_digest(const std::string& module, const std::string& path);
std::string bound_archive_digest(const std::string& module);
void expect_archive_digest(const std::string& dependent, const std::string& dep, std::string_view digest);
// ADR 0046 R2. The symbols an archive defines for the linker, looked up in place
// through its `.symx` member (hashed from its symbol index once otherwise). Lives
// as long as the process.
const SymbolIndex* archive_symbol_index(const std::string& archive_path);
// The `.symx` payload over `names` (ADR 0049 R3 P1: the exported symbols, known before
// codegen); the names of an archive's armap; whether its `.symx` holds exactly `names`.
std::string build_symbol_index(std::vector<std::string> names);
std::vector<std::string> armap_names(std::span<const uint8_t> archive, const std::string& path);
bool symbol_index_answers(std::span<const uint8_t> archive, const std::string& path,
                          const std::vector<std::string>& names);
// Whether a candidate archive's symbols may stand in for bodies: the loader bound
// it, it is in the stdlib directory, or it is native (no `.pkgi`).
// ADR 0046 R4: the first `<dirs>/<file_name>` that is a file, canonical; "" if none.
std::string find_library_file(const std::string& file_name, const std::vector<std::string>& dirs);
// ADR 0046 R5: `--extern NAME=PATH` binds module NAME to PATH; it is never searched.
void set_extern_libraries(std::vector<std::pair<std::string, std::string>> externs);
// Module `name`'s archive: its --extern path, else the first `<dirs>/lib<name>.a`; "" if none.
std::string find_library(const std::string& name, const std::vector<std::string>& dirs);
// ADR 0050 D3: NAME's (module, archive)s: a group's members, else NAME itself.
std::vector<std::pair<std::string, std::string>>
resolve_library(const std::string& name, const std::vector<std::string>& dirs);
// ADR 0056 D3: a source file this process parsed defines a `#[global_allocator]`.
bool parsed_global_allocator();
// The `#[global_allocator] static <name>` at <line> was expanded at parse (its shims exist).
bool global_allocator_expanded(std::string_view name, uint32_t line);
// A module-level `#[global_allocator] static <name>` (no cfg) an EXPANSION produced, at <line> of its
// doc: records it as expanded and returns the four shims, for the expansion to emit beside it — empty
// when an unguarded set already exists (two live allocators: sema refuses), nullopt (not recorded:
// sema refuses the expansion's static) when only guarded sets exist.
std::optional<std::string> global_allocator_expansion_shims(std::string_view name, uint32_t line);
// ...and one in the crate graph: rustc's text when the loaded archives and the sources define two.
std::string global_allocator_conflict();
// ADR 0050 D4: the group an archive's `.pkgi` stamps ("" if none).
std::string archive_group(const std::string& archive_path);
// The module name an archive's `.pkgi` declares ("" for a native archive).
std::string archive_module_name(const std::string& archive_path);
// The stdlib layers a module of `tier` depends on implicitly ("" = std), lowest first.
std::vector<std::string> tier_libraries(const std::string& tier);
// The archives the last load_modules read: its archive_files and their imports.
const std::vector<std::string>& loaded_archive_population();
bool archive_in_dependency_graph(const std::string& archive_path, const std::string& stdlib_dir);
// The payloads of its `.abi-layout` / `.abi-closure` / `.abi-pub` members, in place.
std::vector<std::string_view> archive_abi_members(const std::string& archive_path, const std::string& suffix);

LirBlobOpt extract_writ0_lir_blob(std::span<const uint8_t> data,
                                     const std::string& archive_path);

// Load a .logos file and all its transitive dependencies.
// search_paths: directories to search for package files (e.g. {"stdlib"}).
// extra_archive_files: explicit `.a` paths from -l / --lib (additional
//   binary modules outside any search dir).
// implicit_prelude: dotted package name to inject as an implicit `use`
//   into every source file loaded for THIS run that does not carry
//   `#![no_implicit_prelude]`. Files loaded from binary archives are
//   never auto-augmented (their producer's prelude was already applied
//   at their original build). Empty means "no implicit prelude" (legacy).
// abs_excludes: absolute path prefixes that are excluded from the text
//   package index — when a `use` resolves to a path beginning with any
//   of these prefixes, the file is NOT picked up as source. This mirrors
//   the manifest `exclude` directive (emit_module.cpp) and lets a module
//   that absorbs sub-trees via recursive root still defer some packages
//   to a binary archive. (Three-layer split: monolith excludes the
//   `lang/`, `mem/`, `std-new/` sub-trees so layer archives win.)
// Returns all modules in dependency order (dependencies first, root last).
// If `out_had_error` is non-null, it is set to true when at least one
// `use <pkg>;` could not be resolved (B-mv-03/04) or a source file could not
// be read or parsed. The diagnostic is still printed to stderr; the flag lets
// the caller treat it as fatal.
// ADR 0046 R4: `source_dirs` are walked for `.logos` packages (the module root
// and -I); `lib_dirs` (-L, then the stdlib dir) are never listed or walked:
// they only resolve an archive NAMED by a dependency's import table, as rustc's
// -L does. The archives a compile reads are `archive_files` and their imports.
std::vector<ParsedModule> load_modules(
    const std::string& root_path,
    const std::vector<std::string>& source_dirs,
    const std::vector<std::string>& lib_dirs,
    bool* out_had_error = nullptr,
    const std::vector<std::string>& archive_files = {},
    std::string_view implicit_prelude = {},
    const std::vector<std::string>& abs_excludes = {}) noexcept;

// One load over several root files: the indexes are built and each source file is
// parsed once for all of them. Each root's modules are ordered as the single-root
// load orders them; the result is their concatenation in `roots` order, keeping a
// path's first occurrence.
std::vector<ParsedModule> load_modules(
    const std::vector<std::string>& roots,
    const std::vector<std::string>& source_dirs,
    const std::vector<std::string>& lib_dirs,
    bool* out_had_error,
    const std::vector<std::string>& archive_files,
    std::string_view implicit_prelude,
    const std::vector<std::string>& abs_excludes) noexcept;

// The source files this process parsed, and its parser runs over them.
struct SourceParseCount { size_t files = 0, parses = 0; };
SourceParseCount source_parse_count();

// Read back the package names an archive ADVERTISES, through the exact same
// streaming AR reader + `.pkgi` parser that build_binary_index uses when a
// consumer resolves `use <pkg>;`. One inner vector per `.pkgi` member found.
//
// The writer (emit_module) calls this right after `ar` to verify that every
// package it meant to publish actually reached the archive, and that the
// archive carries exactly ONE `.pkgi` (more than one means stale members from
// an earlier build survived — `ar r` inserts, it never truncates). Verifying
// with the consumer's own reader is the point: a writer that self-attests
// against its own in-memory list would miss precisely the encode/wrap/ar
// failures this check exists to catch.
std::vector<std::vector<std::string>>
archive_advertised_packages(const std::string& archive_path);

} // namespace logos::compiler
