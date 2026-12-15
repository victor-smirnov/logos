// Logos project — https://github.com/victor-smirnov/logos
//
// Monomorphization pass: LProgram → LProgram.
//
// Generic functions (those with non-empty type_params) are replaced by their
// concrete instantiations discovered via ECall::type_args.  Non-generic
// functions pass through unchanged.  The output program has no TypeVar types.
//
// Algorithm:
//   1. Copy all non-generic structs, enums, consts, type aliases verbatim.
//   2. Walk every non-generic function body looking for GENERIC_CALL nodes.
//   3. For each GENERIC_CALL (callee, type_args), if the instantiation
//      (callee + mangled type suffix) is not yet generated, push it onto the
//      work-list.
//   4. Process the work-list: clone the generic function template, substitute
//      TypeVars, recursively scan the cloned body for more GENERIC_CALLs.
//   5. A depth counter guards against infinite recursion; if exceeded, emit
//      a diagnostic and skip.

#include "mono_impl.hpp"
#include "module_loader.hpp"

#include <logos/compiler/lir_mirror.hpp>
#include <logos/compiler/const_promote.hpp>

namespace logos::compiler {

void Mono::ensure_blanket_tmpl_index() {
    if (blanket_tmpl_built_) return;
    blanket_tmpl_built_ = true;
    for (auto& tfn : in_.functions) {
        std::string_view tn = tfn.name();
        if (auto dot = tn.rfind('.'); dot != std::string_view::npos)
            tn = tn.substr(dot + 1);
        if (tn.rfind("$blanket$", 0) == 0)
            blanket_tmpl_fns_.emplace_back(tn, tfn);
    }
}

// A method call reached before its receiver's struct instance existed was
// deferred (enqueue_method_inst); enqueue every one whose struct is now
// EMITTED (in out_.structs, not merely known — see struct_emitted()). Every
// loop that instantiates structs drains it, or a method body cloned in that
// loop's last round calls a method that is never instantiated.
void Mono::drain_deferred_methods_() {
    // A method instance a call named at impl parameters Self leaves open (open_param_instance_)
    // whose struct instance was not yet emitted: queued again once it is.
    if (!deferred_named_methods_.empty()) {
        std::vector<MethodWorkItem> wait;
        for (auto& it : deferred_named_methods_)
            (struct_emitted(it.concrete_struct, it.struct_pkg) ? method_worklist_ : wait).push_back(std::move(it));
        deferred_named_methods_ = std::move(wait);
    }
    if (deferred_method_enqueues_.empty()) return;
    stats_.defer_rescans += deferred_method_enqueues_.size();
    std::vector<std::pair<std::string, std::string>> still;
    // The registry only grows: a whole callee that failed to split against
    // it splits no better until it has grown.
    const bool registry_grew = concrete_struct_types_.size() != deferred_split_registry_size_;
    const size_t tried = deferred_split_tried_;
    for (size_t i = 0; i < deferred_method_enqueues_.size(); ++i) {
        auto& [cname, mname] = deferred_method_enqueues_[i];
        // An empty method: `cname` is a whole callee whose owner was not
        // registered when it was scanned — split it by the registry now,
        // once; a split entry stays deferred as its owner and method.
        std::string owner = cname, method = mname;
        if (method.empty()) {
            if (i < tried && !registry_grew) { still.emplace_back(std::move(cname), std::move(mname)); continue; }
            auto om = mname::split_by_registry(cname, [&](std::string_view c) {
                return concrete_struct_types_.count(std::string(c)) != 0;
            });
            if (!om) { still.emplace_back(std::move(cname), std::move(mname)); continue; }
            owner = om->pkg.empty() ? std::string(om->owner)
                                    : std::string(om->pkg) + "." + std::string(om->owner);
            method = std::string(om->method);
        }
        auto cit = concrete_struct_types_.find(owner);
        if (cit == concrete_struct_types_.end())
            if (auto d = owner.rfind('.'); d != std::string::npos)
                cit = concrete_struct_types_.find(owner.substr(d + 1));
        if (cit != concrete_struct_types_.end() &&
            struct_emitted(concrete_struct_name(cit->second), TypeRef(cit->second).pkg_name()))
            enqueue_method_inst(cit->second, method);
        else
            still.emplace_back(std::move(owner), std::move(method));
    }
    deferred_method_enqueues_ = std::move(still);
    deferred_split_tried_ = deferred_method_enqueues_.size();
    deferred_split_registry_size_ = concrete_struct_types_.size();
}

// ADR 0030 S9b row 3: each emitted struct's destructor, selected by identity
// (drop_symbol_: the `Drop` lang item's impl C-OBL picks, its `drop` item
// instantiated), for mlir's drop glue — instead of a prefix scan over
// spelled method names there. A selection may instantiate: drained after.
void Mono::fill_drop_symbols_() {
    const size_t n = out_.structs.size();
    for (size_t i = 0; i < n; ++i) {
        auto sd = out_.structs[i];
        if (!sd) continue;
        const std::string name(sd.name()), pkg(sd.pkg());
        TypeRef ty;
        if (auto it = concrete_struct_types_.find(pkg.empty() ? name : pkg + "." + name); it != concrete_struct_types_.end())
            ty = it->second;
        else if (sd.type_params_empty() && name.find("$G") == std::string::npos)
            ty = build_generic_struct_typeref(name, {}, pkg);
        if (!ty) continue;
        out_.drop_symbols[pkg + "\x1f" + name] = drop_symbol_(ty, name);
        if (sd.self_describing()) {
            const std::string sd_id(lang_item_identity("self_describing"));
            bool has = !sd_id.empty() &&
                obl::select(obl_table_now_(), obl_env_(), sd_id, ty, {}).kind == obl::Kind::Impl;
            out_.dst_len_symbols[pkg + "\x1f" + name] =
                has ? trait_item_symbol_(sd_id, ty, "dst_len", 1) : std::string{};
        }
    }
    // Enums the same way: an instance by the type its demand carried, a
    // non-generic enum by its declaration.
    const size_t ne = out_.enums.size();
    for (size_t i = 0; i < ne; ++i) {
        auto ed = out_.enums[i];
        const std::string name(ed.name()), pkg(ed.pkg());
        TypeRef ty;
        if (auto it = needed_enum_insts_.find(name); it != needed_enum_insts_.end())
            ty = it->second.tr;
        else if (ed.type_params_empty() && name.find("$G") == std::string::npos) {
            LogosTypeBuilder b;
            b.kind = LogosType::Kind::Enum;
            b.enum_name = name;
            b.pkg_name = pkg;
            ty = out_.type_pool.alloc(std::move(b));
        }
        if (!ty) continue;
        out_.drop_symbols[pkg + "\x1f" + name] = drop_symbol_(ty, name);
    }
    drain_all_();
}

// Drain every worklist to a fixpoint: functions, methods, struct and enum
// instances (each may demand more of the others).
void Mono::drain_all_() {
    while (!method_worklist_.empty() || !worklist_.empty() || !needed_struct_insts_.empty() ||
           !free_fn_queue_.empty()) {
        drain_free_fn_queue();
        drain_method_worklist();
        while (!worklist_.empty()) {
            auto item = std::move(worklist_.back());
            worklist_.pop_back();
            depth_ = item.depth;
            if (!instance_keeps_body(item.tmpl) && binary_has_link(item.mangled, item.tmpl.package())) {
                auto stub = clone_fn_signature(item.tmpl, item.subst, item.packs);
                stub.str_always(lir_schema::decl_keys::NAME, item.mangled);
                out_.functions.push_back(stub.view<lir_view::FunctionView>());
                continue;
            }
            auto inst = instantiate_fn(item.tmpl, item.mangled, item.subst, item.packs);
            auto inst_v = inst.view<lir_view::FunctionView>();
            out_.functions.push_back(inst_v);
            scan_fn(inst_v);
        }
        if (!needed_struct_insts_.empty()) instantiate_struct_templates();
        instantiate_enum_templates();
        drain_deferred_methods_();
        depth_ = 0;
    }
}

// ADR 0030 S9 row 8: Self's vtable as `dyn trait<args>` is needed. Recorded
// once per key; its supertraits' vtables (the stored upcast slots) with it.
void Mono::demand_vtable_(std::string trait, std::vector<TypeRef> args, TypeRef self) {
    if (!self || contains_typevar(self)) return;
    for (auto a : args) if (!a || contains_typevar(a)) return;
    if (!vtable_demand_seen_.insert(vtable_key(trait, args, self)).second) return;
    vtable_demand_.push_back({std::move(trait), std::move(args), self});
}

// Each demanded vtable's slots, in the trait's vtable order: the item of the
// impl C-OBL selects for the slot's trait at Self (trait_item_symbol_, which
// instantiates it). Instantiation can reach new coercions, so this runs to a
// fixpoint. A slot no impl answers stays empty; mlir refuses to dispatch it.
void Mono::fill_vtables_() {
    auto trait_decl = [&](std::string_view t) -> lir_view::TraitView {
        for (auto& td : out_.traits) {
            if (td.name() == t) return td;
            if (!td.pkg().empty() && t.size() == td.pkg().size() + 2 + td.name().size() &&
                t.starts_with(td.pkg()) && t.substr(td.pkg().size(), 2) == "::" && t.ends_with(td.name()))
                return td;
        }
        return {};
    };
    for (size_t i = 0; i < vtable_demand_.size(); ++i) {
        const VtableDemand d = vtable_demand_[i];
        lir_view::TraitView td = trait_decl(d.trait);
        if (!td) continue;
        std::vector<std::string> slots;
        // ADR 0052 C3a: a closure, fn item or fn pointer implements the Fn traits
        // by a built-in impl, a `dyn Fn*` handle and any `&F`, `&mut F`, `Box<F>`
        // of such an F by std's forwarding impls (fn_forward_target); mlir-gen
        // emits their slots as shims.
        auto callable = [](TypeRef t, auto& self) -> bool {
            if (!t) return false;
            const auto sk = t.kind();
            const HandleKind sh = t.handle_kind();
            if (sk == LogosType::Kind::Closure || LogosType::is_fn_value_kind(sk) ||
                (sh.fn != TypeRef::FnFamily::Unstated && sh.form != HandleKind::Form::Raw &&
                 (sh.trait_object() || sh.form == HandleKind::Form::OwnBox)))   // `Box<dyn Fn*>` (ADR 0055 D3)
                return true;
            return self(fn_forward_target(t), self);
        };
        const bool fn_value = callable(TypeRef(d.self), callable);
        if (fn_value && (d.trait == lang_item_identity("fn") || d.trait == lang_item_identity("fn_mut") ||
                         d.trait == lang_item_identity("fn_once"))) {
            for (auto& [owner, mname] : td.vtable_method_order()) slots.push_back("$fnshim$" + std::string(mname));
            out_.vtables[vtable_key(d.trait, d.args, d.self)] = std::move(slots);
            for (auto sup : td.upcast_supertraits()) demand_vtable_(std::string(sup), {}, d.self);
            continue;
        }
        for (auto& [owner, mname] : td.vtable_method_order()) {
            // The slot is the trait's own when its owner names the trait — by
            // its identity (`pkg::Trait`) or the demand's spelling.
            const bool own = owner == td.name() || owner == d.trait ||
                             (!td.pkg().empty() && owner.size() == td.pkg().size() + 2 + td.name().size() &&
                              owner.starts_with(td.pkg()) && owner.substr(td.pkg().size(), 2) == "::" &&
                              owner.ends_with(td.name()));
            slots.push_back(trait_item_symbol_(own ? std::string_view(d.trait) : owner, d.self, mname, -1,
                                               nullptr, own ? &d.args : nullptr));
            if (TypeRef(d.self).kind() == LogosType::Kind::Struct && !TypeRef(d.self).type_args().empty())
                enqueue_method_inst(d.self, std::string(mname));
        }
        out_.vtables[vtable_key(d.trait, d.args, d.self)] = std::move(slots);
        for (auto sup : td.upcast_supertraits()) demand_vtable_(std::string(sup), {}, d.self);
        drain_all_();
    }
}

void Mono::enqueue_blanket_concrete(const BlanketImplInfo& bi,
                                    const std::string& tmpl_prefix,
                                    const std::string& concrete, TypeRef candidate_t) {
    if (!candidate_t) return;
    // concrete_pkg / concrete_q are invariant across the function scan — they
    // depend only on `concrete`. Compute ONCE (was an O(structs+enums) scan per
    // matching template method inside the loop).
    // Coexistence: module-qualify the type part (matches concrete_struct_name
    // used at the call site) so two modules' blanket-method instances (e.g.
    // `Widget__type_id` from `impl<T> Any for T`) don't collide at link.
    std::string concrete_pkg;
    for (auto& sd : out_.structs)
        if (sd.name() == concrete) { concrete_pkg = std::string(sd.pkg()); break; }
    if (concrete_pkg.empty())
        for (auto& ed : out_.enums)
            if (ed.name() == concrete) { concrete_pkg = std::string(ed.pkg()); break; }
    std::string concrete_q = concrete + type_module_suffix(concrete, concrete_pkg);
    // Scan only `$blanket$` templates (built once) — not all in_.functions.
    ensure_blanket_tmpl_index();
    for (auto& [tn, tfn] : blanket_tmpl_fns_) {
        // tn is the pkg-stripped name (precomputed). Match the synthetic
        // `$blanket$...` template prefix for THIS blanket impl.
        if (tn.rfind(tmpl_prefix, 0) != 0) continue;
        // Method may carry `__f__sig` / `__g__sig`. Preserve sig in dest so
        // subsequent enqueues that mangle with type_args produce matching names.
        std::string_view method = tn.substr(tmpl_prefix.size());
        std::string bare_dest = concrete_q + "__" + std::string(method);
        std::string dest = concrete_pkg.empty() ? bare_dest
                                                : concrete_pkg + "." + bare_dest;
        if (done_.count(dest)) continue;
        SubstMap subst;
        subst[bi.target_typevar] = candidate_t;
        // Skip blanket methods carrying type-params the target binding can't
        // supply (e.g. the OUTPUT `D` in `impl<S, D: From<S>> Into<D> for S`) —
        // those instantiate at the real call site with full type_args.
        bool all_tp_bound = true;
        for (auto& tp : tfn.type_params()) {
            if (tp.is_variadic()) continue;
            if (!subst.count(tp.name())) { all_tp_bound = false; break; }   // transparent
        }
        if (!all_tp_bound) continue;
        // A default's `where Self::Item: B` the candidate does not meet: no
        // such method on it (Rust), so nothing to instantiate.
        if (!method_bound_ok(tfn, subst)) continue;
        // The blanket's own bounds at the candidate, with their trait arguments
        // (`T: Copy + Into<i64>`: the candidate list asked `Into` without them).
        bool bounds_ok = true;
        for (auto& tp : tfn.type_params())
            if (auto sit = subst.find(std::string(tp.name())); sit != subst.end())
                tp.each_bound([&](lir_view::FnTraitBoundView b) {
                    if (bounds_ok) bounds_ok = bound_holds_(b, sit->second, subst);
                });
        if (!bounds_ok) continue;
        WorkItem wi;
        wi.mangled = dest;
        wi.tmpl    = tfn;
        wi.subst   = std::move(subst);
        wi.depth   = 0;
        worklist_.push_back(std::move(wi));
        done_.insert(dest);
    }
}

// Prune-mode (entry_points_) helpers. enqueue_free_fn records a reachable
// non-generic free fn once; drain_free_fn_queue clones each queued fn (same
// body-clone / binary-symbol-stub logic as the eager root loop), and scan_fn
// — run on each cloned body — calls enqueue_free_fn again for its direct
// callees, so the queue grows to the full reachable free-fn closure.
void Mono::enqueue_free_fn(const std::string& name) {
    // Only names that are actually non-generic free fns of this program are
    // reachability roots. Extern intrinsics, methods (Struct__method) and
    // generic instances aren't in the index — those flow through the
    // method/generic worklists or resolve from a linked archive.
    if (!free_fn_index_.count(name) && !lazy_enum_fns_.count(name)) {
        if (pruning_()) unresolved_demands_.insert(name);
        return;
    }
    if (!free_fn_queued_.insert(name).second) return;
    free_fn_queue_.push_back(name);
}

void Mono::enqueue_pkg_fn_(std::string_view pkg, std::string_view base) {
    for (auto& [name, fn] : free_fn_index_)
        if (fn.package() == pkg && mname::is_pkg_fn(name, pkg, base)) enqueue_free_fn(name);
}

void Mono::drain_free_fn_queue() {
    while (!free_fn_queue_.empty()) {
        std::string name = std::move(free_fn_queue_.front());
        free_fn_queue_.pop_front();
        auto it = free_fn_index_.find(name);
        if (it == free_fn_index_.end()) { materialize_enum_fn_(name); continue; }
        lir_view::FunctionView fn = it->second;
        if (has_prev_out_ && done_.count(std::string(fn.name()))) continue;
        // Binary-symbol fast path (mirrors the eager loop): the body lives in
        // a linked archive, so emit a signature-only stub and skip the scan —
        // the archive is self-contained for this fn's transitive closure.
        if (upstream_stub(fn) || (!inline_hinted(fn) && !over_weak(fn) && binary_has_link(std::string(fn.name()), fn.package()))) {
            auto stub = clone_fn_signature(fn, {}, {});
            out_.functions.push_back(stub.view<lir_view::FunctionView>());
            if (has_prev_out_) done_.insert(std::string(fn.name()));
            ++stats_.fn_clones;
            continue;
        }
        auto cloned = clone_fn(fn, {});
        auto cloned_v = cloned.view<lir_view::FunctionView>();
        out_.functions.push_back(cloned_v);
        scan_fn(cloned_v);
        if (has_prev_out_) done_.insert(std::string(fn.name()));
        ++stats_.fn_clones;
    }
}

void Mono::materialize_enum_fn_(const std::string& name) {
    auto it = lazy_enum_fns_.find(name);
    if (it == lazy_enum_fns_.end()) return;
    LazyEnumFn e = std::move(it->second);
    lazy_enum_fns_.erase(it);
    if (!done_.insert(name).second) return;
    const int saved_depth = depth_;
    depth_ = e.depth;
    if (!instance_keeps_body(e.fn) && binary_has_link(name, e.fn.package())) {
        auto st = clone_fn_signature(e.fn, e.subst, e.packs);
        st.str_always(lir_schema::decl_keys::NAME, name);
        out_.functions.push_back(st.view<lir_view::FunctionView>());
    } else {
        auto nm = clone_fn(e.fn, e.subst, e.packs, name);
        nm.str_always(lir_schema::decl_keys::NAME, name);
        auto nm_v = nm.view<lir_view::FunctionView>();
        out_.functions.push_back(nm_v);
        scan_fn(nm_v);
    }
    depth_ = saved_depth;
}

lir::LProgram Mono::run(lir::LProgram&& in, int /*max_depth*/) {
    in_ = std::move(in);

    // Coexistence: module-qualify type-keyed names consistently with sema/mlir.
    TypeModuleScope _type_module_scope(&in_.pkg_module_ids);
    LangItemsScope _lang_items_scope(&in_.lang_items);

    // Regions are erased before monomorphisation (Rust): no name or impl key
    // built here may carry one. See TypeStrRegionsErased.
    TypeStrRegionsErased _regions_erased;

    // G156-1: consume sema's carried ambiguous-type-name set (computed ONCE
    // from the full unpruned universe). Materialise the ObjectMapRef into a
    // local set for the thread_local; install for the whole run(). Reading the
    // carried set (not recomputing from in_.structs) guarantees byte-identical
    // tagging with sema and mlir even as mono prunes dead defs.

    // Stage 3g.1: in_.mirror_table is already comprehensive — sema's end-of-
    // run pass emitted every stmt/block/pattern, and LirBuilder mirrored each
    // LExpr at construction. No top-up needed here.

    // M3 step 3: confirm receipt of the stdlib exports catalog. Trace-only
    // for now; future steps consume `stdlib_exports_` to short-circuit the
    // in_-walks that build templates_/struct_templates_/etc.
    if (stdlib_exports_ && std::getenv("LOGOS_TRACE_PHASES")) {
        std::fprintf(stderr,
            "[trace] mono received stdlib_exports: %zu struct, %zu enum, %zu fn templates, %zu blanket, %zu concrete impls\n",
            stdlib_exports_->get().struct_templates.size(),
            stdlib_exports_->get().enum_templates.size(),
            stdlib_exports_->get().fn_templates.size(),
            stdlib_exports_->get().blanket_impls.size(),
            stdlib_exports_->get().concrete_impls.size());
    }

    // ── M6.2's PRECONDITION, CHECKED ────────────────────────────────────────
    // The incremental path is sound only while `in_` and `prev_out_` share ONE
    // TypePool: every FunctionView in prev_out_ is an offset into that pool's
    // arena, and line ~213 below overwrites out_.type_pool with in_'s. If the
    // two pools differ, that assignment drops the LAST reference to prev_out_'s
    // arena and every view seeded from it dangles — the seeding loop right
    // after reads fp.name() out of freed memory.
    //
    // The precondition does not always hold, and the driver cannot see it: the
    // M6.1 cache-bypass re-sema (`resema_opts.cache = nullptr`, taken whenever a
    // round has item-position metacall sites) hands mono a program with its OWN
    // fresh pool while m6_prev_mono_out still holds the previous round's.
    // MEASURED: `logosc <file>` on a metafunction that emits the DEFINITION of
    // another metafunction plus a call to it SIGSEGVs here, and did so at HEAD.
    //
    // So the assumption becomes a test, and failing it costs only speed: drop
    // prev_out_ and take the full path, which is always correct. A crash is
    // never the right answer to "these two arenas are not the same one".
    if (has_prev_out_ && prev_out_.type_pool.impl() != in_.type_pool.impl()) {
        if (std::getenv("LOGOS_TRACE_PHASES"))
            std::fprintf(stderr,
                "[trace] mono: prev_out belongs to a DIFFERENT TypePool than the "
                "input program — incremental clone disabled for this round "
                "(full clone instead)\n");
        prev_out_ = lir::LProgram{};
        has_prev_out_ = false;
    }
    if (has_prev_out_) {
        // M6.2 incremental: seed out_ with prev iter's mono output so
        // its cloned generic instances + passthrough non-generics are
        // preserved. prev_out_.mirror_table / type_pool / pools are
        // moved over too (same shared_ptrs as in_'s — CHECKED just above,
        // not assumed — so refcount semantics are preserved when in_'s
        // pools also move in below).
        out_ = std::move(prev_out_);
    } else {
        // Output mirror — populated incrementally as functions are cloned
        // (so scan_fn can dispatch via lir_view). Empty at start of mono.
        out_.mirror_table = std::make_unique<LirMirrorTable>();
    }

    // M6.2: when has_prev_out_, in_'s pools/type_pool are the SAME shared_ptr
    // values as prev_out_'s (via SemaCache), so this move is effectively a
    // no-op for the pointed-to data — refcounts stay the same.
    // Module system: carry the package→module map forward so metaprog delta
    // iters (which feed out_ back in as the next in_) keep qualifying symbols.
    out_.pkg_module_ids      = in_.pkg_module_ids;
    out_.lang_items          = in_.lang_items;
    out_.opaque_hidden       = in_.opaque_hidden;
    out_.opaque_impls        = in_.opaque_impls;
    out_.wstatic_registry_   = std::move(in_.wstatic_registry_);
    out_.wstatic_cfgs        = std::move(in_.wstatic_cfgs);
    // ADR 0021 Phase 4a: sema-filled factory demands (deferred bound /
    // projection diagnostics against factory-backed markers) ride through to
    // the driver drain. Seed the dedup set so the marker-instantiation hook
    // doesn't re-demand a hash sema already recorded.
    for (auto& fd : in_.factory_demands)
        if (factory_demand_hashes_.insert(fd.cfg_hash).second)
            out_.factory_demands.push_back(fd);

    // Carry PENDING through: mono consumes the sema program, and the driver
    // reports demands nothing ever satisfied AFTER the post-mono drain — the
    // last point at which a producer could still have run.
    for (auto& p : in_.pending) out_.pending.push_back(p);

    out_.writ_val_pool_    = std::move(in_.writ_val_pool_);
    out_.closure_pool_       = std::move(in_.closure_pool_);
    out_.consts              = std::move(in_.consts);
    out_.type_aliases        = std::move(in_.type_aliases);
    out_.traits              = std::move(in_.traits);
    for (auto& fn : in_.functions)
        if (fn && !fn.traitdecl_of().empty()) out_.trait_decls.push_back(fn);
    for (auto& fn : in_.trait_decls) out_.trait_decls.push_back(fn);
    for (auto& sd : in_.structs)
        if (sd && !sd.type_params_empty())
            sd.each_method([&](lir_view::FunctionView m) {
                if (m.impl_target_pattern(in_.type_pool.impl())) out_.method_templates.push_back(m);
            });
    for (auto& fn : in_.method_templates) out_.method_templates.push_back(fn);
    out_.impls               = std::move(in_.impls);
    out_.dispatch_entries    = std::move(in_.dispatch_entries);
    out_.inst_annotations    = std::move(in_.inst_annotations);
    out_.no_main             = in_.no_main;
    out_.type_pool           = std::move(in_.type_pool);

    if (has_prev_out_) {
        // Seed done_ tracking sets from prev_out's items so the passthrough
        // and clone passes below skip work for items already cloned in the
        // previous iter. Done-tracking is name-keyed (mangled name for fns,
        // pkg::name for structs/enums). For struct methods we also seed
        // done_methods_ from each struct's .methods vector.
        for (auto& fp : out_.functions)
            if (fp) done_.insert(std::string(fp.name()));
        for (auto& fp : out_.specializations)
            if (fp) done_.insert(std::string(fp.name()));
        for (auto& sd : out_.structs) {
            std::string sd_name(sd.name()), sd_pkg(sd.pkg());
            auto qkey = sd_pkg.empty() ? sd_name : (sd_pkg + "." + sd_name);
            struct_done_.insert(qkey);
            struct_done_.insert(sd_name);
            sd.each_method([&](lir_view::FunctionView m) {
                done_methods_.insert(sd_name + "__" + std::string(m.name()));
                done_.insert(std::string(m.name()));
            });
        }
        for (auto& sd : out_.struct_specializations) {
            std::string sd_name(sd.name()), sd_pkg(sd.pkg());
            auto qkey = sd_pkg.empty() ? sd_name : (sd_pkg + "." + sd_name);
            struct_done_.insert(qkey);
            struct_done_.insert(sd_name);
            sd.each_method([&](lir_view::FunctionView m) {
                done_methods_.insert(sd_name + "__" + std::string(m.name()));
                done_.insert(std::string(m.name()));
            });
        }
        for (auto& ed : out_.enums) {
            std::string ed_name(ed.name()), ed_pkg(ed.pkg());
            auto qkey = ed_pkg.empty() ? ed_name : (ed_pkg + "." + ed_name);
            enum_done_.insert(qkey);
            enum_done_.insert(ed_name);
        }
    }

    // Index associated type impls for subst_type resolution.
    // Also split blanket impls into a separate table for fallback lookup.
    const TypePoolImpl* impl_pool = out_.type_pool.impl();
    for (auto& impl : out_.impls) {
        if (impl.is_blanket()) {
            BlanketImplInfo info;
            info.trait_name      = std::string(impl.trait_name());
            info.canonical_trait = std::string(impl.canonical_trait());
            info.identity_trait  = std::string(impl.identity_trait());
            info.bound_trait    = std::string(impl.bound_trait());
            info.identity_bound_trait = std::string(impl.identity_bound_trait());
            for (auto sv : impl.extra_bounds()) info.extra_bounds.emplace_back(sv);
            for (auto sv : impl.identity_extra_bounds())
                info.identity_extra_bounds.emplace_back(sv);
            info.target_typevar = std::string(impl.target_type());
            impl.each_assoc_type([&](lir_view::AssocEntryView ae) {
                info.assoc_types[std::string(ae.name())] = ae.type(impl_pool);
            });
            impl.each_primary_assoc_eq([&](lir_view::AssocEntryView ae) {
                info.primary_assoc_eqs.emplace_back(std::string(ae.name()), ae.type(impl_pool));
            });
            impl.each_extra_assoc_eq([&](lir_view::ExtraEqView ee) {
                std::vector<std::pair<std::string, TypeRef>> eqs;
                ee.each_eq([&](lir_view::AssocEntryView ae) {
                    eqs.emplace_back(std::string(ae.name()), ae.type(impl_pool));
                });
                info.extra_assoc_eqs.emplace_back(std::string(ee.trait()), std::move(eqs));
            });
            blanket_impls_.push_back(std::move(info));
        } else {
            std::string impl_trait(impl.trait_name());
            std::string impl_target(impl.target_type());
            // The FACT is keyed by trait IDENTITY, so two traits spelled alike
            // are two facts and a query naming one cannot read the other's
            // impls.
            //
            // ── THE BARE-SPELLING ALIAS IS GONE, AND ITS REMOVAL IS MEASURED ──
            // Until this commit each fact was ALSO inserted under the impl's
            // bare `trait_name` whenever that differed from the canonical one,
            // as a hedge for the bare-text mono_has_impl_recursive call sites.
            // What that hedge actually stored, instrumented on the
            // tests/logos/trait_ident_chain consumer (a package that reaches
            // lhom's homonym `Hash` only through hmid):
            //   lhom's `impl Hash for f64`  → trait=Hash  canon=Hash
            //   stdlib's `impl Hash for i64`→ trait=Hash  canon=logos.lang.hash::Hash
            // i.e. in THAT translation unit lhom's trait owns the bare registry
            // slot and the STDLIB one is the pkg-qualified homonym, so the alias
            // filed EVERY stdlib Hash fact under `Hash` — lhom's identity. A
            // wrong entry, sitting in the table, waiting for a query that
            // resolves to the bare slot.
            //
            // Necessity: no consumer. The earlier round recorded `ctest -LE
            // imported` 3233/3233 green with the insert DISABLED behind a flag;
            // this round DELETED it and measured L1 (691/691) + L2 + the four
            // tier_commit gates + every trait-identity fixture green, so the
            // absence of a consumer is now measured against a deleted line, not
            // a disabled one. ⚠ L4 is the PARENT's run, not this one.
            // Harm the alias was suspected of: NOT reproduced either. The
            // mirror-direction probe this slice built —
            // tests/logos/pass/trait_ident_pkg_chain.logos, three packages, two
            // of them binary archives — answers `has_trait::<f64, Hash>() = 0`
            // and `has_trait::<i64, Hash>() = 1` CORRECTLY with the alias ON,
            // because the consumer's `Hash` resolves to `logos.lang.hash::Hash`
            // and reads the canonical key, never the bare one.
            //
            // ⚠ WHAT IS STILL WRONG IS NOT HERE, AND IS NOT THIS — RE-MEASURED
            // AFTER B-mv-03, WHICH CLOSED HALF OF IT. The seam was
            // SemaChecker::collect_impl keying `impls_` as
            // `trait_name + "::" + target` from the RAW spelling — one key space
            // for two traits. B-mv-03 ADDED a second, identity-keyed entry
            // (`pkg::Trait::Target`) and taught bounds to carry the identity they
            // denoted where they were WRITTEN (TraitBound::canonical_trait,
            // BlanketImpl::canonical_bound_trait). A single-TU bound over a
            // package-local homonym is now REFUSED with a ground —
            // tests/logos/fail/trait_ident_homonym_bound_refused.logos.
            // TWO THINGS SURVIVE, BOTH MEASURED, BOTH ON MONO'S SIDE OR BELOW:
            //  · THE MIRROR LINK ORDER IS UNCHANGED. In the pkg_chain consumer
            //    (`-l libhmid.a -l liblhom.a`) LHOM's `Hash` owns the BARE slot,
            //    so its bound composes the raw key — and the stdlib's
            //    `impl Hash for i64` is still filed there too, because the raw
            //    key is RETAINED on purpose for the ~50 bare-text stdlib gates.
            //    `hmid_tag(5i64)` in that TU still dies at
            //    `'func.call' op 'i64__tag' does not reference a valid function`,
            //    rc 1. Closing it means converting those gates to ask by
            //    identity, not deleting the raw key.
            //  · MONO STILL OVER-INSTANTIATES A BLANKET. With the blanket body
            //    written `return self.tag();`, `trait_ident_homonym_bound.logos`
            //    dies at `'i32__tag'` even though nothing in it calls `Marker`
            //    with an `i32` — mono instantiates over its own fact table, and
            //    the bound reaches it as RAW TEXT. MEASURED WITH THE ALIAS BELOW
            //    ON AND OFF: byte-identical, so the alias is not the admitter.
            //    That needs the identity mirrored to LIR (a
            //    `canonical_bound_trait` twin of `ImplView::canonical_trait()`
            //    plus the same on `push_tbound`) and is format-touching.
            if (!impl_trait.empty()) {
                // ⚠ THE FACT'S KEY IS THE ALWAYS-QUALIFIED IDENTITY, not the
                // sema registry key. `canonical_trait()` is BARE for whichever
                // homonym owns the bare slot, so keying facts by it filed two
                // different traits' impls in one slot and a blanket bounded by
                // one of them admitted the other's concretes.
                std::string impl_canon(impl.identity_trait());
                (impl.is_negative() ? negative_impls_ : concrete_impls_).insert({impl_canon, impl_target});
                // ── THE CONCRETE BARE ALIAS IS GONE. Both of mono's bare
                // ── aliases are now retired; this was the last one.
                //
                // It filed every concrete fact a SECOND time under the trait's
                // bare SPELLING. Its consumers were mono's own hardcoded probes
                // — `has_concrete_impl_("Drop", …)`, "Copy", the auto-trait
                // names — which name a stdlib trait by text written into the
                // compiler, not read from a program. Facts are keyed by the
                // always-qualified identity, so those probes had nothing else
                // to hit.
                // They now resolve through `Mono::bare_trait_identities_`,
                // which maps a bare spelling to every identity declared under
                // it, built from out_.traits (name() + pkg() — no new LIR key,
                // no export from sema).
                //
                // ⚠ THE INDEX IS NOT THE ALIAS BY ANOTHER NAME. The alias made
                // the bare key answer for EVERYONE, so an IDENTITY query could
                // land on it and read a homonym's impls — that was the defect,
                // not the hedge. The index is consulted ONLY when the query
                // carries no identity (TraitQuery::has_identity false), so a
                // compiler probe still means "some trait spelled Drop" while an
                // identity query reaches exactly one trait and nothing else.
                //
                // ⚠ HOW THE REMOVAL WAS MEASURED, because this alias was once
                // deleted on a green suite and that deletion was a real
                // regression. A print inside the guarded block reports it
                // firing 475 times while compiling
                // `tests/logos/pass/trait_ident_bare_alias_bound.logos` and 452
                // times for `trait_ident_pkg_chain.logos` — so the branch is
                // emphatically live, not vacuous. With it disabled the build
                // completes (it did NOT before the index: libsd_dst_mod.a
                // failed) and the corpus is green, L2 1908/1908 and L4 clean.
                // Reached AND no-op is a measurement; green over a branch that
                // never ran is not, and that distinction is what the previous
                // rounds got wrong in both directions.
                // Anyone reintroducing a bare-keyed duplicate here owes the
                // same print and the same two numbers.

            }
        }
    }

    // Index generic struct templates; pass-through plain structs immediately.
    // Pkg-qualified entries enable cross-pkg same-named struct disambig;
    // bare alias kept as last-wins for back-compat with callers operating
    // by base name only.
    for (auto& sd : in_.structs) {
        std::string sd_name(sd.name()), sd_pkg(sd.pkg());
        // Index EVERY struct (generic + non-generic) for the DstRef
        // canonicalisation's is_dst lookup (struct_templates_ below is
        // generics-only). Bare last-wins + pkg-qualified, mirroring below.
        if (!sd_pkg.empty()) all_structs_[sd_pkg + "." + sd_name] = sd;
        all_structs_[sd_name] = sd;
        if (!sd.type_params_empty()) {
            if (!sd_pkg.empty())
                struct_templates_[sd_pkg + "." + sd_name] = sd;
            struct_templates_[sd_name] = sd;  // stable: in_.structs not moved

        }
        // L1: build (base_struct, short_method_name) → template index for lazy
        // method instantiation. After unification, method fn-names are
        // pkg-qualified (`pkg.Base__method__f__sig`); extract short name
        // by finding `Base__` and reading until next `__`.
        std::string prefix = sd_name + "__";
        sd.each_method([&](lir_view::FunctionView m) {
            std::string m_name(m.name());
            std::string short_name;
            // ── The method's own short name is a CARRIED FACT ────────────
            // sema writes the unmangled source name into dk::METHOD_BASE
            // (sema_decl.cpp) and mono_clone copies it onto every clone. Use
            // it. Re-deriving it by cutting `m_name` at a `__` boundary is a
            // guess that lands INSIDE any method name containing `__`
            // (`fn a__f__b` on a generic struct: measured — no symbol emitted
            // at all, the call's `let` DROPPED, exit 0, run SIGSEGV).
            std::string_view mb = m.method_base();
            if (!mb.empty()) {
                // RECOMPOSE AND COMPARE: does `[pkg.]<sd_name>__<mb><tail>`
                // reproduce the emitted name? If yes, every part is a fact.
                if (auto tail = mname::sig_of(m_name, sd_name, mb)) {
                    // Overloaded GENERIC methods keep the full tail as the
                    // key: a short-name key is one slot and silently drops
                    // all but the last overload (Pin<&T>::new vs
                    // Pin<&mut T>::new vs Pin<Box<T>>::new). Every lookup
                    // site already prefix-matches `<short>__g__*`.
                    short_name = tail->starts_with("__g__")
                                 ? std::string(mb) + std::string(*tail)
                                 : std::string(mb);
                    if (!sd_pkg.empty())
                        struct_method_templates_[sd_pkg + "." + sd_name][short_name] = m;
                    struct_method_templates_[sd_name][short_name] = m;
                    return;
                }
            }
            // No METHOD_BASE, or the name is not that composition (a blanket
            // template, a spec fn re-hosted as a method, …). Fall through to
            // the legacy anchored scan — which is a GUESS, and is why the
            // carried-parts path above exists.
            auto p = m_name.find(prefix);
            if (p != std::string::npos) {
                size_t start = p + prefix.size();
                // The mangled tail looks like `<short>__[fg]__<sig>` (or just
                // `<short>` for body-less / non-overloaded forms). For methods
                // whose own name starts with `__` (e.g. `__drop_in_place`),
                // a naive `find("__", start)` returns offset `start` itself —
                // truncating short to empty. Walk to the `__f__` / `__g__`
                // overload-disambig boundary instead, falling back to plain
                // `__` only when neither is present.
                auto find_sig_boundary = [&](size_t from) -> size_t {
                    auto pf = m_name.find("__f__", from);
                    auto pg = m_name.find("__g__", from);
                    if (pf == std::string::npos) return pg;
                    if (pg == std::string::npos) return pf;
                    return std::min(pf, pg);
                };
                auto end = find_sig_boundary(start);
                if (end == std::string::npos)
                    end = m_name.find("__", start);
                // Overloaded generic methods (`__g__<sig>` tail): keep the
                // full tail as the key — a short-name key is one slot and
                // silently drops all but the last overload (Pin<&T>::new vs
                // Pin<&mut T>::new vs Pin<Box<T>>::new). Every lookup site
                // already prefix-matches `<short>__g__*`.
                if (end != std::string::npos &&
                    m_name.compare(end, 5, "__g__") == 0)
                    end = std::string::npos;
                short_name = (end == std::string::npos)
                             ? m_name.substr(start)
                             : m_name.substr(start, end - start);
            } else {
                short_name = m_name;
            }
            if (!sd_pkg.empty())
                struct_method_templates_[sd_pkg + "." + sd_name][short_name] = m;
            struct_method_templates_[sd_name][short_name] = m;
        });
    }
    // Move non-generic structs to output.
    // M6.2: when has_prev_out_, skip structs that prev_out already
    // passed through (struct_done_ seeded from prev_out at top of
    // run). In default mode (cache=null), the skip+insert pair is a
    // no-op for the first non-generic in_.structs walk; we keep the
    // insert so subsequent code paths that consult struct_done_
    // observe consistent state.
    for (auto& sd : in_.structs) {
        if (sd.type_params_empty()) {
            std::string sd_name(sd.name()), sd_pkg(sd.pkg());
            if (has_prev_out_) {
                auto qkey = sd_pkg.empty() ? sd_name : (sd_pkg + "." + sd_name);
                if (struct_done_.count(qkey) || struct_done_.count(sd_name)) continue;
            }
            auto nd = clone_struct_def(sd, {}, {}, sd_name);
            out_.structs.push_back(nd.view<lir_view::StructView>());
        }
    }

    // Index generic enum templates; pass-through plain enums.
    for (auto& ed : in_.enums) {
        std::string ed_name(ed.name()), ed_pkg(ed.pkg());
        if (!ed.type_params_empty()) {
            // ADR 0030 S9b: keyed by the declaring package — a user `Option`
            // beside the prelude's is another template.
            enum_templates_[ed_pkg + "\x1f" + ed_name] = ed;
        } else {
            if (has_prev_out_) {
                auto qkey = ed_pkg.empty() ? ed_name : (ed_pkg + "." + ed_name);
                if (enum_done_.count(qkey) || enum_done_.count(ed_name)) continue;
            }
            // ⚠ #61, MEASURED AND NOT LANDED — A NON-GENERIC ENUM IS PUSHED
            // THROUGH VERBATIM, so its variant PAYLOAD types never see
            // subst_type, while the non-generic STRUCT path ~25 lines up goes
            // through clone_struct_def({}, {}). A payload spelled
            // `<typeof(C) as CtrLeafFamily>::LeafWalk` therefore reaches the
            // layout engines as a live AssocType and layout_of's `default:` arm
            // records a decline. Routing it through `clone_enum_def(ed, {}, {},
            // ed_name)` was WRITTEN, BUILT and CONTROL-REVERTED: with the clone
            // removed again, pass/typeof_container_field_admit (which HOLDS such
            // a payload, `PayloadState::Walk`) still passes under
            // LOGOS_VERIFY_LAYOUT=1 — every remaining decline for that shape is
            // recorded in a metaprog fixpoint round, which the verifier no
            // longer judges (see LedgerEntry::round). An arm that fires zero
            // times is not landed. It also does not land alone: clone_enum_def
            // DROPS the BORROW_CARRYING marker clone_struct_def preserves, and
            // with the clone in place the stdlib stopped building —
            // writ_graph_edges / field_read / eval_sexpr / wany_to_rt all took
            // "cannot return reference to local variable". Whoever lands this
            // lands both halves and brings a fixture that fires it.
            out_.enums.push_back(ed);
        }
    }

    // Index generic fn templates.
    for (auto& fn : in_.functions) {
        if (!fn.type_params_empty())
            templates_[std::string(fn.name())] = fn;
    }

    // REGISTRY of declared package names. `$` is legal INSIDE a base name
    // (`Foo$G1$i32`, `$where$`, `$M<hex>`), so the ONE `$` that is the package
    // boundary composed by `sym::mangle` can only be identified by asking
    // whether the head really IS a package. Nothing else in the compiler holds
    // that set — pkg_module_ids covers only packages that have a module id.
    for (auto& fn : in_.functions)
        if (!fn.package().empty()) pkg_names_.insert(std::string(fn.package()));
    for (auto& sd : in_.structs)
        if (!sd.pkg().empty()) pkg_names_.insert(std::string(sd.pkg()));
    for (auto& ed : in_.enums)
        if (!ed.pkg().empty()) pkg_names_.insert(std::string(ed.pkg()));

    // Eagerly instantiate blanket-impl methods for every concrete type that
    // satisfies the blanket's bound.  Each clone produces a function named
    // `Concrete__method` alongside the original `$blanket$...__method`
    // template, so normal call resolution (`I64__storage_new`) works.
    //
    // SKIP in reachability/JIT mode (entry_points non-empty): the metacall-JIT
    // compiles a tiny hook module and lists every program symbol as required.
    // The eager over-all-types pass would pollute that set with `<Type>__m`
    // for every program type — incl. ast_only metaprog types (e.g.
    // `Ident__type_id` from the unbounded `impl<T> Any for T` blanket) whose
    // bodies are never codegen'd. In JIT mode blanket methods clone lazily.
    for (auto& bi : blanket_impls_) {
        if (!entry_points_.empty()) break;
        // ADR 0046: an UNBOUNDED blanket (`impl<T> From<T> for T`, `impl<T> Any for T`)
        // applies to every type, so instancing it here cloned it for every type of the
        // program — stdlib's included — whether or not anything calls it. Its methods
        // instance at their use instead (blanket_trait_item_symbol_, the vtable demand),
        // as rustc's collector does.
        if (bi.bound_trait.empty()) continue;
        std::string tmpl_prefix =
            "$blanket$" + bi.trait_name + "$" + bi.bound_trait
            + "$" + bi.target_typevar + "__";
        // Build the candidate concrete-type list: a bounded blanket
        // (`impl<T: Bound> Trait for T`) instantiates only for types that
        // satisfy `Bound`, found via the existing `Bound::Concrete` impls.
        std::vector<std::string> candidates;
        {
            // Direct concrete impls of bound_trait.
            // ⚠ MATCHED BY IDENTITY, NOT BY SPELLING. This comparison used the
            // raw trait text on both sides, so `impl<T: Hash> Marker for T`
            // written beside a package-local `trait Hash` collected EVERY type
            // implementing the STDLIB `Hash` as a candidate, cloned the blanket
            // body for each, and emitted calls to methods that do not exist:
            //     error: 'func.call' op 'i32__tag' does not reference a valid function
            // rc 1 — a legitimate program failing to compile. MEASURED on a
            // three-declaration single-TU program before and after.
            const std::string bound_q = bi.identity_bound_trait.empty()
                                            ? bi.bound_trait
                                            : bi.identity_bound_trait;
            for (auto& impl : out_.impls) {
                if (impl.is_blanket()) continue;
                if (impl.identity_trait() != bound_q) continue;
                // A generic impl (`impl<T: Display> Display for Rc<T>`) names no
                // concrete type: its bare target spelling `Rc` resolved to a
                // program's own non-generic `struct Rc` and instanced the blanket
                // for a type that has no such impl.
                if (TypeRef tt = impl.target_typeref(out_.type_pool.impl()); tt && contains_typevar(tt)) continue;
                candidates.push_back(std::string(impl.target_type()));
            }
            // Chain-satisfiers: types whose bound_trait impl is itself
            // derived from a blanket (e.g. Foo blanket on Container, where
            // K's Container is via the Primitive→Container blanket). Walk
            // every concrete type and ask the recursive resolver.
            // Phase 2: deep `mono_concrete_satisfies_bound` check when
            // the candidate has a constructible TypeRef (struct/enum/
            // primitive); falls back to the shallow recursive check
            // only when build_concrete_typeref returns null.
            StrSet already(candidates.begin(), candidates.end());
            auto consider = [&](const std::string& cn) {
                if (already.count(cn)) return;
                StrSet seen;
                auto tref = build_concrete_typeref(cn);
                bool ok = tref
                    ? mono_concrete_satisfies_bound(bound_q, tref, seen)
                    : false;   // no type to ask C-OBL about
                if (ok) {
                    candidates.push_back(cn);
                    already.insert(cn);
                }
            };
            for (auto& sd : out_.structs)
                if (sd.type_params_empty()) consider(std::string(sd.name()));
            for (auto& ed : out_.enums)
                if (ed.type_params_empty()) consider(std::string(ed.name()));
        }
        // ADR 0008: `Trait<Assoc = Type>` clauses — the projection of the impl
        // C-OBL selects for the candidate (a blanket's included).
        auto assoc_eqs_ok = [&](const std::string& trait_id, TypeRef ct,
                                const std::vector<std::pair<std::string, TypeRef>>& eqs) {
            for (auto& [aname, expected] : eqs) {
                if (!expected) continue;
                TypeRef found = ct ? project_assoc_(trait_id, ct, {}, aname) : TypeRef{};
                if (!found || !types_equal(found, expected)) return false;
            }
            return true;
        };
        for (auto& concrete_ref : candidates) {
            const std::string& concrete = concrete_ref;
            // Phase 2: build the candidate TypeRef once via the
            // shared `build_concrete_typeref` helper and reuse it for
            // bound checks AND for per-method substitution below. The
            // deep `mono_concrete_satisfies_bound` unifies the bound's
            // impl pattern against the candidate's type-args and
            // recurses through the impl's own bounds — see
            // [[baghunt-mono-blanket-bound-recursion]] for the same fix
            // pattern applied in `method_bound_ok`.
            TypeRef candidate_t = build_concrete_typeref(concrete);
            // Multi-bound blanket: `impl<T: A + B + …> Trait for T` — only
            // instantiate for `concrete` types that satisfy *every* extra
            // bound, not just the primary one. Falls back to the shallow
            // recursive check only if `candidate_t` is null (which today
            // happens only for unknown type names).
            bool all_extra_satisfied = true;
            for (size_t ei = 0; ei < bi.extra_bounds.size(); ++ei) {
                StrSet seen;
                TraitQuery eb(bi.extra_bounds[ei],
                              ei < bi.identity_extra_bounds.size()
                                  ? bi.identity_extra_bounds[ei] : std::string());
                bool ok = candidate_t
                    ? mono_concrete_satisfies_bound(eb, candidate_t, seen)
                    : false;
                if (!ok) {
                    all_extra_satisfied = false;
                    break;
                }
            }
            if (!all_extra_satisfied) continue;
            // ADR 0008: assoc-type equality clauses must hold on every bound.
            // An extra bound's clauses are keyed by its spelling; ask by its identity.
            auto id_of = [&](const std::string& t) {
                if (t == bi.bound_trait) return bi.identity_bound_trait.empty() ? t : bi.identity_bound_trait;
                for (size_t ei = 0; ei < bi.extra_bounds.size(); ++ei)
                    if (bi.extra_bounds[ei] == t && ei < bi.identity_extra_bounds.size() &&
                        !bi.identity_extra_bounds[ei].empty())
                        return bi.identity_extra_bounds[ei];
                return t;
            };
            if (!assoc_eqs_ok(id_of(bi.bound_trait), candidate_t, bi.primary_assoc_eqs)) continue;
            bool extra_eqs_ok = true;
            for (auto& [trait, eqs] : bi.extra_assoc_eqs)
                if (!assoc_eqs_ok(id_of(trait), candidate_t, eqs)) { extra_eqs_ok = false; break; }
            if (!extra_eqs_ok) continue;
            // For each method of the blanket, enqueue an instantiation
            // into the main worklist. Phase 2 step 3: previously this
            // cloned inline (clone_fn + push_back + mirror_emit +
            // scan_fn), running BEFORE the worklist drain and skipping
            // depth/dedup invariants the drain enforces. Now both
            // generic-fn instantiation and blanket-method
            // instantiation share the same drain loop, the same
            // done_ memo (cycle protection), and the same depth_
            // counter; new bodies that the drain discovers are
            // automatically enqueued.
            enqueue_blanket_concrete(bi, tmpl_prefix, concrete, candidate_t);
        }
    }

    // Index fn specialisations.
    for (auto& spec : in_.specializations)
        specs_[std::string(spec.name())].push_back(spec);

    // Index struct specialisations.
    for (auto& ss : in_.struct_specializations)
        struct_specs_[std::string(ss.name())].push_back(ss);

    // Process non-generic free functions. The lazy_methods_ path handles
    // struct methods separately.
    //
    // Default (eager) mode: every non-generic free fn is a clone root.
    //
    // Prune mode (entry_points_ non-empty — the metacall-thunk JIT): only fns
    // transitively reachable from the entry points are cloned. We index every
    // non-generic free fn, seed free_fn_queue_ with the entry points, and
    // drain_free_fn_queue() clones each + runs scan_fn, which enqueues its
    // direct free-fn callees (here), its generic instances (worklist_) and its
    // method calls (method_worklist_). Those drains converge in the fixpoint
    // loop below, so the whole reachable closure — and nothing else — is
    // materialised. This is the reachability-through-mono realisation of the
    // long-standing "metacall JIT shouldn't process the whole stdlib" TODO:
    // the user's test fns + their iterator monomorphizations, never called by
    // a macro thunk, are simply never cloned.
    if (pruning_()) {
        for (auto& fn_up : in_.functions) {
            if (!fn_up || !fn_up.type_params_empty()) continue;
            auto [it, fresh] = free_fn_index_.emplace(std::string(fn_up.name()), fn_up);
            if (!fresh && ((it->second.is_extern() && !fn_up.is_extern()) || over_weak(fn_up)))
                it->second = fn_up;   // ADR 0053 N7: the definition; ADR 0056 R2c: the strong one
        }
        for (auto& ep : entry_points_) enqueue_free_fn(ep);
        // A tag-dispatch table entry is reached through the table, not a call.
        for (auto& de : out_.dispatch_entries) enqueue_free_fn(std::string(de.fn_symbol()));
        if (program_roots_)   // in source order: the output order must not follow a hash
            // An upstream fn is a root of the module that defines it; here it is cloned only
            // where a root reaches it (the library build has no binary_symbols yet).
            for (auto& fn : in_.functions)
                if (fn && fn.type_params_empty() && (over_weak(fn) ||
                    (!fn.from_binary_module() && !binary_has_link(std::string(fn.name()), fn.package()))))
                    enqueue_free_fn(std::string(fn.name()));
        drain_free_fn_queue();
    } else {
        for (auto& fn : in_.functions) {
            if (!fn.type_params_empty()) continue;
            // M6.2: skip when prev_out_ already cloned this fn (done_ seed).
            // Gated on has_prev_out_ so the default-mode walk doesn't acquire
            // the new done_ insert side-effect (which would shift state for
            // unrelated code paths consulting done_ later).
            if (has_prev_out_ && done_.count(std::string(fn.name()))) continue;
            // Binary-symbol fast path: the body lives in liblstdlib.a (or a
            // user -L archive). mlir_gen would skip body emission anyway, so
            // the deep body clone + mirror emit + scan_fn are pure waste here.
            // All transitive generic instantiations referenced by this body
            // are already pre-baked in the same archive (otherwise the archive
            // wouldn't link), so dropping the scan can't leave the worklist
            // missing a required instantiation.
            if (upstream_stub(fn) || (!inline_hinted(fn) && !over_weak(fn) && binary_has_link(std::string(fn.name()), fn.package()))) {
                auto stub = clone_fn_signature(fn, {}, {});
                out_.functions.push_back(stub.view<lir_view::FunctionView>());
                if (has_prev_out_) done_.insert(std::string(fn.name()));
                ++stats_.fn_clones;
                continue;
            }
            auto cloned = clone_fn(fn, {});
            auto cloned_v = cloned.view<lir_view::FunctionView>();
            out_.functions.push_back(cloned_v);
            scan_fn(cloned_v);
            if (has_prev_out_) done_.insert(std::string(fn.name()));
            ++stats_.fn_clones;
        }
    }

    // A const's or static's initializer is code mlir-gen emits (inline at a
    // use, or in __logos_static_init): its coercions demand vtables, its calls
    // their instances. A literal of an all-scalar type (a Unicode table) holds
    // neither: skipped.
    out_.type_pool.arena_or_init();
    std::function<bool(TypeRef)> scalar_only = [&](TypeRef t) {
        using K = LogosType::Kind;
        if (!t) return false;
        switch (t.kind()) {
        case K::Array: return scalar_only(t.elem());
        case K::Tuple: for (auto x : t.tuple_elems()) if (!scalar_only(x)) return false; return true;
        case K::Bool: case K::Char: case K::F32: case K::F64: case K::I8: case K::U8: case K::I16:
        case K::U16: case K::I24: case K::U24: case K::I32: case K::U32: case K::I56: case K::U56:
        case K::I64: case K::U64: case K::I128: case K::U128: case K::Usize: case K::Isize: return true;
        default: return false;
        }
    };
    for (auto& c : out_.consts)
        if (c.value() && !(scalar_only(c.type(out_.type_pool.impl())) &&
                           const_promote::is_const_value(c.value(), out_.type_pool.impl(),
                                                         [](TypeRef) { return false; }))) {
            scanning_const_ = &c;
            const_names_generic_ = false;
            scan_expr(c.value());
            scanning_const_ = nullptr;
            // A generic fn item the initializer names (`static F: fn(i64) -> i64 =
            // idf::<i64>;`) or calls (`static S: i64 = k::<u32>();`): the instance, as a
            // body's gets it: subst_expr names the instance (a GenericRef's it enqueues), and
            // a scan of the renamed value enqueues a call's, as an instance body's scan does.
            if (const_names_generic_ && c.self.arena() == out_.type_pool.arena()) {
                DeclBuilder(out_, c.self.addr()).expr(lir_schema::decl_keys::VALUE, subst_expr(c.value(), {}));
                scan_expr(c.value());
            }
        }

    // Process function work-list.
    note_fn_worklist_size(worklist_.size());
    while (!worklist_.empty()) {
        auto item = std::move(worklist_.back());
        worklist_.pop_back();
        // Set current depth for enqueue_if_needed during scan_fn
        depth_ = item.depth;
        note_depth(depth_);
        // Binary-symbol fast path: the archive already has the body of this
        // generic instance (stdlib emit_module pre-baked it). Emit a
        // signature-only stub so mlir_gen can forward-declare; skip mirror
        // + scan_fn to save the deep body walk.
        if (!instance_keeps_body(item.tmpl) && binary_has_link(item.mangled, item.tmpl.package())) {
            auto stub = clone_fn_signature(item.tmpl, item.subst, item.packs);
            stub.str_always(lir_schema::decl_keys::NAME, item.mangled);
            out_.functions.push_back(stub.view<lir_view::FunctionView>());
            ++stats_.fn_instances;
            note_fn_worklist_size(worklist_.size());
            continue;
        }
        // T2-24 (B): const-arg spec — bake the literals into this clone by
        // exposing them to subst_expr's VarRef case for the body walk only.
        current_const_args_.clear();
        for (auto& [pn, cv] : item.const_args) current_const_args_[pn] = cv;
        auto inst = instantiate_fn(item.tmpl, item.mangled, item.subst, item.packs);
        current_const_args_.clear();
        auto inst_v = inst.view<lir_view::FunctionView>();
        out_.functions.push_back(inst_v);
        scan_fn(inst_v);
        ++stats_.fn_instances;
        note_fn_worklist_size(worklist_.size());
    }
    depth_ = 0;

    // Demand instantiation of generic structs declared via #[type_code=N] eidos Foo<T>;
    // even when no Logos code directly references Foo<T> as a variable type.
    // This ensures that blanket trait-impl methods (e.g. `impl<T> WritStringify for
    // Array<T>`) get cloned into those structs so tag-dispatch entries can be emitted
    // for blob-literal types like @<I32>[...] (which are produced at C++ level without
    // ever instantiating the Logos struct in user code).
    {
        const TypePoolImpl* iapool = out_.type_pool.impl();
        for (auto& ia : out_.inst_annotations) {
            TypeRef st = ia.struct_type(iapool);
            if (st && !ia.mangled_name().empty() &&
                    ia.mangled_name().find("$G") != std::string_view::npos) {
                record_needed_struct(st);
            }
        }
    }

    // Instantiate all generic structs referenced by the output.
    instantiate_struct_templates();

    // Instantiate all generic enums referenced by the output.
    instantiate_enum_templates();

    // L1.3: `instantiate Foo<T>;` and `pub instantiate Foo<T>;` carry
    // is_root_pin=true. In lazy mode, that means "treat every inherent + trait
    // method of this instance as a worklist root" — the C++
    // `template class Foo<int>;` analog. In eager mode it's a no-op (every
    // method was already cloned).
    if (lazy_methods_) {
        const TypePoolImpl* iapool = out_.type_pool.impl();
        for (auto& ia : out_.inst_annotations) {
            if (!ia.is_root_pin()) continue;
            TypeRef st = ia.struct_type(iapool);
            if (!st) continue;
            auto kind = TypeRef(st).kind();
            if (kind != LogosType::Kind::Struct &&
                kind != LogosType::Kind::ZonedStruct)
                continue;
            std::string base{TypeRef(st).struct_name()};
            std::string ia_pkg{TypeRef(st).pkg_name()};
            // Pkg-aware: prefer pkg-qualified method-template lookup. If the
            // struct exists in this pkg (template registered) but has no
            // methods, accept that — don't fall back to bare which would
            // pull in another pkg's same-named struct's methods.
            auto* sit_inner = find_struct_method_templates_guarded(ia_pkg, base);
            if (!sit_inner) continue;
            std::string concrete = concrete_struct_name(st);
            // Strip overload-disambiguation suffix `__g__<sig>` so the dest
            // name matches what user call sites produce (and what eager-mode
            // clone_struct_def emits). enqueue_method_inst's match loop picks
            // up overloads via prefix-matching on the stripped name.
            StrSet seen_short;
            for (auto& [mname, _] : *sit_inner) {
                std::string short_name = mname;
                if (auto p = short_name.find("__g__"); p != std::string::npos)
                    short_name.resize(p);
                if (!seen_short.insert(short_name).second) continue;
                pinned_method_roots_.insert(concrete + "__" + short_name);
                enqueue_method_inst(st, short_name);
            }
        }
    }

    // Drain deferred method enqueues from the non-generic-fn scan above
    // exactly once now that line-426 instantiate_struct_templates() has
    // populated concrete_struct_types_. Each resolvable entry promotes to
    // method_worklist_; the rest stay in deferred for later drain inside
    // the fixpoint loop below. One-shot to avoid the loop spinning on
    // entries whose concrete struct is never produced.
    drain_deferred_methods_();

    // L1.1: lazy-method drain fixpoint. No-op in eager mode (default) since
    // method_worklist_ stays empty. When LOGOS_LAZY_METHODS=1, scan_fn enqueues
    // method instances on the receiver's concrete struct; draining clones each
    // method, scans its body, which may enqueue more functions or methods. A
    // method body may also reference new generic struct types — re-run
    // instantiate_struct_templates / _enums to drain those.
    while (!method_worklist_.empty() || !worklist_.empty() ||
           !needed_struct_insts_.empty() || !free_fn_queue_.empty()) {
        // Prune mode: method/generic bodies cloned in this fixpoint may call
        // further non-generic free fns — clone those before the rest so their
        // own scan_fn can feed the same iteration's worklists.
        ++stats_.fixpoint_iters;
        drain_free_fn_queue();
        drain_method_worklist();
        while (!worklist_.empty()) {
            auto item = std::move(worklist_.back());
            worklist_.pop_back();
            depth_ = item.depth;
            if (!instance_keeps_body(item.tmpl) && binary_has_link(item.mangled, item.tmpl.package())) {
                auto stub = clone_fn_signature(item.tmpl, item.subst, item.packs);
                stub.str_always(lir_schema::decl_keys::NAME, item.mangled);
                out_.functions.push_back(stub.view<lir_view::FunctionView>());
                continue;
            }
            auto inst = instantiate_fn(item.tmpl, item.mangled, item.subst, item.packs);
            auto inst_v = inst.view<lir_view::FunctionView>();
            out_.functions.push_back(inst_v);
            scan_fn(inst_v);
        }
        if (!needed_struct_insts_.empty()) instantiate_struct_templates();
        instantiate_enum_templates();
        drain_deferred_methods_();
        depth_ = 0;
    }

    // L1.2: in lazy mode, pin every trait method on every concrete generic
    // struct before emitting dispatch entries. Without this, the entry-emit
    // loop below would skip methods that haven't been demanded by a direct
    // call site, leaving dispatch tables pointing at unresolved symbols.
    // No-op in eager mode (clone_struct_def already cloned every method).
    if (lazy_methods_) {
        for (auto& sd : out_.structs) {
            std::string sd_name(sd.name());
            std::string base = sd_name;
            auto p = base.find("$G");
            if (p == std::string::npos) continue;  // not a generic instance
            base = base.substr(0, p);
            // An ambiguous name (two packages declare `Weak`) carries a "$M<tag>"
            // coexistence run before "$G"; the impl's target is the bare name.
            if (auto m = base.find("$M"); m != std::string::npos) base.resize(m);
            auto cit = concrete_struct_types_.find(sd_name);
            if (cit == concrete_struct_types_.end()) continue;
            for (auto& impl : out_.impls) {
                if (impl.is_blanket()) continue;
                std::string impl_trait(impl.trait_name());
                if (impl_trait.empty()) continue;
                if (impl.target_type() != base) continue;
                for (auto& td : out_.traits) {
                    if (td.name() != impl_trait) continue;
                    td.each_method([&](lir_view::TraitMethodSigView tm) {
                        std::string mname(tm.name());
                        std::string sym = sd_name + "__" + mname;
                        pinned_method_roots_.insert(sym);
                        enqueue_method_inst(cit->second, mname);
                    });
                }
                // `Drop` is special: its `drop` is invoked IMPLICITLY by
                // drop-glue (SDrop), which scan_fn does not demand-pin — and
                // the lang-item `Drop` trait lives in a precompiled library, so
                // it is absent from out_.traits and the loop above pins
                // nothing. Without this, a generic struct's `impl Drop` (the
                // common `Box`/`Vec` shape) never instantiates `drop` in lazy
                // mode and the destructor silently never runs. Pin it directly.
                if (impl_trait == "Drop") {
                    pinned_method_roots_.insert(sd_name + "__drop");
                    enqueue_method_inst(cit->second, "drop");
                    // …AND UNDER ITS QUALIFIED KEY. When the same type also has
                    // an INHERENT `drop`, collect_fn's G156-5 leaves the
                    // inherent on the plain base and files this one as
                    // `Drop__drop`; enqueuing only "drop" then instantiates the
                    // inherent method and the destructor is never cloned. A
                    // no-op when no such template exists (matches.empty()).
                    // PROBES.md 2026-09-04drop §3 site D.
                    pinned_method_roots_.insert(sd_name + "__Drop__drop");
                    enqueue_method_inst(cit->second, "Drop__drop");
                }
            }
        }
        // Re-drain — methods may transitively pull in more functions/methods.
        drain_all_();
    }

    // Emit dispatch entries for generic-trait-impls over generic structs
    // (`impl<T> Trait for GenericStruct<T>`).  Sema only emits dispatch
    // entries for concrete impls; for generic ones, we iterate the
    // monomorphized struct set and cross-reference against impls whose
    // target is the template's base name.
    for (auto& sd : out_.structs) {
        if (sd.type_code() == 0) continue;
        std::string sd_name(sd.name());
        // Extract the base name: "Array$G1$AnyVal" → "Array".
        std::string base = sd_name;
        if (auto p = base.find("$G"); p != std::string::npos)
            base = base.substr(0, p);
        if (auto m = base.find("$M"); m != std::string::npos) base.resize(m);   // ambiguous-name tag
        for (auto& impl : out_.impls) {
            if (impl.is_blanket()) continue;  // those use a different path
            std::string impl_trait(impl.trait_name());
            if (impl_trait.empty()) continue;
            if (impl.target_type() != base) continue;
            // Find tag_system for this trait.
            std::string tag_system;
            for (auto& td : out_.traits)
                if (td.name() == impl_trait) { tag_system = std::string(td.tag_dispatch_system()); break; }
            if (tag_system.empty()) continue;
            // Emit entries for each method of the trait that's present as
            // a cloned method on the concrete struct.
            for (auto& td : out_.traits) {
                if (td.name() != impl_trait) continue;
                td.each_method([&](lir_view::TraitMethodSigView tm) {
                    std::string mname(tm.name());
                    std::string sym = sd_name + "__" + mname;
                    // Only emit if the method actually exists (cloned by mono).
                    // Capture the actual (pkg-qualified, sig-suffixed) symbol
                    // so the dispatch table init resolves correctly.
                    std::string actual_sym;
                    sd.each_method([&](lir_view::FunctionView sm) {
                        if (actual_sym.empty() && bare_fn_name(sm.name()) == sym)
                            actual_sym = std::string(sm.name());
                    });
                    if (actual_sym.empty()) {
                        for (auto& f : out_.functions)
                            if (bare_fn_name(f.name()) == sym) { actual_sym = std::string(f.name()); break; }
                    }
                    if (actual_sym.empty()) return;
                    // Dedup: skip if an equivalent entry already exists (sema
                    // may have emitted one for a concrete specialization).
                    bool dup = false;
                    for (auto& e : out_.dispatch_entries)
                        if (e.tag_system() == tag_system && e.trait_name() == impl_trait &&
                            e.method_name() == mname && e.type_code() == sd.type_code())
                            { dup = true; break; }
                    if (dup) return;
                    namespace dpk = lir_schema::dispatch_keys;
                    DeclBuilder de(out_, lir_schema::decl::Code::DispatchEntry, /*cap=*/8);
                    de.str(dpk::TAG_SYSTEM, tag_system);
                    de.str(dpk::TRAIT_NAME, impl_trait);
                    de.str(dpk::METHOD_NAME, mname);
                    de.str(dpk::FN_SYMBOL, actual_sym);
                    de.str(dpk::IMPL_TYPE_NAME, sd_name);
                    de.i64(dpk::TYPE_CODE, (int64_t)sd.type_code());
                    out_.dispatch_entries.push_back(de.view<lir_view::DispatchEntryView>());
                    ++stats_.dispatch_entries;
                });
            }
        }
    }

    fill_vtables_();
    fill_drop_symbols_();

    out_.diags          = std::move(in_.diags);
    out_.binary_symbols = std::move(in_.binary_symbols);
    out_.share_generics = in_.share_generics;

    // Deferred-emission poison guard: demote poisoned fns (see mono_impl.hpp)
    // to declarations. mlir_gen keys is_binary_skip off these link names.
    if (!missing_struct_insts_.empty() || !poisoned_fns_.empty()) {
        // Probe pass: find every fn whose types reference a struct instance
        // whose template was missing (or an EMPTY-NAME struct — an unresolved
        // name that survived sema), and demote it too.
        missing_probe_ = &missing_struct_insts_;
        auto* mp_pool = out_.type_pool.impl();
        for (auto& fn : out_.functions) {
            missing_hit_ = false;
            collect_type_for_structs(fn.ret_type(mp_pool));
            for (auto& p : fn.params()) collect_type_for_structs(p.type(mp_pool));
            if (!missing_hit_ && (bool)fn.body())
                collect_struct_needs_from_block(fn.body());
            if (missing_hit_)
                poisoned_fns_.insert(sym::link_name(fn, out_.pkg_module_ids));
        }
        for (auto& sd : out_.structs) {
            sd.each_method([&](lir_view::FunctionView m) {
                if (!m) return;
                missing_hit_ = false;
                collect_type_for_structs(m.ret_type(mp_pool));
                for (auto& p : m.params()) collect_type_for_structs(p.type(mp_pool));
                if (!missing_hit_ && (bool)m.body())
                    collect_struct_needs_from_block(m.body());
                if (missing_hit_)
                    poisoned_fns_.insert(sym::link_name(m, out_.pkg_module_ids));
            });
        }
        missing_probe_ = nullptr;
        if (!poisoned_fns_.empty())
            std::fprintf(stderr,
                "mono: note: %zu unresolved struct template(s)/name(s) "
                "(awaiting metaprog emission?); %zu fn(s) demoted to trap "
                "stubs\n",
                missing_struct_insts_.size(), poisoned_fns_.size());
    }
    for (auto& n : poisoned_fns_)
        out_.poisoned_fns.insert(n);
    // The driver's poisoned set (metaprog stubs it kept as declarations-with-
    // trap) survives mono: dropping it gave those stubs an empty body, and a
    // call fell through into whatever code followed.
    for (auto& n : in_.poisoned_fns)
        out_.poisoned_fns.insert(n);
    out_.metaprog_deferred_diags = in_.metaprog_deferred_diags;

    // B.6 Stage 1b: full bulk emit pass replaced with cache-only walker.
    // Functions, struct methods, and enum-impl methods are emit'd eagerly at
    // their push_back sites. The remaining items moved wholesale from in_ →
    // out_ (impl methods, const value exprs) carry mirror_ptr_ from sema
    // but need their fresh out_.mirror_table cache populated for downstream
    // offset → ptr reverse lookups (mlir_gen, borrow_check).
    lir_mirror_populate_moved(out_, *out_.mirror_table);

    if (stats_enabled_) {
        std::fprintf(stderr,
            "[mono-stats] fn_clones=%llu fn_inst=%llu method_inst=%llu "
            "struct_inst=%llu enum_inst=%llu dispatch=%llu "
            "peak_fn_wl=%zu peak_method_wl=%zu peak_depth=%d "
            "enqueue=%llu defer=%llu rescans=%llu peak_deferred=%zu "
            "fixpoint=%llu emitted_checks=%llu\n",
            (unsigned long long)stats_.fn_clones,
            (unsigned long long)stats_.fn_instances,
            (unsigned long long)stats_.method_instances,
            (unsigned long long)stats_.struct_instances,
            (unsigned long long)stats_.enum_instances,
            (unsigned long long)stats_.dispatch_entries,
            stats_.peak_fn_worklist,
            stats_.peak_method_worklist,
            stats_.peak_depth,
            (unsigned long long)stats_.enqueue_calls,
            (unsigned long long)stats_.defer_pushes,
            (unsigned long long)stats_.defer_rescans,
            stats_.peak_deferred,
            (unsigned long long)stats_.fixpoint_iters,
            (unsigned long long)stats_.emitted_checks);
    }

    // Ask THIS engine about every struct it emitted — including every generic
    // INSTANTIATION, which is where a generic's layout first exists — so the
    // ledger `verify_layout_engines` checks is a statement about the whole
    // program and not about the two types a DST access happened to touch.
    if (logos::compiler::layout::recording_enabled()) {
        SubstMap none;
        for (auto& sd : out_.structs)
            (void)struct_view_layout(
                sd, none, logos::compiler::layout::type_key(sd.pkg(), sd.name()));
    }

    // Trait items with no impl: a metaprogram round or a round the driver
    // will repeat hands them back; otherwise each is an ICE.
    if (!trait_item_misses_.empty()) {
        if (metaprog_round_ || defer_trait_item_misses_)
            out_.trait_item_misses = std::move(trait_item_misses_);
        else
            for (auto& m : trait_item_misses_)
                out_.diags.diags.push_back({Diag::Level::Error, "mono", "internal: " + m, "", 0});
    }
    return std::move(out_);
}

// ── Public entry point ─────────────────────────────────────────────────────

lir::LProgram mono_pass(lir::LProgram prog, int max_instantiation_depth) noexcept(false) {
    Mono m(max_instantiation_depth);
    return m.run(std::move(prog), max_instantiation_depth);
}

lir::LProgram mono_pass(lir::LProgram prog, MonoOpts opts) {
    auto mp = std::make_unique<Mono>(opts.max_instantiation_depth);
    Mono& m = *mp;
    m.set_entry_points(std::move(opts.entry_points));
    m.set_program_roots(opts.program_roots);
    m.set_metaprog_round(opts.metaprog_round);
    m.set_defer_trait_item_misses(opts.defer_trait_item_misses);
    // M6.2: seed mono with previous iter's output so already-cloned
    // generic instances + passed-through non-generics are preserved and
    // not re-cloned this call.
    bool has_prev = !opts.prev_out.functions.empty() ||
                    !opts.prev_out.structs.empty() ||
                    !opts.prev_out.enums.empty();
    if (has_prev) m.set_prev_out(std::move(opts.prev_out));
    // M3 step 3: forward the stdlib template catalog (non-owning; caller
    // keeps it alive across this mono_pass call).
    m.set_stdlib_exports(opts.stdlib_exports);
    auto out = m.run(std::move(prog), opts.max_instantiation_depth);
    if (opts.oracle_out) *opts.oracle_out = std::make_unique<MonoTypeOracle>(std::move(mp));
    return out;
}

} // namespace logos::compiler
