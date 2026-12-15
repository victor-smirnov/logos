// Logos project — https://github.com/victor-smirnov/logos
//
// mono_subst.cpp — Type substitution for the monomorphization pass.

#include "mono_impl.hpp"

namespace logos::compiler {

// Phase 5.B step 3: thin wrapper around TypePool::intern_foreign so all
// "pull a foreign TypeRef into our local pool" calls have a uniform name
// at the call site. Recursion lives on TypePool itself (so non-Mono
// callers — notably lir_mirror's type_av — can use it without threading
// Mono through every emit boundary).
TypeRef Mono::localize_type(TypeRef tv) noexcept {
    return out_.type_pool.intern_foreign(tv);
}

TypeRef Mono::subst_type(TypeRef tv, const SubstMap& s) noexcept {
    if (!tv) return tv;
    // An integer inference variable (`?lK`, ADR 0030 S7): the function's
    // solution (sema's infer_substs), never `{integer}` past this point.
    if (tv.kind() == LogosType::Kind::IntLit && !std::string_view(tv.type_var_name()).empty()) {
        auto it = s.find(std::string(tv.type_var_name()));
        return it != s.end() ? it->second : tv;
    }
    // Phase 5.B step 3 NOTE: deliberately NO eager localize here. Eager
    // localize eats >1s on iterator-heavy compiles because every
    // recursive subst_type call would deep-copy types that are then
    // either thrown away or re-substituted. Foreign offsets are caught
    // at the write boundary instead: lir_mirror's type_av calls
    // intern_foreign so anything stored into a local mirror's TYPE
    // field is local by construction. Reads through foreign TypeRefs
    // are safe — lir_view's accessors are cross-arena-aware.
    if (tv.kind() == LogosType::Kind::TypeVar || tv.kind() == LogosType::Kind::ConstVar) {
        // const-length-overhaul: a deferred const-arg EXPRESSION rides a
        // ConstVar whose name is postfix-encoded (`f::<{N+1}>`). Evaluate it
        // against the substitution and fold to an IntLit — the const-arg analog
        // of a deferred array length. Never survives to codegen as a ConstVar.
        if (tv.kind() == LogosType::Kind::ConstVar) {
            std::string nm(tv.type_var_name());
            if (nm.rfind(ARR_LEN_EXPR_PFX, 0) == 0) {
                auto v = eval_len_postfix(
                    std::string_view(nm).substr(ARR_LEN_EXPR_PFX.size()),
                    make_len_leaf_resolver(
                        [&](const std::string& p) -> TypeRef {
                            auto pit = s.find(p);
                            return pit != s.end() ? TypeRef(pit->second) : TypeRef(nullptr);
                        },
                        [&](TypeRef ct, const std::string& cn) { return assoc_const_value_(ct, cn); }));
                if (v) {
                    LogosTypeBuilder lt; lt.kind = LogosType::Kind::IntLit; lt.const_val = *v;
                    return out_.type_pool.alloc(lt);
                }
                return tv;
            }
            // `sizeof...(P)` as a const argument (a `[T; N]` parameter's N
            // inferred from a pack-sized array): the pack's concrete arity.
            if (nm.rfind(ARR_LEN_PACK_PFX, 0) == 0) {
                auto pit = cur_packs_.find(nm.substr(ARR_LEN_PACK_PFX.size()));
                if (pit != cur_packs_.end()) {
                    LogosTypeBuilder lt; lt.kind = LogosType::Kind::IntLit;
                    lt.const_val = static_cast<int64_t>(pit->second.size());
                    return out_.type_pool.alloc(lt);
                }
            }
        }
        auto it = s.find(tv.type_var_name());   // transparent: no std::string
        if (it != s.end()) return it->second;
        // ADR 0041 D4: an opaque type reveals to its hidden type, over its arguments.
        if (std::string_view(tv.struct_name()).starts_with("impl#")) {
            auto hit = in_.opaque_hidden.find(std::string(tv.struct_name()));
            auto ta = tv.type_args();
            SubstMap hs;
            if (hit == in_.opaque_hidden.end() && !ta.empty()) {
                // A trait's opaque type (D6): the impl for this Self supplies it.
                auto iit = in_.opaque_impls.find(std::string(tv.struct_name()));
                TypeRef self = subst_type(ta[0], s);
                if (iit == in_.opaque_impls.end() || !self || self.kind() == LogosType::Kind::TypeVar) return tv;
                for (auto& oi : iit->second) {
                    SubstMap b;
                    if (!unify_impl_target(self, oi.self, b)) continue;
                    hit = in_.opaque_hidden.find(oi.impl_key);
                    if (hit == in_.opaque_hidden.end()) break;
                    auto& ps = hit->second.first;
                    for (size_t i = 0; i < ps.size(); ++i) {
                        if (i < oi.impl_params) { if (auto bi = b.find(ps[i]); bi != b.end()) hs[ps[i]] = bi->second; }
                        else if (size_t j = 1 + oi.trait_params + (i - oi.impl_params); j < ta.size()) hs[ps[i]] = subst_type(ta[j], s);
                    }
                    break;
                }
                if (hit == in_.opaque_hidden.end() || reveal_depth_ > 32) return tv;
            } else {
                if (hit == in_.opaque_hidden.end() || reveal_depth_ > 32) return tv;
                for (size_t i = 0; i < hit->second.first.size() && i < ta.size(); ++i)
                    hs[hit->second.first[i]] = subst_type(ta[i], s);
            }
            ++reveal_depth_;
            TypeRef r = subst_type(hit->second.second, hs);
            --reveal_depth_;
            return r;
        }
        return tv;
    }
    if (tv.kind() == LogosType::Kind::Array) {
        auto elem = subst_type(tv.elem(), s);
        // ONE implementation, shared with sema — see subst_arr_len. `cur_packs_`
        // holds the concrete expansion of a variadic pack at mono; sema has no
        // such table and passes a lookup that never finds one.
        auto r = subst_arr_len(
            tv.arr_size(), tv.arr_size_var(),
            [&](const std::string& n) -> TypeRef {
                auto it = s.find(n);
                return it != s.end() ? TypeRef(it->second) : TypeRef(nullptr);
            },
            [&](const std::string& pname) -> std::pair<bool, uint64_t> {
                auto pit = cur_packs_.find(pname);
                if (pit == cur_packs_.end()) return {false, 0};
                return {true, static_cast<uint64_t>(pit->second.size())};
            },
            [&](TypeRef ct, const std::string& cn) { return assoc_const_value_(ct, cn); });
        if (elem == tv.elem() && r.size == tv.arr_size() && r.symbolic == tv.arr_size_var())
            return tv;
        LogosTypeBuilder nt = tv.to_builder();
        nt.elem = elem;
        nt.arr_size = r.size;
        nt.arr_size_var = r.symbolic;
        return out_.type_pool.alloc(nt);
    }
    switch (tv.kind()) {
    case LogosType::Kind::Ptr:
    case LogosType::Kind::Ref:
    case LogosType::Kind::MutRef: {
        auto inner = subst_type(tv.pointee(), s);
        // Phase 1B-2: when a `T: ?Sized` substitution lands an UnsizedSlice<U>
        // inside `&T` / `&mut T` / `*const T` / `*mut T`, canonicalise to
        // the existing Kind::Slice (fat-pointer ABI). Mirrors the sema-side
        // subst_type_sema canonicalisation; mono operates over the same
        // type-pool but with its own allocator/recorder.
        // ADR 0028: behind a RAW pointer each canonical fat form is marked raw
        // (a distinct type from the reference, as in Rust).
        const bool raw_ptr = tv.kind() == LogosType::Kind::Ptr;
        if (inner && inner.kind() == LogosType::Kind::UnsizedSlice) {
            LogosTypeBuilder snt; snt.kind = LogosType::Kind::Slice;
            snt.elem = inner.elem();
            if (raw_ptr) { snt.mut_ptr = tv.mut_ptr(); snt.const_val = int64_t(TypeRef::RAW_FAT_BIT); }
            return out_.type_pool.alloc(std::move(snt));
        }
        // Phase 1B-4: same canonicalisation for UnsizedDyn → TraitObject.
        if (inner && inner.kind() == LogosType::Kind::UnsizedDyn) {
            LogosTypeBuilder tnt; tnt.kind = LogosType::Kind::TraitObject;
            tnt.trait_name = std::string(inner.trait_name());
            tnt.pkg_name   = std::string(inner.pkg_name());   // #438: the trait's package
            tnt.type_args = inner.type_args();
            tnt.gat_args = inner.gat_args();   // `dyn P<Out = T>`'s bindings
            tnt.assoc_type_name = std::string(inner.assoc_type_name());
            if (raw_ptr) { tnt.mut_ptr = tv.mut_ptr(); tnt.const_val = int64_t(TypeRef::RAW_FAT_BIT); }
            else if (tv.kind() == LogosType::Kind::MutRef) tnt.const_val = int64_t(TypeRef::DYN_MUT_BORROW_BIT);   // #741
            if (const int64_t bits = inner.const_val().value_or(0) & int64_t(0x300))   // `+ Send` / `+ Sync`
                tnt.const_val = tnt.const_val.value_or(0) | bits;
            return out_.type_pool.alloc(std::move(tnt));
        }
        // Phase 1B-14: when substitution lands a custom-DST struct as the
        // pointee (is_dst on its LStructDef), canonicalise to DstRef.
        // Mirror of sema_decl's resolve_type canonicalisation, applied at
        // mono substitution time when T binds to a DST struct.
        if (inner && (inner.kind() == LogosType::Kind::Struct ||
                      inner.kind() == LogosType::Kind::ZonedStruct)) {
            std::string sn(inner.struct_name());
            // Phase 1B-14: trust the template's is_dst flag. For generic
            // DST instantiations (post-subst last field unsized), sema's
            // canonicalisation already produced DstRef at type-resolution
            // time; we don't repeat the recursive check here (it would
            // re-walk the struct's field type, potentially deep into
            // self-referential generic types).
            // M2: bare-first lookup preserves prior behavior for this
            // specific call (DST flag is pkg-independent in practice, but
            // bare-first is the historical ordering here).
            auto sit_ptr = find_struct_template_bare_first(inner.pkg_name(), sn);
            // Per-instance DST: the template is NOT flagged is_dst (its tail is
            // a generic `T`, not a literal `[U]`), but THIS instantiation bound
            // that tail param to an unsized type — `Inner<dyn Tr>` /
            // `RcInner<dyn Tr>`. The instance is then a custom-DST and `*mut/&`
            // to it is a fat pointer (inst_is_dst_: the template's last field is
            // the tail type-param, and this instance binds it to an unsized type
            // or to such an instance — never through a pointer).
            // Without this, a generic method's `self.inner.field` baked a thin
            // GEP at sema-lower time and reads the fat pointer's data half as
            // the field → garbage. Mirrors sema is_effective_dst at mono time.
            const bool inst_dst = !(sit_ptr.valid() && sit_ptr.is_dst()) && inst_is_dst_(inner);
            // Non-generic custom-DST (`*mut Foo`, Foo has a `[u8]`/`dyn` tail):
            // struct_templates_ is generics-only, so sit_ptr is null here —
            // consult the all-structs index so a non-generic DST pointee
            // canonicalises to DstRef too (matches sema's PTR_TYPE resolve;
            // prevents the field-repr divergence that left it thin Ptr).
            auto any_sit = find_any_struct(inner.pkg_name(), sn);
            bool tmpl_dst = (sit_ptr.valid() && sit_ptr.is_dst()) ||
                            (any_sit.valid() && any_sit.is_dst());
            // Writ / RefRepr: a `#[self_describing]` DST recovers its tail
            // length from an in-band prefix field, so a RAW `*const/*mut Self`
            // stays THIN (kind=Ptr, 8B) — do NOT canonicalise to fat DstRef.
            // `&Self` / `&mut Self` keep the fat repr (no in-band len contract),
            // so the skip is gated on the pointer being a raw Ptr.
            bool self_desc = (sit_ptr.valid() && sit_ptr.self_describing()) ||
                             (any_sit.valid() && any_sit.self_describing());
            if (self_desc && tv.kind() == LogosType::Kind::Ptr) {
                if (inner == tv.pointee()) return tv;
                LogosTypeBuilder nt = tv.to_builder(); nt.pointee = inner;
                return out_.type_pool.alloc(nt);
            }
            if (tmpl_dst || inst_dst) {
                LogosTypeBuilder dn; dn.kind = LogosType::Kind::DstRef;
                dn.struct_name = sn;
                dn.pkg_name = std::string(inner.pkg_name());
                dn.mut_ptr = (tv.kind() == LogosType::Kind::MutRef) ||
                             (tv.kind() == LogosType::Kind::Ptr && tv.mut_ptr());
                dn.type_args = inner.type_args();
                if (raw_ptr) dn.const_val = int64_t(TypeRef::RAW_FAT_BIT);
                return out_.type_pool.alloc(std::move(dn));
            }
        }
        if (inner == tv.pointee()) return tv;
        LogosTypeBuilder nt = tv.to_builder(); nt.pointee = inner;
        return out_.type_pool.alloc(nt);
    }
    case LogosType::Kind::Struct:
    case LogosType::Kind::ZonedStruct: {
        if (tv.type_args().empty()) return tv;
        std::vector<TypeRef> new_args;
        bool changed = false;
        for (auto a : tv.type_args()) {
            auto na = subst_type(a, s);
            changed |= (na != a);
            new_args.push_back(na);
        }
        if (!changed) return tv;
        // `Box<T>` at T := `dyn Tr` is the owning trait object (sema's
        // subst_type_sema collapses it the same way).
        if (new_args.size() == 1 && new_args[0] && is_stdlib_box(tv)) {
            TypeRef ti(new_args[0]);
            if (ti.kind() == LogosType::Kind::UnsizedDyn) {   // `Box<&dyn Tr>` owns a reference (ADR 0047 D11)
                LogosTypeBuilder to = ti.to_builder();
                to.kind = LogosType::Kind::TraitObject;
                // owning kind in the low byte; the Send/Sync bound bits (8, 9) ride along
                to.const_val = int64_t(uint8_t(TypeRef::OwningKind::Box)) | (ti.const_val().value_or(0) & int64_t(0x300));
                return out_.type_pool.alloc(std::move(to));
            }
        }
        LogosTypeBuilder nt = tv.to_builder();
        nt.type_args = std::move(new_args);
        // Track this instantiation for struct monomorphization.
        TypeRef result = out_.type_pool.alloc(nt);
        record_needed_struct(result);
        return result;
    }
    case LogosType::Kind::Enum: {
        if (tv.type_args().empty()) return tv;
        std::vector<TypeRef> new_args;
        bool changed = false;
        for (auto a : tv.type_args()) {
            auto na = subst_type(a, s);
            changed |= (na != a);
            new_args.push_back(na);
        }
        if (!changed) {
            // Still record the need even if types didn't change
            // (e.g., non-generic function using Option<i32>).
            record_needed_enum(tv);
            return tv;
        }
        LogosTypeBuilder nt; nt.kind = LogosType::Kind::Enum;
        nt.enum_name = std::string(tv.enum_name());
        nt.pkg_name  = std::string(tv.pkg_name());  // preserve pkg through subst
        nt.type_args = std::move(new_args);
        TypeRef result = out_.type_pool.alloc(std::move(nt));
        record_needed_enum(result);
        return result;
    }
    case LogosType::Kind::Slice: {
        auto elem = subst_type(tv.elem(), s);
        if (elem == tv.elem()) return tv;
        LogosTypeBuilder nt; nt.kind = LogosType::Kind::Slice;
        nt.elem = elem;
        if (tv.raw_fat()) {   // ADR 0028: a raw slice pointer stays raw
            nt.mut_ptr = tv.mut_ptr();
            nt.const_val = int64_t(TypeRef::RAW_FAT_BIT);
        }
        return out_.type_pool.alloc(std::move(nt));
    }
    case LogosType::Kind::UnsizedSlice: {
        // Phase 1B-2: substitute the element. The UnsizedSlice kind survives
        // here only when it appears outside a `&` / `*` wrapper (caught by
        // the Ptr/Ref/MutRef canonicalisation above). At MLIR-gen time
        // reaching this kind is a sentinel for an unsized value position.
        auto elem = subst_type(tv.elem(), s);
        if (elem == tv.elem()) return tv;
        LogosTypeBuilder nt; nt.kind = LogosType::Kind::UnsizedSlice;
        nt.elem = elem;
        return out_.type_pool.alloc(std::move(nt));
    }
    case LogosType::Kind::UnsizedDyn: {
        // Phase 1B-4: substitute trait type args. Same survival pattern as
        // UnsizedSlice — only reachable outside a `&` / `*` wrapper.
        if (tv.type_args().empty() && tv.gat_args().empty()) return tv;
        std::vector<TypeRef> new_args, new_binds;
        bool changed = false;
        for (auto a : tv.type_args()) {
            auto na = subst_type(a, s);
            changed |= (na != a);
            new_args.push_back(na);
        }
        for (auto g : tv.gat_args()) { auto ng = subst_type(g, s); changed |= (ng != g); new_binds.push_back(ng); }
        if (!changed) return tv;
        // ADR 0047 D3: the package, region and `+ Send` / `+ Sync` bits are kept.
        LogosTypeBuilder nt = tv.to_builder();
        nt.type_args = std::move(new_args);
        nt.gat_args = std::move(new_binds);   // `dyn P<Out = T>`'s bindings
        return out_.type_pool.alloc(std::move(nt));
    }
    case LogosType::Kind::DstRef: {
        // Phase 1B-15: substitute type-args so DstRef<Wrap<T>> can be
        // monomorphised through outer scopes.
        if (tv.type_args().empty()) return tv;
        std::vector<TypeRef> new_args;
        bool changed = false;
        for (auto a : tv.type_args()) {
            auto na = subst_type(a, s);
            changed |= (na != a);
            new_args.push_back(na);
        }
        if (!changed) return tv;
        LogosTypeBuilder dn; dn.kind = LogosType::Kind::DstRef;
        dn.struct_name = std::string(tv.struct_name());
        dn.pkg_name = std::string(tv.pkg_name());
        dn.mut_ptr = tv.mut_ptr();
        dn.type_args = std::move(new_args);
        if (tv.raw_fat()) dn.const_val = int64_t(TypeRef::RAW_FAT_BIT);
        return out_.type_pool.alloc(std::move(dn));
    }
    case LogosType::Kind::TraitObject: {
        if (tv.type_args().empty() && tv.gat_args().empty()) return tv;
        std::vector<TypeRef> new_args, new_binds;
        bool changed = false;
        for (auto a : tv.type_args()) {
            auto na = subst_type(a, s);
            changed |= (na != a);
            new_args.push_back(na);
        }
        for (auto g : tv.gat_args()) { auto ng = subst_type(g, s); changed |= (ng != g); new_binds.push_back(ng); }
        if (!changed) return tv;
        LogosTypeBuilder nt = tv.to_builder();
        nt.type_args = std::move(new_args);
        nt.gat_args = std::move(new_binds);   // `dyn P<Out = T>`'s bindings
        return out_.type_pool.alloc(std::move(nt));
    }
    case LogosType::Kind::Tuple: {
        // Variadic-tuple pack expansion (Phase 4 step 3, mono mirror of
        // sema's subst_type_sema fast-path): `Tuple<[TypeVar(A)]>` where
        // A maps to a concrete Tuple → splice the concrete tuple's
        // elements in place. Lets `&(A...)` substitute to `&(T1, T2, ...)`
        // inside cloned variadic-tuple impl method bodies.
        auto orig_elems = tv.tuple_elems();
        if (orig_elems.size() == 1 && orig_elems[0] &&
            TypeRef(orig_elems[0]).kind() == LogosType::Kind::TypeVar) {
            std::string tv_name(TypeRef(orig_elems[0]).type_var_name());
            auto it = s.find(tv_name);
            if (it != s.end()) {
                TypeRef mapped(it->second);
                if (mapped.kind() == LogosType::Kind::Tuple) {
                    std::vector<TypeRef> new_elems;
                    for (auto e : mapped.tuple_elems())
                        new_elems.push_back(subst_type(e, s));
                    LogosTypeBuilder nt; nt.kind = LogosType::Kind::Tuple;
                    nt.tuple_elems = std::move(new_elems);
                    return out_.type_pool.alloc(std::move(nt));
                }
            }
            // Also check cur_packs_ — variadic fn-param convention
            // stores pack contents under the pack name. A → [T1, T2, ...].
            auto pit = cur_packs_.find(tv_name);
            if (pit != cur_packs_.end()) {
                std::vector<TypeRef> new_elems;
                for (auto e : pit->second)
                    new_elems.push_back(subst_type(e, s));
                LogosTypeBuilder nt; nt.kind = LogosType::Kind::Tuple;
                nt.tuple_elems = std::move(new_elems);
                return out_.type_pool.alloc(std::move(nt));
            }
        }
        std::vector<TypeRef> new_elems;
        bool changed = false;
        for (auto e : tv.tuple_elems()) {
            auto ne = subst_type(e, s);
            changed |= (ne != e);
            new_elems.push_back(ne);
        }
        if (!changed) return tv;
        LogosTypeBuilder nt; nt.kind = LogosType::Kind::Tuple;
        nt.tuple_elems = std::move(new_elems);
        return out_.type_pool.alloc(std::move(nt));
    }
    case LogosType::Kind::FnItem:
        // ADR 0053 N3: a generic fn's item is named by its instance once its arguments are concrete.
        if (!tv.type_args().empty()) {
            std::vector<TypeRef> args;
            bool open = false;
            for (auto a : tv.type_args()) { args.push_back(subst_type(a, s)); open |= contains_typevar(args.back()); }
            LogosTypeBuilder nt = tv.to_builder();
            for (auto& p : nt.closure_params) p = subst_type(p, s);
            nt.closure_ret = subst_type(nt.closure_ret, s);
            if (open) nt.type_args = args;
            else {
                nt.struct_name = mangle(std::string(tv.struct_name()), args);
                nt.type_args.clear();
                enqueue_if_needed(nt.struct_name, args);
            }
            return out_.type_pool.alloc(std::move(nt));
        }
        [[fallthrough]];
    case LogosType::Kind::FnPtr:
    case LogosType::Kind::Closure: {
        // Substitute fn-ptr / closure signatures: `fn(T, U) -> V` carries
        // its argument list and return type in closure_params/closure_ret
        // (same slots as Closure). When T/U/V are TypeVars bound by the
        // surrounding generic, recurse into them; otherwise pass through.
        std::vector<TypeRef> new_params;
        bool changed = false;
        for (auto p : tv.closure_params()) {
            auto np = subst_type(p, s);
            changed |= (np != p);
            new_params.push_back(np);
        }
        TypeRef new_ret = subst_type(tv.closure_ret(), s);
        changed |= (new_ret != tv.closure_ret());
        // ADR 0029 S2: substitute the CAPTURES, and let them decide `changed` —
        // a closure literal in a generic fn has a signature free of the
        // generic's vars far more often than it has an env free of them. See
        // the twin arm in sema.cpp's subst_type_sema.
        std::vector<TypeRef> new_caps;
        for (auto c : tv.closure_captures()) {
            TypeRef nc = subst_type(c, s);
            changed |= (nc != c);
            new_caps.push_back(nc);
        }
        // ADR 0053 N5: a literal's type is generic over its parent's parameters.
        std::vector<TypeRef> new_args;
        if (tv.kind() == LogosType::Kind::Closure)
            for (auto a : tv.type_args()) {
                TypeRef na = subst_type(a, s);
                changed |= (na != a);
                new_args.push_back(na);
            }
        if (!changed) return tv;
        LogosTypeBuilder nt = tv.to_builder();
        nt.closure_params = std::move(new_params);
        nt.closure_ret    = new_ret;
        if (tv.kind() == LogosType::Kind::Closure) {
            nt.closure_captures = std::move(new_caps);
            nt.type_args = std::move(new_args);
        }
        return out_.type_pool.alloc(std::move(nt));
    }
    case LogosType::Kind::AssocType: {
        // The projection `<Base as Trait>::Name`: substitute the base, then the
        // impl of the trait for it answers.
        auto subbed_base = subst_type(tv.assoc_base(), s);
        TypeRef sbv{subbed_base};
        // The trait's arguments the projection names, substituted like the base.
        std::vector<TypeRef> targs;
        bool targs_changed = false;
        for (auto a : tv.type_args()) {
            TypeRef na = a ? subst_type(a, s) : a;
            targs_changed = targs_changed || na != a;
            targs.push_back(na);
        }
        // A generic associated type's own arguments (`Z::Ptr<T>`'s `T`).
        std::vector<TypeRef> gargs;
        for (auto g : tv.gat_args()) {
            TypeRef ng = g ? subst_type(g, s) : g;
            targs_changed = targs_changed || ng != g;
            gargs.push_back(ng);
        }
        // ADR 0030 S9 row 5: the item of the impl C-OBL selects for the
        // concrete base, by the trait's identity and arguments.
        // `<dyn P<Out = T> as P>::Out` is T: the object's binding, named in
        // assoc_type_name (as sema's dyn_bound_assoc_).
        if (sbv && (sbv.kind() == LogosType::Kind::UnsizedDyn || sbv.kind() == LogosType::Kind::TraitObject)) {
            auto binds = sbv.gat_args();
            const std::string names(sbv.assoc_type_name());
            size_t pos = 0;
            for (size_t i = 0; i < binds.size() && pos <= names.size(); ++i) {
                size_t c = names.find(',', pos);
                if (c == std::string::npos) c = names.size();
                if (std::string_view(names).substr(pos, c - pos) == tv.assoc_type_name() && binds[i])
                    return subst_type(binds[i], s);
                pos = c + 1;
            }
        }
        if (sbv && !contains_typevar(subbed_base)) {
            std::string bare(tv.trait_name());
            if (auto p = bare.find("$G"); p != std::string::npos) bare.resize(p);
            std::string id = tv.pkg_name().empty() ? bare : std::string(tv.pkg_name()) + "::" + bare;
            if (TypeRef r = project_assoc_(id, subbed_base, targs, tv.assoc_type_name(), gargs)) return subst_type(r, {});
        }
        // Nothing else resolves the projection: the per-spelling key lookup, the
        // G156-1 suffix scan, the generic-impl bucket and the blanket fallback
        // are gone (census: 0 projections reached them while an impl existed;
        // before the metaclass-factory drain emits a family there is none, and
        // the projection stays as it is, as it did).
        if (subbed_base != tv.assoc_base() || targs_changed) {
            LogosTypeBuilder nt = tv.to_builder();
            nt.assoc_base = subbed_base;
            nt.type_args = std::move(targs);
            nt.gat_args = std::move(gargs);
            return out_.type_pool.alloc(std::move(nt));
        }
        return tv;
    }
    case LogosType::Kind::CfgSlotType: {
        // <type:CFG.path> — extract the type stored at the given path of
        // WritStatic-bound CFG. CFG can be a const-generic param
        // (resolves through `s`) or a type alias to an WStaticLit (already
        // a concrete bound when type aliases are inlined). When CFG is not
        // yet concrete, stay deferred.
        //
        // The path is encoded in `assoc_type_name` (one entry per step,
        // each as `kind_byte + payload`, joined by 0x1F):
        //   'F' + name   — string-keyed map field
        //   'I' + intstr — integer-keyed map field
        //   'A' + intstr — array index
        std::string cfg_name = std::string(tv.type_var_name());
        std::string path_enc = std::string(tv.assoc_type_name());
        TypeRef cfg = nullptr;
        auto sit = s.find(cfg_name);
        if (sit != s.end()) cfg = sit->second;
        if (cfg) cfg = subst_type(cfg, s);
        if (!cfg || TypeRef(cfg).kind() != LogosType::Kind::WStaticLit) return tv;
        uint64_t hash = (uint64_t)cfg.const_val().value_or(0);
        auto rav = out_.wstatic_registry_.get(std::to_string(hash));
        if (rav.is_null()) return tv;
        lir_view::ExprRef eref(out_.type_pool.arena(), rav);
        if (eref.addr() == nullptr) return tv;
        if (eref.kind() != lir_schema::expr::Code::WritLit) return tv;
        // Decode path.
        struct Step { char kind; std::string name; int64_t index; };
        std::vector<Step> steps;
        {
            size_t p = 0;
            while (p < path_enc.size()) {
                Step st{};
                st.kind = path_enc[p++];
                size_t e = path_enc.find('\x1F', p);
                if (e == std::string::npos) e = path_enc.size();
                std::string payload = path_enc.substr(p, e - p);
                if (st.kind == 'F') st.name = std::move(payload);
                else st.index = std::stoll(payload);
                steps.push_back(std::move(st));
                p = e + 1;
            }
        }
        // Walk path through the Writ value.
        lir_view::WritValRef cur = lir_view::EWritLitView{eref}.root();
        for (auto& st : steps) {
            using K = lir_schema::writ_val::Code;
            bool found = false;
            if (st.kind == 'F' || st.kind == 'I') {
                if (cur.kind() != K::Map) return tv;
                auto map = lir_view::WVMapView{cur};
                if (st.kind == 'F' && !map.int_keyed()) {
                    for (uint64_t i = 0, n = map.size(); i < n; ++i)
                        if (map.str_key(i) == st.name) { cur = map.value(i); found = true; break; }
                } else if (st.kind == 'I' && map.int_keyed()) {
                    for (uint64_t i = 0, n = map.size(); i < n; ++i)
                        if (map.int_key(i) == st.index) { cur = map.value(i); found = true; break; }
                }
            } else if (st.kind == 'A') {
                if (cur.kind() != K::Array) return tv;
                auto arr = lir_view::WVArrayView{cur};
                if ((uint64_t)st.index >= arr.size()) return tv;
                cur = arr.elem((uint64_t)st.index);
                found = true;
            }
            if (!found) return tv;
        }
        if (cur.kind() == lir_schema::writ_val::Code::Type) {
            std::string tname(lir_view::WVTypeView{cur}.name());
            if (TypeRef r = mono_typeref_by_name_(tname)) return r;
            return tv;
        }
        return tv;
    }
    default:
        return tv;
    }
}

bool Mono::inst_is_dst_(TypeRef inner, int depth) {
    if (!inner || depth > 16) return false;
    if (inner.kind() != LogosType::Kind::Struct && inner.kind() != LogosType::Kind::ZonedStruct) return false;
    auto sit = find_struct_template_bare_first(inner.pkg_name(), std::string(inner.struct_name()));
    if (!sit.valid() || sit.is_dst() || sit.fields().empty() || sit.type_params_empty()) return false;
    TypeRef lastf = sit.fields().back().type(out_.type_pool.impl());
    if (!lastf) return false;
    auto tps = sit.type_params();
    auto args = inner.type_args();
    if (lastf.kind() == LogosType::Kind::TypeVar) {
        for (size_t i = 0; i < tps.size() && i < args.size(); ++i) {
            if (tps[i].name() != lastf.type_var_name()) continue;
            // Only the unsized pointee is a tail: a TraitObject arg (`&dyn Tr`, `Box<dyn Tr>`) or a
            // `&[T]` Slice is a SIZED fat value held inline (ADR 0047 D11).
            const auto ak = args[i].kind();
            return ak == LogosType::Kind::UnsizedDyn || ak == LogosType::Kind::UnsizedSlice ||
                   inst_is_dst_(args[i], depth + 1);
        }
        return false;
    }
    // ADR 0052 R3b: a struct tail over the params (`O<T> { .., s: S<T> }`).
    if (lastf.kind() != LogosType::Kind::Struct && lastf.kind() != LogosType::Kind::ZonedStruct) return false;
    SubstMap m;
    for (size_t i = 0; i < tps.size() && i < args.size(); ++i) m[std::string(tps[i].name())] = args[i];
    return inst_is_dst_(subst_type(lastf, m), depth + 1);
}

} // namespace logos::compiler
