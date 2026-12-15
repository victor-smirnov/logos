// ── D1 round 3 / F3: per-function BORROW-FLOW SUMMARIES ────────────────────
//
// THE DEFECT. `fn stash2(c: &C, v: &mut Vec<B>) { v.push(c.mk()); }` followed
// by `stash2(&c, &mut vs); c.bump(); *vs.get(0).p` compiled. Nothing at the
// CALL SITE is by-value borrow-carrying — the B is MANUFACTURED inside the
// callee out of its own `&`-param and stored through its `&mut` out-param — so
// none of round 1/2's rules (door 8b's by-value arg, door F's &mut-arg mirror)
// can fire. Every one of those rules reads only the callee's SIGNATURE, and the
// signature does not say where a borrow goes.
//
// THE SUMMARY. Per function, for each parameter i, which SINKS the loans rooted
// at i can reach: the RESULT, and/or each `&mut` parameter j. That is a finite
// lattice (params × (1 + params)) and the transfer functions only ever ADD, so
// a round-robin fixpoint over the whole program terminates — no "in progress =>
// bottom" default is needed for ordinary recursion or mutual recursion, which
// is the point (see the ABUSE-DIRECTION note below).
//
// WHY A FIXPOINT AND NOT A ONE-PASS BOTTOM-UP WALK. Both terminate. They differ
// in what they do at a CYCLE. A bottom-up walk must answer "what does this
// callee do?" while that callee is still being computed, and the only two
// answers are `bottom` (no flow — PERMISSIVE, a silent hole) and `top` (flows
// everywhere — OVER-REFUSING). Checking the exemption in the abuse direction:
// a permissive default is invisible to a green corpus by construction, so
// choosing it for ordinary recursion would write an unmeasurable hole into the
// design. The fixpoint needs no default there at all, which confines the
// permissive answer to the four genuinely-unavailable cases below, where it can
// be written down and pointed at.
//
// THE DOCUMENTED RESIDUAL HOLE. A callee whose BODY is not in this LProgram
// gets `available=false`, and every consumer then falls back to its pre-F3
// behaviour (signature elision) rather than tying everything to everything:
//   (a) is_extern() / is_metaprog_stub() — no body exists at all.
//       PROBE: any `extern fn`; body_available() returns false at the seed.
//   (c) a non-empty body_external_ref() — the body is a Writ ExternalRef that
//       was never materialized.
//       PROBE: a lazy-module callee; body_available() returns false.
//   (d) INDIRECT calls whose callee cannot be resolved to a summary — dyn
//       dispatch, fn-pointers that are not closures, and operator-desugared
//       calls whose resolved_symbol is empty and whose by_base fallback
//       disagrees (resolve_method_flow returns nullptr). Same conservative
//       route result_borrows_self takes.
//       PROBE: two same-named methods with DIFFERENT summaries and a receiver
//       type that narrows to neither ⇒ agree() returns nullptr.
//       ⚠ CLOSURES ARE NO LONGER IN THIS CLASS on the result path: see H4 in
//       taint_of and note_closure_caps in borrow_check.cpp.
//
//   (e) AN ARCHIVED CALLEE. A function whose declaration arrives from a
//       `-l` module archive reaches the consumer with NO BODY, so
//       body_available()'s final `f.body()` test answers false and the
//       summary is UNAVAILABLE. The door-F shape is therefore NOT caught
//       across an archive boundary: the leak compiles rc=0.
//       PROBE, both halves one command each:
//         logosc --emit-module tests/logos/bc_cross_archive/bcxa.module \
//                -o /tmp/libbcxa.a
//         LOGOS_DUMP_FLOWS=stash2 logosc <mutate-after twin> -l /tmp/libbcxa.a
//       Pinned as far as it honestly can be: fail/bc_d1r5_h6_local_body_twin
//       (the same program with the body in the consumer's file — REFUSES) and
//       pass/bc_d1r5_h6_cross_archive_admits (the archive links and the
//       read-before-mutate program runs). The leak itself is deliberately
//       NOT pinned — an `.expected` asserting that unsound code compiles
//       records the defect as intended.
//
// ⚠ D1 round 5 / H6 — THE CORRECTION, AND IT CUTS BOTH WAYS. Item (b) used to
// read "(b) from_binary_module() — a precompiled .writ0 in a `-L` archive", and
// round 5 deleted it as "false — not a hole", citing a measurement in which the
// cross-archive leak refused. THE PREDICATE CLAIM IS TRUE and stands:
// body_available() never tests from_binary_module, and measured on an archived
// `stash2` the flag reads 0 anyway. THE CONCLUSION WAS WRONG. Re-measured here
// against both the original probe archive and a freshly rebuilt one, the
// summary is UNAVAILABLE and the leak compiles rc=0. The archived function's
// probe reads `extern=0 stub=0 extref=0 body=0 from_binary_module=0` — it is
// not (a), not (c) and not (b); it is the plain null body, entered above as
// (e). Deleting a residual entry because its NAMED PREDICATE was the wrong one
// silently promoted an open hole to a closed one, which is a residual list
// failing in the direction a residual list is dangerous in.
//
// Closing (e) is not a gate tweak: an external body must be walked through the
// FOREIGN arena AND its foreign type pool (mono does this via
// writ::resolve_external_ref + a src_arena_ swap), while this walk reads
// `prog_.type_pool` throughout. Cross-arena summarisation is its own arc.
// Constraint (a) of the brief — over-refusing the ecosystem is worse than a
// documented residual hole — is what picks the fallback over a `top` default.
//
// PRE-MONO. ⚠ THIS PARAGRAPH USED TO SAY THE OPPOSITE, AND IT WAS HALF WRONG.
// It read "summaries are computed and consumed in the POST-mono pass only: the
// pre-mono `generic_templates_only` pass runs exclusivity-only over TypeVar
// bodies where neither is_borrow_carrying_type nor the callee resolution is
// meaningful". CALLEE RESOLUTION IS MEANINGFUL THERE — resolve_method_flow
// narrows by the receiver type and, when a TypeVar receiver narrows to
// nothing, falls to agree() over the same-named methods, which either answers
// or returns nullptr; being a TypeVar changes nothing about that. #83 measured
// the cost of the omission: a generic fn with NO call site is checked only in
// that pass, so its whole body was summary-blind. Summaries are now computed
// and consumed in BOTH passes (borrow_check.cpp, `borrow_check`). The move and
// region machinery stays off pre-mono — that part of the old sentence stands.

struct FlowSummary {
    bool                  available = false;
    // Bit i set ⇒ loans rooted at param i can reach the sink.
    uint64_t              to_result = 0;
    std::vector<uint64_t> to_outparam;   // indexed by the &mut param j
    std::vector<uint8_t>  is_outparam;
    uint32_t              nparams = 0;
    // ── #77: IS THIS SUMMARY EXACT, OR DID IT GUESS? ───────────────────────
    //
    // `to_result` / `to_outparam` are SOUND-BUT-OVER-APPROXIMATE by design:
    // when a callee's own body is unavailable (extern, metaprog stub, an
    // unmaterialized ExternalRef body — every FOREIGN-PACKAGE callee, #81),
    // `call_result_taint` takes the (a)-(d) fallback and ties the result to
    // EVERY borrowing operand. For the loan/exclusivity channels that is the
    // right conservatism: it can only extend a loan's lifetime.
    //
    // For the RETURN-escape channel it is not. MEASURED on the stdlib build:
    // `fn intern(scratch: &Writ, s: &String) -> str { let ws =
    // scratch.wstring(sstr(s)); return ws.as_str(); }` (stdlib/mem/wql/deem/
    // deem.logos:1062) summarises `result<-0x3` — it claims to retain `s` —
    // ONLY because `Writ::wstring` lives in logos_lang and is UNAVAILABLE
    // here. `wstring` copies the bytes into the arena (copy_bytes, wstring.
    // logos:58) and declares `&'a WString` tied to `self` alone, so the true
    // mask is `0x1` and rustc accepts every one of the three call sites
    // (tpl.logos:329/420/424) that this bit refused.
    //
    // `approx` is that distinction, recorded where it is known: true iff this
    // function's masks were computed using at least one guessed bit — its own
    // fallback, or a callee whose summary is itself approx. Monotone (never
    // cleared), so it is part of the same fixpoint as the masks.
    bool                  over_approx = false;
    // ── #77 round 2: WHAT "EXACT" IS ALLOWED TO MEAN, AND THE MEASUREMENT ──
    //
    // `over_approx` (round 1's `approx`) records bits GUESSED IN. It says
    // nothing about bits MISSED OUT, so an INCOMPLETE mask was labelled EXACT
    // and the #77 door — whose whole narrowing is "trust an EXACT mask" —
    // trusted it. MEASURED, the witness that started this:
    // `struct H { r: &i64 }  fn pick(h: H) -> &i64 { return h.r; }` printed
    // `result<-0  EXACT  (rounds=2)`, a claim the datum could not support.
    //
    // A second flag was BUILT for the missing half ("this walk reached a place
    // where a flow could exist and could not say") and then REMOVED, because
    // the measurement said the honest fix is upstream of it. A fire-print on
    // the three blind sites over one `stdlib/mem` module build reported:
    //   walk_stmt   default : Drop 119689, Continue 298   — and NOTHING else
    //   taint_of    default : 0
    //   indirect callee arm : 0
    // Drop is the END of a value's life and Continue carries nothing, so both
    // are no-ops, not blind spots — they are now explicit arms below and
    // `walk_stmt` is exhaustive over the 22 live statement kinds. With them
    // named, the flag was set ZERO times over the whole stdlib and its
    // consumer (a `usable()` filter that made `flow_of_call` decline an
    // under-approximate summary) fired ZERO times and moved no fixture. A
    // green nobody executes is worse than no flag, so it came out.
    //
    // WHAT MAKES "EXACT" HONEST NOW is therefore not a second bit, it is the
    // two enumerations plus the seed repair: `can_carry` sees the aggregates
    // it used to miss, `taint_of` states the kinds that carry nothing rather
    // than defaulting them, and `walk_stmt` has an arm for every kind that
    // exists. RE-DERIVE the claim by putting an fprintf on `taint_of`'s
    // `default:` (gated on `can_carry(t)`), on `walk_stmt`'s `default:`, and
    // on the indirect-callee `return 0` — if any of them counts, "EXACT" is
    // over-claiming again and the arm it names is the repair.
};
using FlowSummaryMap = std::unordered_map<std::string, FlowSummary>;

// The most parameters a summary can discriminate (one bit each). A function
// with more falls back to available=false — the documented (d)-class route,
// not a wrong answer.
static constexpr uint32_t kFlowMaxParams = 64;

static bool flow_eq(const FlowSummary& a, const FlowSummary& b) {
    return a.nparams == b.nparams && a.to_result == b.to_result &&
           a.to_outparam == b.to_outparam && a.over_approx == b.over_approx;
}

// Callee → summary resolution, shared by the summary pass and the checker.
//
// Post-mono a method call still carries the GENERIC template symbol
// (`…Vec__push__g__refmut_Vec$G1$T__T`), while the summaries are keyed by the
// SPECIALIZATION names that actually exist in the LProgram
// (`…Vec$G1$B__push__g__…`). Measured on f3_stash_leak: the direct
// resolved_symbol lookup misses every generic container method. So after the
// direct hit fails, narrow `by_base` by the RECEIVER'S CONCRETE TYPE — that is
// the same information mono used to pick the specialization — and only then
// fall back to "every same-named method agrees", the conservative route
// result_borrows_self already takes. Ambiguity ⇒ nullptr ⇒ the documented
// (d) hole, never a guess. (That paragraph is resolve_method_flow's, below;
// what follows is the FREE-CALL half of the same sentence.)
//
// ── #83: A MONO TEMPLATE KEY IS NOT A FUNCTION NAME ────────────────────────
//
// MEASURED (p_gen.logos, `[bc83-provcall]`): mono devirtualises a trait method
// call on a TypeVar receiver into a `Code::Call` whose callee it writes as its
// OWN worklist key — `K__thru` — while the function that key names is emitted
// as `p_gen.K__thru__f__ref_K__slice_u8`. The summaries are keyed by the LIR
// name, so `flow_of_call("K__thru")` misses and EVERY devirtualised generic
// method call is summary-blind on the result path. That, not a resolver
// disagreement, is #83's root: `resolve_method_flow` is never even entered,
// because post-mono the node is no longer a MethodCall.
//
// The key is exactly `bare_fn_name(name)` — the signature tail (`__f__`/
// `__g__`) and the package prefix stripped — so the miss is repaired by
// indexing the functions under that spelling and asking agree() when the
// direct lookup fails. NARROWED to symbols that carry NO signature tail: a
// FULLY MANGLED callee that misses is a genuinely unknown callee (extern,
// archived — residuals (a)/(e), #81's seam), and guessing there would widen a
// population this ticket did not price.
static bool symbol_is_mono_key(std::string_view s) {
    return s.find("__f__") == std::string_view::npos &&
           s.find("__g__") == std::string_view::npos;
}

static const FlowSummary* resolve_call_flow(const FlowSummaryMap& flows,
                                            std::string_view symbol,
                                            const FnIndex* idx = nullptr) {
    if (symbol.empty()) return nullptr;
    auto it = flows.find(std::string(symbol));
    if (it != flows.end() && it->second.available) return &it->second;
    if (!idx || !symbol_is_mono_key(symbol)) return nullptr;
    auto bit = idx->by_bare.find(std::string(bare_fn_name(symbol)));
    if (bit == idx->by_bare.end() || bit->second.empty()) return nullptr;
    const FlowSummary* first = nullptr;
    for (lir_view::FunctionView f : bit->second) {
        auto fit = flows.find(std::string(f.name()));
        if (fit == flows.end() || !fit->second.available) return nullptr;
        if (!first) { first = &fit->second; continue; }
        if (!flow_eq(*first, fit->second)) return nullptr;
    }
    return first;
}

static const FlowSummary* resolve_method_flow(const FlowSummaryMap& flows,
                                              const FnIndex& idx,
                                              const TypePoolImpl* pool,
                                              lir_view::EMethodCallView v) {
    if (auto* s = resolve_call_flow(flows, v.resolved_symbol(), &idx)) return s;
    auto it = idx.by_base.find(std::string(v.method()));
    if (it == idx.by_base.end() || it->second.empty()) return nullptr;
    TypeRef recv_t = v.receiver() ? v.receiver().type(pool) : TypeRef(nullptr);

    auto agree = [&](const std::vector<lir_view::FunctionView>& cands)
            -> const FlowSummary* {
        const FlowSummary* first = nullptr;
        for (lir_view::FunctionView f : cands) {
            auto* s = resolve_call_flow(flows, f.name());
            if (!s) return nullptr;
            if (!first) { first = s; continue; }
            if (!flow_eq(*s, *first)) return nullptr;
        }
        return first;
    };

    // D1 round 4 / N0 — THE PEEL, AND WHY IT IS A SECOND TIER RATHER THAN A
    // WIDENING. `fn stash3(c: &C, k: &mut Keep) { k.v.push(c.mk()); }` compiled.
    // The receiver is a FIELD PROJECTION, so `recv.type(pool)` is the
    // expression's VALUE type `Vec<B>`, while `ps[0].type(pool)` of the callee
    // is the self parameter's type `&mut Vec<B>`. The comparison below is
    // pointer identity over interned types, so it narrowed to ZERO candidates
    // for EVERY field-projection receiver of a generic method, and control fell
    // to `agree(it->second)` — where the program held both
    // `Vec$G1$B__push` (result<-0 out0<-0x2) and `Vec$G1$i32__push`
    // (UNAVAILABLE). agree() returns nullptr on the first unavailable sibling,
    // so this was not even a value disagreement: narrowing WOULD have found the
    // right summary, and the permissive (d) route was taken for want of a peel.
    //
    // The exact tier runs FIRST and still decides whenever it can. That is what
    // keeps a `&self` overload distinguishable from a `&mut self` overload of
    // the same name on the same base type, and `Vec<B>` from `&Vec<B>` — and it
    // is what the param-root spelling (`fn stash2(c: &C, v: &mut Vec<B>)`,
    // receiver `v` a VarRef of type `&mut Vec<B>`) already matches on today, so
    // the peel must not disturb it. Hence: peel BOTH sides, and only when the
    // exact tier came back empty.
    //
    // The peeled tier can only ever SHRINK the candidate set relative to the
    // `agree(it->second)` fallback it replaces, never grow it, so it cannot
    // admit a summary that the fallback would have rejected on disagreement
    // grounds alone — and a peeled tie between two genuinely different
    // specializations still goes through agree(): ambiguity ⇒ nullptr ⇒ the
    // documented (d) hole, never a guess.
    //
    // NOT a consumer concern: ps[0].type is read ONLY inside this loop (all
    // five consumers of the resolved summary — summary_of_method's two callers,
    // the two flow_of_method sites in prov, and apply_flow_outparams — read the
    // receiver-first OPERAND indexing convention, which the peel does not
    // touch).
    auto peel = [](TypeRef t) {
        while (t && (t.kind() == LogosType::Kind::Ref ||
                     t.kind() == LogosType::Kind::MutRef))
            t = t.pointee();
        return t;
    };
    if (recv_t) {
        std::vector<lir_view::FunctionView> narrowed;
        for (lir_view::FunctionView f : it->second) {
            auto ps = f.params();
            if (ps.empty()) continue;
            if (ps[0].type(pool) == recv_t) narrowed.push_back(f);
        }
        if (!narrowed.empty()) return agree(narrowed);
        if (TypeRef rb = peel(recv_t)) {
            for (lir_view::FunctionView f : it->second) {
                auto ps = f.params();
                if (ps.empty()) continue;
                if (peel(ps[0].type(pool)) == rb) narrowed.push_back(f);
            }
            if (!narrowed.empty()) return agree(narrowed);
        }
    }
    return agree(it->second);
}

class FlowSummarizer {
public:
    FlowSummarizer(const lir::LProgram& prog, const TypeSets& ts,
                   const FnIndex& idx, FlowSummaryMap& out)
        : prog_(prog), ts_(ts), idx_(idx), out_(out) {}

    // ── D1 round 5 / H2: ITERATE TO CONVERGENCE, DO NOT CAP ────────────────
    //
    // THE DEFECT. `kMaxRounds = 8` was documented as "belt-and-braces", but a
    // round-robin fixpoint visits functions in DECLARATION order, so a chain
    // `s0 -> s1 -> ... -> s7` propagates exactly one link per round when the
    // callers are declared BEFORE the callees and the whole chain in ONE round
    // when they are declared after. Measured on the ladder 4/7/8/9/12:
    // caller-first refused at depth 4 and 7 and ADMITTED the leak at 8, 9, 12;
    // callee-first refused at every depth. The cap turned a semantically inert
    // property — the order two functions happen to appear in the file — into
    // the verdict, and in the PERMISSIVE direction.
    //
    // ⚠ AND IT WAS INVISIBLE. `rounds_used()` is read only inside the
    // LOGOS_DUMP_FLOWS block; nothing in the compiler ever saw the cap being
    // hit. It is also not a proxy for a wrong answer: depth 7 caller-first
    // already reported rounds=9 (cap exhausted) with a SOUND answer. So there
    // is no assertion over rounds_used() that could have caught this — the fix
    // has to be the iteration itself.
    //
    // TERMINATION IS A THEOREM, NOT A CAP. The state is, per available
    // function, `to_result` (nparams bits) plus `to_outparam[j]` (nparams bits
    // for each of the nparams sinks): a finite bitmask lattice of exactly
    // `Σ_f nparams_f · (1 + nparams_f)` bits over the whole program. Every
    // write is `|=` (recompute() returns `grew` only when a bit that was 0
    // became 1) and no path ever clears a summary bit, so the state is
    // monotonically increasing in a finite lattice ⇒ the ascending chain is
    // finite ⇒ the round that reports no change is reached.
    //
    // THE BOUND IS DERIVED, NOT CHOSEN. A round that returns `changed` set at
    // least one of those bits, so at most `total_bits` rounds can report a
    // change and the loop exits on round `total_bits + 1` at the latest.
    // `total_bits + 1` is therefore UNREACHABLE BY CONSTRUCTION, and reaching
    // it means monotonicity itself is broken (a summary bit was cleared, or a
    // transfer function is not deterministic) — a compiler bug, not an input.
    // Hence a hard internal error there, never a permissive answer: an
    // exhausted budget that silently returns the current state is exactly the
    // defect being removed.
    void run() {
        seed();
        uint64_t total_bits = 0;
        for (auto& [nm, s] : out_) {
            (void)nm;
            if (!s.available) continue;
            // +1 for #77's `approx` bit — it is part of the same monotone
            // lattice and `recompute` reports it through the same `grew`, so
            // the derived round bound has to count it or the ICE could fire on
            // a legitimate final propagation round.
            // +1 for #77's `over_approx` bit — it is part of the same monotone
            // lattice and `recompute` reports it through the same `grew`, so
            // the derived round bound has to count it or the ICE could fire on
            // a legitimate final propagation round.
            total_bits += static_cast<uint64_t>(s.nparams) * (1ull + s.nparams) + 1ull;
        }
        for (rounds_used_ = 1;; ++rounds_used_) {
            bool changed = false;
            for_each_fn([&](lir_view::FunctionView f) {
                changed |= recompute(f);
            });
            if (!changed) return;
            if (rounds_used_ > total_bits)
                flow_ice("inter-procedural fixpoint exceeded its derived bound",
                         rounds_used_, total_bits);
        }
    }
    uint32_t rounds_used() const { return rounds_used_; }
    uint32_t max_body_passes() const { return max_body_passes_; }

private:
    [[noreturn]] static void flow_ice(const char* what, uint64_t got,
                                      uint64_t bound) {
        fprintf(stderr,
                "internal compiler error: borrow-flow summary: %s "
                "(iteration %llu > bound %llu). The summary lattice is finite "
                "and the transfer functions are monotone, so this is "
                "unreachable by construction; refusing to answer.\n",
                what, (unsigned long long)got, (unsigned long long)bound);
        std::abort();
    }

    const lir::LProgram& prog_;
    const TypeSets&      ts_;
    const FnIndex&       idx_;
    FlowSummaryMap&      out_;
    uint32_t             rounds_used_ = 0;
    uint32_t             max_body_passes_ = 0;

    // per-function working state
    std::unordered_map<std::string, uint64_t> taint_;
    // D1 round 12 / A1: the enclosing loops' (label, break_slot) pairs, so a
    // `break v` can name the slot it deposits into. The checker keeps the same
    // fact on its LoopFrame; this is the summarizer's half of the SAME rule,
    // added in the same step because the two walkers may not drift again
    // (round 8's invariant, re-charged by A0 in this very round).
    std::vector<std::pair<std::string, std::string>> loop_slots_;
    // H0: local -> the places it reborrows (see note_alias). Monotone within a
    // body; cleared per function alongside taint_.
    // D1 round 8: the SAME store and the SAME resolve as the checker's `refs_`
    // and the pre-pass's `prescan_refs_` — this instance's policy is MONOTONE
    // (see RefGraph). What used to be a local `std::unordered_map` + a local
    // `each_root` is now the shared one.
    RefGraph alias_;
    std::vector<std::string>                  pnames_;
    std::vector<TypeRef>                      ptypes_;
    uint64_t                                  result_taint_ = 0;
    bool                                      body_changed_ = false;
    // #77: set by `call_result_taint` whenever a bit in this body's masks came
    // from a GUESS (no callee summary, or an approx one). Reset per body run
    // beside `result_taint_`; folded into the summary in `recompute`.
    bool                                      body_over_approx_  = false;

    template <class F> void for_each_fn(F&& f) {
        for (auto& fn : prog_.functions)       f(lir_view::FunctionView(fn));
        for (auto& fn : prog_.specializations) f(lir_view::FunctionView(fn));
        for (auto& sd : prog_.structs)
            sd.each_method([&](lir_view::FunctionView m) { f(m); });
    }

    // MEASURED, not assumed: `from_binary_module()` is NOT a hole by itself.
    // The driver skips those functions for CHECKING ("already borrow-checked
    // when THEIR layer was built"), but their bodies ARE materialized in this
    // LProgram — and they have to be read here, because a post-mono call site
    // still names the GENERIC template symbol, and every stdlib generic
    // (`Vec::push`, the whole container plane) is exactly a from_binary_module
    // template. Excluding them left f3_stash_leak's summary EMPTY (measured:
    // `stash2: result<-0` with no out-flow) and F3 open for every generic
    // container. The residual hole is therefore only "no body at all":
    // is_extern / metaprog stub / an unmaterialized ExternalRef body / a null
    // body — plus the (d) indirect-call class at the resolution site.
    static bool body_available(lir_view::FunctionView f) {
        if (!f) return false;
        if (f.is_extern() || f.is_metaprog_stub()) return false;       // (a)
        if (f.body_external_ref().aid.value != 0) return false;         // (c)
        return static_cast<bool>(f.body());
    }

    void seed() {
        for_each_fn([&](lir_view::FunctionView f) {
            if (!f) return;
            FlowSummary s;
            auto params = f.params();
            s.nparams = static_cast<uint32_t>(params.size());
            if (!body_available(f) || s.nparams > kFlowMaxParams) {
                out_[std::string(f.name())] = s;   // available = false
                return;
            }
            s.available = true;
            s.to_outparam.assign(s.nparams, 0);
            s.is_outparam.assign(s.nparams, 0);
            const auto* pool = prog_.type_pool.impl();
            // ── D1 round 13 / P3: AN OUT-PARAM NEED NOT BE A `&mut` ────────
            //
            // THE DEFECT (one-variable mask pair, measured):
            //   fn stashv(h: H,      c: &C) { h.r.push(c.mk()); }
            //       → `stashv__f__H__ref_C: result<-0`            no out bit
            //   fn stashv(h: &mut H, c: &C) { h.r.push(c.mk()); }
            //       → `stashv__f__refmut_H__ref_C: result<-0 out0<-0x2`
            // Same body, only the parameter MODE differs. A by-value aggregate
            // that transitively holds a `&mut` is an out-param in the only
            // sense this mask means: a write through that field reaches the
            // CALLER's object, because the reference was copied, not the
            // referent. `bc_holds_mut_ref_type` is round 10's predicate for
            // exactly this question and lived 176 lines from this loop without
            // ever being consulted here.
            //
            // It cannot widen the mask on its own: `to_outparam[j]` is still
            // computed by the body walk, so a param that is never written
            // through keeps a zero row and every consumer skips it
            // (`if (!fs->is_outparam[j] || !fs->to_outparam[j]) continue`).
            for (uint32_t i = 0; i < s.nparams; ++i)
                if (is_mut_ref(params[i].type(pool)) ||
                    bc_holds_mut_ref_type(ts_, params[i].type(pool)))
                    s.is_outparam[i] = 1;
            out_[std::string(f.name())] = std::move(s);
        });
    }

    // Can a value of this type carry a borrow?
    //
    // A TypeVar / AssocType / ImplTrait answers YES. Post-mono a call site
    // still names the GENERIC template symbol (`Vec__push__g__…`, not
    // `Vec$G1$B__push__g__…` — measured on f3_stash_leak), so the summary that
    // gets consulted is the one computed over the TypeVar body. If `T` were
    // read as "cannot carry", `Vec::push` would summarise as storing NOTHING
    // and F3 would stay open for every generic container — the by_base
    // fallback cannot rescue it either, because `Vec<i64>::push` and
    // `Vec<B>::push` then DISAGREE and disagreement means "unavailable".
    // Saying YES here is a statement about the CALLEE's shape only; whether a
    // borrow is actually present is decided at the call site from the concrete
    // ARGUMENT's type, which is what keeps f3_scalar_control admitted
    // (`v.push(c.v)` — the argument is an i64, so nothing flows).
    bool can_carry(TypeRef t) const {
        if (!t) return false;
        auto k = t.kind();
        if (k == LogosType::Kind::TypeVar || k == LogosType::Kind::AssocType ||
            k == LogosType::Kind::ImplTrait)
            return true;
        // A RAW POINTER carries whatever was stored through it. `box_new` is
        // the load-bearing case: `let p = alloc(…) as *mut T; p[0] = val;
        // return Box { ptr: p };` — the flow val → result goes through a raw
        // store, and without Ptr here `Box::new` summarised as retaining
        // NOTHING and F4's closure/`Box<&i64>` leaks re-opened (measured: both
        // flipped back to rc=0). Saying yes here only ever ADDS flows, i.e.
        // makes the summary more conservative, never more permissive.
        if (k == LogosType::Kind::Ptr) return true;
        // A CLOSURE value carries its captures, and an ERASED trait object
        // carries whatever the concrete value held — both are the F4 shapes,
        // and `is_ref_kind` says no to the OWNING forms (`Box<dyn Fn>`'s
        // payload). Measured: without Closure here, `Box$G1$|| -> i64__new`
        // summarised `result<-0` and f4_closure_leak stayed rc=0.
        if (k == LogosType::Kind::Closure || k == LogosType::Kind::UnsizedDyn || dyn_pointee_of(t))
            return true;
        // ── D1 round 11 / X2: AN AGGREGATE THAT HOLDS A `&mut` CAN CARRY ───
        //
        // THE DEFECT, measured at the SUMMARY and not at a verdict.
        // `fn peel3(h: Inner) -> &mut Vec<B> { return h.r; }` summarised
        // `result<-0` while its by-REF twin (`h: &mut Inner`) summarised
        // `result<-0x1` — the same body, the same projection, two answers.
        // `Inner { r: &mut Vec<B> }` is a plain struct: not a ref, not
        // `#[borrow_carrying]` (that attribute is about a `&` FIELD), not
        // loan-carrying — so a BY-VALUE aggregate param was never seeded in
        // `recompute`, and `taint_of`'s VarRef arm answered 0 for it as well.
        // Both gates read THIS predicate, which is why the fix is one line
        // here and not two at the sites: the question they ask is the same
        // one, "could a borrow travel in this value?".
        //
        // Round 10 / SP1 gave the STORE path the `bc_holds_mut_ref_type`
        // treatment for the same reason ("a deposit could be written through
        // this value"); the RESULT path is that question read the other way —
        // a borrow can be EXTRACTED from anything that transitively holds a
        // `&mut`. Saying yes only ever ADDS flows, exactly like the Ptr and
        // Closure arms above.
        //
        // MEASURED over the whole stdlib (lang/mem/lcm/std, ~21.9k summaries,
        // all four compile rc=0): 204 functions gain a flow line they did not
        // have, ZERO lose one, and the only masks that CHANGE rather than
        // appear are `Option<&mut i32>::unwrap_or`'s (result<-0x2 → 0x3 — the
        // receiver holds the `&mut`, which is true and was missing). Compile
        // time within noise (mem 85.2s on / 85.9s off).
        //
        // ── #77 round 2 / SEED: THE `&` HALF OF X2 ─────────────────────────
        //
        // X2 above closed the `&mut` half and stopped there, so the SHARED
        // twin stayed open with the same one-variable signature:
        //   `struct H { r: &i64 }  fn pick(h: H) -> &i64 { return h.r; }`
        //     → `result<-0  EXACT`   (measured, LOGOS_DUMP_FLOWS=pick)
        // — an INCOMPLETE mask that the #77 door then trusted, admitting
        // `let t = 9; let h = H{r:&t}; return pick(h);` at rc=0. Both gates
        // this predicate feeds (the `recompute` seed and `taint_of`'s
        // VarRef/FieldRead arms) ask the same question, so the repair is one
        // term here and not two at the sites — the same argument X2 makes.
        return bc_holds_any_ref_type(ts_, t) ||
               bc_is_borrow_carrying_type(ts_, t) ||
               bc_loan_carrying_type(ts_, t) ||
               bc_holds_mut_ref_type(ts_, t);
    }

    // ── #77 round 2 / SEED, THE OTHER HALF: A STORED SHARED BORROW COPIED ──
    // OUT THROUGH A `&` IS NOT A BORROW OF THE REFERENCE.
    //
    // This is the rule prov_of's MethodCall arm has stated since D1 round 3 —
    // "a FAT value result ties only when the method's own signature borrows
    // self: `Vec<str>::get -> T` copies a STORED borrow out, its lifetime is
    // the element's, not the receiver's (Rust parity)" — written for the
    // PROJECTION spelling, which the summarizer's walk never had.
    //
    // WHY IT LANDS IN THE SAME STEP AS THE SEED WIDENING, AND NOT LATER. The
    // widening makes `can_carry` true for every aggregate that transitively
    // holds a `&`, which is what lets `pick(h: H) -> &i64 { return h.r; }`
    // finally report `result<-0x1`. Without this half it ALSO makes every
    // `str` copied out of a `&`-param report a retention of that param.
    // MEASURED — the full-rebuild RED LIST of the widening alone was 6, all in
    // `wql/plan_walker.logos:walk_program_params` (5 × "cannot borrow 'prm' as
    // mutable", 1 × "cannot borrow 'pick_ap'"), every one of them an
    // AccessPlan built out of `prm.relc_ty[i]` / `prm.relc_name[i]` — `str`
    // views of the QUERY SOURCE TEXT that happen to be STORED in `prm`, whose
    // lifetime has nothing to do with the `&MacroParams` they were read
    // through. Logos has no lifetime parameters, so the elision this restates
    // is the whole model: `&'b Foo` holding `&'a str` hands back `&'a str`.
    //
    // ⚠ SHARED ONLY. A `&mut` FIELD is NOT copyable — `h.r` on `h: &mut Inner`
    // is a REBORROW and is tied to the reference, which is exactly round 11 /
    // X2's `result<-0x1` and must not move. The predicate therefore asks for a
    // non-mut ref kind, and the by-VALUE receiver (`h: H`) is untouched: its
    // root is not a reference at all, so the seed's whole point survives.
    bool stored_shared_extract(lir_view::ExprRef e) const {
        using namespace lir_view;
        using Code = lir_schema::expr::Code;
        const auto* pool = prog_.type_pool.impl();
        TypeRef t = e.type(pool);
        // The extracted value must itself be a COPYABLE borrow.
        if (!t || t.kind() == LogosType::Kind::MutRef) return false;
        if (!is_ref_kind(t)) return false;
        // Walk the projection spine to its root; a `&mut` step anywhere makes
        // the whole chain a reborrow, not a copy.
        ExprRef cur = e;
        int hops = 0;
        while (cur && hops++ < 64) {
            TypeRef ct = cur.type(pool);
            if (ct && ct.kind() == LogosType::Kind::MutRef) return false;
            switch (cur.kind()) {
                case Code::FieldRead:  cur = EFieldReadView{cur}.receiver();  continue;
                case Code::TupleIndex: cur = ETupleIndexView{cur}.receiver(); continue;
                case Code::IndexRead:  cur = EIndexReadView{cur}.receiver();  continue;
                case Code::SliceIndex: cur = ESliceIndexView{cur}.slice();    continue;
                case Code::SlicePtr:   cur = ESlicePtrView{cur}.slice();      continue;
                case Code::Deref:      cur = EDerefView{cur}.operand();       continue;
                default: break;
            }
            break;
        }
        if (!cur) return false;
        TypeRef rt = cur.type(pool);
        return rt && rt.kind() == LogosType::Kind::Ref;
    }

    const FlowSummary* summary_of_call(std::string_view symbol) const {
        return resolve_call_flow(out_, symbol, &idx_);
    }
    const FlowSummary* summary_of_method(lir_view::EMethodCallView v) const {
        return resolve_method_flow(out_, idx_, prog_.type_pool.impl(), v);
    }

    // ── D1 round 5 / H0: A LOCAL HOLDING A &mut REBORROW *IS* ITS REFERENT ──
    //
    // THE DEFECT. One inert line — a reborrow local between the `&mut`
    // parameter (or the `&mut self` field) and the store — erased the whole
    // out-param flow:
    //     fn stash(c: &C, v: &mut Vec<B>) { let r: &mut Vec<B> = v;
    //                                       r.push(c.mk()); }
    // summarised `result<-0` (measured) while the one-line-less twin
    // summarised `result<-0 out1<-0x1`. call_effects deposits the source bits
    // on `root_of(args[j])` — which is the ALIAS local `r` — while recompute()
    // reads back `taint_of_name(pnames_[j])`, the PARAM name, and nothing ever
    // propagates from one to the other.
    //
    // ONE CONCEPT, NOT A PATCH AT EACH END. `r` is not a second place that
    // happens to be correlated with `v`; through a `&mut` reborrow it IS `v`'s
    // place. So the two ends are made the SAME SLOT rather than the deposit
    // being mirrored: `each_root` is the single choke point both the read
    // (taint_of_name) and the write (add_taint) go through. The checker's
    // mirror of this same concept is `rehome_reborrow` (borrow_check.cpp), and
    // it is the same sentence about the same fact.
    //
    // WHY A VECTOR AND NOT A SINGLE NAME. The map must be MONOTONE: the body
    // is walked repeatedly to a fixpoint (H3), so a later `r = w;` may not
    // RETARGET what an earlier pass already deposited. Unioning the roots is
    // the conservative resolution — more places co-hold, never fewer.
    //
    // ⚠ THE ADMIT DIRECTION. A `&mut` that is a FRESH borrow of a
    // materialized statement-temporary (`__rtmp_N`, which dies at the end of
    // the statement) has no referent to re-home to; tying it would make every
    // rvalue-receiver method call retain. Those are excluded by name, using
    // the same `is_materialized_temp_name` predicate prov_of already uses.
    // Control: h0_alias_admit / h0b_field_admit must stay admitted.
    void note_alias(const std::string& name, lir_view::ExprRef val) {
        using namespace lir_view;
        using Code = lir_schema::expr::Code;
        // ⚠ NOT THE DISCARD BINDING. MEASURED ON THE FULL BUILD: `fn
        // emit_lexer(cg: &mut Codegen, w: &mut CodeWriter) { let _ = cg;
        // let _ = w; }` (tools/peg_gen_logos) recorded BOTH params as roots of
        // the single name `_`, and since a deposit goes to every root, `cg` and
        // `w` swapped bits — the summary grew `out0<-0x2 out1<-0x1` out of a
        // function with an EMPTY body, and emit_all was refused twice over
        // ("cannot borrow 'cg' as mutable: already mutably borrowed"). `_` is a
        // discard, never a place, so it can never be a reborrow of anything.
        // D1 round 8: the SHAPE enumeration is no longer written here. The old
        // three-kind gate (VarRef/AddrOf/AddrOfTemp) is exactly U1's root, and
        // it was written out three times in two files; `ref_source_places` is
        // the one walker. This side is keyed by NAME (taint_ is), so a dotted
        // source place is charged to its ROOT — `let r = h.r;` makes a deposit
        // on `r` a deposit on `h`, which is the conservative direction.
        // ── D1 round 9 / S1: THE FEEDING IS THE SAME, THE POLICY IS NOT ────
        //
        // THE DEFECT (measured with LOGOS_DUMP_FLOWS):
        //   fn stash(c: &C, v: &mut Vec<B>) { let mut h: Inner = Inner { r: v };
        //                                     h.r.push(c.mk()); }
        // printed NO summary line for `stash` at all — `out1` lost entirely —
        // while the local-alias twin (`let r: &mut Vec<B> = v;`) prints
        // `result<-0 out1<-0x1`. Round 8 unified the shape walker, the store
        // and the resolve, but note_alias was still reached from exactly two
        // call sites (walk_stmt's Let and Assign) behind a gate on the whole
        // VALUE's type, and a struct literal is not a `&mut`: the field store
        // never entered `alias_`, so `call_effects`' deposit on `h` never
        // reached the parameter `v`.
        //
        // THE FIX is the enumeration, not a third door: `each_ref_store` is
        // the one walk (shared with the checker's note_struct_lit_reborrows
        // and the pre-pass's prescan_reborrow), and what stays here is this
        // instance's POLICY — both ends charged to their ROOT, because this
        // map is keyed by NAME (`taint_` is), and MONOTONE `add`, because the
        // body is walked to a fixpoint. Charging `h.r -> v` as `h -> v` is the
        // conservative direction: a deposit reaches MORE places, never fewer.
        //
        // U2 — THE `&mut`-ONLY GATE STAYS, and it is now a MEASURED decision
        // rather than an un-widened hedge. It is applied per STORED VALUE, not
        // to the whole `let`'s value — that was the part that made a struct
        // literal invisible. Widening it to `Ref|MutRef` (the checker's rule
        // since R7a) was BUILT and measured against the narrow gate:
        //   • bc_d1 + ctr_family corpus: 733155 `[flow]` lines, byte-identical
        //     under both gates; ctest 118/118 under both;
        //   • stdlib `mem` package: 6706 wide-only edges, 14 function
        //     summaries gain a bit (e.g. plan_stamp_src out0 0x10 -> 0x14),
        //     the package still compiles, no verdict moves;
        //   • the direct witness (`struct Hs { s: &C }`, a SHARED param ref
        //     stored into a field and laundered into an out-param) is admitted
        //     by BOTH gates — the widening does not close it. That leak is a
        //     separate hole in `taint_of`'s read path, not in this gate.
        // The structural reason there is no consumer: this map's edges are
        // only consumed as deposit destinations (`add_taint` walks them), and
        // a DEPOSIT needs a write — an out-param, a field/index write — which
        // needs a `&mut` path. A shared reborrow can never be written through,
        // so the extra edges can only ever strengthen a summary that no
        // witness asked to be stronger. A widening with no consumer is a
        // hedge; it is not taken, and the measurement above is the pair.
        if (name.empty() || name == "_" || !val) return;
        const auto* pool = prog_.type_pool.impl();
        each_ref_store(name, val, [&](const std::string& place,
                                      lir_view::ExprRef v) {
            // U2 — D1 round 10 / SP0+SP1: the gate now also admits a stored
            // AGGREGATE that transitively holds a `&mut`. r9's own measurement
            // retired a DIFFERENT and narrower widening (Ref|MutRef, whose
            // extra edges are shared reborrows that can never be written
            // through, hence no consumer); this one has its consumer measured:
            //   h.i = inn;        // gate=REJECT, edge h -> inn never added
            //   let inn = h.i;    // gate=REJECT, edge inn -> h never added
            // In both, `inn.r -> v` WAS recorded and the deposit landed on the
            // OTHER root, so each_root never crossed and the summary was lost
            // WHOLE (LOGOS_DUMP_FLOWS printed no line at all for the callee).
            // An aggregate holding a `&mut` is a write path, which is exactly
            // what an alias edge is consumed for.
            if (!v) return;
            TypeRef vt_u2 = v.type(pool);
            if (!is_mut_ref(vt_u2) && !bc_holds_mut_ref_type(ts_, vt_u2)) return;   // U2
            // ── D1 round 11 / X3: THE EDGE IS BETWEEN PLACES, NOT ROOTS ──
            //
            // THE DEFECT (over-refusal). `fn wire3(dst: &mut Two, a: &mut
            // Vec<B>, z: &mut Vec<B>) { dst.x = a; dst.y = z; }` summarised
            // `out1<-0x4 out2<-0x2` beside the true `out0<-0x6`: rooting the
            // destination recorded `dst -> a` AND `dst -> z`, so a deposit
            // into ONE field spread to the other field's referent and the
            // summary manufactured a `a <-> z` edge that the body never
            // writes. Keyed by the stored PLACE (`dst.x -> a`, `dst.y -> z`)
            // the two stop meeting. The out-param channel still answers about
            // the WHOLE parameter — recompute folds every sub-place back to
            // the root at the boundary, which is where the coarsening belongs.
            //
            // The SOURCE side is a place for the same reason: rooting it turns
            // `inn -> h.i` into `inn -> h`, and `inn.r` then resolves to `h.r`
            // instead of `h.i.r`. Admissibility (`_`, `__rtmp_N`) is still
            // asked of the ROOT — it is a fact about the binding.
            std::string droot = ref_place_root(place);
            if (droot.empty() || droot == "_" || is_materialized_temp_name(droot)) return;
            const std::string& dst = place;
            std::vector<std::string> srcs;
            ref_source_places(v, pool, srcs);
            for (auto& p : srcs) {
                std::string rroot = ref_place_root(p);
                if (rroot.empty() || is_materialized_temp_name(rroot)) continue;
                if (p == dst) continue;
                alias_.add(dst, p);
            }
        });
    }

    // A `&mut` value that is a reborrow of places only (`o`, `&mut *o`, `&mut x.f`), each one an alias
    // edge's source: its loans are those places', reached through the edge.
    bool rebinds_to_places_(lir_view::ExprRef val) const {
        if (!val) return false;
        const auto* pool = prog_.type_pool.impl();
        if (!is_mut_ref(val.type(pool))) return false;
        std::vector<std::string> srcs;
        ref_source_places(val, pool, srcs);
        if (srcs.empty()) return false;
        for (auto& p : srcs) {
            std::string r = ref_place_root(p);
            if (r.empty() || r == "_" || is_materialized_temp_name(r)) return false;
        }
        return true;
    }

    // `name` and every place it reborrows, transitively — RefGraph::each_root,
    // the one resolve shared with the checker.
    template <class F>
    void each_root(const std::string& name, F&& f) const {
        // X3: place-keyed edges need the PREFIX-AWARE walk (RefGraph::
        // each_root_place). One choke point still, as H0 requires — the read
        // (taint_of_name) and the write (add_taint) both come through here.
        alias_.each_root_place(name, std::forward<F>(f));
    }

    // Total popcount of the intra-procedural state — the monotone measure the
    // body fixpoint's termination argument is written over.
    uint64_t taint_weight() const {
        uint64_t w = static_cast<uint64_t>(__builtin_popcountll(result_taint_));
        for (auto& [n, m] : taint_) { (void)n; w += __builtin_popcountll(m); }
        return w;
    }

    uint64_t taint_of_name(const std::string& n) const {
        uint64_t m = 0;
        each_root(n, [&](const std::string& r) {
            auto it = taint_.find(r);
            if (it != taint_.end()) m |= it->second;
        });
        return m;
    }
    void add_taint(const std::string& n, uint64_t bits) {
        if (n.empty() || !bits) return;
        each_root(n, [&](const std::string& r) {
            uint64_t& slot = taint_[r];
            if ((slot | bits) != slot) { slot |= bits; body_changed_ = true; }
        });
    }

    // Root binding of a place expression, stripping &/&mut/field/index/deref.
    std::string root_of(lir_view::ExprRef e) const {
        using namespace lir_view;
        using Code = lir_schema::expr::Code;
        const auto* pool = prog_.type_pool.impl();
        while (e) {
            switch (e.kind()) {
                case Code::VarRef:     return std::string(EVarRefView{e}.name());
                case Code::AddrOf:     return std::string(EAddrOfView{e}.var_name());
                case Code::AddrOfTemp: e = EAddrOfTempView{e}.inner();      continue;
                case Code::FieldRead:  e = EFieldReadView{e}.receiver();    continue;
                case Code::TupleIndex: e = ETupleIndexView{e}.receiver();   continue;
                case Code::IndexRead:  e = EIndexReadView{e}.receiver();    continue;
                case Code::SliceIndex: e = ESliceIndexView{e}.slice();      continue;
                case Code::Deref:      e = EDerefView{e}.operand();         continue;
                case Code::Cast:       e = ECastView{e}.operand();          continue;
                default: return {};
            }
        }
        (void)pool;
        return {};
    }

    // Raw-pointer locals that point at storage a parameter OWNS (a call's or a
    // field's pointer), not at the parameter's own referent (`a as *mut T`):
    // the summary has no levels, so `*pa = *pb` through the latter would charge
    // the caller's `&mut` loan itself.
    std::set<std::string> buffer_ptrs_;
    void note_buffer_ptr_(const std::string& name, lir_view::ExprRef val) {
        using Code = lir_schema::expr::Code;
        if (!val) return;
        TypeRef t = val.type(prog_.type_pool.impl());
        if (!t || TypeRef(t).kind() != LogosType::Kind::Ptr) return;
        for (;;) {   // `a as *mut T`, `&mut *a as *mut T`: the parameter's referent
            if (!val) return;
            if (val.kind() == Code::Cast) val = lir_view::ECastView{val}.operand();
            else if (val.kind() == Code::AddrOfTemp) val = lir_view::EAddrOfTempView{val}.inner();
            else if (val.kind() == Code::Deref) val = lir_view::EDerefView{val}.operand();
            else break;
        }
        if (val.kind() != Code::VarRef && val.kind() != Code::AddrOf) buffer_ptrs_.insert(name);
    }
    // The type of the variable root_of finds, when a VarRef names it.
    TypeRef root_var_type_(lir_view::ExprRef e) const {
        using namespace lir_view;
        using Code = lir_schema::expr::Code;
        const auto* pool = prog_.type_pool.impl();
        while (e) {
            switch (e.kind()) {
                case Code::VarRef:     return e.type(pool);
                case Code::AddrOfTemp: e = EAddrOfTempView{e}.inner();      continue;
                case Code::FieldRead:  e = EFieldReadView{e}.receiver();    continue;
                case Code::TupleIndex: e = ETupleIndexView{e}.receiver();   continue;
                case Code::IndexRead:  e = EIndexReadView{e}.receiver();    continue;
                case Code::SliceIndex: e = ESliceIndexView{e}.slice();      continue;
                case Code::Deref:      e = EDerefView{e}.operand();         continue;
                case Code::Cast:       e = ECastView{e}.operand();          continue;
                default: return {};
            }
        }
        return {};
    }
    // X3: the DOTTED destination place a write names ("h.i.r"), falling back
    // to the root whenever the shape walker cannot name one (an index or a
    // tuple step makes the rest unnameable, and `ref_source_places` says so by
    // handing back the bare root). One walker, as round 8 requires.
    std::string dest_place_of(lir_view::ExprRef e) const {
        std::string root = root_of(e);
        if (root.empty()) return root;
        std::vector<std::string> ps;
        ref_source_places(e, prog_.type_pool.impl(), ps);
        if (ps.size() == 1 && ref_place_root(ps[0]) == root) return ps[0];
        return root;
    }

    // DEFECT 3's peel. Entered ONLY from a Cast INTO a can_carry target whose
    // operand does not can_carry, i.e. the program itself has just declared
    // "this integer is an address". Walks the arithmetic spine ungated and
    // unions the taint of every leaf that can carry one. `depth` bounds it
    // against a pathological expression tree only; the LIR is a tree, so no
    // cycle is possible.
    uint64_t addr_arith_taint(lir_view::ExprRef e, int depth = 0) {
        using namespace lir_view;
        using Code = lir_schema::expr::Code;
        if (!e || depth > 64) return 0;
        const auto* pool = prog_.type_pool.impl();
        TypeRef t = e.type(pool);
        if (can_carry(t)) return taint_of(e);
        switch (e.kind()) {
            case Code::BinOp: {
                EBinOpView v{e};
                return addr_arith_taint(v.lhs(), depth + 1) |
                       addr_arith_taint(v.rhs(), depth + 1);
            }
            case Code::Unary:
                return addr_arith_taint(EUnaryView{e}.operand(), depth + 1);
            case Code::Cast:
                return addr_arith_taint(ECastView{e}.operand(), depth + 1);
            default:
                return 0;
        }
    }

    // Which params' loans this expression's VALUE may carry.
    uint64_t taint_of(lir_view::ExprRef e) {
        using namespace lir_view;
        using Code = lir_schema::expr::Code;
        if (!e) return 0;
        const auto* pool = prog_.type_pool.impl();
        TypeRef t = e.type(pool);
        switch (e.kind()) {
            case Code::VarRef:
                return can_carry(t) ? taint_of_name(std::string(EVarRefView{e}.name())) : 0;
            case Code::AddrOf:
                return taint_of_name(std::string(EAddrOfView{e}.var_name()));
            case Code::AddrOfTemp: {
                BorrowPlace bp = extract_borrow_place(EAddrOfTempView{e}.inner(), pool);
                if (!bp.root.empty()) return taint_of_name(bp.root);
                return taint_of(EAddrOfTempView{e}.inner());
            }
            case Code::FieldRead:
                if (stored_shared_extract(e)) return 0;    // #77 r2 / SEED
                return can_carry(t) ? taint_of(EFieldReadView{e}.receiver()) : 0;
            case Code::TupleIndex:
                if (stored_shared_extract(e)) return 0;    // #77 r2 / SEED
                return can_carry(t) ? taint_of(ETupleIndexView{e}.receiver()) : 0;
            case Code::IndexRead:
                if (stored_shared_extract(e)) return 0;    // #77 r2 / SEED
                return can_carry(t) ? taint_of(EIndexReadView{e}.receiver()) : 0;
            case Code::SliceIndex:
                if (stored_shared_extract(e)) return 0;    // #77 r2 / SEED
                return can_carry(t) ? taint_of(ESliceIndexView{e}.slice()) : 0;
            // ── #71/#72 round / DEFECT 1: `s.as_ptr()` ON A SLICE IS A NODE ─
            //
            // THE DEFECT, one variable measured at the SUMMARY:
            //   fn pp(s: &[i64])  -> *const u8 { return s.as_ptr(); }
            //       → `pp__f__slice_i64: result<-0`          (no arm)
            //   fn pp(s: &String) -> *const u8 { return s.as_ptr(); }
            //       → `pp__f__ref_String: result<-0x1`       (MethodCall arm)
            // Same body, same method NAME, two answers — because on a slice
            // receiver sema lowers `as_ptr` to a `SlicePtr` NODE and this
            // switch had no arm for it, so it fell to `default: return 0`.
            // `each_sub_expr` (below) and the checker's `scan_uses_expr` /
            // consuming walker BOTH carry a SlicePtr arm; the summarizer's
            // walker was the one that drifted. Same `can_carry` gate as its
            // Deref / IndexRead / SliceIndex neighbours — this is the same
            // question ("could a borrow travel in this value?"), reached
            // through the slice's data pointer instead of through a field.
            case Code::SlicePtr:
                return can_carry(t) ? taint_of(ESlicePtrView{e}.slice()) : 0;
            case Code::Deref:
                return can_carry(t) ? taint_of(EDerefView{e}.operand()) : 0;
            // ── DEFECT 5 (found while bite-proving 2+3, SAME class) ────────
            // `p.byte_add(n)` is NOT a MethodCall by the time this walker sees
            // it: sema_expr lowers the raw-pointer arithmetic built-ins to a
            // dedicated `PtrArith` node (sema_expr.cpp mk_arith / ByteAdd), so
            // the typed spelling of the very round trip defects 2+3 repair fell
            // to `default: return 0` even with them in place. Measured after
            // 1-4 landed: `fn pq(p:*const i64,n:i64)->*const i64 { return
            // p.byte_add(n*8); }` still summarised `result<-0`. The result
            // derives from the POINTER operand; the offset is an integer.
            case Code::PtrArith:
                return can_carry(t) ? taint_of(EPtrArithView{e}.ptr()) : 0;
            // ── DEFECT 2+3: THE INTEGER ROUND TRIP DECAYS THE STATIC TYPE ──
            //
            // THE DEFECT, one variable:
            //   fn pq(p: *const i64) -> *const i64 { return p; }
            //       → `result<-0x1`
            //   fn pq(p: *const i64) -> *const i64 {
            //       return (p as i64 + 8i64) as *const i64; }
            //       → `result<-0`
            // `each_sub_expr` (below) has BinOp and Unary arms; `taint_of` had
            // neither, so ANY arithmetic on an address severed the chain.
            //
            // ⚠ AND A `can_carry`-GATED BinOp/Unary ARM DOES NOT FIX IT, which
            // is why there is no such arm here. In `(p as i64 + 8i64) as
            // *const i64` the outer Cast's type is `*const i64` (can_carry
            // YES) but the BinOp it wraps is typed `i64` (can_carry NO), so a
            // gated arm still answers 0; dropping the gate instead would make
            // every integer expression in the program a taint carrier. MEASURED
            // (fire-print, this round): a gated `Code::BinOp` arm and a gated
            // `Code::Unary` arm executed ZERO times over the probe set, the
            // whole stdlib and examples/deem_memoria_showcase — a BinOp can
            // never be pointer-typed (`p + 1i64` is rejected by sema: "left
            // must be numeric, got *const i64") and generic bodies, the only
            // place a BinOp is TypeVar-typed, are never summarised
            // (generic_templates_only skips the FlowSummarizer). Two dead arms
            // were written, measured dead, and removed rather than shipped
            // green-over-never-executed.
            //
            // THE PEEL IS THE REPAIR. The address is recoverable only by
            // knowing that a Cast INTO a pointer/reference re-attaches
            // provenance to whatever integer expression produced it. Entered ONLY from a Cast whose target can_carry and
            // whose operand cannot: walk the integer expression's BinOp /
            // Unary / Cast spine UNGATED, and take `taint_of` of every leaf
            // whose OWN type can_carry (the `p as i64` operand `p`). Ordinary
            // integer arithmetic is untouched — nothing enters the peel unless
            // the program itself said "this integer is an address" by casting
            // it back into a pointer.
            case Code::Cast: {
                if (!can_carry(t)) return 0;
                ExprRef op = ECastView{e}.operand();
                if (!op) return 0;
                TypeRef ot = op.type(pool);
                if (can_carry(ot)) return taint_of(op);
                return addr_arith_taint(op);
            }
            case Code::StructLit: {
                uint64_t m = 0;
                EStructLitView{e}.each_field_value([&](ExprRef fv){ m |= taint_of(fv); });
                return m;
            }
            case Code::TupleLit: {
                uint64_t m = 0;
                ETupleLitView{e}.each_elem([&](ExprRef el){ m |= taint_of(el); });
                return m;
            }
            case Code::ArrLit: {
                uint64_t m = 0;
                EArrLitView{e}.each_elem([&](ExprRef el){ m |= taint_of(el); });
                return m;
            }
            case Code::EnumLitData: {
                uint64_t m = 0;
                EEnumLitDataView{e}.each_payload([&](ExprRef pl){ m |= taint_of(pl); });
                return m;
            }
            case Code::SliceLit:
                return taint_of(ESliceLitView{e}.base());
            case Code::IfExpr: {
                EIfExprView v{e};
                return taint_of(v.then_val()) | taint_of(v.else_val());
            }
            case Code::BlockExpr: {
                EBlockExprView v{e};
                if (auto b = v.block()) walk_block(b);
                return taint_of(v.result());
            }
            case Code::MatchExpr: {
                EMatchExprView v{e};
                uint64_t scrut = taint_of(v.scrut());
                uint64_t m = 0;
                v.each_arm([&](EMatchArmRef arm) {
                    bind_pat(arm.pat(), scrut);
                    m |= taint_of(arm.value());
                });
                return m;
            }
            case Code::ClosureBox: {
                // R0: each capture's taint is its source place's.
                EClosureBoxView cv{e};
                uint64_t m = 0, i = 0;
                // ADR 0053 R8b: a narrow capture's source is its place; the env holds what its root does.
                cv.each_capture_name([&](std::string_view cap){
                    auto src = cv.capture_source(i);
                    while (src && cv.capture_field_type(prog_.type_pool.impl(), i) &&
                           (src.kind() == Code::FieldRead || src.kind() == Code::TupleIndex || src.kind() == Code::Deref))
                        src = src.kind() == Code::FieldRead ? EFieldReadView{src}.receiver()
                            : src.kind() == Code::TupleIndex ? ETupleIndexView{src}.receiver() : EDerefView{src}.operand();
                    ++i;
                    m |= src ? taint_of(src) : taint_of_name(std::string(cap));
                });
                return m;
            }
            // ── D1 round 5 / H4: A CLOSURE CALL'S RESULT ───────────────
            //
            // THE DEFECT. `let f = || -> B { return c.mk(); }; return f();`
            // summarised as carrying NOTHING (measured rc=0 against rc=1 for
            // the inlined `return c.mk();`), and so did the out-param sink
            // `vs.push(f())`. taint_of's switch had arms for Call and
            // MethodCall only, so a ClosureCall fell to `default: return 0` —
            // it never even reached call_result_taint, which means the
            // documented (d) fallback ("tie the result to the ref /
            // by-value-bc OPERANDS") was never executed here. And had it been,
            // it would still have been VACUOUS: a closure's provenance lives
            // in its CAPTURES, and captures are not operands of the call —
            // the only operands are the closure value and the explicit args,
            // and in the leak shape there are no explicit args at all.
            //
            // THE FIX. The result inherits from the CLOSURE VALUE operand.
            // taint_of already has a ClosureBox arm that unions the captures'
            // taint into the closure local, so `taint_of(callee)` is exactly
            // "what this closure can hand back" and no new state is needed;
            // can_carry() already answers YES for Kind::Closure.
            //
            // A GENUINE FN POINTER IS NOT A CLOSURE and keeps the current
            // behaviour: the discriminator is the CALLEE EXPRESSION'S TYPE
            // KIND (Closure), not the expression code — FnPtrCall is the
            // spelling a closure local also gets in some lowerings, so
            // switching on the code alone would decide the wrong question.
            // Control: h4_closure_scalar_admit / h4_closure_out_admit stay
            // admitted (an i64-returning closure carries nothing).
            case Code::ClosureCall:
            case Code::FnPtrCall: {
                ExprRef callee = e.kind() == Code::ClosureCall
                    ? EClosureCallView{e}.callee() : EFnPtrCallView{e}.callee();
                if (!callee) return 0;
                TypeRef ct = callee.type(pool);
                // ── D1 round 6 / G1: A GENUINE FN POINTER IS NOT SILENT ───
                // The `return 0` below was written for the CLOSURE rule, but
                // it also swallowed every real fn-pointer call — so a function
                // whose ONLY borrow-flow edge is an indirect call summarised as
                // carrying NOTHING. Measured: `fn via(g: fn(&C) -> B, c: &C,
                // vs: &mut Vec<B>) { vs.push(g(c)); }` produced an empty
                // summary, so `via(mkd, &c, &mut vs); c.bump();` leaked in the
                // CALLER even though the caller's own call is an ordinary Call.
                // Fixing only the call sites in borrow_check.cpp cannot reach
                // this one: the fact is missing from the summary itself.
                //
                // A fn pointer inside a body being summarised is opaque here
                // (typically a PARAMETER — the very shape that motivates this),
                // so it takes the documented (d) route: `call_result_taint`
                // with a null summary ties the result to every borrowing
                // operand. That is the same conservatism a summary-less direct
                // Call already gets, and it can only EXTEND a loan.
                if (ct && ct.kind() == LogosType::Kind::FnPtr) {
                    if (!can_carry(t)) return 0;
                    std::vector<ExprRef> args;
                    EFnPtrCallView{e}.each_arg([&](ExprRef a){ args.push_back(a); });
                    return call_result_taint(/*s=*/nullptr, args,
                                             /*has_recv=*/false, t);
                }
                // #77 round 2: neither a fn pointer nor a closure VALUE —
                // an indirect callee this walker cannot name at all. Silence
                // here is a guess in the permissive direction; say so.
                // A `dyn Fn*` object (ADR 0052 D5) is called like the closure it erases.
                if (!ct || (ct.kind() != LogosType::Kind::Closure &&
                            ct.handle_kind().fn == TypeRef::FnFamily::Unstated)) return 0;
                if (!can_carry(t)) return 0;
                uint64_t m = taint_of(callee);
                auto add_arg = [&](ExprRef a) {
                    if (!a) return;
                    TypeRef at = a.type(pool);
                    if (is_plain_ref_kind(at) ||
                        bc_is_borrow_carrying_type(ts_, at) ||
                        bc_loan_carrying_type(ts_, at))
                        m |= taint_of(a);
                };
                if (e.kind() == Code::ClosureCall) EClosureCallView{e}.each_arg(add_arg);
                else                               EFnPtrCallView{e}.each_arg(add_arg);
                // #77: a closure body is never summarised — this arm is
                // signature elision over the captures and the args, i.e. the
                // same guess `call_result_taint`'s fallback makes.
                if (m) body_over_approx_ = true;
                return m;
            }
            case Code::Call: {
                ECallView v{e};
                std::vector<ExprRef> args;
                v.each_arg([&](ExprRef a){ args.push_back(a); });
                return call_result_taint(summary_of_call(v.callee()), args,
                                         /*has_recv=*/false, t);
            }
            case Code::MethodCall: {
                EMethodCallView v{e};
                std::vector<ExprRef> args;
                args.push_back(v.receiver());
                v.each_arg([&](ExprRef a){ args.push_back(a); });
                return call_result_taint(summary_of_method(v), args,
                                         /*has_recv=*/true, t);
            }
            // ── #77 round 2: THE KINDS THAT CARRY NOTHING, STATED ──────────
            //
            // These are not "no arm yet" — they are a positive answer of 0,
            // and they have to be written down or the blind-spot flag below
            // swallows them. `LitStr` is the load-bearing one: a string
            // literal is a `str` (so `can_carry` says yes) pointing at STATIC
            // data, and MEASURED, it was the whole regression —
            // `pub fn keep0(s: str) -> str { return "abcde"; }` became
            // under-approximate, its summary was refused at the consumer, the
            // fn-pointer arm fell to the conservative route, and
            // pass/bc_esc_fnptr_admit went red. `EnumLit` is a payload-less
            // variant: no operands at all. The scalar literals are listed
            // beside them because the answer is the same fact, not because
            // `can_carry` would have caught them.
            case Code::LitStr:  case Code::EnumLit:
            case Code::LitInt:  case Code::LitFloat:  case Code::LitBool:
            case Code::SliceLen: case Code::SizeOf: case Code::AlignOf:
            case Code::TypeCodeOf: case Code::PtrDiff:
                return 0;
            // ── #77 round 2: THE WALK'S OWN BLIND SPOT, STATED ─────────────
            // Every arm above answers "which params' loans can this value
            // carry". This one cannot, and until now it said 0 — the same
            // silent permissive default D1 round 5 / H5 removed from
            // `bind_pat`. It is not fixable by enumeration alone (the schema
            // grows), so the honest record is the fact, and only when the
            // value COULD have carried something: a scalar-typed expression
            // with no arm answers 0 correctly.
            default:
                return 0;
        }
    }

    // `args` is receiver-first for a method call, so index i lines up with
    // param i in both spellings.
    uint64_t call_result_taint(const FlowSummary* s,
                               const std::vector<lir_view::ExprRef>& args,
                               bool has_recv, TypeRef result_type) {
        const auto* pool = prog_.type_pool.impl();
        if (s) {
            uint64_t m = 0;
            for (size_t i = 0; i < args.size() && i < s->nparams; ++i)
                if (s->to_result & (1ull << i)) m |= taint_of(args[i]);
            // #77: a guess consumed is a guess inherited.
            if (s->over_approx && m) body_over_approx_ = true;
            return m;
        }
        // Unavailable body — the (a)–(d) fallback: the pre-F3 signature
        // elision, i.e. exactly what collect_ref_sources already does. A
        // borrow-returning call ties its result to its ref / by-value-bc
        // operands; a call whose result carries nothing ties nothing.
        (void)has_recv;
        if (!can_carry(result_type)) return 0;
        uint64_t m = 0;
        for (auto a : args) {
            if (!a) continue;
            TypeRef at = a.type(pool);
            // ── DEFECT 4: THE RESULT GATE AND THE ARG GATE DISAGREED ───────
            //
            // One line above, "can this call's RESULT carry a borrow?" is
            // answered by `can_carry`. Here, "can this ARGUMENT carry one into
            // it?" was answered by a strictly NARROWER triple
            // (is_plain_ref_kind || bc || loan_carrying) that admits no
            // `Kind::Ptr`, no Closure, no TraitObject, no TypeVar. The
            // asymmetry inside ONE fallback IS the defect: a bodyless
            // `str_from_raw(p: *const u8, n: i64) -> str` — the sema rewrite
            // every `slice_from_raw` becomes, and the tail of every raw round
            // trip in the stdlib — contributed NOTHING, so the whole
            // `string_as_str` family summarised `result<-0`.
            // Measured, one variable (`y_v4` vs `y_v3`):
            //   fn sgr(p: *const i64, cnt: i64) -> &[i64] { slice_from_raw(p,cnt) }
            //       → `result<-0`     (the *const arg dropped)
            //   fn sgr(s: &[i64],     cnt: i64) -> &[i64] { return s; }
            //       → `result<-0x1`
            // Making the two gates ONE predicate is the minimal repair, and it
            // is strictly taint-ADDING: this branch can only union more bits
            // into a fallback that is already the conservative arm.
            if (can_carry(at)) {
                uint64_t am = taint_of(a);
                // #77: THIS is the guess — no body, so every borrowing operand
                // is tied to the result by signature elision. Recorded only
                // when it actually contributes a bit, so a fallback over
                // untainted operands leaves the summary EXACT.
                if (am) body_over_approx_ = true;
                m |= am;
            }
        }
        return m;
    }

    // A call's OUT-PARAM effect: what it stores through its `&mut` arguments.
    void call_effects(lir_view::ExprRef e) {
        using namespace lir_view;
        using Code = lir_schema::expr::Code;
        if (!e) return;
        const FlowSummary* s = nullptr;
        std::vector<ExprRef> args;
        if (e.kind() == Code::Call) {
            ECallView v{e};
            s = summary_of_call(v.callee());
            v.each_arg([&](ExprRef a){ args.push_back(a); });
        } else if (e.kind() == Code::MethodCall) {
            EMethodCallView v{e};
            s = summary_of_method(v);
            args.push_back(v.receiver());
            v.each_arg([&](ExprRef a){ args.push_back(a); });
        }
        if (s) {
            for (size_t j = 0; j < args.size() && j < s->nparams; ++j) {
                if (!s->is_outparam[j] || !s->to_outparam[j]) continue;
                uint64_t src = 0;
                for (size_t i = 0; i < args.size() && i < s->nparams; ++i)
                    if (s->to_outparam[j] & (1ull << i)) src |= taint_of(args[i]);
                // X3: the DEPOSIT side is keyed the way the alias edge is,
                // or the migration is half-done — and a half-migration turns
                // the over-approximation into an UNDER-approximation
                // (measured: r9_s1 / r10_sp0 / r10_sp1 all go permissive).
                // #77: an out-param edge inherited from an APPROX callee is
                // itself a guess, and it can reach `result_taint_` from the
                // place it lands in. Marking here keeps `approx` a statement
                // about the WHOLE summary rather than about `to_result`'s
                // direct path only. Strictly flag-ADDING, so it can only close
                // the new return-escape door, never open it.
                if (s->over_approx && src) body_over_approx_ = true;
                add_taint(dest_place_of(args[j]), src);
            }
        }
        // Nested calls in operand position still have their own effects.
        each_sub_expr(e, [&](ExprRef sub){ call_effects(sub); });
    }

    template <class F>
    void each_sub_expr(lir_view::ExprRef e, F&& f) {
        using namespace lir_view;
        using Code = lir_schema::expr::Code;
        if (!e) return;
        switch (e.kind()) {
            case Code::Call:       ECallView{e}.each_arg(f); break;
            case Code::MethodCall: {
                EMethodCallView v{e};
                f(v.receiver());
                v.each_arg(f);
                break;
            }
            case Code::ClosureCall: {
                EClosureCallView v{e}; f(v.callee()); v.each_arg(f); break;
            }
            case Code::FnPtrCall: {
                EFnPtrCallView v{e}; f(v.callee()); v.each_arg(f); break;
            }
            case Code::FormatCall: {
                EFormatCallView v{e}; f(v.fmt()); v.each_arg(f); break;
            }
            case Code::StructLit:   EStructLitView{e}.each_field_value(f); break;
            case Code::TupleLit:    ETupleLitView{e}.each_elem(f); break;
            case Code::ArrLit:      EArrLitView{e}.each_elem(f); break;
            case Code::EnumLitData: EEnumLitDataView{e}.each_payload(f); break;
            case Code::FieldRead:   f(EFieldReadView{e}.receiver()); break;
            case Code::TupleIndex:  f(ETupleIndexView{e}.receiver()); break;
            case Code::Deref:       f(EDerefView{e}.operand()); break;
            case Code::Cast:        f(ECastView{e}.operand()); break;
            case Code::AddrOfTemp:  f(EAddrOfTempView{e}.inner()); break;
            case Code::Unary:       f(EUnaryView{e}.operand()); break;
            case Code::BinOp: {
                EBinOpView v{e}; f(v.lhs()); f(v.rhs()); break;
            }
            case Code::IndexRead: {
                EIndexReadView v{e}; f(v.receiver()); f(v.index()); break;
            }
            case Code::SliceIndex: {
                ESliceIndexView v{e}; f(v.slice()); f(v.index()); break;
            }
            // Round 8's invariant ("the two walkers may not drift") restated:
            // taint_of grew SlicePtr / PtrArith arms in this round, so the
            // effect walker gets them in the SAME step. A nested call inside
            // `s.as_ptr()` / `p.byte_add(mk(&x))` had its out-param effects
            // dropped before this.
            case Code::SlicePtr:    f(ESlicePtrView{e}.slice()); break;
            case Code::PtrArith: {
                EPtrArithView v{e}; f(v.ptr()); f(v.offset()); break;
            }
            case Code::PtrDiff: {
                EPtrDiffView v{e}; f(v.lhs()); f(v.rhs()); break;
            }
            case Code::IfExpr: {
                EIfExprView v{e}; f(v.cond()); f(v.then_val()); f(v.else_val()); break;
            }
            case Code::MatchExpr: {
                EMatchExprView v{e};
                f(v.scrut());
                v.each_arm([&](EMatchArmRef arm){
                    if (auto g = arm.guard()) f(g);
                    f(arm.value());
                });
                break;
            }
            case Code::BlockExpr:   f(EBlockExprView{e}.result()); break;
            default: break;
        }
    }

    // ── D1 round 5 / H5: EVERY PATTERN KIND THAT BINDS ────────────────────
    //
    // THE DEFECT. This was a two-branch if/else-if over VariantData and Wild
    // that SILENTLY RETURNED for the other eleven kinds of
    // lir_schema::pat::Code — a permissive default, invisible to a green
    // corpus by construction. Measured: a callee that destructures a STRUCT
    // (`match w { Wrap { b: inner } => { v.push(inner); } }`) summarised
    // `result<-0` and admitted the leak, while the ENUM twin refused; the
    // TUPLE pattern was the same hole. Both are now covered.
    //
    // ⚠ THE PROBE HAD TO BE RE-SHAPED. Passing the `Wrap` by value AT THE
    // CALL SITE came back rc=1 — but that is door 8b firing on the by-value
    // borrow-carrying ARGUMENT, a different rule, while the summary
    // underneath was already wrong. The isolating shape manufactures the
    // `Wrap` INSIDE the callee.
    //
    // ENUMERATED FROM THE SCHEMA (pat::Code::Count == 15), not guessed, and
    // written as an exhaustive switch WITHOUT a default: the six kinds that
    // legitimately bind nothing are explicit no-op arms, so a future 16th kind
    // is a compile-time hole rather than another silent permissive default.
    // Three carrier mechanisms: a BINDINGS string array (VariantData, Tuple),
    // a NAME (Wild, At, RefBind, PatFieldBinding's shorthand), and SUB-PATTERNS
    // recursed into with the same bits.
    // Control that a handled arm really was handled: h5b_at_pat_leak (bare-name
    // Wild binding) refused before this change and must still refuse.
    void bind_pat(lir_view::PatRef pr, uint64_t bits) {
        using namespace lir_view;
        using PC = lir_schema::pat::Code;
        if (!pr || !bits) return;
        auto bind_name = [&](std::string_view n) {
            if (!n.empty() && n != "_") add_taint(std::string(n), bits);
        };
        switch (pr.kind()) {
            // Bind nothing — the only five, stated rather than defaulted.
            case PC::Variant: case PC::Int: case PC::Bool: case PC::Range: case PC::Str: case PC::FloatRange:
                return;
            case PC::Wild:
                bind_name(PatWildView{pr}.name());
                return;
            case PC::VariantData: {
                // A payload SUB-PATTERN (ADR 0030 S3) carries its names in the
                // sub, not in BINDINGS (its position there is `_`).
                PatVariantDataView pv{pr};
                pv.each_binding(bind_name);
                for (auto sub : pv.subs()) if (sub) bind_pat(sub, bits);
                return;
            }
            case PC::Tuple: {
                PatTupleView pv{pr};
                pv.each_binding(bind_name);
                pv.each_sub([&](PatRef sub){ bind_pat(sub, bits); });
                return;
            }
            case PC::Struct: {
                PatStructView pv{pr};
                pv.each_field([&](PatFieldBindingView fb) {
                    if (auto sub = fb.sub()) bind_pat(sub, bits);
                    else bind_name(fb.field_name());   // shorthand `Wrap { b }`
                });
                return;
            }
            case PC::Or:
                PatOrView{pr}.each_alt([&](PatRef alt){ bind_pat(alt, bits); });
                return;
            case PC::Slice: {
                PatSliceView pv{pr};
                pv.each_prefix([&](PatRef sub){ bind_pat(sub, bits); });
                pv.each_rest  ([&](PatRef sub){ bind_pat(sub, bits); });
                pv.each_suffix([&](PatRef sub){ bind_pat(sub, bits); });
                return;
            }
            case PC::At: {
                PatAtView pv{pr};
                bind_name(pv.name());
                if (auto sub = pv.sub()) bind_pat(sub, bits);
                return;
            }
            case PC::RefBind:
                bind_name(PatRefBindView{pr}.name());
                return;
            case PC::RefPat:
                if (auto in = PatRefPatView{pr}.inner()) bind_pat(in, bits);
                return;
        }
    }

    void walk_block(lir_view::BlockRef br) {
        if (!br) return;
        br.each_stmt([&](lir_view::StmtRef sr){ walk_stmt(sr); });
    }

    void walk_stmt(lir_view::StmtRef sr) {
        using namespace lir_view;
        using Code = lir_schema::stmt::Code;
        if (!sr) return;
        switch (sr.kind()) {
            case Code::Let: {
                SLetView v{sr};
                note_buffer_ptr_(std::string(v.name()), v.value());
                note_alias(std::string(v.name()), v.value());   // H0, before the deposit
                // A reborrow of places binds an alias (its loans are read through the edge): see Assign.
                if (!rebinds_to_places_(v.value())) add_taint(std::string(v.name()), taint_of(v.value()));
                call_effects(v.value());
                break;
            }
            case Code::LetElse: {
                SLetElseView v{sr};
                uint64_t m = taint_of(v.scrut());
                bind_pat(v.pat(), m);
                call_effects(v.scrut());
                if (auto b = v.else_block()) walk_block(b);
                break;
            }
            case Code::Assign: {
                SAssignView v{sr};
                note_buffer_ptr_(std::string(v.name()), v.value());
                note_alias(std::string(v.name()), v.value());   // H0, before the deposit
                // `p = o` REBINDS a `&mut` local to another place: nothing is written through `p`, and what `o`
                // holds is read through the alias edge note_alias just added. A deposit here charged `o`'s loans
                // to every earlier referent of `p` (a parameter: `out0<-0x2`, rustc admits). A value with no
                // place source (a call's result) still deposits, the conservative direction.
                if (!rebinds_to_places_(v.value())) add_taint(std::string(v.name()), taint_of(v.value()));
                call_effects(v.value());
                break;
            }
            case Code::Return: {
                SReturnView v{sr};
                uint64_t m = taint_of(v.value());
                if ((result_taint_ | m) != result_taint_) {
                    result_taint_ |= m;
                    body_changed_ = true;
                }
                call_effects(v.value());
                break;
            }
            case Code::ExprStmt:
                call_effects(SExprStmtView{sr}.expr());
                break;
            case Code::FieldWrite: {
                SFieldWriteView v{sr};
                // S1, the other half of the split feeding: the checker has a
                // FIELD-WRITE door into the graph (note_reborrow_place) and
                // this side had none, so `h.r = v;` recorded no alias at all.
                // Charged to the receiver's ROOT, as everything on this side
                // is (see note_alias).
                // X3 NOT TAKEN HERE, MEASURED: dotting this destination
                // (`v.receiver() + "." + v.field()`) fired ZERO times — over
                // stdlib mem and lcm, and over X3's own two witnesses. The
                // FieldWrite STATEMENT kind does not occur in what reaches this
                // walker (r10 retired another door for the same reason); a
                // `h.i = inn` on a local arrives as DerefWrite. A widening on a
                // branch that never executes is a hedge, and worse, a green
                // branch that never ran. The door stays as it was.
                note_alias(std::string(v.receiver()), v.value());
                add_taint(std::string(v.receiver()), taint_of(v.value()));
                call_effects(v.value());
                break;
            }
            case Code::ChainFieldWrite: {
                SChainFieldWriteView v{sr};
                add_taint(std::string(v.receiver()), taint_of(v.value()));
                call_effects(v.value());
                break;
            }
            case Code::TupleWrite: {
                STupleWriteView v{sr};
                add_taint(std::string(v.receiver()), taint_of(v.value()));
                call_effects(v.value());
                break;
            }
            case Code::DerefFieldWrite: {
                SDerefFieldWriteView v{sr};
                add_taint(std::string(v.receiver()), taint_of(v.value()));
                call_effects(v.value());
                break;
            }
            case Code::IndexWrite: {
                SIndexWriteView v{sr};
                add_taint(std::string(v.arr()), taint_of(v.value()));
                call_effects(v.value());
                break;
            }
            case Code::FieldIndexWrite: {
                SFieldIndexWriteView v{sr};
                add_taint(std::string(v.receiver()), taint_of(v.value()));
                call_effects(v.value());
                break;
            }
            case Code::DerefWrite: {
                // ── D1 round 10 / SP2, and the END of "a door per position" ──
                // Seven place-write statement kinds fed `add_taint`; only two
                // (Assign, FieldWrite) also fed `alias_`. Measured on SP2's
                // witness: `h.r = w` (a reference FIELD store, h.r: &mut) does
                // NOT lower to FieldWrite — FieldWrite occurs ZERO times in
                // that program — it lowers to DerefWrite, six rows of it, and
                // this door had no note_alias, so the edge h -> w was never
                // created and the deposit stayed on the ORIGINAL referent
                // (`out1<-0x5`, no out2). The lowering was SETTLED BY
                // EXECUTION, not assumed: `struct IV { r: &mut i64 }; h.r = w;
                // *h.r = 9;` over a=1,b=2 exits 19 (b written), so it is a
                // reference REBIND, not `*h.r = *w` — the missing out2 is a
                // real defect and not an artifact of the spelling.
                // THE OTHER FIVE DOORS STAY add_taint-ONLY, and that is a
                // MEASURED decision, not an oversight. note_alias was written
                // into ChainFieldWrite / TupleWrite / DerefFieldWrite /
                // IndexWrite / FieldIndexWrite as well, and then removed: over
                // stdlib `mem` + `std` those five fired ZERO times (13855 +
                // 2481 rows, ALL DerefWrite), and every nested-place spelling
                // tried for a witness — `h.m.i = Inner{…}`, `t.0 = Inner{…}` —
                // ALSO lowers to DerefWrite. A door that never executes cannot
                // be measured green; a widening with no consumer is a hedge.
                // (Re-open this with a program that reaches one of them.)
                //
                // The alias instance is MONOTONE by policy, so after this the
                // summary carries BOTH h -> v and h -> w and sets out1 and
                // out2: over-approximate, and that is the direction this
                // analysis is allowed to err in. Generations / a flow-
                // sensitive view are the price of the remaining precision and
                // are not paid until a witness shows OVER-refusal.
                SDerefWriteView v{sr};
                std::string dw_dst = dest_place_of(v.ptr());        // X3
                // A RAW pointer is no alias (note_alias keeps `&mut` only), so
                // a write through a BUFFER pointer (`let p = self.ptr_w(); p[i] =
                // v`, storage a parameter owns) lands in the parameters it was
                // derived from — as `self.ptr[i] = v` through a field does. A raw
                // pointer that names no root (`ptr::write(self.ptr_w().add(i), v)`)
                // is the same buffer pointer, unbound.
                const std::string dw_root = root_of(v.ptr());
                TypeRef dw_pt = dw_root.empty() ? v.ptr().type(prog_.type_pool.impl()) : root_var_type_(v.ptr());
                if (dw_pt && TypeRef(dw_pt).kind() == LogosType::Kind::Ptr &&
                    (dw_root.empty() || buffer_ptrs_.count(dw_root))) {
                    const uint64_t via = taint_of(v.ptr()), val = taint_of(v.value());
                    for (uint32_t j = 0; j < pnames_.size() && j < 64; ++j)
                        if (via & (1ull << j)) add_taint(pnames_[j], val);
                }
                if (dw_dst.empty()) { call_effects(v.ptr()); call_effects(v.value()); break; }
                note_alias(dw_dst, v.value());                     // r10 / 1c
                add_taint(dw_dst, taint_of(v.value()));
                call_effects(v.value());
                break;
            }
            case Code::If: {
                SIfView v{sr};
                call_effects(v.cond());
                if (auto b = v.then_block()) walk_block(b);
                if (auto b = v.else_block()) walk_block(b);
                break;
            }
            // D1 round 12 / A1: a loop-as-expression deposits into its BREAK
            // SLOT, and `return loop { break v; }` therefore carries v's taint
            // to the result. Measured (LOGOS_DUMP_FLOWS): `pickl` summarised
            // `result<-0` while the unwrapped `pickd` beside it gave the true
            // `result<-0x1`. The slot's VarRef is read by the BlockExpr wrapper
            // sema builds around the loop, so once the Break arm below writes
            // the slot, `taint_of` picks it up with no further change.
            case Code::Loop: {
                SLoopView v{sr};
                loop_slots_.emplace_back(std::string(v.label()),
                                         std::string(v.break_slot()));
                if (auto b = v.body()) walk_block(b);
                loop_slots_.pop_back();
                break;
            }
            case Code::Break: {
                SBreakView v{sr};
                if (!loop_slots_.empty() && v.value()) {
                    std::string_view lbl = v.label();
                    const std::string* slot = &loop_slots_.back().second;
                    if (!lbl.empty())
                        for (auto it = loop_slots_.rbegin(); it != loop_slots_.rend(); ++it)
                            if (it->first == lbl) { slot = &it->second; break; }
                    if (!slot->empty()) add_taint(*slot, taint_of(v.value()));
                }
                // ⚠ THE OUT-PARAM DEPOSIT WAS SKIPPED HERE, AND ONLY HERE. Every
                // other arm that taints from a value also runs `call_effects` on
                // it — Let, LetElse, Assign, Return, ExprStmt — because a call
                // in that value can deposit through a `&mut` OUT-PARAMETER, and
                // the taint of the RESULT says nothing about what the call did
                // to its arguments. `break <call>` did the first and not the
                // second, unconditionally, on every path.
                // MEASURED, one-property pair (the wrapper line, nothing else):
                //     let n: i64 = stash(h, c);            -> REFUSED
                //     let n: i64 = loop { break stash(h, c); };  -> rc 0
                // where `stash` pushes `c.mk()` into `h.r`. The admitted form
                // then mutates `c` while a reference into it is live in the
                // vector, and reads it back — a real dangling read, and the
                // exact shape of tests/logos/fail/bc_d1r13_p2_outparam_deposit
                // put behind one `loop`/`break`.
                if (v.value()) call_effects(v.value());
                break;
            }
            case Code::Block:
                if (auto b = SBlockView{sr}.body()) walk_block(b);
                break;
            // #77 round 2: the two statement kinds that deposit NOTHING, and
            // they are stated rather than defaulted for the same reason H5's
            // four no-op pattern kinds are. MEASURED with a fire-print over one
            // `stdlib/mem` module build: these two were the ONLY kinds reaching
            // the default arm (Drop 119689, Continue 298) and they made 509
            // summaries under-approximate for nothing — a `drop(x)` is the END
            // of a value's life and a `continue` carries none. The print then
            // came out; re-derive it by putting an fprintf on the default arm
            // below.
            case Code::Drop: case Code::Continue:
                break;
            default:
                break;
        }
    }

    // Recompute one function's summary; returns true if it grew.
    bool recompute(lir_view::FunctionView f) {
        if (!f) return false;
        auto it = out_.find(std::string(f.name()));
        if (it == out_.end() || !it->second.available) return false;
        FlowSummary& s = it->second;

        const auto* pool = prog_.type_pool.impl();
        auto params = f.params();
        taint_.clear();
        alias_.clear();
        buffer_ptrs_.clear();
        loop_slots_.clear();          // A1: per-function, like taint_
        result_taint_ = 0;
        body_over_approx_ = false;      // #77
        pnames_.clear();
        ptypes_.clear();
        for (uint32_t i = 0; i < s.nparams; ++i) {
            pnames_.emplace_back(params[i].name());
            ptypes_.push_back(params[i].type(pool));
            // ── D1 round 11 / X2: THE SEED IS THE STORE DOOR'S TWIN ────────
            //
            // THE DEFECT (measured at the SUMMARY, not at a verdict).
            // `fn peel3(h: Inner) -> &mut Vec<B> { return h.r; }` summarises
            // `result<-0` while its by-REF twin (`h: &mut Inner`) summarises
            // `result<-0x1` — the same body, the same projection, two answers.
            // The seed is why: `can_carry(Inner)` is false (a plain struct is
            // neither a ref nor `#[borrow_carrying]` nor loan-carrying), so a
            // BY-VALUE aggregate param was never seeded and `h.r`'s FieldRead
            // had no taint to project. Round 10 / SP1 gave the STORE path the
            // `bc_holds_mut_ref_type` treatment for exactly this reason ("a
            // deposit could be written through this value"); the RESULT path
            // is the same question read the other way — a borrow can be
            // EXTRACTED from any value that transitively holds a `&mut`.
            // Adding it only ever ADDS flows, never removes one.
            if (can_carry(ptypes_[i])) taint_[pnames_[i]] = 1ull << i;
        }
        // ── D1 round 5 / H3: THE BODY PASS IS A FIXPOINT TOO ───────────────
        //
        // THE DEFECT. `kBodyPasses = 3` truncated the INTRA-procedural walk,
        // and `taint_.clear()` above makes the truncation unrecoverable: the
        // next outer round starts from parameters again, so the outer fixpoint
        // converges on the truncated answer and reports "no change". Measured
        // with a reverse-order assignment chain in the callee
        // (`v.push(aN); aN = aN-1; …; a1 = c.mk();`): hops 1 and 2 refuse,
        // hops 3, 4 and 5 ADMIT, boundary exactly at kBodyPasses — i.e. the
        // ORDER OF STATEMENTS inside the callee decided soundness, in the
        // permissive direction, and the outer round counter still read 3.
        //
        // TERMINATION. Within one body the state is `taint_` (a bitmask per
        // NAME, over the ≤64 parameter bits) plus `result_taint_`, and every
        // write is `|=` guarded by "did a 0-bit become 1" — that guard is
        // exactly what sets `body_changed_`. So a pass that reports a change
        // strictly increases the total popcount `taint_weight()`, which is
        // bounded by 64 · (number of distinct names the walk ever touches), a
        // finite set fixed by the body. Strictly-increasing and bounded ⇒ the
        // pass that reports no change is reached.
        //
        // The two checks below are the theorem's two halves, both hard errors:
        // a "changed" pass that did NOT increase the weight falsifies the
        // monotone-growth invariant, and the derived pass bound
        // 64·|names| + 1 is unreachable while that invariant holds.
        uint64_t prev_w = taint_weight();
        for (uint32_t pass = 1;; ++pass) {
            body_changed_ = false;
            walk_block(f.body());
            if (pass > max_body_passes_) max_body_passes_ = pass;
            if (!body_changed_) break;
            uint64_t w = taint_weight();
            if (w <= prev_w)
                flow_ice("body pass reported a change without growing the "
                         "taint lattice", w, prev_w);
            prev_w = w;
            if (pass > 64ull * (taint_.size() + 1))
                flow_ice("intra-procedural body fixpoint exceeded its derived "
                         "bound", pass, 64ull * (taint_.size() + 1));
        }

        bool grew = false;
        if (body_over_approx_ && !s.over_approx) { s.over_approx = true; grew = true; }   // #77
        if ((s.to_result | result_taint_) != s.to_result) {
            s.to_result |= result_taint_;
            grew = true;
        }
        for (uint32_t j = 0; j < s.nparams; ++j) {
            if (!s.is_outparam[j]) continue;
            // X3: FOLD SUB-PLACE MASKS TO THE ROOT AT THE BOUNDARY. Inside the
            // body the deposits are keyed by place (`dst.x`, `dst.y`); the
            // out-param channel answers about the WHOLE parameter, so every
            // place under it contributes. The precision the keying buys is not
            // lost by this: what a SIBLING place holds no longer reaches the
            // other's referent, which is the false `out1<-0x4` X3 names.
            // The parameter's OWN slot, not its alias edges: an edge out of the parameter's name is a
            // REBINDING of that name (`p = o`, or a `let mut p = p;` that shadows it), and what the new
            // referent holds is not deposited in the caller's `*p` (rustc admits). A deposit through any
            // reborrow of the parameter lands on this slot (add_taint walks every root, the parameter's
            // included).
            uint64_t held = 0;
            if (auto it = taint_.find(pnames_[j]); it != taint_.end()) held = it->second;
            {
                std::string pfx = pnames_[j] + ".";
                for (auto& [n, m] : taint_)
                    if (n.size() > pfx.size() && n.compare(0, pfx.size(), pfx) == 0)
                        held |= m;
            }
            held &= ~(1ull << j);
            if ((s.to_outparam[j] | held) != s.to_outparam[j]) {
                s.to_outparam[j] |= held;
                grew = true;
            }
        }
        return grew;
    }
};
