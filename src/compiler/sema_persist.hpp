#pragma once
#include <span>
// ADR 0045 R4b/R4c: a binary codec for SemaCheckerSnapshot, its structural
// equality (the round-trip oracle), the per-package split a producer persists
// and the merge a consumer installs.

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>
#include <logos/writ/config.hpp>
#include <logos/writ/any_val.hpp>
#include <cstdint>

namespace logos::writ { class MemHolder; class WritCtr; class TinyObjectMap; }

namespace logos::compiler {

class SemaCheckerSnapshot;
class TypePool;
class TypeRef;

namespace sema_persist {

// An AST reference is a ResourceID (writ::ResourceIds): 56 bits, 0 = no node;
// the top 8 bits of the u64 name the archive (0 = the snapshot's own, k = its
// k-th dependency). A bare holder (no node) is (holder, nullptr): its root's id.
inline constexpr uint64_t kResourceIdLimit = 1ull << 56;
using ResourceIdFn = std::function<uint64_t(const writ::MemHolder*, const void*)>;
using ResourceOfFn = std::function<std::pair<writ::MemHolder*, const uint8_t*>(uint64_t)>;
// A node key (`SemaChecker::node_key_` / `decl_key_`: `<ast id>:<ResourceID><suffix>`)
// crosses as (ResourceID, suffix); the consumer renders the prefix for its AST.
using NodeKeyParseFn = std::function<bool(std::string_view, const writ::MemHolder*&,
                                          const uint8_t*&, std::string_view&)>;
using NodeKeyRenderFn = std::function<std::string(const writ::MemHolder*, const uint8_t*)>;
struct Codec {
    ResourceIdFn id;
    ResourceOfFn of;
    // R5j: a type crosses as a reference into an archive's type table, never as a copy.
    std::function<uint64_t(TypeRef)> type_id;   // non-zero
    std::function<TypeRef(uint64_t)> type_of;   // null: unresolved
    NodeKeyParseFn parse;
    NodeKeyRenderFn render;
};

// R5l: a snapshot is a tree of Writ objects in the archive's LIR document,
// read in place (encode_section writes it).
// nullptr + `err` on a malformed tree or an id `c.of` cannot resolve
// (it returns a null holder).
std::unique_ptr<SemaCheckerSnapshot> decode_snapshot(writ::AnyVal frag, const Codec& c, std::string* err = nullptr);

// Member-by-member; `first_diff` receives the path of the first difference.
// Not compared: wstatic_registry (decoded empty) and synth_field_name_pool
// (storage behind string_views, which compare by content).
bool snapshots_equal(const SemaCheckerSnapshot& a, const SemaCheckerSnapshot& b,
                     std::string* first_diff);

// ── R4c ─────────────────────────────────────────────────────────────────

// The package an entry belongs to, from what it names: a holder (its AST's
// package), a node key, or a DefId's package. "" = no package: the entry goes
// to the archive's common fragment (key "").
struct Attribution {
    std::function<std::string(const writ::MemHolder*)> pkg_of_holder;
    std::function<const writ::MemHolder*(std::string_view)> holder_of_key;
    std::function<std::string(std::string_view)> pkg_of_file;
    std::function<std::string(const uint8_t*)> pkg_of_addr;
};
// Copies `whole`'s entries into one snapshot per package (`keep` filters).
std::unordered_map<std::string, std::unique_ptr<SemaCheckerSnapshot>>
split_by_package(const SemaCheckerSnapshot& whole, const Attribution& a,
                 const std::function<bool(const std::string&)>& keep);
// Adds `src` to `dst`: maps by key (a sequence value appends), sets by union,
// sequences append (impl_assoc_consts indices are rebased).
void merge_into(SemaCheckerSnapshot& dst, SemaCheckerSnapshot&& src);
// One sorted line per entry, AST references by `name(holder):id`: the
// install-vs-collect oracle (LOGOS_SEMA_PERSIST_DUMP).
std::string dump_snapshot(const SemaCheckerSnapshot& s,
                          const std::function<std::string(const writ::MemHolder*)>& name,
                          const std::vector<const writ::MemHolder*>& holders);

// The archive's sema section: its dependency archives (ResourceID tags 1..)
// and one snapshot per package, under the LIR document's LR_SEMA. The `.writ0`
// sema slot holds only the marker "LSEC" + version.
struct Section {
    std::vector<std::string> deps;
    std::unordered_map<std::string, const uint8_t*> fragments;
    std::vector<std::string_view> pkgs;          // the fragments in index order
    const writ::TinyObjectMap* root = nullptr;   // also the functions and their indexes
};
std::string section_marker();
// false: no section; an older version is an ICE.
bool section_marker_ok(std::string_view bytes, std::string_view archive);
// The fragments, sorted by package; every function goes to the archive's maps,
// read on demand. `holders` lists the ASTs an AnyVal without its own holder may
// point into. Null + `err` on a pointer no holder contains or an id out of range.
writ::AnyVal encode_section(writ::WritCtr& doc, const std::vector<std::string>& deps,
                            const std::vector<std::pair<std::string, const SemaCheckerSnapshot*>>& frags,
                            const Codec& c, const std::vector<const writ::MemHolder*>& holders, std::string* err);
// LOGOS_SEMA_PERSIST_CHECK: the one fragment "" of `root`, every function materialized.
std::unique_ptr<SemaCheckerSnapshot> read_back(writ::AnyVal root, const Codec& c, std::string* err);

// R4d LIR document layout: root keys, per-AST fragment keys (one array per
// LProgram vector, in kLirVectors order), and the cross-AST op kinds.
// R5j: LR_TYPES holds every type the archive is the home of (by TYPE_RID), LR_INDEX
// maps a bucket key to them, LR_DEPS names the archives its producer adopted from.
// LR_DEPS and LSEC SR_DEPS are [name, digest]* (ADR 0046 D4).
enum LirRootKey : uint8_t { LR_ASTS = 1, LR_TYPES, LR_WREG, LR_WCFG, LR_WPAR, LR_PROBE, LR_INDEX, LR_DEPS, LR_SEMA, LR_VERSION, LR_WSLOT };
inline constexpr int64_t kLirVersion = 5;   // 2: ADR 0059 R2 (A) Writ scalars hash by value; 3: TB_FN_RET; 4: TB_FN_PARAMS; 5: TB_LIFETIME_ARGS
inline constexpr uint8_t kLirVectors = 12;
inline constexpr uint8_t LF_OPS = kLirVectors + 1;
inline constexpr uint8_t LF_INFER = kLirVectors + 2;   // [fn name, [name, type, ...]] pairs
enum LirOp : int64_t { OP_APPEND_METHOD = 0, OP_SET_TYPE_CODE = 1 };

// The AST root slot holding the document's `Map<ResourceID, node>`: an array
// [id, ref, id, ref, ...]. LO_NEG's slot; a module root never carries one.
inline constexpr uint8_t kResourceIndexKey = 49;
bool write_resource_index(writ::WritCtr& ast, const std::vector<std::pair<uint64_t, const void*>>& ids);
std::vector<std::pair<uint64_t, const uint8_t*>> read_resource_index(const writ::WritCtr& ast);

// Binary ASTs the loader handed out, with their archive's section.
struct ArchiveSema {
    std::string module;    // the archive's module name: what a dependent's tag names
    std::string_view bytes;   // the section marker, in the archive image
    mutable Section section;   // read from the LIR document on first use (section_of)
    mutable bool section_read = false;
    std::span<const uint8_t> lir;        // the R4d LIR document image
    std::shared_ptr<const void> keep;    // the mapping `lir` lies in; null: load a copy
    bool has_section = false;
};
// The archive's LIR document, loaded and registered in the ArenaPool on first
// use (its types are read as foreign TypeRefs); null holder when it has none.
struct LirDoc {
    writ::MemHolder* holder = nullptr;
    uint32_t arena_id = 0;
    const uint8_t* root = nullptr;
};
const LirDoc& lir_doc(const ArchiveSema& a);
const Section& section_of(const ArchiveSema& a);
// R5j: map the LIR document and register its type table; before any pool mints.
void register_archive_types(const ArchiveSema& a);
bool archive_types_registered(const std::string& module);
std::vector<std::string> archive_type_deps(const std::string& module);   // empty: not registered
struct BinaryAst {
    std::shared_ptr<const ArchiveSema> archive;
    std::string package;
};
// Also seeds the AST's writ::ResourceIds from its index map.
void register_binary_ast(const writ::WritCtr& ast, BinaryAst info);
const BinaryAst* binary_ast(const writ::MemHolder* h);

// The producer's output: the section bytes, set by the final sema of an
// `--emit-module` build when `arm_producer(true)` was called before it.
void arm_producer(bool on);
bool producer_armed();
std::string& producer_section();
std::string& producer_lir();   // the R4d LIR document, written beside the section
// R4d: one symbol the producer's object defines; a consumer that does not
// have it in its binary symbols lowers the archive's ASTs.
std::string& producer_probe();

}  // namespace sema_persist
}  // namespace logos::compiler
