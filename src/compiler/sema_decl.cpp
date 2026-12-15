// Logos project — https://github.com/victor-smirnov/logos

#include "sema_impl.hpp"
#include "sema_persist.hpp"


#include <logos/writ/external_ref.hpp>   // global_arena_pool, lookup_export, ExternalRef

#include <cstdio>
#include <format>
#include <functional>
#include <unordered_set>

namespace logos::compiler {

namespace la = ast;
using writ::TinyMapView;
using writ::ArrayView;
using writ::StringView;
using writ::AnyVal;
using writ::MemHolder;

// Declaration lowering methods

// `let mut __pat_own = synth; let PAT = __pat_own;` — the pattern binds from a
// MUTABLE local, because a parameter is its pattern's place: `ref mut x` in
// `fn f(P { ref mut x, .. }: P)` borrows it mutably, with no `mut` written.
lir_view::StmtRef SemaChecker::bind_param_pattern(TinyMapView pat, const std::string& synth,
                                                  TypeRef ty, const char* site) {
    std::string own = std::format("__pat_own_{}", tmp_var_count_++);
    define(own, ty, /*is_mut=*/true);
    lir::SLet sl;
    sl.name = own; sl.type = ty; sl.is_mut = true;
    sl.value = builder().var_ref(synth, ty);
    if (is_move_type(ty)) mark_moved(synth);
    std::vector<lir_view::StmtRef> blk;
    blk.push_back(make_stmt_emit(node_line_, std::move(sl)));
    let_pat_site_ = site;
    blk.push_back(lower_let_pat_rhs(pat, builder().var_ref(own, ty), ty));
    let_pat_site_ = nullptr;
    lir::SBlock sb;
    sb.transparent = true;
    sb.body = lir_mirror_block(*cur_prog_, blk);
    return make_stmt_emit(node_line_, std::move(sb));
}

// A parameter's destructuring pattern as a `let` pattern node (the grammar's
// single-alternative PAT_OR wrapper removed).
TinyMapView SemaChecker::param_pattern_node(TinyMapView pnode) {
    if (code_of(pnode) == la::PAT_OR && pnode.has_key(la::ITEMS) &&
        arr_of(pnode.get(la::ITEMS.code)).size() == 1)
        pnode = map_of(arr_of(pnode.get(la::ITEMS.code)).get(0));
    return pnode;
}


const std::vector<SemaChecker::WfPred>& SemaChecker::datatype_wf_preds(TypeRef t) {
    static const std::vector<WfPred> none;
    using K = LogosType::Kind;
    if (!t) return none;
    const std::vector<std::string>* lps = nullptr;
    const std::vector<TypeParam>*   tps = nullptr;
    std::vector<TypeRef> members;
    std::string key;
    if (t.kind() == K::Enum) {
        auto* ei = get_enum_si(t);
        if (!ei) return none;
        key = "enum " + ei->package + "::" + std::string(t.enum_name());
        lps = &ei->lifetime_params; tps = &ei->type_params;
        for (auto& v : ei->variants) for (auto pt : v.payload_types) members.push_back(pt);
    } else if (t.kind() == K::Struct || t.kind() == K::ZonedStruct) {
        auto* si = get_struct_si(t);
        if (!si) si = get_datatype_si(t);
        if (!si) return none;
        key = "struct " + si->package + "::" + std::string(t.struct_name());
        lps = &si->lifetime_params; tps = &si->type_params;
        for (auto& f : si->fields) members.push_back(f.type);
    } else return none;
    auto it = wf_preds_.find(key);
    if (it != wf_preds_.end()) return it->second;
    if (!wf_preds_inflight_.insert(key).second) return none;
    std::vector<WfPred> out;
    auto lt_index = [&](std::string_view r) -> int {
        if (outlives_is_static(r)) return -1;
        for (size_t i = 0; i < lps->size(); ++i)
            if (outlives_norm((*lps)[i]) == outlives_norm(r)) return static_cast<int>(i);
        return -2;
    };
    auto tv_index = [&](std::string_view n) -> int {
        for (size_t i = 0; i < tps->size(); ++i) if ((*tps)[i].name == n) return static_cast<int>(i);
        return -2;
    };
    auto add = [&](int subj, int reg, bool tv) {
        if (subj == -2 || reg == -2 || (!tv && subj == reg) || (!tv && subj == -1)) return;
        for (auto& p : out) if (p.subject == subj && p.region == reg && p.is_tv == tv) return;
        out.push_back({subj, reg, tv});
    };
    std::function<void(TypeRef, const std::string&)> walk = [&](TypeRef x, const std::string& under) {
        if (!x) return;
        auto k = x.kind();
        if (k == K::TypeVar) {
            if (!under.empty()) add(tv_index(x.type_var_name()), lt_index(under), true);
            return;
        }
        if (k == K::Ref || k == K::MutRef) {
            std::string my(x.lifetime());
            if (wf_lt_usable(my) && !under.empty()) add(lt_index(my), lt_index(under), false);
            walk(x.pointee(), wf_lt_usable(my) ? my : under);
            return;
        }
        if (!x.closure_params().empty() || x.closure_ret()) return;
        if (k == K::Struct || k == K::ZonedStruct || k == K::Enum) {
            for (auto& l : x.lifetime_args())
                if (wf_lt_usable(l) && !under.empty()) add(lt_index(l), lt_index(under), false);
            expand_wf_preds(x, [&](TypeRef ty, const std::string& r) { walk(ty, r); },
                            [&](const std::string& l, const std::string& r) {
                                add(lt_index(l), lt_index(r), false); });
            for (auto a : x.type_args()) walk(a, under);
            return;
        }
        std::string sl(x.lifetime());
        if (wf_lt_usable(sl) && !under.empty()) add(lt_index(sl), lt_index(under), false);
        const std::string next = wf_lt_usable(sl) ? sl : under;
        if (x.pointee()) walk(x.pointee(), next);
        if (x.elem())    walk(x.elem(), next);
        for (auto a : x.type_args())   walk(a, next);
        for (auto e : x.tuple_elems()) walk(e, next);
    };
    for (auto m : members) walk(m, "");
    wf_preds_inflight_.erase(key);
    return wf_preds_[key] = std::move(out);
}

void SemaChecker::expand_wf_preds(TypeRef x,
                                  const std::function<void(TypeRef, const std::string&)>& on_tv,
                                  const std::function<void(const std::string&, const std::string&)>& on_lt,
                                  bool minted_ok) {
    // `minted_ok`: the caller's scope binds the minted regions (the implied-bound
    // deposit reads the minted signature), so `W<'%1, T>` implies `T: '%1`.
    auto usable = [&](const std::string& r) { return wf_lt_usable(r) || (minted_ok && lt_is_minted(r)); };
    const auto& preds = datatype_wf_preds(x);
    if (preds.empty()) return;
    auto lts = x.lifetime_args();
    auto tas = x.type_args();
    auto reg = [&](int i) -> std::string {
        if (i < 0) return "'static";
        return static_cast<size_t>(i) < lts.size() ? std::string(lts[i]) : std::string();
    };
    for (auto& p : preds) {
        std::string r = reg(p.region);
        if (!usable(r)) continue;
        if (p.is_tv) {
            if (static_cast<size_t>(p.subject) < tas.size() && tas[p.subject]) on_tv(tas[p.subject], r);
        } else {
            std::string l = reg(p.subject);
            if (usable(l) && outlives_norm(l) != outlives_norm(r)) on_lt(l, r);
        }
    }
}

void SemaChecker::check_written_type_wf(TypeRef t, const std::string& ctx,
                                        const std::vector<std::pair<std::string, std::string>>& graph,
                                        bool decl_site) {
    if (!t) return;
    auto adj = outlives_adj(graph);
    std::function<void(TypeRef, const std::string&)> walk = [&](TypeRef x, const std::string& under) {
        if (!x) return;
        using K = LogosType::Kind;
        auto k = x.kind();
        auto need_region = [&](std::string_view r) {
            if (under.empty() || !wf_lt_usable(r)) return;
            if (decl_site && !outlives_is_static(under)) return;
            std::string R = outlives_norm(r), U = outlives_norm(under);
            if (R == U) return;
            if (!outlives(R, U, adj, /*permissive_empty=*/false))
                error(std::format("{}: type `{}` is not well-formed — the reference under `{}` "
                                  "requires `{}: {}` and no such bound is declared (reference "
                                  "has a longer lifetime than the data it references)",
                                  ctx, type_display(t, true), U, R, U));
        };
        if (k == K::Ref || k == K::MutRef) {
            std::string my(x.lifetime());
            need_region(my);
            walk(x.pointee(), wf_lt_usable(my) ? my : under);
            return;
        }
        if (k == K::TypeVar) {
            if (under.empty()) return;
            if (decl_site && !outlives_is_static(under)) return;
            std::string tv(x.type_var_name());
            auto it = current_type_lt_outlives_.find(tv);
            bool ok = false;
            if (it != current_type_lt_outlives_.end())
                for (auto& b : it->second)
                    if (wf_lt_usable(b) && outlives(outlives_norm(b), outlives_norm(under), adj,
                                                    /*permissive_empty=*/false)) { ok = true; break; }
            // An impl header's implied bound (set while its trait defaults are
            // synthesised): `impl<'a, T> Tr<&'a T> for …` proves `T: 'a`.
            if (!ok)
                if (auto jt = implied_type_lt_outlives_.find(tv); jt != implied_type_lt_outlives_.end())
                    for (auto& b : jt->second)
                        if (wf_lt_usable(b) && outlives(outlives_norm(b), outlives_norm(under), adj,
                                                        /*permissive_empty=*/false)) { ok = true; break; }
            if (!ok)
                error(std::format("{}: the parameter type `{}` may not live long enough — "
                                  "`{}` requires `{}: {}`",
                                  ctx, tv, type_display(t, true), tv, outlives_norm(under)));
            return;
        }
        if (!x.closure_params().empty() || x.closure_ret()) return;
        if (k == K::Struct || k == K::ZonedStruct || k == K::Enum) {
            for (auto& lt : x.lifetime_args()) need_region(lt);
            for (auto a : x.type_args()) walk(a, under);
            return;
        }
        std::string sl(x.lifetime());
        if (wf_lt_usable(sl)) need_region(sl);
        const std::string next = wf_lt_usable(sl) ? sl : under;
        if (x.pointee()) walk(x.pointee(), next);
        if (x.elem())    walk(x.elem(), next);
        for (auto a : x.type_args())   walk(a, next);
        for (auto e : x.tuple_elems()) walk(e, next);
    };
    walk(t, "");
}

void SemaChecker::compute_fn_lifetime_outlives(
        TinyMapView node,
        std::string_view fn_name,
        const std::vector<std::string>& lifetime_params,
        const std::vector<lir::LParam>& params,
        TypeRef ret_type,
        std::vector<TypeParam>& type_params,
        std::vector<std::pair<std::string, std::string>>& lifetime_outlives) {
    std::unordered_set<std::string> fn_lts(lifetime_params.begin(),
                                           lifetime_params.end());
    // PROBE ltmintimpl — THE IMPLIED BOUND `&'x S<'a>` ⇒ `'a: 'x` IS EMITTED
    // ONLY FOR A FN-DECLARED `'a`, and an `impl<'a> H<'a>` method's `'a` is
    // IMPL-declared. The struct arm of walk_implied below is already right; its
    // guard is what drops the pair. Measured: with the region minted, five of
    // `ltmintfree`'s twelve legal refusals are this missing edge
    // (regions-impl-elided-lt, self-lt-impl-method, self-method-chain,
    // region_2, regions-mock-codegen).
    if (logos::probe::on("ltmintimpl") || logos::probe::arm_inst())
        for (auto& il_ : current_impl_lifetime_params_) fn_lts.insert(il_);
    auto fn_lifetime_known = [&](std::string_view lt) {
        if (lt.empty()) return false;
        if (lt == "'static" || lt == "static") return true;
        if (lt_is_minted(lt)) return true;   // a minted slot IS fn-scope
        return fn_lts.count(std::string(lt)) > 0;
    };
    auto walk_implied = [&](TypeRef t, std::string outer,
                            std::vector<std::pair<std::string, std::string>>& out,
                            auto& recur) -> void {
        if (!t) return;
        auto kind = t.kind();
        if (kind == LogosType::Kind::Ref || kind == LogosType::Kind::MutRef) {
            std::string my_lt(t.lifetime());
            // Only emit pairs whose lifetimes are declared on the fn —
            // generic / template-internal lifetimes (from a generic
            // struct's definition) aren't fn-scope, and surfacing them
            // here would trigger spurious "undeclared lifetime" errors.
            if (!outer.empty() && !my_lt.empty() && my_lt != outer &&
                fn_lifetime_known(my_lt) && fn_lifetime_known(outer))
                out.emplace_back(my_lt, outer);
            std::string next_outer = my_lt.empty() ? outer : my_lt;
            recur(t.pointee(), next_outer, out, recur);
            return;
        }
        if (kind == LogosType::Kind::Struct || kind == LogosType::Kind::ZonedStruct ||
            kind == LogosType::Kind::Enum) {
            for (auto& lt : t.lifetime_args()) {
                std::string s(lt);
                if (!outer.empty() && !s.empty() && s != outer &&
                    fn_lifetime_known(s) && fn_lifetime_known(outer))
                    out.emplace_back(s, outer);
            }
            expand_wf_preds(t, [&](TypeRef ty, const std::string& r) { recur(ty, r, out, recur); },
                            [&](const std::string& l, const std::string& r) {
                                if (fn_lifetime_known(l) && fn_lifetime_known(r)) out.emplace_back(l, r); });
            for (auto a : t.type_args()) recur(a, outer, out, recur);
            return;
        }
        if (kind == LogosType::Kind::Tuple) {
            for (auto e : t.tuple_elems()) recur(e, outer, out, recur);
            return;
        }
        if (kind == LogosType::Kind::UnsizedSlice || kind == LogosType::Kind::Array) {
            recur(t.elem(), outer, out, recur);
            return;
        }
        if (kind == LogosType::Kind::Ptr) {
            recur(t.pointee(), outer, out, recur);
            return;
        }
        // `&'a (dyn Tr + 'b)` is well-formed only where 'b: 'a (the pointee's bound outlives the borrow).
        if (kind == LogosType::Kind::UnsizedDyn) {
            std::string b(t.lifetime());
            if (!outer.empty() && !b.empty() && b != outer && fn_lifetime_known(b) && fn_lifetime_known(outer))
                out.emplace_back(b, outer);
            return;
        }
    };
    lifetime_outlives = read_lifetime_outlives(node);
    for (auto& p : params) walk_implied(p.type, "", lifetime_outlives, walk_implied);
    walk_implied(ret_type, "", lifetime_outlives, walk_implied);
    impl_scope_outlives_ = current_impl_lifetime_outlives_;
    for (auto st : current_impl_self_types_) walk_implied(st, "", impl_scope_outlives_, walk_implied);
    auto where_outlives = read_lifetime_outlives_from(node, la::WHERE.code);
    for (auto& p : where_outlives) lifetime_outlives.push_back(std::move(p));
    // Merge type-outlives bounds from where clause.
    if (node.has_key(la::WHERE)) {
        AnyVal wav = node.get(la::WHERE.code);
        if (!wav.is_null()) {
            auto wmap = map_of(wav);
            if (wmap.has_key(la::ITEMS)) {
                auto witems = arr_of(wmap.get(la::ITEMS.code));
                for (uint64_t i = 0; i < witems.size(); ++i) {
                    auto witem = map_of(witems.get(i));
                    if (code_of(witem) != la::TYPE_PARAM) continue;
                    if (!witem.has_key(la::ITEMS)) continue;
                    std::string tname(str_of(witem.get(la::NAME.code)));
                    auto inner = arr_of(witem.get(la::ITEMS.code));
                    // `Self: 'a` is the bound on what Self is made of (rustc's outlives
                    // components): `T: 'a` for each parameter in it, `'x: 'a` for each region.
                    std::vector<std::string> subjects{tname};
                    std::vector<std::string> regions;
                    if (tname == kSelfTypeParamName)
                        if (auto sit = current_type_params_.find(kSelfTypeParamName);
                            sit != current_type_params_.end() && sit->second)
                            collect_outlives_components_(sit->second, subjects, regions);
                    for (uint64_t j = 0; j < inner.size(); ++j) {
                        auto inode = map_of(inner.get(j));
                        if (code_of(inode) != la::LIFETIME_PARAM) continue;
                        std::string lt(str_of(inode.get(la::NAME.code)));
                        for (auto& r : regions)
                            if (r != lt) lifetime_outlives.emplace_back(r, lt);
                        for (auto& tp : type_params)
                            if (std::find(subjects.begin(), subjects.end(), tp.name) != subjects.end() &&
                                std::find(tp.lifetime_outlives.begin(), tp.lifetime_outlives.end(), lt) ==
                                    tp.lifetime_outlives.end())
                                tp.lifetime_outlives.push_back(lt);
                    }
                }
            }
        }
    }
    // A trait impl's method keeps the trait method's `Self: 'a` / `P: 'a` (P a trait parameter) though
    // it omits them: rustc reads the trait's predicates at the call. The trait's `'a` is the method's by position.
    if (auto* tit = current_impl_trait_name_.empty() || !node.has_key(la::NAME) ? nullptr
                    : find_trait_iter_scoped(current_impl_trait_name_))
        for (auto& tm : tit->methods) {
            if (tm.name != str_of(node.get(la::NAME.code))) continue;
            for (auto& [x, tl] : tm.tparam_outlives) {
                auto li = std::find(tm.lifetime_params.begin(), tm.lifetime_params.end(), tl);
                size_t k = size_t(li - tm.lifetime_params.begin());
                std::string lt = outlives_is_static(tl) ? tl : k < lifetime_params.size() ? lifetime_params[k] : "";
                TypeRef xt;
                if (x == kSelfTypeParamName && current_impl_self_types_.size() > current_impl_trait_args_.size())
                    xt = current_impl_self_types_.front();   // the header's `W<A>`, not the bare Self
                for (size_t i = 0; i < tit->type_params.size() && i < current_impl_trait_args_.size(); ++i)
                    if (tit->type_params[i].name == x) xt = current_impl_trait_args_[i];
                if (!xt || lt.empty()) continue;
                std::vector<std::string> tvars, regions;
                collect_outlives_components_(xt, tvars, regions);
                for (auto& r : regions)
                    if (r != lt) lifetime_outlives.emplace_back(r, lt);
                for (auto& tp : type_params)
                    if (std::find(tvars.begin(), tvars.end(), tp.name) != tvars.end() &&
                        std::find(tp.lifetime_outlives.begin(), tp.lifetime_outlives.end(), lt) ==
                            tp.lifetime_outlives.end())
                        tp.lifetime_outlives.push_back(lt);
            }
        }
    // Validate declared names.
    std::unordered_set<std::string> declared(lifetime_params.begin(),
                                             lifetime_params.end());
    // ── SCOPE OF A LIFETIME NAME ────────────────────────────────────────
    // `declared` is the FN's own `<'a>`. That is not the whole scope: a method
    // written inside `impl<'a> H<'a> { ... }` may name `'a` in its signature,
    // its outlives clauses and its type-param bounds, and `'_` is a
    // placeholder that is always in scope. Both are added below.
    //
    // ⚠ THIS IS THE EXEMPTION, AND IT WAS THE WHOLE VERDICT. Measured
    // 2026-08-28 with three probes in ONE build over the 379-row acceptance
    // ledger and the 807-program legal corpus:
    //   ltundecl       (fn scope only)          CEILING 17  COST 65  ⛔
    //   ltundecl_hrtb  (+ for<'x> binders)      CEILING 17  COST 65  ⛔
    //   ltundecl_wide  (+ impl scope, '_, hrtb) CEILING  4  COST  0  ✓
    // The narrow spelling scores a bigger ceiling only because it buys rows
    // with an ILLEGAL refusal: the 13 rows that leave between 17 and 4 were
    // being closed by the same over-refusal that cost 65 legal programs. The
    // 4 that remain are bought by the RULE.
    //
    // ⚠ AND THE `for<'x>` HALF IS DELIBERATELY NOT HERE. `ltundecl_hrtb` was
    // identical to the control DOWN TO THE FIRE COUNT — exempting binder
    // lifetimes never changed one decision on 379 + 807 programs — so it buys
    // nothing, and in the abuse direction it is a hole: it would let a binder
    // name escape its binder into a parameter type,
    //     fn f<T>(t: &T, x: &'x i32) -> i32 where T: for<'x> Tr<'x>
    // which this file refuses with the binder set left out. (That program is
    // admitted TODAY as well; leaving the exemption out is what closes it.)
    // The 2026-08-27 census that motivated the binder set — "27 of the 65
    // costs are HRTB binder lifetimes never entering known()" — is REFUTED:
    // read, all 27 hrtb-* fixtures carry `impl<'a> Tr<&'a T> for S` and the
    // offending name is an IMPL-scope lifetime in a (usually default) method
    // signature. The census grouped by fixture NAMES; the names were not the
    // mechanism.
    //
    // The widening also removes a FALSE REFUSAL that no probe was needed to
    // see. Before this change,
    //   impl<'a> H<'a> { fn stash<'b>(self:&mut H<'a>, o:&'b i32) where 'b:'a }
    // was refused as "use of undeclared lifetime name ''a' in outlives
    // clause". Its unsound mirror (`where 'a: 'b`, storing a short reference
    // into a long field) is still refused — now by the region rule, at the
    // call, as E0597, which is the upstream reason.
    for (auto& il : current_impl_lifetime_params_) declared.insert(il);
    auto known = [&](std::string_view lt) {
        if (lt.empty()) return true;
        if (lt == "'static" || lt == "static") return true;
        if (lt == "'_" || lt == "_") return true;
        // A MINTED region was never WRITTEN, so the undeclared-lifetime rule
        // (which reports what the user spelled) must not see it.
        if (lt_is_minted(lt)) return true;
        // Nor an impl header's anonymous binder (`'__anonN`, a `'_` or an elided
        // header reference): the header declares it, and nobody spelled it.
        if (lt_is_impl_anon(lt)) return true;
        return declared.count(std::string(lt)) > 0;
    };
    for (auto& [lng, sht] : lifetime_outlives) {
        if (!known(lng))
            error(std::format("fn '{}': use of undeclared lifetime name '{}' in outlives clause",
                              fn_name, lng));
        if (!known(sht))
            error(std::format("fn '{}': use of undeclared lifetime name '{}' in outlives clause",
                              fn_name, sht));
    }
    for (auto& tp : type_params) {
        for (auto& lt : tp.lifetime_outlives) {
            if (!known(lt))
                error(std::format("fn '{}': use of undeclared lifetime name '{}' in `{}: {}` bound",
                                  fn_name, lt, tp.name, lt));
        }
    }
    // ── THE SITE SET: PARAMETER AND RETURN TYPES ────────────────────────
    // The two loops above check the outlives clauses and the type-param
    // bounds ONLY. The lifetimes written in PARAMETER and RETURN types were
    // walked by walk_implied above — which even calls fn_lifetime_known — but
    // only to decide whether to emit an outlives pair, never to report; its
    // comment named that permissive exit as deliberate and unmeasured. So
    //     struct H<'a> { r: &'a i32 }
    //     fn peek(h: &H<'z>) -> &i32 { return h.r; }
    // compiled with `'z` declared nowhere, and `fn pick<'a>(x:&'a i64) -> &'z
    // i64` was refused only by a downstream VARIANCE mismatch, naming `'z` as
    // if it were a real lifetime. This walk reports them where they are
    // written. It reaches nested positions — struct/enum lifetime args, tuple
    // elements, slice and array elements, pointer and reference pointees —
    // because that is where the imported ports put them.
    //
    // ⚠ NOT THE WHOLE SITE SET. `compute_fn_lifetime_outlives` is one of the
    // four sites R17 names; struct FIELDS gained this same walk on 2026-08-30
    // (see lower_struct_def, 3 rows), while enum PAYLOADS and `static`
    // declarations are still checked by nobody, and a TRAIT DECLARATION's
    // method signature does not reach this function at all —
    //     trait Bad { fn f(self: &Self, o: &'z i32) -> &'z i32; }
    // is admitted with `'z` declared nowhere, before and after this change.
    // Widening the SITE SET is the next round; the RULE and its exemption are
    // now measured rather than assumed.
    {
        std::vector<std::string> seen;
        auto walk_lts = [&](TypeRef t, auto& rec) -> void {
            if (!t) return;
            auto k = t.kind();
            if (k == LogosType::Kind::Ref || k == LogosType::Kind::MutRef) {
                if (!t.lifetime().empty()) seen.emplace_back(t.lifetime());
                rec(t.pointee(), rec); return;
            }
            if (k == LogosType::Kind::Struct || k == LogosType::Kind::ZonedStruct ||
                k == LogosType::Kind::Enum) {
                for (auto& lt : t.lifetime_args()) seen.emplace_back(lt);
                for (auto a : t.type_args()) rec(a, rec); return;
            }
            if (k == LogosType::Kind::Tuple) {
                for (auto e2 : t.tuple_elems()) rec(e2, rec); return;
            }
            if (k == LogosType::Kind::UnsizedSlice || k == LogosType::Kind::Array) {
                rec(t.elem(), rec); return;
            }
            if (k == LogosType::Kind::Ptr) { rec(t.pointee(), rec); return; }
        };
        for (auto& p : params) walk_lts(p.type, walk_lts);
        walk_lts(ret_type, walk_lts);
        for (auto& lt : seen)
            if (!known(lt))
                error(std::format("fn '{}': use of undeclared lifetime name '{}'",
                                  fn_name, lt));
    }
    // impl-scope pairs join the BODY's graph only; a caller reads SemaFuncInfo::lifetime_outlives.
    lifetime_outlives.insert(lifetime_outlives.end(), impl_scope_outlives_.begin(), impl_scope_outlives_.end());
}

// T2-19 (E0106) for one signature — a free fn, a method, or a trait method
// declaration: `ptypes` are the input types (receiver included), `ret_ast`
// the written return type (null when absent).
void SemaChecker::check_output_elision_(TypeRef ret_type, TinyMapView ret_ast,
                                        const std::vector<TypeRef>& ptypes, bool has_self_ref) {
    {
        // An elided output reference: STRUCTURALLY in the resolved return type
        // (`&T`, `(&T, &U)`, `[&T; N]`, an alias of one), or WRITTEN anywhere in
        // its AST — `Vec<&T>` — where a substituted arg (`FilterIter<Self, &T>`,
        // Item := &T) is the bound's lifetime, not an elision, and is not read.
        std::function<bool(TypeRef)> has_elided_ref = [&](TypeRef t) -> bool {
            if (!t) return false;
            auto k = TypeRef(t).kind();
            if ((k == LogosType::Kind::Ref || k == LogosType::Kind::MutRef) &&
                TypeRef(t).lifetime().empty())
                return true;
            // A slice / trait object IS a borrow, so an unannotated one in the
            // return type is an elided output region exactly as `&T` is. Reading
            // only `Ref`/`MutRef` here is why `fn f(a: &Writ, s: str) -> str`
            // never reached the ambiguity test below.
            if (TypeRef(t).fat_borrow() && TypeRef(t).lifetime().empty())
                return true;
            // A lifetime-carrying ADT with an elided argument (`-> B` for
            // `struct B<'a>`, or `B<'_>`) is an elided output region too (#465).
            if (k == LogosType::Kind::Struct || k == LogosType::Kind::ZonedStruct ||
                k == LogosType::Kind::Enum) {
                auto la = TypeRef(t).lifetime_args();
                if (la.size() < decl_lt_arity_(t)) return true;
                for (auto& l : la) if (l == "'_" || l == "_") return true;
            }
            if (TypeRef(t).pointee() && has_elided_ref(TypeRef(t).pointee())) return true;
            if (TypeRef(t).elem() && has_elided_ref(TypeRef(t).elem())) return true;
            for (auto e : TypeRef(t).tuple_elems()) if (has_elided_ref(e)) return true;
            return false;
        };
        bool ret_written_elided = !ret_ast.is_null() && ast_elided_ref_(ret_ast);
        if (ret_type && (has_elided_ref(ret_type) || ret_written_elided)) {
            // Fire on the AMBIGUOUS case: 2+ DISTINCT input lifetimes (a named
            // one counts once, each elided slot — `&`, `'_`, an ADT's missing
            // lifetime arg — is fresh) and no `&self`, so elision rule 2/3 can't
            // pick a source.
            if (!has_self_ref && distinct_input_lts_(ptypes) >= 2) {
                error(std::format("missing lifetime specifier (E0106): this function's return "
                      "type contains a borrowed value with an elided lifetime, but "
                      "the signature has more than one input lifetime and no `&self` "
                      "— annotate which input the result borrows from (e.g. `&'a`); "
                      "the return type is `{}`",
                      type_display(ret_type, true)));
            }
            // No input lifetime and no `&self` — nothing for the elided output to
            // borrow from (`&'static` or a named lifetime must be written).
            // A `<metaprog-thunk>` is compiler-synthesized: its result is serialized
            // back into the program as a constant, so its region is 'static.
            if (!has_self_ref && file_ != "<metaprog-thunk>" &&
                distinct_input_lts_(ptypes) == 0) {
                error(std::format("missing lifetime specifier (E0106): this function's return "
                      "type contains a borrowed value, but there is no value for it to be "
                      "borrowed from — consider `&'static` or a named lifetime; the return "
                      "type is `{}`",
                      type_display(ret_type, true)));
            }
        }
    }
}

// ADR 0058 D2: one defining use of an opaque alias. Its arguments are the item's own type parameters, each
// once (E0792); its hidden type satisfies the alias's bounds and, over the alias's parameters, equals every
// other defining item's.
void SemaChecker::tait_record_(TypeRef use, TypeRef hidden) {
    if (!use || !hidden || !tait_fn_ || !cur_prog_) return;
    if (hidden.kind() == LogosType::Kind::Never || hidden.kind() == LogosType::Kind::Error) return;
    const std::string key(use.struct_name());
    const OpaqueDef od = opaque_defs_[key];
    SemaSubst to_alias, to_use;
    std::vector<std::string> seen;
    for (size_t i = 0; i < use.type_args().size(); ++i) {
        TypeRef a = use.type_args()[i];
        const bool own = a && a.kind() == LogosType::Kind::TypeVar && !is_opaque_(a) &&
            std::any_of(tait_fn_->type_params.begin(), tait_fn_->type_params.end(),
                        [&](const TypeParam& tp) { return tp.name == a.type_var_name(); });
        const std::string n = own ? std::string(a.type_var_name()) : std::string();
        if (!own || std::find(seen.begin(), seen.end(), n) != seen.end()) {
            if (!own) error(std::format("expected generic type parameter, found `{}` (E0792)", type_display(a)));
            else error(std::format("non-defining opaque type use in defining scope: type `{}` used multiple times", n));
            tait_rec_.emplace(key, hidden);   // no "does not constrain" / "unconstrained" after it
            cur_prog_->opaque_hidden.emplace(key, std::make_pair(od.params, hidden));
            return;
        }
        seen.push_back(n);
        if (i < od.params.size()) { to_alias[n] = make_typevar(od.params[i]); to_use[od.params[i]] = a; }
    }
    if (opaque_cycle_(hidden, key)) {
        error(std::format("cannot resolve opaque type (E0720): the hidden type `{}` of `{}` contains it",
                          type_display(hidden), tait_defs_[key].alias));
        tait_rec_.emplace(key, hidden);
        cur_prog_->opaque_hidden.emplace(key, std::make_pair(od.params, hidden));
        return;
    }
    TypeParam tp;
    tp.name = "impl " + od.shown;
    for (auto& b : od.bounds) tp.bounds.push_back(subst_bound_(b, to_use));
    check_type_bounds(tait_fn_->symbol_name, {tp}, {hidden});
    if (auto [it, fresh] = tait_rec_.emplace(key, hidden); !fresh && !types_equal(it->second, hidden)) {
        error(std::format("mismatched types (E0308): expected opaque type `{}`, found `{}` (its hidden type is `{}`)",
                          tait_defs_[key].alias, type_display(hidden), type_display(it->second)));
        return;
    }
    TypeRef h = subst_type_sema(hidden, to_alias);
    const std::string me = sema_key(tait_fn_->package, tait_fn_->signature_key);
    auto oh = cur_prog_->opaque_hidden.find(key);
    auto df = tait_definer_.find(key);
    if (oh != cur_prog_->opaque_hidden.end() && df != tait_definer_.end() && df->second != me &&
        !types_equal(oh->second.second, h)) {
        error(std::format("concrete type differs from previous defining opaque type use: expected `{}`, got `{}`",
                          type_display(oh->second.second), type_display(h)));
        return;
    }
    cur_prog_->opaque_hidden[key] = {od.params, h};
    tait_definer_[key] = me;
}

DeclBuilder SemaChecker::lower_fn(TinyMapView node, std::string_view struct_ctx,
                                  std::vector<TypeParam>* out_type_params,
                                  std::string_view name_override) {
    namespace dk = lir_schema::decl_keys;
    // C-INF: literals minted as integer variables only inside a body that
    // infer_close_fn_ closes.
    ++fn_body_depth_;
    struct FnDepth_ { int& d; ~FnDepth_() { --d; } } fn_depth_guard_{fn_body_depth_};
    struct ObjLt_ { bool& f; bool s; ~ObjLt_() { f = s; } } objlt_guard_{body_objlt_infer_, std::exchange(body_objlt_infer_, false)};
    auto raw_name = name_override.empty() ? str_of(node.get(la::NAME.code)) : name_override;
    // Sprint 6.3 — B-fn-08: reserve `_` for ignored-binding semantics.
    // Allowing `fn _()` would let `_(...)` be a valid call expression and
    // collide with future ignored-binding patterns.
    if (raw_name == "_") {
        error("'_' is reserved for ignored bindings; pick a different fn name");
    }
    std::string mangled = struct_ctx.empty()
        ? std::string(raw_name)
        : std::string(struct_ctx) + "__" + std::string(raw_name);

    // Trait-aware method mangling: if this method's name collided with another
    // trait's same-named method on this type, collect_fn re-keyed it under the
    // trait-qualified base `<target>__<trait>__<method>`. Switch `mangled` to
    // that base so the fi_ptr lookup and `fn.name` (and thus the emitted LIR
    // function symbol) match the qualified registration. Only fires when the
    // qualified base is actually registered, so non-colliding methods are
    // byte-identical to before.
    if (!current_impl_trait_name_.empty() && !struct_ctx.empty()) {
        // G156-1: include the impl's trait type-args in the qualified base
        // (`X__Trait$u64__m`) so two `impl Trait<A> for X` at distinct A get
        // distinct symbols. Try the args-aware base first, then the bare one.
        std::string targ_sfx = trait_targ_suffix(current_impl_trait_args_);
        std::string qual_args = std::string(struct_ctx) + "__" +
                           current_impl_trait_name_ + targ_sfx + "__" + std::string(raw_name);
        std::string qual = std::string(struct_ctx) + "__" +
                           current_impl_trait_name_ + "__" + std::string(raw_name);
        if (!targ_sfx.empty() &&
            (func_overloads_.count(qual_args) || generic_overloads_.count(qual_args)))
            mangled = qual_args;
        else if (func_overloads_.count(qual) || generic_overloads_.count(qual))
            mangled = qual;
    }

    // Blanket impl methods are mangled "$blanket$Trait$Bound$T__method".
    // Render diagnostics under a human-readable name so the synthetic prefix
    // never leaks into user-visible errors.
    auto pretty_ctx = [&]() -> std::string {
        if (mangled.rfind("$blanket$", 0) != 0) return std::format("fn {}", mangled);
        std::string rest = mangled.substr(9);
        auto p1 = rest.find('$');
        auto p2 = (p1 != std::string::npos) ? rest.find('$', p1 + 1) : std::string::npos;
        auto p3 = (p2 != std::string::npos) ? rest.find("__", p2 + 1) : std::string::npos;
        if (p1 == std::string::npos || p2 == std::string::npos || p3 == std::string::npos)
            return std::format("fn {}", mangled);
        std::string trait_n = rest.substr(0, p1);
        std::string bound   = rest.substr(p1 + 1, p2 - p1 - 1);
        std::string tvar    = rest.substr(p2 + 1, p3 - p2 - 1);
        std::string method  = rest.substr(p3 + 2);
        if (bound.empty())
            return std::format("fn <impl<{}> {}>::{}", tvar, trait_n, method);
        return std::format("fn <impl<{}: {}> {}>::{}", tvar, bound, trait_n, method);
    };
    ctx_       = pretty_ctx();
    node_line_ = get_line(node);
    node_span_ = get_span(node);
    // Track current fn name so make_drop_stmt can avoid emitting a Drop
    // for the `self` param of a Drop fn (would be infinite self-recursion).
    struct CurFnGuard {
        std::string& slot; std::string prev;
        CurFnGuard(std::string& s, std::string n) : slot(s), prev(s) { slot = std::move(n); }
        ~CurFnGuard() { slot = std::move(prev); }
    };
    CurFnGuard _cfn_guard(current_fn_mangled_, mangled);
    // The body's block-local fn items are in scope in the whole body.
    const bool body_items = node.has_key(la::BODY) && has_block_items_(node.get(la::BODY.code));
    {
        StrMap<std::string> items;
        if (body_items) nested_fn_items_of_(node.get(la::BODY.code), mangled, items);
        local_fn_items_.push_back(std::move(items));
    }
    struct LocalItemsPop { std::vector<StrMap<std::string>>& v; ~LocalItemsPop() { v.pop_back(); } } _lip{local_fn_items_};
    // …and its block-local types, named through the scoped item alias.
    {
        StrMap<std::string> types;
        if (body_items) local_types_of_(node.get(la::BODY.code), mangled, types);
        local_type_scopes_.push_back(std::move(types));
    }
    LocalItemsPop _ltp{local_type_scopes_};
    LocalTypeScope _lts(*this);
    local_item_outer_.push_back(mangled);
    struct OuterPop { std::vector<std::string>& v; ~OuterPop() { v.pop_back(); } } _lop{local_item_outer_};

    // Some trait-default bodies and impl methods refer to `Self` in their
    // parameter types.  Keep a concrete Self binding alive for the duration
    // of lowering if the surrounding impl context already determined it.
    // ADR 0030 S9b: a non-generic struct's methods carry its owner base
    // (`Name$M<code>`, impl_method_base_); Self is the struct the NAME denotes.
    std::string self_ctx_buf;
    if (auto m = struct_ctx.find("$M"); m != std::string_view::npos && struct_ctx.find("$G") == std::string_view::npos) {
        self_ctx_buf = std::string(struct_ctx.substr(0, m));
    }
    const std::string_view self_ctx = self_ctx_buf.empty() ? struct_ctx : std::string_view(self_ctx_buf);
    if (!struct_ctx.empty()) {
        // G153-4 / G141-2: only KEEP an existing Self if it names the SAME type
        // as this method's impl (the impl-block may have set `Self = Foo<T>`
        // with type-args — don't clobber that with a bare `Foo`). A Self left
        // over from a DIFFERENT impl (e.g. a prior `impl Vec`) is STALE and
        // mis-resolved `Self::method()` in this body to the wrong type — so
        // overwrite it. (The `!count` guard alone leaked the stale binding.)
        bool need_set = true;
        if (auto sit = current_type_params_.find("Self");
            sit != current_type_params_.end() && sit->second) {
            auto cur = TypeRef(sit->second);
            std::string cur_name;
            if (cur.kind() == LogosType::Kind::Struct ||
                cur.kind() == LogosType::Kind::ZonedStruct)
                cur_name = std::string(cur.struct_name());
            else if (cur.kind() == LogosType::Kind::Enum)
                cur_name = std::string(cur.enum_name());
            // Strip pkg prefix + generic `$G…` suffix for the bare-name compare.
            if (auto d = cur_name.rfind('.'); d != std::string::npos)
                cur_name = cur_name.substr(d + 1);
            if (auto g = cur_name.find("$G"); g != std::string::npos)
                cur_name = cur_name.substr(0, g);
            if (cur_name == self_ctx) need_set = false;
        }
        if (need_set) {
            // Prefer datatype Self when a name exists in both tables.
            auto [dpkg, dsi] = find_datatype_by_name(self_ctx);
            auto [spkg, ssi] = find_struct_by_name(self_ctx);
            if (dsi)
                current_type_params_["Self"] = make_datatype_type(self_ctx, dpkg);
            else if (ssi)
                current_type_params_["Self"] = make_struct_type(self_ctx, spkg);
            else if (auto prim_t = lookup_type_by_name(self_ctx))
                current_type_params_["Self"] = prim_t;
        }
    }

    // Direct-build the Func decl mirror STRAIGHT into the program WritCtr — no
    // heap accumulator. A few working locals hold the values the lowering logic
    // genuinely reads back during construction (name / type_params / ret_type /
    // params / a handful of flags); everything else is emitted directly the
    // moment it becomes final. Field→KEY map matches the former emit_fn_decl.
    DeclBuilder fn(*cur_prog_, lir_schema::decl::Code::Func, /*cap=*/40);
    std::string fn_name = mangled;                 // read pervasively below
    if (cur_from_binary_) fn.flag(dk::FROM_BINARY_MODULE, true);
    if (cur_from_lazy_)   fn.flag(dk::FROM_LAZY_MODULE, true);
    fn.str(dk::DOC, take_pending_doc());
    // Phase #[test] attributes. Consume here so they don't leak into the
    // next fn lowered in the same item-loop iteration.
    if (pending_is_test_)      fn.flag(dk::IS_TEST, true);
    if (pending_should_panic_) fn.flag(dk::SHOULD_PANIC, true);
    if (pending_ignore_)       fn.flag(dk::IGNORED, true);
    fn.str(dk::SHOULD_PANIC_MSG, pending_should_panic_expected_);
    pending_is_test_      = false;
    pending_should_panic_ = false;
    pending_ignore_       = false;
    pending_should_panic_expected_.clear();
    int32_t node_code = code_of(node);
    bool is_extern = (node_code == la::EXTERN_FN);
    if (is_extern) fn.flag(dk::IS_EXTERN, true);

    // Check is_vararg for extern fn with variadic params
    bool is_vararg = false;
    if (is_extern && node.has_key(la::IS_VARARG)) {
        AnyVal av = node.get(la::IS_VARARG.code);
        is_vararg = !av.is_null() && av.is_value() && av.as_value<uint8_t>() != 0;
    }
    if (is_vararg) fn.flag(dk::IS_VARARG, true);

    auto node_tparams = read_type_params(node);
    SemaFuncInfo* fi_ptr = nullptr;
    {
    // The declared parameter types are resolved here for their diagnostics
    // (an `impl Trait` parameter) and for the synthetic type parameters
    // an `impl Trait` parameter desugars to; the function's identity is not
    // derived from them (below).
    std::vector<TypeRef> decl_param_types;
    push_type_params(impl_type_params_);
    push_type_params(node_tparams);
    // g4/K5: desugar `impl Trait` PARAMS into synthetic generic type-params —
    // must mirror collect_fn.
    impl_param_desugar_active_ = true;
    pending_impl_trait_params_.clear();
    if (node.has_key(la::PARAMS)) {
        auto params_av = node.get(la::PARAMS.code);
        if (params_av.is_pointer()) {
                auto params_node = map_of(params_av);
                if (params_node.has_key(la::ITEMS)) {
                    auto arr = arr_of(params_node.get(la::ITEMS.code));
                    for (uint64_t i = 0; i < arr.size(); ++i) {
                        auto p = map_of(arr.get(i));
                        if (code_of(p) != la::PARAM) continue;
                        // A foreign fn's parameter is a name or `_` (rustc E0130).
                        if (is_extern && p.has_key(la::PAT) && p.get(la::PAT.code).is_pointer())
                            error("patterns aren't allowed in foreign function declarations (E0130)");
                        if (p.has_key(la::TYPE)) {
                            TypeRef pt = resolve_type(map_of(p.get(la::TYPE.code)));
                            std::string pname = p.has_key(la::NAME)
                                ? std::string(str_of(p.get(la::NAME.code)))
                                : "_";
                            if (pt && TypeRef(pt).kind() == LogosType::Kind::ImplTrait) {
                                error(std::format(
                                    "parameter '{}': 'impl Trait' is not yet "
                                    "supported at parameter position; use "
                                    "an explicit generic 'fn f<T: {}>(x: T)' "
                                    "or '&dyn {}'",
                                    pname, TypeRef(pt).struct_name(),
                                    TypeRef(pt).struct_name()));
                                pt = error_t();
                            }
                            decl_param_types.push_back(pt);
                        }
                        else {
                            auto self_t = current_type_params_.count("Self")
                                ? current_type_params_.at("Self") : error_t();
                            bool is_mut = p.has_key(la::IS_MUT) &&
                                          !p.get(la::IS_MUT.code).is_null() &&
                                          p.get(la::IS_MUT.code).as_value<uint8_t>() != 0;
                            decl_param_types.push_back(make_ref(is_mut, self_t));
                    }
                }
            }
        }
    }
    impl_param_desugar_active_ = false;
    for (auto& tp : pending_impl_trait_params_) node_tparams.push_back(tp);
    pending_impl_trait_params_.clear();
    pop_type_params(node_tparams);
    pop_type_params(impl_type_params_);

    // ADR 0030 S9 row 1: the declaration's own symbol, given at collection
    // (decl_symbols_). Re-searching the candidates by base name, arity, bound
    // fingerprint or a relaxed `self` picked another declaration's info for
    // two impls of one owner declaring one method name, and lowered two bodies
    // under one symbol.
    static const std::vector<TypeRef> no_args;
    if (auto dit = decl_symbols_.find(decl_key_(node, struct_ctx, current_impl_trait_name_.empty()
                                                                        ? no_args : current_impl_trait_args_));
        dit != decl_symbols_.end())
        fi_ptr = const_cast<SemaFuncInfo*>(find_func_by_symbol(dit->second));
    // A block-local fn item: the HIR rewrote its node (its body desugared), so
    // the declaration's key is the collect-time node's; its registered name is
    // unique (`<outer>$<name>`), and that names it.
    if (!fi_ptr && !name_override.empty())
        if (auto c = pkg_fn_candidates_(cur_package_, name_override); c.size() == 1)
            fi_ptr = const_cast<SemaFuncInfo*>(c[0]);
    }
    if (!fi_ptr) {            // shouldn't happen after collect
        // Door 2: collect and lowering disagree on what a body is.
        error(std::format("internal: lower_fn: `{}` has a body but collect registered no function (ICE)", fn_name));
        fn.str_always(dk::NAME, fn_name);
        return fn;
    }

    fn_name = symbol_of_(*fi_ptr);
    CurFnGuard _csym_guard(cur_fn_symbol_, fn_name);
    std::vector<std::string> fn_tparams;
    for (auto* tps : {&impl_type_params_, &fi_ptr->type_params})
        for (auto& tp : *tps)
            if (!tp.is_variadic && !tp.is_const &&   // a method's list repeats its impl's
                std::find(fn_tparams.begin(), fn_tparams.end(), tp.name) == fn_tparams.end())
                fn_tparams.push_back(tp.name);
    std::swap(cur_fn_tparams_, fn_tparams);
    struct TparamGuard { std::vector<std::string>& slot; std::vector<std::string>& prev;
                         ~TparamGuard() { std::swap(slot, prev); } } _ctp_guard{cur_fn_tparams_, fn_tparams};
    struct RigidGuard { const std::vector<std::string>* prev = rigid_tparams_scope();
                        ~RigidGuard() { rigid_tparams_scope() = prev; } } _rigid_guard;
    rigid_tparams_scope() = &cur_fn_tparams_;
    closure_index_[fn_name] = 0;   // ADR 0053 D3: a body lowered again numbers its literals again
    fn.str(dk::METHOD_BASE, std::string(raw_name));
    fn.str(dk::PKG, fi_ptr->package);
    fn.str(dk::SOURCE_FILE, fi_ptr->source_file);
    fn.str(dk::UNIT_KEY, fi_ptr->unit_key);   // UnitGraph §1.2
    // ADR 0054 D6: a free, inherent or extern fn's signature (a trait's items answer with the trait,
    // a trait impl's with the impl); a method is as visible as its type at most.
    if (current_impl_trait_name_.empty() && (struct_ctx.empty() || fi_ptr->owner_id.nominal)) {
        Visibility v = fi_ptr->vis;
        std::string nm(raw_name), kind = "function";
        if (!struct_ctx.empty()) {
            const DefId o = fi_ptr->owner_id.nominal;
            auto s = structs_.find(o);
            auto d = datatypes_.find(o);
            auto e = enums_.find(o);
            v = narrower_(v, s != structs_.end() ? s->second.vis : d != datatypes_.end() ? d->second.vis
                           : e != enums_.end() ? e->second.vis : Visibility{false, cur_package_});
            nm = fi_ptr->owner_struct.substr(0, fi_ptr->owner_struct.find('$')) + "::" + nm;
            auto ps = node.has_key(la::PARAMS) ? map_of(node.get(la::PARAMS.code)) : TinyMapView{};
            auto p0 = !ps.is_null() && ps.has_key(la::ITEMS) && arr_of(ps.get(la::ITEMS.code)).size()
                          ? map_of(arr_of(ps.get(la::ITEMS.code)).get(0)) : TinyMapView{};
            kind = !p0.is_null() && (!p0.has_key(la::TYPE) || (p0.has_key(la::NAME) && str_of(p0.get(la::NAME.code)) == "self"))
                       ? "method" : "associated function";
        } else if (is_extern) {
            nm = cur_package_.substr(cur_package_.rfind('.') + 1) + "::" + nm;   // rustc's spelling
        }
        for (TypeRef t : fi_ptr->param_types) lint_private_iface_(node, v, kind, nm, t);
        lint_private_iface_(node, v, kind, nm, fi_ptr->ret_type);
        lint_private_bounds_(node, v, kind, nm, fi_ptr->type_params, fi_ptr->impl_tparam_count);
    }
    // Working type_params: read by check_unique_names + compute_fn_lifetime_
    // outlives + pop_type_params below + (impl-method) caller filtering.
    std::vector<TypeParam> type_params = fi_ptr->type_params;
    struct TargetFeatureScope {
        std::vector<std::string>& slot; std::vector<std::string> saved;
        ~TargetFeatureScope() { slot = std::move(saved); }
    } target_feature_scope{cur_target_features_, cur_target_features_};
    cur_target_features_ = fi_ptr->target_features;
    std::vector<std::string> lifetime_params = read_lifetime_params(node);
    for (auto& l_ : lifetime_params)
        for (auto& i_ : (shadow_scope_ ? *shadow_scope_ : current_impl_lifetime_params_))
            if (l_ == i_)
                error(std::format("fn '{}': lifetime name '{}' shadows a lifetime name that is already in scope (E0496)",
                                  mangled, l_));
    // Lifetime-param uniqueness on fn (closes B-gn-02)
    check_unique_names(lifetime_params,
                       [](auto& lt) -> std::string_view { return lt; },
                       "lifetime parameter", "fn " + mangled);
    if (!lifetime_params.empty()) {
        auto a = fn.array(dk::LIFETIME_PARAMS);
        for (auto& s : lifetime_params) a.push_str(s);
    }
    // Every region Self names, a reference's own included (`impl Get for &'_ i64`:
    // that `'_` is the impl's, not an elided one of this function).
    if (auto sit = current_type_params_.find(kSelfTypeParamName);
        sit != current_type_params_.end() && sit->second) {
        std::vector<std::string> lts;
        std::function<void(TypeRef, int)> walk = [&](TypeRef t, int d) {
            if (!t || d > 16) return;
            auto add = [&](std::string_view l) {
                if (!l.empty() && std::find(lts.begin(), lts.end(), l) == lts.end()) lts.emplace_back(l);
            };
            for (auto l : t.lifetime_args()) add(l);
            if (t.kind() == LogosType::Kind::Ref || t.kind() == LogosType::Kind::MutRef) add(t.lifetime());
            for (auto a : t.type_args()) walk(a, d + 1);
            for (auto e : t.tuple_elems()) walk(e, d + 1);
            walk(t.pointee(), d + 1);
            walk(t.elem(), d + 1);
        };
        walk(sit->second, 0);
        if (!lts.empty()) {
            auto a = fn.array(dk::IMPL_LIFETIMES);
            for (auto& l : lts) a.push_str(l);
        }
    }
    // ── MINT AND UNIFY: THE SIGNATURE'S ELIDED REGIONS GET NAMES ────────────
    // PROBE ltmintunify (and the joint ltmintsubst). An elided slot has no
    // name, so `""` means BOTH "elided here" and "the same region as that other
    // elided slot" — and every comparator reads the second. This gives each
    // elided slot a name of its OWN (mint) and then applies Rust's elision
    // rules to say which slots share one (unify): rule 1 — a single input
    // region is the source for every elided output slot; rule 3 — a `&self`
    // receiver's region is. Where neither rule picks a source the output is
    // LEFT ELIDED, which is exactly today's permissive behaviour.
    //
    // ⚠ THE UNIFY HALF IS THE WHOLE DIFFERENCE FROM `ltmintfresh`, which minted
    // and never unified and so refused `fn id(x:&i64)->&i64` — 650 legal
    // programs, PROBES.md 2026-08-31 counter-example C2.
    std::vector<TypeRef> mint_ptypes_;      // parallel to fi_ptr->param_types
    TypeRef mint_ret_ = nullptr;
    minted_lts_.clear();
    minted_lt_origin().clear();
    closure_minted_lts().clear();
    const bool mint_on_ = logos::probe::on("ltmintunify") ||
                          logos::probe::on("ltmintsubst") ||
                          logos::probe::on("ltmintfree") ||
                          logos::probe::on("ltmintimpl") || logos::probe::arm_inst();
    if (mint_on_) {
        logos::probe::census("mint.fn.signature");
        // `self` is known from the AST, not from is_method (which is only "in
        // an impl block" — an associated fn with a `&T` first parameter would
        // otherwise be read as a receiver).
        bool first_is_self_ = false;
        if (node.has_key(la::PARAMS)) {
            auto pav_ = node.get(la::PARAMS.code);
            if (pav_.is_pointer()) {
                auto pn_ = map_of(pav_);
                if (pn_.has_key(la::ITEMS)) {
                    auto arr_ = arr_of(pn_.get(la::ITEMS.code));
                    if (arr_.size() > 0) {
                        auto p0_ = map_of(arr_.get(0));
                        if (code_of(p0_) == la::PARAM && p0_.has_key(la::NAME) &&
                            str_of(p0_.get(la::NAME.code)) == "self")
                            first_is_self_ = true;
                    }
                }
            }
        }
        // The parameter each minted region belongs to, so a refusal can name
        // the two elided slots instead of printing one spelling twice.
        std::vector<std::string> pnames_;
        if (node.has_key(la::PARAMS)) {
            auto pav2_ = node.get(la::PARAMS.code);
            if (pav2_.is_pointer()) {
                auto pn2_ = map_of(pav2_);
                if (pn2_.has_key(la::ITEMS)) {
                    auto arr2_ = arr_of(pn2_.get(la::ITEMS.code));
                    for (size_t ai_ = 0; ai_ < arr2_.size(); ++ai_) {
                        auto pm_ = map_of(arr2_.get(ai_));
                        pnames_.push_back(pm_.has_key(la::NAME)
                                              ? std::string(str_of(pm_.get(la::NAME.code)))
                                              : std::string{});
                    }
                }
            }
        }
        std::vector<std::string> in_regions_;
        std::string self_region_;
        for (size_t pi_ = 0; pi_ < fi_ptr->param_types.size(); ++pi_) {
            std::vector<std::string> regs_;
            TypeRef mt_ = mint_type_lts_(subst_type_sema(fi_ptr->param_types[pi_], {}), regs_);
            mint_ptypes_.push_back(mt_);
            if (pi_ == 0 && first_is_self_ && !regs_.empty()) self_region_ = regs_.front();
            std::string who_ = pi_ < pnames_.size() && !pnames_[pi_].empty()
                                   ? "parameter '" + pnames_[pi_] + "'"
                                   : "parameter " + std::to_string(pi_ + 1);
            for (auto& r_ : regs_) {
                in_regions_.push_back(r_);
                if (lt_is_minted(r_)) minted_lt_origin().emplace(r_, who_);
            }
        }
        TypeRef rt0_ = subst_type_sema(fi_ptr->rpit_written ? fi_ptr->rpit_written : fi_ptr->ret_type, {});
        std::string src_ = !self_region_.empty()
                             ? self_region_
                             : (in_regions_.size() == 1 ? in_regions_.front() : std::string{});
        if (rt0_ && !src_.empty()) {
            std::vector<std::string> rregs_;
            mint_ret_ = mint_type_lts_(rt0_, rregs_, src_);
            logos::probe::census("mint.ret.unified");
        } else if (rt0_) {
            logos::probe::census("mint.ret.no-source");
        }
    }

    // Robust associated type resolution: call subst_type_sema even if subst is empty
    // to simplify concrete AssocType nodes (e.g. i32::Item -> bool).
    struct MentionsOpaqueScope {
        bool& slot; bool saved;
        ~MentionsOpaqueScope() { slot = saved; }
    } mentions_opaque_scope{fn_mentions_opaque_, std::exchange(fn_mentions_opaque_, false)};
    struct OwnOpaqueScope {
        std::string& slot; std::string saved;
        ~OwnOpaqueScope() { slot = std::move(saved); }
    } own_opaque_scope{own_opaque_prefix_, std::exchange(own_opaque_prefix_,
        fi_ptr->rpit_written ? "impl#" + sema_key(fi_ptr->package, fi_ptr->signature_key) + "#" : std::string{})};
    // ADR 0058 D2: the opaque aliases this item defines; its own recursive use is not a defining one.
    struct TaitScope {
        SemaChecker& s; std::vector<std::string> keys; StrMap<TypeRef> rec; const SemaFuncInfo* fn;
        ~TaitScope() { s.tait_active_ = std::move(keys); s.tait_rec_ = std::move(rec); s.tait_fn_ = fn; }
    } tait_scope{*this, std::move(tait_active_), std::move(tait_rec_), std::exchange(tait_fn_, fi_ptr)};
    tait_active_.clear(); tait_rec_.clear();
    if (auto dit = define_opaque_.find(sema_key(fi_ptr->package, fi_ptr->signature_key)); dit != define_opaque_.end()) {
        tait_active_ = dit->second;
        std::vector<TypeRef> uses;
        if (fi_ptr->rpit_written && (tait_written_ret_(fi_ptr->ret_type, tait_active_, uses), !uses.empty()))
            own_opaque_prefix_ = tait_active_[0].substr(0, tait_active_[0].rfind('#') + 1);
    }
    TypeRef ret_type = mint_ret_ ? mint_ret_ : subst_type_sema(fi_ptr->rpit_written ? fi_ptr->rpit_written : fi_ptr->ret_type, {});
    ret_type_      = ret_type;
    ret_shape_ = ret_shape_of_ = nullptr;
    // Working param list: built incrementally (self detection, variadic, tuple/
    // pattern/mut desugar) then emitted to PARAMS at the end.
    std::vector<lir::LParam> params;
    // Bug 5 fix: DataNode enforcement covers both bare Datatype and Array-of-Datatype
    // return/param types.  Extract the innermost non-Array element for the check.
    auto datanode_name = [&](TypeRef t) -> std::string {
        if (!t) return {};
        while (TypeRef(t).kind() == LogosType::Kind::Array) t = TypeRef(t).elem();
        TypeRef tv{t};
        if (tv.kind() == LogosType::Kind::ZonedStruct && tv.type_args().empty()) {
            auto* dsi = get_datatype_si(t);
            if (dsi && !dsi->is_data_plain)
                return std::string(tv.struct_name());
        }
        return {};
    };
    // DataNode enforcement on return type.
    {
        auto dn = datanode_name(ret_type);
        if (!dn.empty()) {
            error(std::format(
                "return type '{}' is a DataNode eidos — cannot be returned by value. "
                "Return DataRef<{}> instead.", dn, dn));
        }
    }
    // Zone Step 4 (pin): a `#[rel_ptr]`-containing type may never cross a function
    // boundary BY VALUE — a by-value parameter is a callee stack slot, and a
    // by-value return materialises the anchored value in a register / caller
    // temporary; both invalidate the self-relative anchor (offset = target−&field).
    // Pass / return a pointer instead (`*mut T` / `&T`), which lives in the zone's
    // segment and is NOT flagged by contains_rel_ptr_field (it follows only inline
    // storage). Mirrors the DataNode "cannot be returned by value" rule above.
    if (ret_type && is_non_movable_type(ret_type))
        error(std::format(
            "return type `{}` is location-anchored (a self-relative `#[rel_ptr]` "
            "field, or a `#[pinned]` type) — it cannot be returned by value; "
            "return a pointer (`*mut {}` / `&{}`) into its zone's segment instead",
            type_display(ret_type), type_display(ret_type), type_display(ret_type)));
    // (param check is below, once params is populated)
    // Reset impl-trait inference state for this function.
    if (ret_type && contains_impl_trait_(ret_type)) {   // top-level or nested `impl Trait`
        impl_ret_type_inferred_ = nullptr;
        nested_impl_hidden_.clear();
    }

    // Put type params in scope for the duration of the function body.
    // ⚠ The implied `T: 'a` from a `&'a T` parameter must be deposited FIRST —
    // this push is what captures the caller env `check_type_bounds` reads.
    // An elided slot deposits the region the elision engine minted for it
    // (ADR 0047 D8): `t: &T` gives `T: '%1`, the region an elided `-> &dyn Tr`
    // object bound unified with, not a `'_` that discharges nothing.
    const bool minted_sig_ = mint_ptypes_.size() == fi_ptr->param_types.size();
    deposit_implied_type_outlives(minted_sig_ ? mint_ptypes_ : fi_ptr->param_types,
                                  mint_ret_ ? mint_ret_ : fi_ptr->ret_type, type_params);
    push_type_params(type_params);
    // `-> impl Tr<T>` / `-> impl Fn(T) -> T`: the bound's arguments name the
    // fn's own type parameters, so they are read with those in scope.
    if (node.has_key(la::RET_TYPE) && TypeRef(ret_type).kind() == LogosType::Kind::ImplTrait) {
        auto rn = map_of(node.get(la::RET_TYPE.code));
        if (code_of(rn) == la::IMPL_TYPE) {
            TraitBound tb;
            tb.trait_name = trait_slot_name_(rn);
            read_trait_bound_args(rn, tb);
            if (tb.is_fn_family) {
                ret_shape_ = make_closure_type(tb.fn_params, tb.fn_ret ? tb.fn_ret : void_t());
                ret_shape_of_ = ret_type;
            }
        }
    }
    // Per-method `where T: Trait` TRAIT bounds → the body scope. The subject
    // may be an IMPL-level param (not in this fn's own type_params), so they
    // can't ride tp.bounds; they augment current_type_bounds_ for the body
    // only (unwound after the body). This is what lets a method of
    // `impl<T: ?Sized> PkdArray<T>` say `where T: EntryBytes` and call
    // `src.entry_ptr()` on a `&T` receiver.
    std::vector<std::pair<std::string, TraitBound>> where_scope_bounds;
    if (node.has_key(la::WHERE)) {
        AnyVal wav = node.get(la::WHERE.code);
        if (!wav.is_null()) {
            auto wmap = map_of(wav);
            if (wmap.has_key(la::ITEMS)) {
                auto witems = arr_of(wmap.get(la::ITEMS.code));
                for (uint64_t i = 0; i < witems.size(); ++i) {
                    auto witem = map_of(witems.get(i));
                    if (code_of(witem) != la::TYPE_PARAM) continue;
                    if (!witem.has_key(la::ITEMS)) continue;
                    std::string tname;
                    if (witem.has_key(la::NAME)) tname = std::string(str_of(witem.get(la::NAME.code)));
                    else if (witem.has_key(la::TYPE) &&
                             code_of(map_of(witem.get(la::TYPE.code))) == la::ASSOC_TYPE_REF) {
                        // A projection subject (`where Self::Item: Ord`): its
                        // bounds hold for the type it names here — the impl's
                        // item in a synthesized default, a parameter, or the
                        // projection itself — keyed as a receiver is keyed.
                        TypeRef subj = resolve_type(map_of(witem.get(la::TYPE.code)));
                        if (!subj || TypeRef(subj).kind() == LogosType::Kind::Error) continue;
                        tname = TypeRef(subj).kind() == LogosType::Kind::TypeVar
                                    ? std::string(TypeRef(subj).type_var_name()) : type_str(subj);
                    } else if (witem.has_key(la::TYPE)) {
                        // Any other subject that mentions a parameter (`where &'a T: Add<&'a T>`,
                        // `for<'x> &'x T: ..`): its bounds hold in the body, keyed with its
                        // regions erased (where_subject_key_; a concrete subject is
                        // record_concrete_where_'s, checked once every impl is known).
                        TypeRef subj = resolve_type(map_of(witem.get(la::TYPE.code)));
                        if (!subj || TypeRef(subj).kind() == LogosType::Kind::Error || type_is_concrete(subj)) continue;
                        tname = where_subject_key_(subj);
                    }
                    if (tname.empty()) continue;
                    auto inner = arr_of(witem.get(la::ITEMS.code));
                    for (uint64_t j = 0; j < inner.size(); ++j) {
                        auto inode = map_of(inner.get(j));
                        if (code_of(inode) != la::TRAIT_BOUND) continue;
                        TraitBound tb;
                        tb.trait_name = trait_slot_name_(inode);
                        // The bound's ARGUMENTS too (`Fn(i64) -> i64`'s signature,
                        // `Tr<A>`'s args): a call through `F` reads them.
                        read_trait_bound_args(inode, tb);
                        resolve_bound_trait_(tb);
                        where_scope_bounds.emplace_back(tname, std::move(tb));
                    }
                }
            }
        }
    }
    // `T: Tr<A: B>` is `where T::A: B`: the body assumes it the same way.
    // KEY-IDENTITY: a projection's spelling over a type parameter (Gap-3's key) — not an entity name.
    for (auto& tp : type_params)
        for (auto& b : tp.bounds)
            for (auto& [an, inner] : b.assoc_bounds)
                for (auto& ib : inner) where_scope_bounds.emplace_back(tp.name + "::" + an, ib);
    if (!where_scope_bounds.empty()) {
        namespace dk = lir_schema::decl_keys;
        auto a = fn.array(dk::WHERE_PARAM_BOUNDS);
        for (auto& [wn, wb] : where_scope_bounds) {
            TypeParam tp;
            tp.name = wn;
            tp.bounds.push_back(wb);
            a.push_fn_tparam(tp);
        }
    }
    std::vector<std::pair<std::string, std::vector<TraitBound>>> where_saved_bounds;
    for (auto& [wn, wb] : where_scope_bounds) {
        auto it = current_type_bounds_.find(wn);
        where_saved_bounds.emplace_back(
            wn, it != current_type_bounds_.end() ? it->second
                                                 : std::vector<TraitBound>{});
        current_type_bounds_[wn].push_back(wb);
    }
    // Type-param uniqueness on fn (B-gn-01 family)
    check_unique_names(type_params,
                       [](auto& tp) -> std::string_view { return tp.name; },
                       "type parameter", "fn " + mangled);

    scope_.clear();
    next_slot_ = 0;   // Phase-1: dense var slots are per-function.
    push_scope();
    // Reset move-tracking at each function boundary. Without this, a synthetic
    // variable name reused across functions — notably format!'s `__buf` — keeps
    // its moved state from a previous function, so the second function using
    // `format!` reports a spurious "use of moved variable '__buf'". User-named
    // locals never leaked (distinct scopes/names), which masked this.
    moved_vars_.clear();
    body_ever_moved_.clear();  // §7.1: reset ever-moved per fn (consulted in param-drop)
    // #118: drop-flag bookkeeping is per-function too. A leftover pending
    // `let` would be spliced into an unrelated body, and a leftover clear-log
    // entry would suppress a needed clear.
    pending_frame_lets_.clear();
    flag_clear_log_.clear();
    decl_uninit_vars_.clear();  // B8: reset declared-uninit tracking per fn
    infer_solved_.clear();      // local type inference is per function body
    infer_node_vars_.clear();
    infer_origin_.clear();

    // P4-pm-19: tuple-destructure parameters. Track synth-name +
    // user-name list for each; after the body is lowered, prepend
    // `let user_k = synth.k;` for each element (parallel to closure
    // C5-cl-07).

    // logos-core 4.5: pattern fn-params (struct + slice). Track synth-
    // name + pattern node; lower_fn emits the destructure body-prologue.
    struct PatFnParam {
        std::string                 synth;
        TypeRef                     ty;
        lir_view::StmtRef           pro;    // `let PAT = synth;`
    };
    std::vector<PatFnParam> fn_pat_params;

    // `fn f(mut x: T)` — {user_name, synth_param_name, type}. Prologue emits
    // `let mut user = synth;` so the body sees a mutable, alloca-backed local.
    struct MutFnParam {
        std::string user;
        std::string synth;
        TypeRef     ty;
    };
    std::vector<MutFnParam> fn_mut_params;

    // Parameters
    if (node.has_key(la::PARAMS)) {
        auto params_av = node.get(la::PARAMS.code);
        if (params_av.is_pointer()) {
            auto params_node = map_of(params_av);
            if (params_node.has_key(la::ITEMS)) {
                auto arr = arr_of(params_node.get(la::ITEMS.code));
                for (uint64_t i = 0; i < arr.size(); ++i) {
                    auto p = map_of(arr.get(i));
                    if (code_of(p) != la::PARAM) continue;
                    auto ptype = (i < fi_ptr->param_types.size())
                        ? fi_ptr->param_types[i] : error_t();
                    TypeRef pt = (mint_on_ && i < mint_ptypes_.size())
                        ? mint_ptypes_[i] : subst_type_sema(ptype, {});
                    // The never type `!` has no values, so a `!`-typed parameter
                    // is uninhabited — the fn can never be called. Reject it
                    // with a diagnostic (it has no MLIR representation, so
                    // letting it through SIGSEGVs codegen). `!` stays valid in
                    // RETURN position (a diverging fn).
                    if (pt && TypeRef(pt).kind() == LogosType::Kind::Never) {
                        error(std::format(
                            "parameter '{}': the never type `!` is uninhabited and "
                            "cannot be a parameter type",
                            p.has_key(la::NAME) ? std::string(str_of(p.get(la::NAME.code))) : std::string("_")));
                        pt = error_t();
                    }

                    // A destructuring parameter (`(a, b): (T, U)`, `S { x }: S`,
                    // any irrefutable pattern; PARAM.PAT) is `let PAT = synth;`
                    // at the top of the body: the `let` door's lowering; a
                    // refutable one is E0005.
                    if (p.has_key(la::PAT) && p.get(la::PAT.code).is_pointer()) {
                        std::string synth = std::format("__pat_param_{}__{}", mangled, i);
                        define(synth, pt);
                        auto pro = bind_param_pattern(param_pattern_node(map_of(p.get(la::PAT.code))),
                                                      synth, pt, "function argument");
                        params.push_back({synth, pt, false});
                        fn_pat_params.push_back({synth, pt, pro});
                        continue;
                    }

                    auto pname = str_of(p.get(la::NAME.code));
                    refuse_const_shadow_(pname, "function argument",
                                         !(p.has_key(la::IS_MUT) && p.get(la::IS_MUT.code).is_value() &&
                                           p.get(la::IS_MUT.code).as_value<uint8_t>() != 0));
                    // B-fn-10: reject `self` as a parameter name outside of
                    // impl-block context.  Inside an impl, `self` (typically
                    // first) is the magic receiver; outside, it's misleading.
                    if (pname == "self" && struct_ctx.empty()) {
                        error("parameter 'self' is reserved for impl-block "
                              "method receivers; use a different name in a "
                              "standalone function");
                    }
                    bool p_variadic = false;
                    if (p.has_key(la::IS_VARIADIC)) {
                        AnyVal av = p.get(la::IS_VARIADIC.code);
                        p_variadic = !av.is_null() && av.is_value() && av.as_value<uint8_t>() != 0;
                    }
                    // DataNode enforcement: DataNode datatypes (has relative-pointer fields)
                    // cannot be passed by bare value — the relative pointers require a base
                    // pointer that is not available without zone context.  Use DataRef<T>.
                    // Bug 5 fix: also covers Array-of-DataNode parameter types.
                    {
                        auto dn = datanode_name(pt);
                        if (!dn.empty()) {
                            error(std::format(
                                "parameter '{}': DataNode eidos '{}' cannot be passed by "
                                "value — it contains relative pointers that require a zone "
                                "base pointer. Use DataRef<{}> instead.",
                                pname, dn, dn));
                        }
                    }
                    // `fn f(mut x: T)` — the parameter is a mutable local
                    // binding (Rust-style; caller-invisible: it just lets the
                    // body reassign / take `&mut` of the param). IS_MUT on a
                    // TYPED param means binding-mutability (distinct from the
                    // self-param IS_MUT, which is reference-mutability handled
                    // at signature collection — those have no TYPE).
                    // Desugar via the same synth-param + prologue-let mechanism
                    // as tuple-destructure params: the parameter takes a synth
                    // name (immutable SSA), and a prologue `let mut x = synth;`
                    // materializes a mutable, alloca-backed local the body sees.
                    bool p_is_mut = false;
                    if (p.has_key(la::TYPE) && p.has_key(la::IS_MUT)) {
                        AnyVal mv = p.get(la::IS_MUT.code);
                        p_is_mut = !mv.is_null() && mv.is_value() && mv.as_value<uint8_t>() != 0;
                    }
                    if (p_is_mut && !p_variadic) {
                        std::string synth = std::format("__mutparam_{}__{}", mangled, i);
                        // NOTE: deliberately do NOT define(synth) in sema scope.
                        // The prologue `let mut user = synth;` MOVES the param
                        // value into the user local; if synth were a tracked
                        // scope var it would also get drop glue → double-free on
                        // move types. mlir-gen still binds scope_[synth] from
                        // params, so the prologue's var_ref(synth) resolves.
                        define(std::string(pname), pt, /*is_mut=*/true);  // body sees mutable local
                        fn_mut_params.push_back({std::string(pname), synth, pt});
                        params.push_back({synth, pt, false});
                        continue;
                    }
                    define(pname, pt);
                    params.push_back({std::string(pname), pt, p_variadic});
                    params.back().slot = lookup_slot(pname);  // Phase-1
                }
            }
        }
    }
    // Param-name uniqueness (closes B-fn-02)
    check_unique_names(params,
                       [](auto& p) -> std::string_view { return p.name; },
                       "parameter", "fn " + mangled);
    // ... and the names a PATTERN parameter binds (`(a, b): (i32, i32), a: i32`),
    // which the list above holds under a synthesized name (rustc E0415).
    if (node.has_key(la::PARAMS) && !node.get(la::PARAMS.code).is_null()) {
        auto pl = map_of(node.get(la::PARAMS.code));
        if (pl.has_key(la::ITEMS)) {
            auto its = arr_of(pl.get(la::ITEMS.code));
            std::vector<std::string> names;
            std::set<std::string> from_pat;
            for (uint64_t i = 0; i < its.size(); ++i) {
                auto pn = map_of(its.get(i));
                if (pn.has_key(la::PAT)) {
                    size_t before = names.size();
                    collect_ast_pat_bindings(map_of(pn.get(la::PAT.code)), names);
                    for (size_t k = before; k < names.size(); ++k) from_pat.insert(names[k]);
                } else if (pn.has_key(la::NAME)) {
                    names.emplace_back(str_of(pn.get(la::NAME.code)));
                }
            }
            std::set<std::string> seen;
            for (auto& nm : names)
                if (!nm.empty() && nm != "_" && from_pat.count(nm) && !seen.insert(nm).second &&
                    reported_dup_bindings_.insert(std::format("{}:{}", node_line_, nm)).second)
                    error(std::format("identifier `{}` is bound more than once in this parameter list (E0415)", nm));
                else if (!nm.empty()) seen.insert(nm);
        }
    }
    // (Zone Step 4 pin: a by-value `#[rel_ptr]`-containing parameter is rejected in
    // define() — each param is registered there during the prologue below.)

    // T2-19 (E0106): lifetime-elision well-formedness on the SIGNATURE.
    // Rust's rules: an elided output reference lifetime is filled from the
    // inputs only when (rule 2) there is EXACTLY ONE input lifetime position,
    // or (rule 3) there is a `&self`/`&mut self` receiver. Otherwise the output
    // lifetime is undeterminable → E0106 "missing lifetime specifier". Logos
    // previously accepted `fn h(a:&i32,b:&i32)->&i32` (ambiguous) and
    // `fn g()->&i32` (no source). Only fire on UNANNOTATED output refs — an
    // explicit `&'a`/`&'static` is the user's choice.
    {
        std::vector<TypeRef> ptypes;
        bool has_self_ref = false;
        for (auto& p : params) {
            if (!p.type) continue;
            ptypes.push_back(p.type);
            if (p.name == "self") {
                auto pk = TypeRef(p.type).kind();
                if (pk == LogosType::Kind::Ref || pk == LogosType::Kind::MutRef)
                    has_self_ref = true;
            }
        }
        check_output_elision_(ret_type, node.has_key(la::RET_TYPE) ? map_of(node.get(la::RET_TYPE.code)) : TinyMapView{},
                              ptypes, has_self_ref);
    }

    // E0277: a parameter or result must be Sized — a bare `str` by value
    // is `&str` in Rust.
    for (auto& p : params)
        if (TypeRef u = bare_unsized_slice_value(p.type))
            error(std::format("the size for values of type `{}` cannot be known at compilation time (E0277): "
                              "parameter '{}' must have a statically known size — take `{}`",
                              type_display(p.type), p.name, unsized_slice_ref_hint(u)));
    if (TypeRef u = bare_unsized_slice_value(ret_type))
        error(std::format("the size for values of type `{}` cannot be known at compilation time (E0277): "
                          "a return type must have a statically known size — return `{}`",
                          type_display(ret_type), is_str_type(u) ? std::string("&str` or `String") : unsized_slice_ref_hint(u)));

    // B65: outlives bounds — capture explicit + implied + where-clause +
    // type-outlives. Placed AFTER params + ret_type so the implied-
    // bounds walker sees the resolved signature.
    std::vector<std::pair<std::string, std::string>> lifetime_outlives;
    compute_fn_lifetime_outlives(node, fn_name, lifetime_params, params,
                                 ret_type, type_params, lifetime_outlives);
    if (!lifetime_outlives.empty()) {
        auto a = fn.array(dk::LIFETIME_OUTLIVES);
        for (auto& pr : lifetime_outlives) { a.push_str(pr.first); a.push_str(pr.second); }
    }
    current_outlives_ = lifetime_outlives;  // B64/B65: visible to coercion sites
    // WF OF A QUALIFIED PROJECTION IN THE SIGNATURE: `<U as Project<'a, 'b>>::Item`
    // normalises through `impl<'a, 'b> Project<'a, 'b> for U where 'a: 'b`, so the
    // signature must prove that impl's lifetime bounds for ITS arguments —
    // rustc refuses `fn bar<'a, 'b>(x: <U as Project<'a, 'b>>::Item)`
    // (regions-normalize-in-where-clause-list).
    {
        const auto adj_ = outlives_adj(lifetime_outlives);
        std::function<void(TinyMapView, int)> walk_ = [&](TinyMapView tn, int d) {
            if (tn.is_null() || d > 16) return;
            if (code_of(tn) == la::ASSOC_TYPE_REF && tn.has_key(la::NAME) && tn.has_key(la::RECEIVER)) {
                auto qn = map_of(tn.get(la::NAME.code));
                if (!qn.is_null() && qn.has_key(la::NAME)) {
                    std::string qtrait(str_of(qn.get(la::NAME.code)));
                    std::vector<std::string> written;
                    if (qn.has_key(la::ITEMS)) {
                        auto its = arr_of(qn.get(la::ITEMS.code));
                        for (uint64_t i = 0; i < its.size(); ++i) {
                            auto it = map_of(its.get(i));
                            if (code_of(it) == la::LIFETIME_PARAM) written.emplace_back(str_of(it.get(la::NAME.code)));
                        }
                    }
                    TypeRef base = resolve_type(map_of(tn.get(la::RECEIVER.code)));
                    using KP = LogosType::Kind;
                    if (base && base.kind() != KP::TypeVar && base.kind() != KP::AssocType && !written.empty()) {
                        if (const SemaImplInfo* infop = find_impl_(qtrait, base)) {   // S9b row 2
                            const auto& info = *infop;
                            std::unordered_map<std::string, std::string> map_;
                            for (size_t i = 0; i < info.trait_lifetime_args.size() && i < written.size(); ++i)
                                map_[info.trait_lifetime_args[i]] = written[i];
                            for (auto& [lo, sh] : info.impl_lifetime_outlives) {
                                auto a_ = map_.find(lo), b_ = map_.find(sh);
                                if (a_ == map_.end() || b_ == map_.end()) continue;
                                const std::string& L = a_->second; const std::string& S = b_->second;
                                if (L == S || outlives_is_static(L)) continue;
                                if (!outlives(L, S, adj_, /*permissive_empty=*/false))
                                    error(std::format("lifetime may not live long enough: `<{} as {}<..>>` "
                                                      "requires `{}: {}` (the impl's bound), which this "
                                                      "signature does not declare",
                                                      type_display(base), qtrait, L, S));
                            }
                        }
                    }
                }
            }
            const int32_t c_ = code_of(tn);
            if ((c_ == la::REF_TYPE || c_ == la::MUT_REF_TYPE) && tn.has_key(la::POINTEE)) {
                auto v = tn.get(la::POINTEE.code);
                if (!v.is_null()) walk_(map_of(v), d + 1);
            } else if ((c_ == la::GENERIC_INST || c_ == la::TUPLE_TYPE) && tn.has_key(la::ITEMS)) {
                auto its = arr_of(tn.get(la::ITEMS.code));
                for (uint64_t i = 0; i < its.size(); ++i) {
                    auto e = map_of(its.get(i));
                    if (code_of(e) != la::LIFETIME_PARAM) walk_(e, d + 1);
                }
            }
        };
        if (node.has_key(la::PARAMS)) {
            auto pv = node.get(la::PARAMS.code);
            if (pv.is_pointer() && map_of(pv).has_key(la::ITEMS)) {
                auto ps = arr_of(map_of(pv).get(la::ITEMS.code));
                for (uint64_t i = 0; i < ps.size(); ++i) {
                    auto pm = map_of(ps.get(i));
                    if (code_of(pm) != la::PARAM || !pm.has_key(la::TYPE)) continue;
                    auto tv = pm.get(la::TYPE.code);
                    if (tv.is_pointer()) walk_(map_of(tv), 0);
                }
            }
        }
        if (node.has_key(la::RET_TYPE)) {
            auto rv = node.get(la::RET_TYPE.code);
            if (rv.is_pointer()) walk_(map_of(rv), 0);
        }
    }
    for (auto& p_ : params) check_struct_bound_lifetimes_(p_.type, std::format("fn '{}'", fn_name));
    check_struct_bound_lifetimes_(ret_type, std::format("fn '{}'", fn_name));
    {   // The binders of THIS scope — see outlives.hpp::current_lt_binders().
        auto& lb_ = current_lt_binders();
        lb_.clear();
        for (auto& lt_ : lifetime_params) lb_.insert(outlives_norm(lt_));
        for (auto& lt_ : current_impl_lifetime_params_)
            lb_.insert(outlives_norm(lt_));
        // A MINTED REGION IS A BINDER OF THIS SCOPE — a fresh universal region
        // of this signature, exactly like a written `'a`. Registering them here
        // is what makes the landed unmentioned-binder rule (outlives.hpp) refuse
        // two UNRELATED elided slots while leaving one unified slot reflexive.
        if (mint_on_) for (auto& lt_ : minted_lts_) lb_.insert(lt_);
    }

    // unsafe fn body is implicitly an unsafe context
    bool was_unsafe = inside_unsafe_;
    if (fi_ptr->is_unsafe) inside_unsafe_ = true;

    // Metaprog pre-sema mode: in the entry AST, skip body lowering for fns
    // that are NOT registered metaprog handlers. The entry file may reference
    // symbols (impls, types) that don't exist yet — they will be synthesized
    // by handler hooks. Handlers themselves must be fully lowered so the JIT
    // can compile them.
    //
    // Methods follow the same rule as free fns: a body the JIT cannot reach
    // waits for the final pass, since it may name an item a pending metacall
    // has not emitted yet (a field type, a method of a derived type). What the
    // JIT can reach is fn_in_metaprog_reach_: the handlers, the keeps, the
    // free fns they call, and every method of a file that holds one of them.
    // Stub the entry ast PLUS derive-blob-emitted synth docs (filename
    // = "<metaprog-blob-subst>"). Their fn bodies may reference user-
    // side fns that are themselves stubs in this metaprog discovery
    // pass; lowering them would dangle in the meta_prog mlir module.
    //
    // Don't stub metacall thunks ("<metaprog-thunk>") or user emit_source
    // chunks ("<metaprog>") — those need to JIT-compile so the discovery
    // loop can invoke them. The final non-metaprog sema pass lowers
    // everything for real.
    bool is_synth_blob = file_ == "<metaprog-blob-subst>"
                      || file_ == "<test_main_synth>"
                      // --gen-dir: blob-subst chunks renamed to their dump
                      // file keep the same discovery-pass stub semantics.
                      || file_.ends_with(".gen.logos");
    // ⚠ THE THUNK IS THE MECHANISM, SO IT CAN NEVER BE STUBBED.
    // A `<metaprog-thunk>` chunk exists for exactly one purpose: to be
    // JIT-compiled and called so a pending item metacall can be dispatched.
    // Stubbing its body does not defer work — it makes the fixpoint UNABLE to
    // advance: the item stays pending forever and the round after reports the
    // emitted item's consumers as unknown names.
    //
    // The comment above already states the intent ("Don't stub metacall
    // thunks"), but it was expressed only by is_synth_blob not matching
    // `<metaprog-thunk>` — and `cur_ast_has_pending_item_mc_` overrides that
    // the moment the thunk imports a package that has a pending item metacall,
    // which is exactly what a thunk for a cross-package callee does. MEASURED:
    // the two halves of a bootstrap cycle stopped compiling the moment the
    // thunk carried its callee's `use`. An intent expressed only as an absence
    // is not a rule; this is the rule.
    bool is_thunk_chunk = (file_ == "<metaprog-thunk>");
    bool skip_body = metaprog_mode_
                  && !is_thunk_chunk
                  && (cur_ast_idx_ == metaprog_entry_ast_idx_ || is_synth_blob
                      || cur_ast_has_pending_item_mc_)
                  && !fn_is_metaprog_handler(fn_name)
                  && !fn_is_metaprog_keep(fn_name)
                  && !fn_in_metaprog_reach_(fn_name, !struct_ctx.empty());
    if (skip_body) fn.flag(dk::IS_METAPROG_STUB, true);

    // Skeleton-only lowering for from_binary fns whose body is already
    // compiled into a linked archive's .o. Lowering the body here is pure
    // overhead: type-checking a call needs only the signature, mlir_gen
    // forward-declares from_binary fns (is_binary_skip), and mono takes the
    // signature-only clone path for binary symbols (no scan_fn). So the body
    // is never used — we skip producing it and link the symbol from the .o.
    //
    // Gate = "the symbol is in binary_symbols_" (the nm --defined-only set of
    // the linked archives) — the same membership test mlir_gen's is_binary_skip
    // uses, so sema-skip and codegen-forward-declare stay in lockstep:
    //   - non-generic free fn   → name IS in the dep .o → skip, link it
    //   - generic template      → only INSTANTIATIONS are in the .o, not the
    //                              template name → not skipped → lowered for
    //                              consumer-side instantiation
    //   - non-generic method of a generic struct → not a concrete .o symbol
    //                              → not skipped → lowered per instantiation
    // Self-gating for library builds: own (not-yet-compiled) fns are absent
    // from binary_symbols_, so their bodies are lowered locally and mono's
    // scan_fn still discovers their generic calls.
    //
    // Carve-outs: metaprog handlers / metaprog-keep fns can be invoked at
    // compile time and need bodies. Specializations go through lower_spec_fn.
    // The membership test uses the QUALIFIED link name for method-shaped
    // symbols: archives define methods as `<module_id>..<pkg>.Owner__m__sig`
    // (sym::link_name adds the prefix at emission) while the sema-side
    // fn_name has no module prefix. Testing the qualified form keeps this
    // gate in LOCKSTEP with mlir_gen's is_binary_skip (same name form, same
    // set) — the bare-ALIAS bridge this replaces desynced the two: sema
    // skipped bodies mlir_gen then couldn't match (gap #2, static assoc
    // fns), and the `$M` guard that "fixed" it matched zero real symbols,
    // silently disabling skeleton-skip and re-lowering the whole stdlib in
    // every consumer compile (2x full-suite regression).
    // ADR 0044 D2: an `#[inline]` body is lowered in every consumer, which emits it available_externally.
    const bool inline_hinted =
        fi_ptr && (fi_ptr->fn_hints & (lir_schema::decl_keys::HintInline | lir_schema::decl_keys::HintAlways |
                                       lir_schema::decl_keys::HintCrossCrate));
    // An `impl Trait` fn's body is what its opaque types reveal to: the producer's
    // final sema lowers it to persist them (ADR 0041 D4, LProgram::opaque_hidden).
    const bool rpit_producer = fi_ptr && fi_ptr->rpit_written && sema_persist::producer_armed();
    bool skel_skip_body = cur_from_binary_
                       && !is_extern
                       && !inline_hinted
                       && !rpit_producer
                       && !fn_is_metaprog_handler(fn_name)
                       && !fn_is_metaprog_keep(fn_name)
                       && binary_symbols_
                       && binary_symbols_->count(sym::link_symbol_by(
                              fn_name, fi_ptr ? fi_ptr->package : std::string(), [&](std::string_view p) {
                                  auto it = pkg_module_ids_.find(std::string(p));
                                  return it == pkg_module_ids_.end() ? std::string_view() : std::string_view(it->second);
                              })) > 0;
    // ADR 0044 D7: at -O1+ a small non-generic leaf body is published like an `#[inline]` one
    // (rustc's `cross_crate_inlinable`). The producer marks its own fn, so the hint rides the
    // archive's persisted LIR; a consumer re-lowering an archive's AST marks it the same way.
    // HintCrossCrate makes mono keep the body and mlir_gen emit it available_externally; unlike
    // `#[inline]` it adds no inlinehint (local inlining stays LLVM's call).
    if ((skel_skip_body || !cur_from_binary_) && opt_level_ > 0 && fi_ptr && !is_extern && !metaprog_mode_ &&
        node_tparams.empty() && impl_type_params_.empty() && node.has_key(la::BODY) &&
        !(fi_ptr->fn_hints & (lir_schema::decl_keys::HintNever | lir_schema::decl_keys::HintCold |
                              lir_schema::decl_keys::HintInline | lir_schema::decl_keys::HintAlways |
                              lir_schema::decl_keys::HintCrossCrate))) {
        int budget = 48;
        if (small_leaf_body_(node.get(la::BODY.code), budget)) {
            fi_ptr->fn_hints |= lir_schema::decl_keys::HintCrossCrate;
            skel_skip_body = false;
        }
    }
    if (skel_skip_body) {
        skip_body = true;
        ++skel_skip_count_;
    } else if (cur_from_binary_ && !is_extern && binary_symbols_
               && ::getenv("LOGOS_TRACE_SKEL_MISS")) {
        std::fprintf(stderr, "[skel-miss] '%s' not in binary_symbols\n",
                     fn_name.c_str());
    }

    // Precompile-generics (Phase 5.B revival): a from_binary GENERIC template's
    // body is published in the dep's LIR blob — only its INSTANTIATIONS land in
    // the .o, not the template, so skel_skip_body (gated on binary_symbols) never
    // catches it and it would be re-lowered AST→LIR in every consumer. If the
    // published body is registered (loader registered the dep's LIR arena), route
    // mono to it cross-arena via body_external_ref and skip re-lowering. The
    // SIGNATURE is still lowered above (mono needs param/return types); only the
    // body block is replaced by the external ref.
    if (cur_from_binary_ && !is_extern && !skip_body && !type_params.empty() && !rpit_producer
        && !fn_is_metaprog_handler(fn_name) && !fn_is_metaprog_keep(fn_name)) {
        auto look = writ::global_arena_pool().lookup_export(fn_name);
        if (look.ok()) {
            fn.ext_ref(dk::BODY_EXTERNAL_REF,
                       writ::ExternalRef{look.arena_id, look.obj_id});
            skip_body = true;
            ++tmpl_ext_ref_count_;
        }
    }

    // Body (extern fns have no body)
    lir_view::BlockRef body;
    bool deferred_stub = false;
    if (!is_extern && !skip_body && node.has_key(la::BODY)) {
        auto body_node = hir_body_(node.get(la::BODY.code), /*fragment=*/false);   // ADR 0030: the core form
        // Detect if the last stmt in the function body is a match.
        // If so, set the flag so lower_match treats EXPR arms as return values.
        if (ret_type && TypeRef(ret_type).kind() != LogosType::Kind::Void) {
            if (body_node.has_key(la::ITEMS)) {
                auto stmts = arr_of(body_node.get(la::ITEMS.code));
                // Find last non-null stmt
                collect_tail_matches_(body_node);
                for (int64_t si = (int64_t)stmts.size() - 1; si >= 0; --si) {
                    auto s = map_of(stmts.get(si));
                    if (!s.is_null()) {
                        if (code_of(s) == la::IF && s.has_key(la::ELSE) &&
                            TypeRef(ret_type).kind() == LogosType::Kind::ImplTrait) {
                            impl_tail_if_node_ = s.ptr();
                            impl_tail_if_av_ = stmts.get(si);
                        }
                        break;
                    }
                }
            }
        }
        bool saved_tail_as_return = tail_as_return_;
        const bool saved_tail_as_return_dt = std::exchange(discard_tail_, false);
        tail_as_return_ = true;
        const size_t deferred_before = metaprog_deferred_calls_;
        const size_t deferred_diags_before = metaprog_deferred_pending_.size();
        body_objlt_infer_ = true;
        body = lower_block(body_node);
        body_objlt_infer_ = false;
        known_panics_lint_(body);
        tail_as_return_ = saved_tail_as_return;
        discard_tail_ = saved_tail_as_return_dt;
        impl_tail_if_node_ = nullptr;
        // A body holding a call the round left undefined (the callee may be
        // one a later round emits) is a placeholder this round, as skip_body
        // makes one: its calls typed <error> name no callee for the borrow
        // check or the backend (`s.push_str(undefined(r))`). The final pass
        // lowers it for real and reports the call with its location.
        if (metaprog_deferred_calls_ != deferred_before && !is_thunk_chunk &&
            !fn_is_metaprog_handler(fn_name) && !fn_is_metaprog_keep(fn_name) &&
            !fn_in_metaprog_reach_(fn_name, !struct_ctx.empty())) {
            fn.flag(dk::IS_METAPROG_STUB, true);
            deferred_stub = true;
        }
        // Stub or kept, the body's deferred calls are errors if this round's JIT
        // reaches it: mlir_gen reports them there (see metaprog_deferred_diags).
        if (metaprog_deferred_pending_.size() > deferred_diags_before && cur_prog_) {
            auto& dst = cur_prog_->metaprog_deferred_by_decl[fn.addr()];
            auto first = metaprog_deferred_pending_.begin() + (std::ptrdiff_t)deferred_diags_before;
            dst.insert(dst.end(), first, metaprog_deferred_pending_.end());
            metaprog_deferred_pending_.erase(first, metaprog_deferred_pending_.end());
        }
        // The parameter patterns' `let PAT = synth;` statements open the body.
        if (!fn_pat_params.empty()) {
            std::vector<lir_view::StmtRef> prologue;
            for (auto& pp : fn_pat_params) prologue.push_back(pp.pro);
            body.each_stmt([&](lir_view::StmtRef s){ prologue.push_back(s); });
            body = lir_mirror_block(*cur_prog_, prologue);
        }
        // `mut x: T` params — prepend `let mut x = synth;` so the body's
        // mutable local is materialized from the (immutable) synth parameter.
        if (!fn_mut_params.empty()) {
            std::vector<lir_view::StmtRef> prologue;
            for (auto& mp : fn_mut_params) {
                lir::SLet sl;
                sl.name   = mp.user;
                sl.type   = mp.ty;
                sl.is_mut = true;
                sl.value  = builder().var_ref(mp.synth, mp.ty);
                prologue.push_back(make_stmt_emit(node_line_, std::move(sl)));
            }
            body.each_stmt([&](lir_view::StmtRef s){ prologue.push_back(s); });
            body = lir_mirror_block(*cur_prog_, prologue);
        }
        // A nested `impl Trait` in the return type takes its hidden type the same way.
        if (ret_type && TypeRef(ret_type).kind() != LogosType::Kind::ImplTrait &&
            contains_impl_trait_(ret_type) && !nested_impl_hidden_.empty()) {
            ret_type         = subst_nested_impl_(ret_type, nested_impl_hidden_);
            if (!fi_ptr->rpit_written) fi_ptr->ret_type = ret_type;
            ret_type_        = ret_type;
        }
        // ADR 0058 D2: the hidden types where the return type names a defined alias, read off the returns
        // (or off a defining `let`, when the returns only pass that value on).
        std::vector<TypeRef> tait_uses;
        if (!tait_active_.empty() && fi_ptr->rpit_written) tait_written_ret_(fi_ptr->ret_type, tait_active_, tait_uses);
        if (tait_uses.size() == 1 && !impl_ret_type_inferred_ && TypeRef(ret_type).kind() == LogosType::Kind::ImplTrait)
            // KEY-IDENTITY: the opaque type's key `impl#<package-qualified alias>#i` (make_opaque_), not a name.
            if (auto r = tait_rec_.find(std::string(tait_uses[0].struct_name())); r != tait_rec_.end())
                impl_ret_type_inferred_ = r->second;
        // Resolve impl Trait return type to the concrete type inferred from returns.
        if (ret_type && TypeRef(ret_type).kind() == LogosType::Kind::ImplTrait) {
            if (impl_ret_type_inferred_) {
                // RPIT-BOUND (2026-09-12b). Prose in PROBES.md, "RPIT bound".
                if (node.has_key(la::RET_TYPE)) {
                    auto rtn = map_of(node.get(la::RET_TYPE.code));
                    if (code_of(rtn) == la::IMPL_TYPE)
                        check_impl_trait_ret_bound(rtn, impl_ret_type_inferred_,
                                                   fn_name);
                }
                ret_type       = impl_ret_type_inferred_;
                if (!fi_ptr->rpit_written) fi_ptr->ret_type = impl_ret_type_inferred_;
                ret_type_         = impl_ret_type_inferred_;
            } else if (tait_uses.empty()) {
                error("impl Trait return: could not infer concrete return type");
            }
        }
        // ADR 0041 D4: the hidden type each opaque position reveals to, for mono.
        // A nested return type's hole i reveals to its own hidden type.
        const bool nested_rpit = fi_ptr->rpit_written &&
                                 TypeRef(fi_ptr->rpit_written).kind() != LogosType::Kind::ImplTrait;
        if (fi_ptr->rpit_written && (nested_rpit ? !nested_impl_hidden_.empty() : bool(impl_ret_type_inferred_))) {
            std::vector<std::string> params;
            for (auto& tp : fi_ptr->type_params) params.push_back(tp.name);
            const size_t n = count_impl_positions_(fi_ptr->rpit_written);
            for (size_t i = 0; i < n; ++i) {
                TypeRef h = !nested_rpit ? impl_ret_type_inferred_
                          : i < nested_impl_hidden_.size() ? nested_impl_hidden_[i] : TypeRef{};
                const std::string k = "impl#" + sema_key(fi_ptr->package, fi_ptr->signature_key) + "#" + std::to_string(i);
                if (h && tait_uses.empty() && opaque_cycle_(h, k))
                    error(std::format("cannot resolve opaque type (E0720): the hidden type `{}` contains it", type_display(h)));
                if (h) cur_prog_->opaque_hidden[k] = {params, h};
            }
        }
        for (size_t i = 0; i < tait_uses.size(); ++i) {
            TypeRef h = !nested_rpit ? impl_ret_type_inferred_
                      : i < nested_impl_hidden_.size() ? nested_impl_hidden_[i] : TypeRef{};
            if (h) tait_record_(tait_uses[i], h);
        }
        for (auto& k : tait_active_)
            if (!tait_rec_.count(k) && !cur_from_binary_)
                error(std::format("item does not constrain `{}::{{opaque#{}}}`: consider removing `#[define_opaque]` "
                                  "or adding an empty `#[define_opaque()]`", tait_defs_[k].alias, k.substr(k.rfind('#') + 1)));
        // Return reachability check (on AST node — before scope is gone).
        // Re-set tail_as_return_ for the duration so block_always_returns
        // (and recursive stmt_always_returns) treat trailing TAIL_EXPRs in
        // fn-body's transitive control flow as implicit returns.
        bool saved_check_flag = tail_as_return_;
        const bool saved_check_flag_dt = std::exchange(discard_tail_, false);
        tail_as_return_ = true;
        if (ret_type && TypeRef(ret_type).kind() != LogosType::Kind::Void &&
            TypeRef(ret_type).kind() != LogosType::Kind::Error &&
            !block_always_returns(body_node)) {
            error("not all paths return a value");
        }
        tail_as_return_ = saved_check_flag;
        discard_tail_ = saved_check_flag_dt;
        // §7.1 / Rust-conformance: by-value fn params (move-type, droppable)
        // must drop at the function epilogue, just like a `let` binding. The
        // body block's normal-exit collect_drops only walks the INNER scope
        // (the body's own locals); params live in the OUTER (params) scope
        // pushed by lower_fn. A body with an EXPLICIT `return` already drops
        // params via collect_all_drops (walks all scopes), but a void fn
        // (or any fn falling off the end) misses them. Emit drops for the
        // params scope here so `fn consume(_x: Move) {}` correctly drops _x.
        std::vector<lir_view::StmtRef> body_stmts;
        body.each_stmt([&](lir_view::StmtRef s){ body_stmts.push_back(s); });
        bool body_terminated = false;
        if (!body_stmts.empty()) {
            auto br = stmt_ref_of(body_stmts.back());
            if (br) {
                auto k = br.kind();
                body_terminated = (k == lir_schema::stmt::Code::Return ||
                                   k == lir_schema::stmt::Code::Break ||
                                   k == lir_schema::stmt::Code::Continue);
            }
        }
        if (!body_terminated) {
            // The fall-through state decides: `moved_vars_` after the body is
            // the divergence-aware merge (a branch ending in `return` does not
            // reach here), and a move on SOME non-diverging path carries a #118
            // drop flag. The old "moved on ANY branch → no drop" skip leaked a
            // param on every path that did not move it (`if b { return f(d); }`),
            // and was only needed while `return <void call>` lost its return
            // in codegen and fell into this very epilogue.
            auto& frame = scope_.back();
            std::vector<lir_view::StmtRef> epilogue_drops;
            emit_frame_drops(frame, epilogue_drops, nullptr);
            for (auto& d : epilogue_drops)
                body_stmts.push_back(std::move(d));
            body = lir_mirror_block(*cur_prog_, body_stmts);
        }
        body_ever_moved_.clear();
    }

    inside_unsafe_ = was_unsafe;
    pop_scope();
    // Local type inference: E0282 for a variable nothing fixed; the solutions
    // go to mono under this function's LIR name. The bounds that waited for a
    // solution are judged in the fn's env (a solved `T` against T's bounds).
    infer_close_fn_(std::string(fn_name));
    // Unwind the per-method where bounds (reverse order restores nesting).
    for (auto it = where_saved_bounds.rbegin(); it != where_saved_bounds.rend(); ++it) {
        if (it->second.empty()) current_type_bounds_.erase(it->first);
        else current_type_bounds_[it->first] = it->second;
    }
    pop_type_params(type_params);
    // An inferred `impl Trait` return (`-> impl Fn() -> i32 { move || 7 }`) was
    // recorded before this fn's literals were solved: its callers read it, so
    // the solution goes in (the `7`'s `?l0` reached a caller's codegen).
    if (fi_ptr->ret_type && (has_lit_var_(fi_ptr->ret_type) || has_infer_var_(fi_ptr->ret_type)))
        fi_ptr->ret_type = lit_zonk_(zonk_(fi_ptr->ret_type));
    for (auto& [k, h] : tait_rec_)   // ADR 0058: and so do an opaque alias's
        if (auto oh = cur_prog_->opaque_hidden.find(k); oh != cur_prog_->opaque_hidden.end())
            oh->second.second = lit_zonk_(zonk_(oh->second.second));
    if (auto it = cur_prog_->infer_substs.find(std::string(fn_name));
        it != cur_prog_->infer_substs.end() && !it->second.empty()) {
        namespace dk = lir_schema::decl_keys;
        auto a = fn.array(dk::INFER_SUBSTS);
        for (auto& [n, t] : it->second) {
            lir::LParam p;
            p.name = n;
            p.type = t;
            a.push_param(p);
        }
    }
    // Emit the values held in working locals into the mirror, now final.
    fn.str_always(dk::NAME, fn_name);
    // Carry the source-level `pub` visibility from the AST onto the LIR decl
    // mirror so FunctionView::is_pub() is meaningful for BOTH free fns and
    // methods (previously only trait methods/accessors set it, so a `pub fn`'s
    // decl always read private). The `--emit-abi` pub-allowlist sidecar relies
    // on this to scope the ABI spec to the public surface; trait methods still
    // force pub downstream (idempotent). Set only when true so the flag stays
    // sparse (default-absent == private). Public only: a `pub(crate)` /
    // `pub(super)` / `pub(in ..)` fn is not exported (ADR 0054 D2).
    if (read_vis(node).is_public) fn.flag(dk::IS_PUB, true);
    // Mark compiler-invoked metaprog macro hooks (#[fn_macro]/#[token_macro]).
    // These are discovered by attribute and called by the metaprog driver, NOT a
    // linkable consumer API — the `--emit-abi` pub-allowlist sidecar excludes
    // them so their churning signatures (wql/trama) don't falsely trip the
    // abi-gate as ABI-breaking. Source of truth = the collected SemaFuncInfo
    // (fi_ptr), which carries the attribute flags set in collect_fn. Set only
    // when true so the flag stays sparse (default-absent).
    if (fi_ptr && (fi_ptr->is_fn_macro || fi_ptr->is_token_macro))
        fn.flag(dk::IS_MACRO_HOOK, true);
    fn.type(dk::RET_TYPE, ret_type);
    if (fn_mentions_opaque_) fn.flag(dk::MENTIONS_OPAQUE, true);
    if (fi_ptr) fn.i64_if(dk::FN_HINTS, fi_ptr->fn_hints);
    fn.block(dk::BODY, deferred_stub ? lir_view::BlockRef{} : body);
    // Phase-1: total dense variable slots assigned in this function body.
    fn.i64_if(dk::LOCAL_COUNT, (int64_t)next_slot_);
    if (!params.empty()) {
        auto a = fn.array(dk::PARAMS);
        for (auto& p : params) a.push_param(p);
    }
    // TYPE_PARAMS: emitted here for free-fn / collected-method callers. The
    // impl-method callers (out_type_params != null) filter method- vs impl-level
    // params AFTER lowering and then emit TYPE_PARAMS / IMPL_TYPE_PARAMS /
    // IMPL_TARGET_PATTERN / IS_PUB / WHERE_TYPE_BOUNDS onto this builder
    // themselves, so we hand them the computed set and skip emitting it here.
    if (out_type_params) {
        *out_type_params = std::move(type_params);
    } else if (!type_params.empty()) {
        auto a = fn.array(dk::TYPE_PARAMS);
        for (auto& tp : type_params) a.push_fn_tparam(tp);
    }
    return fn;
}

// Stage E direct-build: builds the struct/datatype's Writ mirror STRAIGHT into
// the program WritCtr via DeclBuilder (no Draft; struct StructDraft is gone)
// and returns a DeclBuilder the caller finalizes (pkg/doc/flags/type_hash) and
// pushes as a StructView. Local validation still uses the full TypeParam /
// lifetime / field sets (kept as locals); only the fields written into the
// mirror are carried. METHODS array is ALWAYS created (even empty) so later
// in-place appends work. Reproduces the former emit_struct_def_direct mapping.
DeclBuilder SemaChecker::lower_struct_def(TinyMapView node) {
    namespace stk = lir_schema::struct_keys;
    auto sname = std::string(str_of(node.get(la::NAME.code)));
    DeclBuilder sd(*cur_prog_, lir_schema::decl::Code::Struct, /*cap=*/40);
    sd.str_always(stk::NAME, sname);
    sd.str(stk::PKG, cur_package_);
    sd.str(stk::VARIANCES, variance_code_(cur_package_, sname));
    if (cur_from_binary_) sd.flag(stk::FROM_BINARY_MODULE, true);
    // Look up in structs_ or datatypes_ — never default-insert via operator[].
    // Use package-aware find helpers so cross-package lowering works.
    auto [spkg_sd, ssi_sd] = find_struct_by_name(sname);
    auto [dpkg_sd, dsi_sd] = find_datatype_by_name(sname);
    SemaStructInfo* sinfo = nullptr;
    if      (ssi_sd) sinfo = ssi_sd;
    else if (dsi_sd) sinfo = dsi_sd;
    else {
        // Fall back to qualified key (cur_package_ set by lower_module_items)
        DefId qkey = type_id(cur_package_, sname);
        auto sit2  = structs_.find(qkey);
        auto doit2 = datatypes_.find(qkey);
        if      (sit2  != structs_.end())   sinfo = &sit2->second;
        else if (doit2 != datatypes_.end()) sinfo = &doit2->second;
        else {
            error(std::format("internal: '{}' not found in collect phase", sname));
            sd.array(stk::METHODS);
            sd.bool_always(stk::IS_DATA_PLAIN, true);
            return sd;
        }
    }
    // Carry source-level `pub` onto the mirror (same rationale as lower_fn's
    // dk::IS_PUB): StructView::is_pub() feeds the --emit-abi spec scoping — a
    // NON-pub type is not consumer-nameable, so its methods and its generic
    // instantiations are spec noise. Read the COLLECT-phase truth (sinfo),
    // not the AST node — lower may receive placeholder/re-lowered nodes
    // without the visibility key. Sparse: set only when true.
    if (sinfo->vis.is_public) sd.flag(stk::IS_PUB, true);
    // ADR 0065 W6: a schema's declaration, its type document's key 11 (mono
    // substitutes a generic instance's field types and folds its code).
    if (sinfo->is_schema && !sinfo->is_schema_enum) {
        std::vector<LSchemaField> sf;
        for (size_t i = 0; i < sinfo->schema_fields.size(); ++i) {
            const bool ret = i < sinfo->schema_retired.size() && sinfo->schema_retired[i];
            const bool dfl = i < sinfo->schema_defaults.size() && !sinfo->schema_defaults[i].empty();
            sf.push_back({std::string(sinfo->schema_fields[i].name), sinfo->schema_keys[i],
                          sinfo->schema_fields[i].type, ret ? 2 : dfl ? 1 : 0,
                          dfl ? sinfo->schema_defaults[i] : std::string()});
        }
        lir_mirror_put_schema(sd, sinfo->schema_type_code, sf);
    }
    for (auto& f : sinfo->fields)   // ADR 0054 D6
        lint_private_iface_(node, narrower_(f.vis, sinfo->vis), "field", sname + "::" + std::string(f.name), f.type);
    lint_private_bounds_(node, sinfo->vis, "struct", sname, sinfo->type_params);
    // Local validation sets (NOT all stored verbatim).
    std::vector<TypeParam>   type_params = sinfo->type_params;
    std::vector<std::string> lifetime_params = sinfo->lifetime_params;
    // Writ / RefRepr: propagate `#[self_describing]` so the Ptr→DstRef
    // canonicalisation in mono_subst can keep `*Self` thin for this struct.
    if (sinfo->self_describing) sd.flag(stk::SELF_DESCRIBING, true);
    // Writ: propagate `#[zone_mut]` so ref_repr_of makes `&mut T` a fat
    // {data, zone} reference carrying its allocator.
    if (sinfo->zone_mut) sd.flag(stk::ZONE_MUT, true);
    if (sinfo->zoned2) sd.flag(stk::ZONED2, true);   // writ: auto-relative pointer fields (RelOffset)
    // RefRepr RelOffset: propagate `#[rel_ptr]` so mlir-gen's ref_repr_of can
    // classify this type as a self-relative pointer (8B offset storage).
    if (sinfo->rel_ptr) sd.flag(stk::REL_PTR, true);
    // writ: propagate `#[borrow_carrying]` so the borrow checker escape-tracks
    // values of this type (WAny) like references.
    if (sinfo->borrow_carrying) sd.flag(stk::BORROW_CARRYING, true);
    // `#[non_null]`: single non-null ptr wrapper → Option<T> NullPtr niche in mlir-gen.
    if (sinfo->non_null) sd.flag(stk::NON_NULL, true);
    // §6.1: propagate union flag so mlir-gen's layout path can branch
    // to max-of-fields aligned to max-alignment.
    if (sinfo->is_union) sd.flag(stk::IS_UNION, true);
    // logos-core 1.5: propagate `#[repr(transparent)]` so mlir-gen's
    // `layout_of` Struct case can collapse to the field's layout.
    if (sinfo->repr_transparent) sd.flag(stk::REPR_TRANSPARENT, true);
    // #123: propagate `#[no_auto_drop]` so mlir-gen's recursive drop walk can
    // refuse to destroy a suppressed FIELD — sema's has_droppable_fields only
    // ever answered for the CONTAINER.
    if (sinfo->no_auto_drop) sd.flag(stk::NO_AUTO_DROP, true);
    // B65: outlives bounds from `struct Foo<'a, 'b: 'a>` + validate names.
    auto lifetime_outlives = read_lifetime_outlives(node);
    // B68.3: also pick up where-clause outlives + type-outlives bounds.
    {
        auto where_outlives = read_lifetime_outlives_from(node, la::WHERE.code);
        for (auto& p : where_outlives) lifetime_outlives.push_back(std::move(p));
        if (node.has_key(la::WHERE)) {
            AnyVal wav = node.get(la::WHERE.code);
            if (!wav.is_null()) {
                auto wmap = map_of(wav);
                if (wmap.has_key(la::ITEMS)) {
                    auto witems = arr_of(wmap.get(la::ITEMS.code));
                    for (uint64_t i = 0; i < witems.size(); ++i) {
                        auto witem = map_of(witems.get(i));
                        if (code_of(witem) != la::TYPE_PARAM) continue;
                        if (!witem.has_key(la::ITEMS)) continue;
                        std::string tname(str_of(witem.get(la::NAME.code)));
                        auto inner = arr_of(witem.get(la::ITEMS.code));
                        TypeParam* target = nullptr;
                        for (auto& tp : type_params)
                            if (tp.name == tname) { target = &tp; break; }
                        if (!target) continue;
                        for (uint64_t j = 0; j < inner.size(); ++j) {
                            auto inode = map_of(inner.get(j));
                            if (code_of(inode) != la::LIFETIME_PARAM) continue;
                            target->lifetime_outlives.push_back(
                                std::string(str_of(inode.get(la::NAME.code))));
                        }
                    }
                }
            }
        }
    }
    {
        std::unordered_set<std::string> declared(lifetime_params.begin(),
                                                 lifetime_params.end());
        auto known = [&](std::string_view lt) {
            if (lt.empty()) return true;
            if (lt == "'static" || lt == "static") return true;
            return declared.count(std::string(lt)) > 0;
        };
        for (auto& [lng, sht] : lifetime_outlives) {
            if (!known(lng))
                error(std::format("struct '{}': use of undeclared lifetime name '{}' in outlives clause",
                                  sname, lng));
            if (!known(sht))
                error(std::format("struct '{}': use of undeclared lifetime name '{}' in outlives clause",
                                  sname, sht));
        }
        for (auto& tp : type_params) {
            for (auto& lt : tp.lifetime_outlives) {
                if (!known(lt))
                    error(std::format("struct '{}': use of undeclared lifetime name '{}' in `{}: {}` bound",
                                      sname, lt, tp.name, lt));
            }
        }
    }
    push_type_params(type_params);
    // Type-param uniqueness (closes B-gn-01)
    check_unique_names(type_params,
                       [](auto& tp) -> std::string_view { return tp.name; },
                       "type parameter", "struct " + sname);
    // Lifetime-param uniqueness (closes B-gn-02)
    check_unique_names(lifetime_params,
                       [](auto& lt) -> std::string_view { return lt; },
                       "lifetime parameter", "struct " + sname);
    // ── Write the mirror arrays now that validation locals are built. ──
    if (!type_params.empty()) {
        auto ta = sd.array(stk::TYPE_PARAMS);
        for (auto& tp : type_params) ta.push_fn_tparam(tp);
    }
    if (!lifetime_params.empty()) {
        auto la_ = sd.array(stk::LIFETIME_PARAMS);
        for (auto& s : lifetime_params) la_.push_str(s);
    }
    if (!lifetime_outlives.empty()) {
        auto lo = sd.array(stk::LIFETIME_OUTLIVES);
        for (auto& pr : lifetime_outlives) { lo.push_str(pr.first); lo.push_str(pr.second); }
    }
    // Fields (collect into locals first for the uniqueness check, then write).
    std::vector<lir::LField> fields;
    for (auto& f : sinfo->fields)
        fields.push_back({std::string(f.name), f.type, f.is_variadic, f.doc, !f.vis.is_public, f.vis.scope});
    // Field-name uniqueness (closes B-it-03)
    check_unique_names(fields,
                       [](auto& f) -> std::string_view { return f.name; },
                       "field", "struct " + sname);

    // ── FIELD TYPES vs THE STRUCT'S OWN `<'a>` (E0261) ──────────────────────
    // The outlives-clause walk above checks `struct W<'a, 'b: 'z>`; the
    // lifetimes written in the FIELD TYPES were checked by nobody, so
    // `struct W<'b> { data: &'a i64 }` compiled with `'a` declared nowhere.
    // The rule and its exemptions are `compute_fn_lifetime_outlives`' — ONE
    // notion of "a lifetime name that is in scope", not a second spelling of
    // it — and the nesting is the same walk: struct/enum lifetime args, tuple
    // elements, slice and array elements, pointer and reference pointees.
    // ⚠ STILL NOT THE WHOLE SITE SET: enum PAYLOADS, `static` declarations and
    // a TRAIT declaration's method signatures remain unchecked.
    {
        std::unordered_set<std::string> declared_(lifetime_params.begin(),
                                                  lifetime_params.end());
        auto known_ = [&](std::string_view lt) {
            if (lt.empty()) return true;
            if (lt == "'static" || lt == "static") return true;
            // `'_` is the placeholder and is always in scope, exactly as at the
            // fn site. MEASURED 2026-08-30: removing this exemption refuses
            // `struct W { data: &'_ i64 }` — which compiles today — and buys
            // ZERO ledger rows, on the ledger, the legal corpus, the 1028
            // `-L bc -L fail` fixtures and all four stdlib layers alike.
            if (lt == "'_" || lt == "_") return true;
            return declared_.count(std::string(lt)) > 0;
        };
        std::vector<std::string> seen_;
        auto walk_lts_ = [&](TypeRef t, auto& rec) -> void {
            if (!t) return;
            auto k = t.kind();
            if (k == LogosType::Kind::Ref || k == LogosType::Kind::MutRef) {
                if (!t.lifetime().empty()) seen_.emplace_back(t.lifetime());
                rec(t.pointee(), rec); return;
            }
            if (k == LogosType::Kind::Struct || k == LogosType::Kind::ZonedStruct ||
                k == LogosType::Kind::Enum) {
                for (auto& lt : t.lifetime_args()) seen_.emplace_back(lt);
                for (auto a : t.type_args()) rec(a, rec); return;
            }
            if (k == LogosType::Kind::Tuple) {
                for (auto e2 : t.tuple_elems()) rec(e2, rec); return;
            }
            if (k == LogosType::Kind::UnsizedSlice || k == LogosType::Kind::Array) {
                rec(t.elem(), rec); return;
            }
            if (k == LogosType::Kind::Ptr) { rec(t.pointee(), rec); return; }
        };
        for (auto& f : fields) walk_lts_(f.type, walk_lts_);
        for (auto& lt : seen_)
            if (!known_(lt))
                error(std::format("struct '{}': use of undeclared lifetime name '{}'",
                                  sname, lt));
    }
    // ── ELIDED REFERENCE LIFETIME IN A FIELD (E0106) ────────────────────────
    // A field has no signature to borrow a lifetime from, so rustc refuses
    // `struct S { p: &i64 }` — "missing lifetime specifier". Logos admitted it
    // and gave each such field a HIDDEN region that made no claim, so a body
    // storing one hidden region into another was never judged (#465). WRITTEN
    // elision only, read off the AST: a fn-pointer type opens its own elision
    // scope and is not one (`ast_elided_ref_` stops there).
    if (node.has_key(la::FIELDS)) {
        auto fnodes = arr_of(node.get(la::FIELDS.code));
        for (uint64_t i = 0; i < fnodes.size(); ++i) {
            auto fnode = map_of(fnodes.get(i));
            if (code_of(fnode) != la::FIELD_DEF || !fnode.has_key(la::TYPE)) continue;
            if (!ast_elided_ref_(map_of(fnode.get(la::TYPE.code)))) continue;
            error(std::format("struct '{}': missing lifetime specifier (E0106) in field '{}' — "
                              "declare a lifetime on the struct and name it, e.g. "
                              "`struct {}<'a> {{ {}: &'a ... }}`",
                              sname, str_of(fnode.get(la::NAME.code)), sname,
                              str_of(fnode.get(la::NAME.code))));
        }
    }
    // The same rule for a lifetime-carrying ADT written WITHOUT its lifetime
    // arguments (`b: B` where `struct B<'a>`): rustc says E0106 for it too, and
    // the region it hides is exactly as unclaimed as a hidden `&`'s.
    {
        using K = LogosType::Kind;
        auto walk_ = [&](TypeRef t, const std::string& fname, auto& rec) -> bool {
            if (!t) return false;
            auto k = t.kind();
            if (k == K::Struct || k == K::ZonedStruct || k == K::Enum) {
                if (t.lifetime_args().size() < decl_lt_arity_(t)) {
                    error(std::format("struct '{}': missing lifetime specifier (E0106) in field '{}' — "
                                      "'{}' takes {} lifetime argument(s); declare a lifetime on the "
                                      "struct and pass it, e.g. `{}<'a>`",
                                      sname, fname, type_display(t, true), decl_lt_arity_(t),
                                      type_display(t, true)));
                    return true;
                }
                for (auto a : t.type_args()) if (rec(a, fname, rec)) return true;
                return false;
            }
            if (k == K::Ref || k == K::MutRef || k == K::Ptr) return rec(t.pointee(), fname, rec);
            if (k == K::Tuple) {
                for (auto e2 : t.tuple_elems()) if (rec(e2, fname, rec)) return true;
                return false;
            }
            if (k == K::UnsizedSlice || k == K::Array) return rec(t.elem(), fname, rec);
            return false;
        };
        for (auto& f : fields) walk_(f.type, f.name, walk_);
    }
    if (!fields.empty()) {
        auto fa = sd.array(stk::FIELDS);
        for (auto& f : fields) fa.push_field(f);
    }
    // METHODS array ALWAYS created (even empty) so in-place appends work later.
    auto ma = sd.array(stk::METHODS);
    if (node.has_key(la::ITEMS)) {
        namespace dk = lir_schema::decl_keys;
        auto methods = arr_of(node.get(la::ITEMS.code));
        // Phase A.2: doc-comments in the method stream prime pending_doc_
        // for the next lower_fn invocation.
        pending_doc_.clear();
        // For a GENERIC struct, inline body methods must be lowered with the
        // same generic context an `impl<T> Struct<T>` block establishes
        // (lower_impl): `Self` bound to the generic self-type and the struct's
        // type params recorded as the method's IMPL_TYPE_PARAMS / target
        // pattern. Without it, `-> Self` stays the literal template type
        // `Struct<T...>` and mono never substitutes it at instantiation, so a
        // call like `Pair::<i32,i32>::make(..)` fails with
        // "expected Pair<i32,i32>, got Pair<A,B>". Non-generic structs keep the
        // simple path (lower_fn emits the method's own TYPE_PARAMS directly).
        const bool struct_is_generic = !type_params.empty();
        bool had_self = current_type_params_.count("Self") > 0;
        TypeRef saved_self = had_self ? current_type_params_["Self"] : nullptr;
        std::vector<TypeParam> saved_impl_tps = impl_type_params_;
        TypeRef struct_self = nullptr;
        if (struct_is_generic) {
            std::vector<TypeRef> tv_args;
            tv_args.reserve(type_params.size());
            for (auto& tp : type_params) tv_args.push_back(make_typevar(tp.name));
            struct_self = make_generic_struct(
                sname, std::move(tv_args),
                std::vector<std::string>(lifetime_params), cur_package_);
            current_type_params_["Self"] = struct_self;
            impl_type_params_ = type_params;
        }
        for (uint64_t m = 0; m < methods.size(); ++m) {
            auto method = map_of(methods.get(m));
            if (try_append_doc(pending_doc_, method)) continue;
            int32_t mc = code_of(method);
            if (mc != la::FN && mc != la::STATIC_FN) continue;
            if (!struct_is_generic) {
                auto mfn = lower_fn(method, concrete_struct_name(make_struct_type(sname, cur_package_)));
                ma.push_ref(mfn.view<lir_view::FunctionView>().self.addr());
                continue;
            }
            // Generic: mirror lower_impl's struct-template method handling.
            std::vector<TypeParam> mtps;
            auto mfn = lower_fn(method, sname, &mtps);
            // Drop struct-level params (mono re-injects them); keep method-level.
            auto struct_tps = split_inherited_tparams_(mtps, type_params);
            if (!mtps.empty()) {
                auto a = mfn.array(dk::TYPE_PARAMS);
                for (auto& tp : mtps) a.push_fn_tparam(tp);
            }
            // Struct-level params (with bounds) so mono can gate + re-inject them.
            {
                auto a = mfn.array(dk::IMPL_TYPE_PARAMS);
                for (auto& tp : struct_tps) a.push_fn_tparam(tp);
            }
            mfn.type(dk::IMPL_TARGET_PATTERN, struct_self);
            ma.push_ref(mfn.view<lir_view::FunctionView>().self.addr());
        }
        if (struct_is_generic) {
            if (had_self) current_type_params_["Self"] = saved_self;
            else current_type_params_.erase("Self");
            impl_type_params_ = std::move(saved_impl_tps);
        }
        pending_doc_.clear();
    }
    // is_data_plain defaults true → ALWAYS stored (reader distinguishes false
    // from absent). The caller may overwrite for datatypes.
    sd.bool_always(stk::IS_DATA_PLAIN, true);
    pop_type_params(type_params);
    return sd;
}

// Stage E direct-build: builds the enum's Writ mirror STRAIGHT into the
// program WritCtr via DeclBuilder (no Draft; struct LEnumDef + EnumDraft are
// gone), consumes the pending doc-comment, and returns an EnumView the caller
// pushes. Local validation still uses the full TypeParam set (`tparams`); only
// the fields READ post-construction (name/is_variadic) are stored in the mirror.
lir_view::EnumView SemaChecker::lower_enum_def(TinyMapView node) {
    namespace dk = lir_schema::decl_keys;
    namespace vk = lir_schema::variant_keys;
    namespace tpk = lir_schema::enum_tparam_keys;
    auto ename = std::string(str_of(node.get(la::NAME.code)));
    // Stage E direct-build: NAME always; the rest is added below as it's read.
    DeclBuilder ed(*cur_prog_, lir_schema::decl::Code::Enum, /*cap=*/18);
    ed.str_always(dk::NAME, ename);
    if (!cur_package_.empty()) ed.str(dk::PKG, cur_package_);
    ed.str(dk::VARIANCES, variance_code_(cur_package_, ename));
    // Local TypeParam set for validation (outlives/uniqueness) — NOT stored.
    std::vector<TypeParam> tparams;
    std::vector<std::string> lifetime_params;
    std::vector<std::pair<std::string, std::string>> lifetime_outlives;
    auto [epkg_led, esi_led] = find_enum_by_name(ename);
    auto eit_led = esi_led ? enums_.find(type_id(epkg_led, ename)) : enums_.end();
    if (eit_led == enums_.end()) eit_led = enums_.find(type_id({}, ename));   // the root's
    if (eit_led == enums_.end()) {
        error(std::format("internal: enum '{}' not found in lower_enum_def", ename));
        ed.str(dk::DOC, take_pending_doc());
        return ed.view<lir_view::EnumView>();
    }
    auto& einfo = eit_led->second;
    // Source-level `pub` → mirror from the COLLECT-phase truth (same as
    // lower_struct_def): feeds the --emit-abi private-type spec scoping.
    if (einfo.vis.is_public) ed.flag(dk::IS_PUB, true);
    for (auto& v : einfo.variants)   // ADR 0054 D6
        for (size_t i = 0; i < v.payload_types.size(); ++i)
            lint_private_iface_(node, einfo.vis, "field", std::format("{}::{}::{}", ename, v.name,
                                i < v.payload_field_names.size() ? v.payload_field_names[i] : std::to_string(i)),
                                v.payload_types[i]);
    lint_private_bounds_(node, einfo.vis, "enum", ename, einfo.type_params);
    tparams = einfo.type_params;
    if (einfo.backing_type)  ed.type(dk::BACKING_TYPE, einfo.backing_type);
    if (einfo.zoned2)          ed.flag(dk::ZONED2, true);   // F3: niche enum's Ref arm self-relative at-rest
    if (einfo.borrow_carrying) ed.flag(dk::BORROW_CARRYING, true);   // WAny: escape-tracked value
    // B65: capture outlives bounds. Enum lifetime_params lives on einfo;
    // outlives bounds re-read from the node.
    lifetime_params = einfo.lifetime_params;
    lifetime_outlives = read_lifetime_outlives(node);
    // B68.3: also pick up where-clause outlives + type-outlives.
    {
        auto where_outlives = read_lifetime_outlives_from(node, la::WHERE.code);
        for (auto& p : where_outlives) lifetime_outlives.push_back(std::move(p));
        if (node.has_key(la::WHERE)) {
            AnyVal wav = node.get(la::WHERE.code);
            if (!wav.is_null()) {
                auto wmap = map_of(wav);
                if (wmap.has_key(la::ITEMS)) {
                    auto witems = arr_of(wmap.get(la::ITEMS.code));
                    for (uint64_t i = 0; i < witems.size(); ++i) {
                        auto witem = map_of(witems.get(i));
                        if (code_of(witem) != la::TYPE_PARAM) continue;
                        if (!witem.has_key(la::ITEMS)) continue;
                        std::string tname(str_of(witem.get(la::NAME.code)));
                        auto inner = arr_of(witem.get(la::ITEMS.code));
                        TypeParam* target = nullptr;
                        for (auto& tp : tparams)
                            if (tp.name == tname) { target = &tp; break; }
                        if (!target) continue;
                        for (uint64_t j = 0; j < inner.size(); ++j) {
                            auto inode = map_of(inner.get(j));
                            if (code_of(inode) != la::LIFETIME_PARAM) continue;
                            target->lifetime_outlives.push_back(
                                std::string(str_of(inode.get(la::NAME.code))));
                        }
                    }
                }
            }
        }
    }
    {
        std::unordered_set<std::string> declared(lifetime_params.begin(),
                                                 lifetime_params.end());
        auto known = [&](std::string_view lt) {
            if (lt.empty()) return true;
            if (lt == "'static" || lt == "static") return true;
            return declared.count(std::string(lt)) > 0;
        };
        for (auto& [lng, sht] : lifetime_outlives) {
            if (!known(lng))
                error(std::format("enum '{}': use of undeclared lifetime name '{}' in outlives clause",
                                  ename, lng));
            if (!known(sht))
                error(std::format("enum '{}': use of undeclared lifetime name '{}' in outlives clause",
                                  ename, sht));
        }
        for (auto& tp : tparams) {
            for (auto& lt : tp.lifetime_outlives) {
                if (!known(lt))
                    error(std::format("enum '{}': use of undeclared lifetime name '{}' in `{}: {}` bound",
                                      ename, lt, tp.name, lt));
            }
        }
        // ── VARIANT PAYLOAD TYPES vs THE ENUM'S OWN `<'a>` (E0261) ──────────
        // The enum-PAYLOAD half of the site set that lower_struct_def's field
        // walk named as its own remainder. Same rule, same exemptions, same
        // walk as the struct twin above; measurement in src/compiler/PROBES.md
        // under `ltenumpld` (2026-08-31).
        {
            auto known_p = [&](std::string_view lt) {
                if (lt.empty()) return true;
                if (lt == "'static" || lt == "static") return true;
                if (lt == "'_" || lt == "_") return true;
                return declared.count(std::string(lt)) > 0;
            };
            std::vector<std::string> seen_p;
            auto walk_p = [&](TypeRef t, auto& rec) -> void {
                if (!t) return;
                auto k = t.kind();
                if (k == LogosType::Kind::Ref || k == LogosType::Kind::MutRef) {
                    if (!t.lifetime().empty()) seen_p.emplace_back(t.lifetime());
                    rec(t.pointee(), rec); return;
                }
                if (k == LogosType::Kind::Struct || k == LogosType::Kind::ZonedStruct ||
                    k == LogosType::Kind::Enum) {
                    for (auto& lt : t.lifetime_args()) seen_p.emplace_back(lt);
                    for (auto a : t.type_args()) rec(a, rec); return;
                }
                if (k == LogosType::Kind::Tuple) {
                    for (auto e2 : t.tuple_elems()) rec(e2, rec); return;
                }
                if (k == LogosType::Kind::UnsizedSlice || k == LogosType::Kind::Array) {
                    rec(t.elem(), rec); return;
                }
                if (k == LogosType::Kind::Ptr) { rec(t.pointee(), rec); return; }
            };
            for (auto& v : einfo.variants)
                for (auto t : v.payload_types) walk_p(t, walk_p);
            for (auto& lt : seen_p)
                if (!known_p(lt))
                    error(std::format("enum '{}': use of undeclared lifetime name '{}'",
                                      ename, lt));
            // E0106 for a lifetime-carrying ADT named without its lifetime
            // arguments in a payload — the struct field rule's twin (#465).
            using K = LogosType::Kind;
            auto bare_ = [&](TypeRef t, auto& rec) -> bool {
                if (!t) return false;
                auto k = t.kind();
                if (k == K::Struct || k == K::ZonedStruct || k == K::Enum) {
                    if (t.lifetime_args().size() < decl_lt_arity_(t)) {
                        error(std::format("enum '{}': missing lifetime specifier (E0106) — '{}' takes {} "
                                          "lifetime argument(s); declare a lifetime on the enum and pass it",
                                          ename, type_display(t, true), decl_lt_arity_(t)));
                        return true;
                    }
                    for (auto a : t.type_args()) if (rec(a, rec)) return true;
                    return false;
                }
                if (k == K::Ref || k == K::MutRef || k == K::Ptr) return rec(t.pointee(), rec);
                if (k == K::Tuple) { for (auto e2 : t.tuple_elems()) if (rec(e2, rec)) return true; return false; }
                if (k == K::UnsizedSlice || k == K::Array) return rec(t.elem(), rec);
                return false;
            };
            for (auto& v : einfo.variants)
                for (auto t : v.payload_types) if (bare_(t, bare_)) break;
        }
    }
    // Type-param uniqueness on enum (B-gn-01 family)
    check_unique_names(tparams,
                       [](auto& tp) -> std::string_view { return tp.name; },
                       "type parameter", "enum " + ename);
    // Variant-name uniqueness (closes B-it-04)
    check_unique_names(einfo.variants,
                       [](auto& v) -> std::string_view { return v.name; },
                       "variant", "enum " + ename);
    // VARIANTS array of variant sub-maps (direct-build, mirrors variant_av).
    if (!einfo.variants.empty()) {
        auto va = ed.array(dk::VARIANTS);
        for (auto& v : einfo.variants) {
            auto vb = va.submap(lir_schema::stmt::Count + 3, /*cap=*/8);
            vb.str_always(vk::V_NAME, v.name);
            vb.i64(vk::V_DISC, v.value);
            if (!v.payload_types.empty()) {
                auto pa = vb.array(vk::V_PAYLOAD_TYPES);
                for (auto t : v.payload_types) pa.push_type(t);
            }
            if (v.is_variadic) vb.flag(vk::V_IS_VARIADIC, true);
            if (!v.payload_field_names.empty()) {
                auto na = vb.array(vk::V_FIELD_NAMES);
                for (auto& n : v.payload_field_names) na.push_str(n);
            }
        }
    }
    // TYPE_PARAMS array of enum-tparam sub-maps. Carry only the fields READ
    // post-construction (name + is_variadic); bounds/const/default are not
    // read for enums (mirrors enum_tparam_av).
    // The declared lifetime parameters: the borrow checker lays a payload's
    // regions out by these names, as it does a struct's fields (#465).
    if (!lifetime_params.empty()) {
        auto la_ = ed.array(dk::LIFETIME_PARAMS);
        for (auto& lp : lifetime_params) la_.push_str(lp);
    }
    if (!tparams.empty()) {
        auto ta = ed.array(dk::TYPE_PARAMS);
        for (auto& tp : tparams) {
            auto tb = ta.submap(lir_schema::stmt::Count + 4, /*cap=*/4);
            tb.str_always(tpk::TP_NAME, tp.name);
            if (tp.is_variadic) tb.flag(tpk::TP_IS_VARIADIC, true);
            if (!tp.bounds.empty()) {
                auto ba = tb.array(tpk::TP_BOUNDS);
                for (auto& b : tp.bounds) ba.push_tbound(b);
            }
        }
    }
    ed.str(dk::DOC, take_pending_doc());
    return ed.view<lir_view::EnumView>();
}


std::string SemaChecker::const_init_refusal_(bool is_static, std::string_view name) {
    return std::format("{} '{}': initializer must be a literal expression, simple arithmetic over literals, "
                       "or an explicit `metacall <fn>(...)` (a bare fn call would otherwise silently inline "
                       "at every read site, not produce a compile-time constant)",
                       is_static ? "static" : "const", name);
}

// Search a lowered initializer: `at(expr node, kind)` answers 1 (found), 0 (look
// inside), -1 (not inside). Types and symbols are not searched.
template <class At>
static bool lowered_find_(AnyVal av, MemHolder* h, const At& at, int depth = 0) {
    namespace ws = writ::schema;
    const uint8_t* p = av.is_ref() && depth < 64 ? av.resolve() : nullptr;
    if (!p) return false;
    const uint64_t tc = writ::TypeTag::read_before(p).type_code();
    if (tc == writ::type_hash::Array) {
        ArrayView a(av, h);
        for (uint64_t i = 0; i < a.size(); ++i)
            if (lowered_find_(a.get(i), h, at, depth + 1)) return true;
        return false;
    }
    if (tc != writ::type_hash::TinyObjectMap) return false;
    auto* m = reinterpret_cast<const writ::TinyObjectMap*>(p);
    const uint64_t sc = m->schema_type_code(), cat = ws::category_of(sc);
    if (cat == ws::CAT_TYPE || cat == ws::CAT_TYPE_IMPORT || cat == ws::CAT_SYMBOLS) return false;
    if (cat == ws::CAT_LIR_EXPR)
        if (int r = at(p, lir_schema::expr::Code(ws::variant_of(sc)))) return r > 0;
    for (uint8_t k = 0; k < writ::TinyObjectMap::MAX_KEYS; ++k)
        if (lowered_find_(m->get(k), h, at, depth + 1)) return true;
    return false;
}

static bool is_call_code_(lir_schema::expr::Code k) {
    using EC = lir_schema::expr::Code;
    return k == EC::Call || k == EC::MethodCall || k == EC::FnPtrCall || k == EC::ClosureCall || k == EC::FormatCall;
}

// A value with an `UnsafeCell` in its own bytes (not behind a pointer): rustc's
// `!Freeze`, whose temporary a static or const may not borrow (E0492).
bool SemaChecker::interior_mutable_(TypeRef t, int depth) {
    using K = LogosType::Kind;
    if (!t || depth > 32) return false;
    switch (t.kind()) {
        case K::Array: return interior_mutable_(t.elem(), depth + 1);
        case K::Tuple:
            for (auto e : t.tuple_elems()) if (interior_mutable_(e, depth + 1)) return true;
            return false;
        case K::Struct: case K::ZonedStruct: {
            if (type_is_lang_item_exact(t, "unsafe_cell")) return true;
            auto* si = get_struct_si(t);
            if (!si) return false;
            SemaSubst sub;
            auto args = t.type_args();
            for (size_t j = 0; j < std::min(args.size(), si->type_params.size()); ++j) sub[si->type_params[j].name] = args[j];
            for (auto& f : si->fields)
                if (interior_mutable_(sub.empty() || !f.type ? f.type : subst_type_sema(f.type, sub), depth + 1)) return true;
            return false;
        }
        case K::Enum: {
            auto* ei = get_enum_si(t);
            if (!ei) return false;
            SemaSubst sub;
            auto args = t.type_args();
            for (size_t j = 0; j < std::min(args.size(), ei->type_params.size()); ++j) sub[ei->type_params[j].name] = args[j];
            for (auto& v : ei->variants)
                for (auto pt : v.payload_types)
                    if (interior_mutable_(sub.empty() || !pt ? pt : subst_type_sema(pt, sub), depth + 1)) return true;
            return false;
        }
        default: return false;
    }
}

// A2: a value a metacall can freeze as its bytes — nothing in its own bytes points
// anywhere (a pointer, reference, fn pointer or trait object would point into the
// compile-time JIT). Scalars, and arrays / tuples / structs / enums of them.
bool SemaChecker::frozen_layout_ok_(TypeRef t, int depth) {
    using K = LogosType::Kind;
    if (!t || depth > 32) return false;
    switch (t.kind()) {
        case K::Void: case K::Bool:
        case K::I8: case K::I16: case K::I24: case K::I32: case K::I56: case K::I64: case K::I128:
        case K::U8: case K::U16: case K::U24: case K::U32: case K::U56: case K::U64: case K::U128:
        case K::F32: case K::F64:
        case K::Usize: case K::Isize: case K::Char:
            return true;
        case K::Array: return frozen_layout_ok_(t.elem(), depth + 1);
        case K::Tuple:
            for (auto e : t.tuple_elems()) if (!frozen_layout_ok_(e, depth + 1)) return false;
            return true;
        case K::Struct: {
            auto* si = get_struct_si(t);
            if (!si || !type_is_concrete(t)) return false;
            SemaSubst sub;
            auto args = t.type_args();
            for (size_t j = 0; j < std::min(args.size(), si->type_params.size()); ++j) sub[si->type_params[j].name] = args[j];
            for (auto& f : si->fields)
                if (!frozen_layout_ok_(sub.empty() || !f.type ? f.type : subst_type_sema(f.type, sub), depth + 1)) return false;
            return true;
        }
        case K::Enum: {
            auto* ei = get_enum_si(t);
            if (!ei || !type_is_concrete(t)) return false;
            SemaSubst sub;
            auto args = t.type_args();
            for (size_t j = 0; j < std::min(args.size(), ei->type_params.size()); ++j) sub[ei->type_params[j].name] = args[j];
            for (auto& v : ei->variants)
                for (auto pt : v.payload_types)
                    if (!frozen_layout_ok_(sub.empty() || !pt ? pt : subst_type_sema(pt, sub), depth + 1)) return false;
            return true;
        }
        default: return false;
    }
}

std::pair<DeclBuilder, lir_view::ExprRef>
SemaChecker::lower_const_def(TinyMapView node) {
    namespace dk = lir_schema::decl_keys;
    auto name = std::string(str_of(node.get(la::NAME.code)));
    const bool is_static = code_of(node) == la::STATIC_DEF;
    // Diagnostics name the const and its line, not the last fn lowered.
    const auto saved_ctx = ctx_; const auto saved_line = node_line_;
    struct CtxGuard_ { std::string& c; decltype(node_line_)& l; std::string sc; decltype(node_line_) sl;
                       ~CtxGuard_() { c = sc; l = sl; } } ctx_guard_{ctx_, node_line_, saved_ctx, saved_line};
    ctx_ = std::format("{} {}", is_static ? "static" : "const", name);
    node_line_ = get_line(node);
    DeclBuilder lc(*cur_prog_, lir_schema::decl::Code::Const, /*cap=*/12);
    lc.str_always(dk::NAME, name);
    // G156-1: package-scoped consts — carry the owning package so mlir_gen keys
    // its const table by (pkg, name) and same-name cross-package consts coexist.
    if (!cur_package_.empty()) lc.str(dk::PKG, cur_package_);
    // Look up the const's own type under its package-qualified key (matches
    // collect_const's registration); a same-name const in another package has a
    // distinct key and no longer overwrites this one.
    auto cit = module_consts_.find(sema_key(cur_package_, name));
    TypeRef lc_type = (cit != module_consts_.end()) ? cit->second : error_t();
    lc.type(dk::TYPE_REF, lc_type);
    lint_private_iface_(node, read_vis(node), code_of(node) == la::STATIC_DEF ? "static" : "constant", name, lc_type);
    lir_view::ExprRef lc_value;
    // Const arrays/tuples: mlir-gen's EVarRef-for-const path re-
    // evaluates the const's value at each use-site, so a literal like
    // `["a", "b"]` materialises a fresh on-stack array each access.
    // Functionally correct as long as the const is only read from
    // ordinary (non-metaprog-AST) code; metaprog handlers walk the
    // AST, not the runtime value, so they're unaffected. Real rodata-
    // global lowering would optimise this but isn't required.
    // For generic consts, push the const's type-params so any `<type:T>`
    // inside the value AST resolves to the param TypeVar (not an unbound
    // name).  The actual concrete instantiations happen per use-site via
    // resolve_wstatic_value; this lowering only needs the names in scope so
    // diagnostics see them as type-params instead of bogus unknowns.
    auto git = generic_consts_.find(name);
    std::vector<std::string> pushed_params;
    if (git != generic_consts_.end()) {
        for (auto& tp : git->second.type_params) {
            if (current_type_params_.count(tp.name)) continue;
            current_type_params_[tp.name] = make_typevar(tp.name);
            pushed_params.push_back(tp.name);
        }
    }
    if (node.has_key(la::VALUE)) {
        // The declared type hints the initializer as a `let` annotation does.
        const bool hint = lc_type && TypeRef(lc_type).kind() != LogosType::Kind::Error && type_is_concrete(lc_type);
        const uint64_t metacalls_before = metacalls_lowered_;
        lc_value = lower_expr_expecting(map_of(node.get(la::VALUE.code)), hint ? lc_type : TypeRef(nullptr));
        // An unsuffixed literal initializer takes the declared type (C-INF: no
        // `{integer}` reaches codegen, which re-evaluates it at each use).
        if (lc_value && lc_type && TypeRef(lc_type).kind() != LogosType::Kind::Error) {
            stamp_literal_tree_(expr_ref_of(lc_value), lc_type);
            // ... and must fit it (`const K: u8 = 300;`: literal out of range).
            lit_fit_check_(expr_ref_of(lc_value), lc_type, std::format("const '{}'", name),
                           LogosType::Kind::Void, /*literal_word=*/true);
        }
        // B-ca-02: typecheck initializer against declared const type at sema
        // so the diagnostic surfaces here rather than at MLIR-verifier time.
        // Every initializer meets its declared type through expect_type, the
        // coercion site rustc makes it: a compatible `&D` under `&dyn Tr` still
        // needs its unsize node (no node: an 8-byte pointer read as a pair).
        if (lc_type && lc_value && expr_type(lc_value) &&
            TypeRef(lc_type).kind() != LogosType::Kind::Error &&
            TypeRef(expr_type(lc_value)).kind() != LogosType::Kind::Error) {
            // WritStatic special-case: literal evaluates to WStaticLit,
            // which is treated as compatible with WritStatic at higher level.
            bool hs_ok = TypeRef(lc_type).kind() == LogosType::Kind::Struct &&
                         is_writ_static(lc_type) &&
                         TypeRef(expr_type(lc_value)).kind() == LogosType::Kind::WStaticLit;
            if (!hs_ok)
                expect_type(lc_value, lc_type, CoercePos::ConstInit,
                            std::format("{} '{}': initializer type mismatch —", is_static ? "static" : "const", name));
        }
        // B-ca-03: a const's initializer is evaluated again at every read, so one
        // that runs code (a fn, not a constructor) is refused; `metacall` runs it
        // once, at compile time. A static's runs once, at startup.
        if (lc_value) {
            using EC = lir_schema::expr::Code;
            const auto vr = expr_ref_of(lc_value);
            AnyVal root;
            root.set_ref(vr.addr());
            // A closure literal's body runs when it is called, not here; a
            // `metacall`'s call is spliced to its literal before the final pass.
            // A2: such an initializer is a const context — what runs code is evaluated
            // at compile time, as `metacall (e)`: the largest operand whose value a
            // metacall returns (a scalar, a str, a value without pointers), under the
            // borrows and constructors written around it (`&mk(7)`, `Some(&f(1))`: the
            // borrowed value, borrowed at each read as a literal's is). A generic const
            // has no one value to compute.
            // An index runs code too: its bounds check may fail, an error of the const's evaluation (Rust).
            if (!is_static && metacalls_lowered_ == metacalls_before && lowered_find_(root, holder_, [](const uint8_t*, EC k) {
                    return is_call_code_(k) || k == EC::IndexRead ? 1 : k == EC::ClosureBox ? -1 : 0; })) {
                if (git != generic_consts_.end()) {
                    error(const_init_refusal_(false, name));
                } else {
                    const std::string what = std::format("const '{}'", name);
                    auto pointee_of = [](TypeRef t) {
                        return t && t.kind() == LogosType::Kind::Ref ? t.pointee() : TypeRef(nullptr); };
                    auto value_ok = [&](TypeRef t) {
                        return t && (frozen_layout_ok_(t) || metacall_scalar_ret_(t)); };
                    std::function<void(TinyMapView, TypeRef, int)> freeze;
                    // The operands of `n` (through an argument-list map, which is no expression).
                    std::function<void(TinyMapView, int)> descend = [&](TinyMapView n, int d) {
                        const uint64_t bm = n.bitmap();
                        for (uint8_t key = 0; key < writ::TinyObjectMap::MAX_KEYS; ++key) {
                            if (!(bm & (1ULL << key)) || key == la::CODE.code) continue;
                            AnyVal av = n.get(key);
                            const uint8_t* pv = av.is_pointer() ? av.resolve() : nullptr;
                            if (!pv) continue;
                            const uint64_t tc = writ::TypeTag::read_before(pv).type_code();
                            auto child = [&](TinyMapView m) {
                                if (m.is_null()) return;
                                if (code_of(m) == la::FIELD_INIT && m.has_key(la::VALUE)) m = map_of(m.get(la::VALUE.code));
                                if (!m.has_key(la::CODE)) { if (d < 32) descend(m, d + 1); }
                                else freeze(m, TypeRef(nullptr), d + 1);
                            };
                            if (tc == writ::type_hash::TinyObjectMap) child(map_of(av));
                            else if (tc == writ::type_hash::Array) {
                                auto arr = arr_of(av);
                                for (uint64_t i = 0; i < arr.size(); ++i) child(map_of(arr.get(i)));
                            }
                        }
                    };
                    freeze = [&](TinyMapView n, TypeRef et, int d) {
                        if (n.is_null() || !ast_has_call(n, /*index_too=*/true)) return;
                        const int32_t c = code_of(n);
                        const std::string_view op = c == la::UNARY && n.has_key(la::OP) ? str_of(n.get(la::OP.code)) : "";
                        if (d < 32 && (c == la::PAREN_EXPR || op == "&" || op == "&&") && n.has_key(la::VALUE)) {
                            for (size_t k = 0; k < op.size(); ++k) et = pointee_of(et);
                            freeze(map_of(n.get(la::VALUE.code)), et, d + 1);
                            return;
                        }
                        auto le = et ? lower_expr_expecting(n, et) : lower_expr(n);
                        const TypeRef rt = le ? TypeRef(expr_type(le)) : TypeRef(nullptr);
                        // A constructor of a value that holds a pointer: its operands run the code.
                        if (value_ok(rt) || !le || is_call_code_(expr_ref_of(le).kind()) || d >= 32) {
                            (void)lower_metacall(n, what, et);
                            return;
                        }
                        descend(n, d);
                    };
                    freeze(map_of(node.get(la::VALUE.code)), hint ? lc_type : TypeRef(nullptr), 0);
                }
            }
            // E0492: what the value borrows lives as long as the item, and a
            // shared borrow of an interior-mutable temporary would be a
            // mutable global behind `&`. A call's argument is not extended.
            const auto* pool = cur_prog_->type_pool.impl();
            if (lowered_find_(root, holder_, [&](const uint8_t* p, EC k) {
                    if (is_call_code_(k) || k == EC::ClosureBox) return -1;
                    if (k != EC::AddrOfTemp) return 0;
                    lir_view::EAddrOfTempView b{lir_view::ExprRef(vr.arena(), p)};
                    return !b.is_mut() && interior_mutable_(b.inner().type(pool)) ? 1 : 0; }))
                error(std::format("{} '{}': interior mutable shared borrows of temporaries that have their "
                                  "lifetime extended are not allowed (E0492)", is_static ? "static" : "const", name));
        }
    } else {
        lc_value = error_expr();
    }
    // Every thread reads a `static`, so its type must be `Sync` (rustc E0277). A
    // `static mut` is reached only through `unsafe`, and an extern static is
    // declared, not defined: neither is asked.
    if (code_of(node) == la::STATIC_DEF && !node.has_key(la::IS_MUT) && node.has_key(la::VALUE) &&
        lc_type && TypeRef(lc_type).kind() != LogosType::Kind::Error) {
        StrSet seen;
        last_offender_ = {};
        if (!is_auto_trait_satisfied(lc_type, "Sync", seen))
            error(std::format("static '{}': `{}` cannot be shared between threads safely — a static's type "
                              "must be `Sync` (E0277){}", name, type_display(lc_type),
                              last_offender_.field_name.empty() ? std::string() :
                              std::format(" (field '{}' of type '{}' is not Sync)", last_offender_.field_name,
                                          last_offender_.field_ty ? type_display(last_offender_.field_ty) : "?")));
    }
    for (auto& n : pushed_params) current_type_params_.erase(n);
    return {std::move(lc), lc_value};
}

// Stage E: returns (name, type); the caller adds the doc-comment, emits the
// Writ mirror, and stores a TypeAliasView (struct LTypeAlias is gone).
std::pair<std::string, TypeRef> SemaChecker::lower_type_alias_def(TinyMapView node) {
    auto name = std::string(str_of(node.get(la::NAME.code)));
    auto ait = alias_find(name);
    // Generic aliases have no concrete LIR type (they're inlined at use sites).
    TypeRef type = (ait != type_aliases_.end() && ait->second.type_params.empty())
                   ? ait->second.type : error_t();
    // E0106 at a type alias: the aliased ADT takes lifetime args the alias did
    // not write. Asked HERE, not at collection — aliases are collected in phase
    // 0, before any struct is registered, and decl_lt_arity_ answers 0 there.
    if (ait != type_aliases_.end() && ait->second.type_params.empty()) {
        TypeRef t_ = type;
        if ((!t_ || t_.kind() == LogosType::Kind::Error) && !ait->second.rhs_node.is_null())
            t_ = resolve_type(ait->second.rhs_node);
        if (t_ && (t_.kind() == LogosType::Kind::Struct || t_.kind() == LogosType::Kind::ZonedStruct ||
                   t_.kind() == LogosType::Kind::Enum)) {
            size_t ar_ = decl_lt_arity_(t_), wr_ = 0;
            for (auto& l : t_.lifetime_args()) if (!l.empty()) ++wr_;
            if (ar_ > wr_)
                error(std::format("type alias '{}': missing lifetime specifier (E0106) — the aliased type takes {} lifetime argument(s) and {} written",
                                  name, ar_, wr_));
        }
    }
    if (ait != type_aliases_.end())   // ADR 0054 D6
        lint_private_iface_(node, ait->second.vis, "type alias", name, type);
    return {std::move(name), type};
}

// Stage E direct-build: builds the trait decl mirror STRAIGHT into the program's
// WritCtr via DeclBuilder — no C++ LTraitDef Draft. Returns the open builder so
// the caller (apply_annots_to_trait + doc) writes the remaining fields into the
// same mirror in place before pushing the TraitView.
DeclBuilder SemaChecker::lower_trait_def(TinyMapView node) {
    namespace tk  = lir_schema::trait_keys;
    namespace atk = lir_schema::assoc_type_keys;
    namespace tmk = lir_schema::trait_method_keys;
    constexpr uint64_t ASSOC_SCHEMA  = lir_schema::stmt::Count + 13;
    constexpr uint64_t METHOD_SCHEMA = lir_schema::stmt::Count + 14;

    auto tname = std::string(str_of(node.get(la::NAME.code)));
    DeclBuilder b(*cur_prog_, lir_schema::decl::Code::Trait, /*cap=*/16);
    b.str_always(tk::NAME, tname);
    // ADV1-H (dyn-local-trait-shadowing): a user trait whose bare name collides
    // with a prelude/imported same-name trait registers under its package-
    // qualified key (B-mv-02), so the bare `traits_.find(tname)` here would bind
    // this LTraitDef to the WRONG (incumbent) trait's methods / vtable order.
    // Resolve THIS def's own info scope-aware (cur_package::name first), and use
    // its registry key when single-sourcing the vtable layout below. The emitted
    // tk::NAME stays BARE: the impl/vtable ecosystem is bare-keyed and target-
    // disambiguated by design (sema_collect.cpp impls_ key), so mlir-gen's
    // `td_name::target` emit key and `trait_name::type` dispatch key still agree.
    auto* tit_scoped = find_trait_iter_scoped(tname);
    std::string vtab_key =
        (tit_scoped) ? trait_path(*tit_scoped) : tname;
    auto tit = tit_scoped;
    if (tit) {
        if (!tit->assoc_types.empty()) {
            auto arr = b.array(tk::ASSOC_TYPES);
            for (auto& at : tit->assoc_types) {
                auto sub = arr.submap(ASSOC_SCHEMA, /*cap=*/8);
                sub.str_always(atk::AT_NAME, at.name);
                if (!at.bounds.empty()) {
                    auto barr = sub.array(atk::AT_BOUNDS);
                    for (auto& tb : at.bounds) barr.push_tbound(tb);
                }
                sub.str(atk::AT_DOC, at.doc);
            }
        }
        if (!tit->methods.empty()) {
            auto arr = b.array(tk::METHODS);
            for (auto& m : tit->methods) {
                // Params NOT lowered for trait sigs (may contain Self).
                auto sub = arr.submap(METHOD_SCHEMA, /*cap=*/8);
                sub.str_always(tmk::TM_NAME, m.name);
                sub.type(tmk::TM_RET_TYPE, m.ret_type);
                sub.str(tmk::TM_DOC, m.doc);
            }
        }
    }
    b.str(tk::PKG, cur_package_);
    if (tit) {
        b.flag(tk::IS_AUTO, tit->is_auto);
        {
            auto arr = b.array(tk::SUPERTRAITS);
            for (auto& s : tit->supertraits)
                if (!bound_is_copy_lang_item(s.trait_name, s.canonical_trait))
                    arr.push_str(s.trait_name);
        }
        // Single-source the supertrait-closure vtable layout (slot order +
        // ordered upcast targets) for mlir-gen to consume verbatim.
        std::vector<std::pair<std::string, const SemaTraitMethodInfo*>> vtab;
        std::vector<std::string> upcast;
        trait_vtable_layout(vtab_key, vtab, upcast);
        {
            auto arr = b.array(tk::UPCAST_SUPERTRAITS);
            for (auto& u : upcast) arr.push_str(u);
        }
        {
            auto arr = b.array(tk::VTABLE_METHOD_ORDER);
            for (auto& [owner, mptr] : vtab) { arr.push_str(owner); arr.push_str(mptr->name); }
        }
        {
            auto arr = b.array(tk::VTABLE_SLOT_RECV);
            for (auto& [owner, mptr] : vtab)
                arr.push_str(dyn_slot_owns_receiver_(mptr->param_types.empty() ? TypeRef{} : mptr->param_types[0]) ? "v" : "r");
        }
    }
    if (node.has_key(la::TYPE_PARAMS)) {
        // A trait always has an implicit `Self`, and a default type argument may
        // name it — `trait Add<Rhs = Self>` is the canonical operator idiom.
        // collect_trait registers Self before reading its params; the lower pass
        // must do the same, otherwise `Rhs = Self`'s default resolves with Self
        // out of scope → spurious "unknown type 'Self'" (mis-attributed to
        // whatever impl last set ctx_, e.g. a stdlib `impl StableLayout for u8`).
        // Save/restore so the outer scope is not perturbed.
        auto self_it = current_type_params_.find("Self");
        bool had_self = self_it != current_type_params_.end();
        TypeRef prev_self = had_self ? self_it->second : TypeRef(nullptr);
        current_type_params_["Self"] = make_typevar("Self");
        auto tps = read_type_params(node);
        if (had_self) current_type_params_["Self"] = prev_self;
        else          current_type_params_.erase("Self");
        auto arr = b.array(tk::TYPE_PARAMS);
        for (auto& tp : tps) arr.push_str(tp.name);
    }
    return b;
}

void SemaChecker::lower_impl_block(TinyMapView node, lir::LProgram& prog) {
    std::string impl_doc = take_pending_doc();
    std::string trait_name;
    if (node.has_key(la::NAME))
        trait_name = dealias_trait_name_(trait_slot_name_(node));
    // Phase 6 (GAT projection): scope the impl's trait name so
    // `Self::Item<X>` in method body / signature resolves through
    // the trait's assoc_types directly (Self already substituted to
    // the concrete target type by current_type_params_["Self"]).
    std::string saved_impl_trait_name = current_impl_trait_name_;
    current_impl_trait_name_ = trait_name;
    struct ImplTraitNameRestore {
        std::string& dst; std::string saved;
        ~ImplTraitNameRestore() { dst = std::move(saved); }
    } _restore_itn{current_impl_trait_name_, std::move(saved_impl_trait_name)};
    // G156-1: restore current_impl_trait_args_ at impl teardown; it is SET below
    // once impl_trait_args is resolved, so lower_fn can mangle the methods by the
    // trait type-args (matching the collect-side qualified base).
    std::vector<TypeRef> saved_impl_trait_args = current_impl_trait_args_;
    current_impl_trait_args_.clear();
    struct ImplTraitArgsRestore {
        std::vector<TypeRef>& dst; std::vector<TypeRef> saved;
        ~ImplTraitArgsRestore() { dst = std::move(saved); }
    } _restore_ita{current_impl_trait_args_, std::move(saved_impl_trait_args)};
    // Push impl's own type params: either from IMPL_TYPE_PARAMS (new generic trait impl
    // form: impl<T> Trait for Struct<T>) or from TYPE_PARAMS (standalone: impl<T> Pair<T>).
    // Capture the impl header's own lifetime params so `known()` in
    // compute_fn_lifetime_outlives counts them as DECLARED for every method
    // written inside this block — `impl<'a> H<'a> { fn get(self:&H<'a>) }`.
    // Read from BOTH slots — a trait impl puts its `<'a, T>` under
    // IMPL_TYPE_PARAMS, an inherent impl under TYPE_PARAMS. Landed 2026-08-28;
    // before it, that method's `'a` was an "undeclared lifetime name".
    std::vector<std::string> saved_impl_lts = current_impl_lifetime_params_;
    current_impl_lifetime_params_.clear();
    {
        auto read_impl_lts = [&](int32_t code) {
            if (!node.has_key(code)) return;
            AnyVal av = node.get(code);
            if (av.is_null()) return;
            auto lst = map_of(av);
            if (!lst.has_key(la::ITEMS)) return;
            auto items = arr_of(lst.get(la::ITEMS.code));
            for (uint64_t i = 0; i < items.size(); ++i) {
                auto n2 = map_of(items.get(i));
                if (code_of(n2) != la::LIFETIME_PARAM) continue;
                current_impl_lifetime_params_.push_back(
                    std::string(str_of(n2.get(la::NAME.code))));
            }
        };
        read_impl_lts(la::IMPL_TYPE_PARAMS.code);
        // For a TRAIT impl, TYPE_PARAMS holds the trait's ARGUMENTS
        // (`impl Tr<'tcx> for W`), not binders (issue-107988).
        if (trait_name.empty()) read_impl_lts(la::TYPE_PARAMS.code);
    }
    struct ImplLtRestore {
        std::vector<std::string>& dst; std::vector<std::string> saved;
        ~ImplLtRestore() { dst = std::move(saved); }
    } _restore_ilt{current_impl_lifetime_params_, std::move(saved_impl_lts)};
    std::vector<TypeParam> impl_tps;
    if (node.has_key(la::IMPL_TYPE_PARAMS)) {
        impl_tps = read_type_params_from(node, la::IMPL_TYPE_PARAMS.code);
        push_type_params(impl_tps);
        fold_impl_where_bounds_(node, impl_tps);
        impl_type_params_ = impl_tps;
    } else if (trait_name.empty() && node.has_key(la::TYPE_PARAMS)) {
        impl_tps = read_type_params(node);
        push_type_params(impl_tps);
        impl_type_params_ = impl_tps;  // so lower_fn includes them in fn.type_params
    }
    // E0207: an impl type parameter must appear in the self type or the trait
    // reference (a where-clause projection can also constrain it — such impls
    // are left alone). `impl<U> Tr for S` names a `U` nothing can ever fix.
    auto has_where_preds = [&]() {
        if (!node.has_key(la::WHERE)) return false;
        AnyVal wav = node.get(la::WHERE.code);
        if (wav.is_null() || !wav.is_pointer()) return false;
        const uint8_t* pv = wav.resolve();
        if (!pv) return false;
        if (logos::writ::TypeTag::read_before(pv).type_code() != logos::writ::type_hash::Array) return true;
        return arr_of(wav).size() > 0;
    };
    if (!impl_tps.empty() && !has_where_preds() && node.has_key(la::TYPE)) {
        std::set<std::string> seen;
        std::function<void(AnyVal)> walk = [&](AnyVal av) {
            if (av.is_null() || !av.is_pointer()) return;
            const uint8_t* pv = av.resolve();
            if (!pv) return;
            uint64_t tc = logos::writ::TypeTag::read_before(pv).type_code();
            if (tc == logos::writ::type_hash::WritString) { seen.insert(std::string(str_of(av))); return; }
            if (tc == logos::writ::type_hash::TinyObjectMap) {
                auto m = map_of(av);
                uint64_t bm = m.bitmap();
                for (uint8_t key = 0; key < writ::TinyObjectMap::MAX_KEYS; ++key)
                    if (bm & (1ULL << key)) walk(m.get(key));
            } else if (tc == logos::writ::type_hash::Array) {
                auto arr = arr_of(av);
                for (uint64_t i = 0; i < arr.size(); ++i) walk(arr.get(i));
            }
        };
        walk(node.get(la::TYPE.code));
        if (!trait_name.empty() && node.has_key(la::TYPE_PARAMS)) walk(node.get(la::TYPE_PARAMS.code));
        // RFC 447: a parameter fixed by an associated-type equality whose
        // input is constrained is constrained too — `F: FnMut(I::Item) -> B`
        // (B is `<F as FnOnce<..>>::Output`), `I: Tr<Item = B>`.
        std::function<void(TypeRef)> names_in = [&](TypeRef t) {
            if (!t) return;
            if (t.kind() == LogosType::Kind::TypeVar) seen.insert(std::string(t.type_var_name()));
            for (auto a : t.type_args()) names_in(a);
            if (t.pointee()) names_in(t.pointee());
            if (t.elem()) names_in(t.elem());
            for (auto e : t.tuple_elems()) names_in(e);
        };
        for (bool grew = true; grew;) {
            grew = false;
            const size_t before = seen.size();
            for (auto& tp : impl_tps) {
                if (!seen.count(tp.name)) continue;
                for (auto& b : tp.bounds) {
                    if (b.is_fn_family) names_in(b.fn_ret);
                    for (auto& [n, ty] : b.assoc_eqs) names_in(ty);
                }
            }
            grew = seen.size() != before;
        }
        node_line_ = get_line(node);
        node_span_ = get_span(node);
        for (auto& tp : impl_tps)
            if (!tp.name.empty() && !seen.count(tp.name))
                error(std::format("the type parameter `{}` is not constrained by the impl trait, self type, "
                                  "or predicates", tp.name));
    }
    if (getenv("LOGOS_DBG_BSPEC")) {
        size_t nb = 0; for (auto& tp : impl_tps) nb += tp.bounds.size();
        fprintf(stderr, "[implE] trait=%s tps=%zu bounds=%zu\n",
                trait_name.c_str(), impl_tps.size(), nb);
    }
    std::string target;
    TypeRef target_resolved = nullptr;
    if (node.has_key(la::TYPE)) {
        auto it = impl_target_(map_of(node.get(la::TYPE.code)), impl_tps, false);
        target = std::move(it.key);
        target_resolved = it.self;
    }
    // A raw-pointer target (`impl<T> Eq for *mut T`) keys its spelling; the
    // impl record still carries the TYPE, so mono unifies it like any pattern.
    TypeRef ptr_target_pattern =
        target_resolved && TypeRef(target_resolved).kind() == LogosType::Kind::Ptr ? target_resolved : nullptr;
    // Stage E direct-build: the impl decl mirror is built STRAIGHT into prog's
    // WritCtr via DeclBuilder — no C++ LImplBlock Draft. Only the live
    // (read-post-store) fields are written; dead fields (is_unsafe/methods/doc/
    // trait_lifetime_args) are dropped. Intra-function reads of is_blanket /
    // bound_trait / target_typeref go through plain locals (the mirror is
    // write-only here).
    namespace ik  = lir_schema::impl_keys;
    namespace aek = lir_schema::assoc_entry_keys;
    namespace eek = lir_schema::extra_eq_keys;
    constexpr uint64_t ASSOC_ENTRY_SCHEMA = lir_schema::stmt::Count + 15;
    constexpr uint64_t EXTRA_EQ_SCHEMA    = lir_schema::stmt::Count + 16;

    DeclBuilder ib(prog, lir_schema::decl::Code::Impl, /*cap=*/24);
    // `impl !Send for N`: mono's facts must read it as implementing nothing.
    if (AnyVal neg = node.has_key(la::IS_NEGATIVE) ? node.get(la::IS_NEGATIVE.code) : AnyVal{};
        !neg.is_null() && neg.is_value() && neg.as_value<uint8_t>() != 0)
        ib.flag(ik::IS_NEGATIVE, true);
    bool    impl_is_blanket = false;
    std::string impl_bound_trait;
    TypeRef impl_target_typeref = target_resolved;
    struct ImplWfRestore {
        SemaChecker& s; std::vector<TypeRef> st; std::vector<std::pair<std::string, std::string>> lo;
        ~ImplWfRestore() { s.current_impl_self_types_ = std::move(st); s.current_impl_lifetime_outlives_ = std::move(lo); }
    } _restore_wf{*this, std::move(current_impl_self_types_), std::move(current_impl_lifetime_outlives_)};
    current_impl_self_types_.clear();
    current_impl_lifetime_outlives_.clear();
    // A trait impl's own facts as collect_impl recorded them, by the impl's
    // NODE. impls_ by the rebuilt `Trait::Target` key answered for another impl
    // of the same pair (last-wins: 95 of the stdlib's ~1200) or for none.
    const ImplItems* own = nullptr;
    if (!trait_name.empty()) {
        auto bn = impl_items_by_node_.find(node_key_(node));
        if (bn == impl_items_by_node_.end()) {
            std::fprintf(stderr, "internal compiler error: impl %s for `%s` was not collected\n", trait_name.c_str(),
                         target.c_str());
            std::abort();
        }
        own = &bn->second;
    }
    {
        TypeRef self_t = target_resolved;
        if (!self_t && node.has_key(la::TYPE)) {
            auto tnode = map_of(node.get(la::TYPE.code));
            if (code_of(tnode) == la::GENERIC_INST) self_t = resolve_type(tnode);
        }
        if (self_t) current_impl_self_types_.push_back(self_t);
        if (own)
            for (auto ta : own->trait_type_args) current_impl_self_types_.push_back(ta);
        if (node.has_key(la::IMPL_TYPE_PARAMS))
            current_impl_lifetime_outlives_ = read_lifetime_outlives_from(node, la::IMPL_TYPE_PARAMS.code);
        else if (trait_name.empty())
            current_impl_lifetime_outlives_ = read_lifetime_outlives(node);
        for (auto& p : read_lifetime_outlives_from(node, la::WHERE.code)) current_impl_lifetime_outlives_.push_back(p);
        if (!impl_tps.empty()) {
            deposit_implied_type_outlives(current_impl_self_types_, nullptr, impl_tps);
            impl_type_params_ = impl_tps;
        }
    }

    ib.str(ik::TRAIT_NAME, trait_name);
    // Trait IDENTITY beside the spelling (impl_keys::CANONICAL_TRAIT). traits_
    // is fully collected by the time decls lower, so canonical_trait_name
    // resolves here without threading SemaImplInfo::canonical_trait through.
    // Written only when it DIFFERS from the bare spelling — an impl of the
    // trait that owns the bare slot needs no extra bytes, and mono's
    // ImplView::canonical_trait() falls back to trait_name().
    if (!trait_name.empty()) {
        std::string canon = canonical_trait_name(trait_name);
        if (canon != trait_name) ib.str(ik::CANONICAL_TRAIT, canon);
        // ⚠ AND THE ALWAYS-QUALIFIED IDENTITY BESIDE IT. `canon` above is the
        // traits_ REGISTRY key and is BARE for whichever homonym owns the bare
        // slot, so mono keying its fact table by it put two traits in one slot.
        std::string ident = impl_key_trait(canon);
        if (ident != trait_name) ib.str(ik::IDENTITY_TRAIT, ident);
        if (ident == "logos.lang.drop::Drop" && node.has_key(la::TYPE)) {
            TypeRef tt = target_resolved ? target_resolved : resolve_type(map_of(node.get(la::TYPE.code)));
            if (tt && !TypeRef(tt).pkg_name().empty()) {
                auto k = TypeRef(tt).kind();
                std::string_view nm = k == LogosType::Kind::Struct ? std::string_view(TypeRef(tt).struct_name())
                                    : k == LogosType::Kind::Enum   ? std::string_view(TypeRef(tt).enum_name())
                                                                   : std::string_view{};
                nm = nm.substr(0, nm.find('$'));   // the declared name (see field_of_drop_type)
                if (!nm.empty()) ib.str(ik::IDENTITY_TARGET, sema_key(TypeRef(tt).pkg_name(), nm));
            }
        }
    }
    ib.str(ik::TARGET_TYPE, target);
    // The impl's OWN package (impl_keys::IMPL_PKG). mlir_gen's vtable registry
    // keys on `trait_name::target_type`, both bare, and two packages of one
    // module may collide on both halves at once; this is the fact that tells
    // those registrations apart. Written only when non-empty.
    if (!cur_package_.empty()) ib.str(ik::IMPL_PKG, cur_package_);
    // CP-cm-16 follow-up: full impl-target pattern with TypeVars unsubstituted.
    // Set for generic-target impls (`impl<T,E> ... for Foo<Vec<T>, E>`) so
    // mono can pattern-unify against the concrete receiver. Null for the
    // concrete + non-generic + primitive + special-target cases (only
    // GENERIC_INST + non-empty impl_tps populates target_resolved on
    // this path; mono falls back to positional binding when null).
    ib.type(ik::TARGET_TYPEREF, target_resolved);
    if (TypeRef st = target_resolved; trait_name.empty() && st && st.kind() == LogosType::Kind::Struct) {
        // ADR 0054 D6: an inherent impl's header bounds, reachable as its self type.
        DefId d = type_id(st.pkg_name(), st.struct_name());
        if (auto s = structs_.find(d); s != structs_.end())
            lint_private_bounds_(node, s->second.vis, "implementation", type_display(st, true), impl_tps);
    }
    if (auto sit = impl_self_by_node_.find(node_key_(node)); sit != impl_self_by_node_.end() && sit->second)
        ib.type(ik::SELF_TYPE, sit->second);
    if (!impl_tps.empty()) {
        auto a = ib.array(ik::IMPL_TYPE_PARAMS);
        for (auto& tp : impl_tps) a.push_fn_tparam(tp);
    }
    // B62: copy trait-arg region info captured by collect_impl, so mono's
    // method_bound_ok can detect HRTB satisfaction mismatch.
    if (own) {
        // Complete for mono's selection: an omitted defaulted parameter is its
        // default with Self the impl's type (`impl PartialEq for V` is
        // `PartialEq<V>`, selected for a bound `T: PartialEq<T>`). Only here —
        // the impl's own trait arguments (decl keys, symbols) stay as written.
        std::vector<TypeRef> full_targs = own->trait_type_args;
        // A variadic impl (`impl<A...> PartialEq for (A...)`) keeps them as written:
        // a pack in a trait argument is not a pattern C-OBL unifies.
        bool variadic_impl = false;
        for (auto& tp : impl_tps) variadic_impl = variadic_impl || tp.is_variadic;
        if (auto* fti = find_trait_iter_scoped(trait_name);
            fti && !variadic_impl && full_targs.size() < fti->type_params.size()) {
            // Self is THIS impl's target (current_type_params_ may still hold a
            // previous impl's: a primitive impl binds none before here).
            SemaSubst ss;
            if (auto si = impl_self_by_node_.find(node_key_(node)); si != impl_self_by_node_.end() && si->second)
                ss["Self"] = si->second;   // the impl's full Self (`Option<T>`, `&T`), as its C-OBL fact
            else if (target_resolved) ss["Self"] = target_resolved;
            else if (TypeRef pt = lookup_type_by_name(target)) ss["Self"] = pt;
            if (ss.count("Self")) {
                subst_trait_param_defaults_(fti->type_params, full_targs.size(), ss);
                for (size_t i = full_targs.size(); i < fti->type_params.size(); ++i) {
                    auto it = ss.find(fti->type_params[i].name);
                    if (it == ss.end()) break;
                    full_targs.push_back(it->second);
                }
            }
        }
        if (!full_targs.empty()) {
            auto a = ib.array(ik::TRAIT_TYPE_ARGS);
            for (auto t : full_targs) a.push_type(t);
        }
        // trait_lifetime_args: DEAD (never read post-store) — not mirrored.
        if (!own->lifetime_params.empty()) {
            auto a = ib.array(ik::IMPL_LIFETIME_PARAMS);
            for (auto& lp : own->lifetime_params) a.push_str(lp);
        }
        if (!own->lifetime_outlives.empty()) {  // B65
            auto a = ib.array(ik::LIFETIME_OUTLIVES);
            for (auto& [lng, sht] : own->lifetime_outlives) {
                a.push_str(lng); a.push_str(sht);
            }
        }
        // Validate impl-level outlives names against declared impl_lifetime_params.
        std::unordered_set<std::string> declared(own->lifetime_params.begin(),
                                                 own->lifetime_params.end());
        auto known = [&](std::string_view lt) {
            if (lt.empty()) return true;
            if (lt == "'static" || lt == "static") return true;
            return declared.count(std::string(lt)) > 0;
        };
        for (auto& [lng, sht] : own->lifetime_outlives) {
            if (!known(lng))
                error(std::format("impl {} for {}: use of undeclared lifetime name '{}' in outlives clause",
                                  trait_name, target, lng));
            if (!known(sht))
                error(std::format("impl {} for {}: use of undeclared lifetime name '{}' in outlives clause",
                                  trait_name, target, sht));
        }
    }
    // Propagate genos type_code: `impl Varchar for WritString` on a
    // trait that carries #[type_code=N] sets the target struct's type_code
    // (if the struct hasn't got one already).  This is how eide inherit
    // their identity from the logical datatype family.
    if (!trait_name.empty() && !target.empty()) {
        for (const auto& td : prog.traits) {
            if (td.name() != trait_name || td.type_code() == 0) continue;
            uint64_t td_type_code = td.type_code();
            bool applied = false;
            for (auto& sd : prog.structs) {
                if (sd.name() != target) continue;
                // Trait-declared type_code wins over the hash-derived default
                // auto-assigned at eidos lowering time.  An explicit
                // `#[type_code]` on the eidos itself would normally also
                // win, but we don't allow both at the moment.
                lir_mirror_struct_set_type_code(prog, sd, td_type_code);
                auto fqn = cur_package_.empty() ? std::string(sd.name())
                                                 : cur_package_ + "::" + std::string(sd.name());
                explicit_type_codes_[fqn] = td_type_code;
                applied = true;
                break;
            }
            // Target not found as a concrete struct — it's a generic
            // instantiation (e.g. `impl Array for Array<AnyVal>` where
            // target = "Array$G1$AnyVal").  Record as an inst annotation
            // so mono applies the type_code to the cloned concrete struct,
            // and also register the canonical name in explicit_type_codes_
            // so sema-time queries (`type_code_of::<Array<AnyVal>>()`) hit.
            if (!applied && target.find("$G") != std::string::npos) {
                namespace iak = lir_schema::inst_annot_keys;
                DeclBuilder ia(prog, lir_schema::decl::Code::InstAnnot, /*cap=*/8);
                ia.str(iak::MANGLED_NAME, target);
                ia.i64(iak::TYPE_CODE, (int64_t)td_type_code);
                ia.type(iak::STRUCT_TYPE, target_resolved);  // for mono struct demand
                // Derive canonical "pkg::BaseName<Args>" from the target type
                // (use target_resolved captured earlier — always set when the
                // target is a concrete generic instantiation, i.e. this path).
                std::string pkg;
                if (target_resolved) {
                    // Use get_*_si which handles pkg_name correctly
                    if (auto* dsi_tr = get_datatype_si(target_resolved)) pkg = dsi_tr->package;
                    else if (auto* ssi_tr = get_struct_si(target_resolved)) pkg = ssi_tr->package;
                    if (pkg.empty()) pkg = cur_package_;
                    std::string canonical = pkg + "::" + type_str(target_resolved);
                    ia.str(iak::CANONICAL_NAME, canonical);
                    explicit_type_codes_[canonical] = td_type_code;
                }
                // Also register the mangled-form key ("pkg::Array$G1$AnyVal")
                // so the dispatch-entry emission code (which looks up by mangled
                // target) picks up the propagated type_code.
                {
                    std::string p = pkg.empty() ? std::string(cur_package_) : pkg;
                    std::string mangled_fqn = p.empty() ? target : p + "::" + target;
                    explicit_type_codes_[mangled_fqn] = td_type_code;
                }
                prog.inst_annotations.push_back(ia.view<lir_view::InstAnnotView>());
            }
            break;
        }
    }
    // Blanket impl detection: target IS one of this impl's own type parameters.
    if (!trait_name.empty()) {
        for (auto& tp : impl_tps) {
            if (tp.name == target) {
                impl_is_blanket = true;
                ib.flag(ik::IS_BLANKET, true);
                if (!tp.bounds.empty()) {
                    impl_bound_trait = tp.bounds[0].trait_name;
                    ib.str(ik::BOUND_TRAIT, tp.bounds[0].trait_name);
                    // The blanket's own bound, by identity. Without this the
                    // bound reaches mono as raw text and mono admits whichever
                    // homonym's concretes happen to be filed under it — which
                    // is how `impl<T: Hash> Marker for T` instantiated
                    // `i32__tag` for a Marker nobody called on an i32.
                    if (!tp.bounds[0].identity_trait.empty() &&
                        tp.bounds[0].identity_trait != tp.bounds[0].trait_name)
                        ib.str(ik::IDENTITY_BOUND_TRAIT, tp.bounds[0].identity_trait);
                    if (!tp.bounds[0].assoc_eqs.empty()) {
                        auto a = ib.array(ik::PRIMARY_ASSOC_EQS);
                        for (auto& [n, t] : tp.bounds[0].assoc_eqs) {
                            auto e = a.submap(ASSOC_ENTRY_SCHEMA, 4);
                            e.str_always(aek::AE_NAME, n);
                            e.type(aek::AE_TYPE, t);
                        }
                    }
                    if (tp.bounds.size() > 1) {
                        auto eb = ib.array(ik::EXTRA_BOUNDS);
                        auto ieb = ib.array(ik::IDENTITY_EXTRA_BOUNDS);
                        auto ee = ib.array(ik::EXTRA_ASSOC_EQS);
                        for (size_t bi = 1; bi < tp.bounds.size(); ++bi) {
                            eb.push_str(tp.bounds[bi].trait_name);
                            // Positional twin of EXTRA_BOUNDS — same length, so
                            // a reader may index the two together. Falls back to
                            // the spelling when the identity was not captured.
                            ieb.push_str(tp.bounds[bi].identity_trait.empty()
                                             ? tp.bounds[bi].trait_name
                                             : tp.bounds[bi].identity_trait);
                            auto m = ee.submap(EXTRA_EQ_SCHEMA, 4);
                            m.str_always(eek::EE_TRAIT, tp.bounds[bi].trait_name);
                            if (!tp.bounds[bi].assoc_eqs.empty()) {
                                auto a = m.array(eek::EE_EQS);
                                for (auto& [n, t] : tp.bounds[bi].assoc_eqs) {
                                    auto e = a.submap(ASSOC_ENTRY_SCHEMA, 4);
                                    e.str_always(aek::AE_NAME, n);
                                    e.type(aek::AE_TYPE, t);
                                }
                            }
                        }
                    }
                }
                break;
            }
        }
    }
    // is_unsafe: DEAD (never read post-store) — consumed but not mirrored.
    // Resolve trait type args and push into scope
    std::vector<TypeRef> impl_trait_args;
    if (!trait_name.empty() && node.has_key(la::TYPE_PARAMS)) {
        AnyVal tpav = node.get(la::TYPE_PARAMS.code);
        if (!tpav.is_null()) {
            auto tplist = map_of(tpav);
            if (tplist.has_key(la::ITEMS)) {
                auto items = arr_of(tplist.get(la::ITEMS.code));
                // #100: SCOPED (see the ground at the default-body loop below/above).
                auto* tit = find_trait_iter_scoped(trait_name);
                size_t type_arg_idx = 0;
                for (uint64_t i = 0; i < items.size(); ++i) {
                    auto item = map_of(items.get(i));
                    // L1: skip LIFETIME_PARAM at trait-arg position; Logos
                    // doesn't track regions structurally for trait dispatch.
                    if (code_of(item) == la::LIFETIME_PARAM) {
                        std::string ln_(str_of(item.get(la::NAME.code)));
                        bool known_ = ln_.empty() || ln_ == "'static" || ln_ == "static" || ln_ == "'_" || ln_ == "_";
                        for (auto& d_ : current_impl_lifetime_params_) if (d_ == ln_) known_ = true;
                        if (!known_)
                            error(std::format("impl {}: use of undeclared lifetime name '{}' in the trait's arguments",
                                              trait_name, ln_));
                        continue;
                    }
                    bool was_ok = unsized_ok_;
                    if (code_of(item) == la::UNSIZED_SLICE_TYPE || code_of(item) == la::DYN_TYPE)
                        unsized_ok_ = true;   // `impl Deref<[T]> for Vec<T>`: a ?Sized position
                    if (tit && type_arg_idx < tit->type_params.size() &&
                        !tit->type_params[type_arg_idx].implicit_sized)
                        unsized_ok_ = true;   // `impl AsRef<str> for String`: `str` unsized
                    auto resolved = resolve_type_arg_(item);   // a const item is a const argument
                    unsized_ok_ = was_ok;
                    impl_trait_args.push_back(resolved);
                    if (tit && type_arg_idx < tit->type_params.size())
                        check_const_arg_(tit->type_params[type_arg_idx], resolved, item),
                        current_type_params_[tit->type_params[type_arg_idx].name] = resolved;
                    ++type_arg_idx;
                }
            }
        }
    }
    // The trailing arguments collect_impl filled from Rust's spelling (`impl
    // Index<i64> for S { type Output = i64; }` is `Index<i64, i64>`): the
    // methods were registered under the full list, and are looked up by it.
    if (auto iit = impl_items_by_node_.find(node_key_(node));
        iit != impl_items_by_node_.end() && iit->second.trait_type_args.size() > impl_trait_args.size()) {
        auto* tit = find_trait_iter_scoped(trait_name);
        for (size_t k = impl_trait_args.size(); k < iit->second.trait_type_args.size(); ++k) {
            impl_trait_args.push_back(iit->second.trait_type_args[k]);
            if (tit && k < tit->type_params.size())
                current_type_params_[tit->type_params[k].name] = iit->second.trait_type_args[k];
        }
    }
    // G156-1: expose the impl's concrete trait type-args to lower_fn (mangling).
    current_impl_trait_args_ = impl_trait_args;
    // Propagate type_code from a genos-specialization decl:
    // `#[type_code=100] pub genos Array<AnyVal>;` + `impl Array<AnyVal> for E`
    // → E inherits type_code 100.  Only fires if the direct trait didn't
    // already carry a type_code (handled above).
    if (!trait_name.empty() && !target.empty() && !impl_trait_args.empty()) {
        // Build canonical "pkg::Trait<Args>" to look up explicit_type_codes_.
        // Try both the impl site's package and any known owner of the trait.
        std::string tpkg = std::string(cur_package_);
        std::string canon = tpkg + "::" + trait_name + "<";
        for (size_t i = 0; i < impl_trait_args.size(); ++i) {
            if (i) canon += ", ";
            canon += type_str(impl_trait_args[i]);
        }
        canon += ">";
        auto eit = explicit_type_codes_.find(canon);
        if (eit != explicit_type_codes_.end()) {
            for (auto& sd : prog.structs) {
                if (sd.name() != target) continue;
                lir_mirror_struct_set_type_code(prog, sd, eit->second);
                auto fqn = cur_package_.empty() ? std::string(sd.name())
                                                 : cur_package_ + "::" + std::string(sd.name());
                explicit_type_codes_[fqn] = eit->second;
                break;
            }
        }
    }
    // Lower impl methods as free functions (Target__method).
    // For `impl<T> GenericStruct<T>` blocks, add methods to the struct template instead of
    // prog.functions so mono's instantiate_one_struct can clone them with T substituted.
    // For `impl<V> PartialSpec<Concrete, V>` attach to the matching partial spec
    // (so mono picks up methods when instantiating the spec, not the base template).
    lir_view::StructView* target_struct_tmpl = nullptr;
    bool target_is_spec = false;   // a partial / full specialization's template
    bool defer_host = false;       // the template form, hosted once the struct is lowered
    if (!impl_tps.empty()) {
        // Try matching a partial/full spec first.  The impl's target type,
        // resolved with impl_tps' TypeVars bound, should match a spec's
        // spec_patterns via pattern equality (same TypeVar positions, same
        // concrete positions).
        if (node.has_key(la::TYPE)) {
            auto tnode = map_of(node.get(la::TYPE.code));
            if (code_of(tnode) == la::GENERIC_INST) {
                auto base_name = std::string(str_of(tnode.get(la::NAME.code)));
                auto target_type = resolve_type(tnode);
                if (target_type && !TypeRef(target_type).type_args().empty()) {
                    const TypePoolImpl* sd_pool = prog.type_pool.impl();
                    for (auto& ss : prog.struct_specializations) {
                        if (ss.name() != base_name) continue;
                        auto ss_pats = ss.spec_patterns(sd_pool);
                        if (ss_pats.size() != TypeRef(target_type).type_args().size()) continue;
                        bool match = true;
                        for (size_t i = 0; i < ss_pats.size(); ++i) {
                            auto a = TypeRef(target_type).type_args()[i];
                            auto p = ss_pats[i];
                            if (!a || !p) { match = false; break; }
                            if (TypeRef(a).kind() == LogosType::Kind::TypeVar &&
                                TypeRef(p).kind() == LogosType::Kind::TypeVar) {
                                // Both TypeVar: for a BOUND-DISCRIMINATED spec
                                // the impl belongs to it only when the impl
                                // var's bound-set EQUALS the pattern var's
                                // (impl<T: Copy+Fst> S<T> → the bounded spec;
                                // impl<T: ?Sized> S<T> → the base template).
                                std::vector<std::string> pat_bounds;
                                for (auto stp : ss.type_params()) {
                                    if (stp.name() != TypeRef(p).type_var_name())
                                        continue;
                                    stp.each_bound([&](lir_view::FnTraitBoundView b) {
                                        pat_bounds.push_back(std::string(b.trait_name()));
                                    });
                                    break;
                                }
                                std::vector<std::string> impl_bounds;
                                for (auto& itp : impl_tps) {
                                    if (itp.name != TypeRef(a).type_var_name())
                                        continue;
                                    for (auto& b : itp.bounds)
                                        impl_bounds.push_back(b.trait_name);
                                    break;
                                }
                                std::sort(pat_bounds.begin(), pat_bounds.end());
                                std::sort(impl_bounds.begin(), impl_bounds.end());
                                if (pat_bounds != impl_bounds) { match = false; break; }
                                continue;
                            }
                            if (TypeRef(a).kind() == LogosType::Kind::TypeVar ||
                                TypeRef(p).kind() == LogosType::Kind::TypeVar) { match = false; break; }
                            if (!types_equal(a, p)) { match = false; break; }
                        }
                        if (match) { target_struct_tmpl = &ss; target_is_spec = true; break; }
                    }
                }
            }
        }
        if (!target_struct_tmpl && node.has_key(la::TYPE) &&
            code_of(map_of(node.get(la::TYPE.code))) == la::GENERIC_INST) {
            // The struct the target NAME RESOLVES to: two packages may declare
            // it (`logos.lang.rc::Weak` / `logos.mem.sync::Weak`), and the
            // impl belongs to the one in scope, not the first by name.
            if (auto tt = resolve_type(map_of(node.get(la::TYPE.code)));
                tt && TypeRef(tt).kind() == LogosType::Kind::Struct) {
                auto tpkg = TypeRef(tt).pkg_name();
                if (!tpkg.empty())
                    for (auto& sd : prog.structs)
                        if (sd.name() == target && sd.pkg() == tpkg) {
                            target_struct_tmpl = &sd; break;
                        }
            }
        }
        if (!target_struct_tmpl) {
            // Prefer struct in the impl's pkg (cur_package_) over a same-named
            // struct from another pkg (e.g. stdlib's Box vs user's Box).
            for (auto& sd : prog.structs)
                if (sd.name() == target && sd.pkg() == cur_package_) {
                    target_struct_tmpl = &sd; break;
                }
            if (!target_struct_tmpl) {
                for (auto& sd : prog.structs)
                    if (sd.name() == target) { target_struct_tmpl = &sd; break; }
            }
        }
        // Only a struct instance that names the impl's parameters carries them
        // (mono re-injects them per instance). An impl whose target names none
        // (`impl<E> Mk<E> for H`, `impl<E: Error> From<E> for Box<dyn Error>`:
        // only the trait's arguments do) is a generic function of them.
        if (target_struct_tmpl && !target_is_spec) {
            TypeRef tt = node.has_key(la::TYPE) ? resolve_type(map_of(node.get(la::TYPE.code))) : TypeRef(nullptr);
            std::function<bool(TypeRef)> names_param = [&](TypeRef t) -> bool {
                if (!t) return false;
                if (TypeRef(t).kind() == LogosType::Kind::TypeVar || TypeRef(t).kind() == LogosType::Kind::ConstVar)
                    for (auto& tp : impl_tps) if (tp.name == TypeRef(t).type_var_name()) return true;
                for (auto a : TypeRef(t).type_args()) if (names_param(a)) return true;
                if (!TypeRef(t).arr_size_var().empty())
                    for (auto& tp : impl_tps) if (tp.name == TypeRef(t).arr_size_var()) return true;
                return names_param(TypeRef(t).pointee()) || names_param(TypeRef(t).elem());
            };
            const bool struct_target = tt && (TypeRef(tt).kind() == LogosType::Kind::Struct ||
                                              TypeRef(tt).kind() == LogosType::Kind::ZonedStruct);
            if (!struct_target || !names_param(tt)) target_struct_tmpl = nullptr;
        }
        // The target's template is lowered LATER in this program (its package
        // shares a `use` cycle with this impl's and comes after it in load
        // order): lower the methods in the template form now and let the
        // re-attachment pass host them (lower_program). Hosting is a fact of
        // the impl, not of module order — a free copy named every instance a
        // second way, so adding an unrelated module renamed them.
        if (!target_struct_tmpl && node.has_key(la::TYPE) &&
            code_of(map_of(node.get(la::TYPE.code))) == la::GENERIC_INST && !struct_has_specs(target))
            if (TypeRef tt = resolve_type(map_of(node.get(la::TYPE.code)));
                tt && TypeRef(tt).kind() == LogosType::Kind::Struct && !TypeRef(tt).pkg_name().empty())
                // KEY-IDENTITY: a package's full dotted name IS its identity (lower_program keys it).
                if (auto pl = pkg_last_ast_.find(std::string(TypeRef(tt).pkg_name()));
                    pl != pkg_last_ast_.end() && pl->second > cur_ast_idx_ && cur_ast_idx_ != size_t(-1)) {
                    std::function<bool(TypeRef)> names_param = [&](TypeRef t) -> bool {
                        if (!t) return false;
                        if (TypeRef(t).kind() == LogosType::Kind::TypeVar)
                            for (auto& tp : impl_tps) if (tp.name == TypeRef(t).type_var_name()) return true;
                        for (auto a : TypeRef(t).type_args()) if (names_param(a)) return true;
                        return names_param(TypeRef(t).pointee()) || names_param(TypeRef(t).elem());
                    };
                    defer_host = names_param(tt);
                }
    }
    StrSet overridden;
    std::vector<std::string> impl_method_syms;   // impl_keys::METHOD_SYMBOLS
    // Blanket impls lower methods under a synthetic target name so they don't
    // collide with `T::method` for any other generic `T` in the program.
    std::string lower_target = impl_is_blanket
        ? ("$blanket$" + trait_name + "$" + impl_bound_trait + "$" + target)
        : impl_method_base_(node.has_key(la::TYPE) ? map_of(node.get(la::TYPE.code)) : writ::TinyMapView{},
                            target, target_resolved);   // mirrors collect_impl
    // Phase 1B-11: when target_resolved holds an unsized self-type kind
    // (UnsizedSlice / UnsizedDyn), seed `Self` before lower_fn so the
    // method body's `self: &Self` / `&Self` references resolve correctly.
    // For sized targets, lower_fn falls back to its own lookup_type_by_name
    // path which works on struct/datatype/primitive names.
    if (target_resolved &&
        (is_len_pointee(target_resolved) ||
         TypeRef(target_resolved).kind() == LogosType::Kind::UnsizedDyn) &&
        !current_type_params_.count("Self")) {
        current_type_params_["Self"] = target_resolved;
    }
    // `impl Trait for str` falls through to the simple_type branch which
    // sets target="str" but doesn't set target_resolved: seed Self = `str`.
    if (target == "str" && !current_type_params_.count("Self"))
        current_type_params_["Self"] = str_t();
    // Seed `Self` for impl-target shapes whose mangled `struct_ctx` name is NOT
    // resolvable by lower_fn's name-lookup path (which only handles bare
    // struct/datatype/primitive names). Without this, `self: Self` / `&Self` /
    // `Self::…` in the method body errors "unknown type 'Self'". Set
    // UNCONDITIONALLY (overriding any stale `Self` left by a prior impl whose
    // cleanup didn't fire — an impl's Self is definitively its own target) with
    // save/restore so it doesn't leak into the next impl. Covers:
    //   - tuple / fn-ptr targets (SL-sl-08 / G149-6 — without the override a
    //     stale struct Self made `impl<A...> Trait for (A...)` resolve wrong),
    //   - reference targets `impl Trait for &T`            → Self = &T  (G156-8)
    //   - concrete-type-arg target, no impl param `impl Foo<i64>`       (G156-9)
    //   - blanket impl on a type-var `impl<…F:Bar> Trait for F` → Self = F
    //     (explicit methods; default methods are already seeded — G156-13)
    // The header's `'_` are impl binders (named as at collect_impl), and the BODY `Self`
    // carries the header's regions. PROBES.md 2026-09-13b.
    TypeRef self_named = target_resolved;
    if (node.has_key(la::TYPE)) {
        auto wn = map_of(node.get(la::TYPE.code));
        if (!self_named && code_of(wn) == la::GENERIC_INST) self_named = resolve_type(wn);
        if (self_named) {
            int impl_anon_n = 0;
            self_named = name_impl_anon_lts_(self_named, impl_anon_n);
            for (int i = 0; i < impl_anon_n; ++i)
                current_impl_lifetime_params_.push_back("'__anon" + std::to_string(i));
        }
    }
    TypeRef seed_self = nullptr;
    if (target_resolved) {
        auto tk = TypeRef(target_resolved).kind();
        if (tk == LogosType::Kind::Tuple || LogosType::is_fn_value_kind(tk) ||
            tk == LogosType::Kind::Ref   || tk == LogosType::Kind::MutRef ||
            tk == LogosType::Kind::Array)   // `impl<T, const N> Tr for [T; N]`: no name to re-derive Self from
            seed_self = self_named;
        else if ((tk == LogosType::Kind::Struct ||
                  tk == LogosType::Kind::ZonedStruct ||
                  tk == LogosType::Kind::Enum) &&
                 impl_tps.empty() && !TypeRef(target_resolved).type_args().empty())
            seed_self = self_named;  // concrete-type-arg, no impl param
        else if ((tk == LogosType::Kind::Struct || tk == LogosType::Kind::ZonedStruct ||
                  tk == LogosType::Kind::Enum) && impl_tps.empty())
            // A non-generic struct / enum: Self is the type the header RESOLVED, of
            // its package. lower_fn's fallback re-looks the bare name up from this
            // scope, and a renamed import (`use p.EscapeDebug as CharEscapeDebug;`
            // beside another imported `EscapeDebug`) reads that name as ambiguous.
            seed_self = self_named;
    }
    if (!seed_self && self_named &&
        (TypeRef(self_named).kind() == LogosType::Kind::Struct ||
         TypeRef(self_named).kind() == LogosType::Kind::ZonedStruct ||
         TypeRef(self_named).kind() == LogosType::Kind::Enum) &&
        !TypeRef(self_named).lifetime_args().empty()) {
        logos::probe::census("selfregion.lower.seeded");
        seed_self = self_named;
    }
    if (!seed_self && impl_is_blanket && !impl_tps.empty())
        seed_self = make_typevar(target);  // blanket on a bound type-var
    // `impl<T> Ord for *const T`: the pointer target is a pattern, not a name
    // lower_fn can look up; its methods' `Self` is that pattern.
    if (!seed_self && ptr_target_pattern) seed_self = ptr_target_pattern;
    bool _restore_tuple_self = false;
    TypeRef _saved_tuple_self = nullptr;
    bool _had_tuple_self = false;
    if (seed_self) {
        _had_tuple_self = current_type_params_.count("Self") > 0;
        if (_had_tuple_self) _saved_tuple_self = current_type_params_["Self"];
        current_type_params_["Self"] = seed_self;
        _restore_tuple_self = true;
    }
    // G149-6: a fn-ptr is type-erased to a uniform pointer, so its methods emit
    // ONCE non-generic — clear impl_type_params_ so lower_fn doesn't make a
    // never-instantiated generic template. (Cleared again at teardown.)
    if (target.rfind("$fnptr$", 0) == 0)
        impl_type_params_.clear();
    // E0207 (lifetime half): a binder NAMED BY ONE OF THIS IMPL'S OWN ASSOCIATED
    // TYPES and mentioned nowhere in the impl HEADER is unconstrained. Header =
    // the impl node minus the binder list and the body, at any depth, so a
    // nested `W<'a>` / `Tr2<W<'a>>` constrains and the trait-arg lifetime the
    // resolve loop above discards by design is carried here by construction.
    // WHERE counts as constraining: under-refusal by choice (PROBES.md 2026-09-11b).
    if (!current_impl_lifetime_params_.empty()) {
        namespace lh = logos::writ;
        // Every lifetime NAME under `n` at ANY depth — a LIFETIME key (`&'a T`)
        // and a LIFETIME_PARAM node's NAME alike. `sk` names DIRECT children of
        // the impl node to skip and is NOT carried into the recursion: ITEMS is
        // the body at the top and a generic's argument list one level down, and
        // masking it everywhere hid `W<'a>` and `Tr<'a>` from the walk.
        std::function<void(TinyMapView, StrSet&, uint64_t)> lt_names =
            [&](TinyMapView n2, StrSet& out, uint64_t sk) {
            if (code_of(n2) == la::LIFETIME_PARAM && n2.has_key(la::NAME)) {
                auto nv = n2.get(la::NAME.code);
                if (!nv.is_null()) out.insert(std::string(str_of(nv)));
            }
            if (n2.has_key(la::LIFETIME)) {
                auto lv = n2.get(la::LIFETIME.code);
                if (!lv.is_null()) out.insert(std::string(str_of(lv)));
            }
            uint64_t bm = n2.bitmap();
            for (uint8_t k = 0; k < lh::TinyObjectMap::MAX_KEYS; ++k) {
                if (!(bm & (1ULL << k)) || (sk & (1ULL << k))) continue;
                AnyVal av = n2.get(k);
                if (av.is_null() || !av.is_pointer()) continue;
                const uint8_t* pv = av.resolve();
                if (!pv) continue;
                uint64_t tc = lh::TypeTag::read_before(pv).type_code();
                if (tc == lh::type_hash::TinyObjectMap) lt_names(map_of(av), out, 0);
                else if (tc == lh::type_hash::Array) {
                    auto arr = arr_of(av);
                    for (uint64_t ai = 0; ai < arr.size(); ++ai)
                        lt_names(map_of(arr.get(ai)), out, 0);
                }
            }
        };
        uint64_t skip = (1ULL << la::ITEMS.code) | (1ULL << la::IMPL_TYPE_PARAMS.code);
        if (trait_name.empty()) skip |= (1ULL << la::TYPE_PARAMS.code);
        StrSet header_lts;
        lt_names(node, header_lts, skip);
        StrSet assoc_lts;
        if (node.has_key(la::ITEMS)) {
            auto aits = arr_of(node.get(la::ITEMS.code));
            for (uint64_t i = 0; i < aits.size(); ++i) {
                auto am = map_of(aits.get(i));
                if (code_of(am) == la::ASSOC_TYPE_IMPL)
                    lt_names(am, assoc_lts, 0);
            }
        }
        // CLASS CENSUS. Both buckets ride facts the predicate already has, so
        // they cost no extra walk: `named_by_assoc` is what this arm refuses,
        // `not_named` is the binder Rust permits and this arm admits.
        for (auto& lb : current_impl_lifetime_params_)
            if (!header_lts.count(lb))
                logos::probe::census(assoc_lts.count(lb)
                    ? "e0207.lt.unconstrained.named_by_assoc"
                    : "e0207.lt.unconstrained.not_named");
        for (auto& lb : current_impl_lifetime_params_) {
            if (!assoc_lts.count(lb) || header_lts.count(lb)) continue;
            // The impl's OWN header line and context: lower_impl_block sets
            // neither, so error() would inherit the last fn lowered.
            std::string saved_ctx = ctx_;
            uint32_t saved_line = node_line_;
            ctx_ = trait_name.empty() ? std::format("impl {}", target)
                                      : std::format("impl {} for {}", trait_name, target);
            node_line_ = get_line(node);
            node_span_ = get_span(node);
            error(std::format(
                "the lifetime parameter `{}` is not constrained by the impl trait, "
                "self type, or predicates (E0207)", lb));
            ctx_ = std::move(saved_ctx);
            node_line_ = saved_line;
        }
    }
    // The written items, then the accessors of the trait const defaults a
    // generic impl omits (const_accessor_fn_).
    std::vector<writ::AnyVal> impl_items;
    if (node.has_key(la::ITEMS)) {
        auto items = arr_of(node.get(la::ITEMS.code));
        for (uint64_t i = 0; i < items.size(); ++i) impl_items.push_back(items.get(i));
    }
    if (!trait_name.empty())
        if (auto* ctit = find_trait_iter_scoped(trait_name))
            for (auto& ac : ctit->assoc_consts)
                if (auto it = const_accessor_fns_.find({node.ptr(), ac.name}); it != const_accessor_fns_.end())
                    impl_items.push_back(it->second);
    if (!impl_items.empty()) {
        // Phase A.2: doc-line sweep — pending_doc_ primes the next lower_fn.
        pending_doc_.clear();
        for (size_t i = 0; i < impl_items.size(); ++i) {
            auto m = map_of(impl_items[i]);
            if (try_append_doc(pending_doc_, m)) continue;
            // A generic trait impl's const: its accessor method, collected
            // as one (const_accessor_fn_).
            if (code_of(m) == la::ASSOC_CONST_IMPL && m.has_key(la::NAME))
                if (auto it = const_accessor_fns_.find({m.ptr(), std::string(str_of(m.get(la::NAME.code)))});
                    it != const_accessor_fns_.end())
                    m = map_of(it->second);
            if (code_of(m) == la::FN || code_of(m) == la::STATIC_FN) {
                namespace dk = lir_schema::decl_keys;
                // Direct-build: lower_fn returns the open builder; type_params are
                // handed back so we can filter method- vs impl-level params, then
                // emit the deferred TYPE_PARAMS / IMPL_* / IS_PUB onto it here.
                std::vector<TypeParam> type_params;
                auto fn = lower_fn(m, lower_target, &type_params);
                // Trait-impl methods inherit visibility from the trait itself:
                // if the trait is reachable, its methods are callable (Rust
                // semantics).  The grammar does not allow `pub` on trait
                // methods, so force is_pub=true when lowering under a trait
                // impl block.  Inherent-impl methods (no trait_name) keep the
                // explicit `pub fn` / private split.
                if (!trait_name.empty()) fn.flag(dk::IS_PUB, true);
                overridden.insert(std::string(fn.view<lir_view::FunctionView>().name()));
                impl_method_syms.emplace_back(fn.view<lir_view::FunctionView>().name());
                // Also track base name so overloaded explicit methods block
                // their corresponding defaults (overloads share a base name).
                if (!trait_name.empty() && m.has_key(la::NAME)) {
                    auto raw = std::string(str_of(m.get(la::NAME.code)));
                    overridden.insert(lower_target + "__" + raw);
                }
                if (target_struct_tmpl || defer_host) {
                    // Add to struct template so mono clones it during struct instantiation.
                    // Drop impl/struct-level type params (mono re-injects them); keep
                    // method-level ones (e.g. `fn m<H>` on an `impl<T> Trait for Foo<T>`).
                    auto method_impl_tps = split_inherited_tparams_(type_params, impl_tps);
                    if (!type_params.empty()) {
                        auto a = fn.array(dk::TYPE_PARAMS);
                        for (auto& tp : type_params) a.push_fn_tparam(tp);
                    }
                    // Preserve impl-level type params with their bounds so mono
                    // can gate instantiation on bound satisfaction.
                    if (!method_impl_tps.empty()) {
                        auto a = fn.array(dk::IMPL_TYPE_PARAMS);
                        for (auto& tp : method_impl_tps) a.push_fn_tparam(tp);
                    }
                    // Structured impl self-type (`impl<T> Pin<&T>`): mono needs
                    // the pattern to map impl-level args ([T]) to the struct's
                    // concrete args ([&T]) — positional copy mis-names specs.
                    fn.type(dk::IMPL_TARGET_PATTERN, impl_target_typeref);
                    if (target_struct_tmpl)
                        lir_mirror_struct_append_method(prog, *target_struct_tmpl, fn.view<lir_view::FunctionView>());
                    else
                        prog.functions.push_back(fn.view<lir_view::FunctionView>());   // hosted by lower_program
                } else {
                    // CP-cm-16 follow-up: enum-impl path (impl<T,E> Trait for
                    // Result<Vec<T>, E>). Methods go to prog.functions with
                    // impl-level T,E flattened into fn.type_params (per the
                    // existing comment at mono_clone.cpp:4319). Carry the
                    // impl-target pattern so mono's instantiate_enum_templates
                    // can unify pattern↔receiver instead of positional binding.
                    if (!type_params.empty()) {
                        auto a = fn.array(dk::TYPE_PARAMS);
                        for (auto& tp : type_params) a.push_fn_tparam(tp);
                    }
                    fn.type(dk::IMPL_TARGET_PATTERN, impl_target_typeref);
                    prog.functions.push_back(fn.view<lir_view::FunctionView>());
                }
            } else if (code_of(m) == la::ASSOC_CONST_IMPL) {
                pending_doc_.clear();
                // g9/B121: emit a zero-arg accessor `Target__kassoc_<name>`
                // returning the const value, so a generic projection
                // `T::<name>` (lowered by try_lower_generic_assoc_const to a
                // `T__kassoc_<name>()` call that mono rewrites to
                // `Target__kassoc_<name>` once T is substituted) has a concrete
                // function to call. Only for concrete trait-impl targets;
                // generic-target / blanket assoc consts are out of scope (the
                // value could depend on the impl's type-params — a rarer
                // follow-up). The concrete `Target::<name>` read still uses the
                // direct assoc_const_impls_ value path (no accessor needed).
                if (!trait_name.empty() && impl_tps.empty() &&
                    !target_struct_tmpl && m.has_key(la::NAME) &&
                    m.has_key(la::VALUE)) {
                    auto cname = std::string(str_of(m.get(la::NAME.code)));
                    TypeRef ctype = m.has_key(la::TYPE)
                        ? resolve_type(map_of(m.get(la::TYPE.code))) : nullptr;
                    auto val = lower_expr(map_of(m.get(la::VALUE.code)));
                    if (ctype) builder().retype_expr(val, ctype);
                    namespace dk = lir_schema::decl_keys;
                    DeclBuilder acc(prog, lir_schema::decl::Code::Func, /*cap=*/40);
                    acc.str_always(dk::NAME, lower_target + "__kassoc_" + cname);
                    acc.str(dk::METHOD_BASE, "kassoc_" + cname);
                    acc.str(dk::PKG, cur_package_);
                    acc.type(dk::RET_TYPE, ctype ? ctype
                                            : (val ? expr_type(val) : void_t()));
                    acc.flag(dk::IS_PUB, true);
                    acc.str(dk::SOURCE_FILE, file_);
                    acc.str(dk::UNIT_KEY, cur_unit_key_);   // UnitGraph §1.2
                    {
                        std::vector<lir_view::StmtRef> acc_body;
                        acc_body.push_back(builder().stmt_return(val, 0));
                        acc.block(dk::BODY, lir_mirror_block(*cur_prog_, acc_body));
                    }
                    prog.functions.push_back(acc.view<lir_view::FunctionView>());
                    // The accessor is the impl's item for the const: a generic
                    // `T::CONST` reads it off the impl (ADR 0030 S8 row 6).
                    impl_method_syms.emplace_back(lower_target + "__kassoc_" + cname);
                }
            } else {
                // Non-fn impl item (assoc-type). Discard any sweep doc since
                // assoc-type docs are deferred to Phase A.3.
                pending_doc_.clear();
            }
        }
        pending_doc_.clear();
    }
    // A trait const the impl omits: the default is the impl's item as well, so
    // `X::K` at this impl's Self reads it (ADR 0030 S8 row 6), exactly as a
    // written const's accessor above.
    if (!trait_name.empty() && impl_tps.empty() && !target_struct_tmpl) {
        if (auto* ctit = find_trait_iter_scoped(trait_name)) {
            for (auto& ac : ctit->assoc_consts) {
                if (!ac.has_default || ac.default_value_ast.is_null()) continue;
                const std::string sym = lower_target + "__kassoc_" + ac.name;
                if (std::find(impl_method_syms.begin(), impl_method_syms.end(), sym) != impl_method_syms.end())
                    continue;
                lir::LExprPtr val;
                {
                    auto scope = default_body_scope_(holder_of_ast_(ac.default_value_ast));
                    val = lower_expr(map_of(ac.default_value_ast));
                }
                if (ac.type) builder().retype_expr(val, ac.type);
                namespace dk = lir_schema::decl_keys;
                DeclBuilder acc(prog, lir_schema::decl::Code::Func, /*cap=*/40);
                acc.str_always(dk::NAME, sym);
                acc.str(dk::METHOD_BASE, "kassoc_" + ac.name);
                acc.str(dk::PKG, cur_package_);
                acc.type(dk::RET_TYPE, ac.type ? ac.type : (val ? expr_type(val) : void_t()));
                acc.flag(dk::IS_PUB, true);
                acc.str(dk::SOURCE_FILE, file_);
                acc.str(dk::UNIT_KEY, cur_unit_key_);
                {
                    std::vector<lir_view::StmtRef> acc_body;
                    acc_body.push_back(builder().stmt_return(val, 0));
                    acc.block(dk::BODY, lir_mirror_block(*cur_prog_, acc_body));
                }
                prog.functions.push_back(acc.view<lir_view::FunctionView>());
                impl_method_syms.emplace_back(sym);
            }
        }
    }
    // Lower default methods from the trait that weren't overridden.
    if (!trait_name.empty()) {
        // #100: SCOPED, not bare. `traits_.find(trait_name)` answers for whichever
        // homonym owns the BARE slot, so a user `trait ExactSizeIterator` read the
        // STDLIB trait here while collect_impl (find_trait_iter_scoped) read the
        // user's. The two disagreeing is the whole defect: collect registered the
        // user method list, lower_impl_block synthesised the STDLIB default bodies
        // into the user impl and emitted them (MEASURED: `T ZqH__is_empty`, an
        // unqualified global, from a 5-line user file that never wrote is_empty).
        auto* tit = find_trait_iter_scoped(trait_name);
        if (tit) {
            for (auto& m : tit->methods) {
                // Blanket impls lower defaults under the synthetic `$blanket$…`
                // target (matching `lower_target` + the collect-side
                // registration) with Self = the blanket TypeVar, so the LIR
                // template `$blanket$Trait$Bound$T__method` exists for mono to
                // clone per concrete receiver. Without this, the call dispatched
                // by try_blanket_method_dispatch dangles to an empty stub.
                auto mangled = lower_target + "__" + m.name;
                // `where Self: Sized` (Ord::max) does not exist for an unsized
                // implementor (`impl Ord for str`) — Rust never instantiates it.
                // `impl … for str` has Self = `[u8]` as collect saw it, which no
                // target typeref records: a `Self: Sized` default is not
                // synthesised for it, as collect registers none.
                const bool dm_unsized_self = impl_unsized_self_.count(node_key_(node)) ||
                    (impl_target_typeref &&
                    (is_len_pointee(impl_target_typeref) ||
                     TypeRef(impl_target_typeref).kind() == LogosType::Kind::UnsizedDyn));
                if (m.has_default && !overridden.count(mangled) &&
                    !(m.requires_sized_self && dm_unsized_self)) {
                    // §8.5: per-method where-clause gate. A method like
                    // `fn max() where Item: Ord` is only synthesised for
                    // an impl whose concrete trait-arg satisfies the
                    // bound (Rust conditional-default semantics). For
                    // each (param_name, trait_name) bound: locate the
                    // trait-param's index, map to the impl's concrete
                    // arg, check `concrete: trait` via the recursive
                    // impls_ probe. A failing bound silently skips
                    // default synthesis — the method is unavailable
                    // for this impl. Blanket impls (Self = TypeVar) and
                    // generic-impl args (TypeVar args) defer: the
                    // concrete is unknown at sema, so synthesise the
                    // default template and let mono error if needed.
                    bool gate_skip = false;
                    if (!impl_is_blanket && !m.where_param_bounds.empty()) {
                        // A trait-arg that still mentions a TypeVar anywhere
                        // (`&T`, `Option<T>`, `(T,U)`, …) is NOT decidable at
                        // sema — the concrete is only known after mono
                        // substitutes the impl's params. Defer such gates to
                        // mono (which re-checks via `method_bound_ok`). The
                        // old shallow `kind()==TypeVar` test only deferred a
                        // bare top-level `T`, so `impl<T> Iterator<&T> for
                        // VecIter<T>` wrongly computed `&T: Ord` (always
                        // false) and SKIPPED synthesising `max`/`min` for
                        // every by-ref iterator. Recurse like mono's
                        // `contains_typevar`.
                        std::function<bool(TypeRef)> mentions_tv = [&](TypeRef t) -> bool {
                            if (!t) return false;
                            if (t.kind() == LogosType::Kind::TypeVar) return true;
                            if (t.kind() == LogosType::Kind::Error)   return true;
                            if (t.pointee() && mentions_tv(t.pointee())) return true;
                            if (t.elem()    && mentions_tv(t.elem()))    return true;
                            for (auto a : t.type_args())    if (mentions_tv(a)) return true;
                            for (auto e : t.tuple_elems())  if (mentions_tv(e)) return true;
                            for (auto p : t.closure_params())if (mentions_tv(p)) return true;
                            if (t.closure_ret() && mentions_tv(t.closure_ret())) return true;
                            return false;
                        };
                        for (auto& wb : m.where_param_bounds) {
                            // Find the trait-param index by name.
                            size_t pidx = SIZE_MAX;
                            for (size_t pi = 0; pi < tit->type_params.size(); ++pi)
                                if (tit->type_params[pi].name == wb.param_name) {
                                    pidx = pi; break;
                                }
                            if (pidx == SIZE_MAX) continue;
                            if (pidx >= impl_trait_args.size()) continue;
                            TypeRef concrete = impl_trait_args[pidx];
                            if (!concrete) continue;
                            TypeRef cv{concrete};
                            // Not fully concrete (any nested TypeVar/Error):
                            // defer to mono.
                            if (mentions_tv(cv)) continue;
                            if (!implements_(wb.trait_name, concrete)) {
                                gate_skip = true;
                                break;
                            }
                        }
                    }
                    if (gate_skip) continue;
                    // ADR 0061 D5: inherited from a less specific impl (collect registered none).
                    if (inherits_spec_item_(node, m.name)) continue;
                    // Push Self → target type; for generic impls include type params as TypeVars.
                    // The binding in force before THIS default is restored after it:
                    // a `&i32` / tuple target is bound once above, not re-derived from
                    // a name, so an `erase` left every later default without `Self`.
                    const bool dm_had_self = current_type_params_.count("Self") != 0;
                    const TypeRef dm_prev_self = dm_had_self ? current_type_params_["Self"] : TypeRef(nullptr);
                    TypeRef self_type = nullptr;
                    if (impl_is_blanket) {
                        self_type = make_typevar(target);
                    } else {
                        auto [spkg2, ssi2] = find_struct_by_name(target);
                        auto [dpkg2, dsi2] = find_datatype_by_name(target);
                        if (ssi2) {
                            if (impl_target_typeref && !TypeRef(impl_target_typeref).type_args().empty()) {
                                // A generic impl: Self is the impl's TARGET
                                // PATTERN, not base-name + positional impl
                                // params — that shape mis-unified a shaped
                                // target (`CopiedIter<I, &T>`: `.max()`
                                // inferred T=&i32) and mis-ordered one whose
                                // parameter list differs from the target's
                                // arguments (`impl<B, I> … for Mp<I, B>`).
                                self_type = impl_target_typeref;
                            } else if (!impl_tps.empty() && !ssi2->type_params.empty()) {
                                std::vector<TypeRef> tv_args;
                                for (auto& tp : impl_tps)
                                    tv_args.push_back(make_typevar(tp.name));
                                self_type = make_generic_struct(target, std::move(tv_args), {}, spkg2);
                            } else {
                                self_type = make_struct_type(target, spkg2);
                            }
                        } else if (dsi2) {
                            if (impl_target_typeref && !TypeRef(impl_target_typeref).type_args().empty()) {
                                self_type = impl_target_typeref;  // same shape rule
                            } else if (!impl_tps.empty() && !dsi2->type_params.empty()) {
                                std::vector<TypeRef> tv_args;
                                for (auto& tp : impl_tps)
                                    tv_args.push_back(make_typevar(tp.name));
                                self_type = make_generic_datatype(target, std::move(tv_args), {}, dpkg2);
                            } else {
                                self_type = make_datatype_type(target, dpkg2);
                            }
                        } else if (auto [epkg2, esi2] = find_enum_by_name(target); esi2) {
                            // An ENUM target. With no arm here Self kept the
                            // previous default's binding, which the restore
                            // after it had already undone, so every default
                            // after the first saw `Self` unbound (`self.get()`
                            // on `&<error>`).
                            if (impl_target_typeref) self_type = impl_target_typeref;
                            else self_type = make_enum_type(target, epkg2);
                        } else if (auto prim_t = lookup_type_by_name(target)) {
                            // impl Trait for <primitive> (isize / u32 / …):
                            // bind Self to the primitive type so default-body
                            // signatures referencing `&Self` resolve.
                            self_type = prim_t;
                        } else if (impl_target_typeref &&
                                   TypeRef(impl_target_typeref).kind() == LogosType::Kind::Array) {
                            // `impl<T, const N> Tr for [T; N]`: the header's type, as written.
                            self_type = impl_target_typeref;
                        }
                    }
                    if (self_type)
                        current_type_params_["Self"] = self_type;
                    auto elided_hdr = name_elided_header_regions_(tit->type_params, impl_trait_args);
                    auto dflt_params = bind_trait_param_defaults_(tit->type_params, impl_trait_args.size());
                    // Switch holder to the zone that owns the default AST node
                    // (may be a different module's zone for cross-module traits).
                    auto* saved_holder = holder_;
                    if (m.default_holder) holder_ = m.default_holder;
                    auto body_scope = default_body_scope_(m.default_holder);
                    namespace dk = lir_schema::decl_keys;
                    std::vector<TypeParam> type_params;
                    shadow_scope_ = &tit->lifetime_params;
                    // Implied bounds of the impl header (Rust: a type written
                    // in the header is well-formed there). `impl<'a, T>
                    // Iterator<&'a T> for SliceIter<'a, T>` implies `T: 'a`, and
                    // the default's body may name `Item` in a turbofish.
                    implied_type_lt_outlives_.clear();
                    {
                        std::function<void(TypeRef, const std::string&)> walk_implied =
                            [&](TypeRef t, const std::string& under) {
                            if (!t) return;
                            auto k = t.kind();
                            if (k == LogosType::Kind::Ref || k == LogosType::Kind::MutRef) {
                                std::string lt(t.lifetime());
                                walk_implied(t.pointee(), (lt.empty() || lt == "'_") ? under : lt);
                                return;
                            }
                            if (k == LogosType::Kind::TypeVar) {
                                if (!under.empty())
                                    // KEY-IDENTITY: a TYPE-PARAMETER name of the impl header being lowered, scoped to it
                                    // (cleared per impl) — not an entity name.
                                    implied_type_lt_outlives_[std::string(t.type_var_name())].push_back(under);
                                return;
                            }
                            for (auto a : t.type_args())   walk_implied(a, under);
                            for (auto e : t.tuple_elems()) walk_implied(e, under);
                            if (t.elem()) walk_implied(t.elem(), under);
                        };
                        for (auto ta : impl_trait_args) walk_implied(ta, "");
                        // The impl's associated types are header types too
                        // (`type Item = &'a T` implies `T: 'a`, as the trait
                        // argument `Iterator<&'a T>` did).
                        // (keyed in the impl's own zone: holder_ is the default body's here)
                        const std::string impl_key_here = node_key_(node, saved_holder);
                        if (auto iit = impl_items_by_node_.find(impl_key_here); iit != impl_items_by_node_.end())
                            for (auto& at : iit->second.types) walk_implied(at.type, "");
                    }
                    // `where Self::Item: Ord`: the item THIS impl names must meet
                    // it — a concrete item that does not is no method of the impl
                    // (the gate above, Rust-shaped); a generic one is re-gated in
                    // mono (WHERE_TYPE_BOUNDS below).
                    std::vector<std::pair<TypeRef, std::string>> proj_type_bounds;
                    std::vector<std::pair<TypeRef, TraitBound>> proj_assumed;
                    bool proj_skip = self_type &&
                                     !default_proj_bounds_hold_(m, tit, self_type, impl_trait_args, &proj_type_bounds,
                                                                &proj_assumed);
                    if (proj_skip) {
                        implied_type_lt_outlives_.clear();
                        shadow_scope_ = nullptr;
                        holder_ = saved_holder;
                        if (dm_had_self) current_type_params_["Self"] = dm_prev_self;
                        else current_type_params_.erase("Self");
                        continue;
                    }
                    // The body assumes what its where-clause states: under
                    // `Item = T`, `where Self::Item: IntoIterator` is `T: IntoIterator`.
                    // An item that IS a type parameter is also handed to
                    // push_type_params: lower_fn re-pushes the impl's params,
                    // which replaces a bound set here.
                    std::vector<std::string> proj_keys;
                    for (auto& [item, tb] : proj_assumed) {
                        // KEY-IDENTITY: an impl type parameter's name — not an entity name.
                        if (TypeRef(item).kind() == LogosType::Kind::TypeVar)
                            assumed_param_bounds_[std::string(TypeRef(item).type_var_name())].push_back(tb);
                        // KEY-IDENTITY: a type parameter's name, or a projection's spelling
                        // in the signature's namespace (Gap-3's key) — not an entity name.
                        std::string key = TypeRef(item).kind() == LogosType::Kind::TypeVar
                            ? std::string(TypeRef(item).type_var_name()) : type_str(item);
                        current_type_bounds_[key].push_back(tb);
                        proj_keys.push_back(std::move(key));
                    }
                    dm_tparam_alias_ = dm_alias_for_(m.type_params, impl_type_params_, self_type);
                    for (auto& tp : tit->type_params)
                        if (tp.is_const && tp.const_type) dm_const_param_types_[tp.name] = tp.const_type;
                    auto fn = lower_fn(map_of(m.default_ast), lower_target, &type_params);
                    dm_const_param_types_.clear();
                    dm_tparam_alias_.clear();
                    assumed_param_bounds_.clear();
                    for (auto& key : proj_keys) {
                        auto& v = current_type_bounds_[key];
                        if (!v.empty()) v.pop_back();
                        if (v.empty()) current_type_bounds_.erase(key);
                    }
                    impl_method_syms.emplace_back(fn.view<lir_view::FunctionView>().name());
                    implied_type_lt_outlives_.clear();
                    shadow_scope_ = nullptr;
                    holder_ = saved_holder;
                    fn.flag(dk::IS_PUB, true);  // default trait method inherits trait visibility
                    // §8.5: carry every per-method where-bound as a
                    // type-EXPRESSION bound, expressed in the impl's
                    // generic terms (the trait-arg `impl_trait_args[pidx]`,
                    // e.g. `&T` for `impl<T> Iterator<&T> for VecIter<T>`).
                    // Mono substitutes the subject with the clone's concrete
                    // args and re-gates via `method_bound_ok`. This is the
                    // real gate for compound-Item iterators: sema can only
                    // decide bare-concrete Items, so non-Ord ones
                    // (EnumPair<T>, [T;0], &[T]) are deferred here and
                    // rejected at mono — without it, deferral would
                    // synthesise `max`/`min` for every iterator and the
                    // `iter_max` body would fail to typecheck.
                    std::vector<std::pair<TypeRef, std::string>> where_type_bounds = proj_type_bounds;
                    if (!impl_is_blanket) {
                        for (auto& wb : m.where_param_bounds) {
                            size_t pidx = SIZE_MAX;
                            for (size_t pi = 0; pi < tit->type_params.size(); ++pi)
                                if (tit->type_params[pi].name == wb.param_name) {
                                    pidx = pi; break;
                                }
                            if (pidx == SIZE_MAX || pidx >= impl_trait_args.size()) continue;
                            TypeRef subj = impl_trait_args[pidx];
                            if (!subj) continue;
                            where_type_bounds.emplace_back(subj, wb.trait_name);
                        }
                    }
                    if (!where_type_bounds.empty()) {
                        auto a = fn.array(dk::WHERE_TYPE_BOUNDS);
                        for (auto& wb : where_type_bounds) a.push_wherebound(wb);
                    }
                    // Generic impl: the default method must travel as a struct-
                    // template method so mono clones it per concrete struct
                    // instantiation. Otherwise the bare-name template ends up as
                    // a free fn that mono only clones on explicit callsites —
                    // and dyn-trait dispatch is NOT a callsite.
                    if (target_struct_tmpl || defer_host) {
                        std::vector<TypeParam> impl_type_params = split_inherited_tparams_(type_params, impl_tps);
                        if (!type_params.empty()) {
                            auto a = fn.array(dk::TYPE_PARAMS);
                            for (auto& tp : type_params) a.push_fn_tparam(tp);
                        }
                        // §8.5: propagate where-clause TRAIT-param bounds
                        // (e.g. `Item: Ord`) onto the now-final
                        // impl_type_params so mono's `method_bound_ok`
                        // rejects a clone whose substituted concrete arg
                        // doesn't implement the required trait. Must run
                        // AFTER `impl_type_params = impl_tps` (which
                        // overwrites bounds added earlier).
                        for (auto& wb : m.where_param_bounds) {
                            size_t pidx = SIZE_MAX;
                            for (size_t pi = 0; pi < tit->type_params.size(); ++pi)
                                if (tit->type_params[pi].name == wb.param_name) {
                                    pidx = pi; break;
                                }
                            if (pidx == SIZE_MAX || pidx >= impl_trait_args.size()) continue;
                            TypeRef arg = impl_trait_args[pidx];
                            if (!arg) continue;
                            TypeRef av{arg};
                            if (av.kind() != LogosType::Kind::TypeVar) continue;
                            std::string tvname(av.type_var_name());
                            for (auto& tp : impl_type_params) {
                                if (tp.name != tvname) continue;
                                bool dup = false;
                                for (auto& b : tp.bounds)
                                    if (b.trait_name == wb.trait_name) { dup = true; break; }
                                if (!dup) {
                                    TraitBound tb;
                                    tb.trait_name      = wb.trait_name;
                                    tb.canonical_trait = wb.canonical_trait;
                                    tb.identity_trait  = wb.identity_trait;
                                    tb.trait_def       = wb.trait_def;
                                    tp.bounds.push_back(std::move(tb));
                                }
                                break;
                            }
                        }
                        if (!impl_type_params.empty()) {
                            auto a = fn.array(dk::IMPL_TYPE_PARAMS);
                            for (auto& tp : impl_type_params) a.push_fn_tparam(tp);
                        }
                        fn.type(dk::IMPL_TARGET_PATTERN, impl_target_typeref);
                        if (target_struct_tmpl)
                            lir_mirror_struct_append_method(prog, *target_struct_tmpl, fn.view<lir_view::FunctionView>());
                        else
                            prog.functions.push_back(fn.view<lir_view::FunctionView>());   // hosted by lower_program
                    } else {
                        // CP-cm-16 follow-up: parallel propagation for
                        // trait-default methods on enum-impl path.
                        if (!type_params.empty()) {
                            auto a = fn.array(dk::TYPE_PARAMS);
                            for (auto& tp : type_params) a.push_fn_tparam(tp);
                        }
                        fn.type(dk::IMPL_TARGET_PATTERN, impl_target_typeref);
                        prog.functions.push_back(fn.view<lir_view::FunctionView>());
                    }
                    if (dm_had_self) current_type_params_["Self"] = dm_prev_self;
                    else current_type_params_.erase("Self");
                }
            }
        }
    }
    // Restore the `Self` binding we overrode for a tuple-target impl.
    if (_restore_tuple_self) {
        if (_had_tuple_self) current_type_params_["Self"] = _saved_tuple_self;
        else current_type_params_.erase("Self");
    }
    // Clean up trait type params
    if (!trait_name.empty()) {
        // #100: SCOPED (see the ground at the default-body loop below/above).
        auto* tit = find_trait_iter_scoped(trait_name);
        if (tit) {
            for (auto& tp : tit->type_params)
                current_type_params_.erase(tp.name);
        }
    }
    // Clean up impl's own type params
    if (!impl_tps.empty()) { pop_type_params(impl_tps); impl_type_params_.clear(); }
    // The impl's associated types, and its constants' values ctfe'd (sema is the
    // only place that can) so mono can fold a `C::CONST` projection once C binds.
    if (!trait_name.empty()) {
        DeclArrayBuilder at_arr = ib.array(ik::ASSOC_TYPES);
        namespace ack = lir_schema::assoc_const_keys;
        constexpr uint64_t ASSOC_CONST_SCHEMA = lir_schema::stmt::Count + 17;
        DeclArrayBuilder ac_arr = ib.array(ik::ASSOC_CONSTS);
        if (auto iit = impl_items_by_node_.find(node_key_(node)); iit != impl_items_by_node_.end()) {
            for (auto& item : iit->second.types) {
                auto e = at_arr.submap(ASSOC_ENTRY_SCHEMA, 4);
                e.str_always(aek::AE_NAME, item.name);
                e.type(aek::AE_TYPE, item.type);
                if (!item.params.empty()) {
                    auto ps = e.array(aek::AE_PARAMS);
                    for (auto& p : item.params) ps.push_str(p);
                }
                if (!item.lt_params.empty()) {
                    auto ls = e.array(aek::AE_LT_PARAMS);
                    for (auto& l : item.lt_params) ls.push_str(l);
                }
            }
            for (auto& [cname, idx] : iit->second.consts) {
                if (idx >= impl_assoc_consts_.size()) continue;
                const AssocConstEntry& entry = impl_assoc_consts_[idx];
                if (entry.value_ast.is_null()) continue;
                auto v = ctfe_def_site_(entry.value_ast);
                if (!v) continue;   // non-const-foldable value — skip (used via accessor)
                auto e = ac_arr.submap(ASSOC_CONST_SCHEMA, 4);
                e.str_always(ack::AC_NAME, cname);
                e.i64(ack::AC_VALUE, v.value().i);
            }
        }
    }
    // doc: DEAD (never read post-store) — impl_doc consumed above, not mirrored.
    (void)impl_doc;
    if (!impl_method_syms.empty()) {
        auto ms = ib.array(ik::METHOD_SYMBOLS);
        for (auto& n : impl_method_syms) ms.push_str(n);
    }
        prog.impls.push_back(ib.view<lir_view::ImplView>());

    // ── Tag-dispatch: emit LDispatchEntry records ─────────────────────────
    // Conditions: trait has #[tag_dispatch(TS)], target is a concrete (non-generic)
    // datatype with a known type_code, impl is not a generic impl block.
    if (!trait_name.empty() && impl_tps.empty()) {
        std::string tag_system;
        for (auto& td : prog.traits) {
            // The tag system's registry base (ADR 0030 S9b): codegen composes
            // `<base>__read_tag` and keys the dispatch table by it.
            if (td.name() == trait_name) { tag_system = method_owner_base_(std::string(td.tag_dispatch_system())); break; }
        }
        if (!tag_system.empty()) {
            // Prefer the type_code from prog.structs (which has annotation-applied codes,
            // e.g. from #[type_code=N]).  Fall back to hash computation if not found.
            uint64_t tcode = 0;
            for (auto& sd : prog.structs) {
                // Skip entries with type_code==0: a zero entry means the
                // annotation hasn't been applied yet (or it's an unannotated
                // type), so breaking early would prevent finding a later entry
                // with the correct code (e.g. from a different imported file).
                if (sd.is_zoned() && sd.name() == target && sd.type_code() != 0) {
                    tcode = sd.type_code(); break;
                }
            }
            if (tcode == 0) {
                // Also check explicit_type_codes_ for types annotated but not yet in prog.structs.
                // Keys are fully-qualified ("pkg::Name"). Try the current package first
                // (for same-file impls), then the target type's own package (for impls
                // on foreign types, e.g. `impl WritEqual for WritString` in
                // package writ.equal — WritString was annotated in writ.string).
                auto target_fqn = cur_package_.empty() ? target : cur_package_ + "::" + target;
                auto eit = explicit_type_codes_.find(target_fqn);
                if (eit == explicit_type_codes_.end()) {
                    // For a generic-instantiation target ("Array$G1$AnyVal"),
                    // datatypes_ keys by the base name ("Array").  Strip the
                    // "$G..." suffix for the package lookup.
                    std::string base = target;
                    if (auto p = base.find("$G"); p != std::string::npos)
                        base = base.substr(0, p);
                    auto [bpkg, bsi] = find_datatype_by_name(base);
                    if (bsi) {
                        auto foreign_fqn = bsi->package + "::" + target;
                        eit = explicit_type_codes_.find(foreign_fqn);
                    }
                }
                if (eit != explicit_type_codes_.end()) {
                    tcode = eit->second;
                } else {
                    auto [tpkg2, tsi2] = find_datatype_by_name(target);
                    if (tsi2) {
                        std::string canon = tsi2->package + "::" + target;
                        auto hash = type_hash_23(canon);
                        uint64_t raw = type_hash_56bit(hash);
                        tcode = (raw < 128) ? (raw + 128) : raw;
                    }
                }
            }
            if (tcode != 0) {
                // Use traits_ (SemaTraitInfo) which has has_default; prog.traits (LTraitDef)
                // only has the signature, not the default-body flag.
                // #100: SCOPED (see the ground at the default-body loop below/above).
                auto* tit = find_trait_iter_scoped(trait_name);
                if (tit) {
                    for (auto& m : tit->methods) {
                        // Only emit entry if the method is actually lowered.
                        // A method exists iff: explicitly overridden OR has a default body.
                        auto mangled = lower_target + "__" + m.name;
                        if (!overridden.count(mangled) && !m.has_default) continue;

                        // Resolve the bare convention-name to the actual mangled
                        // symbol stored in funcs_ (unconditional mangling appends
                        // an `__f__sig` suffix to every fn).
                        std::string actual_sym = mangled;
                        for (auto* cand : find_func_candidates(mangled)) {
                            if (cand && !cand->symbol_name.empty()) {
                                actual_sym = cand->symbol_name;
                                break;
                            }
                        }

                        namespace dpk = lir_schema::dispatch_keys;
                        DeclBuilder de(prog, lir_schema::decl::Code::DispatchEntry, /*cap=*/8);
                        de.str(dpk::TAG_SYSTEM, tag_system);
                        de.str(dpk::TRAIT_NAME, trait_name);
                        de.str(dpk::METHOD_NAME, m.name);
                        de.str(dpk::FN_SYMBOL, actual_sym);
                        de.str(dpk::IMPL_TYPE_NAME, target);
                        de.i64(dpk::TYPE_CODE, (int64_t)tcode);
                        prog.dispatch_entries.push_back(de.view<lir_view::DispatchEntryView>());
                    }
                }
            }
        }
    }
}
// `where Self::Item: B` on a trait's default method: the item THIS impl names
// must meet B, or the default is no method of the impl (Rust: the method does
// not exist for it). A concrete item is decided here; a generic one goes to
// `deferred` for mono's re-gate (WHERE_TYPE_BOUNDS).
bool SemaChecker::default_proj_bounds_hold_(const SemaTraitMethodInfo& m, const SemaTraitInfo* tit,
                                            TypeRef self_type, const std::vector<TypeRef>& impl_trait_args,
                                            std::vector<std::pair<TypeRef, std::string>>* deferred,
                                            std::vector<std::pair<TypeRef, TraitBound>>* assumed,
                                            std::pair<TypeRef, std::string>* failed,
                                            const SemaSubst* method_args) {
    // A bound whose arguments name the method's own parameters (`Self::Item: PartialEq<O::Item>`
    // in `fn eq<O: IntoIterator>`) is no verdict on the impl: the method exists when some impl
    // could take the item, and the call judges the arguments.
    auto args_open = [&](const TraitBound& pb) {
        for (auto& ta : pb.type_args) if (ta && !type_is_concrete(ta)) return true;
        return false;
    };
    auto open_holds = [&](TypeRef t, const TraitBound& pb) {
        return obl::some_impl_takes_self(obl_table_now_(), obl_env_(), defs_.path(impl_trait_id(bound_identity_(pb))), t);
    };
    // At a call, the bound's arguments at the method's own arguments, projections reduced.
    std::vector<TraitBound> at_call;
    if (method_args && !method_args->empty()) {
        at_call.reserve(m.self_proj_bounds.size());
        for (auto& [an, pb] : m.self_proj_bounds) {
            TraitBound b = pb;
            for (auto& ta : b.type_args)
                if (ta) ta = normalize_concrete_projections_(subst_type_sema(ta, *method_args));
            at_call.push_back(std::move(b));
        }
    }
    size_t bi = 0;
    for (auto& [an, pb0] : m.self_proj_bounds) {
        const TraitBound& pb = at_call.empty() ? pb0 : at_call[bi];
        ++bi;
        if (an.empty()) {   // `where Self: B`: Self itself
            if (!self_type) continue;
            if (type_is_concrete(self_type) && args_open(pb)) {
                if (!open_holds(self_type, pb)) {
                    if (failed) *failed = {self_type, pb.trait_name};
                    return false;
                }
                if (deferred) deferred->emplace_back(self_type, pb.trait_name);
                if (assumed) assumed->emplace_back(self_type, pb);
            } else if (type_is_concrete(self_type)) {
                if (!implements_(bound_identity_(pb), self_type, pb.type_args)) {
                    if (failed) *failed = {self_type, pb.trait_name};
                    return false;
                }
            } else {
                if (deferred) deferred->emplace_back(self_type, pb.trait_name);
                if (assumed) assumed->emplace_back(self_type, pb);
            }
            continue;
        }
        const SemaTraitInfo* owner = nullptr;
        std::vector<const SemaTraitInfo*> work{tit};
        StrSet seen_t;
        for (size_t wi = 0; wi < work.size() && !owner; ++wi) {
            if (!seen_t.insert(trait_path(*work[wi])).second) continue;
            for (auto& at : work[wi]->assoc_types) if (at.name == an) owner = work[wi];
            for (auto& sp : work[wi]->supertraits)
                if (auto* st = find_trait_iter_scoped(sp.trait_name)) work.push_back(st);
        }
        if (!owner) continue;
        TypeRef item = project_assoc_(trait_path(*owner), self_type,
                                      owner == tit ? impl_trait_args : std::vector<TypeRef>{}, an);
        // A blanket impl's Self is its parameter: the item is `I::Item`, for
        // mono to decide per instance.
        if (!item && TypeRef(self_type).kind() == LogosType::Kind::TypeVar) {
            LogosTypeBuilder t;
            t.kind            = LogosType::Kind::AssocType;
            t.assoc_base      = self_type;
            t.trait_name      = owner->name;
            t.pkg_name        = owner->package;
            t.assoc_type_name = an;
            item = pool_->alloc(std::move(t));
        }
        if (!item) continue;
        if (type_is_concrete(item) && args_open(pb)) {
            if (!open_holds(item, pb)) {
                if (failed) *failed = {item, pb.trait_name};
                return false;
            }
            if (deferred) deferred->emplace_back(item, pb.trait_name);
            if (assumed) assumed->emplace_back(item, pb);
        } else if (type_is_concrete(item)) {
            if (!implements_(bound_identity_(pb), item, pb.type_args)) {
                if (failed) *failed = {item, pb.trait_name};
                return false;
            }
        } else {
            if (deferred) deferred->emplace_back(item, pb.trait_name);
            if (assumed) assumed->emplace_back(item, pb);
        }
    }
    return true;
}

// A call of trait method `method` on `self_type`: the item's `where Self::Item: B`
// not met is rustc's E0277 at the call (the method does not exist for it).
bool SemaChecker::default_where_refused_(std::string_view trait, std::string_view method, TypeRef self_type,
                                         const SemaSubst* method_args) {
    const SemaTraitInfo* tit = find_trait_iter_scoped(std::string(trait));
    if (!tit || !self_type) return false;
    for (auto& m : tit->methods) {
        if (m.name != method || m.self_proj_bounds.empty()) continue;
        std::pair<TypeRef, std::string> failed;
        if (default_proj_bounds_hold_(m, tit, self_type, {}, nullptr, nullptr, &failed, method_args)) return false;
        if (failed.first == self_type)
            error(std::format("the trait bound `{}: {}` is not satisfied (E0277): `{}::{}` requires it",
                              type_display(failed.first), failed.second, tit->name, m.name));
        else
            error(std::format("the trait bound `{}: {}` is not satisfied (E0277): `{}::{}` requires it of `{}`'s item",
                              type_display(failed.first), failed.second, tit->name, m.name, type_display(self_type)));
        return true;
    }
    return false;
}


bool SemaChecker::fn_in_metaprog_reach_(std::string_view name, bool method) {
    namespace lh = logos::writ;
    auto it = metaprog_reach_.find(cur_ast_idx_);
    if (it == metaprog_reach_.end()) {
        MetaprogReach reach;
        std::unordered_map<std::string, TinyMapView> fns;
        std::vector<TinyMapView> others;
        if (!cur_root_.is_null() && cur_root_.has_key(la::ITEMS)) {
            auto items = arr_of(cur_root_.get(la::ITEMS.code));
            for (uint64_t i = 0; i < items.size(); ++i) {
                auto item = map_of(items.get(i));
                if (item.is_null()) continue;
                if (code_of(item) != la::FN) others.push_back(item);
                else if (item.has_key(la::NAME))
                    fns.emplace(std::string(str_of(item.get(la::NAME.code))), item);
            }
        }
        std::vector<TinyMapView> work;
        for (auto& [n, item] : fns)
            if (fn_is_metaprog_handler(n) || fn_is_metaprog_keep(n)) work.push_back(item);
        // A file that holds a handler or a keep: its methods (impl, struct-inline,
        // trait default) all keep their bodies, since the JIT can call one
        // explicitly or implicitly (Drop, an operator, dyn dispatch), and the
        // free fns those bodies call are walked like a handler's.
        reach.methods = !work.empty();
        if (reach.methods) work.insert(work.end(), others.begin(), others.end());
        auto note = [&](AnyVal av) {
            if (av.is_null() || !av.is_pointer()) return;
            const uint8_t* pv = av.resolve();
            if (!pv || lh::TypeTag::read_before(pv).type_code() != lh::type_hash::WritString) return;
            std::string n(str_of(av));
            auto f = fns.find(n);
            if (f != fns.end() && !fn_is_metaprog_handler(n) && reach.fns.insert(n).second)
                work.push_back(f->second);
        };
        // A callee position (`f(..)`) or a fn named as a value (`map(f)`).
        std::function<void(TinyMapView)> walk = [&](TinyMapView n) {
            if (n.is_null()) return;
            int32_t c = code_of(n);
            if (c == la::CALL && n.has_key(la::CALLEE) && !n.has_key(la::RECEIVER)) note(n.get(la::CALLEE.code));
            if (c == la::VAR_REF && n.has_key(la::NAME)) note(n.get(la::NAME.code));
            uint64_t bm = n.bitmap();
            for (uint8_t key = 0; key < writ::TinyObjectMap::MAX_KEYS; ++key) {
                if (!(bm & (1ULL << key))) continue;
                AnyVal av = n.get(key);
                if (av.is_null() || !av.is_pointer()) continue;
                const uint8_t* pv = av.resolve();
                if (!pv) continue;
                uint64_t tc = lh::TypeTag::read_before(pv).type_code();
                if (tc == lh::type_hash::TinyObjectMap) walk(map_of(av));
                else if (tc == lh::type_hash::Array) {
                    auto arr = arr_of(av);
                    for (uint64_t i = 0; i < arr.size(); ++i) walk(map_of(arr.get(i)));
                }
            }
        };
        while (!work.empty()) {
            auto f = work.back(); work.pop_back();
            if (code_of(f) != la::FN) walk(f);
            else if (f.has_key(la::BODY)) walk(map_of(f.get(la::BODY.code)));
        }
        it = metaprog_reach_.emplace(cur_ast_idx_, std::move(reach)).first;
    }
    if (method) return it->second.methods;
    return it->second.fns.count(std::string(bare_fn_name(name))) > 0;
}

} // namespace logos::compiler
