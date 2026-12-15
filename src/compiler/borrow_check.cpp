// Logos project — https://github.com/victor-smirnov/logos
//
// Borrow checker — affine ownership + reference exclusivity + dangling detection.
//
// Phase 1 — Linear ownership (use-after-move):
//   Move types  — structs with Drop impl and no Copy impl.
//   Copy types  — everything else (primitives, raw pointers, enums, &T, &mut T).
//   A Move variable is consumed on first EVarRef in value position; re-use is an error.
//
// Phase 2 — Borrow exclusivity:
//   &T   (Ref)    — shared borrow: multiple allowed, blocks moves and &mut.
//   &mut T (MutRef) — exclusive borrow: one at a time, blocks moves and all other borrows.
//   Borrows are scoped lexically; they end when the scope containing the let binding ends.
//   Call-site borrows (&x in function args) are transient (released after the call).
//
// Phase 3 — Dangling reference detection:
//   A function returning &T / &mut T must not return a reference to a local variable.
//   Parameters are safe to borrow from; locals are not.
//
// Branch merging: moves (from Phase 1) are propagated conservatively (union).
//   Borrows are scope-local and released by pop_scope, so they don't survive merges.
//
// Loops: outer variables moved inside the body are dead after the loop.

#include <chrono>
#include <logos/compiler/borrow_check.hpp>
#include "compile_pipeline.hpp"
#include <logos/compiler/lir.hpp>
#include <logos/compiler/lir_mirror.hpp>
#include <logos/compiler/lir_view.hpp>
#include <logos/compiler/probe.hpp>
#include <logos/compiler/sema.hpp>
#include <logos/compiler/outlives.hpp>
#include <logos/compiler/const_promote.hpp>
#include <map>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include "dl/dl.hpp"
#include "dl/dl_rules.hpp"
#include <algorithm>
#include <cassert>
#include <logos/compiler/move_classify.hpp>
#include "mono_impl.hpp"        // Mono::enum_instance_name — THE ONE composer

#include <format>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <vector>

namespace logos::compiler {

using namespace lir;

// ── Copy/Move classification ────────────────────────────────────────────────

struct TypeSets {
    std::unordered_set<std::string> drop_types;
    // The same set by IDENTITY (`pkg::Name`, impl_keys::IDENTITY_TARGET), and
    // whether every `Drop` impl carried one. When it did, a nominal type with a
    // package is asked by identity; otherwise `drop_types` answers.
    std::unordered_set<std::string> drop_type_ids;
    bool                            drop_ids_complete = true;
    std::unordered_set<std::string> copy_types;
    // A GENERIC Copy impl (`impl<T: Copy> Copy for Option<T>`): the instance is
    // Copy only when its type arguments are (every such impl is derive-shaped).
    std::unordered_set<std::string> cond_copy_types;
    // `#[borrow_carrying]` struct names — values of these types may hold a Ref into
    // an arena (WAny); escape-tracked like references.
    std::unordered_set<std::string> borrow_carrying;
    // Residency-holder packages (`Held<T>`, `HeldAny`): a struct with an Rc/Arc
    // field ref-counts the arena alive on its own, so the value is the LAUNDERED
    // escape form — never borrow-carrying, not even via its type-args
    // (`Held<WArray<WAny>>`). Mirror of the holds_residency_holder exemption,
    // consulted by the use-site type walk too.
    std::unordered_set<std::string> residency_exempt;
    // D1 round 2, EXEMPT — the LOAN channel's own closure: `borrow_carrying`
    // computed WITHOUT the residency skip. `residency_exempt` is applied at
    // REGISTRATION (a struct with an Rc/Arc field never enters
    // `borrow_carrying`, so neither do its containers), which is why the
    // use-site exemption check was never the whole story: `H { h: Rc<i64>, b: B
    // }` was invisible to the loan channel too. Escape gates keep asking
    // `borrow_carrying` / `residency_exempt`; only the loan channel asks this.
    std::unordered_set<std::string> loan_carrying;
    // D1 round 10 / SP0+SP1 — the structural closure "this type IS, or
    // transitively CONTAINS, a `&mut`". The summarizer's U2 gate asks it: a
    // store of a whole AGGREGATE that holds a `&mut` (`h.i = inn`, `let inn =
    // h.i`) is an alias-creating store exactly as a bare `&mut` store is, and
    // gating on the stored value being itself a `&mut` made those two shapes
    // invisible — the summary was then lost WHOLE. Narrower than
    // `loan_carrying` on purpose: this set answers "can a deposit be WRITTEN
    // through this value", which is what an alias edge is consumed for.
    std::unordered_set<std::string> holds_mut_ref;
    // #71 SPIKE — "this type IS, or transitively CONTAINS, ANY reference".
    // holds_mut_ref's fixpoint with ONE predicate changed (MutRef ->
    // is_ref_kind) plus tuple/array element seeding, which holds_mut_ref's set
    // builder lacks. Consumed only by type_may_carry_borrow.
    std::unordered_set<std::string> holds_any_ref;
    // `pkg::Name` of every struct, struct instance and enum definition with a
    // package: the IDENTITIES the name-keyed sets above are asked by (see
    // nominal_key).
    std::unordered_set<std::string> nominal_ids;
    // Name → def indices (built once in build_type_sets). Replace the per-type
    // linear scans of prog.structs / struct_specializations / enums that made
    // needs_drop / struct_is_dropck_relevant / enum_is_move O(structs) each —
    // and, called per variable across every function, the whole borrow pass
    // O(n²) in program size. First-def-wins, matching the scans' short-circuit.
    std::unordered_map<std::string, lir_view::StructView>  struct_by_name;
    std::unordered_map<std::string, lir_view::StructView>  spec_by_name;
    std::unordered_map<std::string, lir_view::EnumView>     enum_by_name;
    // Names of `const` items — the ones WITHOUT static storage. Logos has no
    // const-eval (project_no_const_eval): a const is name + type + lowered
    // expression, and mlir_gen MATERIALISES that expression INTO THE FRAME at
    // each use, so `&K` borrows frame storage exactly as `&local` does and
    // dangles the moment it is returned (MEASURED: `const K: i64 = 5i64; fn f()
    // -> &i64 { return &K; }` returned the clobber constant, 71 and 9 in two
    // runs, where 5 is correct). A `static` is the ADMIT TWIN — one
    // llvm.mlir.global, stable address — and is deliberately NOT in this set.
    // The distinction is carried on the LIR const mirror as IS_STATIC
    // (lir_view::ConstView::is_static), which is why this set can be built here
    // at all: sema's module_consts_/module_statics_ are not visible to a pass
    // that works on LIR.
    std::unordered_set<std::string> frame_consts;
};

// `Copy` at the LIR layer is the LANG ITEM `logos.lang.clone::Copy`. The bare
// spelling is `identity_trait()`'s pre-identity fallback and stays a WILDCARD,
// so this predicate may only ever NARROW. PROBES.md 2026-09-10f.
static bool lir_is_copy_lang_item(std::string_view id) noexcept {
    return id == "logos.lang.clone::Copy" || id == "Copy";
}

// The declared (template) name a struct/enum symbol spells: its package fold
// (`$M<code>`, ADR 0030 S9b) removed and its instance suffix (`$G…`) cut —
// the name fn-body TypeRefs carry.
static std::string declared_base_of(std::string_view n) {
    std::string s = SemaResult::strip_fold_codes(std::string(n));
    if (auto g = s.find("$G"); g != std::string::npos) s.resize(g);
    return s;
}

// A nominal type's key in TypeSets' name-keyed sets: its IDENTITY (`pkg::Name`)
// when that names a definition, else the bare name. A BARE NAME IS NOT AN
// IDENTITY: the stdlib's `metaprog::ast::Item` holds a `WAny`, so the bare
// `Item` was loan-carrying, and a user's `struct Item { name: String }` got a
// hidden region — `let c = items[0].clone(); let owned = items;` was refused
// ("cannot move out of 'items' because it is borrowed").
static std::string nominal_key(const TypeSets& ts, std::string_view name, std::string_view pkg) {
    if (!pkg.empty()) {
        std::string id = std::string(pkg) + "::" + std::string(name);
        if (ts.nominal_ids.count(id)) return id;
    }
    return std::string(name);
}
static std::string nominal_key(const TypeSets& ts, TypeRef t) {
    if (!t) return {};
    auto k = t.kind();
    if (k == LogosType::Kind::Enum) return nominal_key(ts, t.enum_name(), t.pkg_name());
    if (k == LogosType::Kind::Struct || k == LogosType::Kind::ZonedStruct)
        return nominal_key(ts, t.struct_name(), t.pkg_name());
    return {};
}
// The bare part of a key (what follows `pkg::`), which a type asked WITHOUT a
// known identity still finds.
static std::string nominal_bare(const std::string& key) {
    auto cc = key.find("::");
    return cc == std::string::npos ? key : key.substr(cc + 2);
}

static TypeSets build_type_sets(const lir::LProgram& prog) {
    TypeSets ts;
    for (auto& sd : prog.structs)
        if (!sd.pkg().empty()) ts.nominal_ids.insert(std::string(sd.pkg()) + "::" + std::string(sd.name()));
    for (auto& sd : prog.struct_specializations)
        if (!sd.pkg().empty()) ts.nominal_ids.insert(std::string(sd.pkg()) + "::" + std::string(sd.name()));
    for (auto& ed : prog.enums)
        if (!ed.pkg().empty()) ts.nominal_ids.insert(std::string(ed.pkg()) + "::" + std::string(ed.name()));
    auto def_key = [&](auto def) { return nominal_key(ts, def.name(), def.pkg()); };
    // `prog.consts` holds BOTH kinds (sema pushes CONST_DEF and STATIC_DEF into
    // the same vector); IS_STATIC is the one property that separates them.
    // ⚠ THE `is_static` SKIP IS NOT WHAT KEEPS `static` COMPILING TODAY, AND
    // SAYING SO IS THE POINT. Sema rewrites every static READ to
    // `Deref(VarRef("__static_addr:<sym>"))` (sema_expr.cpp, §6.2 S25) and
    // `&STATIC` collapses to that address through the `&*p ≡ p` peephole — so a
    // static's borrow never arrives at the AddrOf arm below at all. MEASURED
    // two ways: with this skip deleted, all 44 `static`-using pass fixtures stay
    // green and pass/bc_static_item_return_ref_admit still passes; and a
    // `LOGOS_DUMP_RETGATE` trace of the twin probes reads `prov{loc=1}` for the
    // const and `prov{loc=0}` for the static. The skip stays because the set
    // MEANS "materialised into the frame", which a static is not — but it is
    // belt-and-braces, and the thing that would catch a lowering change putting
    // statics back on the AddrOf path is the admit fixture, not this line.
    // Bare name only: over all 2368 `tests/logos/pass` fixtures, every AddrOf
    // that reached this set spelled the const BARE (`[consthit]` sweep); the
    // pkg-qualified spelling never appeared, so it is not inserted.
    for (auto& cv : prog.consts) {
        if (cv.is_static()) continue;   // real global storage — borrow is sound
        ts.frame_consts.insert(std::string(cv.name()));
    }
    // ── THE DROP SET IS THE `Drop` LANG ITEM'S, NOT EVERY `__drop` SYMBOL ──
    //
    // `register_drop_symbol` below reads a SYMBOL SPELLING: any function whose
    // name contains `__drop` puts its type into `drop_types`, and `drop_types`
    // is what the B87 dropck rule, the move classification and the loan-liveness
    // extension all ask. No trait fact reaches this layer at all — it is the
    // borrow checker's copy of the same defect `is_drop_impl_` (a trait NAME)
    // and `gen_drop_value` (a METHOD NAME) carry. MEASURED 2026-09-10 on
    // `84fc082550ca57b6 43`, one variable, the method's spelling:
    //   struct H<'a>{r:&'a i64}  impl<'a> H<'a> { fn drop(self: H<'a>) {} }
    //   let g: H; { let short: i64 = 2; g = H{r:&short}; }
    // refused with `binding 'g' has a `Drop` impl and borrows local 'short'` —
    // a sentence that is FALSE about the program, since H implements nothing —
    // while the same file with `fn wipe` compiles, rc 0. A trait `Kill { fn
    // drop }` refuses identically. Rust: both are legal.
    //
    // The fact is on the LIR impl block and is ALWAYS-QUALIFIED
    // (`ImplView::identity_trait()` = `pkg::Name`), so the lang item is
    // `logos.lang.drop::Drop` and a homonym is `theirpkg::Drop`.
    // ⚠ THIS NARROWS A REFUSING SET — the permissive direction, invisible to a
    // green corpus. The base key is deliberately COARSE (package prefix, `$G…`
    // generic fold and `<…>` args all stripped) so that a real `Drop` impl can
    // never fall out of the set through a spelling the symbol table happens to
    // carry; what it removes is only a type with NO Drop impl anywhere.
    std::unordered_set<std::string> drop_impl_targets;
    {
        auto base_key = [](std::string_view n) {
            if (auto d = n.rfind('.');  d  != std::string_view::npos) n = n.substr(d + 1);
            if (auto g = n.find('$');   g  != std::string_view::npos) n = n.substr(0, g);
            if (auto lt = n.find('<');  lt != std::string_view::npos) n = n.substr(0, lt);
            return std::string(n);
        };
        for (auto& im : prog.impls) {
            if (!im) continue;
            if (im.identity_trait() != "logos.lang.drop::Drop") continue;
            drop_impl_targets.insert(base_key(im.target_type()));
            if (im.identity_target().empty()) ts.drop_ids_complete = false;
            else ts.drop_type_ids.insert(std::string(im.identity_target()));
        }
    }
    auto register_drop_symbol = [&](std::string_view sym) {
        // After unification, method names are pkg-qualified
        // (`pkg.Buf__drop__f__sig`). Strip pkg prefix before extracting
        // the bare type name.
        // Pkg may contain inner dots; split at LAST dot for bare name.
        if (auto dot = sym.rfind('.'); dot != std::string_view::npos)
            sym = sym.substr(dot + 1);
        if (auto p = sym.find("__drop"); p != std::string_view::npos) {
            auto base = sym.substr(0, p);
            {
                std::string_view bk = base;
                if (auto g = bk.find('$'); g != std::string_view::npos) bk = bk.substr(0, g);
                if (!drop_impl_targets.count(std::string(bk))) return;
                // A type's methods carry its fold (`R$M<code>`, `Box$M<code>$G1$i64`,
                // ADR 0030 S9b); fn-body TypeRefs spell the declared name.
                ts.drop_types.insert(std::string(bk));
            }
            ts.drop_types.insert(std::string(base));
            // Mono-spec names (`Box$G1$i64__drop`) ALSO register the template
            // base ("Box"): fn-body TypeRefs spell the bare template name, so
            // without the strip NO generic droppable struct (Box/Vec/String-
            // generics) was move-classified — `let c = b;` of a Box while
            // `&*b` was live passed silently (adversarial #2 f13).
            if (base.find("$G") != std::string_view::npos)
                ts.drop_types.insert(declared_base_of(base));
        }
    };
    auto scan_fns = [&](const std::vector<LFunctionPtr>& fns) {
        for (auto& fn : fns)
            register_drop_symbol(fn.name());
    };
    scan_fns(prog.functions);
    scan_fns(prog.specializations);
    for (auto& sd : prog.structs)
        sd.each_method([&](lir_view::FunctionView m) {
            register_drop_symbol(m.name());
        });
    // THE BORROW CHECKER'S OWN COPY SET — `is_move_type` asks THIS one, not
    // sema's, so it is a second door IN SERIES with the seeding site.
    for (auto& impl : prog.impls)
        if (lir_is_copy_lang_item(impl.identity_trait()))
        {
            auto& set = impl.impl_type_params_empty() ? ts.copy_types : ts.cond_copy_types;
            set.insert(std::string(impl.target_type()));
            if (!impl.pkg().empty())
                set.insert(std::string(impl.pkg()) + "::" + std::string(impl.target_type()));
        }
    // strip_generic: ONLY for DIRECT (attribute) marks — the spec's flag is
    // a verbatim copy of the template's (mono_clone), so registering the
    // `$G`-stripped template base is exact. The MAIN borrow check runs
    // POST-mono, where stdlib template defs live only in module arenas (not
    // prog.structs) while fn-body TypeRefs still spell the bare template
    // name — without the strip, `#[borrow_carrying]` on a generic stdlib
    // struct (VecIterMut) was invisible to user code (f12: two live
    // iter_mut() accepted). TRANSITIVE closure marks must NOT strip: a
    // `FilterIter$G…$VecIterMut…` spec is BC because of its ARGS — bare
    // "FilterIter" over a Slice chain is not (false E0716 on
    // closure_bare_param without this split).
    auto reg_bc_name = [&](const std::string& key, bool strip_generic) {
        ts.borrow_carrying.insert(key);
        const std::string name = nominal_bare(key);
        ts.borrow_carrying.insert(name);
        std::string_view n = name;          // also the bare (pkg-stripped) name
        if (auto dot = n.rfind('.'); dot != std::string_view::npos)
            ts.borrow_carrying.insert(std::string(n.substr(dot + 1)));
        if (!strip_generic) return;
        if (n.find("$G") != std::string_view::npos) {
            std::string base = declared_base_of(n);
            ts.borrow_carrying.insert(base);
            if (auto d2 = base.rfind('.'); d2 != std::string::npos)
                ts.borrow_carrying.insert(base.substr(d2 + 1));
        }
    };
    auto reg_bc = [&](lir_view::StructView sd) {
        if (sd.borrow_carrying()) reg_bc_name(def_key(sd), /*strip_generic=*/true);
    };
    for (auto& sd : prog.structs) reg_bc(sd);
    for (auto& sd : prog.struct_specializations) reg_bc(sd);
    // `#[borrow_carrying]` enums (WAny) — same escape tracking as the struct form.
    for (auto& ed : prog.enums)
        if (ed.borrow_carrying()) reg_bc_name(def_key(ed), /*strip_generic=*/true);
    // Transitive closure (escape tracking must see the WHOLE aggregate): a struct
    // or enum with an INLINE field / variant payload of a (transitively) borrow-
    // carrying type is itself borrow-carrying — the borrow rides inside the value,
    // so returning the aggregate escapes it exactly as returning the bare WAny
    // would. (Borrow-carrying as a generic CONTAINER element — `Vec<WAny>`, behind
    // an owning pointer — is handled by the container-element rule below.)
    auto type_bc_name = [&](TypeRef t) -> std::string { return nominal_key(ts, t); };
    auto type_is_bc = [&](TypeRef t) -> bool {
        // A direct borrow-carrying field/payload, OR a generic type-argument that
        // is borrow-carrying (a container of WAny — `Vec<WAny>`, `Option<WAny>` —
        // carries the borrows of its elements even though the buffer sits behind a
        // raw pointer / the payload is a type-param).
        auto n = type_bc_name(t);
        if (!n.empty() && ts.borrow_carrying.count(n) > 0) return true;
        if (!t) return false;
        for (auto a : t.type_args()) {
            auto an = type_bc_name(a);
            if (!an.empty() && ts.borrow_carrying.count(an) > 0) return true;
        }
        return false;
    };
    // A residency-holder field (`Rc`/`Arc<...>`) marks the LAUNDERED escape package
    // (`HeldAny { holder: Rc<dyn Resident>, val: WAny }`): the holder ref-counts the
    // arena alive independent of any local, so the contained borrow is SAFE to
    // escape. Such a type must NOT be transitively borrow-carrying (else returning
    // the escape hatch — its whole purpose — would be wrongly rejected).
    auto holds_residency_holder = [&](lir_view::StructView sd) -> bool {
        for (auto& f : sd.fields()) {
            auto ft = f.type(prog.type_pool.impl());
            if (!ft) continue;
            auto k = ft.kind();
            if (k != LogosType::Kind::Struct && k != LogosType::Kind::ZonedStruct) continue;
            if (type_is_lang_item(ft, "rc") || type_is_lang_item(ft, "arc")) return true;   // ADR 0047 D5
        }
        return false;
    };
    auto reg_exempt_name = [&](const std::string& key) {
        ts.residency_exempt.insert(key);
        const std::string name = nominal_bare(key);
        ts.residency_exempt.insert(name);
        std::string_view n = name;          // also the bare (pkg-stripped) name
        if (auto dot = n.rfind('.'); dot != std::string_view::npos)
            n = n.substr(dot + 1);
        ts.residency_exempt.insert(std::string(n));
        // Specs are named `Held$G1$…`; the use-site type walk sees the BASE
        // struct name (`Held`) with type-args — register that form too.
        if (n.find("$G") != std::string_view::npos)
            ts.residency_exempt.insert(declared_base_of(n));
    };
    // An EXPLICIT `#[borrow_carrying]` annotation is the author declaring the
    // type enforces a borrow — it WINS over the auto residency-holder heuristic.
    // (A `#[borrow_carrying]` iterator that also holds an Arc share of the nodes
    // it walks — PMapIter — is still a borrow-carrying iterator: the explicit
    // iterator-invalidation guard must not be silently dropped just because the
    // handle happens to be ref-counted. No laundered-escape type is also
    // explicitly borrow-carrying — they are opposites.)
    for (auto& sd : prog.structs)
        if (!sd.borrow_carrying() && holds_residency_holder(sd)) reg_exempt_name(def_key(sd));
    for (auto& sd : prog.struct_specializations)
        if (!sd.borrow_carrying() && holds_residency_holder(sd)) reg_exempt_name(def_key(sd));
    bool bc_changed = true;
    while (bc_changed) {
        bc_changed = false;
        auto consider_struct = [&](lir_view::StructView sd) {
            if (ts.borrow_carrying.count(def_key(sd))) return;
            if (holds_residency_holder(sd)) return;   // laundered escape package — exempt
            for (auto& f : sd.fields())
                if (type_is_bc(f.type(prog.type_pool.impl()))) { reg_bc_name(def_key(sd), /*strip_generic=*/false); bc_changed = true; return; }
        };
        for (auto& sd : prog.structs)                consider_struct(sd);
        for (auto& sd : prog.struct_specializations) consider_struct(sd);
        for (auto& ed : prog.enums) {
            std::string ed_name = def_key(ed);
            if (ts.borrow_carrying.count(ed_name)) continue;
            bool hit = false;
            ed.each_variant([&](lir_view::EnumVariantView var) {
                if (hit) return;
                var.each_payload_type(prog.type_pool.impl(), [&](TypeRef pt) {
                    if (type_is_bc(pt)) hit = true;
                });
            });
            if (hit) { reg_bc_name(ed_name, /*strip_generic=*/false); bc_changed = true; }
        }
    }
    // ── The loan-channel closure (see TypeSets::loan_carrying) ────────────
    // Same fixpoint, seeded from `borrow_carrying`, with holds_residency_holder
    // NOT skipped: an Rc/Arc share keeps the arena ALIVE, which is an escape
    // fact; it does not stop the contained borrow from reading that arena.
    ts.loan_carrying = ts.borrow_carrying;
    {
        auto reg_lc_name = [&](const std::string& key) {
            ts.loan_carrying.insert(key);
            const std::string name = nominal_bare(key);
            ts.loan_carrying.insert(name);
            std::string_view n = name;
            if (auto dot = n.rfind('.'); dot != std::string_view::npos)
                ts.loan_carrying.insert(std::string(n.substr(dot + 1)));
        };
        auto type_is_lc = [&](TypeRef t) -> bool {
            auto n = type_bc_name(t);
            if (!n.empty() && ts.loan_carrying.count(n) > 0) return true;
            if (!t) return false;
            for (auto a : t.type_args()) {
                auto an = type_bc_name(a);
                if (!an.empty() && ts.loan_carrying.count(an) > 0) return true;
            }
            return false;
        };
        bool lc_changed = true;
        while (lc_changed) {
            lc_changed = false;
            auto consider = [&](lir_view::StructView sd) {
                if (ts.loan_carrying.count(def_key(sd))) return;
                for (auto& f : sd.fields())
                    if (type_is_lc(f.type(prog.type_pool.impl()))) {
                        reg_lc_name(def_key(sd)); lc_changed = true; return;
                    }
            };
            for (auto& sd : prog.structs)                 consider(sd);
            for (auto& sd : prog.struct_specializations)  consider(sd);
            for (auto& ed : prog.enums) {
                std::string ed_name = def_key(ed);
                if (ts.loan_carrying.count(ed_name)) continue;
                bool hit = false;
                ed.each_variant([&](lir_view::EnumVariantView var) {
                    if (hit) return;
                    var.each_payload_type(prog.type_pool.impl(),
                                          [&](TypeRef pt) { if (type_is_lc(pt)) hit = true; });
                });
                if (hit) { reg_lc_name(ed_name); lc_changed = true; }
            }
        }
    }
    // ── holds_mut_ref: same fixpoint shape, seeded by a literal `&mut` field ─
    {
        auto has_mut = [&](TypeRef t) -> bool {
            return t && t.kind() == LogosType::Kind::MutRef;
        };
        auto type_is_hm = [&](TypeRef t) -> bool {
            if (has_mut(t)) return true;
            auto n = type_bc_name(t);
            if (!n.empty() && ts.holds_mut_ref.count(n) > 0) return true;
            if (!t) return false;
            for (auto a : t.type_args()) {
                if (has_mut(a)) return true;
                auto an = type_bc_name(a);
                if (!an.empty() && ts.holds_mut_ref.count(an) > 0) return true;
            }
            return false;
        };
        auto reg_hm_name = [&](const std::string& key) {
            ts.holds_mut_ref.insert(key);
            const std::string name = nominal_bare(key);
            ts.holds_mut_ref.insert(name);
            std::string_view n = name;
            if (auto dot = n.rfind('.'); dot != std::string_view::npos)
                ts.holds_mut_ref.insert(std::string(n.substr(dot + 1)));
        };
        bool hm_changed = true;
        while (hm_changed) {
            hm_changed = false;
            auto consider = [&](lir_view::StructView sd) {
                if (ts.holds_mut_ref.count(def_key(sd))) return;
                for (auto& f : sd.fields())
                    if (type_is_hm(f.type(prog.type_pool.impl()))) {
                        reg_hm_name(def_key(sd)); hm_changed = true; return;
                    }
            };
            for (auto& sd : prog.structs)                 consider(sd);
            for (auto& sd : prog.struct_specializations)  consider(sd);
            for (auto& ed : prog.enums) {
                std::string ed_name = def_key(ed);
                if (ts.holds_mut_ref.count(ed_name)) continue;
                bool hit = false;
                ed.each_variant([&](lir_view::EnumVariantView var) {
                    if (hit) return;
                    var.each_payload_type(prog.type_pool.impl(),
                                          [&](TypeRef pt) { if (type_is_hm(pt)) hit = true; });
                });
                if (hit) { reg_hm_name(ed_name); hm_changed = true; }
            }
        }
    }
    // ── #71 SPIKE — holds_any_ref: holds_mut_ref's fixpoint, is_ref_kind ────
    {
        auto has_any = [&](TypeRef t) -> bool {
            return t && (t.kind() == LogosType::Kind::Ref ||
                         t.kind() == LogosType::Kind::MutRef ||
                         t.kind() == LogosType::Kind::Slice ||
                         (t.kind() == LogosType::Kind::DstRef && !t.owning_dst()) ||
                         (t.kind() == LogosType::Kind::TraitObject &&
                          !t.handle_kind().owning_object())) && !t.raw_fat();   // ADR 0028
        };
        std::function<bool(TypeRef)> type_is_ha = [&](TypeRef t) -> bool {
            if (has_any(t)) return true;
            auto n = type_bc_name(t);
            if (!n.empty() && ts.holds_any_ref.count(n) > 0) return true;
            if (!t) return false;
            for (auto a : t.type_args()) {
                if (has_any(a)) return true;
                auto an = type_bc_name(a);
                if (!an.empty() && ts.holds_any_ref.count(an) > 0) return true;
            }
            // holds_mut_ref's set builder inspects ONLY type_args, so
            // `struct H { t: (&i64, i64) }` reopens the hole one level down.
            // A raw pointer TO a reference carries one: `*const &'a i64`.
            if (t.kind() == LogosType::Kind::Ptr) return type_is_ha(t.pointee());
            if (t.kind() == LogosType::Kind::Tuple)
                for (auto e : t.tuple_elems())
                    if (type_is_ha(TypeRef(e))) return true;
            if (t.kind() == LogosType::Kind::Array)
                return type_is_ha(t.elem());
            return false;
        };
        auto reg_ha_name = [&](const std::string& key) {
            ts.holds_any_ref.insert(key);
            const std::string name = nominal_bare(key);
            ts.holds_any_ref.insert(name);
            std::string_view n = name;
            if (auto dot = n.rfind('.'); dot != std::string_view::npos)
                ts.holds_any_ref.insert(std::string(n.substr(dot + 1)));
        };
        bool ha_changed = true;
        while (ha_changed) {
            ha_changed = false;
            auto consider = [&](lir_view::StructView sd) {
                if (ts.holds_any_ref.count(def_key(sd))) return;
                for (auto& f : sd.fields())
                    if (type_is_ha(f.type(prog.type_pool.impl()))) {
                        reg_ha_name(def_key(sd)); ha_changed = true; return;
                    }
            };
            for (auto& sd : prog.structs)                 consider(sd);
            for (auto& sd : prog.struct_specializations)  consider(sd);
            for (auto& ed : prog.enums) {
                std::string ed_name = def_key(ed);
                if (ts.holds_any_ref.count(ed_name)) continue;
                bool hit = false;
                ed.each_variant([&](lir_view::EnumVariantView var) {
                    if (hit) return;
                    var.each_payload_type(prog.type_pool.impl(),
                                          [&](TypeRef pt) { if (type_is_ha(pt)) hit = true; });
                });
                if (hit) { reg_ha_name(ed_name); ha_changed = true; }
            }
        }
        if (std::getenv("LOGOS_DUMP_HOLDS_ANY_REF"))
            fprintf(stderr, "[holds_any_ref] %zu names (holds_mut_ref: %zu)\n",
                    ts.holds_any_ref.size(), ts.holds_mut_ref.size());
    }
    // Name → def indices for O(1) by-name lookup (first-def-wins).
    // A module type's NON-generic struct is recorded under its bare name while
    // concrete_struct_name folds the module in (`DirEntry$M<id>`); the folded
    // spelling is registered beside the bare one, as mlir-gen does, so a lookup
    // by either finds the definition. (A generic instance's name already
    // carries the fold: mono composed it.)
    auto folded = [](std::string_view name, std::string_view pkg) {
        std::string suf = type_module_suffix(name, pkg);
        return suf.empty() || name.find(suf) != std::string_view::npos ? std::string()
                                                                       : std::string(name) + suf;
    };
    // ⚠ A BARE NAME IS NOT AN IDENTITY. The stdlib has two `Bytes` of its own,
    // and first-def-wins handed a user's `struct Bytes { b: &'static [u8] }` the
    // stdlib's fields. Every definition is ALSO registered under
    // `pkg::name`, which a lookup that knows the type's package asks first
    // (bir_struct_def).
    for (auto& sd : prog.structs) {
        ts.struct_by_name.emplace(std::string(sd.name()), sd);
        if (auto f = folded(sd.name(), sd.pkg()); !f.empty()) ts.struct_by_name.emplace(std::move(f), sd);
        if (!sd.pkg().empty())
            ts.struct_by_name.emplace(std::string(sd.pkg()) + "::" + std::string(sd.name()), sd);
    }
    for (auto& sd : prog.struct_specializations) {
        ts.spec_by_name.emplace(std::string(sd.name()), sd);
        if (auto f = folded(sd.name(), sd.pkg()); !f.empty()) ts.spec_by_name.emplace(std::move(f), sd);
        if (!sd.pkg().empty())
            ts.spec_by_name.emplace(std::string(sd.pkg()) + "::" + std::string(sd.name()), sd);
    }
    for (auto& ed : prog.enums) {
        ts.enum_by_name.emplace(std::string(ed.name()), ed);
        if (auto f = folded(ed.name(), ed.pkg()); !f.empty()) ts.enum_by_name.emplace(std::move(f), ed);
    }
    return ts;
}

// The definition a struct TYPE denotes: by its package first, then by the
// bare name (a module-folded or generic instance name carries its own
// identity). A bare name alone is not an identity: the stdlib has two `Bytes`,
// and first-def-wins handed a user's `struct Bytes` their fields.
template <class Map>
static auto struct_def_find(const Map& map, TypeRef t, const std::string& want) {
    if (t) if (std::string_view pk = t.pkg_name(); !pk.empty())
        if (auto it = map.find(std::string(pk) + "::" + want); it != map.end()) return it;
    return map.find(want);
}

// Copy impls are keyed `pkg::Target` (and bare, for a package-less TypeRef:
// a mono-produced instance). A bare key alone read the stdlib `TypeId`'s Copy
// verdict for a user `struct TypeId` holding a Drop field.
static bool copy_type_has(const TypeSets& ts, TypeRef t, std::string_view name) {
    if (t) if (std::string_view pk = t.pkg_name(); !pk.empty())
        return ts.copy_types.count(std::string(pk) + "::" + std::string(name)) > 0;
    return ts.copy_types.count(std::string(name)) > 0;
}
static bool cond_copy_type_has(const TypeSets& ts, TypeRef t, std::string_view name) {
    if (t) if (std::string_view pk = t.pkg_name(); !pk.empty())
        return ts.cond_copy_types.count(std::string(pk) + "::" + std::string(name)) > 0;
    return ts.cond_copy_types.count(std::string(name)) > 0;
}

// A nominal type has a `Drop` impl: asked by IDENTITY (`pkg::Name`, the
// declared name — a mono instance's `$G…` / `$M…` tail stripped) when the type
// carries a package and every impl carried its identity; by the bare name
// otherwise. A bare key alone gave a user `struct String` without Drop the
// stdlib String's destructor (a dropck refusal rustc does not make).
static bool has_drop_impl(const TypeSets& ts, TypeRef t, std::string_view name) {
    if (std::string_view pk = t ? t.pkg_name() : std::string_view{}; ts.drop_ids_complete && !pk.empty())
        return ts.drop_type_ids.count(std::string(pk) + "::" + std::string(name.substr(0, name.find('$')))) > 0;
    return ts.drop_types.count(std::string(name)) > 0;
}

static bool has_droppable_fields(TypeRef, const lir::LProgram&, const TypeSets&);

static bool needs_drop(TypeRef t, const lir::LProgram& prog, const TypeSets& ts) {
    if (!t || t.kind() != LogosType::Kind::Struct) return false;
    return has_drop_impl(ts, t, t.struct_name()) || has_droppable_fields(t, prog, ts);
}

static bool has_droppable_fields(TypeRef t, const lir::LProgram& prog,
                                  const TypeSets& ts) {
    if (!t || t.kind() != LogosType::Kind::Struct) return false;
    // Match the struct DEF by its concrete (mono-mangled) name. A generic
    // instantiation `Wrap<i64>` has struct_name()=="Wrap" (base, never mangled)
    // but its def is stored as "Wrap$G1$i64" in prog.structs — matching on the
    // bare base finds nothing, so the droppable `Vec<i64>` field was invisible
    // and the value was mis-classified as non-move (move-while-field-borrowed
    // slipped through for generic containers). concrete_struct_name == base for
    // non-generic structs, so this also covers the plain case.
    std::string want = concrete_struct_name(t);
    auto def_has_drop = [&](lir_view::StructView sd) -> bool {
        if (!sd) return false;
        for (auto& f : sd.fields())
            if (needs_drop(f.type(prog.type_pool.impl()), prog, ts)) return true;
        return false;
    };
    auto sit = struct_def_find(ts.struct_by_name, t, want);
    if (sit != ts.struct_by_name.end()) return def_has_drop(sit->second);
    auto pit = struct_def_find(ts.spec_by_name, t, want);
    if (pit != ts.spec_by_name.end() && def_has_drop(pit->second)) return true;
    return false;
}

// A value is a "move type" for borrow-check purposes (consuming it invalidates
// the source, and it can't be moved while borrowed) when it owns droppable
// resources and isn't Copy. P2-12: this was Struct-only, so a tuple / array /
// enum carrying a move element (e.g. `(String, i64)`) was treated as Copy →
// move-while-borrowed and consume tracking silently skipped (a dangling-ref
// soundness gap). Now recurses structurally to match the value's real ownership.
static bool is_move_type(TypeRef t, const lir::LProgram& prog, const TypeSets& ts,
                         const std::unordered_set<std::string>* copy_tvs = nullptr) {
    // Shared aggregate-recursion skeleton (moveclass::is_move_type); the
    // callbacks reproduce borrow_check's exact (post-mono) semantics. Tuple /
    // Array recursion is single-sourced in the skeleton.
    auto leaf = [&](TypeRef x) -> std::optional<bool> {
        // Rust: `&mut T` is NOT Copy — passing/binding it MOVES the unique
        // mut-reference. `&T` is Copy. Reborrow-shaped uses (`&mut *r`) are
        // wrapped at sema (try_implicit_reborrow_mut) and surface here as
        // AddrOfTemp(Deref(r)), which the AddrOfTemp handler routes to a
        // borrow on r — they don't pass through the move path.
        if (x && x.exclusive_borrow()) return true;   // ADR 0047 D4: `&mut dyn Tr` too
        // An OWNING `Box<dyn Tr>`, `Box<[T]>` or custom-DST box owns its heap
        // data; the borrowed forms are Copy. sema's leaf carries the twin.
        if (x && (x.handle_kind().owning_object() || x.owning_slice() || x.owning_dst())) return true;
        // A callable whose ONLY Fn-family capability is `FnOnce` is AFFINE, for
        // the same reason `&mut T` above is: `call_once` takes self BY VALUE, so
        // the call consumes it. sema's leaf carries the twin of this line; the
        // two classifiers must agree or a move one sees and the other does not
        // is a diagnostic nobody emits. #440.
        if (x && x.kind() == LogosType::Kind::Closure &&
            x.closure_fn_family() == TypeRef::FnFamily::FnOnce) return true;
        // A bare type-parameter `T` is MOVE unless it carries an explicit
        // `Copy` bound (Rust checks generic BODIES abstractly: `T` moves unless
        // `T: Copy`). Mirrors sema's bound-aware is_move_type (DIVERGENCES §B1)
        // — without this the borrow checker's PARTIAL-move tracker never marked
        // `s.a: T` moved, so partial moves in generic templates (Tier 1) went
        // undiagnosed. copy_tvs = the fn's Copy-bounded type-param names; null
        // (post-mono / no context) leaves TypeVars conservative-move (sound:
        // Copy ⊥ Drop). Concrete code post-mono has no TypeVars, so Tier 2 is
        // unaffected.
        if (x && x.kind() == LogosType::Kind::TypeVar) {
            if (copy_tvs && copy_tvs->count(std::string(x.type_var_name())))
                return std::optional<bool>(false);
            // ADR 0041: an opaque return type is Copy iff a bound says so (sema marks it).
            if (std::string_view(x.struct_name()).starts_with("impl#") && x.mut_ptr())
                return std::optional<bool>(false);
            return std::optional<bool>(true);
        }
        return std::nullopt;
    };
    // A struct is Copy when it says so, or (Logos auto-Copy, sema's
    // compute_auto_copy_types) when it has no Drop impl and every field is
    // Copy. Asking only `needs_drop` made `struct S<'a> { r: &'a mut i32 }`
    // Copy: it owns nothing droppable, yet its `&mut` field is affine.
    // A generic Copy impl's instance: Copy exactly when every type argument is.
    auto cond_copy = [&](TypeRef x, std::string_view name) {
        if (!cond_copy_type_has(ts, x, name)) return false;
        for (auto a : TypeRef(x).type_args())
            if (a && is_move_type(a, prog, ts, copy_tvs)) return false;
        return true;
    };
    auto struct_is_move = [&](TypeRef x) {
        if (copy_type_has(ts, x, TypeRef(x).struct_name())) return false;
        if (cond_copy(x, TypeRef(x).struct_name())) return false;
        if (needs_drop(x, prog, ts)) return true;
        std::string want = concrete_struct_name(x);
        auto sit = struct_def_find(ts.struct_by_name, x, want);
        auto def = sit != ts.struct_by_name.end() ? sit->second : lir_view::StructView{};
        if (!def) if (auto pit = struct_def_find(ts.spec_by_name, x, want); pit != ts.spec_by_name.end()) def = pit->second;
        // A generic type with no instance def — a template's view before mono
        // (`H<T>`, `MaybeUninit<T>`): its TEMPLATE's fields, each parameter Copy
        // exactly when its argument is. Taking "no def" for Copy admitted `*p`
        // of a `*const H<T>` in a generic body, which every non-Copy instance
        // refuses — and instances of a checked template are not re-checked.
        // (Post-mono no template def remains, and a type still carrying a type
        // variable there is mono's defect — layout_decline.ledger — not asked here.)
        lir_view::StructView tdef;
        if (!def && !TypeRef(x).type_args().empty())
            if (auto tit = struct_def_find(ts.struct_by_name, x, std::string(TypeRef(x).struct_name()));
                tit != ts.struct_by_name.end())
                tdef = tit->second;
        if (tdef) {
            auto targs = TypeRef(x).type_args();
            std::unordered_set<std::string> arg_copy;
            auto tps = tdef.type_params();
            for (size_t i = 0; i < tps.size() && i < targs.size(); ++i)
                if (!is_move_type(targs[i], prog, ts, copy_tvs)) arg_copy.insert(std::string(tps[i].name()));
            for (auto& f : tdef.fields())
                if (TypeRef ft = f.type(prog.type_pool.impl()); ft && !(ft == x) &&
                    is_move_type(ft, prog, ts, &arg_copy)) return true;
            return false;
        }
        if (!def) return false;
        for (auto& f : def.fields())
            if (TypeRef ft = f.type(prog.type_pool.impl()); ft && !(ft == x) &&
                is_move_type(ft, prog, ts, copy_tvs)) return true;
        return false;
    };
    auto enum_is_move = [&](TypeRef x) -> bool {
        std::string en(TypeRef(x).enum_name());
        if (copy_type_has(ts, x, en)) return false;    // explicitly Copy enum
        if (cond_copy(x, en)) return false;            // a generic Copy impl, args Copy
        if (has_drop_impl(ts, x, en)) return true;      // has a Drop impl
        // A generic enum INSTANCE's def is keyed by the name mono composed
        // (`Option__String`), not by the base, so the bare key missed and the
        // payload walk never ran — the same defect has_droppable_fields was
        // repaired for above. SOUNDNESS: an ANY-instance search here inherits a
        // foreign payload's move-ness (PROBES.md, round 2026-09-01i).
        auto eit = ts.enum_by_name.end();               // any move-typed payload
        auto targs = TypeRef(x).type_args();
        if (!targs.empty()) {
            eit = ts.enum_by_name.find(Mono::enum_instance_name(x));
        }
        // The TEMPLATE's def for a generic type with no instance def (before
        // mono): its payloads are written in the ENUM's parameters, each Copy
        // exactly when its argument is — not whatever the enclosing function's
        // same-named parameter is (see struct_is_move).
        const std::unordered_set<std::string>* pcopy = copy_tvs;
        std::unordered_set<std::string> arg_copy;
        if (eit == ts.enum_by_name.end()) {
            eit = ts.enum_by_name.find(en);
            if (eit != ts.enum_by_name.end() && !targs.empty()) {
                size_t i = 0;
                eit->second.each_type_param([&](lir_view::EnumTParamView tp) {
                    if (i < targs.size() && !is_move_type(targs[i], prog, ts, copy_tvs))
                        arg_copy.insert(std::string(tp.name()));
                    ++i;
                });
                pcopy = &arg_copy;
            }
        }
        if (eit != ts.enum_by_name.end()) {
            bool moved = false;
            eit->second.each_variant([&](lir_view::EnumVariantView v) {
                v.each_payload_type(prog.type_pool.impl(), [&](TypeRef pt) {
                    if (is_move_type(pt, prog, ts, pcopy)) moved = true;
                });
            });
            return moved;
        }
        return false;
    };
    return moveclass::is_move_type(t, leaf, struct_is_move, enum_is_move);
}

// ── Variable state ───────────────────────────────────────────────────────────

// A statement-scoped temporary value: a fresh value with no named storage. A
// reference borrowing into one dangles once it leaves the statement. (Mirrors
// the kind-set the AddrOfTemp case below treats as a true temporary.)
// Names of compiler-materialized, statement-scoped temporaries. materialize_recv_ref
// (sema_expr.cpp) hoists a fresh droppable rvalue receiver into a `__rtmp_N` local
// that drops at the END of the enclosing statement. A reference borrowing into one
// is statement-scoped (dangling if it escapes the statement) — exactly Rust's
// temporary-lifetime for an auto-ref'd rvalue receiver.
static bool is_materialized_temp_name(std::string_view n) {
    return n.rfind("__rtmp_", 0) == 0;
}

static bool is_ref_kind(TypeRef t) {
    // logos-core 2.1 (default trait-object lifetime rule): `&dyn Trait`
    // resolves to Kind::TraitObject (a fat pair {data, vtable}, not
    // Ref<TraitObject>). The DATA half is a borrowed pointer, so it
    // has the same dangling-on-return risk as `&T`. Treat it as a
    // ref-kind here so check_return_value catches `fn bad() -> &dyn T
    // { return &local; }` — the elided lifetime defaults to the
    // outer-scope (caller) but the local doesn't outlive the fn.
    // Borrowing-form only — owning Box<dyn T> doesn't qualify.
    // Fat borrowed forms carry the same provenance duties as `&T`:
    // `&[T]`/`&mut [T]` (Kind::Slice — Logos has no owning slice value; the
    // owning forms are Box<[T]>/DstRef-owning) and a borrowed custom-DST
    // reference (non-owning DstRef). Without these, a method returning a
    // slice VIEW of its receiver (`fn offs(&self) -> &[u32]`) did not extend
    // the receiver's borrow — resize-after-view compiled and dangled.
    // A RAW fat pointer (`*const [T]`, `*mut dyn T`, `*const Dst`) shares the
    // representation and is not a reference (ADR 0028).
    if (t && t.raw_fat()) return false;
    return t && (t.kind() == LogosType::Kind::Ref ||
                 t.kind() == LogosType::Kind::MutRef ||
                 t.kind() == LogosType::Kind::Slice ||
                 (t.kind() == LogosType::Kind::DstRef && !t.owning_dst()) ||
                 (t.kind() == LogosType::Kind::TraitObject &&
                  !t.handle_kind().owning_object()));
}

// The `&`/`&mut`/borrowed-dyn subset of is_ref_kind — WITHOUT the fat value
// forms (str/&[T]/borrowed DST). The ESCAPE/provenance ARG-capture heuristics
// use this: a by-value slice argument is a COPY of a borrow whose lifetime is
// its ELEMENT's, so a borrow-returning call must not have its result tied to
// the argument's root (`tv_build(h, name.as_str(), …)` interns into `h`; tying
// the WAny to local `name` falsely rejected the return).
static bool is_plain_ref_kind(TypeRef t) {
    return t && (t.kind() == LogosType::Kind::Ref ||
                 t.kind() == LogosType::Kind::MutRef ||
                 (t.kind() == LogosType::Kind::TraitObject &&
                  !t.handle_kind().owning_object()));
}

static bool is_mut_ref(TypeRef t) {
    return t && t.kind() == LogosType::Kind::MutRef;
}

struct MutBindBypass {
    std::unordered_set<std::string>* set = nullptr;
    std::string name;
    ~MutBindBypass() { if (set) set->erase(name); }
};

struct BorrowPlace {
    std::string root;             // empty if walker did not reach a VarRef
    std::string path;             // dotted, outermost-inside-root first
    bool        index_in_chain = false;
    TypeRef     root_type = nullptr;   // for raw-ptr / &mut root classification
    uint32_t    root_slot = 0xFFFFFFFFu;  // Phase-1: dense slot of `root`
    // S5-D4 (§B6 provenance): at least one step of the place walk went THROUGH
    // a reference — `b[i]`, `b.f`, `*b`, `b[a..c]` with `b: &T`. The LOAN
    // channel deliberately roots such a place at the reference VARIABLE (see
    // the Deref arm's comment: a reborrow through `r` must lock `r`). The
    // §B6 SOURCE channel must not: the storage the borrow names is the
    // POINTEE, whose life is whatever `b` itself borrows, not `b`'s scope.
    // Recorded here so the two policies can differ without two walkers.
    bool        through_ref = false;
    // ⚠ AND ITS TYPE, WHICH IS THE QUESTION FOUR SPELLINGS WERE ASKING BADLY.
    // `through_ref` says a reference was crossed; the legality of a `&mut`
    // through it is a property of WHICH reference — `&T` can never hand out
    // `&mut` (E0596) and `&mut T` always can, regardless of how the ROOT
    // BINDING was declared. The four exemption spellings this file grew
    // (take_borrow's skip_mut_binding_check, the reborrow arm's fake_param,
    // MutBindBypass, take_field_borrow's root_is_{mut,shared}_ref) all key on
    // the ROOT or on the BINDING, so `&mut *rx` with `rx: &i64` and
    // `&mut *h.r` with `h.r: &i64` were admitted. The innermost reference
    // dereferenced on the way to the place is recorded here — the walk runs
    // outer→inner, so the last assignment wins — and `record_borrow` asks it
    // once for both tails. Null when no reference was crossed.
    TypeRef     through_ref_type = nullptr;
    // ⚠ AND WHETHER THAT REFERENCE IS ONE THE PROGRAM HOLDS. A `*b` on a
    // `Box<T>` is lowered to a deref of a CALL RESULT, so the walk crosses a
    // manufactured `&mut T` that was itself made out of `&mut b` — exempting
    // the root on the strength of it would say `let b: Box<i64>; &mut *b`
    // needs no `mut b`, which is E0596. MEASURED 2026-08-31p with a control
    // revert: without this bit the widening un-refuses
    // tests/logos/fail/bc_match_deref_mut_not_mut. True only when the crossed
    // reference is a PLACE the source names.
    bool        through_ref_is_place = false;
};

static BorrowPlace extract_borrow_place(lir_view::ExprRef inner,
                                         const TypePoolImpl* pool) {
    using namespace lir_view;
    using Code = lir_schema::expr::Code;
    BorrowPlace bp;
    auto cur = inner;
    std::vector<std::string> path_parts;
    // CEILING PROBE `sharedsticky` — MEASURED 2026-08-27: fired 61 796 times
    // across the 447 ledger compiles and closed ZERO rows. NEGATIVE RESULT:
    // the last-assignment-wins policy below is not holding any ledger row
    // open. Making a shared crossing STICKY over the whole chain changes no
    // verdict in the acceptance population — do not re-open without a new
    // mechanism; the site is live, so the zero is an answer and not a silence.
    //
    // The hypothesis was: a shared `&` crossed ANYWHERE in the
    // chain should win over a later, nearer-the-root `&mut`; today the LAST
    // assignment wins (the walk runs outer->inner) and that disarms
    // record_borrow's E0596 gate whenever the root binding is itself `&mut`.
    auto cross = [&](TypeRef t, lir_view::ExprRef src) {
        bp.through_ref = true;
        if (logos::probe::on("sharedsticky") && bp.through_ref_type &&
            bp.through_ref_type.kind() == LogosType::Kind::Ref) return;
        bp.through_ref_type = t;
        bp.through_ref_is_place = src && lir_view::is_place_expr(src);
    };
    while (cur) {
        if (cur.kind() == Code::FieldRead) {
            EFieldReadView fv{cur};
            path_parts.push_back(std::string(fv.field()));
            cur = fv.receiver();
            if (cur && is_ref_kind(cur.type(pool))) cross(cur.type(pool), cur);
        } else if (cur.kind() == Code::TupleIndex) {
            // A tuple element is a FIELD whose name is its index — that is
            // already the spelling everything else uses (`moved_vars_` writes
            // `t.0`, and `emit_cond_move_field_drops` branches on tuple-vs-
            // struct to rebuild the same path). Without this arm the walk fell
            // through to `else break` with an empty root, so NO loan was
            // recorded at all: `let a = &x.0; let b = &mut x.0; *b = 9;`
            // admitted, while the byte-identical program over a named-field
            // struct refused. One arm, not a tuple-shaped copy of the rules.
            ETupleIndexView tv{cur};
            path_parts.push_back(std::to_string(tv.index()));
            cur = tv.receiver();
            if (cur && is_ref_kind(cur.type(pool))) cross(cur.type(pool), cur);
        } else if (cur.kind() == Code::IndexRead) {
            auto recv = EIndexReadView{cur}.receiver();
            // Indexing through a RAW pointer (`p[i]`, p: *mut/*const T) is an
            // unsafe raw deref — like `*p`, it creates NO tracked borrow of the
            // base (Rust parity: the aliasing is the programmer's job inside
            // `unsafe`). `VecIterMut::next` does `&mut self.data[self.idx]` with
            // `data: *mut T`; recording a field borrow on `self.data` there is
            // wrong and would lock all of `self`. Bail with an empty root.
            if (recv && recv.type(pool) &&
                recv.type(pool).kind() == LogosType::Kind::Ptr) {
                // CEILING PROBE `rootkeep` — MEASURED 2026-08-27: fired 427
                // times across the 447 ledger compiles and closed ZERO rows.
                // An empty root makes record_borrow return on its first line,
                // so this bail looked like the permissive half of the class-B
                // gloss and was named "the real subject, upstream of every
                // site". THIS site holds open nothing.
                //
                // ⚠ THE ORIGINAL NOTE OVERCLAIMED, AND THE COVERAGE MAP CAUGHT
                // IT. One probe NAME guarded two bails, and the note read as
                // if the measurement covered both. It does not: over 8060
                // compiler runs (the whole corpus plus four stdlib layers) the
                // map counts 21,299 arrivals HERE and ZERO at the SliceIndex
                // twin below. The negative result is about this line only; the
                // other was never measured, because nothing we compile reaches
                // it. Two sites under one name is the same defect this file is
                // full of, committed in a comment about measuring it.
                if (!logos::probe::on("rootkeep")) { bp.root.clear(); return bp; }
            }
            path_parts.clear();
            bp.index_in_chain = true;
            if (recv && is_ref_kind(recv.type(pool))) cross(recv.type(pool), recv);
            cur = recv;
        } else if (cur.kind() == Code::SliceIndex) {
            auto sl = ESliceIndexView{cur}.slice();
            if (sl && sl.type(pool) &&
                sl.type(pool).kind() == LogosType::Kind::Ptr) {
                // ⚠ NOT MEASURED. The coverage map of 2026-08-27 counts ZERO
                // arrivals here across 8060 compiler runs — the `*mut` bail
                // under SliceIndex rather than under a method receiver. Sharing
                // `rootkeep`'s name with the live site above made its 427 fires
                // read as coverage of both. A ceiling read off this line would
                // be a ceiling off a population of nothing.
                if (!logos::probe::on("rootkeep")) { bp.root.clear(); return bp; }
            }
            path_parts.clear();
            bp.index_in_chain = true;
            if (sl && is_ref_kind(sl.type(pool))) cross(sl.type(pool), sl);
            cur = sl;
        } else if (cur.kind() == Code::Deref) {
            // A borrow through a REFERENCE deref (`*r`, `(*r).f`, `(*r)[i]`) is a
            // borrow of the reference variable `r` — root through it so reborrows
            // through a `&`/`&mut` ref are tracked (recording AND conflict checks).
            // A deref through an OWNING container value (Box / Rc / user Deref
            // struct — `&*b` desugars to Deref::deref(&b)) likewise borrows the
            // container variable itself: `let r = &*b; let c = b;` must reject
            // the move while r is live (Rust parity; adversarial #2 f13).
            // Raw pointers (`*p`) are NOT rooted (unchecked — Rust parity).
            auto op = EDerefView{cur}.operand();
            if (op) {
                auto ok = op.type(pool);
                // The built-in `*b` of a stdlib Box is a step of the place
                // under `b` (ADR 0028, DerefMove): `&(*b).t` borrows `b.*.t`,
                // disjoint from a moved-out `b.*.s`.
                if (is_stdlib_box_type(ok)) {
                    path_parts.push_back("*");
                    cur = op;
                    continue;
                }
                bool through = is_ref_kind(ok) ||
                    (ok && (ok.kind() == LogosType::Kind::Struct ||
                            ok.kind() == LogosType::Kind::ZonedStruct ||
                            ok.kind() == LogosType::Kind::DstRef));
                if (through) {
                    // S5-D4: only a genuine REFERENCE deref hands the §B6
                    // channel a pointee whose life is the operand's own
                    // provenance. A Box/Rc/user-Deref container OWNS its
                    // content, so the content dies with the container variable
                    // and the root stays the right source.
                    if (is_ref_kind(ok)) cross(ok, op);
                    // The deref'd CONTENT isn't a sibling-decomposable field
                    // of the container — treat like an index step (whole-
                    // container borrow), dropping any field path collected
                    // below the deref.
                    path_parts.clear();
                    cur = op;
                    continue;
                }
                // CEILING PROBE `ptrderef` — MEASURED 2026-08-27: fired 314
                // times across the 447 ledger compiles and closed ZERO rows.
                // NEGATIVE RESULT over a proven-live site: the coverage map
                // of 2026-08-27 counts 46,887 arrivals here across 8060 runs.
                // ⚠ THE PAIRING CLAIM THIS COMMENT USED TO MAKE IS RETIRED.
                // It said `rootkeep` priced "the sibling raw-ptr bails in
                // IndexRead/SliceIndex" and that "both spellings" hold open
                // nothing. `rootkeep` named TWO sites: the IndexRead bail
                // (21,299 arrivals, genuinely priced at 0) and the SliceIndex
                // bail (ZERO arrivals — never reached by anything we compile,
                // therefore never measured). Only ONE spelling was priced.
                // The raw-pointer axis is refuted for the Deref and IndexRead
                // forms and UNMEASURED for SliceIndex.
                //
                // The hypothesis was: the raw-pointer / non-through
                // deref bail loses the ROOT, so `*p` records nothing and is
                // checked by nothing. Root through it anyway (crude: Rust
                // deliberately leaves raw derefs unchecked).
                if (logos::probe::on("ptrderef")) {
                    path_parts.clear();
                    cur = op;
                    continue;
                }
            }
            break;
        } else if (cur.kind() == Code::MethodCall ||
                   cur.kind() == Code::Call ||
                   cur.kind() == Code::AddrOfTemp) {
            // The place is reached THROUGH A CALL: a user Deref/Index impl, or
            // an autoref'd receiver sema lowered to a plain Call. `callsite` is
            // the observational outer half (rule 9) — the whole population of
            // this arm, armed or not.
            (void)logos::probe::on("callsite");
            // LANDED 2026-08-29, priced as `callidxcallonly` (PROBES.md): the
            // place is reached through a call that RETURNS A REFERENCE, so the
            // reference names a place INSIDE the receiver / first argument.
            // Hop to it and keep walking. `index_in_chain` is the DEPOSIT half
            // — visit()'s AddrOfTemp arm records a whole-root borrow only for a
            // path it already believes in, and a call is opaque exactly the way
            // `[i]` is (the returned reference may name ANY part of the
            // receiver), so the flag is the truth here, not a guess. It is NOT
            // set for AddrOfTemp: that is an autoref of a place still in view,
            // and widening it to the whole root broke liblogos-lang 2026-08-27.
            bool p_hop = is_ref_kind(cur.type(pool));
            bool p_idx = p_hop && cur.kind() != Code::AddrOfTemp;
            // CEILING PROBE `callroot` — the widening that is still NOT landed:
            // hop a call whose result is not a reference. A by-value result
            // names no place in its receiver, so this over-refuses by
            // construction; it is kept as the measured alternative.
            if (!p_hop && logos::probe::on("callroot")) p_hop = true;
            if (!p_hop) break;
            ExprRef nxt;
            if (cur.kind() == Code::AddrOfTemp)
                nxt = EAddrOfTempView{cur}.inner();
            else if (cur.kind() == Code::MethodCall)
                nxt = EMethodCallView{cur}.receiver();
            else
                ECallView{cur}.each_arg([&](ExprRef a) { if (!nxt) nxt = a; });
            while (nxt && (nxt.kind() == Code::AddrOfTemp ||
                           nxt.kind() == Code::SliceLit)) {
                nxt = nxt.kind() == Code::AddrOfTemp
                        ? EAddrOfTempView{nxt}.inner()
                        : ESliceLitView{nxt}.base();
            }
            if (!nxt) break;
            path_parts.clear();
            if (p_idx) bp.index_in_chain = true;
            cur = nxt;
            continue;
        } else {
            break;
        }
    }
    if (cur && cur.kind() == Code::VarRef) {
        bp.root = std::string(EVarRefView{cur}.name());
        bp.root_slot = EVarRefView{cur}.var_slot();  // Phase-1
        bp.root_type = cur.type(pool);
        // CEILING PROBE `refwhole` — a place reached THROUGH a reference is
        // recorded as a FIELD borrow of the REFERENCE BINDING, so two
        // projections of one ref never overlap and take_field_borrow_path_'s
        // ref-root exemption skips the mut-binding check. Collapse to the
        // whole root: crude, and in the refusing direction.
        if (logos::probe::on("refwhole") && bp.through_ref) path_parts.clear();
        for (auto it = path_parts.rbegin(); it != path_parts.rend(); ++it) {
            if (!bp.path.empty()) bp.path.push_back('.');
            bp.path.append(*it);
        }
    }
    return bp;
}

// ── Function index (escape analysis) ────────────────────────────────────────
// Program-global symbol→callee maps consulted by escape analysis
// (`result_borrows_self` / `method_self_kind`). The index depends ONLY on the
// program, not on the function being checked — so it is built ONCE per compile
// in borrow_check() and shared (const) by every function's check.
static bool bc_is_borrow_carrying_type(const TypeSets& ts_, TypeRef t) {
    if (!t) return false;
    auto k = t.kind();
    std::string nm = nominal_key(ts_, t);   // WAny: the niche-enum form (F3) too
    // Laundered escape package (`Held<T>`/`HeldAny`: holds an Rc/Arc holder
    // that keeps the arena alive) — never borrow-carrying, including via its
    // type-args (`Held<WArray<WAny>>`). Same exemption the definition-side
    // closure applies; without it the container-element rule below would
    // reject returning the escape hatch — its whole purpose.
    //
    // D1 — the exemption checked in the ABUSE direction (exempt type
    // WRAPPING a borrow-carrying type). DECISION: the exemption still wins
    // HERE, unconditionally, and the type-arg recursion below is not
    // reached. This function answers an ESCAPE question ("may this value
    // leave the referent's scope? — yes, the Rc/Arc share keeps the arena
    // alive"), and that answer is unchanged.
    //
    // ROUND 2 — WHAT THE OLD TEXT CLAIMED, AND WHAT IS ACTUALLY TRUE. It
    // claimed the abuse direction was closed "one level up, by the loan
    // channel". MEASURED: that holds ONLY when the wrapper is built in the
    // frame that later mutates — `let hh = H { h: rc_new(7), b: c.mk() };
    // c.bump()` refuses (/tmp/bcm/c2_rc_exempt.logos, X1) because the loan
    // was recorded right there. Built in a CALLEE it did not: `fn make(c:
    // &C) -> H { … }; let hh = make(&c); let b = hh.b; c.bump()` compiled
    // (X2), and `Option<H>` inherited the same false through the type-arg
    // recursion (X3). The reason was that the loan channel gated on THIS
    // function and therefore inherited the exemption too — and, one level
    // deeper, that `residency_exempt` is applied at REGISTRATION, so `H`
    // never entered `borrow_carrying` at all.
    //
    // FIX (and the decision): the loan channel now has its own predicate,
    // `loan_carrying_type` over `TypeSets::loan_carrying` — the same
    // structural closure computed WITHOUT the residency skip. A loan says
    // "the arena is still being READ"; an Rc share says "the arena is still
    // ALIVE". Those are different claims, and only the second is what the
    // hatch exists to assert. So:
    //   /tmp/bcm/c4_exempt_return.logos  rc=0 — return H past the arena
    //                                     (the hatch's purpose: a RETURN
    //                                      gate, which still asks THIS fn)
    //   /tmp/bcm/c2_rc_exempt.logos      rc=1 — in-frame abuse (unchanged)
    //   X2 (exempt built in a callee)    rc=1 — was rc=0, closed by the
    //                                     loan-channel predicate
    //   X3 (Option<H>)                   rc=1 — same, through type-args
    // NO HOLE IS KNOWN TO REMAIN in the abuse direction; if one turns up,
    // it belongs in `loan_carrying`, not here.
    // Consequently EVERY D1 rule gates on this function rather than on a
    // raw name test — a name test would re-capture Held/HeldAny and kill
    // c4. See also: this function was MEASURED non-guilty for D1 and is
    // otherwise unchanged. It already implements "bc if the name is in the
    // set OR any type-arg is bc"; the mangled `Option__B` / `X$G1$Y` forms
    // never reach it (TypeRefs keep their type-args post-mono, and all name
    // munging lives in reg_bc_name at registration), which is why
    // `Option<B>` is bc here by the type-arg recursion and not by name.
    if (!nm.empty() && ts_.residency_exempt.count(nm) > 0) return false;
    if (!nm.empty() && ts_.borrow_carrying.count(nm) > 0) return true;
    // A generic CONTAINER of a borrow-carrying element carries its elements'
    // borrows (`Vec<WAny>`, `Option<WAny>`, `Box<WAny>`) — even though the
    // buffer sits behind an owning pointer / the payload is a type-param, the
    // value transitively holds a Ref into an arena. (A raw `*mut WAny` has no
    // type-args → stays unchecked, like box_leak — Rust parity.)
    for (auto a : t.type_args())
        if (bc_is_borrow_carrying_type(ts_, a)) return true;
    // D1 round 2, Door G — the STRUCTURAL containers. A tuple and an array
    // hold their element types outside `type_args()`: `(B, i64)` came back
    // NOT borrow-carrying (measured — the destructure's `let __destruct_1:
    // (B,i64) = __destruct_0` spill was not routed through
    // take_ref_borrows at all, so the hop chain broke one step before the
    // binding). The container rule above already says a `Vec<B>` / `Box<B>`
    // carries its elements' borrows; a tuple or an array is the same claim
    // with the elements spelled structurally instead of as type-args.
    if (k == LogosType::Kind::Tuple) {
        for (auto e : t.tuple_elems())
            if (bc_is_borrow_carrying_type(ts_, TypeRef(e))) return true;
        return false;
    }
    if (k == LogosType::Kind::Array || k == LogosType::Kind::Slice)
        return bc_is_borrow_carrying_type(ts_, t.elem());
    return false;
}

static bool bc_loan_carrying_type(const TypeSets& ts_, TypeRef t) {
    if (!t) return false;
    auto k = t.kind();
    std::string nm = nominal_key(ts_, t);
    if (!nm.empty() && ts_.loan_carrying.count(nm) > 0) return true;
    for (auto a : t.type_args())
        if (bc_loan_carrying_type(ts_, a)) return true;
    if (k == LogosType::Kind::Tuple) {
        for (auto e : t.tuple_elems())
            if (bc_loan_carrying_type(ts_, TypeRef(e))) return true;
        return false;
    }
    if (k == LogosType::Kind::Array || k == LogosType::Kind::Slice)
        return bc_loan_carrying_type(ts_, t.elem());
    return false;
}

// D1 round 10 / SP0+SP1 — "a deposit could be written through this value":
// the value IS a `&mut`, or it is an aggregate that transitively holds one.
static bool bc_holds_mut_ref_type(const TypeSets& ts_, TypeRef t) {
    if (!t) return false;
    auto k = t.kind();
    if (k == LogosType::Kind::MutRef) return true;
    std::string nm = nominal_key(ts_, t);
    if (!nm.empty() && ts_.holds_mut_ref.count(nm) > 0) return true;
    for (auto a : t.type_args())
        if (bc_holds_mut_ref_type(ts_, a)) return true;
    if (k == LogosType::Kind::Tuple) {
        for (auto e : t.tuple_elems())
            if (bc_holds_mut_ref_type(ts_, TypeRef(e))) return true;
        return false;
    }
    if (k == LogosType::Kind::Array || k == LogosType::Kind::Slice)
        return bc_holds_mut_ref_type(ts_, t.elem());
    return false;
}

// ── #77 round 2 / SEED — "a borrow could be EXTRACTED from this value" ──────
//
// THE DEFECT, measured at the SUMMARY (LOGOS_DUMP_FLOWS=pick):
//   `struct H { r: &i64 }  fn pick(h: H) -> &i64 { return h.r; }`
//     → `sp$pick__f__H: result<-0  EXACT  (rounds=2)`
// A by-VALUE struct param whose SHARED-ref field is returned summarised as
// retaining NOTHING — and, worse, said EXACT about it, so #77's new
// return-escape door trusted the empty mask and the caller
// (`let t = 9; let h = H{r:&t}; return pick(h);`) compiled rc=0.
//
// `can_carry` asked four predicates and none of them answers for this shape:
// `H` is not a ref, not `#[borrow_carrying]` (that attribute is DECLARED),
// not loan-carrying (that set only propagates NAMED carriers), and
// `bc_holds_mut_ref_type` is `&mut`-only by construction — round 11 / X2 fixed
// exactly this hole for the `&mut` half and left the `&` half open.
// `ts_.holds_any_ref` is the fixpoint #71 already built for the same question
// on the checker's side (`type_may_carry_borrow` consults it); the summarizer
// simply never asked it, so the two channels disagreed about the same type.
// Adding it only ever ADDS flows — every consumer of a mask bit widens, none
// narrows — which is the direction this analysis is allowed to err in.
static bool bc_holds_any_ref_type(const TypeSets& ts_, TypeRef t) {
    if (!t) return false;
    auto k = t.kind();
    if (is_ref_kind(t)) return true;
    std::string nm = nominal_key(ts_, t);
    if (!nm.empty() && ts_.holds_any_ref.count(nm) > 0) return true;
    for (auto a : t.type_args())
        if (bc_holds_any_ref_type(ts_, a)) return true;
    // A raw pointer TO a reference carries one: `*const &'a i64`.
    if (k == LogosType::Kind::Ptr) return bc_holds_any_ref_type(ts_, t.pointee());
    if (k == LogosType::Kind::Tuple) {
        for (auto e : t.tuple_elems())
            if (bc_holds_any_ref_type(ts_, TypeRef(e))) return true;
        return false;
    }
    if (k == LogosType::Kind::Array || k == LogosType::Kind::Slice)
        return bc_holds_any_ref_type(ts_, t.elem());
    return false;
}

struct FnIndex {
    std::unordered_map<std::string, lir_view::FunctionView>              by_name;
    std::unordered_map<std::string, std::vector<lir_view::FunctionView>> by_base;
    // #83: the MONO TEMPLATE KEY spelling (`bare_fn_name` of the LIR name —
    // signature tail and package prefix stripped). Mono writes its own
    // worklist key as the callee of a devirtualised generic method call, and
    // that key is not any function's name. See resolve_call_flow.
    std::unordered_map<std::string, std::vector<lir_view::FunctionView>> by_bare;
    // A trait's body-less method signatures, keyed `<trait identity>::<method>`
    // (TRAITDECL_OF): what a call on a type parameter bounded by it means.
    std::unordered_map<std::string, lir_view::FunctionView>              by_traitdecl;
    // The same, keyed by the trait's bare name: a trait object's type names
    // its trait by spelling only.
    std::unordered_map<std::string, std::vector<lir_view::FunctionView>> by_traitdecl_tail;
    // Trait declarations by identity (`pkg::Name`) and by bare name: what an
    // associated type's bounds are read from (`B::Item` with `type Item: Tr`).
    std::unordered_map<std::string, lir_view::TraitView>                 trait_by_id;
    std::unordered_map<std::string, std::vector<lir_view::TraitView>>    trait_by_name;
    // Post-mono method templates (LProgram::method_templates) by method name.
    std::unordered_map<std::string, std::vector<lir_view::FunctionView>> template_by_base;
    // ADR 0029 S3.1: each closure literal's body function (LProgram::
    // closure_bodies), by the address of the block it shares with the literal.
    std::unordered_map<const uint8_t*, lir_view::FunctionView>          closure_by_body;
};

static FnIndex build_fn_index(const lir::LProgram& prog) {
    FnIndex idx;
    for (auto& cf : prog.closure_bodies)
        if (auto b = cf.body()) idx.closure_by_body.emplace(b.addr(), cf);
    {   // post-mono this indexes thousands of fns; reserve to skip the rehashes.
        size_t cnt = prog.functions.size() + prog.specializations.size();
        for (auto& sd : prog.structs) cnt += sd.methods().size();
        // Stage E: LImplBlock.methods was always empty (never populated) — gone.
        idx.by_name.reserve(cnt);
    }
    auto add = [&](const LFunctionPtr& f) {
        if (!f) return;
        idx.by_name.emplace(std::string(f.name()), f);
        if (!f.method_base().empty()) idx.by_base[std::string(f.method_base())].push_back(f);
        idx.by_bare[std::string(bare_fn_name(f.name()))].push_back(f);
        if (std::string_view id = f.traitdecl_of(); !id.empty()) {
            idx.by_traitdecl.emplace(std::string(id), f);
            // `<pkg>::<Trait>::<method>` → `<Trait>::<method>`.
            auto m = id.rfind("::");
            auto t = m == std::string_view::npos || m == 0 ? std::string_view::npos : id.rfind("::", m - 1);
            idx.by_traitdecl_tail[std::string(t == std::string_view::npos ? id : id.substr(t + 2))].push_back(f);
        }
    };
    for (auto& f  : prog.functions)       add(f);
    for (auto& f  : prog.specializations) add(f);
    for (auto& f  : prog.trait_decls)     add(f);
    for (auto& t : prog.traits) {
        if (!t) continue;
        std::string nm(t.name());
        idx.trait_by_id.emplace(t.pkg().empty() ? nm : std::string(t.pkg()) + "::" + nm, t);
        idx.trait_by_name[nm].push_back(t);
    }
    for (auto& f : prog.method_templates) {
        if (f && !f.method_base().empty()) idx.template_by_base[std::string(f.method_base())].push_back(f);
        // A call's recorded symbol may name the template itself (a partial
        // specialization's method, `PkdB$G1$u64__tag__g__ref_PkdB$G1$T`): it is
        // found by that name, never by composing `<Type>__<method>__`.
        if (f) idx.by_name.emplace(std::string(f.name()), f);
    }
    for (auto& sd : prog.structs) sd.each_method([&](lir_view::FunctionView m) { add(m); });
    // A struct specialization's methods (the bound-discriminated twin
    // `impl<T: Copy + Frozen> P<T>`) are found by their own symbols too.
    for (auto& sd : prog.struct_specializations) sd.each_method([&](lir_view::FunctionView m) { add(m); });
    // Stage E: impl-block methods were never stored on LImplBlock (always empty);
    // trait-impl methods (Index, Deref, …) live on prog.functions / struct methods.
    return idx;
}

// ── D1 round 8 / THE UNIFICATION: ONE REF-PROVENANCE GRAPH ─────────────────
//
// THE DEFECT THE PIECEWISE APPROACH HAS. Rounds 5-7 grew a recorder and a
// chase at each POSITION the leak was witnessed at: `reborrow_referent` for a
// `let`, `note_struct_lit_reborrows` for a struct literal, `prescan_referent`
// for the NLL pre-pass, `note_alias` for the summarizer, `rehome_reborrow` /
// `resolve_place_reborrow` for the two place walks. Each learned exactly the
// shapes its witness spelled, so the machinery leaked at every position it was
// NOT taught — measured twice more in hunt 8:
//   U0  `let rc: &C = &c; let rc2: &C = rc; cur.batch(rc2);` held across a
//       `c.bump()` COMPILES, while the one-hop spelling refuses. The chase was
//       not one hop short: it resolved rc2 → c correctly and handed back the
//       ENDPOINT, discarding `rc` — the node that actually holds c's loan.
//   U1  `let mut r2: &mut Vec<B> = h.r;` records NOTHING, because the shape
//       gate accepted only AddrOf / AddrOfTemp / VarRef; `r2.push(…)` then
//       launders a loan that the inline `h.r.push(…)` refuses.
// Both are one sentence: the graph must be recorded from EVERY shape that
// names a place, and resolved to the TRANSITIVE CLOSURE, not the endpoint.
//
// THE STRUCTURE. `RefGraph` is the single edge store + the single resolve.
// Three INSTANCES survive, and they are three passes, not three graphs — the
// difference between them is a stated RETRACTION POLICY, not a second
// implementation or a second shape enumeration:
//   • the checker's `refs_`        — FLOW-SENSITIVE: `set()` replaces, a
//                                    non-reborrow write erases (the fact must
//                                    not outlive the binding).
//   • the pre-pass's `prescan_refs_` — MONOTONE `add()`: a whole-body union
//                                    that only ever EXTENDS an NLL live range,
//                                    and must not be retracted by a later
//                                    branch it never saw.
//   • the summarizer's `alias_`    — MONOTONE `add()`: the body is walked to a
//                                    fixpoint, so a later re-binding may not
//                                    retarget what an earlier pass deposited.
// `each_root` is the one resolve for all three (it was already the summarizer's
// — this moves it under the store both sides share). `endpoint()` is the
// single-name VIEW for the two consumers that must answer with one name; it is
// the same walk, stopped early, and it replaces `rehome_reborrow`'s ad-hoc
// 8-hop bounded chase (the hop cap was the cycle guard; a visited set is).
struct RefGraph {
    // Keys and values are DOTTED PLACES ("h", "h.r", "h.r.p"), not bindings —
    // the identity `h.r == vs` is not expressible over binding names (round 6).
    // The value is a VECTOR because one reference may name two places
    // (`if c { &a } else { &b }`), and because the monotone instances union.
    std::unordered_map<std::string, std::vector<std::string>> e_;

    bool empty() const { return e_.empty(); }
    void clear() { e_.clear(); }
    const std::vector<std::string>* find(const std::string& p) const {
        auto it = e_.find(p);
        return it == e_.end() ? nullptr : &it->second;
    }
    // FLOW-SENSITIVE write. An empty source list ERASES: a write that is not a
    // reborrow retracts, so the map never outlives the fact.
    void set(const std::string& p, std::vector<std::string> s) {
        s.erase(std::remove(s.begin(), s.end(), p), s.end());
        if (s.empty()) e_.erase(p);
        else           e_[p] = std::move(s);
    }
    // MONOTONE write.
    void add(const std::string& p, const std::string& s) {
        if (p.empty() || s.empty() || s == p) return;
        auto& v = e_[p];
        if (std::find(v.begin(), v.end(), s) == v.end()) v.push_back(s);
    }
    void erase(const std::string& p) { e_.erase(p); }
    // Every recorded place strictly UNDER `root` ("hh" → "hh.r", "hh.i.r").
    // The sub-place view of the same store: a reference to a whole aggregate
    // reaches what its fields reborrow, and only the field places carry those
    // edges (round 6: `h.r == vs` is not expressible over binding names).
    template <class F> void each_under(const std::string& root, F&& f) const {
        if (root.empty()) return;
        std::string pfx = root + ".";
        for (auto& [k, v] : e_) {
            (void)v;
            if (k.size() > pfx.size() && k.compare(0, pfx.size(), pfx) == 0) f(k);
        }
    }
    // Re-binding a root retracts every place recorded UNDER it: the old value
    // is gone, so `root.f` no longer names whatever it used to reborrow.
    void erase_under(const std::string& root) {
        std::string pfx = root + ".";
        for (auto it = e_.begin(); it != e_.end(); )
            if (it->first.size() > pfx.size() &&
                it->first.compare(0, pfx.size(), pfx) == 0) it = e_.erase(it);
            else ++it;
    }
    // THE ONE RESOLVE. `f` is called on `start` and on EVERY place reachable
    // from it, each exactly once. Cycle-safe by the visited set (a self-edge is
    // refused at insertion, but that is then a property of this walk rather
    // than of every caller).
    template <class F> void each_root(const std::string& start, F&& f) const {
        if (start.empty()) return;
        if (e_.empty()) { f(start); return; }
        std::vector<std::string> stack{start}, seen;
        while (!stack.empty()) {
            std::string n = std::move(stack.back());
            stack.pop_back();
            if (std::find(seen.begin(), seen.end(), n) != seen.end()) continue;
            seen.push_back(n);
            f(n);
            if (auto* v = find(n)) for (auto& r : *v) stack.push_back(r);
        }
    }
    // ── D1 round 11 / X3: THE SAME WALK, PREFIX-AWARE ─────────────────────
    //
    // `each_root` is a FLAT map walk: it follows the edges recorded on the
    // exact string it is handed. That is enough while every edge is keyed by a
    // ROOT, and wrong as soon as they are keyed by PLACES — `inn -> h.i` plus
    // `h.i.r -> v` must answer `inn.r` ⇒ {inn.r, h.i.r, v}, and the flat walk
    // finds no edge on "inn.r" at all. So a place also inherits what its
    // PROPER PREFIXES reborrow, with the remaining suffix re-attached: if
    // `inn` names `h.i`, then `inn.r` names `h.i.r`.
    //
    // This lives on the STORE, next to the walk it generalises, because both
    // instances need it for the same reason. Duplicating it into the
    // summarizer was the measurement stand-in of round 11 and is exactly the
    // mistake round 8 charged for (one shape enumeration, one resolve).
    template <class F> void each_root_place(const std::string& start, F&& f) const {
        if (start.empty()) return;
        if (e_.empty()) { f(start); return; }
        std::vector<std::string> stack{start}, seen;
        while (!stack.empty()) {
            std::string n = std::move(stack.back());
            stack.pop_back();
            if (std::find(seen.begin(), seen.end(), n) != seen.end()) continue;
            if (seen.size() > 512) break;          // bound, as elsewhere here
            seen.push_back(n);
            f(n);
            if (auto* v = find(n)) for (auto& r : *v) stack.push_back(r);
            for (size_t d = n.find('.'); d != std::string::npos;
                 d = n.find('.', d + 1)) {
                std::string pre = n.substr(0, d), suf = n.substr(d);
                if (auto* v = find(pre))
                    for (auto& r : *v) stack.push_back(r + suf);
            }
        }
    }
    // The single-name VIEW of the same walk: follow the first edge to a
    // terminal. For the two consumers whose contract is one name (a written
    // place's root, a receiver's root); every consumer that can take a SET
    // takes each_root instead — that is what U0 turns on.
    std::string endpoint(std::string cur) const {
        std::vector<std::string> seen;
        while (!cur.empty()) {
            if (std::find(seen.begin(), seen.end(), cur) != seen.end()) break;
            seen.push_back(cur);
            auto* v = find(cur);
            if (!v || v->empty() || v->front() == cur) break;
            cur = v->front();
        }
        return cur;
    }
};

// The ROOT BINDING of a dotted place ("h.r.p" -> "h"). A dotted place names a
// variable only through its root; the loan channels are keyed by variable.
static std::string ref_place_root(const std::string& p) {
    auto d = p.find('.');
    return d == std::string::npos ? p : p.substr(0, d);
}

// ── THE ONE SHAPE WALKER ───────────────────────────────────────────────────
//
// Every SOURCE PLACE a reference-valued expression names. This is the union of
// what the five old recorders accepted, and it is the half U1 was missing:
//   VarRef / AddrOf / AddrOfTemp          — the three the old gate allowed;
//   FieldRead / TupleIndex / IndexRead /
//   SliceIndex / Deref chains             — U1 (`h.r`, `&mut *h.r`), yielding
//                                           the DOTTED place while every step
//                                           is a field read, the bare root
//                                           once an index/tuple step makes the
//                                           rest unnameable;
//   Cast / IfExpr / BlockExpr             — transparent, both arms.
// A RAW-POINTER projection or deref yields NOTHING, exactly as every other
// walk in this file (Rust parity: the pointee is not tied to the local holding
// the pointer). Call/MethodCall results are deliberately NOT here: what a
// callee returns is the borrow-flow SUMMARY's question, and answering it from
// the shape would be a guess.
static void ref_source_places(lir_view::ExprRef val, const TypePoolImpl* pool,
                              std::vector<std::string>& out, int depth = 0) {
    using namespace lir_view;
    using Code = lir_schema::expr::Code;
    if (!val || depth > 8) return;
    switch (val.kind()) {
        case Code::AddrOf: {
            std::string n(EAddrOfView{val}.var_name());
            if (!n.empty()) out.push_back(std::move(n));
            return;
        }
        case Code::AddrOfTemp:
            ref_source_places(EAddrOfTempView{val}.inner(), pool, out, depth + 1);
            return;
        // ⚠ THE ARRAY→SLICE COERCION IS TRANSPARENT TO PROVENANCE, and this was
        // the ONE walker of four that did not say so. prov_of, taint_of and
        // collect_ref_sources_paths all have the arm; here a SliceLit matched
        // nothing, the projection loop below broke with `cur` still the
        // SliceLit, the terminal-VarRef test failed, and the walk yielded no
        // source place at all.
        // MEASURED as the SECOND of two independent blockers: opening the type
        // gate in is_reborrow_ref_kind closed the `&dyn Tr` twin (rc 0 ->
        // refused) and left `let s: &[B] = &w;` still admitted, which is what
        // separates the two. Only BASE_PTR can carry provenance; the length is
        // a scalar.
        case Code::SliceLit:
            ref_source_places(ESliceLitView{val}.base(), pool, out, depth + 1);
            return;
        case Code::Cast:
            ref_source_places(ECastView{val}.operand(), pool, out, depth + 1);
            return;
        case Code::IfExpr:
            ref_source_places(EIfExprView{val}.then_val(), pool, out, depth + 1);
            ref_source_places(EIfExprView{val}.else_val(), pool, out, depth + 1);
            return;
        case Code::BlockExpr:
            ref_source_places(EBlockExprView{val}.result(), pool, out, depth + 1);
            return;
        // ── D1 round 12 / A0: A MATCH IS A TRANSPARENT MULTI-ARM VALUE ─────
        //
        // `let s: &mut Vec<B> = match k { 1 => &mut vs, _ => &mut ws };`
        // ADMITTED a later `c.bump()` while the `if`-`else` twin one line
        // above REFUSED it. The two walkers over the SAME shape space had
        // drifted: the summarizer's `taint_of` (borrow_flow_summary.inc, the
        // `Code::MatchExpr` arm) already unioned the arms, this one did not.
        //
        // That drift is exactly what round 8 charged for: ONE shape
        // enumeration, not one per walker. Every arm below IfExpr's — Cast,
        // IfExpr, BlockExpr, MatchExpr — must be added to BOTH walkers in the
        // same step, or the next one-shape omission is re-introduced silently
        // (nothing reds: an over-permissive walker never breaks a working
        // program; only a hand-written refusal witness sees it).
        //
        // The scrutinee is deliberately NOT a source: a match yields one of
        // its ARM values, never the thing it discriminated on. Pattern
        // BINDINGS that carry the scrutinee's places are a separate rule and
        // live in `propagate_pat_loans`.
        case Code::MatchExpr:
            EMatchExprView{val}.each_arm([&](EMatchArmRef arm) {
                ref_source_places(arm.value(), pool, out, depth + 1);
            });
            return;
        // D1 round 13 / P0c: `?` IS TRANSPARENT, and this was the one walker
        // that did not say so — `taint_of`, the summarizer's operand walker
        // and `scan_uses_expr` all carry a `Try` arm. Without it a Try does not even reach the default
        // path as a no-op: it falls INTO the projection loop below, breaks at
        // a non-VarRef and yields nothing, so `let s: &mut Vec<B> =
        // pick(&mut vs)?;` names no source place at all while the direct-
        // return twin `pickd(&mut vs)` refuses.
        // D1 round 13 / P1: an ARRAY LITERAL names what its ELEMENTS name.
        // The read side of the whole-container convention above: the array
        // place is the key every element's edge is recorded on, so the value
        // stored there is the UNION of the elements' sources. `let arr =
        // [&mut vs];` therefore records `arr -> vs`, and `arr[0]` (which the
        // index step answers as `arr`) resolves through it.
        case Code::ArrLit:
            EArrLitView{val}.each_elem([&](ExprRef ev) {
                ref_source_places(ev, pool, out, depth + 1);
            });
            return;
        default: break;
    }
    auto is_rawptr = [&](ExprRef r) {
        return r && r.type(pool) && r.type(pool).kind() == LogosType::Kind::Ptr;
    };
    ExprRef cur = val;
    std::vector<std::string> fields;   // outermost first
    bool path_ok = true;
    while (cur) {
        Code k = cur.kind();
        if (k == Code::FieldRead) {
            auto r = EFieldReadView{cur}.receiver();
            if (is_rawptr(r)) return;
            if (path_ok) fields.emplace_back(EFieldReadView{cur}.field());
            cur = r; continue;
        }
        // ── D1 round 13 / P1, door 2: A TUPLE STEP IS A PATH STEP ──────────
        //
        // `let t = (&mut vs, 0); let s = t.0;` ADMITTED a later `c.bump()`
        // while the struct twin `H { r }` REFUSED it: this walk dropped
        // `path_ok` on a tuple step and answered the bare ROOT `t`, and
        // `each_root("t")` never reaches `t.0`'s target. A tuple index is a
        // CONSTANT and a place segment is a string, so "t.0" is representable
        // with no key-format change at all — `ref_place_root` still answers
        // "t", `erase_under("t")` still retracts it, and the §B6 channel
        // already MINTS exactly this spelling (collect_ref_sources_paths'
        // TupleLit arm). A source field name can never be a numeral, so the
        // numeric segment cannot alias a struct field.
        if (k == Code::TupleIndex) {
            auto r = ETupleIndexView{cur}.receiver();
            if (is_rawptr(r)) return;
            if (path_ok)
                fields.emplace_back(std::to_string(ETupleIndexView{cur}.index()));
            cur = r; continue;
        }
        // ── AN INDEX STEP NAMES THE CONTAINER, WHOLE ───────────────────────
        //
        // An array index is NOT a static path component: `arr[i]` with a
        // dynamic `i` cannot be named, and a per-element key would be unsound
        // in the RETRACTION direction (under the flow-sensitive `set()` a
        // write to `arr[i]` cannot retract one element). So the element edge
        // is keyed at the ARRAY PLACE itself — whole-element granularity,
        // which is this file's own stated convention for arrays
        // (collect_ref_sources_paths' ArrLit arm: "every element lands on
        // `path`"). The step therefore keeps the path and appends NOTHING,
        // instead of collapsing to the root: `h.a[0]` answers `h.a`, the
        // place the element edge is recorded on, and never a place that was
        // not written. A dynamic index takes the same answer as a constant
        // one, so an unnameable index does not silently drop the edge.
        if (k == Code::IndexRead) {
            auto r = EIndexReadView{cur}.receiver();
            if (is_rawptr(r)) return;
            cur = r; continue;
        }
        if (k == Code::SliceIndex) {
            auto s = ESliceIndexView{cur}.slice();
            if (is_rawptr(s)) return;
            cur = s; continue;
        }
        if (k == Code::Deref) {
            auto op = EDerefView{cur}.operand();
            if (is_rawptr(op)) return;      // raw deref — unchecked
            cur = op; continue;
        }
        break;
    }
    if (!cur || cur.kind() != Code::VarRef) return;
    std::string p(EVarRefView{cur}.name());
    if (p.empty()) return;
    if (path_ok)
        for (auto it = fields.rbegin(); it != fields.rend(); ++it) { p += '.'; p += *it; }
    out.push_back(std::move(p));
}

// ── THE ONE STORE ENUMERATION (D1 round 9 / S1) ────────────────────────────
//
// Round 8 unified the SHAPE walker (`ref_source_places`) and the STORE and the
// RESOLVE (`RefGraph`), but the FEEDING stayed split: the checker learned a
// struct-literal door (`note_struct_lit_reborrows`) and a field-write door,
// and the summarizer got neither — its `note_alias` was called only from
// `walk_stmt`'s Let/Assign, behind an `is_mut_ref(VALUE)` gate that a struct
// literal cannot pass. S1 is the bill: `fn stash(c: &C, v: &mut Vec<B>) { let
// mut h: Inner = Inner { r: v }; h.r.push(c.mk()); }` loses `out1` ENTIRELY
// (no summary line at all), while its local-alias twin summarises correctly.
//
// This is that enumeration, written ONCE: `sink(place, value)` for the
// destination itself and, recursively, for every field place a NESTED
// aggregate literal stores into. Both instances of the graph are fed through
// it. What stays per-instance is the POLICY applied to each pair, which is
// what the three instances were always defined to differ by:
//   • the checker resolves each pair to the transitive closure and RETRACTS
//     by PLACE (flow-sensitive `set`);
//   • the summarizer charges both ends to their ROOT (its map is keyed by
//     name, because `taint_` is) and only ever ADDS (monotone, because the
//     body is walked to a fixpoint).
template <class Sink>
static void each_ref_store(const std::string& dest, lir_view::ExprRef val,
                           Sink&& sink, int depth = 0) {
    using Code = lir_schema::expr::Code;
    if (dest.empty() || !val || depth > 8) return;
    sink(dest, val);
    if (val.kind() == Code::StructLit) {
        lir_view::EStructLitView{val}.each_field(
            [&](std::string_view fname, lir_view::ExprRef fv) {
                if (!fname.empty())
                    each_ref_store(dest + "." + std::string(fname), fv, sink, depth + 1);
            });
        return;
    }
    // D1 round 13 / P0-P1: an ENUM PAYLOAD and a TUPLE ELEMENT are stored
    // places exactly like a struct field, spelled with the payload/element
    // INDEX (the numeric segment `collect_ref_sources_paths`' TupleLit arm
    // already mints in the §B6 channel — a source field name can never be a
    // numeral, so the two segment alphabets cannot collide). Without them
    // `E::Some(&mut vs)` and `(&mut vs, 0)` record no place at all, and every
    // consumer downstream — the pattern binding of P0b, the `t.0` read of P1
    // — resolves to nothing.
    //
    // An ARRAY LITERAL is NOT enumerated per element here, and that is the
    // decision the dynamic index forces: `arr[i]` cannot be named, so an
    // element key could never be read back for a dynamic index and could not
    // be retracted element-wise by the flow-sensitive `set()`. Its edge is
    // keyed at the ARRAY PLACE itself — the `sink(dest, val)` above, with the
    // ArrLit as the value — and `ref_source_places`' ArrLit arm unions the
    // elements' sources onto it. Whole-container granularity, in both
    // directions, exactly as the §B6 channel already does.
    if (val.kind() == Code::TupleLit) {
        uint32_t i = 0;
        lir_view::ETupleLitView{val}.each_elem(
            [&](lir_view::ExprRef ev) {
                each_ref_store(dest + "." + std::to_string(i++), ev, sink, depth + 1);
            });
        return;
    }
    if (val.kind() == Code::EnumLitData) {
        uint32_t i = 0;
        lir_view::EEnumLitDataView{val}.each_payload(
            [&](lir_view::ExprRef pv) {
                each_ref_store(dest + "." + std::to_string(i++), pv, sink, depth + 1);
            });
        return;
    }
}
// The same enumeration MINUS the destination itself, for the callers that
// apply a different (declared-type) gate to the binding than to its places.
template <class Sink>
static void each_nested_ref_store(const std::string& dest, lir_view::ExprRef val,
                                  Sink&& sink) {
    if (dest.empty() || !val) return;
    // The SAME enumeration with the destination itself filtered out, rather
    // than a second (StructLit-only) copy of its first step — that copy is
    // what kept every aggregate kind `each_ref_store` learns from reaching
    // this door (D1 round 13 / P0: the enum-payload place).
    each_ref_store(dest, val,
        [&](const std::string& place, lir_view::ExprRef v) {
            if (place != dest) sink(place, v);
        });
}

#include "borrow_flow_summary.inc"
#include "borrow_bir.inc"

// P2-10: a generic template and each of its monomorphizations are checked
// separately and report the SAME borrow error (same context/line/message —
// `bare_fn_name` strips the mono suffix). De-duplicate identical diagnostics
// so the user sees one error, not one per instantiation.
static void dedupe_diags(std::vector<Diag>& ds) {
    std::vector<Diag> uniq;
    uniq.reserve(ds.size());
    std::unordered_set<std::string> seen;
    for (auto& d : ds) {
        std::string key = std::to_string((int)d.level) + "\x1f" +
                          std::to_string(d.line) + "\x1f" + d.context +
                          "\x1f" + d.message;
        if (seen.insert(key).second) uniq.push_back(std::move(d));
    }
    ds = std::move(uniq);
}

// ── Pass entry point ────────────────────────────────────────────────────────

namespace {
// LOGOS_BC_DEFER_AUDIT: the deferred functions (by name) no later check reached.
struct DeferAudit {
    bool on = [] { const char* e = std::getenv("LOGOS_BC_DEFER_AUDIT"); return e && e[0] && e[0] != '0'; }();
    std::set<std::string> open;
    size_t deferred = 0, not_emitted = 0;
    ~DeferAudit() {
        if (!on) return;
        std::fprintf(stderr, "bc-defer-audit: %zu deferred, %zu never checked\n", deferred, open.size());
        std::fprintf(stderr, "bc-defer-audit: %zu deferred, not in the final program\n", not_emitted);
        for (auto& n : open) std::fprintf(stderr, "bc-defer-audit: never checked: %s\n", n.c_str());
    }
};
DeferAudit g_defer_audit;
}  // namespace

static int g_bc_workers = 1;
void set_borrow_check_workers(int workers) { g_bc_workers = workers; }

lir::LProgram borrow_check(lir::LProgram prog, bool generic_templates_only,
                           const std::function<bool(lir_view::FunctionView)>& defer) {
    // The same naming context mono and mlir-gen install. Without it an instance
    // name composed HERE (`Option__Buffer$G1$slice_u8`) lacks the module fold
    // the definition was recorded under (`Option__Buffer$M<id>$G1$slice_u8`),
    // and every by-name lookup of a module type's generic instance — move-ness
    // of an enum payload, a struct's drop fields, BIR's field regions — missed
    // silently. Measured: 800+ such misses in one Memoria fixture.
    TypeModuleScope _type_module_scope(&prog.pkg_module_ids);
    LangItemsScope _lang_items_scope(&prog.lang_items);
    auto checkable = [&](lir_view::FunctionView fn) {
        if (fn.is_extern())           return false;
        // A signature-only stub (mono's binary-symbol fast path: the body is in
        // a linked archive, checked when that archive was built) has nothing
        // to check; running the checker over it cost ~6.7K empty evaluations
        // per compile of a trivial program.
        if (!fn.body())               return false;
        // Skip functions loaded from a precompiled binary module (.writ0 in a
        // `-L` archive): they were already borrow-checked when THEIR layer was
        // built, so re-checking them on every downstream/user compile is pure
        // waste. User code + user-side generic INSTANTIATIONS
        // (from_binary_module=false) still run.
        if (fn.from_binary_module())  return false;
        // The same for an INSTANCE of such a module's generic template: the
        // template was checked generically by its library's pre-mono pass.
        if (fn.instance_of_binary())  return false;
        // A method of a generic impl or struct is generic by the IMPL's
        // parameters (IMPL_TYPE_PARAMS) even with none of its own.
        bool is_generic = !fn.type_params_empty() || !fn.impl_type_params_empty();
        // P2-10: a dedicated PRE-mono pass (generic_templates_only) checks generic
        // fn bodies directly — so a generic that is never instantiated (no
        // specialization) is still borrow-checked (Rust parity). The POST-mono
        // pass checks concrete fns + specializations and ignores leftover generics.
        // ADR 0041: a body that holds an opaque value is checked unrevealed too.
        return generic_templates_only ? (is_generic || fn.mentions_opaque()) : !is_generic;
    };
    std::vector<lir_view::FunctionView> to_check;
    auto wanted = [&](lir_view::FunctionView fn) {
        if (!checkable(fn)) return false;
        if (!defer || generic_templates_only || !defer(fn)) return true;
        if (g_defer_audit.on) { ++g_defer_audit.deferred; g_defer_audit.open.insert(std::string(fn.name())); }
        return false;
    };
    for (auto& fn : prog.functions)       if (wanted(fn)) to_check.push_back(fn);
    for (auto& fn : prog.specializations) if (wanted(fn)) to_check.push_back(fn);
    for (auto& sd : prog.structs)
        sd.each_method([&](lir_view::FunctionView m) { if (wanted(m)) to_check.push_back(m); });
    if (g_defer_audit.on && !defer)
        for (auto fn : to_check) g_defer_audit.open.erase(std::string(fn.name()));
    // The final check: a deferred body mono did not keep (an upstream instance only the
    // round's program reached) is neither emitted nor run, so nothing is left to check.
    if (g_defer_audit.on && !defer && !generic_templates_only) {
        std::set<std::string> present;
        for (auto& fn : prog.functions)       present.insert(std::string(fn.name()));
        for (auto& fn : prog.specializations) present.insert(std::string(fn.name()));
        for (auto& sd : prog.structs) sd.each_method([&](lir_view::FunctionView m) { present.insert(std::string(m.name())); });
        g_defer_audit.not_emitted += std::erase_if(g_defer_audit.open, [&](const std::string& n) { return !present.count(n); });
    }
    // ADR 0045 R5n: the tables below serve the checked functions only.
    static const bool eager = [] {
        const char* e = std::getenv("LOGOS_BC_LAZY");
        return (e && std::string_view(e) == "0") || std::getenv("LOGOS_DUMP_FLOWS") ||
               std::getenv("LOGOS_DUMP_FLOW_ITERS");
    }();
    if (to_check.empty() && !eager) { dedupe_diags(prog.diags.diags); return prog; }
    const TypeSets ts = build_type_sets(prog);
    // Escape-analysis callee index — built ONCE here, shared (const) by every
    // function's check below.
    const FnIndex fn_index = build_fn_index(prog);
    // D1 round 3 / F3 — borrow-flow summaries. Computed ONCE here (the whole
    // program is in hand), consumed by every function's check below.
    //
    // ── #83: THEY RUN IN THE PRE-MONO PASS TOO, AND THAT IS HALF THE FIX ───
    //
    // They used to be POST-mono only, on the argument that the pre-mono
    // generic-template pass runs exclusivity-only over TypeVar bodies "where
    // neither the bc-type predicates nor callee resolution mean anything".
    // MEASURED FALSE for callee resolution: `resolve_method_flow` narrows by
    // the receiver's type, and when a TypeVar receiver narrows to nothing it
    // falls to `agree()` over every same-named method — which answers exactly
    // when all of them agree, TypeVar or not.
    //
    // The half it closes: a generic fn that is NEVER INSTANTIATED is checked
    // ONLY in this pass, so with `flows == {}` every call in its body was
    // summary-blind. `pub fn bad<T: Tr>(h: &H<T>) -> str { let o =
    // String::from("hello"); return h.t.thru(o.as_str()); }` with no call site
    // compiled rc 0 and refuses now (fail/bc_esc_generic_uninst_dangle); the
    // twin whose callee returns `self.s` still admits
    // (pass/bc_esc_generic_uninst_admit), because the summary is consulted,
    // not guessed.
    //
    // PRICED, not assumed: full tree rebuild (51 logos targets, stdlib
    // lang/mem/std + lforge + memoria + examples) is GREEN with this on, and
    // the summarizer's second run is inside the build's noise (2m53s with,
    // 3m09s without, same tree, same box).
    FlowSummaryMap flows;
    {
        FlowSummarizer fs(prog, ts, fn_index, flows);
        fs.run();
        // H2/H3: the iteration counts are now CONVERGENCE counts, not budget
        // usage — they are the evidence that the derived bounds are slack.
        if (std::getenv("LOGOS_DUMP_FLOW_ITERS"))
            fprintf(stderr, "[flow-iters] fns=%zu rounds=%u max_body_passes=%u\n",
                    flows.size(), fs.rounds_used(), fs.max_body_passes());
        if (const char* df = std::getenv("LOGOS_DUMP_FLOWS")) {
            std::string filt(df);
            for (auto& [nm, s] : flows) {
                if (filt != "1" && nm.find(filt) == std::string::npos) continue;
                if (!s.available) { fprintf(stderr, "[flow] %s: UNAVAILABLE\n", nm.c_str()); continue; }
                if (filt == "1" && !s.to_result && [&]{
                        for (auto m : s.to_outparam) if (m) return false;
                        return true; }()) continue;
                fprintf(stderr, "[flow] %s: result<-%#llx", nm.c_str(),
                        (unsigned long long)s.to_result);
                for (uint32_t j = 0; j < s.nparams; ++j)
                    if (s.to_outparam[j])
                        fprintf(stderr, " out%u<-%#llx", j,
                                (unsigned long long)s.to_outparam[j]);
                fprintf(stderr, "%s  (rounds=%u)\n",
                        s.over_approx ? "  OVER" : "  EXACT", fs.rounds_used());
            }
        }
    }

    // ADR 0049 R4: the bodies on the pool, as rustc's per-body `mir_borrowck`.
    // A body's verdict depends on the body and the tables above, all const;
    // the verdicts are reported in body order, so the schedule shows nowhere.
    // A probe that prints per body runs serially.
    static const bool probing = std::getenv("LOGOS_BC_SLOW") || std::getenv("LOGOS_BIR_DUMP") ||
                                std::getenv("LOGOS_DL_DUMP");
    std::vector<BirVerdict> verdicts(to_check.size());
    on_pool(int(to_check.size()), probing ? 1 : g_bc_workers, [&](int i) {
        TypeModuleScope tms(&prog.pkg_module_ids);
        LangItemsScope lis(&prog.lang_items);
        verdicts[size_t(i)] = bir_check(to_check[size_t(i)], prog, ts, fn_index, &flows);
    });
    for (size_t i = 0; i < to_check.size(); ++i) {
        const lir_view::FunctionView fn = to_check[i];
        BirVerdict& v = verdicts[i];
        // ADR 0028 S7: the BIR checker is the only one. A function it cannot
        // lower is a compiler defect, said loudly — there is no other checker
        // to answer for it, and an unchecked function is not a verdict.
        if (!v.unsupported.empty()) {
            fprintf(stderr,
                    "internal compiler error: borrow check: `%s` cannot be lowered to BIR (%s)\n",
                    std::string(fn.name()).c_str(), v.unsupported.front().c_str());
            std::abort();
        }
        for (auto& e : v.errors) {
            Diag d;
            d.level   = Diag::Level::Error;
            d.context = "fn " + std::string(bare_fn_name(fn.name()));
            d.message = e.msg;
            // ADR 0030 H0: the position is data, not only message text.
            d.line    = e.line;
            d.file    = std::string(fn.source_file());
            prog.diags.diags.push_back(std::move(d));
        }
    }

    dedupe_diags(prog.diags.diags);
    return prog;
}

} // namespace logos::compiler
