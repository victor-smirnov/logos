// Logos project — https://github.com/victor-smirnov/logos
//
// Monomorphization pass declaration.

#pragma once

#include <logos/compiler/lir.hpp>
#include <logos/compiler/str_map.hpp>

#include <functional>
#include <map>
#include <memory>
#include <optional>

namespace logos::compiler {

// M3 step 3: full definition lives in src/compiler/module_loader.hpp.
// Held in MonoOpts as a non-owning const pointer so this header (in
// include/) doesn't need to chase the loader-side type.
class LazyStdlibExports;
class Mono;

// ADR 0059 R1a: a metaprogram round's finished mono, kept while the round's
// hooks run, so the host's type queries answer by the rules consteval
// reflection uses (C-OBL table and env, substitution, layout). Each call is
// lent the round's output program `prog` and hands it back before returning.
class MonoTypeOracle {
public:
    explicit MonoTypeOracle(std::unique_ptr<Mono> m);
    ~MonoTypeOracle();
    // `self: trait` (an identity); a type variable holds what its `bounds`
    // (identities, by parameter name) imply, and Sized.
    bool holds(lir::LProgram& prog, TypeRef self, std::string_view trait,
               const std::map<std::string, std::vector<std::string>>& bounds,
               const std::vector<TypeRef>& args = {});
    // {size, align} of a sized type without type variables; nullopt when the layout engine declines.
    std::optional<std::pair<uint64_t, uint64_t>> layout(lir::LProgram& prog, TypeRef t);
    // `t` with type variables replaced by name.
    TypeRef subst(lir::LProgram& prog, TypeRef t, const std::vector<std::pair<std::string, TypeRef>>& s);
    // A struct or enum declaration of the round's sema program, by `pkg::Name`.
    lir_view::StructView struct_decl(std::string_view path);
    lir_view::EnumView enum_decl(std::string_view path);
    // `t` has no static size: a pointer to it carries metadata (ADR 0055 pointee_meta).
    bool is_unsized(lir::LProgram& prog, TypeRef t);
    // The generic instance named `symbol`: its template's symbol and type arguments; null when
    // `symbol` is no instance this mono made from a free fn's or a spec's template.
    const std::pair<std::string, std::vector<TypeRef>>* fn_instance_origin(std::string_view symbol) const;
    // The instance a closure symbol was cloned into (mono suffixes a closure's id per instance); null
    // when `symbol` is no such closure.
    const std::string* closure_instance_owner(std::string_view symbol) const;
private:
    std::unique_ptr<Mono> m_;
};

// Run monomorphization on a fully sema-lowered program.
// Generic functions are instantiated for each unique set of type arguments
// found in call sites.  The returned program contains no TypeVar types.
//
// max_instantiation_depth limits recursive generic instantiation (default 64).
//
// Opts.entry_points (optional): when non-empty, only fns reachable from these
// names get cloned/instantiated. Used by the metaprog/metacall JIT compile
// paths to avoid processing the whole stdlib for tiny hook modules. Empty
// (default) preserves the old eager behaviour — every non-generic free fn
// is processed.
struct MonoOpts {
    int    max_instantiation_depth = 64;
    // A metaprogram's own program (dispatch iterations, metacall thunks): types
    // a metaprogram will EMIT may still be missing, so a trait item with no
    // impl yet is a deferred emission (a trap body), not a malfunction. The
    // final program's mono leaves it false: there such a miss is an ICE.
    bool   metaprog_round = false;
    // The caller may run another mono round that adds impls (the metaclass
    // factory drain): an unresolved trait item is then handed back on
    // LProgram::trait_item_misses instead of reported.
    bool   defer_trait_item_misses = false;
    StrSet entry_points;   // empty → all non-generic free fns are roots
    // ADR 0045 D3: a program's own fns are the roots; a binary fn enters when one reaches it.
    bool   program_roots = false;
    // M6.2: when non-empty, mono extends `prev_out` instead of starting
    // from a fresh LProgram. Used by run_metaprog_dispatch so iter N+1's
    // mono skips the re-cloning that iter N already did (its concrete
    // instances seed the done_/struct_done_/enum_done_ tracking sets).
    // The two LPrograms must share the same TypePool/pools (via SemaCache);
    // mono moves prev_out into its out_ at start of run.
    lir::LProgram prev_out;
    // M3 step 3: stdlib template catalog decoded from .writ0 v3 trailers.
    // Non-owning; the caller (main.cpp / emit_module) keeps the value alive
    // for the duration of mono_pass. Empty/null = no exports available
    // (cold-build / non-stdlib-using compile / older v2 archives only).
    // Mono uses it to skip indexing work for stdlib content once the
    // user-side hookup lands (a later M3 step); currently traced only.
    const LazyStdlibExports* stdlib_exports = nullptr;
    // ADR 0059 R1a: receives the finished mono as the round's type oracle.
    std::unique_ptr<MonoTypeOracle>* oracle_out = nullptr;
};

lir::LProgram mono_pass(lir::LProgram prog, int max_instantiation_depth = 64);
lir::LProgram mono_pass(lir::LProgram prog, MonoOpts opts);

} // namespace logos::compiler
