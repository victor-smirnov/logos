// ── ADR 0028 S4 (#423): BIR, a MIR-like linearisation of L-IR bodies ────────
//
// Included into borrow_check.cpp (like borrow_flow_summary.inc) so it can use
// TypeSets, is_move_type, needs_drop, FnIndex and the flow summaries without
// duplicating them.
//
// BIR exists to produce Polonius facts. It makes explicit what L-IR leaves
// implicit and what the counter-based checker reconstructs per door:
//   * every evaluation step is a statement with its own points, so the
//     reservation, the argument evaluation and the activation of a call are
//     three different points (#316 is a single L-IR statement);
//   * places carry projections (`*v`, `x.f`, `a[i]`, `t.0`), not names;
//   * every intermediate value is a temporary local with a type;
//   * scope ends are StorageDead statements, so a loan of a dying local is
//     invalidated where the local dies.
//
// A construct the lowering does not handle yet is NOT guessed: the body records
// the reason in `unsupported` and the shadow comparison skips the function.
// The census of those reasons is the coverage measure (LOGOS_DL_SHADOW=bc).

// A lifetime as the checker labels it: `'a`, whatever the spelling.
static inline std::string quoted_lt_(std::string_view n) {
    std::string r(n);
    if (r == "static") r = "'static";
    if (!r.empty() && r[0] != '\'') r = "'" + r;
    return r;
}

namespace bir {

using LocalId = uint32_t;
using BlockId = uint32_t;
constexpr LocalId kNoLocal = ~0u;

enum class LocalKind : uint8_t { Return, Param, User, Temp };

struct Local {
    std::string name;
    LocalKind   kind   = LocalKind::Temp;
    TypeRef     type;
    // A reference the lowering introduced (an implicit autoref) whose `&T`
    // has no pooled type: the local is a reference to `synth_pointee`.
    TypeRef     synth_pointee;
    bool        synth_ref = false;
    bool        synth_mut = false;   // the synthesised reference is `&mut`: its pointee is invariant
    bool        is_mut = false;
    bool        static_addr = false;   // holds the address of a `static` item
    TypeRef     decl_type;             // Param / Return: the type as DECLARED (before mono)
    bool        annot_lifetime = false;   // a `let` whose WRITTEN annotation names a lifetime
    bool        exit_value = false;       // a `let` holding an exit's value (stmt_keys::EXIT_VALUE)
    bool        ascribed = false;         // a literal materialised at its OWN type (assign_literal_)
    // A CLOSURE CAPTURE. It is a Param of the closure body, but its region is
    // the PARENT frame's free region, not one bound by the call. The two are
    // the whole of E0521, so they may not be one kind.
    bool        is_capture = false;
    uint8_t     capture_mode = 0;   // a capture: CAPTURE_MODES — 0 ImmBorrow, 1 MutBorrow, 2 ByValue
    uint32_t    slot   = ~0u;
    uint32_t    line   = 0;
};

struct Proj {
    // ADR 0028: Subslice is MIR's, and it exists because a slice pattern's REST
    // (`[a, rest @ ..]`) names a RANGE of elements, not one. `from_end` is
    // MIR's too: a suffix element (`[.., b]`) is at an offset counted from the
    // end, which is a DIFFERENT element from the same offset counted from the
    // start unless the length is known.
    enum class K : uint8_t { Deref, Field, Index, Subslice };
    Proj() = default;
    explicit Proj(K kind, std::string f = {}) : k(kind), field(std::move(f)) {}
    K           k = K::Deref;
    std::string field;              // Field: name, tuple index or `Variant#i`
    LocalId     index = kNoLocal;   // Index: the index operand's local, if any
    int64_t     const_index = -1;   // Index into an ARRAY by a literal: MIR's ConstantIndex
    bool        from_end = false;   // Index / Subslice: the offset counts from the END
    // Index: the element was named by a PATTERN (MIR's ConstantIndex). An index
    // EXPRESSION `a[0]` is MIR's Index(local) even with a literal, and rustc
    // lets two of those overlap (`a[_]`); only two pattern elements are disjoint.
    bool        pattern = false;
    int64_t     sub_to = -1;        // Subslice: the END offset (from the end when from_end)
    // Index (pattern): the slice pattern's fixed element count (prefix + suffix),
    // MIR's ConstantIndex `min_length`. With it an element counted from the
    // START and one counted from the END are provably apart: `s < min_length - j`.
    int64_t     min_length = -1;
    TypeRef     ty;                 // type of the place AFTER this projection, when known
};

struct Place {
    LocalId           local = kNoLocal;
    std::vector<Proj> proj;
    bool valid() const { return local != kNoLocal; }
    bool has_deref() const {
        for (auto& p : proj) if (p.k == Proj::K::Deref) return true;
        return false;
    }
    Place with(Proj p) const { Place q = *this; q.proj.push_back(std::move(p)); return q; }
};

struct Operand {
    enum class K : uint8_t { Const, Copy, Move };
    K     k = K::Const;
    Place place;
    TypeRef type;   // Const: the constant's type (a fn item's signature)
};

struct Rvalue {
    enum class K : uint8_t {
        Use,        // ops[0]
        Ref,        // &place / &mut place
        RawAddr,    // address of a place as a raw pointer: no loan
        Aggregate,  // struct / tuple / array / enum / slice literal
        Op,         // pure operation over ops (binop, unary, cast, len, ...)
    };
    Rvalue() = default;
    explicit Rvalue(K kind) : k(kind) {}
    K                    k = K::Use;
    std::vector<Operand> ops;
    Place                place;           // Ref, RawAddr
    bool                 mut_ = false;    // Ref
    bool                 two_phase = false;
    bool                 unique = false;  // Ref: rustc's unique borrow (a closure capture) — no `mut` asked of the place
    // A FAKE borrow (Ref): MIR's shallow borrow that exists only to forbid a
    // change — 1 of an indexed place while its index is computed, 2 of what a
    // match tests while a guard runs. It decides the SENTENCE (E0510).
    // On a Read statement: 3 is a SHALLOW fake read of a matched place (MIR's
    // FakeRead(ForMatchedPlace)) — the path itself, not its descendants.
    uint8_t              fake = 0;
    std::string          what;            // for dumps
    std::vector<std::string> field_names; // Aggregate of a struct literal: ops[i] initialises field_names[i]
    lir_view::FunctionView closure_fn;    // Aggregate of a closure literal: its body function
};

struct Stmt {
    enum class K : uint8_t { Assign, StorageDead, Drop, Read };
    Stmt() = default;
    explicit Stmt(K kind) : k(kind) {}
    K        k = K::Assign;
    Place    dest;      // Assign; Drop: the dropped place
    Rvalue   rv;        // Assign; Read: rv.ops are read for effect
    LocalId  local = kNoLocal;   // StorageDead
    uint32_t line = 0;
    // The line of the place a binding moves out of, when it is not `line`: a
    // match arm binds at its own line, but the place is the scrutinee (E0509's
    // span, where rustc puts it).
    uint32_t place_line = 0;
    // Drop: the old value of an ASSIGNMENT's destination (MIR's drop before
    // the write). A loan it kills is rustc's E0506, not a scope death.
    bool     replace = false;
};

struct Term {
    enum class K : uint8_t { Goto, Branch, Call, Return, Unreachable };
    Term() = default;
    explicit Term(K kind) : k(kind) {}
    K                    k = K::Unreachable;
    std::vector<BlockId> targets;     // Goto: 1; Branch: n; Call: continuation
    Operand              discr;       // Branch
    std::string          callee;      // Call (for dumps)
    std::vector<Operand> args;        // Call
    Place                dest;        // Call
    const FlowSummary*   flow = nullptr;   // Call: argument -> result reach
    // From the callee's SIGNATURE (lifetime names and elision): bit i set when
    // the result may hold what argument i holds. Authoritative when present;
    // the body-derived `flow` is only a fallback for unresolved callees.
    bool                 has_sig = false;
    uint64_t             sig_to_result = 0;
    // Bit i set when argument i's DECLARED type can be WRITTEN THROUGH (a
    // `&mut`, or a value holding one). Read only for an INDIRECT call, where
    // there is no body to summarise: see the out-param fallback.
    uint64_t             sig_mut_params = 0;
    // The resolved callee, whose DECLARED signature (decl_ret_type /
    // decl_type) says which argument positions the result borrows from.
    lir_view::FunctionView callee_fn;
    std::vector<TypeRef> type_args;   // Call in a template: the callee's type arguments as written
    bool trait_decl = false;   // callee_fn is a trait method's `$traitdecl$` signature
    int  recv_bound = -1;      // …reached through the receiver type parameter's bound #recv_bound
    // A call through a trait object's vtable: the trait's `$traitdecl$` signature, read for
    // its `Self: 'x` only (dyn_self_outlives_); the call's flow is related as before.
    lir_view::FunctionView dyn_decl;
    bir::Place dyn_obj;   // …its receiver when that is a borrowed object the call reborrows (`&*t`)
    TypeRef              callee_fty;   // indirect call: the fn-pointer's TYPE is its contract
    int8_t               closure_recv = -1;  // ClosureCall: leading origins of args[0]
    bool                 closure_call = false;   // ClosureCall: args[0] is the callee
                                             // that are the AUTOREF, not the captures
    uint32_t             line = 0;
};

struct Block {
    std::vector<Stmt> stmts;
    Term              term;
    bool              terminated = false;
};

struct Body {
    std::string              name;
    std::vector<Local>       locals;
    std::vector<Block>       blocks;
    uint32_t                 n_params = 0;   // locals 1..n_params are params
    bool                     is_closure = false;
    bool                     fn_once = false;    // a closure whose literal is `FnOnce`: it owns its environment
    bool                     ret_tied = false;   // a closure: CL_RET_TIED
    uint64_t                 ret_tied_mask = 0;  // …to which parameters (bit i; 0 = every one)
    uint32_t                 n_captures = 0;   // a closure: locals 1..n_captures are its captures
    std::set<std::string>    lifetime_params;   // the function's declared `'a`s
    std::set<std::string>    impl_lifetime_params;   // a method's impl header `'a`s (fn-pointer generality only)
    std::set<std::string>    impl_header_lts;        // the impl header's declared lifetimes, all of them
    std::vector<std::pair<std::string, std::string>> outlives;   // declared `'long: 'short`
    // A type parameter's trait bounds as (trait identity, the bound's type
    // arguments): the regions a value of that type is known to carry
    // (`F: Foo<&'x i64>`). A closure body inherits its parent's.
    std::map<std::string, std::vector<std::pair<std::string, std::vector<TypeRef>>>> tv_bounds;
    // The same bounds' LIFETIME arguments (`T: Srch<'b>` -> {"'b"}), entry for entry: what a trait
    // method's own lifetimes are bound to when it is called on a value of the type parameter.
    std::map<std::string, std::vector<std::vector<std::string>>> tv_bound_lts;
    // A type parameter's `Fn*(A, B) -> R` bound as written: a call of a value of that
    // type relates the arguments whose regions R names to its result, as a fn pointer's
    // call does (`for<'b, 'c> Fn(&'b i64, &'c i64) -> &'b i64` takes the first only).
    // A closure body inherits its parent's.
    std::map<std::string, std::pair<std::vector<TypeRef>, TypeRef>> fn_bound_sigs;
    // An instance's type for F, read off a parameter declared `F` / `&F` / `&mut F`: every
    // value of that type is one F was, so its calls are related by F's bound.
    std::vector<std::pair<TypeRef, std::string>> instance_tvs;
    // Each type parameter of the template and the regions it outlives: `T: 'x` declared, or
    // implied by a `&'x …T…` in the signature. One universal region per entry (type_test_call_).
    std::map<std::string, std::set<std::string>> tv_lt;
    std::vector<std::string> unsupported;
    // Two-phase loans: (block, stmt) of the Ref and (block) of the Call that
    // activates it, recorded while lowering the receiver.
    struct TwoPhase { BlockId ref_block; uint32_t ref_stmt; BlockId act_block; };
    std::vector<TwoPhase>    two_phase;
};

} // namespace bir

// ── Loan-carrying types ──────────────────────────────────────────────────────
//
// A type whose values may hold a loan: a reference, a struct that holds a
// reference or is `#[borrow_carrying]` (the loan channel's closure, which
// includes arena handles), an enum with such a payload, or an aggregate of
// them. A struct or enum like that with no declared lifetime parameter still
// needs one origin, or the loan it carries is lost at the first copy.
// With `statics`, a `'static` borrow counts too: the question is then whether the
// type holds a REGION at all (a diagnostic's wording), not whether it holds a loan.
// `static_erased`: `t` is reached through the fields of a struct or enum that
// declares no lifetime parameter, where an owning `dyn` (`Box<dyn Tr>`,
// `Box<dyn Fn()>`) is `+ 'static` by Rust's default object bound and so holds no loan.
// `static_lts`: lifetime names of the enclosing ADT that its instance binds to
// `'static` (`G<'static>` walking `G<'s>`'s fields): a borrow at such a name is a
// `'static` one. Without it an ADT's fields name its parameters unsubstituted,
// and `Snap { d: G<'static> }` read as carrying a loan of the caller's argument.
static bool bir_type_carries_loans(TypeRef t, const lir::LProgram& prog, const TypeSets& ts,
                                   int depth = 0, std::unordered_set<const uint8_t*>* seen = nullptr,
                                   bool statics = false, bool static_erased = false,
                                   const std::unordered_set<std::string>* static_lts = nullptr);

// A struct's fields, read from its definition (the instance, else the base).
static std::optional<std::vector<TypeRef>> bir_struct_fields(TypeRef t, const lir::LProgram& prog,
                                                             const TypeSets& ts) {
    std::string want = concrete_struct_name(t);
    auto look = [&](const auto& map) -> std::optional<std::vector<TypeRef>> {
        auto it = struct_def_find(map, t, want);
        if (it == map.end()) return std::nullopt;
        std::vector<TypeRef> out;
        for (auto& f : it->second.fields()) out.push_back(f.type(prog.type_pool.impl()));
        return out;
    };
    if (auto f = look(ts.struct_by_name)) return f;
    return look(ts.spec_by_name);
}

// A raw pointer's pointee whose regions it does not carry: an unsized one — `*mut dyn Tr` is
// `*mut (dyn Tr + 'static)` in Rust, a `[T]` / `str` raw pointer is no loan, and a raw pointer to a
// custom DST (`*mut RcInner<dyn Tr>`, ADR 0055 D1) is either by its tail. The ONE skip list of the
// Ptr arms (carries-loans, walk_type, labels, claim_mask), so they stay one decision.
static bool bir_raw_unsized_pointee(TypeRef pt, const lir::LProgram& prog, const TypeSets& ts) {
    using K = LogosType::Kind;
    if (!pt) return false;
    const K pk = pt.kind();
    if (pk == K::UnsizedDyn || pk == K::UnsizedSlice) return true;
    return logos::compiler::layout::pointee_meta(pt, [&](TypeRef st) -> TypeRef {
        auto f = bir_struct_fields(st, prog, ts);
        return f && !f->empty() ? f->back() : TypeRef{};
    }) != logos::compiler::layout::Meta::Thin;
}

// The variance sema's fixpoint gave a struct / enum parameter (lir VARIANCES):
// 'c' / 'x' / 'i' / 'b', or 0 when the definition does not say (then the
// borrow checker's own structural reading stands).
// Whether a struct / enum type names one of the impl header's lifetimes
// (`'q` of `impl<'q> E<'q>`), which `Self` spells.
static bool names_impl_region(TypeRef t, const std::set<std::string>& header) {
    if (!t || (t.kind() != LogosType::Kind::Struct && t.kind() != LogosType::Kind::Enum)) return false;
    for (auto l : t.lifetime_args()) {
        std::string n(l);
        if (n.empty()) continue;
        if (n[0] != '\'') n = "'" + n;
        if (header.count(n)) return true;
    }
    return false;
}
static char bir_adt_variance(TypeRef t, bool lifetime, size_t i, const TypeSets& ts) {
    if (!t) return 0;
    std::string_view code;
    if (t.kind() == LogosType::Kind::Enum) {
        auto it = ts.enum_by_name.end();
        if (!t.type_args().empty()) it = ts.enum_by_name.find(Mono::enum_instance_name(t));
        if (it == ts.enum_by_name.end()) it = ts.enum_by_name.find(std::string(t.enum_name()));
        if (it != ts.enum_by_name.end()) code = it->second.variances();
    } else if (t.kind() == LogosType::Kind::Struct) {
        std::string want = concrete_struct_name(t);
        auto it = struct_def_find(ts.struct_by_name, t, want);
        if (it == ts.struct_by_name.end()) it = struct_def_find(ts.struct_by_name, t, std::string(t.struct_name()));
        if (it != ts.struct_by_name.end()) code = it->second.variances();
    }
    const size_t bar = code.find('|');
    if (bar == std::string_view::npos) return 0;
    std::string_view part = lifetime ? code.substr(bar + 1) : code.substr(0, bar);
    return i < part.size() ? part[i] : 0;
}

// Whether a struct's definition declares no lifetime parameter (a missing
// definition answers no).
static bool bir_struct_declares_no_lifetime(TypeRef t, const TypeSets& ts) {
    std::string want = concrete_struct_name(t);
    if (auto it = struct_def_find(ts.struct_by_name, t, want); it != ts.struct_by_name.end())
        return it->second.lifetime_params().empty();
    if (auto it = struct_def_find(ts.spec_by_name, t, want); it != ts.spec_by_name.end())
        return it->second.lifetime_params().empty();
    return false;
}

// Whether dropping a value of type `t` may READ a borrow it holds — rustc's
// dropck. A destructor observes what it can name through `self`; `Vec<B>` and
// `Box<&T>` reach their elements too, but their drops are the `#[may_dangle]`
// kind, and holding those loans to the drop would refuse every
// `v.push(c.mk()); <last use of v>; c.bump()`. Logos has no `may_dangle`
// spelling yet, so the stand-in is the deleted counter-based checker's rule
// (its drop_can_observe_borrow, ADR 0028 S7): DECLARED FIELDS only, never type
// arguments, until the attribute exists.
static std::optional<std::vector<std::pair<std::string, TypeRef>>>
bir_enum_named_payloads(TypeRef t, const lir::LProgram& prog, const TypeSets& ts);

static bool bir_drop_observes_borrow(TypeRef t, const lir::LProgram& prog, const TypeSets& ts,
                                     int depth = 0) {
    if (!t || depth > 4) return false;
    // A destructor observing a borrow can sit INSIDE an aggregate: an enum's
    // payload (`Option<PeekMut<'_>>`, a match scrutinee dropped after the arm
    // — rustc E0499 in borrowck/issue-85581), a tuple's or an array's element.
    if (t.kind() == LogosType::Kind::Enum) {
        if (auto ps = bir_enum_named_payloads(t, prog, ts))
            for (auto& [_, pt] : *ps)
                if (bir_drop_observes_borrow(pt, prog, ts, depth + 1)) return true;
        return false;
    }
    if (t.kind() == LogosType::Kind::Tuple) {
        for (auto e : t.tuple_elems())
            if (bir_drop_observes_borrow(e, prog, ts, depth + 1)) return true;
        return false;
    }
    if (t.kind() == LogosType::Kind::Array)
        return bir_drop_observes_borrow(t.elem(), prog, ts, depth + 1);
    if (t.kind() != LogosType::Kind::Struct) return false;
    if (!needs_drop(t, prog, ts)) return false;
    std::string want = concrete_struct_name(t);
    auto reaches_ref = [&](lir_view::StructView sd) -> bool {
        if (!sd) return false;
        for (auto& f : sd.fields()) {
            TypeRef ft = f.type(prog.type_pool.impl());
            if (!ft) continue;
            if (ft.kind() == LogosType::Kind::Ref || ft.kind() == LogosType::Kind::MutRef) return true;
            if (bir_drop_observes_borrow(ft, prog, ts, depth + 1)) return true;
        }
        return false;
    };
    if (auto it = struct_def_find(ts.struct_by_name, t, want); it != ts.struct_by_name.end() && reaches_ref(it->second)) return true;
    if (auto it = struct_def_find(ts.spec_by_name, t, want); it != ts.spec_by_name.end() && reaches_ref(it->second)) return true;
    return false;
}

// The same, with the field names (declaration order).
static std::optional<std::vector<std::pair<std::string, TypeRef>>>
bir_struct_named_fields(TypeRef t, const lir::LProgram& prog, const TypeSets& ts) {
    std::string want = concrete_struct_name(t);
    auto look = [&](const auto& map) -> std::optional<std::vector<std::pair<std::string, TypeRef>>> {
        auto it = struct_def_find(map, t, want);
        if (it == map.end()) return std::nullopt;
        std::vector<std::pair<std::string, TypeRef>> out;
        for (auto& f : it->second.fields())
            out.emplace_back(std::string(f.name()), f.type(prog.type_pool.impl()));
        return out;
    };
    if (auto f = look(ts.struct_by_name)) return f;
    return look(ts.spec_by_name);
}

// An enum's payload slots as (`Variant#i`, type), in declaration order: the
// names BIR's Field projections use for a variant's payload.
static std::optional<std::vector<std::pair<std::string, TypeRef>>>
bir_enum_named_payloads(TypeRef t, const lir::LProgram& prog, const TypeSets& ts) {
    auto it = ts.enum_by_name.end();
    if (!t.type_args().empty()) it = ts.enum_by_name.find(Mono::enum_instance_name(t));
    if (it == ts.enum_by_name.end()) it = ts.enum_by_name.find(std::string(t.enum_name()));
    if (it == ts.enum_by_name.end()) return std::nullopt;
    std::vector<std::pair<std::string, TypeRef>> out;
    it->second.each_variant([&](lir_view::EnumVariantView v) {
        uint32_t i = 0;
        v.each_payload_type(prog.type_pool.impl(), [&](TypeRef pt) {
            out.emplace_back(std::string(v.name()) + "#" + std::to_string(i++), pt);
        });
    });
    return out;
}

// A lifetime name, '-prefixed.
static std::string bir_lt_norm(std::string_view s) {
    std::string q(s);
    if (!q.empty() && q[0] != '\'') q = "'" + q;
    return q;
}
static bool bir_lt_is_static(std::string_view lt, const std::unordered_set<std::string>* static_lts) {
    std::string q = bir_lt_norm(lt);
    return q == "'static" || (static_lts && static_lts->count(q));
}
// The ADT `t`'s own lifetime names when EVERY argument it is instantiated with is
// `'static` (else nullopt: some argument carries a loan, or the definition is unknown).
static std::optional<std::unordered_set<std::string>> bir_adt_static_lts(
        TypeRef t, const TypeSets& ts, const std::unordered_set<std::string>* static_lts) {
    for (auto& lt : t.lifetime_args()) if (!bir_lt_is_static(lt, static_lts)) return std::nullopt;
    std::unordered_set<std::string> own;
    if (t.kind() == LogosType::Kind::Struct) {
        std::string want = concrete_struct_name(t);
        auto it = struct_def_find(ts.struct_by_name, t, want);
        if (it == ts.struct_by_name.end()) {
            it = struct_def_find(ts.spec_by_name, t, want);
            if (it == ts.spec_by_name.end()) return std::nullopt;
        }
        for (auto n : it->second.lifetime_params()) own.insert(bir_lt_norm(n));
    } else {
        auto eit = ts.enum_by_name.end();
        if (!t.type_args().empty()) eit = ts.enum_by_name.find(Mono::enum_instance_name(t));
        if (eit == ts.enum_by_name.end()) eit = ts.enum_by_name.find(std::string(t.enum_name()));
        if (eit == ts.enum_by_name.end()) return std::nullopt;
        for (auto n : eit->second.lifetime_params()) own.insert(bir_lt_norm(n));
    }
    return own;
}

static bool bir_type_carries_loans(TypeRef t, const lir::LProgram& prog, const TypeSets& ts,
                                   int depth, std::unordered_set<const uint8_t*>* seen, bool statics,
                                   bool static_erased, const std::unordered_set<std::string>* static_lts) {
    if (!t || depth > 16) return false;
    // A struct or enum is explored ONCE per query: the question is "does SOME
    // path reach a loan", so a revisit adds nothing — and without the set a
    // recursive type (`Node { parent: RefCell<Option<Weak<Node>>>, children:
    // RefCell<Vec<Rc<Node>>> }`) re-expands every branch down to the depth
    // cap, exponentially (a 3-field tree hung the compiler for minutes).
    std::unordered_set<const uint8_t*> own_seen;
    if (!seen) seen = &own_seen;
    if ((t.kind() == LogosType::Kind::Struct || t.kind() == LogosType::Kind::Enum) &&
        !seen->insert(t.addr()).second)
        return false;
    switch (t.kind()) {
        // A `'static` borrow carries no loan: its referent outlives every local
        // (`&'static T` requires `T: 'static`), as lifetimes_in reads it.
        case LogosType::Kind::Ref: case LogosType::Kind::MutRef:
            return statics || !bir_lt_is_static(t.lifetime(), static_lts);
        case LogosType::Kind::AssocType:
            // A GAT projection carries the loans of its non-'static lifetime arguments (walk_type).
            for (auto& lt : t.lifetime_args())
                if (statics || !bir_lt_is_static(lt, static_lts)) return true;
            return false;
        case LogosType::Kind::Closure:   // a literal's loans are its captures' (an erased form: any)
            if (!t.closure_literal_id()) return true;
            for (auto& e : t.closure_captures()) if (bir_type_carries_loans(e, prog, ts, depth + 1, seen, statics, static_erased, static_lts)) return true;
            return false;
        case LogosType::Kind::Ptr: {
            // A raw pointer carries a loan only when it points AT a reference
            // (`*const &'a T`). `*mut dyn Trait` is `*mut (dyn Trait + 'static)`
            // in Rust: no loan.
            TypeRef pt = t.pointee();
            if (!pt) return false;
            auto pk = pt.kind();
            if (pk == LogosType::Kind::Ref || pk == LogosType::Kind::MutRef) return true;
            if (bir_raw_unsized_pointee(pt, prog, ts)) return false;
            return bir_type_carries_loans(pt, prog, ts, depth + 1, seen, statics, static_erased);
        }
        case LogosType::Kind::UnsizedDyn: return !static_erased;   // `Box<dyn Tr>`'s object: what it erased
        case LogosType::Kind::Array: return bir_type_carries_loans(t.elem(), prog, ts, depth + 1, seen, statics, static_erased);
        case LogosType::Kind::Tuple:
            for (auto& e : t.tuple_elems()) if (bir_type_carries_loans(e, prog, ts, depth + 1, seen, statics, static_erased, static_lts)) return true;
            return false;
        case LogosType::Kind::Struct: {
            // Lifetime arguments carry a loan unless every one is `'static`; then
            // the fields are read with the struct's own names bound to `'static`.
            std::optional<std::unordered_set<std::string>> own_static;
            if (!t.lifetime_args().empty()) {
                if (statics) return true;
                own_static = bir_adt_static_lts(t, ts, static_lts);
                if (!own_static) return true;
            }
            if (bc_loan_carrying_type(ts, t)) return true;   // #[borrow_carrying]
            for (auto& a : t.type_args()) if (bir_type_carries_loans(a, prog, ts, depth + 1, seen, statics, static_erased, static_lts)) return true;
            if (auto fields = bir_struct_fields(t, prog, ts)) {
                // A field's owning `dyn` is `+ 'static` unless the struct
                // declares a lifetime to bound it with (`Box<dyn Tr + 'a>`).
                const bool no_lts = bir_struct_declares_no_lifetime(t, ts) || own_static.has_value();
                const auto* fl = own_static ? &*own_static : nullptr;
                for (auto& ft : *fields) if (bir_type_carries_loans(ft, prog, ts, depth + 1, seen, statics, no_lts, fl)) return true;
                return false;
            }
            return bc_holds_any_ref_type(ts, t);   // no definition: the name-keyed set
        }
        case LogosType::Kind::Enum: {
            std::optional<std::unordered_set<std::string>> own_static;   // as the Struct arm
            if (!t.lifetime_args().empty()) {
                if (statics) return true;
                own_static = bir_adt_static_lts(t, ts, static_lts);
                if (!own_static) return true;
            }
            // `#[borrow_carrying]` IS READ ON AN ENUM TOO. The arm above reads
            // it and this one did not, so the attribute worked on a struct and
            // was invisible on an enum — and the stdlib's own `WAny` is an
            // enum. Its payloads are `*const u8` and `u64`, neither of which
            // carries a loan by structure, which is exactly why the attribute
            // is written on it: the Ref variant points INTO a Writ arena. With
            // the attribute unread, every `WAny` carrying a borrow of a local
            // arena was loan-free to the new checker, and four escapes rode out
            // of their functions unrefused.
            if (bc_loan_carrying_type(ts, t)) return true;   // #[borrow_carrying]
            for (auto& a : t.type_args()) if (bir_type_carries_loans(a, prog, ts, depth + 1, seen, statics, static_erased, static_lts)) return true;
            auto eit = ts.enum_by_name.end();
            if (!t.type_args().empty()) eit = ts.enum_by_name.find(Mono::enum_instance_name(t));
            if (eit == ts.enum_by_name.end()) eit = ts.enum_by_name.find(std::string(t.enum_name()));
            if (eit == ts.enum_by_name.end()) return false;
            bool carries = false;
            // An instance is shared by every lifetime of its arguments
            // (`Option<&'static str>` and `Option<&'a str>` are one), so its
            // payload's lifetimes are not this type's. A reference payload of an
            // enum with no lifetime parameter can only come from a type argument
            // (E0106 otherwise), and those were asked above.
            const bool instance = !statics && !t.type_args().empty();
            const bool no_lts = eit->second.lifetime_params().empty() || own_static.has_value();
            const auto* pl = own_static ? &*own_static : nullptr;
            eit->second.each_variant([&](lir_view::EnumVariantView v) {
                v.each_payload_type(prog.type_pool.impl(), [&](TypeRef pt) {
                    if (instance && (pt.kind() == LogosType::Kind::Ref || pt.kind() == LogosType::Kind::MutRef))
                        return;
                    if (!carries && bir_type_carries_loans(pt, prog, ts, depth + 1, seen, statics, no_lts, pl)) carries = true;
                });
            });
            return carries;
        }
        default:
            return false;
    }
}

// ── Lowering ─────────────────────────────────────────────────────────────────

class BirBuilder {
public:
    BirBuilder(const lir::LProgram& prog, const TypeSets& ts, const FnIndex& idx,
               const FlowSummaryMap* flows)
        : prog_(prog), ts_(ts), idx_(idx), flows_(flows),
          pool_(prog.type_pool.impl()) {}

    std::set<std::string, std::less<>> const_packs_;   // the template's `const N...` packs
    // ADR 0029 S3.2: in a closure body, capture i's local and what its env
    // field holds; `EnvField{i}` / `*EnvField{i}` IS that local.
    std::vector<bir::LocalId> cap_locals_;
    std::vector<int>          cap_reprs_;
    bir::Body build(lir_view::FunctionView fn) {
        const_packs_.clear();
        body_ = {};
        body_.name = std::string(fn.name());
        // #434: a generic TEMPLATE's `T` moves unless the function bounds it
        // by the `Copy` lang item, as rustc checks generic MIR. Same walk and
        // same identity test as the counter-based checker's copy_tvs_.
        copy_tvs_.clear();
        aliases_.clear();
        closures_.clear();
        for (auto lp : fn.lifetime_params()) {
            std::string n(lp);
            if (!n.empty() && n[0] != '\'') n = "'" + n;
            body_.lifetime_params.insert(std::move(n));
        }
        for (auto l : fn.impl_lifetimes()) {
            std::string n(l);
            if (n.empty() || n == "'_" || n == "_") continue;
            if (n[0] != '\'') n = "'" + n;
            body_.impl_header_lts.insert(std::move(n));
        }
        // A method's impl header lifetimes: the L-IR function does not list
        // them, but a region NAMED in the signature outside any fn pointer
        // is free (bound names live only inside fn-pointer types).
        {
            std::function<void(TypeRef, int)> names = [&](TypeRef t, int d) {
                if (!t || d > 16) return;
                using K = LogosType::Kind;
                auto add = [&](std::string_view l) {
                    std::string n(l);
                    if (n.empty()) return;
                    if (n[0] != '\'') n = "'" + n;
                    if (n != "'_" && !n.starts_with("'%")) body_.impl_lifetime_params.insert(std::move(n));
                };
                switch (t.kind()) {
                    case K::Ref: case K::MutRef: add(t.lifetime()); names(t.pointee(), d + 1); return;
                    case K::Array: case K::UnsizedSlice: names(t.elem(), d + 1); return;
                    case K::Tuple: for (auto e : t.tuple_elems()) names(e, d + 1); return;
                    case K::Struct: case K::Enum:
                        for (auto l : t.lifetime_args()) add(l);
                        for (auto e : t.type_args()) names(e, d + 1);
                        return;
                    default: return;
                }
            };
            for (auto& pv : fn.params()) names(pv.decl_type(pool_), 0);
            names(fn.decl_ret_type(pool_), 0);
        }
        // The function's own type parameters, for a method of a generic impl
        // the impl's, and the method's own `where` bounds on either.
        auto note_bounds = [&](lir_view::FnTParamView tp) {
            tp.each_bound([&](lir_view::FnTraitBoundView b) {
                if (lir_is_copy_lang_item(b.identity_trait()))
                    copy_tvs_.insert(std::string(tp.name()));
                // A HIGHER-RANKED bound (`for<'z> Foo<&'z i64>`) or an Fn-family
                // one names regions fresh per use, not regions of the value: it
                // answers what a call on the parameter resolves to, with no
                // arguments whose regions the value would carry.
                auto& bs = body_.tv_bounds[std::string(tp.name())];
                if (b.is_fn_family())
                    body_.fn_bound_sigs.try_emplace(std::string(tp.name()), b.fn_params(pool_), b.fn_ret(pool_));
                if (b.hrtb_binders().empty() && !b.is_fn_family())
                    bs.emplace_back(std::string(b.identity_trait()), b.type_args(pool_));
                else
                    bs.emplace_back(std::string(b.identity_trait()), std::vector<TypeRef>{});
                auto& bl = body_.tv_bound_lts[std::string(tp.name())];
                bl.emplace_back();
                if (b.hrtb_binders().empty() && !b.is_fn_family())
                    for (auto l : b.lifetime_args()) bl.back().push_back(quoted_lt_(l));
            });
        };
        fn.each_type_param(note_bounds);
        // An instance has no type parameters: its `F: Fn*(A, B) -> R` bounds ride in
        // FN_BOUND_RETS ("F:b..", `fn(A, B) -> R`), and a parameter declared `F` / `&F`
        // keeps that name in its declared type.
        fn.each_infer_subst([&](lir_view::LParamView pv) {
            std::string_view n = pv.name();
            TypeRef sig = pv.type(pool_);
            if (n.empty() || n[0] == '!' || !sig || sig.kind() != LogosType::Kind::FnPtr) return;
            auto ps = sig.closure_params();
            body_.fn_bound_sigs.try_emplace(std::string(n.substr(0, n.find(':'))),
                                            std::vector<TypeRef>(ps.begin(), ps.end()), sig.closure_ret());
        }, lir_schema::decl_keys::FN_BOUND_RETS);
        for (auto& pv : fn.params()) {
            TypeRef dt = pv.decl_type(pool_), it = pv.type(pool_);
            while (dt && it && (dt.kind() == LogosType::Kind::Ref || dt.kind() == LogosType::Kind::MutRef) &&
                   it.kind() == dt.kind())
                dt = dt.pointee(), it = it.pointee();
            if (dt && it && dt.kind() == LogosType::Kind::TypeVar && it.kind() != LogosType::Kind::TypeVar)
                body_.instance_tvs.emplace_back(it, std::string(dt.type_var_name()));
        }
        fn.each_type_param([&](auto tp) { if (tp.is_const() && tp.is_variadic()) const_packs_.emplace(tp.name()); });
        for (auto tp : fn.impl_type_params()) note_bounds(tp);
        {
            auto note_lt = [&](lir_view::FnTParamView tp) {
                if (tp.is_const()) return;
                auto& out = body_.tv_lt[std::string(tp.name())];
                for (auto l : tp.lifetime_outlives()) out.insert(quoted_lt_(l));
            };
            fn.each_type_param(note_lt);
            for (auto tp : fn.impl_type_params()) note_lt(tp);
            for (auto tp : fn.where_param_bounds()) note_lt(tp);
            // IMPLIED: `&'x U` in a parameter or the result, U mentioning T, gives `T: 'x`.
            std::function<void(TypeRef, const std::string&, int)> implied = [&](TypeRef t, const std::string& under, int d) {
                if (!t || d > 16) return;
                auto k = t.kind();
                if (k == LogosType::Kind::TypeVar) {
                    auto it = body_.tv_lt.find(std::string(t.type_var_name()));
                    if (it != body_.tv_lt.end() && !under.empty()) it->second.insert(under);
                    return;
                }
                std::string u = under;
                if ((k == LogosType::Kind::Ref || k == LogosType::Kind::MutRef) && !t.lifetime().empty() &&
                    t.lifetime() != "'_")
                    u = quoted_lt_(t.lifetime());
                if (t.pointee()) implied(t.pointee(), u, d + 1);
                if (t.elem()) implied(t.elem(), u, d + 1);
                for (auto a : t.type_args()) implied(a, u, d + 1);
                for (auto e : t.tuple_elems()) implied(e, u, d + 1);
            };
            for (auto& pv : fn.params()) implied(pv.decl_type(pool_), "", 0);
            implied(fn.decl_ret_type(pool_), "", 0);
        }
        for (auto tp : fn.where_param_bounds()) note_bounds(tp);
        for (auto& [lo, sh] : fn.lifetime_outlives()) {
            if (lo.starts_with("T:")) continue;   // a type parameter's bound (mono, #462): read at the call
            auto q = [](std::string_view n) { std::string r(n); if (!r.empty() && r[0] != '\'') r = "'" + r; return r; };
            body_.outlives.emplace_back(q(lo), q(sh));
        }
        new_local("_ret", bir::LocalKind::Return, fn.ret_type(pool_), true, ~0u, 0);
        body_.locals[0].decl_type = fn.decl_ret_type(pool_);
        cur_ = new_block();
        push_scope();
        fn.each_param([&](lir_view::LParamView p) {
            // A parameter is immutable: sema rewrites `mut x: T` into a
            // hidden parameter plus `let mut x`, so a Param local that is
            // written or `&mut`-borrowed directly was never declared `mut`.
            bir::LocalId l = new_local(std::string(p.name()), bir::LocalKind::Param,
                                       p.type(pool_), false, p.slot(), 0);
            body_.locals[l].decl_type = p.decl_type(pool_) ? p.decl_type(pool_) : p.type(pool_);
            declare(l);
            ++body_.n_params;
        });
        if (auto b = fn.body()) lower_block_stmts(b);
        if (!body_.blocks[cur_].terminated) {
            // Falling off the end: every scope dies, then return.
            exit_scopes(0, 0);
            terminate(bir::Term(bir::Term::K::Return));
        }
        return std::move(body_);
    }

    // ADR 0029 S5b — A CLOSURE BODY IS ITS OWN `bir::Body`, as MIR gives a
    // closure one. Everything it needs is already in the L-IR — CL_BLOCK,
    // CL_PARAM_*, CL_CAPTURE_* and CL_RET_TYPE — so the body is LOWERED rather
    // than approximated, and a violation visible ONLY inside the closure (a
    // returned reference to a body local, two conflicting borrows of one
    // capture) is found. 29 of the corpus's 61 remaining misses are this shape.
    //
    // ⚠ A CAPTURE IS A PARAMETER HERE, AND ITS LOAN IS NOT RE-ISSUED. The loan a
    // by-reference capture takes is issued in the ENCLOSING body at the
    // construction point (the `ClosureBox` arm), which is where rustc issues it
    // too; taking it again here would count one borrow twice and refuse programs
    // that only ever borrow once. What this body checks is what the body DOES
    // with what it was given.
    decltype(bir::Body::tv_bounds) parent_tv_bounds_;
    void set_parent_tv_bounds(const decltype(bir::Body::tv_bounds)& tb) { parent_tv_bounds_ = tb; }
    decltype(bir::Body::tv_bound_lts) parent_tv_bound_lts_;
    void set_parent_tv_bound_lts(const decltype(bir::Body::tv_bound_lts)& tb) { parent_tv_bound_lts_ = tb; }
    decltype(bir::Body::fn_bound_sigs) parent_fn_bound_sigs_;
    void set_parent_fn_bound_sigs(const decltype(bir::Body::fn_bound_sigs)& s) { parent_fn_bound_sigs_ = s; }
    decltype(bir::Body::instance_tvs) parent_instance_tvs_;
    void set_parent_instance_tvs(const decltype(bir::Body::instance_tvs)& s) { parent_instance_tvs_ = s; }
    decltype(bir::Body::tv_lt) parent_tv_lt_;
    void set_parent_tv_lt(const decltype(bir::Body::tv_lt)& tl) { parent_tv_lt_ = tl; }
    // ... and its `T: Copy` parameters: `|x: &T| *x` inside `fn f<T: Copy>`
    // copies (#434 is the enclosing fn's bound; the closure has none of its own).
    std::unordered_set<std::string> parent_copy_tvs_;
    void set_parent_copy_tvs(const std::unordered_set<std::string>& c) { parent_copy_tvs_ = c; }
    const std::unordered_set<std::string>& copy_tvs() const { return copy_tvs_; }
    // ADR 0029 S3.1: a closure literal's body, from its function (captures
    // lead the parameters, P_CAPTURE_MODE set).
    bir::Body build_closure(lir_view::FunctionView cf) {
        body_ = {};
        body_.tv_bounds = parent_tv_bounds_;
        body_.tv_bound_lts = parent_tv_bound_lts_;
        body_.fn_bound_sigs = parent_fn_bound_sigs_;
        body_.instance_tvs = parent_instance_tvs_;
        body_.tv_lt = parent_tv_lt_;
        body_.name = "closure " + std::string(cf.name());
        body_.is_closure = true;
        body_.ret_tied = cf.closure_ret_tied();
        body_.ret_tied_mask = cf.closure_ret_tied_mask();
        copy_tvs_ = parent_copy_tvs_;
        aliases_.clear();
        closures_.clear();
        new_local("_ret", bir::LocalKind::Return, cf.ret_type(pool_), true, ~0u, 0);
        cur_ = new_block();
        push_scope();
        cap_locals_.clear();
        cap_reprs_.clear();
        for (auto p : cf.closure_captures()) {
            // The name is the capture's for diagnostics only: the body reaches
            // it as `EnvField{i}` / `*EnvField{i}` (cap_locals_), never by name.
            const std::string_view n = p.name();
            const TypeRef t = p.type(pool_);
            // CAPTURE_MODES: 0 ImmBorrow, 1 MutBorrow, 2 ByValue. Only the first
            // cannot be written through, so it is the only one that is not `mut`.
            // ⚠ THE CAPTURE IS `mut` HERE, AND THE MODE IS NOT RE-DERIVED.
            // Whether a capture may be mutated is decided OUTSIDE, at the
            // construction point, and the enclosing body acts on that decision:
            // `CAPTURE_MODES` is what it borrows by. Re-deriving it inside meant
            // answering the same question twice from less — and sema records
            // ImmBorrow for a capture the body only CALLS, so `|v| f(v)` with
            // `F: FnMut` was refused with "cannot borrow 'f' as mutable, as it
            // is not declared as mutable" although `mut f` was written. Four
            // legal fixtures. What this body checks is what it DOES with what it
            // was given; by what right it was given is the caller's question.
            bir::LocalId l = new_local(std::string(n), bir::LocalKind::Param, t,
                                       /*is_mut=*/true, ~0u, 0);
            body_.locals[l].is_capture = true;
            body_.locals[l].capture_mode = uint8_t(p.capture_mode());
            cap_locals_.push_back(l);
            cap_reprs_.push_back(p.capture_repr());
            ++body_.n_captures;
            // ⚠ NOT `declare`d — ON PURPOSE. `declare` puts a local in a SCOPE,
            // and leaving the scope emits its StorageDead. A capture's storage
            // is the ENCLOSING frame's, not this body's: in MIR a by-reference
            // capture is reached as `(*_1.0)` and nothing about it dies when the
            // closure returns. Declaring it made a borrow of a capture look
            // like a borrow of a dying local, so every closure that RETURNS
            // something derived from what it captured read as letting borrowed
            // data escape — eighteen pass fixtures, all of them legal.
            ++body_.n_params;
        }
        for (auto p : cf.params()) {
            if (p.is_env()) continue;   // its fields are the capture locals above
            bir::LocalId l = new_local(std::string(p.name()), bir::LocalKind::Param, p.type(pool_),
                                       false, ~0u, 0);
            declare(l);
            ++body_.n_params;
        }
        if (auto b = cf.body()) lower_block_stmts(b);
        if (!body_.blocks[cur_].terminated) {
            exit_scopes(0, 0);
            terminate(bir::Term(bir::Term::K::Return));
        }
        return std::move(body_);
    }
    // The closure literals THIS body mentioned — a closure inside a closure is
    // found by asking the sub-body the same question.
    const std::vector<lir_view::ExprRef>& closures() const { return closures_; }

private:
    using ECode = lir_schema::expr::Code;
    using SCode = lir_schema::stmt::Code;
    using PCode = lir_schema::pat::Code;

    // ── construction helpers ──
    bir::LocalId new_local(std::string name, bir::LocalKind k, TypeRef t, bool is_mut,
                           uint32_t slot, uint32_t line) {
        bir::Local l;
        l.name = std::move(name); l.kind = k; l.type = t; l.is_mut = is_mut;
        l.slot = slot; l.line = line;
        body_.locals.push_back(std::move(l));
        return static_cast<bir::LocalId>(body_.locals.size() - 1);
    }
    bir::LocalId temp(TypeRef t) {
        bir::LocalId l = new_local("_t" + std::to_string(body_.locals.size()),
                                   bir::LocalKind::Temp, t, true, ~0u, line_);
        if (extend_place_temps_) declare_outer(l); else declare(l);
        return l;
    }
    // A LITERAL WRITTEN AT ITS OWN TYPE. `Self::A(x)` in `impl<'q> E<'q>` is an
    // `E<'q>` whatever the destination says (`-> E<'a>`): rustc relates the
    // literal's type to the destination, and `'q` is a region of its own. The
    // literal is built in a temporary of that type, ascribed (its named
    // regions ARE those regions), then moved into the destination.
    void assign_literal_(bir::Place dest, bir::Rvalue rv, TypeRef lt) {
        TypeRef dt = dest.proj.empty() ? TypeRef(body_.locals[dest.local].type) : TypeRef{};
        bool differs = false;
        if (lt && dt && (lt.kind() == LogosType::Kind::Struct || lt.kind() == LogosType::Kind::Enum) &&
            dt.kind() == lt.kind()) {
            auto ll = lt.lifetime_args(), dl = dt.lifetime_args();
            for (size_t i = 0; i < ll.size(); ++i) {
                std::string n(ll[i]);
                if (n.empty() || n == "'_" || n == "_" || n.starts_with("'%") || n.starts_with("%")) continue;
                if (i >= dl.size() || std::string_view(dl[i]) != ll[i]) differs = true;
            }
        }
        if (!differs && !names_impl_region(lt, body_.impl_header_lts)) { assign(dest, std::move(rv)); return; }
        bir::LocalId t = temp(lt);
        body_.locals[t].ascribed = true;
        assign({t, {}}, std::move(rv));
        bir::Rvalue mv(bir::Rvalue::K::Use);
        mv.ops.push_back(read_place({t, {}}, lt));
        assign(dest, std::move(mv));
    }
    // Building the PLACE under an extending `&`: `let f = &mk().n;` extends the
    // temporary `mk()` the place is rooted in, not only a temporary that is the
    // whole operand.
    bool extend_place_temps_ = false;
    bir::LocalId synth_ref_temp(TypeRef pointee, bool is_mut) {
        bir::LocalId l = temp({});
        body_.locals[l].synth_ref = true;
        body_.locals[l].synth_mut = is_mut;
        body_.locals[l].synth_pointee = pointee;
        return l;
    }
    bir::BlockId new_block() {
        body_.blocks.emplace_back();
        return static_cast<bir::BlockId>(body_.blocks.size() - 1);
    }
    void emit(bir::Stmt s) {
        s.line = line_;
        s.place_line = place_line_;
        if (body_.blocks[cur_].terminated) {
            // Code after a diverging statement: give it an unreachable block
            // so it is still lowered (its loans cannot matter).
            cur_ = new_block();
        }
        body_.blocks[cur_].stmts.push_back(std::move(s));
    }
    void terminate(bir::Term t) {
        if (body_.blocks[cur_].terminated) cur_ = new_block();
        t.line = line_;
        body_.blocks[cur_].term = std::move(t);
        body_.blocks[cur_].terminated = true;
    }
    void goto_(bir::BlockId b) {
        bir::Term t(bir::Term::K::Goto);
        t.targets = {b};
        terminate(std::move(t));
    }
    // `[a; 2]` reads `a` TWICE inside ONE rvalue, and both reads land at the
    // SAME point — so the initialisation dataflow, which asks whether a path is
    // uninitialised ON ENTRY to a point, cannot see the second. MIR gives each
    // operand its own statement (`_3 = move _1; _4 = move _1;`) and the second
    // is then a use of a moved value; the counter-based checker said exactly
    // that, and this one compiled the program CLEAN — a double move of a value
    // with a `Drop` impl, so a double drop.
    //
    // Only the DUPLICATE is materialised: the first read keeps its place, so
    // every aggregate that mentions a local once is untouched.
    void split_repeated_moves(bir::Rvalue& rv) {
        std::set<bir::LocalId> seen;
        for (auto& op : rv.ops) {
            if (op.k != bir::Operand::K::Move || !op.place.valid() || !op.place.proj.empty())
                continue;
            if (seen.insert(op.place.local).second) continue;
            bir::LocalId t = temp(body_.locals[op.place.local].type);
            bir::Rvalue u(bir::Rvalue::K::Use);
            u.ops.push_back(op);
            assign(bir::Place{t, {}}, std::move(u));
            op.place = bir::Place{t, {}};
        }
    }

    void assign(bir::Place dest, bir::Rvalue rv) {
        // ⚠ THE SHAPE IS "AN RVALUE THAT MOVES ONE PLACE TWICE", not "an array
        // literal". Found on `[a; 2]`, then measured on `Pair { a: d, b: d }`,
        // which had the same hole — rustc answers E0382 for both. Placing the
        // split HERE covers every aggregate at once instead of one literal kind
        // at a time. It is a no-op unless a place is moved twice, and the
        // statement it emits has a single operand, so it cannot recurse.
        split_repeated_moves(rv);
        // `x = h(move x)` as one statement would move and initialise x at the
        // same point; route the value through a temporary so the move comes
        // first.
        // A READ THROUGH A REFERENCE IS ITS OWN STATEMENT, for the same reason
        // the self-move above is: otherwise the read and the write of the
        // destination land on ONE program point, and a write that invalidates
        // a loan the same point still uses is an error the program does not
        // have. MIR does exactly this — `x = x + *pick(&x)` lowers to
        // `_4 = (*_3); x = Add(x, move _4);` — and `acc = acc + *pick(&acc);`
        // was refused here while rustc 1.98.1 accepts it (MEASURED).
        //
        // ⚠ ONLY FOR A NON-TEMP DESTINATION, and only for an Op rvalue. A temp
        // destination cannot be the place a loan is held on, so materialising
        // there would add statements and facts for nothing. ⚠ AND THE TEMP
        // TAKES THE PLACE'S TYPE, not a null one: an untyped temp gets no
        // origins, the loan would not flow through it, and the materialisation
        // would turn an over-refusal into a silent hole.
        if (rv.k == bir::Rvalue::K::Op &&
            body_.locals[dest.local].kind != bir::LocalKind::Temp) {
            for (auto& op : rv.ops) {
                if (op.k == bir::Operand::K::Const || !op.place.valid()) continue;
                bool derefs = false;
                for (auto& pj : op.place.proj)
                    if (pj.k == bir::Proj::K::Deref) { derefs = true; break; }
                if (!derefs) continue;
                TypeRef pt = op.place.proj.empty() ? body_.locals[op.place.local].type
                                                   : op.place.proj.back().ty;
                bir::LocalId t = temp(pt);
                bir::Stmt sm(bir::Stmt::K::Assign);
                sm.dest = {t, {}};
                bir::Rvalue use(bir::Rvalue::K::Use);
                use.ops.push_back(op);
                sm.rv = std::move(use);
                emit(std::move(sm));
                op.k = bir::Operand::K::Copy;
                op.place = bir::Place{t, {}};
            }
        }
        bool self_move = false;
        for (auto& op : rv.ops)
            if (op.k == bir::Operand::K::Move && op.place.local == dest.local) self_move = true;
        if (self_move) {
            bir::LocalId t = temp(dest.proj.empty() ? body_.locals[dest.local].type : TypeRef{});
            bir::Stmt s1(bir::Stmt::K::Assign);
            s1.dest = {t, {}};
            s1.rv   = std::move(rv);
            emit(std::move(s1));
            bir::Rvalue mv(bir::Rvalue::K::Use);
            bir::Operand o;
            o.k = bir::Operand::K::Move;
            o.place = {t, {}};
            mv.ops.push_back(std::move(o));
            rv = std::move(mv);
        }
        bir::Stmt s(bir::Stmt::K::Assign);
        s.dest = std::move(dest);
        s.rv   = std::move(rv);
        emit(std::move(s));
    }
    void unsupported(std::string why) { body_.unsupported.push_back(std::move(why)); }

    // ── scopes ──
    struct Scope { std::vector<bir::LocalId> locals; };
    std::vector<Scope> scopes_;
    // Deferred (borrow-observing) drops already run on THIS block's path by
    // catch_up_deferred_drops — exit_scopes in the same block must not repeat
    // them. Valid only while `caught_block_ == cur_` (no terminator between).
    std::set<bir::LocalId> caught_;
    bir::BlockId caught_block_ = ~0u;
    // An exit's value is moved into the exit's destination right after the
    // scope's drops: Rust has it in the destination, never in a scope.
    bool deferred_drop(bir::LocalId l) const {
        return body_.locals[l].kind != bir::LocalKind::Temp && !body_.locals[l].exit_value &&
               bir_drop_observes_borrow(body_.locals[l].type, prog_, ts_);
    }
    // Sema reaches `drop d` with the drop of a LATER-declared, borrow-observing
    // `w` deferred to the scope exit (below): in Rust `w` drops first — reverse
    // declaration order — and `d`'s drop invalidates what `w`'s destructor
    // reads. Run the deferred drops of every local declared after `d` that is
    // still in scope, here, in reverse declaration order.
    void catch_up_deferred_drops(bir::LocalId d) {
        size_t si = scopes_.size(), pos = 0;
        for (size_t i = scopes_.size(); i-- > 0 && si == scopes_.size();)
            for (size_t k = 0; k < scopes_[i].locals.size(); ++k)
                if (scopes_[i].locals[k] == d) { si = i; pos = k; break; }
        if (si == scopes_.size()) return;
        if (caught_block_ != cur_) { caught_.clear(); caught_block_ = cur_; }
        for (size_t i = scopes_.size(); i-- > si;) {
            const auto& ls = scopes_[i].locals;
            for (size_t k = ls.size(); k-- > (i == si ? pos + 1 : 0);) {
                const bir::LocalId l = ls[k];
                if (!deferred_drop(l) || caught_.count(l)) continue;
                bir::Stmt dr(bir::Stmt::K::Drop);
                dr.dest = {l, {}};
                emit(std::move(dr));
                caught_.insert(l);
            }
        }
    }
    void push_scope() { scopes_.emplace_back(); }
    void declare(bir::LocalId l) { if (!scopes_.empty()) scopes_.back().locals.push_back(l); }
    // StorageDead for every local of scopes [depth, top), innermost first.
    void exit_scopes(size_t depth, int) {
        for (size_t i = scopes_.size(); i-- > depth;)
            for (auto it = scopes_[i].locals.rbegin(); it != scopes_[i].locals.rend(); ++it) {
                if (body_.locals[*it].kind == bir::LocalKind::Return) continue;
                // Rust drops a scope's locals in REVERSE DECLARATION ORDER, each
                // one dropped and then dead. Sema places its SDrop for a
                // droppable local wherever its own glue wants it (ahead of the
                // scope's StorageDeads), so `let h: H; let x = 7; h = H { r: &x
                // };` had `drop h` run while `x` was still alive. The drop is
                // put where Rust has it: `x` is dead by the time `h`'s
                // destructor reads `*self.r` (E0597, dropck).
                if (deferred_drop(*it) && !(caught_block_ == cur_ && caught_.count(*it))) {
                    bir::Stmt d(bir::Stmt::K::Drop);
                    d.dest = {*it, {}};
                    emit(std::move(d));
                }
                bir::Stmt s(bir::Stmt::K::StorageDead);
                s.local = *it;
                emit(std::move(s));
            }
    }
    void pop_scope() {
        if (!body_.blocks[cur_].terminated) exit_scopes(scopes_.size() - 1, 0);
        scopes_.pop_back();
    }

    // ── name resolution ──
    // A binding is found by slot when sema assigned one, else by the
    // innermost declaration of that name.
    bir::LocalId find_local(std::string_view name, uint32_t slot) const {
        if (slot != ~0u)
            for (size_t i = body_.locals.size(); i-- > 0;)
                if (body_.locals[i].slot == slot && body_.locals[i].kind != bir::LocalKind::Temp)
                    return static_cast<bir::LocalId>(i);
        for (size_t s = scopes_.size(); s-- > 0;)
            for (auto it = scopes_[s].locals.rbegin(); it != scopes_[s].locals.rend(); ++it)
                if (body_.locals[*it].name == name) return *it;
        // ADR 0029 S3.2: a closure body reaches its captures as env projections
        // (EnvField, cap_locals_); a capture is NEVER found by name. A name that
        // only a capture local carries is a body the rewrite missed — and a
        // miss here would silently become a fresh const temp, two conflicting
        // borrows of one capture touching two different temps. Loud instead.
        for (size_t i = 0; i < body_.locals.size(); ++i)
            if (body_.locals[i].is_capture && body_.locals[i].name == name) {
                std::fprintf(stderr, "internal compiler error: borrow check: closure body `%s` names its "
                             "capture `%s` instead of reaching it through the env\n",
                             body_.name.c_str(), std::string(name).c_str());
                std::abort();
            }
        return bir::kNoLocal;
    }

    // ── types ──
    static bool is_pointer_kind(TypeRef t) {
        if (!t) return false;
        switch (t.kind()) {
            case LogosType::Kind::Ref: case LogosType::Kind::MutRef:
            case LogosType::Kind::Ptr: return true;
            default: return false;
        }
    }
    bool is_copy(TypeRef t) const {
        if (!t) return true;
        return !is_move_type(t, prog_, ts_, &copy_tvs_);
    }
    TypeRef field_type(TypeRef st, std::string_view field) const {
        if (!st) return {};
        if (st.kind() == LogosType::Kind::Tuple) {
            auto elems = st.tuple_elems();
            uint32_t i = 0;
            for (char c : field) { if (c < '0' || c > '9') return {}; i = i * 10 + uint32_t(c - '0'); }
            return i < elems.size() ? elems[i] : TypeRef{};
        }
        if (st.kind() != LogosType::Kind::Struct) return {};
        std::string want = concrete_struct_name(st);
        auto look = [&](const auto& map) -> TypeRef {
            auto it = struct_def_find(map, st, want);
            if (it == map.end()) return {};
            for (auto& f : it->second.fields())
                if (f.name() == field) return f.type(pool_);
            return {};
        };
        if (TypeRef t = look(ts_.struct_by_name)) return t;
        return look(ts_.spec_by_name);
    }
    TypeRef local_type(bir::LocalId l) const { return body_.locals[l].type; }

    // ── places ──
    // The place an expression denotes, if it is a place expression. The type
    // of the place is `e.type()`. Auto-deref: a field or index read through a
    // pointer-typed receiver goes through `*`.
    std::optional<bir::Place> place_of(lir_view::ExprRef e) {
        auto p = place_of_(e);
        if (p && !p->proj.empty() && e) p->proj.back().ty = e.type(pool_);
        return p;
    }
    std::optional<bir::Place> place_of_(lir_view::ExprRef e) {
        if (!e) return std::nullopt;
        switch (e.kind()) {
            case ECode::EnvField: {
                const uint32_t i = lir_view::EEnvFieldView{e}.index();
                // By reference, bare: an unsized tail's fat reference, read as the value it holds.
                if (i < cap_locals_.size()) return bir::Place{cap_locals_[i], {}};
                return std::nullopt;
            }
            case ECode::VarRef: {
                lir_view::EVarRefView v{e};
                if (!aliases_.empty())
                    if (auto a = aliases_.find(std::string(v.name())); a != aliases_.end())
                        return a->second;
                bir::LocalId l = find_local(v.name(), v.var_slot());
                if (l == bir::kNoLocal) return std::nullopt;   // a global / const
                return bir::Place{l, {}};
            }
            case ECode::Deref: {
                if (auto p = dst_place_(e)) return p;
                auto inner = lir_view::EDerefView{e}.operand();
                // `*EnvField{i}` of a field holding a reference: the capture itself.
                if (inner && inner.kind() == ECode::EnvField) {
                    const uint32_t i = lir_view::EEnvFieldView{inner}.index();
                    if (i < cap_locals_.size() && cap_reprs_[i] != 0) return bir::Place{cap_locals_[i], {}};
                }
                bir::Place p = place_or_temp(inner);
                // Sema spells a static's address as the reserved VarRef
                // `__static_addr:<link symbol>` (not an identifier a program
                // can write). A static is never moved out of (E0507).
                if (inner && inner.kind() == ECode::VarRef && p.proj.empty() &&
                    lir_view::EVarRefView{inner}.name().starts_with("__static_addr:"))
                    body_.locals[p.local].static_addr = true;
                return p.with(bir::Proj(bir::Proj::K::Deref));
            }
            case ECode::FieldRead: {
                lir_view::EFieldReadView v{e};
                TypeRef rt0 = v.receiver().type(pool_);
                bir::Place p = is_pointer_kind(rt0) ? deref_of(v.receiver(), rt0.pointee()) : place_or_temp(v.receiver());
                {   // ⚠ THE FIELD'S TYPE IS RECORDED. The reborrow walk gives up
                    // the moment a step has no type ("unknown: no further
                    // reborrow edges"), so a place like `(*t.0).a` lost its
                    // deref edge at the FIELD step and the loan the pointer
                    // carried never flowed into the reborrow.
                    bir::Proj pr(bir::Proj::K::Field, std::string(v.field()));
                    TypeRef rt2 = v.receiver().type(pool_);
                    if (rt2 && is_pointer_kind(rt2)) rt2 = rt2.pointee();
                    pr.ty = field_type(rt2, v.field());
                    return p.with(std::move(pr));
                }
            }
            case ECode::TupleIndex: {
                lir_view::ETupleIndexView v{e};
                bir::Place p = place_or_temp(v.receiver());
                if (TypeRef rt = v.receiver().type(pool_); is_pointer_kind(rt)) {
                    bir::Proj d(bir::Proj::K::Deref); d.ty = rt.pointee();
                    p = p.with(std::move(d));
                }
                {   // Same as the FieldRead arm above: record the element type.
                    bir::Proj pr(bir::Proj::K::Field, std::to_string(v.index()));
                    TypeRef rt2 = v.receiver().type(pool_);
                    if (rt2 && is_pointer_kind(rt2)) rt2 = rt2.pointee();
                    if (rt2 && (rt2.kind() == LogosType::Kind::Tuple || rt2.kind() == LogosType::Kind::Closure)) {
                        auto el = rt2.kind() == LogosType::Kind::Closure ? rt2.closure_captures() : rt2.tuple_elems();
                        if (v.index() < el.size()) pr.ty = el[v.index()];
                    }
                    return p.with(std::move(pr));
                }
            }
            case ECode::IndexRead: {
                lir_view::EIndexReadView v{e};
                TypeRef rt = v.receiver().type(pool_);
                bir::Place p = is_pointer_kind(rt)
                    ? deref_of(v.receiver(), rt.pointee())
                    : place_or_temp(v.receiver());
                // THE BOUNDS CHECK IS A BORROW OF THE BASE, AND IT SPANS THE
                // INDEX EXPRESSION. MIR takes a shallow FAKE borrow of the
                // indexed place for the length read, so
                // `arr[{ arr = [4,5,6]; 1 }]` has a live loan of `arr` when the
                // index expression assigns to it — upstream's E0510, which this
                // checker missed because nothing here borrowed the base at all.
                // A real shared loan, read once after the index is computed, is
                // the same shape the match-guard fake borrows above already use.
                // ⚠ ONLY WHEN THE INDEX CAN WRITE. A literal or a plain place
                // cannot, and issuing a loan for every `xs[i]` would add a fact
                // per index in the corpus for nothing.
                bir::LocalId fake = bir::kNoLocal;
                if (v.index() && index_may_write(v.index()) && index_base_needs_fake(p)) {
                    fake = synth_ref_temp({}, false);
                    bir::Rvalue fr = ref_of(p, false, /*two_phase=*/false);
                    fr.fake = 1;
                    assign({fake, {}}, std::move(fr));
                }
                bir::Proj ix(bir::Proj::K::Index);
                ix.index = operand_local(v.index());
                if (fake != bir::kNoLocal) {
                    bir::Stmt rd(bir::Stmt::K::Read);
                    bir::Operand fo; fo.k = bir::Operand::K::Copy; fo.place = {fake, {}};
                    rd.rv.ops.push_back(std::move(fo));
                    emit(std::move(rd));
                }
                // `let [a, b] = xs;` reaches L-IR as `xs[0]`, `xs[1]`. Over an
                // array a literal index is its own move path, as MIR's
                // ConstantIndex is, so the elements move out one by one.
                if (rt && rt.kind() == LogosType::Kind::Array && v.index() &&
                    v.index().kind() == ECode::LitInt)
                    ix.const_index = lir_view::ELitIntView{v.index()}.value();
                return p.with(std::move(ix));
            }
            case ECode::SliceIndex: {
                lir_view::ESliceIndexView v{e};
                bir::Place p = deref_of(v.slice());
                // The same FAKE borrow the IndexRead arm takes, and for the same
                // reason: `x[1][{ x = yr; 2 }]` reassigns the slice the outer
                // index reads (rustc E0510). MIR fake-borrows the indexed place
                // and its PREFIXES; the root is the prefix a write to `x` hits.
                bir::LocalId fake = bir::kNoLocal;
                if (v.index() && index_may_write(v.index()) && index_base_needs_fake(p)) {
                    fake = synth_ref_temp({}, false);
                    bir::Rvalue fr = ref_of(bir::Place{p.local, {}}, false, /*two_phase=*/false);
                    fr.fake = 1;
                    assign({fake, {}}, std::move(fr));
                }
                bir::Proj ix(bir::Proj::K::Index);
                ix.index = operand_local(v.index());
                if (fake != bir::kNoLocal) {
                    bir::Stmt rd(bir::Stmt::K::Read);
                    bir::Operand fo; fo.k = bir::Operand::K::Copy; fo.place = {fake, {}};
                    rd.rv.ops.push_back(std::move(fo));
                    emit(std::move(rd));
                }
                return p.with(std::move(ix));
            }
            default:
                return std::nullopt;
        }
    }
    // ── custom-DST field places ──
    // Sema and mono spell a field of a custom DST reached through its fat
    // pointer R as arithmetic off R's data half: a sized prefix field is
    // `*cast(ptr(R) + off)` (a Deref), the unsized tail the fat value
    // `{ptr(R) + off | dyn_tail_addr(R, off), len(R)}` (a SliceLit). Both carry
    // the field (DST_FIELD), and the place is `(*R).field`, as in MIR. None
    // for any other expression; `tail_only`: the tail's fat value alone.
    std::optional<bir::Place> dst_place_(lir_view::ExprRef e, bool tail_only = false) {
        const bool tail = e && e.kind() == ECode::SliceLit;
        auto [field, r] = lir_view::dst_field_of(e);
        if (field.empty() || (tail_only && !tail)) return std::nullopt;
        if (!r) {
            std::fprintf(stderr, "internal compiler error: borrow check: `%s`: a custom-DST field projection "
                         "of an unknown shape\n", body_.name.c_str());
            std::abort();
        }
        TypeRef rt = r.type(pool_);
        bir::Proj f(bir::Proj::K::Field, std::string(field));
        if (!tail) f.ty = e.type(pool_);
        return deref_of(r, rt ? rt.pointee() : TypeRef{}).with(std::move(f));
    }
    // `*E` for a reference-valued E: the tail place itself when E is a
    // custom-DST tail projection, else E's place (or temporary) dereferenced.
    // `*E`; `*&*b` of a Box is the place `*b` itself (an unsized Box place is spelled by its reborrow).
    bir::Place deref_of(lir_view::ExprRef e, TypeRef pointee = {}) {
        if (auto p = dst_place_(e, /*tail_only=*/true)) return *p;
        if (lir_view::ExprRef in = lir_view::dst_place_of_fat_ref_(e, pool_))
            if (auto p = place_of(in)) return *p;
        bir::Proj d(bir::Proj::K::Deref);
        d.ty = pointee;
        return place_or_temp(e).with(std::move(d));
    }
    // Does indexing `base` need MIR's fake borrow of it while the index runs?
    // MEASURED against rustc 1.98.1: `arr[{ arr = [4,5,6]; 1 }]`,
    // `a[{ a[0] = 9; 1 }]` and `x[{ x = &y; 1 }]` (x: &[T]) are all ACCEPTED —
    // an array's length is static, and a lone `*x` is read through a copy of
    // the pointer — while `x[1][{ x = yr; 2 }]` is E0510: there the slice being
    // indexed is reached through a pointer STORED INSIDE the place, `(*x)[1]`.
    // So: only a base with a Deref that follows another projection.
    static bool index_base_needs_fake(const bir::Place& base) {
        for (size_t k = 1; k < base.proj.size(); ++k)
            if (base.proj[k].k == bir::Proj::K::Deref) return true;
        return false;
    }
    // Can this expression WRITE anything? A constant or a plain place cannot;
    // anything with a block, a call or an assignment in it can. Used to decide
    // whether an index expression needs the bounds-check fake borrow above.
    static bool index_may_write(lir_view::ExprRef e) {
        if (!e) return false;
        switch (e.kind()) {
            case ECode::LitInt: case ECode::LitBool: case ECode::VarRef: case ECode::EnvField:
            case ECode::FieldRead: case ECode::TupleIndex: case ECode::Cast:
                return false;
            default:
                return true;
        }
    }
    // A place for `e`: the place itself, or a temporary holding its value.
    bir::Place place_or_temp(lir_view::ExprRef e) {
        if (auto p = place_of(e)) return *p;
        bir::LocalId t = temp(e ? e.type(pool_) : TypeRef{});
        lower_into(bir::Place{t, {}}, e);
        return bir::Place{t, {}};
    }
    // The local an index operand is evaluated into (constants need none).
    bir::LocalId operand_local(lir_view::ExprRef e) {
        bir::Operand o = operand(e);
        if (o.k == bir::Operand::K::Const) return bir::kNoLocal;
        if (o.place.proj.empty()) return o.place.local;
        bir::LocalId t = temp(e.type(pool_));
        bir::Rvalue rv(bir::Rvalue::K::Use);
        rv.ops.push_back(std::move(o));
        assign({t, {}}, std::move(rv));
        return t;
    }

    // ── operands ──
    bir::Operand read_place(bir::Place p, TypeRef t) {
        bir::Operand o;
        o.k     = is_copy(t) ? bir::Operand::K::Copy : bir::Operand::K::Move;
        o.place = std::move(p);
        return o;
    }
    bir::Operand operand(lir_view::ExprRef e) {
        if (!e) return {};
        if (is_constant(e)) return const_op(e);
        if (auto p = place_of(e)) return read_place(*p, e.type(pool_));
        bir::LocalId t = temp(e.type(pool_));
        lower_into(bir::Place{t, {}}, e);
        return read_place({t, {}}, e.type(pool_));
    }
    // A call argument, evaluated into its own temporary BEFORE the call, as
    // MIR building does (`_5 = copy c.n; call f(move _4, move _5)`): the
    // argument's read happens at its own point, ahead of the call where the
    // two-phase reservations activate.
    bir::Operand call_operand(lir_view::ExprRef e) {
        if (!e) return {};
        if (is_constant(e)) return const_op(e);
        auto p = place_of(e);
        if (!p) return operand(e);
        bir::LocalId t = temp(e.type(pool_));
        bir::Rvalue rv(bir::Rvalue::K::Use);
        rv.ops.push_back(read_place(*p, e.type(pool_)));
        assign({t, {}}, std::move(rv));
        return read_place({t, {}}, e.type(pool_));
    }
    bir::Operand const_op(lir_view::ExprRef e) {
        bir::Operand o;
        o.type = e.type(pool_);
        return o;
    }
    bool is_constant(lir_view::ExprRef e) const {
        switch (e.kind()) {
            case ECode::LitInt: case ECode::LitFloat: case ECode::LitBool:
            case ECode::LitStr: case ECode::EnumLit: case ECode::SizeOf:
            case ECode::AlignOf: case ECode::TypeCodeOf: case ECode::GenericRef:
                return true;
            case ECode::VarRef: {
                lir_view::EVarRefView v{e};
                return find_local(v.name(), v.var_slot()) == bir::kNoLocal;
            }
            default:
                return false;
        }
    }

    // ── borrows ──
    // `&place` or `&mut place`. The loan's place is the place itself; its
    // mutability is the reference type's.
    bir::Rvalue ref_of(bir::Place p, bool is_mut, bool two_phase) {
        bir::Rvalue rv(bir::Rvalue::K::Ref);
        rv.place     = std::move(p);
        rv.mut_      = is_mut;
        rv.two_phase = two_phase;
        rv.what      = is_mut ? "&mut" : "&";
        return rv;
    }

    // ── expressions into a destination ──
    void lower_into(bir::Place dest, lir_view::ExprRef e) {
        if (!e) return;
        // A local given a STATIC's address (`let p = &mut BAR`, sema's
        // `__static_addr:` spelling) points into 'static storage.
        if (e.kind() == ECode::VarRef && dest.proj.empty() && dest.local < body_.locals.size() &&
            lir_view::EVarRefView{e}.name().starts_with("__static_addr:"))
            body_.locals[dest.local].static_addr = true;
        // Extending positions are `&E` itself and the operands of a braced
        // struct / tuple / array literal; anything else (a call's arguments,
        // an operator's operands) ends the extension.
        struct ExtGuard { bool& f; bool v; ~ExtGuard() { f = v; } } ext_guard{extending_, extending_};
        switch (e.kind()) {
            case ECode::AddrOf: case ECode::AddrOfTemp: case ECode::StructLit:
            case ECode::TupleLit: case ECode::ArrLit:
            // A tuple-variant constructor's arguments (`Some(&mk())`), as a tuple struct's.
            case ECode::EnumLitData:
            // `&[&t]` coerced to `&[&dyn Tc]` is a SliceLit / a cast around the
            // borrow: the operand of a cast is an extending position too.
            case ECode::SliceLit: case ECode::Cast: break;
            default: extending_ = false; break;
        }
        switch (e.kind()) {
            case ECode::AddrOf: {
                lir_view::EAddrOfView v{e};
                bir::LocalId l = find_local(v.var_name(), ~0u);
                TypeRef t = e.type(pool_);
                // A borrow of a name no binding holds is a lowering sema did not
                // finish (it took `&mut K` of a const item, which returned a dead
                // frame slot): loud, never an unchecked 'static value. Census
                //: no hit in the corpus (12575 files) or stdlib.
                if (l == bir::kNoLocal) {
                    unsupported("address-of an unknown name `" + std::string(v.var_name()) + "`");
                    assign(dest, bir::Rvalue(bir::Rvalue::K::Use));
                    return;
                }
                if (t && t.kind() == LogosType::Kind::Ptr) {
                    bir::Rvalue rv(bir::Rvalue::K::RawAddr);
                    rv.place = {l, {}};
                    assign(dest, std::move(rv));
                    return;
                }
                bool m = t && (t.kind() == LogosType::Kind::MutRef || t.mut_ptr());
                assign(dest, ref_of({l, {}}, m, false));
                return;
            }
            case ECode::AddrOfTemp: {
                lir_view::EAddrOfTempView v{e};
                TypeRef t = e.type(pool_);
                // `&*fat` where the inner expression already IS the fat
                // reference (a borrow of an unsized place: `&self.inner.val`
                // for `T = dyn`, `&v[..]`): same type in and out, no new loan.
                // ⚠ NOT `&mut *m` written over a `&mut dyn` / `&mut [T]`: that
                // is a reborrow of the place `*m` (a loan), and lowering it as
                // `m` itself MOVED the `&mut`.
                // The fat type in and out: `&mut w.h` over a `&mut dyn` field is `&mut &mut dyn`, a loan of `w.h`.
                auto dyn_ref = [](TypeRef x) { return x.kind() != LogosType::Kind::Ptr && dyn_pointee_of(x); };
                if (TypeRef it = v.inner() ? v.inner().type(pool_) : TypeRef{};
                    it && t &&
                    !(v.inner().kind() == ECode::Deref && (v.is_mut() || it.exclusive_borrow())) &&   // ADR 0047 D4: `&*m` too
                    ((slice_ref_pointee_of(it) && slice_ref_pointee_of(t)) || (dyn_ref(it) && dyn_ref(t)) ||
                     (it.kind() == t.kind() && v.inner().kind() == ECode::SliceLit &&
                      !lir_view::dst_field_of(v.inner()).first.empty()))) {
                    // `&p.tail` of a custom DST: a borrow of the tail as mutable as the `&` is.
                    if (auto tp = dst_place_(v.inner(), /*tail_only=*/true)) assign(dest, ref_of(*tp, t.exclusive_borrow(), false));
                    else lower_into(std::move(dest), v.inner());
                    return;
                }
                // Rvalue static promotion (Rust reference, "constant
                // promotion"): a SHARED borrow of a constant is a `&'static` to
                // a promoted constant, not a loan of a temporary — `return
                // &5i32;` is legal. The SHARED predicate the emitter reads
                // (const_promote.hpp): a shape claimed here that the emitter
                // puts in the frame is an admitted dangle — measured with a
                // private copy that took nested arrays and `&"s"`.
                if (!v.is_mut() && v.inner() && t && t.kind() != LogosType::Kind::Ptr &&
                    const_promote::is_const_value(v.inner(), pool_,
                        [this](TypeRef st) {   // its OWN destructor (value-based, const_promote.hpp)
                            return st.kind() == LogosType::Kind::Enum ? has_drop_impl(ts_, st, st.enum_name())
                                                                      : has_drop_impl(ts_, st, st.struct_name());
                        })) {
                    assign(std::move(dest), bir::Rvalue(bir::Rvalue::K::Use));
                    return;
                }
                // `&mut *x.deref()`: the deref feeding a mutable borrow is a
                // `deref_mut`, whatever the L-IR spelled (sema may emit the
                // shared one for a mutable receiver).
                bool saved = mut_deref_ctx_;
                mut_deref_ctx_ = v.is_mut();
                bir::Place p;
                bool saved_ept = extend_place_temps_;
                extend_place_temps_ = extending_;
                auto known = place_of(v.inner());
                extend_place_temps_ = saved_ept;
                if (known) p = *known;
                else {
                    // The borrowed temporary. In an extending position of a
                    // `let` it lives as long as the binding; its own operands
                    // do not.
                    bir::LocalId tl = new_local("_t" + std::to_string(body_.locals.size()),
                                                bir::LocalKind::Temp, v.inner().type(pool_), true, ~0u, line_);
                    if (extending_) declare_outer(tl); else declare(tl);
                    // The operand of an extending `&` is itself in an extending
                    // position (`&&&x`); lower_into ends the extension at the
                    // first expression that is not one.
                    lower_into(bir::Place{tl, {}}, v.inner());
                    p = bir::Place{tl, {}};
                }
                mut_deref_ctx_ = saved;
                if (t && t.kind() == LogosType::Kind::Ptr) {
                    bir::Rvalue rv(bir::Rvalue::K::RawAddr);
                    rv.place = std::move(p);
                    assign(dest, std::move(rv));
                    return;
                }
                assign(dest, ref_of(std::move(p), v.is_mut(), false));
                return;
            }
            case ECode::BinOp: {
                lir_view::EBinOpView v{e};
                // `&&` / `||` SHORT-CIRCUIT: the right operand runs on one arm
                // only, as MIR builds it. As a strict op, an assignment in the
                // right operand read as definite (`false && { i = 5; true }`).
                if (v.op() == "&&" || v.op() == "||") {
                    bir::Operand c = operand(v.lhs());
                    bir::BlockId rhs = new_block(), done = new_block(), join = new_block();
                    bool is_and = v.op() == "&&";
                    branch(bir::Operand(c), is_and ? std::vector<bir::BlockId>{rhs, done}
                                                   : std::vector<bir::BlockId>{done, rhs});
                    cur_ = rhs; lower_into(dest, v.rhs()); goto_(join);
                    cur_ = done;
                    bir::Rvalue use(bir::Rvalue::K::Use);
                    use.ops.push_back(as_read(std::move(c)));
                    assign(dest, std::move(use));
                    goto_(join);
                    cur_ = join;
                    return;
                }
                bir::Rvalue rv(bir::Rvalue::K::Op);
                rv.what = std::string(v.op());
                // Comparison operators take references: their operands are
                // read. An arithmetic / bitwise operator over a MOVE type is the
                // trait method, which takes both operands BY VALUE (`Add::add(self,
                // rhs)`): they are moved (`x + y; x` is E0382). On Copy scalars
                // the operand is a copy either way.
                const std::string_view opn = v.op();
                const bool by_value = opn == "+" || opn == "-" || opn == "*" || opn == "/" ||
                                      opn == "%" || opn == "&" || opn == "|" || opn == "^" ||
                                      opn == "<<" || opn == ">>";
                auto side = [&](lir_view::ExprRef x) {
                    bir::Operand o = operand(x);
                    return by_value ? o : as_read(std::move(o));
                };
                rv.ops.push_back(side(v.lhs()));
                rv.ops.push_back(side(v.rhs()));
                assign(dest, std::move(rv));
                return;
            }
            case ECode::Unary: {
                lir_view::EUnaryView v{e};
                bir::Rvalue rv(bir::Rvalue::K::Op);
                rv.what = std::string(v.op());
                rv.ops.push_back(as_read(operand(v.operand())));
                assign(dest, std::move(rv));
                return;
            }
            case ECode::Cast: {
                bir::Rvalue rv(bir::Rvalue::K::Op);
                rv.what = "cast";
                // `r as *mut T` with r: &mut T reborrows r (Rust); r stays usable.
                lir_view::ExprRef op = lir_view::ECastView{e}.operand();
                bir::Operand o = operand(op);
                if (op && op.type(pool_) && op.type(pool_).exclusive_borrow())
                    o = as_read(std::move(o));
                rv.ops.push_back(std::move(o));
                assign(dest, std::move(rv));
                return;
            }
            case ECode::SliceLen: case ECode::SlicePtr: {
                auto s = e.kind() == ECode::SliceLen ? lir_view::ESliceLenView{e}.slice()
                                                     : lir_view::ESlicePtrView{e}.slice();
                bir::Rvalue rv(bir::Rvalue::K::Op);
                rv.what = e.kind() == ECode::SliceLen ? "len" : "ptr";
                rv.ops.push_back(as_read(operand(s)));
                assign(dest, std::move(rv));
                return;
            }
            case ECode::PtrArith: case ECode::PtrDiff: {
                bir::Rvalue rv(bir::Rvalue::K::Op);
                rv.what = "ptr";
                if (e.kind() == ECode::PtrArith) {
                    lir_view::EPtrArithView v{e};
                    rv.ops.push_back(as_read(operand(v.ptr())));
                    rv.ops.push_back(as_read(operand(v.offset())));
                } else {
                    lir_view::EPtrDiffView v{e};
                    rv.ops.push_back(as_read(operand(v.lhs())));
                    rv.ops.push_back(as_read(operand(v.rhs())));
                }
                assign(dest, std::move(rv));
                return;
            }
            case ECode::StructLit: {
                // CoerceUnsized (`rc as Rc<dyn Tr>`): sema rebuilds the SAME
                // struct at new type arguments from the source's one pointer
                // field, `Rc { inner: rc.inner as *mut RcInner<dyn Tr> }`. The
                // coercion consumes `rc`; the raw field read alone is a Copy.
                if (TypeRef tt = e.type(pool_); tt && tt.kind() == LogosType::Kind::Struct) {
                    lir_view::ExprRef only; std::string_view only_name; int n = 0;
                    lir_view::EStructLitView{e}.each_field([&](std::string_view fname, lir_view::ExprRef fv) {
                        ++n; only = fv; only_name = fname;
                    });
                    lir_view::ExprRef fr = only;
                    if (n == 1 && fr && fr.kind() == ECode::Cast) fr = lir_view::ECastView{fr}.operand();
                    if (n == 1 && fr && fr.kind() == ECode::FieldRead &&
                        lir_view::EFieldReadView{fr}.field() == only_name) {
                        lir_view::ExprRef src = lir_view::EFieldReadView{fr}.receiver();
                        TypeRef sty = src ? src.type(pool_) : TypeRef{};
                        if (sty && sty.kind() == LogosType::Kind::Struct &&
                            sty.struct_name() == tt.struct_name() && !(sty == tt)) {
                            bir::LocalId whole = temp(sty);
                            bir::Rvalue mv(bir::Rvalue::K::Use);
                            mv.ops.push_back(read_place(place_or_temp(src), sty));
                            assign({whole, {}}, std::move(mv));
                            // The struct is cast as a value: what the source held (`Box<S<'a>>`)
                            // is what the target's object holds (`Box<dyn Tr>`); its raw field
                            // alone would drop every region.
                            bir::Rvalue cast(bir::Rvalue::K::Op);
                            cast.what = "cast";
                            cast.ops.push_back(read_place({whole, {}}, sty));
                            assign(dest, std::move(cast));
                            return;
                        }
                    }
                }
                bir::Rvalue rv(bir::Rvalue::K::Aggregate);
                rv.what = std::string(lir_view::EStructLitView{e}.name());
                // Each operand at its own point, in order, as MIR building does
                // (`as_operand` with a temporary): `S { a: v, n: v.len() }`
                // moves v before the second field reads it (rustc E0382).
                lir_view::EStructLitView{e}.each_field([&](std::string_view fname, lir_view::ExprRef fv) {
                    rv.ops.push_back(call_operand(fv));
                    rv.field_names.emplace_back(fname);
                });
                assign_literal_(dest, std::move(rv), e.type(pool_));
                return;
            }
            case ECode::TupleLit: {
                bir::Rvalue rv(bir::Rvalue::K::Aggregate);
                rv.what = "tuple";
                lir_view::ETupleLitView{e}.each_elem([&](lir_view::ExprRef el) {
                    rv.ops.push_back(call_operand(el));   // in order: see StructLit
                });
                assign(dest, std::move(rv));
                return;
            }
            case ECode::ArrLit: {
                bir::Rvalue rv(bir::Rvalue::K::Aggregate);
                rv.what = "array";
                lir_view::EArrLitView{e}.each_elem([&](lir_view::ExprRef el) {
                    rv.ops.push_back(call_operand(el));   // in order: see StructLit
                });
                assign(dest, std::move(rv));
                return;
            }
            case ECode::EnumLitData: {
                bir::Rvalue rv(bir::Rvalue::K::Aggregate);
                rv.what = std::string(lir_view::EEnumLitDataView{e}.variant());
                lir_view::EEnumLitDataView{e}.each_payload([&](lir_view::ExprRef pl) {
                    rv.ops.push_back(call_operand(pl));   // in order: see StructLit
                });
                assign_literal_(dest, std::move(rv), e.type(pool_));
                return;
            }
            case ECode::SliceLit: {
                lir_view::ESliceLitView v{e};
                if (auto tp = dst_place_(e)) {   // the tail's fat reference: a borrow of `(*R).tail`
                    TypeRef tt = e.type(pool_);
                    assign(dest, ref_of(*tp, tt && tt.exclusive_borrow(), false));
                    return;
                }
                bir::Rvalue rv(bir::Rvalue::K::Aggregate);
                rv.what = "slice";
                rv.ops.push_back(operand(v.base()));
                rv.ops.push_back(operand(v.len()));
                assign(dest, std::move(rv));
                return;
            }
            // The arms of an extending `if` / `match` and the tail of an
            // extending block are extending positions too (Rust 1.79,
            // `destructors.scope.lifetime-extension.exprs`): `let k = if c {
            // &T {..} } else { .. };` keeps the arm's temporary to the end of
            // the let's block. The condition, the scrutinee and a block's
            // statements are not.
            case ECode::IfExpr: {
                lir_view::EIfExprView v{e};
                bir::Operand c = operand(v.cond());
                bir::BlockId bt = new_block(), bf = new_block(), join = new_block();
                branch(std::move(c), {bt, bf});
                extending_ = ext_guard.v;
                cur_ = bt; lower_into(dest, v.then_val()); goto_(join);
                extending_ = ext_guard.v;
                cur_ = bf; lower_into(dest, v.else_val()); goto_(join);
                cur_ = join;
                return;
            }
            case ECode::BlockExpr: {
                lir_view::EBlockExprView v{e};
                push_scope();
                if (auto b = v.block()) lower_block_stmts(b);
                extending_ = ext_guard.v;
                if (v.result()) lower_into(dest, v.result());
                // A block without a tail is `()`: its destination is written
                // (`let u: () = { a = 1; };` — `u` is initialized).
                else assign(dest, bir::Rvalue(bir::Rvalue::K::Use));
                pop_scope();
                return;
            }
            case ECode::MatchExpr: {
                lir_view::EMatchExprView v{e};
                match_arm_ext_ = ext_guard.v;
                lower_match(v.scrut(), [&](auto&& f) { v.each_arm(f); }, &dest);
                return;
            }
            case ECode::Call: case ECode::MethodCall: case ECode::ClosureCall:
            case ECode::FnPtrCall: case ECode::FormatCall:
                lower_call(dest, e);
                return;
            case ECode::ClosureBox: {
                // A closure VALUE is an aggregate of its captures, as MIR builds
                // Rvalue::Aggregate(AggregateKind::Closure, ..): a by-reference
                // capture issues its loan HERE, at the construction point, and a
                // by-value one moves. The mode is READ (closure_keys::
                // CAPTURE_MODES), never derived from {IS_MOVE, MUT_CAPTURES} —
                // that pair cannot separate ByValue from ImmBorrow and loses the
                // mutation whenever sema widened the path to an LCA.
                // ⚠ THE BODY IS NOT LOWERED BY THIS ARM. A violation visible only
                // inside the closure stays with the old checker and shows up as
                // an `old_only` row; the body becomes its own bir::Body later.
                lir_view::EClosureBoxView v{e};
                // ADR 0029 S5b: the BODY becomes its own `bir::Body`, as MIR
                // gives a closure one. Recorded here, lowered after this body.
                closures_.push_back(e);
                bir::Rvalue rv(bir::Rvalue::K::Aggregate);
                rv.what = std::string(v.closure_id());
                if (auto cit = v.body() ? idx_.closure_by_body.find(v.body().addr()) : idx_.closure_by_body.end();
                    cit != idx_.closure_by_body.end())
                    rv.closure_fn = cit->second;
                std::vector<std::pair<std::string, TypeRef>> caps;
                v.each_capture(pool_, [&](std::string_view n, TypeRef t) {
                    caps.emplace_back(std::string(n), t);
                });
                for (uint64_t i = 0; i < caps.size(); ++i) {
                    // R0: the capture is taken from its SOURCE place.
                    // ADR 0053 R8b: a narrow capture's source is its place, through derefs too.
                    auto src = v.capture_source(i);
                    TypeRef leaf = v.capture_field_type(pool_, i);
                    auto sp = !src ? std::nullopt : dst_place_(src, /*tail_only=*/true);
                    if (src && !sp) sp = place_of(src);
                    if (!sp || (!leaf && !sp->proj.empty())) {
                        unsupported("closure: a capture's source is no binding in scope");
                        assign(dest, bir::Rvalue(bir::Rvalue::K::Use));
                        return;
                    }
                    bir::Place p = leaf ? *sp : bir::Place{sp->local, {}};
                    // CAPTURE_PATHS is `root.f.g`; the tail after the root is a
                    // chain of field projections on the place (`*` a deref).
                    std::string_view path = v.capture_path(i);
                    TypeRef cur = caps[i].second;
                    if (!leaf && path.size() > caps[i].first.size() &&
                        path.substr(0, caps[i].first.size()) == caps[i].first) {
                        std::string_view tail = path.substr(caps[i].first.size() + 1);
                        while (!tail.empty()) {
                            auto dot = tail.find('.');
                            std::string_view f = dot == std::string_view::npos ? tail : tail.substr(0, dot);
                            tail = dot == std::string_view::npos ? std::string_view{} : tail.substr(dot + 1);
                            if (f == "*") {
                                bir::Proj dr(bir::Proj::K::Deref);
                                cur = cur.kind() == LogosType::Kind::Struct ? cur.type_args()[0] : cur.pointee();
                                dr.ty = cur;
                                p = p.with(std::move(dr));
                                continue;
                            }
                            // A FIELD REACHED THROUGH A REFERENCE IS REACHED BY
                            // DEREFERENCING IT, and the place has to say so. The
                            // capture path is a DOTTED STRING (`this.x`), which
                            // spells no deref even when the root is a `&mut`, so
                            // the place read `this.x` with a bare Field step —
                            // and `write_place`'s `!has_borrowing_deref` guard
                            // then took the write for a write to the BINDING,
                            // demanding `let mut this`. rustc demands nothing:
                            // writing THROUGH a `&mut` is not reassigning it
                            // (MEASURED, `let this = &mut f; let mut r = ||
                            // { this.x = this.x + 10; };` compiles). The DIRECT
                            // spelling of the same write was already right —
                            // only the capture path, which builds its place
                            // from the string instead of from the type, was not.
                            while (cur && (cur.kind() == LogosType::Kind::Ref ||
                                           cur.kind() == LogosType::Kind::MutRef)) {
                                bir::Proj dr(bir::Proj::K::Deref);
                                cur = cur.pointee();
                                dr.ty = cur;
                                p = p.with(std::move(dr));
                            }
                            bir::Proj pr(bir::Proj::K::Field, std::string(f));
                            cur = field_type(cur, f);
                            pr.ty = cur;
                            p = p.with(std::move(pr));
                        }
                    }
                    if (leaf) cur = leaf;
                    const uint8_t mode = v.capture_mode(i);
                    // (The guard that used to stand here — refusing a move-type
                    // capture in a non-`move` closure — is gone: sema now
                    // records ByValue when the BODY CONSUMES the capture, which
                    // is rustc's rule, so an ImmBorrow on a move type is a
                    // known fact and no longer an unknown.)
                    // A SHARED REFERENCE IS Copy, SO AN ImmBorrow OF ONE IS A
                    // COPY OF IT, NOT A LOAN OF THE LOCAL THAT HOLDS IT. rustc
                    // captures the PLACE the body touches (RFC 2229): for
                    // `|| *r` with `r: &'a i64` that is `*r`, so the env holds a
                    // `&'a i64` and the closure borrows nothing of the enclosing
                    // frame. The capture PATH is a dotted string and a deref is
                    // not spellable in it, so the path names the root `r` and
                    // this arm issued `& r` — a loan of a LOCAL, which then
                    // escaped with the closure and made `fn mk<'a>(r: &'a i64)
                    // -> Box<dyn Fn() -> i64 + 'a>` refuse (rustc accepts it,
                    // MEASURED). Copying the reference gives the same env value
                    // with the same region and no loan at all.
                    // ⚠ SHARED ONLY. A `&mut` is not Copy: rustc REBORROWS it,
                    // and the reborrow is a real loan of the place that holds it.
                    const bool copy_shared_ref =
                        mode == 0 && cur && (cur.kind() == LogosType::Kind::Ref ||
                                             (cur.fat_borrow() && v.capture_field_repr(i) == 0));
                    if (mode == 2 || copy_shared_ref) {    // ByValue, or a Copy of a `&T`
                        rv.ops.push_back(read_place(std::move(p), cur));
                    } else {
                        // A MutBorrow recorded for a WIDENED path is known only
                        // for a place wider than the one the body touches, so it
                        // is taken as a shared loan — which is exactly what the
                        // folded `mut_captures` bit used to encode, now stated
                        // rather than implied.
                        const bool m = mode == 1 && !v.capture_widened(i);
                        // A `&mut` the body writes only THROUGH is rustc's UNIQUE
                        // borrow of the place holding it: exclusive, but that place
                        // need not be `mut`. Held as its reborrow (CAPTURE_FIELD_REPRS
                        // 0), the loan is `&mut *p`; held by address (a field path),
                        // it is `&mut p` marked unique.
                        const bool uniq = m && cur && cur.exclusive_borrow() &&
                                          !v.capture_binding_stored(i);
                        if (uniq && v.capture_field_repr(i) == 0) {
                            bir::Proj dr(bir::Proj::K::Deref);
                            cur = cur.pointee();
                            dr.ty = cur;
                            p = p.with(std::move(dr));
                        }
                        bir::LocalId tmp = synth_ref_temp(cur, m);
                        bir::Rvalue rr = ref_of(std::move(p), m, /*two_phase=*/false);
                        rr.unique = uniq;
                        assign({tmp, {}}, std::move(rr));
                        bir::Operand o;
                        o.k = bir::Operand::K::Move;
                        o.place = {tmp, {}};
                        rv.ops.push_back(std::move(o));
                    }
                    rv.field_names.push_back(caps[i].first);
                }
                assign(dest, std::move(rv));
                return;
            }
            case ECode::PackExpand: {
                // `args...` in a variadic template (mono expands it per
                // instance): a read of the pack parameter, every element at once.
                lir_view::EPackExpandView v{e};
                // A `const N...` pack expands to its constants: no place is read.
                // KEY-IDENTITY: a TYPE-PARAMETER name, scoped to the template
                // whose signature declared it (const_packs_ is refilled per body).
                if (const_packs_.count(v.var_name())) { assign(dest, bir::Rvalue(bir::Rvalue::K::Use)); return; }
                bir::LocalId l = find_local(v.var_name(), ~0u);
                if (l == bir::kNoLocal) {
                    std::fprintf(stderr, "internal compiler error: borrow check: pack `%s...` in `%s` names no local\n",
                                 std::string(v.var_name()).c_str(), body_.name.c_str());
                    std::abort();
                }
                bir::Rvalue rv(bir::Rvalue::K::Use);
                rv.ops.push_back(read_place({l, {}}, e.type(pool_)));
                assign(dest, std::move(rv));
                return;
            }
            case ECode::WritLit: {
                // A Writ literal has two shapes and the L-IR already says which.
                // CLOSED (`@{ a: 1 }`, `quote_item!`): a pre-serialised blob
                // destined for rodata, no sub-expressions — a constant, which is
                // what the empty `Use` already was. The function was being
                // dropped from the comparison for a node that borrows nothing.
                // WITH CAPTURES (`@{ a: $x }`): the captures are ordinary
                // expressions evaluated here and patched into the template, so
                // the value is an AGGREGATE over them and may hold what they
                // hold. Reading them as operands is conservative in the right
                // direction: a capture that carries a loan reaches the result.
                // ⚠ NOT MODELLED: the call to `writ_build_from_template` the
                // capture shape lowers to. Sema resolves that callee and keeps
                // only its return type (lower_writ_lit), so the L-IR does not
                // name it and its SIGNATURE cannot be read — the result's
                // regions come from the aggregate instead of from the callee.
                lir_view::EWritLitView v{e};
                if (!v.has_captures()) {
                    assign(dest, bir::Rvalue(bir::Rvalue::K::Use));
                    return;
                }
                bir::Rvalue rv(bir::Rvalue::K::Aggregate);
                rv.what = "writ";
                v.each_capture_expr([&](lir_view::ExprRef c) {
                    rv.ops.push_back(operand(c));
                });
                assign(dest, std::move(rv));
                return;
            }
            case ECode::ReflectOf:
                // `EReflectOf{T}` has no sub-expressions at all — codegen lowers
                // it to the ADDRESS OF A STATIC (its type document's image plus
                // an offset), so it borrows nothing from the function and is a
                // constant here. The empty `Use` the refusal already wrote was
                // the right lowering; only the refusal beside it was wrong, and
                // it cost the whole enclosing function.
                assign(dest, bir::Rvalue(bir::Rvalue::K::Use));
                return;
            default: {
                // Constants and place expressions: a plain use.
                bir::Rvalue rv(bir::Rvalue::K::Use);
                rv.ops.push_back(operand(e));
                if (e.kind() == ECode::EnumLit) { assign_literal_(dest, std::move(rv), e.type(pool_)); return; }
                assign(dest, std::move(rv));
                return;
            }
        }
    }
    static bir::Operand as_read(bir::Operand o) {
        if (o.k == bir::Operand::K::Move) o.k = bir::Operand::K::Copy;
        return o;
    }
    void branch(bir::Operand d, std::vector<bir::BlockId> targets) {
        bir::Term t(bir::Term::K::Branch);
        t.discr   = std::move(d);
        t.targets = std::move(targets);
        terminate(std::move(t));
    }

    // rustc's AllowTwoPhase::Yes borrows: a method-receiver autoref, an
    // implicit reborrow at a coercion site, an overloaded `x op= y`. Sema
    // records which one it built (BorrowOrigin); nothing here infers it.
    static bool two_phase_origin(lir_schema::expr::BorrowOrigin o) {
        using BO = lir_schema::expr::BorrowOrigin;
        return o == BO::Autoref || o == BO::Reborrow || o == BO::CompoundAssign;
    }
    static lir_schema::expr::BorrowOrigin borrow_origin(lir_view::ExprRef a) {
        if (a && a.kind() == ECode::AddrOfTemp) return lir_view::EAddrOfTempView{a}.origin();
        if (a && a.kind() == ECode::AddrOf)     return lir_view::EAddrOfView{a}.origin();
        return lir_schema::expr::BorrowOrigin::Unknown;
    }
    // The `&mut` loan lowering `a` just issued into `op`'s temporary becomes a
    // two-phase reservation, activated by the call being built.
    void reserve_if_two_phase(lir_view::ExprRef a, const bir::Operand& op,
                              std::vector<std::pair<bir::BlockId, uint32_t>>& reservations) {
        if (!two_phase_origin(borrow_origin(a)) || !op.place.valid() || !op.place.proj.empty()) return;
        auto& stmts = body_.blocks[cur_].stmts;
        for (size_t i = stmts.size(); i-- > 0;) {
            auto& st = stmts[i];
            if (st.k != bir::Stmt::K::Assign || st.dest.local != op.place.local || !st.dest.proj.empty()) continue;
            if (st.rv.k == bir::Rvalue::K::Ref && st.rv.mut_) {
                st.rv.two_phase = true;
                reservations.emplace_back(cur_, uint32_t(i));
            }
            return;
        }
    }

    // ── calls ──
    // Receiver first, then arguments left to right, then the call. An
    // implicit `&mut` receiver (sema's AddrOfTemp autoref, or a bare place
    // passed to `&mut self`) is a TWO-PHASE borrow: reserved here, activated
    // at the call.
    void lower_call(bir::Place dest, lir_view::ExprRef e) {
        bir::Term t(bir::Term::K::Call);
        std::vector<std::pair<bir::BlockId, uint32_t>> reservations;
        auto arg_value = [&](lir_view::ExprRef a) {
            bir::Operand op = call_operand(a);
            reserve_if_two_phase(a, op, reservations);
            t.args.push_back(std::move(op));
        };
        // A reference parameter given a value that is neither a reference nor
        // a borrow node: sema left the autoref to codegen, so the loan is not
        // in the L-IR. Refuse rather than guess it.
        auto ref_param_gap = [&](lir_view::ExprRef a, TypeRef pt) {
            if (!a || !pt) return false;
            bool ref_param = pt.kind() == LogosType::Kind::Ref || pt.kind() == LogosType::Kind::MutRef;
            // A fat borrow (`&[T]`, `&dyn Tr`) IS a reference: a place of one is the
            // reference copied (an `&T` parameter at `T: ?Sized` in a generic caller).
            if (ref_param && !is_pointer_kind(a.type(pool_)) && a.type(pool_) &&
                !a.type(pool_).fat_borrow() && place_of(a)) {
                unsupported("call: a place for a reference parameter without a borrow node");
                return true;
            }
            return false;
        };
        switch (e.kind()) {
            case ECode::Call: {
                lir_view::ECallView v{e};
                t.callee = std::string(v.callee());
                if (flows_) t.flow = resolve_call_flow(*flows_, v.callee(), &idx_);
                std::vector<TypeRef> ptypes;
                lir_view::FunctionView cf = resolve_call(v.callee());
                // `T::build(d)` / `<T as Tr>::build(d)` in a template: the trait
                // item the call carries (ADR 0030 S8 row 6), by identity.
                if (!cf && !v.trait_item_trait().empty())
                    if (auto it = idx_.by_traitdecl.find(std::string(v.trait_item_trait()) + "::" +
                                                         std::string(v.trait_item_method()));
                        it != idx_.by_traitdecl.end())
                        cf = it->second;
                if (cf && !body_.tv_lt.empty()) t.type_args = v.type_args(pool_);
                if (cf) {
                    for (auto& pv : cf.params()) ptypes.push_back(pv.type(pool_));
                    t.has_sig = true;
                    t.sig_to_result = signature_mask(cf);
                    t.callee_fn = cf;
                    t.sig_mut_params = mut_param_mask_of_fn(cf);
                }
                size_t ai = 0;
                v.each_arg([&](lir_view::ExprRef a) {
                    TypeRef pt = ai < ptypes.size() ? ptypes[ai] : TypeRef{};
                    ++ai;
                    if (raw_addr_arg(a, pt, t)) return;
                    ref_param_gap(a, pt);
                    arg_value(a);
                });
                break;
            }
            case ECode::MethodCall: {
                lir_view::EMethodCallView v{e};
                t.callee = std::string(v.resolved_symbol().empty() ? v.method() : v.resolved_symbol());
                if (flows_) t.flow = resolve_method_flow(*flows_, idx_, pool_, v);
                if (auto f = resolve_method_exact(v)) {
                    t.has_sig = true;
                    t.sig_to_result = signature_mask(f);
                    t.callee_fn = f;
                    t.sig_mut_params = mut_param_mask_of_fn(f);
                } else if (auto df = resolve_trait_decl_(v, &t.recv_bound)) {
                    // A trait DEFAULT body's `self.m()`: the trait's declared
                    // signature. Its trait-level lifetimes are this body's own.
                    t.has_sig = true;
                    t.sig_to_result = signature_mask(df);
                    t.callee_fn = df;
                    t.sig_mut_params = mut_param_mask_of_fn(df);
                    t.trait_decl = true;
                } else if (is_deref_method(v)) {
                    // Deref::deref(&'a self) -> &'a Target.
                    t.has_sig = true;
                    t.sig_to_result = 1;
                } else if (v.vtable_index() >= 0) {
                    t.dyn_decl = resolve_dyn_decl_(v);
                    // Through the vtable no body's summary applies, least of all a same-named method's of
                    // another trait (resolve_method_flow's by-name fallback): the trait's declared signature
                    // says what the result borrows.
                    if (t.dyn_decl) {
                        t.has_sig = true;
                        t.sig_to_result = signature_mask(t.dyn_decl) | type_param_mask_(t.dyn_decl);
                    }
                }
                lir_view::ExprRef rcv = v.receiver();
                int sk = self_kind(v);
                bool place_op_mut = mut_deref_ctx_ && is_deref_method(v);
                if (sk == 1 && place_op_mut) sk = 2;
                mut_deref_ctx_ = false;   // applies to this call's receiver only
                if (rcv && rcv.kind() == ECode::AddrOfTemp) {
                    lir_view::EAddrOfTempView a{rcv};
                    bool m = a.is_mut() || place_op_mut;
                    bool saved = mut_deref_ctx_;
                    mut_deref_ctx_ = m;
                    bir::Place p = place_or_temp(a.inner());
                    mut_deref_ctx_ = saved;
                    bir::LocalId tmp = synth_ref_temp(a.inner().type(pool_), m);
                    bool tp = m && two_phase_origin(a.origin());
                    assign({tmp, {}}, ref_of(std::move(p), m, tp));
                    if (tp)
                        reservations.emplace_back(cur_, uint32_t(body_.blocks[cur_].stmts.size() - 1));
                    t.args.push_back(read_place({tmp, {}}, rcv.type(pool_)));
                } else if (rcv && sk == 3) {
                    auto f = resolve_method(v);
                    TypeRef p0 = f && !f.params_empty() ? f.params()[0].type(pool_) : TypeRef{};
                    if (p0 ? !raw_addr_arg(rcv, p0, t) : !raw_addr_place(rcv, t)) arg_value(rcv);
                } else if (rcv && sk >= 1 && (!is_pointer_kind(rcv.type(pool_)) || slice_ref_pointee_of(rcv.type(pool_)) ||
                                              (rcv.type(pool_).kind() != LogosType::Kind::Ptr && dyn_pointee_of(rcv.type(pool_))))) {
                    TypeRef rty = rcv.type(pool_);
                    bool fat_ref = rty && ((rty.kind() != LogosType::Kind::Ptr && dyn_pointee_of(rty)) || slice_ref_pointee_of(rty));
                    if (fat_ref) {
                        // `&dyn Tr`, `&mut [T]`, `&Dst`: the receiver IS a
                        // reference, and a method call REBORROWS it (`&*x`, a
                        // two-phase `&mut *x`) as it does a thin one — sema
                        // spells that reborrow for thin references only. Without
                        // the loan, `let y = x.f1(); x.f2(); use(y);` over `x:
                        // &mut dyn Foo` went unrefused.
                        bool m = sk == 2;
                        bir::Place p = deref_of(rcv);
                        if (t.dyn_decl && !p.proj.empty() && p.proj.back().k == bir::Proj::K::Deref) {
                            t.dyn_obj = p;
                            t.dyn_obj.proj.pop_back();
                        }
                        bir::LocalId tmp = synth_ref_temp({}, m);
                        assign({tmp, {}}, ref_of(std::move(p), m, m));
                        if (m)
                            reservations.emplace_back(cur_, uint32_t(body_.blocks[cur_].stmts.size() - 1));
                        bir::Operand o;
                        o.k = m ? bir::Operand::K::Move : bir::Operand::K::Copy;
                        o.place = {tmp, {}};
                        t.args.push_back(std::move(o));
                    } else {
                        // A value receiver of a `&self` / `&mut self` method with
                        // no borrow node in the L-IR (sema leaves the address-of
                        // to codegen for a `Box<dyn Tr>` handle, a zoned struct, a
                        // primitive rvalue). What the language means is not in
                        // doubt: `x.m()` borrows `x` — shared for `&self`, a
                        // two-phase `&mut` for `&mut self` — and an rvalue is
                        // borrowed through a temporary. The self kind comes from
                        // the callee's signature, not from the receiver's shape.
                        bool m = sk == 2;
                        bir::Place p = place_or_temp(rcv);
                        bir::LocalId tmp = synth_ref_temp(rty, m);
                        assign({tmp, {}}, ref_of(std::move(p), m, m));
                        if (m)
                            reservations.emplace_back(cur_, uint32_t(body_.blocks[cur_].stmts.size() - 1));
                        bir::Operand o;
                        o.k = m ? bir::Operand::K::Move : bir::Operand::K::Copy;
                        o.place = {tmp, {}};
                        t.args.push_back(std::move(o));
                    }
                } else if (rcv) {
                    arg_value(rcv);
                }
                {
                    std::vector<TypeRef> ptypes;
                    if (auto f = resolve_method(v))
                        for (auto& pv : f.params()) ptypes.push_back(pv.type(pool_));
                    size_t ai = 1;
                    v.each_arg([&](lir_view::ExprRef a) {
                        TypeRef pt = ai < ptypes.size() ? ptypes[ai] : TypeRef{};
                        ++ai;
                        if (raw_addr_arg(a, pt, t)) return;
                        ref_param_gap(a, pt);
                        arg_value(a);
                    });
                }
                break;
            }
            case ECode::ClosureCall: {
                lir_view::EClosureCallView v{e};
                t.callee = "<closure>";
                t.closure_call = true;
                // #434: `f(args)` is `Fn::call(&f, ..)`, `FnMut::call_mut(&mut
                // f, ..)` or `FnOnce::call_once(f, ..)` — as MIR has it, with
                // the autoref explicit and, for `&mut`, two-phase. Sema says
                // which (CallMode); Unknown keeps the plain read.
                using CM = lir_schema::expr::CallMode;
                lir_view::ExprRef c = v.callee();
                switch (v.call_mode()) {
                    case CM::Shared: case CM::Mut: {
                        bool m = v.call_mode() == CM::Mut;
                        TypeRef ct = c ? c.type(pool_) : TypeRef{};
                        bir::Place p = place_or_temp(c);
                        TypeRef pointee = ct;
                        if (TypeRef obj = ct && ct.kind() != LogosType::Kind::Ptr ? dyn_pointee_of(ct) : TypeRef{}) {
                            // `&dyn Fn*` / `&mut dyn Fn*`: a reborrow of the object `*f`, as mutable as
                            // its family asks (`&dyn FnMut` called is `&mut *f`: E0596 behind a `&`).
                            pointee = obj;
                            bir::Proj d(bir::Proj::K::Deref);
                            d.ty = obj;
                            p = p.with(std::move(d));
                        } else if (ct && (ct.kind() == LogosType::Kind::Ref ||
                                   ct.kind() == LogosType::Kind::MutRef) && ct.pointee()) {
                            // Called through `&F` / `&mut F`: a reborrow of `*f`.
                            // An FnMut call of a `&F` is `impl<F: Fn> FnMut for &F`,
                            // which only reads through it (`Fn::call(&**self)`).
                            if (ct.kind() == LogosType::Kind::Ref) m = false;
                            pointee = ct.pointee();
                            bir::Proj d(bir::Proj::K::Deref);
                            d.ty = pointee;
                            p = p.with(std::move(d));
                        }
                        bir::LocalId tmp = synth_ref_temp(pointee, m);
                        assign({tmp, {}}, ref_of(std::move(p), m, /*two_phase=*/m));
                        if (m)
                            reservations.emplace_back(cur_, uint32_t(body_.blocks[cur_].stmts.size() - 1));
                        bir::Operand o;
                        o.k = m ? bir::Operand::K::Move : bir::Operand::K::Copy;
                        o.place = {tmp, {}};
                        t.args.push_back(std::move(o));
                        // `Fn::call(&self, Args) -> Self::Output`: Output is
                        // fixed by `F` and `Args`, so the result cannot hold
                        // the autoref's loan — the declared signature, as for
                        // any other callee. Every other argument may reach it.
                        t.has_sig = true;
                        t.sig_to_result = ~uint64_t(1);
                        // ⚠ THE MASK EXCLUDES THE WHOLE ARGUMENT, AND THE
                        // CAPTURES ARE INSIDE IT. `Self::Output` cannot hold the
                        // AUTOREF's loan — that is what the mask says and it is
                        // right — but it may hold what `F` itself holds: `|| &l`
                        // returns `&'a i64` with `'a` from the capture. Dropping
                        // the argument dropped both, so `fn get() -> &i64 { let
                        // l = 5; (|| &l)() }` compiled clean. One origin is the
                        // autoref; the rest are the closure's, and they relate.
                        // A `dyn Fn*` object holds no visible capture: its Output is
                        // fixed by the trait's arguments, which the written signature
                        // relates below; the object's own region cannot reach it.
                        t.closure_recv = ct && ct.handle_kind().fn != TypeRef::FnFamily::Unstated ? -1 : 1;
                        break;
                    }
                    case CM::Once: {
                        t.args.push_back(call_operand(c));
                        // `FnOnce::call_once(f, ..)` of a closure LITERAL: its captures ride in `f` itself (no
                        // autoref), and reach the result as its body says — the receiver arm below, at offset 0.
                        TypeRef ct = c ? c.type(pool_) : TypeRef{};
                        if (ct && ct.kind() == LogosType::Kind::Closure && ct.closure_literal_id() &&
                            ct.handle_kind().fn == TypeRef::FnFamily::Unstated) {
                            t.has_sig = true;
                            t.sig_to_result = ~uint64_t(1);
                            t.closure_recv = 0;
                        }
                        break;
                    }
                    case CM::Unknown:
                        t.args.push_back(as_read(operand(c)));
                        break;
                }
                // A `dyn Fn*` object (`&dyn Fn(&'q i64) -> &'q i64`) has a
                // signature its author WROTE, as a fn pointer's is, so the call
                // is related by that type exactly like a FnPtrCall. A closure
                // LITERAL's type keeps the old path: its signature is the
                // literal's own, and its captures ride in the receiver.
                if (c) {
                    TypeRef ct = c.type(pool_);
                    while (ct && (ct.kind() == LogosType::Kind::Ref || ct.kind() == LogosType::Kind::MutRef))
                        ct = ct.pointee();
                    if (ct && ct.handle_kind().fn != TypeRef::FnFamily::Unstated) t.callee_fty = ct;
                    // A value of a type parameter bounded `Fn*(A, B) -> R`: its result holds
                    // what R names, so the arguments it relates are those R shares a region
                    // with (the callee, args[0], never: Output is fixed by F and Args).
                    std::string tv = ct && ct.kind() == LogosType::Kind::TypeVar ? std::string(ct.type_var_name()) : "";
                    for (size_t k = 0; tv.empty() && ct && k < body_.instance_tvs.size(); ++k)   // an instance's F
                        if (body_.instance_tvs[k].first == ct) tv = body_.instance_tvs[k].second;
                    if (!tv.empty())
                        if (auto it = body_.fn_bound_sigs.find(tv);
                            it != body_.fn_bound_sigs.end() &&
                            [&] { size_t n = 0; v.each_arg([&](lir_view::ExprRef) { ++n; }); return n; }() == it->second.first.size()) {
                            t.has_sig = true;
                            t.sig_to_result = signature_mask_of_sig(it->second.first, it->second.second, /*arg_off=*/1);
                        }
                }
                v.each_arg(arg_value);
                break;
            }
            case ECode::FnPtrCall: {
                lir_view::EFnPtrCallView v{e};
                // A call through a FN ITEM value (`let g = static_id; g(u)`)
                // calls a known function: judge it by that function's
                // declaration (its `where 'a: 'static` included), reading the
                // value itself as a use.
                if (TypeRef ft = v.callee() ? v.callee().type(pool_) : TypeRef{};
                    ft && ft.kind() == LogosType::Kind::FnItem) {
                    if (auto cf = resolve_call(std::string(ft.struct_name()))) {
                        bir::Stmt rd(bir::Stmt::K::Read);
                        rd.rv.ops.push_back(as_read(operand(v.callee())));
                        emit(std::move(rd));
                        t.callee = std::string(ft.struct_name());
                        t.callee_fn = cf;
                        t.has_sig = true;
                        t.sig_to_result = signature_mask(cf);
                        t.sig_mut_params = mut_param_mask_of_fn(cf);
                        v.each_arg(arg_value);
                        break;
                    }
                }
                t.callee = "<fnptr>";
                t.has_sig = true;
                t.callee_fty = v.callee() ? v.callee().type(pool_) : TypeRef{};
                t.sig_to_result = signature_mask_of_type(
                    v.callee() ? v.callee().type(pool_) : TypeRef{}, /*arg_off=*/1);
                t.sig_mut_params = mut_param_mask_of_type(
                    v.callee() ? v.callee().type(pool_) : TypeRef{}, /*arg_off=*/1);
                t.args.push_back(as_read(operand(v.callee())));
                v.each_arg(arg_value);
                break;
            }
            case ECode::FormatCall: {
                lir_view::EFormatCallView v{e};
                t.callee = "<format>";
                t.args.push_back(as_read(operand(v.fmt())));
                // Format arguments are taken by reference.
                v.each_arg([&](lir_view::ExprRef a) { t.args.push_back(as_read(operand(a))); });
                break;
            }
            default:
                break;
        }
        // The call writes a fresh temporary; the continuation block stores it
        // into `dest`. Arguments leave at the call, the result arrives after,
        // so `x = f(x)` moves x and then initialises it at DIFFERENT points.
        bir::LocalId res = temp({});
        // A call with no callee and no type to read regions off (`T::C`
        // through a bound) keeps its own type: the destination's would hand it
        // the regions it is about to be checked against.
        const bool typeless = !t.callee_fn && !t.callee_fty && e.type(pool_);
        body_.locals[res].type = dest.valid() && dest.proj.empty() && !typeless ? body_.locals[dest.local].type
                                                                                : e.type(pool_);
        t.dest = {res, {}};
        bir::BlockId next = new_block();
        // A call of type `!` (`panic(..)`) does not return: MIR gives it no
        // successor. With one, the path that never assigns `x` in `let x = if
        // c { 10 } else { panic("..") };` reached the join and `x` was read
        // uninitialised.
        bool diverges = e.type(pool_) && e.type(pool_).kind() == LogosType::Kind::Never;
        if (!diverges) t.targets = {next};
        terminate(std::move(t));
        bir::BlockId call_block = cur_;   // terminate() acted on cur_
        for (auto [b, st] : reservations) body_.two_phase.push_back({b, st, call_block});
        cur_ = next;
        if (diverges) { terminate(bir::Term(bir::Term::K::Unreachable)); cur_ = new_block(); return; }
        if (dest.valid()) {
            bir::Rvalue rv(bir::Rvalue::K::Use);
            rv.ops.push_back(read_place({res, {}}, body_.locals[res].type));
            assign(std::move(dest), std::move(rv));
        }
    }
    // Lifetime names a type mentions, and whether it holds an elided one.
    void lifetimes_in(TypeRef t, std::set<std::string>& names, bool& elided, int depth = 0) const {
        if (!t || depth > 16) return;
        switch (t.kind()) {
            case LogosType::Kind::Ref: case LogosType::Kind::MutRef: {
                std::string lt(t.lifetime());
                if (lt.empty() || lt == "'_") elided = true;
                else if (lt != "'static") names.insert(lt);
                lifetimes_in(t.pointee(), names, elided, depth + 1);
                return;
            }
            case LogosType::Kind::UnsizedSlice: lifetimes_in(t.elem(), names, elided, depth + 1); return;
            case LogosType::Kind::UnsizedDyn:   // what it erased: an elided region
                elided = true;
                for (auto& lt : dyn_trait_lts(t)) {
                    if (lt.empty() || lt == "'_" || lt == "_") elided = true;
                    else if (lt != "'static" && lt != "static") names.insert(lt[0] == '\'' ? lt : "'" + lt);
                }
                return;
            case LogosType::Kind::Array:
                lifetimes_in(t.elem(), names, elided, depth + 1);
                return;
            case LogosType::Kind::Tuple:
                for (auto& e : t.tuple_elems()) lifetimes_in(e, names, elided, depth + 1);
                return;
            case LogosType::Kind::Struct: case LogosType::Kind::Enum: {
                auto lts = t.lifetime_args();
                for (auto& lt : lts) {
                    if (lt.empty() || lt == "'_" || lt == "_") elided = true;
                    else if (lt != "'static" && lt != "static") names.insert(lt[0] == '\'' ? lt : "'" + lt);
                }
                for (auto& a : t.type_args()) lifetimes_in(a, names, elided, depth + 1);
                if (lts.empty() && names.empty() && bir_type_carries_loans(t, prog_, ts_))
                    elided = true;
                return;
            }
            case LogosType::Kind::Closure:
                if (!t.closure_literal_id()) { elided = true; return; }
                for (auto& e : t.closure_captures()) lifetimes_in(e, names, elided, depth + 1);
                return;
            case LogosType::Kind::AssocType:
                // A generic associated type's lifetime arguments (`Self::Batch<'_>`)
                // are regions of the projected type, as a struct's are; a plain
                // projection (`Self::Item`) names none.
                for (auto& lt : t.lifetime_args()) {
                    if (lt.empty() || lt == "'_" || lt == "_") elided = true;
                    else if (lt != "'static" && lt != "static") names.insert(lt[0] == '\'' ? lt : "'" + lt);
                }
                return;
            default:
                return;
        }
    }
    // Which arguments the result may borrow from, by the signature of `f`.
    // THE SAME QUESTION ASKED OF A FN-POINTER'S TYPE. A `fn(A, B) -> R` value
    // carries its regions in the type itself, so which parameters share one with
    // the result is readable without a FunctionView — and without it
    // `relate_call` bails on a fn-pointer call (`t.callee_fn` is null) and the
    // fallback ties the result to EVERY borrowing argument. `arg_off` is 1 for a
    // FnPtrCall, whose first operand is the pointer itself, so the bits line up
    // with `t.args`.
    // Which argument positions can be WRITTEN THROUGH, read off a fn-pointer's
    // type. An indirect call has no body to summarise, so this is what the
    // out-param fallback has instead.
    // The same mask read off a resolved callee's DECLARED parameters (self
    // included): a direct call with no flow summary — a generic TEMPLATE body
    // calling `Vec::push` — had no out-parameter relation at all, so
    // `result.push(&mut x.value)` in a loop never put the loan into `result`.
    uint64_t mut_param_mask_of_fn(lir_view::FunctionView cf) const {
        uint64_t mask = 0;
        auto ps = cf.params();
        for (size_t i = 0; i < ps.size() && i < 64; ++i) {
            TypeRef pt = ps[i].decl_type(pool_) ? ps[i].decl_type(pool_) : ps[i].type(pool_);
            if (!pt) continue;
            const bool writable = pt.kind() == LogosType::Kind::MutRef;
            if (writable) mask |= uint64_t(1) << i;
        }
        return mask;
    }
    uint64_t mut_param_mask_of_type(TypeRef fty, size_t arg_off) const {
        if (!fty) return 0;
        uint64_t mask = 0;
        auto ps = fty.closure_params();
        for (size_t i = 0; i < ps.size() && i + arg_off < 64; ++i) {
            TypeRef pt = ps[i];
            if (!pt) continue;
            const bool writable =
                pt.kind() == LogosType::Kind::MutRef ||
                bc_holds_mut_ref_type(ts_, pt);
            if (writable) mask |= uint64_t(1) << (i + arg_off);
        }
        return mask;
    }
    uint64_t signature_mask_of_type(TypeRef fty, size_t arg_off) const {
        if (!fty) return ~uint64_t(0);
        auto ps = fty.closure_params();
        return signature_mask_of_sig(std::vector<TypeRef>(ps.begin(), ps.end()), fty.closure_ret(), arg_off);
    }
    uint64_t signature_mask_of_sig(const std::vector<TypeRef>& ps, TypeRef ret, size_t arg_off) const {
        std::set<std::string> rnames;
        bool relided = false;
        lifetimes_in(ret, rnames, relided);
        if (rnames.empty() && !relided) return 0;
        uint64_t mask = 0;
        std::vector<size_t> ref_params;
        for (size_t i = 0; i < ps.size() && i + arg_off < 64; ++i) {
            std::set<std::string> pn;
            bool pe = false;
            lifetimes_in(ps[i], pn, pe);
            for (auto& n : pn) if (rnames.count(n)) mask |= uint64_t(1) << (i + arg_off);
            if (pe || !pn.empty()) ref_params.push_back(i + arg_off);
        }
        // An elided result with no `self` takes every input region — Rust
        // refuses that signature (E0106) and Logos accepts it, so the
        // conservative reading is the one that keeps every candidate.
        if (relided) for (size_t i : ref_params) mask |= uint64_t(1) << i;
        return mask;
    }
    // A trait method's signature names the trait's type parameters (`fn get(&self, x: X) -> X`),
    // which the object's type arguments fill (`dyn Tr<&'x i64>`): a parameter that names one the
    // result names may flow to it, whatever regions the argument carries. The vtable's callee is
    // that declaration, so signature_mask (regions only) alone saw no relation and `d.get(&l)`
    // returned `l`'s borrow unrelated.
    uint64_t type_param_mask_(lir_view::FunctionView f) const {
        std::set<std::string> rv;
        std::function<void(TypeRef, std::set<std::string>&, int)> vars = [&](TypeRef t, std::set<std::string>& out, int d) {
            if (!t || d > 24) return;
            if (t.kind() == LogosType::Kind::TypeVar) {
                if (t.type_var_name() != "Self") out.insert(std::string(t.type_var_name()));
                return;
            }
            if (t.kind() == LogosType::Kind::AssocType) { vars(t.assoc_base(), out, d + 1); return; }
            vars(t.pointee(), out, d + 1);
            vars(t.elem(), out, d + 1);
            for (auto a : t.type_args()) vars(a, out, d + 1);
            for (auto e : t.tuple_elems()) vars(e, out, d + 1);
            for (auto c : t.closure_params()) vars(c, out, d + 1);
            vars(t.closure_ret(), out, d + 1);
        };
        vars(f.decl_ret_type(pool_), rv, 0);
        if (rv.empty()) return 0;
        uint64_t mask = 0;
        auto ps = f.params();
        for (size_t i = 0; i < ps.size() && i < 64; ++i) {
            std::set<std::string> pv;
            vars(ps[i].decl_type(pool_), pv, 0);
            for (auto& v : pv) if (rv.count(v)) { mask |= uint64_t(1) << i; break; }
        }
        return mask;
    }
    uint64_t signature_mask(lir_view::FunctionView f) const {
        std::set<std::string> rnames;
        bool relided = false;
        lifetimes_in(f.ret_type(pool_), rnames, relided);
        if (rnames.empty() && !relided) return 0;
        auto ps = f.params();
        uint64_t mask = 0;
        std::vector<size_t> ref_params;
        for (size_t i = 0; i < ps.size() && i < 64; ++i) {
            std::set<std::string> pn;
            bool pe = false;
            lifetimes_in(ps[i].type(pool_), pn, pe);
            for (auto& n : pn) if (rnames.count(n)) mask |= uint64_t(1) << i;
            if (pe || !pn.empty()) ref_params.push_back(i);
        }
        if (relided) {
            TypeRef p0 = ps.empty() ? TypeRef{} : ps[0].type(pool_);
            bool self_ref = !ps.empty() && ps[0].name() == "self" && p0 &&
                            (p0.kind() == LogosType::Kind::Ref || p0.kind() == LogosType::Kind::MutRef);
            if (self_ref) mask |= 1;
            else for (size_t i : ref_params) mask |= uint64_t(1) << i;
        }
        return mask;
    }

    // The overloaded place operators: `*x` (Deref / DerefMut) and `x[i]`
    // (Index / IndexMut). Their result borrows the receiver, and in a mutable
    // context the step is the `_mut` one whatever the L-IR spelled.
    static bool is_deref_method(lir_view::EMethodCallView v) {
        auto m = v.method();
        return m == "deref" || m == "deref_mut" || m == "index" || m == "index_mut";
    }
    // The callee of a plain call: by its name. (A bare-name lookup — #83's
    // `<Type>__<method>` — is gone: every producer names the callee by
    // identity since ADR 0030 S8 row 6; census 0 over the corpus.)
    lir_view::FunctionView resolve_call(std::string_view callee) const {
        if (auto it = idx_.by_name.find(std::string(callee)); it != idx_.by_name.end()) {
            return it->second;
        }
        return {};
    }
    // The callee of a method call: by its resolved symbol, else by the mono
    // template key's bare spelling, else by the method's base name when every
    // candidate agrees on the receiver's reference kind (the same fallbacks
    // the counter-based checker's method_self_kind uses).
    // Exact resolution only: the resolved symbol, or the instance for this
    // receiver's concrete type. What the declared signature is read from.
    // Inside a trait DEFAULT template (`<pkg>.$traitdef$<Trait>__<m>…`), a
    // method call the L-IR left unresolved is the trait's own method: its
    // `<pkg>.$traitdecl$<Trait>__<method>` signature.
    lir_view::FunctionView resolve_trait_decl_(lir_view::EMethodCallView v, int* bound_idx = nullptr) const {
        if (!v.resolved_symbol().empty()) return {};
        // ADR 0030 S8 row 6: sema recorded the trait whose item this is — its
        // declared signature, by identity; `bound_idx` is the receiver
        // parameter's bound of that trait, when it is one directly.
        if (std::string_view id = v.trait_identity(); !id.empty()) {
            auto f = idx_.by_traitdecl.find(std::string(id) + "::" + std::string(v.method()));
            if (f != idx_.by_traitdecl.end()) {
                if (bound_idx)
                    if (auto r = v.receiver()) {
                        TypeRef rt = r.type(pool_);
                        while (rt && (rt.kind() == LogosType::Kind::Ref || rt.kind() == LogosType::Kind::MutRef ||
                                      rt.kind() == LogosType::Kind::Ptr))
                            rt = rt.pointee();
                        if (rt && rt.kind() == LogosType::Kind::TypeVar)
                            if (auto it = body_.tv_bounds.find(std::string(rt.type_var_name()));
                                it != body_.tv_bounds.end())
                                for (size_t bi = 0; bi < it->second.size(); ++bi)
                                    if (it->second[bi].first == id) { *bound_idx = int(bi); break; }
                    }
                return f->second;
            }
        }
        // Nothing else names the trait: the bound search by spelling, the
        // blanket scan, the `where`-subject spelling and the `$traitdef$`
        // body-name parse are gone — sema records the identity on every
        // bound-dispatched call (census: 0 calls reached them, pass, imported
        // and fail corpus).
        return {};
    }
    lir_view::FunctionView resolve_method_exact(lir_view::EMethodCallView v) const {
        if (auto it = idx_.by_name.find(std::string(v.resolved_symbol())); it != idx_.by_name.end()) {
            return it->second;
        }
        return {};
    }
    // A receiver of a trait-object type (`&dyn Tr`, `Box<dyn Tr>`, `&tagged<TS> Tr`): the
    // trait's own method signature, by the trait's package and name. A type
    // without the package names its trait by spelling only: the declarations
    // are FILTERED by it, and more than one is an error.
    lir_view::FunctionView resolve_dyn_decl_(lir_view::EMethodCallView v) const {
        auto r = v.receiver();
        if (!r) return {};
        TypeRef rt = r.type(pool_);
        while (rt && (rt.kind() == LogosType::Kind::Ref || rt.kind() == LogosType::Kind::MutRef ||
                      rt.kind() == LogosType::Kind::Ptr))
            rt = rt.pointee();
        if (rt && rt.kind() == LogosType::Kind::Struct && v.vtable_index() >= 0) rt = dyn_object_in(rt);   // ADR 0057 D4
        if (!rt || (rt.kind() != LogosType::Kind::UnsizedDyn && rt.kind() != LogosType::Kind::TaggedPtr))
            return {};
        std::string_view pkg = rt.pkg_name();
        if (!pkg.empty()) {
            auto f = idx_.by_traitdecl.find(std::string(pkg) + "::" + std::string(rt.trait_name()) + "::" +
                                            std::string(v.method()));
            return f == idx_.by_traitdecl.end() ? lir_view::FunctionView{} : f->second;
        }
        return traitdecl_by_spelling_(v, rt.trait_name());
    }
    // The trait method `<trait>::<method>` for a trait named by SPELLING only:
    // exact when the spelling is qualified, else FILTERED by the bare name —
    // and more than one declaration answering is an error.
    lir_view::FunctionView traitdecl_by_spelling_(lir_view::EMethodCallView v, std::string_view trait) const {
        std::string key = std::string(trait) + "::" + std::string(v.method());
        if (auto f = idx_.by_traitdecl.find(key); f != idx_.by_traitdecl.end()) return f->second;
        auto it = idx_.by_traitdecl_tail.find(key);
        if (it == idx_.by_traitdecl_tail.end()) return {};
        if (it->second.size() > 1)
            resolve_ice(v, std::format("{} trait declarations answer `{}`", it->second.size(), key));
        return it->second.front();
    }
    [[noreturn]] void resolve_ice(lir_view::EMethodCallView v, const std::string& why) const {
        fprintf(stderr,
                "internal compiler error: borrow check: the callee of method call `.%s(..)` "
                "(symbol `%s`, trait `%s`) in `%s` is not resolved: %s. Refusing to guess a signature.\n",
                std::string(v.method()).c_str(), std::string(v.resolved_symbol()).c_str(),
                std::string(v.trait_identity()).c_str(), body_.name.c_str(), why.c_str());
        std::abort();
    }
    // The callee of a method call, resolved exactly: its symbol, a type
    // parameter's bound, a trait object's trait, or the instance for the
    // receiver's concrete type. A call none of these answers is an internal
    // error; a same-named function is never taken for it.
    lir_view::FunctionView resolve_method(lir_view::EMethodCallView v) const {
        if (auto it = idx_.by_name.find(std::string(v.resolved_symbol())); it != idx_.by_name.end()) {
            return it->second;
        }
        if (auto f = resolve_trait_decl_(v)) return f;
        if (auto f = resolve_dyn_decl_(v)) return f;
        // Deref::deref / DerefMut::deref_mut: a lang item whose signature the
        // callers spell (see is_deref_method).
        if (is_deref_method(v)) return {};
        resolve_ice(v, "no symbol, bound, trait object or receiver instance names it");
    }
    // The receiver form spelled in a mono template key: the first parameter
    // after `__g__` / `__f__` is `ref_…`, `refmut_…`, `pmut_…` / `pconst_…`,
    // or a by-value type. -1 when the key carries no signature.
    static int self_kind_from_key(std::string_view key) {
        size_t at = key.rfind("__g__");
        size_t af = key.rfind("__f__");
        size_t pos = at == std::string_view::npos ? af
                   : af == std::string_view::npos ? at : std::max(at, af);
        if (pos == std::string_view::npos) return -1;
        std::string_view sig = key.substr(pos + 5);
        if (sig.starts_with("refmut_")) return 2;
        if (sig.starts_with("ref_"))    return 1;
        if (sig.starts_with("pmut_") || sig.starts_with("pconst_")) return 3;
        return 0;
    }
    int self_kind(lir_view::EMethodCallView v) const {
        lir_view::FunctionView f = resolve_method(v);
        if (!f && !v.resolved_symbol().empty() && !is_deref_method(v)) {
            int k = self_kind_from_key(v.resolved_symbol());
            if (k >= 0) return k;
        }
        // Sema's overloaded-deref step (`*box`, method autoderef) is a call of
        // Deref::deref(&self) / DerefMut::deref_mut(&mut self) that mono may
        // leave unresolved: the receiver is borrowed, never moved.
        if (!f && is_deref_method(v)) return v.method().ends_with("_mut") ? 2 : 1;
        if (!f) return 0;
        auto ps = f.params();
        if (ps.empty()) return 0;
        TypeRef p0 = ps[0].type(pool_);
        if (!p0) return 0;
        if (p0.kind() == LogosType::Kind::MutRef) return 2;
        if (p0.kind() == LogosType::Kind::Ref) return 1;
        if (p0.kind() == LogosType::Kind::Ptr) return 3;   // `self: *mut Self`
        return 0;
    }
    // A non-pointer place handed to a raw-pointer parameter: codegen takes its
    // address. That is neither a move nor a tracked loan.
    bool raw_addr_place(lir_view::ExprRef a, bir::Term& t) {
        if (!a || is_pointer_kind(a.type(pool_))) return false;
        auto p = place_of(a);
        if (!p) return false;
        bir::LocalId tmp = temp({});
        bir::Rvalue rv(bir::Rvalue::K::RawAddr);
        rv.place = *p;
        assign({tmp, {}}, std::move(rv));
        t.args.push_back(read_place({tmp, {}}, {}));
        return true;
    }
    bool raw_addr_arg(lir_view::ExprRef a, TypeRef param, bir::Term& t) {
        if (!a || !param || param.kind() != LogosType::Kind::Ptr) return false;
        if (is_pointer_kind(a.type(pool_))) return false;
        auto p = place_of(a);
        if (!p) return false;
        bir::LocalId tmp = temp(param);
        bir::Rvalue rv(bir::Rvalue::K::RawAddr);
        rv.place = *p;
        assign({tmp, {}}, std::move(rv));
        t.args.push_back(read_place({tmp, {}}, param));
        return true;
    }

    // ── statements ──
    void lower_block_stmts(lir_view::BlockRef b) {
        b.each_stmt([&](lir_view::StmtRef s) { lower_stmt(s); });
    }
    void lower_scoped_block(lir_view::BlockRef b) {
        push_scope();
        if (b) lower_block_stmts(b);
        pop_scope();
    }

    struct Loop {
        std::string   label;
        bir::BlockId  cont, brk;
        size_t        depth;      // scopes_ size at the loop statement
        bir::LocalId  break_slot = bir::kNoLocal;
    };
    std::vector<Loop> loops_;
    const Loop* find_loop(std::string_view label) const {
        for (size_t i = loops_.size(); i-- > 0;)
            if (label.empty() || loops_[i].label == label) return &loops_[i];
        return nullptr;
    }

    // `place = value`: the value is evaluated FIRST, then the place (its
    // derefs and index operands), then the store. `make_dest` builds the place
    // after the value exists.
    template <class MakeDest>
    void store(lir_view::ExprRef value, bool drop_old, MakeDest make_dest) {
        // Into its own temporary, as MIR does: a value that is a PLACE
        // (`s[0] = s[1]`) must be READ before the destination's `&mut s[0]`
        // exists, not merely named before it.
        bir::Operand v = call_operand(value);
        bir::Place dest = make_dest();
        if (drop_old) {
            bir::Stmt d(bir::Stmt::K::Drop);
            d.dest = dest;
            d.replace = true;
            emit(std::move(d));
        }
        bir::Rvalue rv(bir::Rvalue::K::Use);
        rv.ops.push_back(std::move(v));
        assign(std::move(dest), std::move(rv));
    }
    void write_place(bir::Place dest, lir_view::ExprRef value, bool drop_old) {
        if (drop_old) {
            // THE OLD VALUE DIES AFTER THE NEW ONE IS BUILT, NOT BEFORE — the
            // order `store()` above already keeps, and for its reason: the
            // right-hand side may READ the destination. `a = format!("{}{}", a,
            // a);` dropped `a` and then evaluated a format block that borrows
            // it, so the checker reported `a` used while moved or
            // uninitialised. Rust evaluates the rvalue first and the assignment
            // drops what was there afterwards; the imported fixture
            // `self/string-self-append` is exactly that loop and rustc accepts
            // it (MEASURED). The temporary is BIR-only — this lowering feeds
            // the checker, not codegen — so it costs facts, not a copy.
            bir::LocalId t = temp(value ? value.type(pool_) : TypeRef{});
            lower_into(bir::Place{t, {}}, value);
            bir::Stmt d(bir::Stmt::K::Drop);
            d.dest = dest;
            d.replace = true;
            emit(std::move(d));
            bir::Rvalue rv(bir::Rvalue::K::Use);
            bir::Operand o;
            o.k = bir::Operand::K::Move;
            o.place = bir::Place{t, {}};
            rv.ops.push_back(std::move(o));
            assign(std::move(dest), std::move(rv));
            return;
        }
        lower_into(std::move(dest), value);
    }
    bir::Place named_place(std::string_view name) {
        bir::LocalId l = find_local(name, ~0u);
        if (l == bir::kNoLocal) { unsupported("write to unknown name"); l = temp({}); }
        return {l, {}};
    }
    // `recv.field` for a statement that names its receiver, auto-derefing
    // through a pointer-typed receiver.
    bir::Place field_of(bir::Place p, TypeRef& t, std::string_view field) {
        if (is_pointer_kind(t)) {
            bir::Proj d(bir::Proj::K::Deref); d.ty = t.pointee();
            p = p.with(std::move(d)); t = t.pointee();
        }
        bir::Proj f(bir::Proj::K::Field, std::string(field));
        t = field_type(t, field);
        f.ty = t;
        return p.with(std::move(f));
    }

    // ── temporaries die with their statement (Rust reference, "temporary
    // scopes") ──
    // A temporary lives to the end of the enclosing STATEMENT, except the
    // operand of a `&` in an extending position of a `let` initializer, which
    // lives to the end of the block: `let x = &mk();` is fine, `let r =
    // keep(&mk().v);` and `x = &id(3);` leave `r` / `x` dangling (E0716).
    // Statements with their own blocks keep the scopes they already open.
    void lower_stmt(lir_view::StmtRef s) {
        if (!s) return;
        bool simple = false;
        switch (s.kind()) {
            case SCode::Let: case SCode::Assign: case SCode::ExprStmt:
            case SCode::FieldWrite: case SCode::DerefFieldWrite: case SCode::DerefWrite:
                simple = true; break;
            default: break;
        }
        if (!simple) { lower_stmt_(s); return; }
        push_scope();
        bool saved_scoped = stmt_scoped_, saved_ext = extending_;
        size_t saved_outer = outer_scope_;
        stmt_scoped_ = true;
        extending_   = s.kind() == SCode::Let;
        outer_scope_ = scopes_.size() - 1;
        lower_stmt_(s);
        stmt_scoped_ = saved_scoped;
        extending_   = saved_ext;
        outer_scope_ = saved_outer;
        pop_scope();
    }
    bool match_arm_ext_ = false;   // the next lower_match's arms extend (see IfExpr)
    // The scope the innermost simple statement opened: an extended temporary
    // lives in the scope ENCLOSING it, however many arm / block scopes the
    // initializer has opened since.
    size_t outer_scope_ = 0;
    bool stmt_scoped_ = false;   // the innermost scope is a statement's
    bool extending_   = false;   // lowering a `let` initializer in an extending position
    // A local that outlives the statement being lowered: the `let`'s own
    // binding, and an extended temporary.
    void declare_outer(bir::LocalId l) {
        if (stmt_scoped_ && outer_scope_ >= 1 && outer_scope_ < scopes_.size())
            scopes_[outer_scope_ - 1].locals.push_back(l);
        else declare(l);
    }
    void lower_stmt_(lir_view::StmtRef s) {
        if (uint32_t ln = lir_view::stmt_line(s)) line_ = ln;
        switch (s.kind()) {
            case SCode::Let: {
                lir_view::SLetView v{s};
                // Evaluate the initializer BEFORE the binding exists, so a
                // shadowing `let x = f(x)` reads the outer x.
                TypeRef t = v.type(pool_);
                if (!t && v.value()) t = v.value().type(pool_);
                // `let P = place;` — sema materialises the scrutinee into a
                // temp and reads the bindings off it, but in Rust (and in MIR)
                // the pattern binds straight off the PLACE and the scrutinee is
                // not moved: `let Fd { n } = *self;` is legal because only a
                // Copy field leaves. The temp is that place under another name.
                // Sema says which `let` it is (DESTRUCTURE_TMP); the name is
                // not consulted.
                // Sema's conditional-drop glue (`if __df_N { let __cmfd = h.p;
                // drop(__cmfd); }`, stamped COMPILER_GLUE): drop ELABORATION,
                // which in rustc runs AFTER borrowck and is not part of the
                // program being checked. Read as a user move it is a second
                // move of a maybe-moved path.
                if (v.compiler_glue()) return;
                if (v.destructure_tmp() && v.value())
                    if (auto sp = place_of(v.value())) {
                        aliases_[std::string(v.name())] = *sp;
                        return;
                    }
                bir::LocalId l = new_local(std::string(v.name()), bir::LocalKind::User, t,
                                           v.is_mut() || v.name().starts_with("__") || v.compiler_glue(),
                                           v.var_slot(), line_);
                body_.locals[l].annot_lifetime = v.annot_lifetime();
                body_.locals[l].exit_value = v.exit_value();
                if (v.value()) lower_into({l, {}}, v.value());
                declare_outer(l);
                return;
            }
            case SCode::Assign: {
                lir_view::SAssignView v{s};
                write_place(named_place(v.name()), v.value(), v.drop_old());
                return;
            }
            case SCode::Return: {
                lir_view::SReturnView v{s};
                if (v.value()) lower_into({0, {}}, v.value());
                exit_scopes(0, 0);
                terminate(bir::Term(bir::Term::K::Return));
                return;
            }
            case SCode::ExprStmt: {
                lir_view::ExprRef e = lir_view::SExprStmtView{s}.expr();
                if (!e) return;
                if (auto p = place_of(e)) {
                    bir::Stmt r(bir::Stmt::K::Read);
                    r.rv.ops.push_back(as_read(read_place(*p, e.type(pool_))));
                    emit(std::move(r));
                    return;
                }
                bir::LocalId t = temp(e.type(pool_));
                lower_into({t, {}}, e);
                return;
            }
            case SCode::FieldWrite: {
                lir_view::SFieldWriteView v{s};
                bir::Place p = named_place(v.receiver());
                TypeRef t = local_type(p.local);
                write_place(field_of(std::move(p), t, v.field()), v.value(), false);
                return;
            }
            case SCode::TupleWrite: {
                lir_view::STupleWriteView v{s};
                bir::Place p = named_place(v.receiver());
                TypeRef t = local_type(p.local);
                write_place(field_of(std::move(p), t, std::to_string(v.index())), v.value(), false);
                return;
            }
            case SCode::ChainFieldWrite: {
                lir_view::SChainFieldWriteView v{s};
                bir::Place p = named_place(v.receiver());
                TypeRef t = local_type(p.local);
                p = field_of(std::move(p), t, v.mid_field());
                v.each_extra([&](std::string_view f) { p = field_of(std::move(p), t, f); });
                write_place(field_of(std::move(p), t, v.field()), v.value(), false);
                return;
            }
            case SCode::DerefFieldWrite: {
                lir_view::SDerefFieldWriteView v{s};
                bir::Place p = named_place(v.receiver()).with(bir::Proj(bir::Proj::K::Deref));
                write_place(p.with(bir::Proj(bir::Proj::K::Field, std::string(v.field()))), v.value(), false);
                return;
            }
            case SCode::IndexWrite: {
                lir_view::SIndexWriteView v{s};
                store(v.value(), false, [&] {
                    bir::Place p = named_place(v.arr());
                    TypeRef t = local_type(p.local);
                    if (is_pointer_kind(t))
                        p = p.with(bir::Proj(bir::Proj::K::Deref));
                    bir::Proj ix(bir::Proj::K::Index);
                    ix.index = operand_local(v.index());
                    return p.with(std::move(ix));
                });
                return;
            }
            case SCode::FieldIndexWrite: {
                lir_view::SFieldIndexWriteView v{s};
                store(v.value(), false, [&] {
                    bir::Place p = named_place(v.receiver());
                    TypeRef t = local_type(p.local);
                    p = field_of(std::move(p), t, v.field());
                    if (is_pointer_kind(t))
                        p = p.with(bir::Proj(bir::Proj::K::Deref));
                    bir::Proj ix(bir::Proj::K::Index);
                    ix.index = operand_local(v.index());
                    return p.with(std::move(ix));
                });
                return;
            }
            case SCode::DerefWrite: {
                lir_view::SDerefWriteView v{s};
                store(v.value(), v.drop_old(), [&] {
                    // `place = v` for a field / index place is SPELLED by sema
                    // as `*(&mut place) = v`, with the borrow stamped Desugar.
                    // It is an assignment to the place: no loan, and the place
                    // may be (re)initialised after a move (`h.a = Pay{..}` in
                    // a loop that moved `h.a`). A `&mut` the program wrote
                    // keeps its borrow.
                    if (auto pe = v.ptr(); pe && pe.kind() == ECode::AddrOfTemp) {
                        lir_view::EAddrOfTempView a{pe};
                        if (a.is_mut() && a.origin() == lir_schema::expr::BorrowOrigin::Desugar)
                            if (auto direct = place_of(a.inner())) return *direct;
                    }
                    return place_or_temp(v.ptr()).with(bir::Proj(bir::Proj::K::Deref));
                });
                return;
            }
            case SCode::Drop: {
                lir_view::SDropView v{s};
                bir::LocalId l = find_local(v.var_name(), v.var_slot());
                if (l == bir::kNoLocal) return;
                // A local whose destructor can read a borrow is dropped where
                // Rust drops it, at its scope's exit in reverse declaration
                // order (exit_scopes); sema's placement is its own glue order.
                if (deferred_drop(l)) return;
                if (body_.locals[l].kind != bir::LocalKind::Temp) catch_up_deferred_drops(l);
                bir::Stmt d(bir::Stmt::K::Drop);
                d.dest = {l, {}};
                emit(std::move(d));
                return;
            }
            case SCode::Block: {
                lir_view::SBlockView v{s};
                if (v.transparent()) { if (auto b = v.body()) lower_block_stmts(b); }
                else lower_scoped_block(v.body());
                return;
            }
            case SCode::If: {
                lir_view::SIfView v{s};
                bir::Operand c = operand(v.cond());
                bir::BlockId bt = new_block(), bf = new_block(), join = new_block();
                branch(std::move(c), {bt, bf});
                cur_ = bt; lower_scoped_block(v.then_block()); goto_(join);
                cur_ = bf; lower_scoped_block(v.else_block()); goto_(join);
                cur_ = join;
                return;
            }
            case SCode::Loop: {
                lir_view::SLoopView v{s};
                bir::BlockId body = new_block(), exit = new_block();
                bir::LocalId slot = v.break_slot().empty() ? bir::kNoLocal
                                                           : find_local(v.break_slot(), ~0u);
                // THE BREAK SLOT IS A LOCAL OF ITS OWN (mlir-gen allocates it at
                // the loop). Nothing declared it here, so `break &mut vs` went
                // into a throwaway temp and `let s = loop { .. }` read a
                // const: the loan never reached `s` (#465).
                if (slot == bir::kNoLocal && !v.break_slot().empty() && v.result_type(pool_)) {
                    slot = new_local(std::string(v.break_slot()), bir::LocalKind::Temp,
                                     v.result_type(pool_), true, ~0u, line_);
                    declare(slot);
                }
                goto_(body);
                loops_.push_back({std::string(v.label()), body, exit, scopes_.size(), slot});
                cur_ = body; lower_scoped_block(v.body()); goto_(body);
                loops_.pop_back();
                cur_ = exit;
                return;
            }
            case SCode::Break: {
                lir_view::SBreakView v{s};
                const Loop* lp = find_loop(v.label());
                if (!lp) { unsupported("break outside a loop"); return; }
                Loop l = *lp;
                if (v.value()) {
                    if (l.break_slot != bir::kNoLocal) lower_into({l.break_slot, {}}, v.value());
                    else { bir::LocalId t = temp(v.value().type(pool_)); lower_into({t, {}}, v.value()); }
                }
                exit_scopes(l.depth, 0);
                goto_(l.brk);
                return;
            }
            case SCode::Continue: {
                lir_view::SContinueView v{s};
                const Loop* lp = find_loop(v.label());
                if (!lp) { unsupported("continue outside a loop"); return; }
                Loop l = *lp;
                exit_scopes(l.depth, 0);
                goto_(l.cont);
                return;
            }
            case SCode::LetElse: {
                lir_view::SLetElseView v{s};
                bir::Place sp = place_or_temp(v.scrut());
                TypeRef stype = v.scrut().type(pool_);
                bir::BlockId ok = new_block(), no = new_block();
                pattern_test(sp, stype, v.pat());
                branch(read_place(sp, {}), {ok, no});
                cur_ = no;
                lower_scoped_block(v.else_block());
                if (!body_.blocks[cur_].terminated) terminate(bir::Term(bir::Term::K::Unreachable));
                cur_ = ok;
                // The bindings live in the enclosing scope.
                bind_pattern(sp, stype, v.pat(), 0);
                return;
            }
            default:
                unsupported("stmt:" + std::to_string(int(s.kind())));
                return;
        }
    }

    // ── patterns ──
    // The test itself reads the scrutinee (a discriminant read); bindings then
    // copy, move or borrow from projections of the scrutinee place.
    void pattern_test(const bir::Place& p, TypeRef, lir_view::PatRef) {
        bir::Stmt r(bir::Stmt::K::Read);
        bir::Operand o;
        o.k = bir::Operand::K::Copy;
        o.place = p;
        r.rv.ops.push_back(std::move(o));
        emit(std::move(r));
    }
    // Does the pattern hold an or-pattern of two or more alternatives anywhere?
    bool pattern_has_or_(lir_view::PatRef p) const {
        if (!p) return false;
        switch (p.kind()) {
            case PCode::Or: { size_t n = 0; lir_view::PatOrView{p}.each_alt([&](lir_view::PatRef) { ++n; }); return n > 1; }
            case PCode::Tuple: { bool r = false; lir_view::PatTupleView{p}.each_sub([&](lir_view::PatRef s) { r = r || pattern_has_or_(s); }); return r; }
            case PCode::VariantData: { for (auto s : lir_view::PatVariantDataView{p}.subs()) if (pattern_has_or_(s)) return true; return false; }
            case PCode::Struct: { bool r = false; lir_view::PatStructView{p}.each_field([&](lir_view::PatFieldBindingView f) { r = r || pattern_has_or_(f.sub()); }); return r; }
            case PCode::Slice: { bool r = false; lir_view::PatSliceView sv{p}; sv.each_prefix([&](lir_view::PatRef s) { r = r || pattern_has_or_(s); }); sv.each_suffix([&](lir_view::PatRef s) { r = r || pattern_has_or_(s); }); return r; }
            case PCode::At: return pattern_has_or_(lir_view::PatAtView{p}.sub());
            case PCode::RefPat: return pattern_has_or_(lir_view::PatRefPatView{p}.inner());
            default: return false;
        }
    }
    // ADR 0030 S3.3b: while an or-pattern's alternatives bind, each name is ONE
    // local (MIR's bindings of an or-pattern): the first alternative makes it,
    // the others assign it on their own path.
    std::vector<std::unordered_map<std::string, bir::LocalId>> or_locals_;
    void bind_to(bir::Place src, TypeRef bind_type, std::string_view name, uint32_t slot,
                 bool is_mut, int ref_mode) {
        if (name.empty() || name == "_") return;
        bir::LocalId l{};
        bool reuse = false;
        if (!or_locals_.empty())
            if (auto it = or_locals_.back().find(std::string(name)); it != or_locals_.back().end()) {
                l = it->second; reuse = true;
            }
        if (!reuse) {
            l = new_local(std::string(name), bir::LocalKind::User, bind_type, is_mut, slot, line_);
            if (!or_locals_.empty()) or_locals_.back().emplace(std::string(name), l);
        }
        if (ref_mode == 1 || ref_mode == 2)
            // In a guard every binding is a SHARED reference, a `ref mut` one
            // included (rustc: the guard sees `&&mut`): the unique borrow is
            // taken when the arm is entered.
            assign({l, {}}, ref_of(std::move(src), ref_mode == 2 && !in_guard_, false));
        else {
            bir::Rvalue rv(bir::Rvalue::K::Use);
            bir::Operand o = read_place(std::move(src), bind_type);
            rv.ops.push_back(in_guard_ ? as_read(std::move(o)) : std::move(o));
            assign({l, {}}, std::move(rv));
        }
        if (!reuse) declare(l);
    }
    // `default_ref`: 0 by value, 1 / 2 when matching through a `&` / `&mut`
    // scrutinee without an explicit `&` pattern (default binding modes).
    void bind_pattern(bir::Place p, TypeRef t, lir_view::PatRef pat, int default_ref) {
        if (!pat) return;
        TypeRef peeled_ref{};
        if (is_pointer_kind(t) && t.kind() != LogosType::Kind::Ptr &&
            pat.kind() != PCode::RefPat && pat.kind() != PCode::Wild &&
            pat.kind() != PCode::RefBind && pat.kind() != PCode::At) {
            default_ref = t.kind() == LogosType::Kind::MutRef ? 2 : 1;
            p = p.with(bir::Proj(bir::Proj::K::Deref));
            peeled_ref = t;
            t = t.pointee();
        }
        switch (pat.kind()) {
            case PCode::Wild: {
                lir_view::PatWildView v{pat};
                bind_to(p, t, v.name(), v.bind_slot(), v.is_mut(), default_ref);
                return;
            }
            case PCode::RefBind: {
                lir_view::PatRefBindView v{pat};
                bind_to(p, v.bind_type(pool_), v.name(), v.bind_slot(), v.is_mut(),
                        v.bind_type(pool_) && v.bind_type(pool_).kind() == LogosType::Kind::MutRef ? 2 : 1);
                return;
            }
            case PCode::RefPat: {
                lir_view::PatRefPatView v{pat};
                bind_pattern(p.with(bir::Proj(bir::Proj::K::Deref)), t ? t.pointee() : TypeRef{}, v.inner(), 0);
                return;
            }
            case PCode::At: {
                lir_view::PatAtView v{pat};
                bind_pattern(p, t, v.sub(), default_ref);
                // `ref n @ sub` borrows the place, as a RefBind does (TYPE is `&T`).
                bind_to(p, v.type(pool_), v.name(), v.bind_slot(), v.is_mut(),
                        v.ref_mode() ? int(v.ref_mode()) : default_ref);
                return;
            }
            case PCode::VariantData: {
                lir_view::PatVariantDataView v{pat};
                auto modes = v.bind_ref_modes();
                auto muts  = v.bind_byval_muts();
                auto slots = v.bind_slots();
                std::vector<TypeRef> types;
                v.each_binding_type(pool_, [&](TypeRef bt) { types.push_back(bt); });
                uint32_t i = 0;
                std::string variant(v.variant());
                const auto subs = v.subs();   // ADR 0030 S3: payload sub-patterns
                v.each_binding([&](std::string_view name) {
                    if (i < subs.size() && subs[i]) {
                        // A position with a sub-pattern: the sub binds from the
                        // payload field's place (its real type is in `types`).
                        bind_pattern(p.with(bir::Proj(bir::Proj::K::Field, variant + "#" + std::to_string(i))),
                                     i < types.size() ? types[i] : TypeRef{}, subs[i], default_ref);
                        ++i;
                        return;
                    }
                    int mode = i < modes.size() ? int(modes[i]) : 0;
                    // 3 / 4 are sema's DEFAULT-MODE shared / mut bindings (RFC
                    // 2005); the place already sits under the scrutinee's
                    // deref here, so they borrow it like a written `ref`.
                    if (mode == 3) mode = 1;
                    else if (mode == 4) mode = 2;
                    if (mode == 0) mode = default_ref;
                    bind_to(p.with(bir::Proj(bir::Proj::K::Field, variant + "#" + std::to_string(i))),
                            i < types.size() ? types[i] : TypeRef{}, name,
                            i < slots.size() ? slots[i] : ~0u,
                            i < muts.size() && muts[i], mode);
                    ++i;
                });
                return;
            }
            case PCode::Tuple: {
                lir_view::PatTupleView v{pat};
                std::vector<std::string_view> names;
                v.each_binding([&](std::string_view n) { names.push_back(n); });
                std::vector<TypeRef> types;
                v.each_binding_type(pool_, [&](TypeRef bt) { types.push_back(bt); });
                auto slots = v.bind_slots();
                std::vector<lir_view::PatRef> subs;
                v.each_sub([&](lir_view::PatRef sp) { subs.push_back(sp); });
                size_t n = std::max(names.size(), subs.size());
                auto elems = t && t.kind() == LogosType::Kind::Tuple ? t.tuple_elems()
                                                                     : std::vector<TypeRef>{};
                for (size_t i = 0; i < n; ++i) {
                    bir::Place ep = p.with(bir::Proj(bir::Proj::K::Field, std::to_string(i)));
                    TypeRef et = i < elems.size() ? elems[i] : (i < types.size() ? types[i] : TypeRef{});
                    if (i < subs.size() && subs[i]) bind_pattern(ep, et, subs[i], default_ref);
                    else if (i < names.size())
                        bind_to(ep, i < types.size() ? types[i] : et, names[i],
                                i < slots.size() ? slots[i] : ~0u, false, default_ref);
                }
                return;
            }
            case PCode::Struct: {
                lir_view::PatStructView v{pat};
                v.each_field([&](lir_view::PatFieldBindingView f) {
                    TypeRef ft = field_type(t, f.field_name());
                    bir::Place fp = p.with(bir::Proj(bir::Proj::K::Field, std::string(f.field_name())));
                    if (auto sub = f.sub()) bind_pattern(fp, ft, sub, default_ref);
                    else bind_to(fp, ft, f.field_name(), f.bind_slot(), f.is_mut(), default_ref);
                });
                return;
            }
            case PCode::Or: {
                // Each alternative binds on its own path into the SAME locals;
                // the paths join. Which alternative matched is the tester's
                // (as the arms are, the branch is not decided here).
                bool binds = false;
                std::vector<lir_view::PatRef> alts;
                lir_view::PatOrView{pat}.each_alt([&](lir_view::PatRef a) {
                    alts.push_back(a);
                    if (pattern_binds(a)) binds = true;
                });
                if (!binds) return;
                std::vector<bir::BlockId> blocks;
                for (size_t k = 0; k < alts.size(); ++k) blocks.push_back(new_block());
                bir::BlockId join = new_block();
                branch(bir::Operand{}, blocks);
                or_locals_.emplace_back();
                for (size_t k = 0; k < alts.size(); ++k) {
                    cur_ = blocks[k];
                    bind_pattern(p, t, alts[k], default_ref);
                    if (!body_.blocks[cur_].terminated) goto_(join);
                }
                or_locals_.pop_back();
                cur_ = join;
                return;
            }
            case PCode::Slice: {
                // A FIXED-LENGTH slice pattern binds each element at a constant
                // index, which is MIR's ConstantIndex and the projection BIR
                // already has. `let [a, b] = xs;` never reaches here — sema
                // desugars it to `xs[0]`, `xs[1]` — so what does is a match arm.
                // ⚠ A REST OR A SUFFIX IS REFUSED, NOT APPROXIMATED. `[a, rest
                // @ ..]` needs MIR's Subslice and `[.., b]` needs an index FROM
                // THE END; `bir::Proj` has neither, so the place cannot be
                // spelled and a coarse stand-in (the whole container) is exactly
                // the over-approximation the old checker's own comment calls
                // "coarse". Refused with its own reason so the census counts it.
                lir_view::PatSliceView sv{pat};
                // A borrowed `&[T]` / `&mut [T]` scrutinee was dereferenced at the head (a
                // reference, ADR 0055 D1): `t` is the `[T]`, its elements `(*v)[i]`.
                TypeRef et = t ? ((t.kind() == LogosType::Kind::Array || is_len_pointee(t))
                                      ? t.elem() : TypeRef{}) : TypeRef{};
                const int64_t min_len = int64_t(sv.prefix_count() + sv.suffix_count());
                int64_t i = 0;
                sv.each_prefix([&](lir_view::PatRef sub) {
                    bir::Proj ix(bir::Proj::K::Index);
                    ix.pattern = true;
                    ix.const_index = i++;
                    ix.min_length = min_len;
                    ix.ty = et;
                    if (sub) bind_pattern(p.with(std::move(ix)), et, sub, default_ref);
                });
                // The REST binds a RANGE — MIR's Subslice — and the SUFFIX
                // elements sit at offsets counted FROM THE END, because the
                // length is not known here for a slice. Neither has a single
                // element's move path, and `overlap` cannot separate them from
                // anything, so both are conservative by construction.
                // ⚠ AN ARRAY'S LENGTH IS KNOWN, SO THE OFFSET FROM THE END IS
                // RESOLVED HERE AND THE PRECISE MACHINERY KEEPS WORKING.
                // Leaving it `from_end` would truncate its move path to the
                // CONTAINER (path_of cannot name it), and a WIDER move path is
                // the REFUSING direction: `match arr { [a, .., b] => .. }` was
                // refused as "use of moved or uninitialised 'arr.[0]'" because
                // binding `b` moved the whole array. "Conservative" has a
                // direction, and for moves it is not the wide one.
                const uint64_t sfx = sv.suffix_count();
                const int64_t  alen = (t && t.kind() == LogosType::Kind::Array)
                                          ? int64_t(t.arr_size()) : -1;
                sv.each_rest([&](lir_view::PatRef sub) {
                    if (!sub) return;
                    // BY VALUE OVER A KNOWN LENGTH: the rest moves exactly the
                    // elements it covers, so it is bound to an AGGREGATE of
                    // those places and each one moves by its own path. A single
                    // Subslice path would be a sibling of `a[2]`, not its
                    // parent — the initialisation dataflow builds its tree from
                    // the parent FIELD, not from the `child_path` relation — so
                    // moving the rest would not mark the elements moved. That
                    // was MEASURED: four missed moves.
                    const int64_t lo = i, hi = alen >= 0 ? alen - int64_t(sfx) : -1;
                    if (default_ref == 0 && hi >= lo && sub.kind() == PCode::Wild) {
                        auto wv = lir_view::PatWildView{sub};
                        if (!wv.name().empty() && wv.name() != "_") {
                            bir::LocalId l = new_local(std::string(wv.name()), bir::LocalKind::User,
                                                       t, wv.is_mut(), wv.bind_slot(), line_);
                            bir::Rvalue rv(bir::Rvalue::K::Aggregate);
                            rv.what = "subslice";
                            for (int64_t k = lo; k < hi; ++k) {
                                bir::Proj ix(bir::Proj::K::Index);
                                ix.pattern = true;
                                ix.const_index = k; ix.ty = et;
                                rv.ops.push_back(read_place(p.with(std::move(ix)), et));
                            }
                            assign({l, {}}, std::move(rv));
                            declare(l);
                            return;
                        }
                    }
                    bir::Proj ss(bir::Proj::K::Subslice);
                    ss.const_index = i;
                    ss.ty          = t;
                    if (alen >= 0) { ss.sub_to = alen - int64_t(sfx); }
                    else           { ss.sub_to = int64_t(sfx); ss.from_end = true; }
                    // A rest bound through the scrutinee's reference is a REFERENCE to the sub-slice
                    // (`&[T]`, ADR 0055 D1; mono spells sema's `ref` binder over the unsized place as a
                    // plain one): typed `[T]` it carried no region and the loan it holds was lost.
                    if (default_ref != 0 && sub.kind() == PCode::Wild && peeled_ref) {
                        lir_view::PatWildView wv{sub};
                        bind_to(p.with(std::move(ss)), peeled_ref, wv.name(), wv.bind_slot(), wv.is_mut(), default_ref);
                        return;
                    }
                    bind_pattern(p.with(std::move(ss)), t, sub, default_ref);
                });
                int64_t j = int64_t(sfx);
                sv.each_suffix([&](lir_view::PatRef sub) {
                    bir::Proj ix(bir::Proj::K::Index);
                    ix.pattern = true;
                    ix.min_length = min_len;
                    if (alen >= 0) ix.const_index = alen - j;
                    else         { ix.const_index = j; ix.from_end = true; }
                    --j;
                    ix.ty = et;
                    if (sub) bind_pattern(p.with(std::move(ix)), et, sub, default_ref);
                });
                return;
            }
            default:
                return;   // Variant, Int, Bool, Range: no bindings
        }
    }
    // The places a pattern TESTS (a discriminant or a value compared), as
    // opposed to the ones it only binds or ignores.
    void tested_places(bir::Place p, TypeRef t, lir_view::PatRef pat, std::vector<bir::Place>& out,
                       int depth = 0) {
        if (!pat || depth > 8) return;
        if (is_pointer_kind(t) && t.kind() != LogosType::Kind::Ptr && pat.kind() != PCode::RefPat &&
            pat.kind() != PCode::Wild && pat.kind() != PCode::RefBind && pat.kind() != PCode::At) {
            p = p.with(bir::Proj(bir::Proj::K::Deref));
            t = t.pointee();
        }
        switch (pat.kind()) {
            case PCode::Wild: case PCode::RefBind: return;
            case PCode::RefPat:
                tested_places(p.with(bir::Proj(bir::Proj::K::Deref)), t ? t.pointee() : TypeRef{},
                              lir_view::PatRefPatView{pat}.inner(), out, depth + 1);
                return;
            case PCode::At:
                tested_places(p, t, lir_view::PatAtView{pat}.sub(), out, depth + 1);
                return;
            case PCode::Tuple: {
                lir_view::PatTupleView v{pat};
                auto elems = t && t.kind() == LogosType::Kind::Tuple ? t.tuple_elems() : std::vector<TypeRef>{};
                size_t i = 0;
                v.each_sub([&](lir_view::PatRef sp2) {
                    if (sp2) tested_places(p.with(bir::Proj(bir::Proj::K::Field, std::to_string(i))),
                                           i < elems.size() ? elems[i] : TypeRef{}, sp2, out, depth + 1);
                    ++i;
                });
                return;
            }
            case PCode::Struct: {
                lir_view::PatStructView v{pat};
                v.each_field([&](lir_view::PatFieldBindingView f) {
                    if (auto sub = f.sub())
                        tested_places(p.with(bir::Proj(bir::Proj::K::Field, std::string(f.field_name()))),
                                      field_type(t, f.field_name()), sub, out, depth + 1);
                });
                return;
            }
            case PCode::Or:
                lir_view::PatOrView{pat}.each_alt([&](lir_view::PatRef a) { tested_places(p, t, a, out, depth + 1); });
                return;
            case PCode::Slice: {
                // ⚠ AN ARRAY'S LENGTH IS STATIC, SO A SHAPE TEST READS NOTHING.
                // Falling to the default below marked the WHOLE array examined,
                // and a second `match arr` after a first had moved an element
                // out was then refused as a use of a partially moved value —
                // rustc accepts it (twin measured), and so does the old checker.
                // Only the sub-patterns test anything. A SLICE is different: its
                // length is a runtime word, so the shape test does read it, and
                // that falls through to the default.
                if (!t || t.kind() != LogosType::Kind::Array) break;
                lir_view::PatSliceView sv{pat};
                TypeRef et = t.elem();
                int64_t i = 0;
                sv.each_prefix([&](lir_view::PatRef sub) {
                    bir::Proj ix(bir::Proj::K::Index);
                    ix.pattern = true;
                    ix.const_index = i++; ix.ty = et;
                    tested_places(p.with(std::move(ix)), et, sub, out, depth + 1);
                });
                int64_t j = int64_t(sv.suffix_count());
                sv.each_suffix([&](lir_view::PatRef sub) {
                    bir::Proj ix(bir::Proj::K::Index);
                    ix.pattern = true;
                    ix.const_index = int64_t(t.arr_size()) - j--; ix.ty = et;
                    tested_places(p.with(std::move(ix)), et, sub, out, depth + 1);
                });
                return;
            }
            default:
                out.push_back(p);   // a variant, a literal, a range, a slice shape: the place is examined
                return;
        }
    }
    bool pattern_binds(lir_view::PatRef pat) const {
        if (!pat) return false;
        switch (pat.kind()) {
            case PCode::Wild: { auto n = lir_view::PatWildView{pat}.name(); return !n.empty() && n != "_"; }
            case PCode::RefBind: case PCode::At: case PCode::VariantData:
            case PCode::Tuple: case PCode::Struct: case PCode::Slice:
                return true;   // conservatively
            case PCode::RefPat: return pattern_binds(lir_view::PatRefPatView{pat}.inner());
            case PCode::Or: {
                bool b = false;
                lir_view::PatOrView{pat}.each_alt([&](lir_view::PatRef a) { b = b || pattern_binds(a); });
                return b;
            }
            default: return false;
        }
    }

    template <class EachArm>
    void lower_match(lir_view::ExprRef scrut, EachArm each_arm, const bir::Place* dest) {
        const bool arm_ext = match_arm_ext_;
        match_arm_ext_ = false;
        bir::Place sp = place_or_temp(scrut);
        TypeRef stype = scrut.type(pool_);
        const uint32_t scrut_line = line_;
        std::vector<lir_view::EMatchArmRef> arms;
        each_arm([&](lir_view::EMatchArmRef a) { arms.push_back(a); });
        bir::BlockId join = new_block();
        // ⚠ AN ARRAY MATCHED ONLY BY SHAPE READS NOTHING. The length is static,
        // so `match arr { [.., z] => .. }` examines no storage — it only moves
        // what it binds. Reading the whole scrutinee here (and again in the
        // branch below) refused a SECOND `match arr` after a first had moved an
        // element out, as a use of a partially moved value; rustc accepts that
        // program (twin measured) and so does the old checker. This is the same
        // argument the guard's fake borrows below already make, in the comment
        // that says borrowing the whole scrutinee "refused both" — made once
        // for guards and not for the read.
        bool shape_only = stype && stype.kind() == LogosType::Kind::Array && !arms.empty();
        if (shape_only)
            for (auto& a2 : arms) {
                auto k = a2.pat() ? a2.pat().kind() : PCode::Wild;
                if (k != PCode::Slice && k != PCode::Wild) { shape_only = false; break; }
            }
        // …AND A STRUCT / TUPLE SCRUTINEE READS ONLY WHAT ITS PATTERNS TEST. It
        // has no discriminant: `if let Cfg { depth: 1, .. } = c` examines
        // `c.depth`, so after `let n = c.name;` it is legal (rustc's fake read
        // of the matched place is shallow). Reading the whole place refused it
        // as a use of the partially moved `c.name`.
        if (!shape_only && stype && (stype.kind() == LogosType::Kind::Struct ||
                                     stype.kind() == LogosType::Kind::ZonedStruct ||
                                     stype.kind() == LogosType::Kind::Tuple)) {
            {   // the matched place itself, shallowly: a moved `c` is still E0382
                bir::Stmt r(bir::Stmt::K::Read);
                r.rv.fake = 3;
                bir::Operand o; o.k = bir::Operand::K::Copy; o.place = sp;
                r.rv.ops.push_back(std::move(o));
                emit(std::move(r));
            }
            std::vector<bir::Place> tested;
            for (auto& a2 : arms) tested_places(sp, stype, a2.pat(), tested);
            for (auto& tp : tested) pattern_test(tp, {}, {});
            shape_only = true;
        }
        if (!shape_only) pattern_test(sp, stype, {});
        std::vector<bir::BlockId> arm_blocks;
        for (size_t i = 0; i < arms.size(); ++i) arm_blocks.push_back(new_block());
        // "No arm matched": a match is exhaustive, so this edge is never
        // taken. It must not reach `join`, where the result is assumed set.
        bir::BlockId nomatch = new_block();
        body_.blocks[nomatch].term = bir::Term(bir::Term::K::Unreachable);
        body_.blocks[nomatch].terminated = true;
        arm_blocks.push_back(nomatch);
        branch(shape_only ? bir::Operand{} : read_place(sp, {}), arm_blocks);
        for (size_t i = 0; i < arms.size(); ++i) {
            cur_ = arm_blocks[i];
            if (uint32_t ln = arms[i].line()) line_ = ln;
            push_scope();
            if (auto g = arms[i].guard()) {
                // ADR 0030 S3.3b: a guard over an or-pattern runs once per way the
                // pattern matches (rustc), so it is lowered TWICE — the first
                // false edge reaches a second attempt — which is enough to see a
                // guard that moves or borrows what a second run needs.
                const int attempts = pattern_has_or_(arms[i].pat()) ? 2 : 1;
                bir::BlockId guard_ok = new_block();
                for (int attempt = 0; attempt < attempts; ++attempt) {
                bir::BlockId retry = attempt + 1 < attempts ? new_block()
                                   : (i + 1 < arms.size() ? arm_blocks[i + 1] : nomatch);
                // As MIR has it: the guard sees the arm's bindings BY
                // REFERENCE, and the scrutinee is moved out of only once the
                // guard has passed. Binding by move first left the scrutinee
                // moved on the guard's FALSE edge (the next arm then read a
                // moved value), and sema's nested-variant synthesis — an inner
                // `match` inside the guard, repeated in the body — moved the
                // same payload twice.
                ++in_guard_;
                // The guard's by-reference bindings live in a scope of their
                // own, dead on BOTH edges before the arm binds by value: on the
                // false edge they were still live when the next arm — or, in a
                // loop, the next iteration's guard — bound them again (E0384
                // "cannot assign twice to immutable", a legal program).
                push_scope();
                place_line_ = scrut_line;
                bind_pattern(sp, stype, arms[i].pat(), 0);
                place_line_ = 0;
                // E0510: the guard may not change what is being matched. MIR
                // holds a FAKE shared borrow of the scrutinee across the guard;
                // here it is a real one that is read once the guard is done, so
                // `3 if { x = 9; false } => ..` invalidates a live loan.
                // ONLY the places the match TESTS (rustc's fake borrows are of
                // the examined places): `_ if { x = 9; .. }` tests nothing, and
                // `W { e: E::A, n: _ } if { w.n = 5; .. }` tests `w.e`, not
                // `w.n`. Borrowing the whole scrutinee refused both.
                std::vector<bir::Place> tested;
                for (auto& a2 : arms) tested_places(sp, stype, a2.pat(), tested);
                // ... and rustc's SHALLOW fake borrows of every prefix that is
                // dereferenced on the way to a tested place: `match *y { false
                // if { y = &true; .. } }` re-points what is matched (E0510). A
                // shared borrow of the reference `y` itself is that conflict:
                // assigning or `&mut`-borrowing `y` invalidates it, reading
                // through it does not.
                {
                    auto same = [](const bir::Place& a, const bir::Place& b) {
                        if (a.local != b.local || a.proj.size() != b.proj.size()) return false;
                        for (size_t k = 0; k < a.proj.size(); ++k)
                            if (a.proj[k].k != b.proj[k].k || a.proj[k].field != b.proj[k].field ||
                                a.proj[k].index != b.proj[k].index ||
                                a.proj[k].const_index != b.proj[k].const_index) return false;
                        return true;
                    };
                    const size_t n0 = tested.size();
                    for (size_t t = 0; t < n0; ++t)
                        for (size_t k = 0; k < tested[t].proj.size(); ++k) {
                            if (tested[t].proj[k].k != bir::Proj::K::Deref) continue;
                            bir::Place pre; pre.local = tested[t].local;
                            pre.proj.assign(tested[t].proj.begin(), tested[t].proj.begin() + (std::ptrdiff_t)k);
                            bool dup = false;
                            for (auto& q : tested) if (same(q, pre)) { dup = true; break; }
                            if (!dup) tested.push_back(std::move(pre));
                        }
                }
                std::vector<bir::LocalId> fakes;
                for (auto& tp : tested) {
                    bir::LocalId fake = synth_ref_temp({}, false);
                    bir::Rvalue fr = ref_of(tp, false, false);
                    fr.fake = 2;
                    assign({fake, {}}, std::move(fr));
                    fakes.push_back(fake);
                }
                bir::Operand c = operand(g);
                for (bir::LocalId fake : fakes) {
                    bir::Stmt rd(bir::Stmt::K::Read);
                    bir::Operand fo; fo.k = bir::Operand::K::Copy; fo.place = {fake, {}};
                    rd.rv.ops.push_back(std::move(fo));
                    emit(std::move(rd));
                }
                --in_guard_;
                // Only StorageDead: a guard binding borrows, it owns nothing.
                auto guard_bindings_dead = [&] {
                    for (auto it = scopes_.back().locals.rbegin(); it != scopes_.back().locals.rend(); ++it) {
                        bir::Stmt sd(bir::Stmt::K::StorageDead);
                        sd.local = *it;
                        emit(std::move(sd));
                    }
                };
                bir::BlockId yes = new_block();
                bir::BlockId no = new_block();
                branch(std::move(c), {yes, no});
                cur_ = no;
                guard_bindings_dead();
                goto_(retry);
                cur_ = yes;
                guard_bindings_dead();
                scopes_.pop_back();
                goto_(guard_ok);
                cur_ = retry;
                }
                cur_ = guard_ok;
            }
            place_line_ = scrut_line;
            bind_pattern(sp, stype, arms[i].pat(), 0);
            place_line_ = 0;
            if (dest && arms[i].value()) {
                bool saved_ext = extending_;
                extending_ = arm_ext;
                lower_into(*dest, arms[i].value());
                extending_ = saved_ext;
            }
            pop_scope();
            if (!body_.blocks[cur_].terminated) goto_(join);
        }
        cur_ = join;
    }

    const lir::LProgram&  prog_;
    const TypeSets&       ts_;
    const FnIndex&        idx_;
    const FlowSummaryMap* flows_;
    std::vector<lir_view::ExprRef> closures_;   // ADR 0029 S5b: bodies to lower next
    const TypePoolImpl*   pool_;
    bool                  mut_deref_ctx_ = false;
    int                   in_guard_ = 0;   // lowering a match guard: bindings are reads
    bir::Body             body_;
    std::unordered_set<std::string> copy_tvs_;   // #434: the template's `T: Copy` params
    std::unordered_map<std::string, bir::Place> aliases_;   // destructure temps -> the scrutinee place
    bir::BlockId          cur_ = 0;
    uint32_t              line_ = 0;
    uint32_t              place_line_ = 0;   // see bir::Stmt::place_line
};

// ── Closure requirements ─────────────────────────────────────────────────────
//
// A CLOSURE BODY CANNOT ANSWER ITS OWN ESCAPE QUESTION. In
// `{ let y = 22i64; let c = || { p = &y; }; c(); }` the body learns only that a
// loan of capture `y` reaches capture `p`; whether that is legal is the
// PARENT's question, and the parent's alone — `y` dies with the block and `p`
// is read after it. Both captures are free regions of the parent, so a
// body-local check either admits every such closure or refuses every one.
//
// rustc propagates the constraint outward as a closure region requirement.
// Here a requirement is a pair of CAPTURE INDICES, "a loan of capture a reaches
// capture b", and the parent turns it back into a subset between the two
// operands of the construction, where its own liveness then decides. Keyed by
// closure id, because an inner closure's requirement is an outer one's fact.
using ClosureReqs = std::map<std::string, std::set<std::pair<uint32_t, uint32_t>>>;
// The target of a requirement that a capture's loan be 'static (see
// closure_requirements: a capture returned under a higher-ranked bound).
constexpr uint32_t kReqStatic = 0xFFFFFFFFu;
// WHICH CAPTURES THE CLOSURE'S RESULT MAY HOLD (rustc's closure requirements
// relate the return region to the captures the body returns, not to all of
// them): (c, kReqRet) for each capture c that may reach the result, and the
// pair (kReqRet, kReqRet) when the body was read at all. Without the marker a
// consumer takes every capture.
constexpr uint32_t kReqRet = 0xFFFFFFFEu;
// A TYPE TEST A CLOSURE BODY CANNOT DECIDE: `T: 'r` with 'r the closure's
// return (kRet), a capture's (kCap) or a parameter's (kParam) region — #i,
// origin position k. Those regions are the parent's to choose, so rustc
// propagates the test as a closure region requirement. The parent relates T's
// region where it builds the closure (return: into the closure value, whose
// origins reach every literal call's result; a capture: into its operand) and
// where it calls the literal (return: into the result; a parameter: into the
// argument). `lit` names the closure of a literal TYPE (closure_literal_id).
struct TyReq {
    enum Kind : uint8_t { kRet, kCap, kParam };
    // Not a type parameter: the capture's region #i/k must outlive 'static (an inferred region of the
    // parent's capture type, `Box<dyn Tr + '_>`, that the body hands to a `'static` one).
    static constexpr std::string_view kStaticTv = "'static";
    std::string tv; Kind kind; uint32_t i, k;
    auto operator<=>(const TyReq&) const = default;
};
// WHICH OF ITS RESULT'S REGIONS EACH REGION OF A CAPTURE MAY REACH, in the closure body (location-insensitive:
// its subset edges and ties, closed). `|| -> &S<dyn Tr> { wq }` hands wq's borrow to the result's borrow and
// wq's object region to the result's object region; relating every capture region to every result region
// made the borrow of `wd` outlive a `'static` object bound the caller asked of the result.
// Per capture: the body local's regions, each with the result positions it reaches, and the positions a loan
// of the capture's place reaches (what a by-reference capture's own `&` lends the result).
struct ClosureRetPos {
    size_t ret_n = 0;
    struct Cap { std::vector<uint32_t> loans; std::vector<std::vector<uint32_t>> pos; };
    std::vector<Cap> caps;
};
struct ClosureTyReqs {
    std::map<std::string, std::set<TyReq>> reqs;
    std::map<uint32_t, std::string> lit;
    std::map<std::string, ClosureRetPos> ret_pos;
    // The closure a call of `b` calls by its literal type, or "".
    std::string called(const bir::Body& b, const bir::Term& t) const {
        if (t.k != bir::Term::K::Call || !t.closure_call || t.args.empty() || !t.args[0].place.valid())
            return {};
        const auto& L = b.locals[t.args[0].place.local];
        TypeRef ct = L.synth_ref ? L.synth_pointee : L.type;
        while (ct && (ct.kind() == LogosType::Kind::Ref || ct.kind() == LogosType::Kind::MutRef)) ct = ct.pointee();
        auto it = ct ? lit.find(ct.closure_literal_id()) : lit.end();
        return it == lit.end() ? std::string() : it->second;
    }
};

// ── Facts ────────────────────────────────────────────────────────────────────
//
// BIR -> the input relations of dl/rules/logos_bc.dl (Polonius + E0384 +
// the local mutability errors). Points: every statement and terminator has a
// Start and a Mid point; reads, writes, loan issue and invalidation happen at
// Mid. Origins come from a pre-order walk of each local's type: one origin per
// reference layer, per struct lifetime argument, and one implicit origin for a
// struct that holds references without declaring a lifetime.

class BirFacts {
public:
    struct Loan {
        bir::Place place;
        bool       mut_ = false;
        uint32_t   issue = 0;          // Mid point id
        uint32_t   activation = ~0u;   // two-phase: the Call's Mid point
        uint32_t   origin = 0;
        uint32_t   line = 0;
        uint8_t    fake = 0;           // Rvalue::fake
    };
    struct Out {
        std::vector<std::pair<std::string, std::vector<std::string>>> rows;   // rel, row
    };
    // A universal region's PARAM/RETURN local and the lifetime its declared
    // type wrote there ("" when elided). A subset error between two of them is
    // a sentence about those two, and rustc has two of them — see the report.
    struct Universal { bir::LocalId local; std::string label; };

    BirFacts(const bir::Body& b, const lir::LProgram& prog, const TypeSets& ts,
             const ClosureReqs* creqs = nullptr, const ClosureTyReqs* tyreqs = nullptr)
        : b_(b), prog_(prog), ts_(ts), pool_(prog.type_pool.impl()), creqs_(creqs), tyreqs_(tyreqs) {}

    // Fills `db` (whose program is logos_bc.dl) and keeps the loan table for
    // explanations.
    void emit(dl::Database& db, dl::Symbols& syms);
    void insert_into(dl::Database& db, dl::Symbols& syms) const;

    const std::vector<Loan>& loans() const { return loans_; }
    uint32_t n_origins() const { return n_origins_; }
    size_t   n_points()  const { return point_lines_.size(); }
    // WHY this loan died at this point, as a code the message site can switch
    // on without reaching into the access record: 0 unknown, 1 a new SHARED
    // borrow, 2 a new MUTABLE borrow, 3 the place went out of scope, 4 an
    // assignment, 5 a move, 6 a plain read. See why_ and invalidations().
    bool at_return(uint32_t point) const { return return_points_.count(point) != 0; }
    bool at_drop(uint32_t point) const { return drop_points_.count(point) != 0; }
    bool at_replace(uint32_t point) const { return replace_points_.count(point) != 0; }
    int invalidation_kind(uint32_t loan, uint32_t point) const {
        auto it = why_.find({loan, point});
        if (it == why_.end()) return 0;
        const auto& a = it->second;
        if (a.self_loan >= 0 && size_t(a.self_loan) < loans_.size())
            return loans_[size_t(a.self_loan)].mut_ ? 2 : 1;
        switch (a.kind) {
            case Access::StorageDead:   return 3;
            case Access::WriteShallow:  return 4;
            case Access::WriteDeep:     return 5;
            case Access::DropNoGlue:    return 5;
            case Access::Read:          return 6;
            case Access::ReadShallow:   return 6;
        }
        return 0;
    }
    // The place the INVALIDATING access touched (null when unknown). rustc's
    // headline for a conflict names that place, not the loan's: `&*x` then
    // `free(x)` is "cannot move out of `x`", the loan being of `*x`.
    const bir::Place* invalidating_place(uint32_t loan, uint32_t point) const {
        auto it = why_.find({loan, point});
        return it == why_.end() ? nullptr : &it->second.place;
    }
    // `longer` is `shorter` followed by a Deref of a Box (and anything after
    // it): a loan of the Box's content, met by an access to the Box itself.
    bool box_content_of(const bir::Place& longer, const bir::Place& shorter) const {
        if (longer.local != shorter.local || longer.proj.size() <= shorter.proj.size()) return false;
        for (size_t k = 0; k < shorter.proj.size(); ++k)
            if (!same_proj(longer.proj[k], shorter.proj[k])) return false;
        const size_t k = shorter.proj.size();
        return longer.proj[k].k == bir::Proj::K::Deref &&
               is_box(k ? longer.proj[k - 1].ty : b_.locals[longer.local].type);
    }
    // A loan reaching its datum through a REFERENCE (or a raw pointer); one
    // through a Box borrows the Box's own content, which its drop frees
    // (rustc E0597/E0716, not E0713).
    bool place_has_borrowing_deref(const bir::Place& p) const { return has_borrowing_deref(p); }
    // The path an E0382 names: through a Box's content, the moved Box
    // (`eat(b); b.v()` is "borrow of moved value: `b`", not `b.*`).
    uint32_t moved_path_shown(uint32_t path, uint32_t point) const {
        auto it = moved_shown_.find({path, point});
        return it == moved_shown_.end() ? path : it->second;
    }
    std::string point_name(uint32_t p) const { return "p" + std::to_string(p); }
    uint32_t point_line(uint32_t p) const { return p < point_lines_.size() ? point_lines_[p] : 0; }
    // The line of the place moved out of at p (bir::Stmt::place_line), else p's line.
    uint32_t point_place_line(uint32_t p) const {
        return p < point_place_lines_.size() && point_place_lines_[p] ? point_place_lines_[p] : point_line(p);
    }
    // rustc renders a place in source form: a Deref followed by a field or an
    // index vanishes (`(*r).a` is `r.a`), and only a trailing one is written,
    // as a `*` prefix with no parentheses (`*r`, `**p`, `*child.raw`).
    std::string place_str(const bir::Place& p) const {
        std::string s = b_.locals[p.local].name;
        unsigned pending_deref = 0;
        for (auto& pj : p.proj) {
            if (pj.k == bir::Proj::K::Deref) { ++pending_deref; continue; }
            pending_deref = 0;
            if (pj.k == bir::Proj::K::Field) s += "." + pj.field;
            else if (pj.k == bir::Proj::K::Subslice)
                s += pj.from_end ? "[" + std::to_string(pj.const_index) + "..-" +
                                   std::to_string(pj.sub_to) + "]"
                                 : "[" + std::to_string(pj.const_index) + "..]";
            else if (pj.k == bir::Proj::K::Index && pj.from_end && pj.const_index >= 0)
                s += "[-" + std::to_string(pj.const_index) + "]";
            else s += "[_]";
        }
        return std::string(pending_deref, '*') + s;
    }
    std::string path_str(uint32_t id) const { return paths_[id].first; }
    uint32_t path_parent(uint32_t id) const { return paths_[id].second; }

    // Which PARAM or RETURN local a universal region belongs to. A subset error
    // between two of them is a claim about those two locals, and the reader
    // needs their names, not the region numbers.
    // A universal origin's parameter position (among the non-capture
    // parameters), or ~0u.
    uint32_t param_index_(uint32_t origin) const {
        const Universal* u = placeholder_owner(origin);
        if (!u || u->local == bir::kNoLocal || u->local >= b_.locals.size()) return ~0u;
        uint32_t i = 0;
        for (bir::LocalId li = 0; li < b_.locals.size(); ++li) {
            const auto& L = b_.locals[li];
            if (L.kind != bir::LocalKind::Param || L.is_capture) continue;
            if (li == u->local) return i;
            ++i;
        }
        return ~0u;
    }
    const Universal* placeholder_owner(uint32_t origin) const {
        auto it = placeholder_owner_.find(origin);
        return it == placeholder_owner_.end() ? nullptr : &it->second;
    }
    uint32_t origin_pos(bir::LocalId l, uint32_t origin) {
        const OList& os = local_origins(l);
        for (uint32_t k = 0; k < os.os.size(); ++k) if (os.os[k] == origin) return k;
        return ~0u;
    }
private:
    // ── origins ──
    // inv: 0 covariant, 1 invariant, 2 contravariant (a reader that only asks
    // "invariant?" sees a contravariant origin as invariant — the stricter answer).
    struct OList { std::vector<uint32_t> os; std::vector<uint8_t> inv; bool exact = true; };
    std::map<uint32_t, Universal> placeholder_owner_;
    std::map<std::string, uint32_t> named_origin_;   // declared `'a` -> its own universal origin
public:
    std::vector<std::pair<uint32_t, std::string>> fnptr_errors_;   // (line, message): see fnptr_generality
    std::set<uint32_t> raw_move_paths_;   // move_out_of_ref rows behind a RAW pointer deref
    // (path, point) pairs where a MOVE (not the declaration's entry state)
    // may reach an access: rustc's E0382 "use of moved value" rather than
    // E0381 "used binding isn't initialized".
    std::set<std::pair<uint32_t, uint32_t>> maybe_moved_;
    bool maybe_moved(uint32_t path, uint32_t point) const { return maybe_moved_.count({path, point}) > 0; }
    std::map<std::pair<uint32_t, uint32_t>, uint32_t> moved_shown_;   // see moved_path_shown
    std::set<uint32_t> box_deref_paths_;   // a path whose last segment is a Box's `*`
    std::set<std::pair<uint32_t, uint32_t>> entry_uninit_;   // (root path, entry point)
    // partial_reinit (path, point) whose uninitialised ancestor may be MOVED
    // (E0382 "assign to part of moved value") rather than never initialised
    // (E0381 "partially assigned binding"); and every point that reports one.
    std::set<std::pair<uint32_t, uint32_t>> partial_moved_;
    std::map<std::pair<uint32_t, uint32_t>, uint32_t> box_reinit_moved_;   // `*b = v` after `b` moved: E0382 on b
    std::set<uint32_t> partial_points_;
private:
    const ClosureReqs* creqs_ = nullptr;
    const ClosureTyReqs* tyreqs_ = nullptr;
    uint32_t fresh_origin() { return n_origins_++; }
    bool in_hidden_field_ = false;
    std::set<uint32_t> def_static_origins_;   // regions a struct definition writes 'static
    // A walk for the SHAPE only (variances, a field's offset): its origins are
    // handed back, and so is every mark the walk left on them — the ids are
    // minted again for real locals, and a stale 'static mark tied a reborrow
    // of `&mut self.src` to 'static.
    void walk_scratch_(TypeRef t, OList& out) {
        const uint32_t saved = n_origins_;
        walk_type(t, false, out);
        n_origins_ = saved;
        def_static_origins_.erase(def_static_origins_.lower_bound(saved), def_static_origins_.end());
    }
    static bool is_static_lt_(std::string_view l) { return l == "'static" || l == "static"; }
    std::map<std::string, uint32_t> tv_univ_;   // a type parameter's universal region (placeholders)
    static bool tv_univ_label_(const std::string& l) { return l.size() > 4 && l.starts_with("T:") && l.ends_with(":@"); }
    // A TYPE TEST AT A CALL: the callee's `U: 'x` (`U: 'static`) with U given a type that
    // mentions this template's type parameter T requires `T: 'x` of 'x as the call binds it —
    // where the result holds it, or 'static. rustc decides it on the types, so a parameter no
    // value carries (`f::<T>(x)`) is tested too. Mono carries an instance's bounds as
    // ("T:<U>", 'x) (#462); a template callee's are read from its type parameters.
    // `need_only`: name the parameters a test reaches (tv_needed_) and relate nothing — a
    // universal region is live at every point, so one is minted only where a test needs it.
    std::set<std::string> tv_needed_;
    void type_test_call_(const bir::Term& t, uint32_t p, bool need_only = false) {
        if ((need_only ? b_.tv_lt.empty() : tv_univ_.empty()) || !t.callee_fn) return;
        std::set<std::pair<std::string, std::string>> need;
        for (auto [lo, sh] : t.callee_fn.lifetime_outlives())
            if (lo.starts_with("T:")) need.emplace(std::string(lo.substr(2)), quoted_lt_(sh));
        auto add = [&](auto tp) {
            if (!tp.is_const())
                for (auto l : tp.lifetime_outlives()) need.emplace(std::string(tp.name()), quoted_lt_(l));
        };
        t.callee_fn.each_type_param(add);
        for (auto tp : t.callee_fn.impl_type_params()) add(tp);
        for (auto tp : t.callee_fn.where_param_bounds()) add(tp);
        if (need.empty()) return;
        // The callee's parameter -> the caller's type: written, else read off the argument and result types.
        std::map<std::string, TypeRef> m;
        {
            size_t i = 0;
            t.callee_fn.each_type_param([&](auto tp) {
                if (i < t.type_args.size() && t.type_args[i]) m.emplace(std::string(tp.name()), t.type_args[i]);
                ++i;
            });
        }
        std::function<void(TypeRef, TypeRef, int)> bind = [&](TypeRef d, TypeRef a, int dep) {
            if (!d || !a || dep > 16) return;
            if (d.kind() == LogosType::Kind::TypeVar) { m.emplace(std::string(d.type_var_name()), a); return; }
            if (d.kind() != a.kind()) return;
            if (d.pointee() && a.pointee()) bind(d.pointee(), a.pointee(), dep + 1);
            if (d.elem() && a.elem()) bind(d.elem(), a.elem(), dep + 1);
            auto da = d.type_args(), aa = a.type_args();
            for (size_t k = 0; k < da.size() && k < aa.size(); ++k) bind(da[k], aa[k], dep + 1);
            auto de = d.tuple_elems(), ae = a.tuple_elems();
            for (size_t k = 0; k < de.size() && k < ae.size(); ++k) bind(de[k], ae[k], dep + 1);
        };
        size_t pi = 0;
        for (auto& pv : t.callee_fn.params()) {
            if (pi < t.args.size() && t.args[pi].k != bir::Operand::K::Const && t.args[pi].place.valid()) {
                // An autoref receiver is a typeless synthesised `&`: bind by its pointee.
                const auto& AL = b_.locals[t.args[pi].place.local];
                TypeRef dt = pv.decl_type(pool_);
                if (AL.synth_ref && t.args[pi].place.proj.empty() && dt &&
                    (dt.kind() == LogosType::Kind::Ref || dt.kind() == LogosType::Kind::MutRef))
                    bind(dt.pointee(), AL.synth_pointee, 0);
                else
                    bind(dt, place_type(t.args[pi].place), 0);
            }
            ++pi;
        }
        TypeRef rdecl = t.callee_fn.decl_ret_type(pool_);
        if (t.dest.valid()) bind(rdecl, place_type(t.dest), 0);
        std::vector<std::string> lret;
        OList dst;
        if (t.dest.valid()) {
            dst = place_origins(t.dest);
            labels(rdecl, t.callee_fn.ret_type(pool_), lret);
            if (!dst.exact || lret.size() != dst.os.size()) lret.clear();
        }
        std::function<void(TypeRef, std::set<std::string>&, int)> comps = [&](TypeRef ty, std::set<std::string>& out, int dep) {
            if (!ty || dep > 16) return;
            if (ty.kind() == LogosType::Kind::TypeVar) {
                // KEY-IDENTITY: a TYPE-PARAMETER name, scoped to the template whose
                // signature declared it (tv_lt and tv_univ_ are this body's own).
                if (need_only ? b_.tv_lt.count(std::string(ty.type_var_name())) != 0
                              : tv_univ_.count(std::string(ty.type_var_name())) != 0)
                    out.insert(std::string(ty.type_var_name()));
                return;
            }
            if (ty.pointee()) comps(ty.pointee(), out, dep + 1);
            if (ty.elem()) comps(ty.elem(), out, dep + 1);
            for (auto a : ty.type_args()) comps(a, out, dep + 1);
            for (auto e : ty.tuple_elems()) comps(e, out, dep + 1);
        };
        // …and where an argument holds 'x INVARIANTLY (`Cell<&'x u64>`): there 'x IS the argument's region.
        std::vector<std::pair<std::string, uint32_t>> inv_at;
        pi = 0;
        for (auto& pv : t.callee_fn.params()) {
            if (pi < t.args.size() && t.args[pi].k != bir::Operand::K::Const && t.args[pi].place.valid()) {
                OList ao = place_origins(t.args[pi].place);
                std::vector<std::string> pl;
                labels(pv.decl_type(pool_), place_type(t.args[pi].place), pl);
                if (ao.exact && pl.size() == ao.os.size())
                    for (size_t k = 0; k < pl.size(); ++k)
                        if (ao.inv[k]) inv_at.emplace_back(pl[k], ao.os[k]);
            }
            ++pi;
        }
        for (auto& [u, l] : need) {
            auto it = m.find(u);
            if (it == m.end()) continue;
            std::set<std::string> xs;
            comps(it->second, xs, 0);
            if (need_only && !is_static_lt_(l) &&
                std::find(lret.begin(), lret.end(), l) == lret.end() &&
                std::none_of(inv_at.begin(), inv_at.end(), [&](const auto& e) { return e.first == l; }))
                continue;   // 'x is bound nowhere the caller can see: the test holds
            for (auto& x : xs) {
                if (need_only) { tv_needed_.insert(x); continue; }
                if (is_static_lt_(l)) { subset(tv_univ_[x], named_origin_["'static"], p); continue; }
                for (size_t j = 0; j < lret.size(); ++j)
                    if (lret[j] == l) subset(tv_univ_[x], dst.os[j], p);
                for (auto& [al, ao] : inv_at)
                    if (al == l) subset(tv_univ_[x], ao, p);
            }
        }
    }
    // A CLOSURE'S TYPE TESTS (ClosureTyReqs) where this body builds it (`s`) or calls the literal
    // (`t`). `need_only`: name the type parameters they reach (tv_needed_) and relate nothing.
    void type_test_closure_(const bir::Stmt* s, const bir::Term* t, uint32_t p, bool need_only) {
        if (!tyreqs_) return;
        std::string name;
        if (s) name = s->rv.what;
        else name = tyreqs_->called(b_, *t);
        auto rs = name.empty() ? tyreqs_->reqs.end() : tyreqs_->reqs.find(name);
        if (rs == tyreqs_->reqs.end()) return;
        for (const TyReq& r : rs->second) {
            // A capture's region the body made outlive 'static (kStaticTv): the operand's region at that position.
            if (r.tv == TyReq::kStaticTv) {
                if (need_only || !s || r.kind != TyReq::kCap || r.i >= s->rv.ops.size()) continue;
                const bir::Place& at = s->rv.ops[r.i].place;
                if (!at.valid()) continue;
                const size_t skip = at.proj.empty() && b_.locals[at.local].synth_ref;
                auto st = named_origin_.find("'static");
                if (OList o = place_origins(at); st != named_origin_.end() && r.k + skip < o.os.size())
                    subset(o.os[r.k + skip], st->second, p);
                continue;
            }
            if (need_only) { if (b_.tv_lt.count(r.tv)) tv_needed_.insert(r.tv); continue; }
            auto u = tv_univ_.find(r.tv);
            if (u == tv_univ_.end()) continue;
            std::vector<uint32_t> to;
            const bir::Place* at = nullptr;
            if (s && r.kind == TyReq::kRet) to = place_origins(s->dest).os;   // all reach the result
            else if (s && r.kind == TyReq::kCap && r.i < s->rv.ops.size()) at = &s->rv.ops[r.i].place;
            else if (!s && r.kind == TyReq::kRet) at = &t->dest;
            else if (!s && r.kind == TyReq::kParam && r.i + 1 < t->args.size()) at = &t->args[r.i + 1].place;
            // A by-reference capture's operand IS the reference: the body's capture regions start one past it.
            const size_t skip = s && at && at->valid() && at->proj.empty() && b_.locals[at->local].synth_ref;
            if (at && at->valid())
                if (OList o = place_origins(*at); r.k + skip < o.os.size()) to.push_back(o.os[r.k + skip]);
            for (uint32_t o : to) subset(u->second, o, p);
        }
    }
    void walk_type(TypeRef t, bool invariant, OList& out, int depth = 0, bool contra = false) {
        if (!t || depth > 16) return;
        const uint8_t pol = invariant ? 1 : contra ? 2 : 0;
        switch (t.kind()) {
            case LogosType::Kind::Ref: case LogosType::Kind::MutRef: {
                out.os.push_back(fresh_origin()); out.inv.push_back(pol);
                if (in_hidden_field_ && is_static_lt_(t.lifetime())) def_static_origins_.insert(out.os.back());
                // `&mut (dyn Tr + 'o)` to `&mut (dyn Tr + 'a)` is rustc's unsize coercion (`'o: 'a`): no other
                // `dyn` can be written through it, so the bound shortens unless an outer `&mut` holds it.
                walk_type(t.pointee(), invariant || (t.kind() == LogosType::Kind::MutRef && !dyn_ref_pointee_of(t)),
                          out, depth + 1, contra);
                return;
            }
            case LogosType::Kind::Ptr: {
                // A RAW POINTER HAS NO REGION OF ITS OWN — AND WHAT IT POINTS AT
                // MAY HAVE SEVERAL. `bir_type_carries_loans` already says a
                // `*mut &'a T` carries a loan; this walker minted NO origin for
                // it and the two predicates disagreed about the same type, so a
                // struct field of that shape was loan-free here and
                // loan-carrying there. MEASURED as the one variable in a
                // four-program ladder: with `q: &'a &'a i64` the escape of a
                // local through a struct and a call is refused, and changing
                // that ONE FIELD to `q: *mut &'a i64` let it out — rustc
                // refuses both (E0515).
                //
                // No origin for the pointer itself: `*mut T` is `*mut (T +
                // 'static)`-shaped in Rust, the pointer is not a loan. The
                // pointee kinds skipped here are the ones the carries-loans Ptr
                // arm skips, for its own stated reason (`*mut dyn Trait` is
                // `+ 'static`), so the two arms stay one decision.
                TypeRef pt = t.pointee();
                if (!pt) return;
                if (bir_raw_unsized_pointee(pt, prog_, ts_)) return;
                walk_type(pt, invariant || t.mut_ptr(), out, depth + 1, contra);   // `*mut T` is invariant in T
                return;
            }
            // The object (`Box<dyn Tr>`'s, `&'a (dyn Tr + 'b)`'s): one origin for what it erased —
            // the bound `'b`, a region apart from the borrow's (`let d: &dyn Tr = &w;` keeps `w`'s loans).
            case LogosType::Kind::UnsizedDyn:
                out.os.push_back(fresh_origin()); out.inv.push_back(invariant);
                for (size_t k = dyn_trait_lts(t).size(); k; --k) { out.os.push_back(fresh_origin()); out.inv.push_back(true); }
                return;
            case LogosType::Kind::Array: case LogosType::Kind::UnsizedSlice: case LogosType::Kind::Str:
                walk_type(t.elem(), invariant, out, depth + 1, contra);
                return;
            case LogosType::Kind::Tuple:
                for (auto& e : t.tuple_elems()) walk_type(e, invariant, out, depth + 1, contra);
                return;
            case LogosType::Kind::Struct: case LogosType::Kind::Enum: {
                size_t before = out.os.size();
                // CONTRAVARIANCE is the definition's (sema's fixpoint: a
                // parameter reached only through fn-pointer arguments);
                // invariance stays the structural reading below, which takes
                // a raw `*mut T` buffer as `NonNull<T>` (covariant, as Vec and
                // Box are in Rust) where sema's table still says invariant.
                for (size_t i = 0, nl = struct_lifetime_count(t); i < nl; ++i) {
                    out.os.push_back(fresh_origin());
                    const bool inv_i = invariant || struct_lt_invariant(t, i);
                    const bool flip = bir_adt_variance(t, true, i, ts_) == 'x';
                    out.inv.push_back(inv_i ? 1 : (contra != flip) ? 2 : 0);
                }
                {
                    auto ta = t.type_args();
                    for (size_t j = 0; j < ta.size(); ++j) {
                        const char v = bir_adt_variance(t, false, j, ts_);
                        // sema's 'i' is taken where a fn-pointer use makes it
                        // (co + contra), never from a raw-pointer buffer.
                        // An enum's 'i' is sema's structural reading, which agrees with
                        // the BIR's now that `*mut T` is invariant in both.
                        const bool inv_j = invariant ||
                            (t.kind() == LogosType::Kind::Struct && struct_tp_invariant(t, j)) ||
                            (v == 'i' && t.kind() == LogosType::Kind::Struct && struct_tp_fn_use(t, j)) ||
                            (v == 'i' && t.kind() == LogosType::Kind::Enum);
                        const bool flip = v == 'x';
                        walk_type(ta[j], inv_j, out, depth + 1, contra != flip);
                    }
                }
                if (out.os.size() == before && bir_type_carries_loans(t, prog_, ts_)) {
                    // A struct that holds references without declaring a
                    // lifetime parameter has HIDDEN ones. Rust would make the
                    // author write `H<'a, 'b> { r: &'a mut Vec<B<'b>> }`; the
                    // regions are laid out the same way here, field by field,
                    // so the borrow's own region ('a) and the invariant region
                    // of what it points at ('b) stay two origins. One origin
                    // for both either lost the write-through (one-way subset)
                    // or made `vs` hold the loan of itself (two-way).
                    if (auto ef = expanded_fields(t)) {
                        visiting_.insert(layout_key(t));
                        // A region the DEFINITION writes `'static` (`struct Foo { x:
                        // &'static i64 }`) is 'static in every value of it.
                        const bool was = in_hidden_field_;
                        in_hidden_field_ = true;
                        for (auto& [fn, ft] : *ef) walk_type(ft, invariant, out, depth + 1);
                        in_hidden_field_ = was;
                        visiting_.erase(layout_key(t));
                    }
                    if (out.os.size() == before) {
                        out.os.push_back(fresh_origin()); out.inv.push_back(invariant);
                    }
                }
                return;
            }
            case LogosType::Kind::Closure: {
                // ADR 0029 S5a — THE CAPTURES ARE VISIBLE IN THE TYPE NOW, and
                // the comment that stood here ("one origin stands for whatever
                // the closure may hold") stopped being true the moment S2
                // landed CLOSURE_CAPTURES. A literal's type carries its env, by
                // capture order, with a by-reference capture already spelled
                // `&[mut] T` — so each one walks like a struct field and gets
                // its own origin, with a `&mut` capture invariant in what it
                // points at exactly as the Ref arm above decides it.
                //
                // THE ERASED FORMS KEEP THE ONE-ORIGIN STAND-IN, and there it is
                // the right answer, not a stand-in for a better one: a written
                // `|T| -> R` or a `dyn Fn*` states no env, so one origin stands
                // for whatever was erased — the same claim the TraitObject arm
                // above makes, for the same reason. It is the literal id, not
                // an empty capture list, that separates the two: a literal that
                // captures NOTHING holds no loans and needs no origin at all.
                if (t.closure_literal_id()) {
                    for (auto c : t.closure_captures())
                        walk_type(c, invariant, out, depth + 1);
                    return;
                }
                out.os.push_back(fresh_origin()); out.inv.push_back(invariant);
                return;
            }
            case LogosType::Kind::TypeVar: {
                // A TYPE PARAMETER carries the regions its bounds name: a value of
                // `F: Foo<&'x i64>` is only usable at `'x` (`foo.bar(baz)` needs
                // `baz: &'x i64`). One origin per region of each bound's type
                // arguments, in bound order — what relate_call maps a trait
                // method's `T:<param>:k` labels onto.
                auto it = b_.tv_bounds.find(std::string(t.type_var_name()));
                if (it == b_.tv_bounds.end()) return;
                // INVARIANT: the bound's regions are parameters of the type
                // itself — moving the value changes none of them.
                for (auto& [trait, args] : it->second)
                    for (auto a : args) walk_type(a, true, out, depth + 1);
                return;
            }
            case LogosType::Kind::AssocType:
                // One origin per lifetime argument of a generic associated type,
                // as the Ref arm mints one per reference (`S::Batch<'_>` holds the
                // `&mut *s` loan: rustc's E0499; a `'static` one is pinned by the
                // signature). INVARIANT: the projection states no variance.
                for (size_t i = 0, n = t.lifetime_args().size(); i < n; ++i) {
                    out.os.push_back(fresh_origin()); out.inv.push_back(true);
                }
                return;
            default:
                return;
        }
    }
    // The fields whose regions stand in for a struct's hidden lifetime
    // parameters (see walk_type). None for an enum, a struct with declared
    // lifetimes or region-carrying type arguments, a struct already being laid
    // out (a recursive type keeps its single origin), or one with no definition.
    // How many lifetime parameters a struct type has. Mono drops lifetime
    // ARGUMENTS from an instantiated type (`SliceIter<i64>` for the declared
    // `SliceIter<'a, T>`), so an empty argument list says nothing: the
    // DEFINITION's parameters do. Without this such a value had no origin at
    // all when its fields are raw pointers, and `next(&mut self) -> Option<&'a
    // T>` had no `'a` source to take its result from.
    // An enum's definition (the instance, else the base), when it has one.
    const lir_view::EnumView* enum_def_(TypeRef t) const {
        if (!t || t.kind() != LogosType::Kind::Enum) return nullptr;
        auto it = ts_.enum_by_name.end();
        if (!t.type_args().empty()) it = ts_.enum_by_name.find(Mono::enum_instance_name(t));
        if (it == ts_.enum_by_name.end()) it = ts_.enum_by_name.find(std::string(t.enum_name()));
        return it == ts_.enum_by_name.end() ? nullptr : &it->second;
    }
    // A struct's or enum's declared lifetime names ('-prefixed) and the types
    // its fields / payloads are declared with.
    bool adt_decl_(TypeRef t, std::vector<std::string>& lts, std::vector<TypeRef>& fts) const {
        auto norm = [](std::string_view s) { std::string q(s); if (!q.empty() && q[0] != '\'') q = "'" + q; return q; };
        if (t && t.kind() == LogosType::Kind::Enum) {
            const auto* ed = enum_def_(t);
            if (!ed) return false;
            for (auto n : ed->lifetime_params()) lts.push_back(norm(n));
            ed->each_variant([&](lir_view::EnumVariantView v) {
                v.each_payload_type(prog_.type_pool.impl(), [&](TypeRef pt) { fts.push_back(pt); });
            });
            return true;
        }
        if (!t || t.kind() != LogosType::Kind::Struct) return false;
        std::string want = concrete_struct_name(t);
        const lir_view::StructView* sd = nullptr;
        auto it = struct_def_find(ts_.struct_by_name, t, want);
        if (it != ts_.struct_by_name.end()) sd = &it->second;
        else if (auto it2 = struct_def_find(ts_.spec_by_name, t, want); it2 != ts_.spec_by_name.end()) sd = &it2->second;
        if (!sd) return false;
        for (auto n : sd->lifetime_params()) lts.push_back(norm(n));
        for (auto fd : sd->fields()) fts.push_back(fd.type(prog_.type_pool.impl()));
        return true;
    }
    size_t struct_lifetime_count(TypeRef t) const {
        size_t n = t.lifetime_args().size();
        if (!n && t.kind() == LogosType::Kind::Enum)
            if (const auto* ed = enum_def_(t)) return ed->lifetime_params().size();
        if (n || t.kind() != LogosType::Kind::Struct) return n;
        std::string want = concrete_struct_name(t);
        if (auto it = struct_def_find(ts_.struct_by_name, t, want); it != ts_.struct_by_name.end())
            return it->second.lifetime_params().size();
        if (auto it = struct_def_find(ts_.spec_by_name, t, want); it != ts_.spec_by_name.end())
            return it->second.lifetime_params().size();
        return 0;
    }
    // Whether a struct's `i`-th lifetime parameter is used ONLY covariantly by
    // its fields (`&'a T`, `&'a [T]`, a nested struct's covariant parameter),
    // and at least once. Such a region of a by-value parameter IS a
    // placeholder, exactly as a plain `&'a`'s is: `y: Ref<'c>` pushed into
    // `x: &mut Vec<Ref<'b>>` is "'c must outlive 'b" (#465). Anything else —
    // invariant, contravariant, a type argument's, a fn pointer's, unused —
    // keeps the no-claim answer below, which can miss but never refuse.
    bool struct_lt_covariant(TypeRef t, size_t i, int depth = 0) const {
        if (!t || depth > 8) return false;
        std::vector<std::string> lps;
        std::vector<TypeRef> fts;
        if (!adt_decl_(t, lps, fts) || i >= lps.size()) return false;
        auto norm = [](std::string_view s) {
            std::string q(s);
            if (!q.empty() && q[0] != '\'') q = "'" + q;
            return q;
        };
        const std::string name = lps[i];
        bool co = false, bad = false;
        std::function<void(TypeRef, bool, int)> walk = [&](TypeRef f, bool inv, int d) {
            if (!f || d > 16 || bad) return;
            using K = LogosType::Kind;
            switch (f.kind()) {
                case K::Ref: case K::MutRef:
                    if (norm(f.lifetime()) == name) { if (inv) bad = true; else co = true; }
                    walk(f.pointee(), inv || f.kind() == K::MutRef, d + 1);
                    return;
                case K::UnsizedDyn:   // the `+ 'b` bound; a trait's lifetime argument is invariant
                    if (norm(f.lifetime()) == name) { if (inv) bad = true; else co = true; }
                    for (auto& l : dyn_trait_lts(f)) if (norm(l) == name) bad = true;   // a trait's lifetime argument is invariant
                    return;
                case K::Ptr: walk(f.pointee(), inv || f.mut_ptr(), d + 1); return;
                case K::Array: case K::UnsizedSlice: walk(f.elem(), inv, d + 1); return;
                case K::Tuple: for (auto e : f.tuple_elems()) walk(e, inv, d + 1); return;
                case K::Struct: case K::ZonedStruct: case K::Enum: {
                    auto la = f.lifetime_args();
                    for (size_t j = 0; j < la.size(); ++j)
                        if (norm(la[j]) == name) {
                            if (inv || f.kind() == K::ZonedStruct || !struct_lt_covariant(f, j, depth + 1)) bad = true;
                            else co = true;
                        }
                    for (auto a : f.type_args()) {
                        bool saved = co; co = false;
                        walk(a, inv, d + 1);
                        if (co) bad = true;   // a type argument's variance is the ADT's: unknown here
                        co = saved;
                    }
                    return;
                }
                case K::FnPtr: case K::FnItem: case K::Closure: {
                    bool saved = co; co = false;
                    for (auto p : f.closure_params()) walk(p, inv, d + 1);
                    walk(f.closure_ret(), inv, d + 1);
                    if (co) bad = true;
                    co = saved;
                    return;
                }
                default: return;
            }
        };
        for (auto ft : fts) walk(ft, false, 0);
        return co && !bad;
    }
    // The three variance queries below recurse through nested struct
    // definitions; a recursive type (`T { c1: Option<Box<T<K,V>>>, c2: .. }`)
    // re-expanded every branch down to the depth cap, exponentially (#696).
    // Each answer is an OR over the answers it asks for, so the outermost
    // query computes the least fixpoint: a node is expanded once per round, a
    // node still in progress answers its previous round's value (first
    // `false`), and rounds repeat until no value changes. Every node settled
    // so is cached; nothing reached under the depth cap is.
    using VarianceKey = std::tuple<int, const uint8_t*, size_t>;
    mutable std::map<VarianceKey, bool> variance_done_, variance_val_;
    mutable std::set<VarianceKey> variance_round_, variance_open_;
    mutable bool variance_changed_ = false;
    mutable size_t variance_caps_ = 0;
    template <class F>
    bool variance_memo_(int q, TypeRef t, size_t i, int depth, bool at_cap, F&& compute) const {
        if (!t) return compute();
        if (depth > 8) { ++variance_caps_; return at_cap; }
        const VarianceKey key{q, t.addr(), i};
        if (auto it = variance_done_.find(key); it != variance_done_.end()) return it->second;
        auto node = [&]() -> bool {
            if (variance_round_.count(key) || variance_open_.count(key)) return variance_val_[key];
            variance_open_.insert(key);
            const bool r = compute();
            variance_open_.erase(key);
            variance_round_.insert(key);
            bool& v = variance_val_[key];
            if (r != v) { v = r; variance_changed_ = true; }
            return r;
        };
        if (!variance_open_.empty()) return node();
        const size_t caps = variance_caps_;
        bool r = false;
        do {
            variance_changed_ = false;
            variance_round_.clear();
            r = node();
        } while (variance_changed_);
        if (caps == variance_caps_)
            for (auto& [k, v] : variance_val_) variance_done_[k] = v;
        variance_val_.clear();
        variance_round_.clear();
        return r;
    }
    // Whether a struct's `i`-th lifetime parameter occurs in an INVARIANT
    // position of its fields: behind `&mut` / `*mut`, or as an invariant
    // parameter of a nested struct. `Outer<'a, 'b> { i: Inner<'a, 'b> }` with
    // `Inner { r: &'a mut Vec<B<'b>> }` fixes 'b exactly, so relating an
    // `Inner` into an `Outer` must tie 'b both ways — one way, what is later
    // pushed through `h.i.r` never reached `vs` (#465).
    bool struct_lt_invariant(TypeRef t, size_t i, int depth = 0) const {
        return variance_memo_(0, t, i, depth, false, [&] { return struct_lt_invariant_(t, i, depth); });
    }
    bool struct_lt_invariant_(TypeRef t, size_t i, int depth) const {
        if (!t) return false;
        std::vector<std::string> lps;
        std::vector<TypeRef> fts;
        if (!adt_decl_(t, lps, fts) || i >= lps.size()) return false;
        auto norm = [](std::string_view s) {
            std::string q(s);
            if (!q.empty() && q[0] != '\'') q = "'" + q;
            return q;
        };
        const std::string name = lps[i];
        bool hit = false;
        std::function<void(TypeRef, bool, int)> walk = [&](TypeRef f, bool inv, int d) {
            if (!f || d > 16 || hit) return;
            using K = LogosType::Kind;
            switch (f.kind()) {
                case K::Ref: case K::MutRef:
                    if (inv && norm(f.lifetime()) == name) hit = true;
                    walk(f.pointee(), inv || f.kind() == K::MutRef, d + 1);
                    return;
                case K::UnsizedDyn:
                    if (inv && norm(f.lifetime()) == name) hit = true;
                    for (auto& l : dyn_trait_lts(f)) if (norm(l) == name) hit = true;   // a trait's lifetime argument is invariant
                    return;
                case K::Ptr: walk(f.pointee(), inv || f.mut_ptr(), d + 1); return;
                case K::Array: case K::UnsizedSlice: walk(f.elem(), inv, d + 1); return;
                case K::Tuple: for (auto e : f.tuple_elems()) walk(e, inv, d + 1); return;
                case K::Struct: case K::ZonedStruct: case K::Enum: {
                    auto la = f.lifetime_args();
                    for (size_t j = 0; j < la.size(); ++j)
                        if (norm(la[j]) == name && (inv || struct_lt_invariant(f, j, depth + 1))) hit = true;
                    for (auto a : f.type_args()) walk(a, inv, d + 1);
                    return;
                }
                default: return;
            }
        };
        for (auto ft : fts) walk(ft, false, 0);
        return hit;
    }
    // Whether a struct's `i`-th TYPE parameter is used invariantly by its
    // definition: behind `&mut`, inside `UnsafeCell`, or as an invariant
    // argument of a nested struct. Read off the GENERIC definition when it is
    // still there (else the instance's fields, by type). `Cell<T> { v:
    // UnsafeCell<T> }` fixes T exactly, so `&Cell<&'y i64>` ties 'y both ways.
    // Whether an ENUM's `i`-th type parameter is known COVARIANT: every payload
    // occurrence sits directly, or under a tuple / array / slice / shared
    // reference (`Option<T>`, `Result<T, E>`). Any other position — behind
    // `&mut`, a fn pointer, a closure, a trait object, inside another ADT —
    // leaves the variance unknown (false). Read off the TEMPLATE; an instance
    // whose template is gone is unknown too.
    bool enum_tp_covariant(TypeRef t, size_t i) const {
        if (!t || t.kind() != LogosType::Kind::Enum) return false;
        auto it = ts_.enum_by_name.find(std::string(t.enum_name()));
        if (it == ts_.enum_by_name.end() || it->second.type_params_empty()) return false;
        std::string name;
        size_t k = 0;
        it->second.each_type_param([&](lir_view::EnumTParamView tp) { if (k++ == i) name = std::string(tp.name()); });
        if (name.empty()) return false;
        bool bad = false;
        std::function<void(TypeRef, bool, int)> walk = [&](TypeRef f, bool plain, int d) {
            if (!f || d > 16 || bad) return;
            using K = LogosType::Kind;
            switch (f.kind()) {
                case K::TypeVar: if (!plain && std::string_view(f.type_var_name()) == name) bad = true; return;
                case K::Ref: walk(f.pointee(), plain, d + 1); return;
                case K::Array: case K::UnsizedSlice: walk(f.elem(), plain, d + 1); return;
                case K::Tuple: for (auto e : f.tuple_elems()) walk(e, plain, d + 1); return;
                case K::MutRef: case K::Ptr: walk(f.pointee(), false, d + 1); return;
                case K::Struct: case K::ZonedStruct: case K::Enum:
                    for (auto a : f.type_args()) walk(a, false, d + 1);
                    return;
                case K::FnPtr: case K::Closure:
                    for (auto q : f.closure_params()) walk(q, false, d + 1);
                    walk(f.closure_ret(), false, d + 1);
                    return;
                case K::UnsizedDyn:
                    for (auto a : f.type_args()) walk(a, false, d + 1);
                    return;
                default: return;
            }
        };
        it->second.each_variant([&](lir_view::EnumVariantView v) {
            v.each_payload_type(prog_.type_pool.impl(), [&](TypeRef pt) { walk(pt, true, 0); });
        });
        return !bad;
    }
    bool struct_tp_invariant(TypeRef t, size_t i, int depth = 0) const {
        return variance_memo_(1, t, i, depth, false, [&] { return struct_tp_invariant_(t, i, depth); });
    }
    bool struct_tp_invariant_(TypeRef t, size_t i, int depth) const {
        if (!t || t.kind() != LogosType::Kind::Struct) return false;
        std::string base(t.struct_name());
        const lir_view::StructView* sd = nullptr;
        auto it = struct_def_find(ts_.struct_by_name, t, base);
        if (it != ts_.struct_by_name.end() && !it->second.type_params().empty()) sd = &it->second;
        // Post-mono only the INSTANCE may be left: its fields hold the
        // argument itself where the template held the parameter.
        TypeRef arg_ty;
        if (!sd) {
            auto ta = t.type_args();
            if (i >= ta.size()) return false;
            arg_ty = ta[i];
            auto it2 = struct_def_find(ts_.struct_by_name, t, concrete_struct_name(t));
            if (it2 == ts_.struct_by_name.end()) return false;
            sd = &it2->second;
        }
        std::string name;
        if (!arg_ty) {
            auto tps = sd->type_params();
            if (i >= tps.size()) return false;
            name = std::string(tps[i].name());
        }
        bool hit = false;
        std::function<void(TypeRef, bool, int)> walk = [&](TypeRef f, bool inv, int d) {
            if (!f || d > 16 || hit) return;
            using K = LogosType::Kind;
            if (arg_ty && inv && same_type_modulo_regions(f, arg_ty)) { hit = true; return; }
            switch (f.kind()) {
                case K::TypeVar: if (inv && !arg_ty && std::string_view(f.type_var_name()) == name) hit = true; return;
                case K::Ref: walk(f.pointee(), inv, d + 1); return;
                case K::MutRef: walk(f.pointee(), true, d + 1); return;
                // `*mut T` is invariant in T, `*const T` covariant, as in Rust
                // (Vec, Box, BTreeMap hold their buffers as `*const`, NonNull's spelling).
                case K::Ptr: walk(f.pointee(), inv || f.mut_ptr(), d + 1); return;
                case K::Array: case K::UnsizedSlice: walk(f.elem(), inv, d + 1); return;
                case K::Tuple: for (auto e : f.tuple_elems()) walk(e, inv, d + 1); return;
                case K::Struct: case K::ZonedStruct: case K::Enum: {
                    const bool cell = f.kind() == K::Struct && f.struct_name() == "UnsafeCell" && f.pkg_name() == "logos.lang.cell";
                    auto ta = f.type_args();
                    for (size_t j = 0; j < ta.size(); ++j)
                        walk(ta[j], inv || cell || (f.kind() == K::Struct && struct_tp_invariant(f, j, depth + 1)), d + 1);
                    return;
                }
                default: return;
            }
        };
        for (auto fd : sd->fields()) walk(fd.type(prog_.type_pool.impl()), false, 0);
        return hit;
    }
    // Whether a struct's `i`-th TYPE parameter appears under a fn pointer, a
    // closure or a trait object in its definition — where its variance may be
    // contravariant. Otherwise (not invariant either) it is covariant.
    bool struct_tp_fn_use(TypeRef t, size_t i, int depth = 0) const {
        return variance_memo_(2, t, i, depth, true, [&] { return struct_tp_fn_use_(t, i, depth); });
    }
    bool struct_tp_fn_use_(TypeRef t, size_t i, int depth) const {
        if (!t || t.kind() != LogosType::Kind::Struct) return true;
        auto ta = t.type_args();
        if (i >= ta.size()) return true;
        TypeRef arg_ty = ta[i];
        auto it2 = struct_def_find(ts_.struct_by_name, t, concrete_struct_name(t));
        if (it2 == ts_.struct_by_name.end()) return true;
        bool hit = false;
        std::function<void(TypeRef, bool, int)> walk = [&](TypeRef f, bool in_fn, int d) {
            if (!f || d > 16 || hit) return;
            using K = LogosType::Kind;
            if (in_fn && same_type_modulo_regions(f, arg_ty)) { hit = true; return; }
            switch (f.kind()) {
                case K::FnPtr: case K::FnItem: case K::Closure:
                    for (auto q : f.closure_params()) walk(q, true, d + 1);
                    walk(f.closure_ret(), true, d + 1);
                    return;
                case K::UnsizedDyn:
                    for (auto a : f.type_args()) walk(a, true, d + 1);
                    return;
                case K::Ref: case K::MutRef: case K::Ptr: walk(f.pointee(), in_fn, d + 1); return;
                case K::Array: case K::UnsizedSlice: walk(f.elem(), in_fn, d + 1); return;
                case K::Tuple: for (auto e : f.tuple_elems()) walk(e, in_fn, d + 1); return;
                case K::Struct: case K::ZonedStruct: case K::Enum: {
                    auto ta2 = f.type_args();
                    for (size_t j = 0; j < ta2.size(); ++j)
                        walk(ta2[j], in_fn || (f.kind() == K::Struct && struct_tp_fn_use(f, j, depth + 1)), d + 1);
                    return;
                }
                default: return;
            }
        };
        for (auto fd : it2->second.fields()) walk(fd.type(prog_.type_pool.impl()), false, 0);
        return hit;
    }
    std::set<std::string> visiting_;
    static std::string layout_key(TypeRef t) {
        return t.kind() == LogosType::Kind::Enum ? "enum " + Mono::enum_instance_name(t)
                                                 : concrete_struct_name(t);
    }
    std::optional<std::vector<std::pair<std::string, TypeRef>>> expanded_fields(TypeRef t) {
        if (!t || struct_lifetime_count(t)) return std::nullopt;
        if (t.kind() != LogosType::Kind::Struct && t.kind() != LogosType::Kind::Enum) return std::nullopt;
        for (auto& a : t.type_args()) { size_t n = 0; count_only(a, n); if (n) return std::nullopt; }
        if (visiting_.count(layout_key(t))) return std::nullopt;
        // An enum's hidden regions are its variants' payloads, one after
        // another (`Variant#i`), exactly as a struct's are its fields.
        return t.kind() == LogosType::Kind::Struct ? bir_struct_named_fields(t, prog_, ts_)
                                                   : bir_enum_named_payloads(t, prog_, ts_);
    }
    // [offset, count) of `field`'s origins inside the list walk_type gives `t`.
    std::optional<std::pair<size_t, size_t>> field_span(TypeRef t, std::string_view field, TypeRef* ftype) {
        auto ef = expanded_fields(t);
        if (!ef) return std::nullopt;
        visiting_.insert(layout_key(t));
        size_t off = 0;
        std::optional<std::pair<size_t, size_t>> out;
        for (auto& [fn, ft] : *ef) {
            size_t n = 0; count_only(ft, n);
            if (fn == field) { out = std::make_pair(off, n); if (ftype) *ftype = ft; break; }
            off += n;
        }
        visiting_.erase(layout_key(t));
        return out;
    }
    // ── exact field projection for a type that is NOT laid out from its fields
    // (it declares lifetimes, or its type arguments carry regions) ──
    // walk_type gives such a type [its lifetime params] ++ [each type
    // argument's regions]. A field's regions are found in that list by what
    // the field's type says: a written lifetime is the definition's lifetime
    // parameter of that name; a sub-type that IS one of the type arguments
    // (modulo regions) is that argument's slice. Anything the definition does
    // not pin down (an ambiguous argument, an enum's lifetime, a trait object)
    // gives no answer, and the caller keeps the whole list, inexactly.
    struct ParentLayout {
        std::vector<std::string> lifetimes;                  // names, in order
        std::vector<std::pair<TypeRef, std::pair<size_t, size_t>>> args;   // (arg, [off, n))
        // Set when the fields are read off the TEMPLATE (a generic type with no
        // instance): its type parameters' names, in order — a field's `T` is the
        // argument at T's index, whatever regions that argument has.
        std::vector<std::string> tparams;
    };
    std::optional<size_t> tparam_index_(const ParentLayout& pl, TypeRef x) const {
        if (pl.tparams.empty() || !x || x.kind() != LogosType::Kind::TypeVar) return std::nullopt;
        for (size_t i = 0; i < pl.tparams.size() && i < pl.args.size(); ++i)
            if (pl.tparams[i] == x.type_var_name()) return i;
        return std::nullopt;
    }
    bool names_tparam_(const ParentLayout& pl, TypeRef x, int d = 0) const {
        if (pl.tparams.empty() || !x || d > 12) return false;
        if (x.kind() == LogosType::Kind::TypeVar) return tparam_index_(pl, x).has_value();
        if (x.pointee() && names_tparam_(pl, x.pointee(), d + 1)) return true;
        if (x.elem() && names_tparam_(pl, x.elem(), d + 1)) return true;
        for (auto a : x.type_args()) if (names_tparam_(pl, a, d + 1)) return true;
        if (x.kind() == LogosType::Kind::Tuple) for (auto e : x.tuple_elems()) if (names_tparam_(pl, e, d + 1)) return true;
        return false;
    }
    // The number of regions template field type `ft` has at the parent's arguments
    // (walk_type's count of the substituted type).
    size_t mapped_count_(const ParentLayout& pl, TypeRef ft, int d = 0) {
        size_t n = 0;
        if (!names_tparam_(pl, ft) || d > 12) { count_only(ft, n); return n; }
        if (auto i = tparam_index_(pl, ft)) return pl.args[*i].second.second;
        // An element type (`[T; N]`, `&[T]`, `*const [T]`): the outer form's own regions, walk_type's count of
        // it less its element's, then the element at the arguments.
        if (ft.elem()) {
            size_t whole = 0, elem = 0;
            count_only(ft, whole);
            count_only(ft.elem(), elem);
            return (whole >= elem ? whole - elem : 0) + mapped_count_(pl, ft.elem(), d + 1);
        }
        switch (ft.kind()) {
            case LogosType::Kind::Ref: case LogosType::Kind::MutRef: return 1 + mapped_count_(pl, ft.pointee(), d + 1);
            case LogosType::Kind::Tuple: for (auto& e : ft.tuple_elems()) n += mapped_count_(pl, e, d + 1); return n;
            case LogosType::Kind::Struct: case LogosType::Kind::Enum: {
                size_t args = 0;
                for (auto& a : ft.type_args()) args += mapped_count_(pl, a, d + 1);
                const size_t lts = struct_lifetime_count(ft);
                if (!lts && !args) { count_only(ft, n); return n; }   // laid out from its fields, as the template is
                return lts + args;
            }
            default: count_only(ft, n); return n;
        }
    }
    std::optional<ParentLayout> parent_layout(TypeRef t) {
        if (!t || (t.kind() != LogosType::Kind::Struct && t.kind() != LogosType::Kind::Enum)) return std::nullopt;
        ParentLayout pl;
        size_t nl = struct_lifetime_count(t);
        if (nl && t.kind() == LogosType::Kind::Enum) {
            std::vector<TypeRef> fts_;
            if (!adt_decl_(t, pl.lifetimes, fts_) || pl.lifetimes.size() != nl) return std::nullopt;
        } else if (nl) {
            std::string want = concrete_struct_name(t);
            auto names = [&](lir_view::StructView sd) { for (auto n : sd.lifetime_params()) { std::string q(n); if (!q.empty() && q[0] != '\'') q = "'" + q; pl.lifetimes.push_back(q); } };
            if (auto it = struct_def_find(ts_.struct_by_name, t, want); it != ts_.struct_by_name.end()) names(it->second);
            else if (auto it2 = struct_def_find(ts_.spec_by_name, t, want); it2 != ts_.spec_by_name.end()) names(it2->second);
            // A generic type with no instance — a template's view in a generic body
            // (`S<'a, 'b, T>`, `S<'a, 'b, N>`): the template names the same lifetimes.
            else if (!t.type_args().empty())
                if (auto it3 = struct_def_find(ts_.struct_by_name, t, std::string(t.struct_name())); it3 != ts_.struct_by_name.end())
                    names(it3->second);
            if (pl.lifetimes.size() != nl) return std::nullopt;
        }
        size_t off = nl;
        for (auto& a : t.type_args()) {
            size_t n = 0; count_only(a, n);
            pl.args.emplace_back(a, std::make_pair(off, n));
            off += n;
        }
        return pl;
    }
    // A field slot that is no region of the parent's but 'static itself.
    static constexpr size_t kStaticSlot = SIZE_MAX;
    std::optional<uint32_t> static_origin_() const {
        auto st = named_origin_.find("'static");
        if (st == named_origin_.end()) return std::nullopt;
        return st->second;
    }
    bool map_field_type(const ParentLayout& pl, TypeRef ft, std::vector<size_t>& out, int depth = 0) {
        if (!ft || depth > 12) return !ft;
        const size_t need = mapped_count_(pl, ft);
        if (!need) return true;
        // A template's field naming a type parameter: that argument's regions.
        if (auto i = tparam_index_(pl, ft)) {
            for (size_t k = 0; k < pl.args[*i].second.second; ++k) out.push_back(pl.args[*i].second.first + k);
            return true;
        }
        // Is this sub-type one of the type arguments? (An instance's field: the
        // argument substituted in. Not asked of a template's, whose parameters
        // are named.)
        const std::pair<size_t, size_t>* hit = nullptr;
        if (pl.tparams.empty())
            for (auto& [a, span] : pl.args)
                if (span.second == need && same_type_modulo_regions(ft, a)) {
                    if (hit) return false;   // two arguments of one type: which one is not recoverable
                    hit = &span;
                }
        if (hit) { for (size_t k = 0; k < hit->second; ++k) out.push_back(hit->first + k); return true; }
        auto by_name = [&](std::string lt) -> bool {
            if (!lt.empty() && lt[0] != '\'') lt = "'" + lt;
            if (lt == "'static") { out.push_back(kStaticSlot); return true; }
            for (size_t i = 0; i < pl.lifetimes.size(); ++i)
                if (pl.lifetimes[i] == lt) { out.push_back(i); return true; }
            return false;
        };
        switch (ft.kind()) {
            // An OWNING object's one region is its bound: the written `+ 'a`, else
            // rustc's default for a box, 'static — never the struct's lifetime.
            case LogosType::Kind::UnsizedDyn: {   // `Box<dyn Tr>`'s object, then the trait's lifetimes
                if (std::string lt(ft.lifetime()); !lt.empty() && lt != "'_") { if (!by_name(lt)) return false; }
                else out.push_back(kStaticSlot);
                for (auto& l : dyn_trait_lts(ft)) if (!by_name(l)) return false;
                return true;
            }
            case LogosType::Kind::Ref: case LogosType::Kind::MutRef:
                if (TypeRef o = dyn_pointee_of(ft)) {
                    // `&'s (dyn Tr<'a> + 'b)`: the borrow, the bound (`+ 'b`, else rustc's
                    // default, the borrow's), then the trait's lifetimes — walk_type's order.
                    std::string lt(ft.lifetime());
                    if (lt.empty() || lt == "'_") return false;
                    std::string ob(o.lifetime());
                    if (ob.empty()) ob = lt;
                    if (!by_name(lt) || !by_name(ob)) return false;
                    for (auto& l : dyn_trait_lts(o)) if (!by_name(l)) return false;
                    return true;
                }
                return by_name(std::string(ft.lifetime())) && map_field_type(pl, ft.pointee(), out, depth + 1);
            case LogosType::Kind::Array: case LogosType::Kind::UnsizedSlice: case LogosType::Kind::Str:
                return map_field_type(pl, ft.elem(), out, depth + 1);
            case LogosType::Kind::Tuple:
                for (auto& e : ft.tuple_elems()) if (!map_field_type(pl, e, out, depth + 1)) return false;
                return true;
            case LogosType::Kind::Struct: case LogosType::Kind::Enum: {
                auto lts = ft.lifetime_args();
                if (lts.size() != struct_lifetime_count(ft)) return false;
                for (auto& lt : lts) if (!by_name(std::string(lt))) return false;
                size_t before = out.size();
                for (auto& a : ft.type_args()) if (!map_field_type(pl, a, out, depth + 1)) return false;
                return out.size() - before + lts.size() == need;   // no hidden-region layout here
            }
            default:
                return false;
        }
    }
    // The indices, in `t`'s own region list, of the regions of field `field`.
    std::optional<std::vector<size_t>> field_slots(TypeRef t, std::string_view field, TypeRef* ftype) {
        if (auto span = field_span(t, field, ftype)) {
            std::vector<size_t> v;
            for (size_t k = 0; k < span->second; ++k) v.push_back(span->first + k);
            return v;
        }
        auto pl = parent_layout(t);
        auto fields = !pl ? std::nullopt
                    : t.kind() == LogosType::Kind::Struct ? bir_struct_named_fields(t, prog_, ts_)
                                                          : bir_enum_named_payloads(t, prog_, ts_);
        // A generic struct with no instance (a template's view in a generic body,
        // `S<'a, 'b, T>`, `S<'a, &'b [char; N]>`): the TEMPLATE's fields, read in
        // the template's own terms — its lifetimes by name (parent_layout named
        // them from the template), its type parameters as the arguments.
        if (pl && !fields && t.kind() == LogosType::Kind::Struct && !t.type_args().empty())
            if (auto it = struct_def_find(ts_.struct_by_name, t, std::string(t.struct_name())); it != ts_.struct_by_name.end()) {
                for (auto& tp : it->second.type_params()) pl->tparams.emplace_back(tp.name());
                if (pl->tparams.size() != pl->args.size()) return std::nullopt;
                for (auto& f : it->second.fields()) {
                    if (f.name() != field) continue;
                    TypeRef ft = f.type(prog_.type_pool.impl());
                    std::vector<size_t> v;
                    if (!map_field_type(*pl, ft, v) || v.size() != mapped_count_(*pl, ft)) return std::nullopt;
                    // The field's type for a further projection: the argument itself, or
                    // the template's when it names no parameter (then the two agree).
                    if (ftype) {
                        if (auto i = tparam_index_(*pl, ft)) *ftype = t.type_args()[*i];
                        else *ftype = names_tparam_(*pl, ft) ? TypeRef{} : ft;
                    }
                    return v;
                }
                return std::nullopt;
            }
        if (!fields) {
            if (std::getenv("LOGOS_BIR_LABELS") && t && (t.kind() == LogosType::Kind::Struct || t.kind() == LogosType::Kind::Enum))
            {
                std::fprintf(stderr, "[field-nodef] %s . %.*s layout=%d want=%s\n", type_str(t).c_str(), (int)field.size(),
                             field.data(), (int)bool(pl),
                             t.kind() == LogosType::Kind::Enum ? Mono::enum_instance_name(t).c_str() : concrete_struct_name(t).c_str());
            }
            return std::nullopt;
        }
        for (auto& [fn, ft] : *fields) {
            if (fn != field) continue;
            std::vector<size_t> v;
            if (!map_field_type(*pl, ft, v)) {
                if (std::getenv("LOGOS_BIR_LABELS"))
                    std::fprintf(stderr, "[field-miss] %s . %.*s : %s\n", type_str(t).c_str(), (int)field.size(),
                                 field.data(), type_str(ft).c_str());
                return std::nullopt;
            }
            size_t need = 0; count_only(ft, need);
            if (v.size() != need) return std::nullopt;
            if (ftype) *ftype = ft;
            return v;
        }
        return std::nullopt;
    }
    const OList& local_origins(bir::LocalId l) {
        auto it = local_os_.find(l);
        if (it != local_os_.end()) return it->second;
        OList o;
        if (b_.locals[l].synth_ref) {
            o.os.push_back(fresh_origin()); o.inv.push_back(false);
            // What a synthesised `&mut` points at is invariant, exactly as
            // behind a typed `&mut T`; it was covariant, so a `v.push(x)`
            // through the autoref never tied `x`'s region to `v`'s.
            // A `&mut dyn Tr` autoref's bound shortens, as walk_type's `&mut (dyn Tr + 'b)` does.
            const TypeRef sp = b_.locals[l].synth_pointee;
            walk_type(sp, b_.locals[l].synth_mut && !(sp && sp.kind() == LogosType::Kind::UnsizedDyn), o);
        } else {
            walk_type(b_.locals[l].type, false, o);
        }
        return local_os_.emplace(l, std::move(o)).first->second;
    }
    // Origins of the value at `p`: exact through derefs of references,
    // tuple fields and array elements; the whole root list otherwise.
    OList place_origins(const bir::Place& p) {
        OList cur = local_origins(p.local);
        TypeRef t = b_.locals[p.local].type;
        size_t start = 0;
        if (b_.locals[p.local].synth_ref && !p.proj.empty() && p.proj[0].k == bir::Proj::K::Deref) {
            cur.os.erase(cur.os.begin()); cur.inv.erase(cur.inv.begin());
            t = b_.locals[p.local].synth_pointee;
            start = 1;
        }
        // The place `*s` of a slice reference is the unsized `[T]`: its origins are T's, and only an Index
        // projects it (to a T). Kept exact, `(*r)[i]` of `r: &[&S<dyn Tr>]` relates `&S`'s two regions one
        // to one; inexact, every region of the element reached every region of the destination.
        for (size_t pi = start; pi < p.proj.size(); ++pi) {
            const auto& pj = p.proj[pi];
            if (!cur.exact || !t) { cur.exact = false; continue; }
            if (is_len_pointee(t) && pj.k != bir::Proj::K::Index) {
                cur.exact = false; t = TypeRef{}; continue;
            }
            if (pj.k == bir::Proj::K::Deref) {
                auto k = t.kind();
                if (k == LogosType::Kind::Ref || k == LogosType::Kind::MutRef) {
                    cur.os.erase(cur.os.begin()); cur.inv.erase(cur.inv.begin());
                    t = t.pointee();
                    // The PLACE `*r` has the pointee's own variance. Invariance
                    // is a fact about relating two `&mut T`s; a value stored
                    // into `*x` (`*x = *y` with `x: &mut &'a i64`, `y: &mut &'b
                    // i64`, `'b: 'a`) flows one way, and carrying the `&mut`'s
                    // flag onto the place tied `'a` back into `'b`.
                    OList own;
                    walk_scratch_(t, own);
                    if (own.inv.size() == cur.inv.size()) cur.inv = own.inv;
                } else if (is_box(t) && !t.type_args().empty()) {
                    t = t.type_args()[0];   // Box<T>'s regions ARE T's
                } else if (k == LogosType::Kind::Ptr) {
                    cur = {}; cur.exact = true; t = t.pointee();   // raw: untracked
                    OList fresh; walk_type(t, false, fresh);         // unconstrained
                    cur = fresh;
                } else { cur.exact = false; }
            } else if (pj.k == bir::Proj::K::Index) {
                if (t.kind() == LogosType::Kind::Array || is_len_pointee(t)) t = t.elem();
                else cur.exact = false;
            } else {   // Field
                if (t.kind() == LogosType::Kind::Tuple) {
                    auto elems = t.tuple_elems();
                    uint32_t i = 0;
                    bool num = !pj.field.empty();
                    for (char c : pj.field) { if (c < '0' || c > '9') num = false; else i = i * 10 + uint32_t(c - '0'); }
                    if (!num || i >= elems.size()) { cur.exact = false; continue; }
                    size_t off = 0;
                    for (uint32_t k = 0; k < i; ++k) { OList tmp; walk_scratch_(elems[k], tmp); off += tmp.os.size(); }
                    OList me; walk_scratch_(elems[i], me);
                    OList sub;
                    for (size_t k = 0; k < me.os.size() && off + k < cur.os.size(); ++k) {
                        sub.os.push_back(cur.os[off + k]); sub.inv.push_back(cur.inv[off + k]);
                    }
                    cur = sub;
                    t = elems[i];
                } else {
                    // A hidden-region struct's field has its own slice of the
                    // list; anything else (declared lifetimes, enum payload)
                    // reads the whole list.
                    TypeRef ft;
                    size_t total = 0; count_only(t, total);
                    auto slots = field_slots(t, pj.field, &ft);
                    bool ok = slots && total == cur.os.size();
                    if (ok) for (size_t ix : *slots) if (ix == kStaticSlot ? !static_origin_() : ix >= cur.os.size()) ok = false;
                    if (ok) {
                        OList sub;
                        for (size_t ix : *slots) {
                            if (ix == kStaticSlot) { sub.os.push_back(*static_origin_()); sub.inv.push_back(0); continue; }
                            sub.os.push_back(cur.os[ix]); sub.inv.push_back(cur.inv[ix]);
                        }
                        cur = sub;
                        t = ft;
                    } else {
                        cur.exact = false;
                    }
                }
            }
        }
        return cur;
    }
    // The type of the place `p`, or null where a projection leaves the types
    // this walk knows. `declared_only`: null unless a DECLARED type is reached
    // — a struct field's, or a `let` whose written annotation names a lifetime
    // (`let x: &'static str`). An unannotated local's type is inferred, and
    // its regions (`SplitPat<'static, char>`, a literal's `&'static str`) are
    // not claims.
    TypeRef place_type(const bir::Place& p, bool declared_only = false) {
        bool declared = b_.locals[p.local].kind == bir::LocalKind::User && b_.locals[p.local].annot_lifetime;
        const bool synth = b_.locals[p.local].synth_ref;
        TypeRef t = synth ? TypeRef{} : TypeRef(b_.locals[p.local].type);
        for (size_t pi = 0; pi < p.proj.size(); ++pi) {
            const auto& pj = p.proj[pi];
            if (synth && pi == 0 && pj.k == bir::Proj::K::Deref) { t = b_.locals[p.local].synth_pointee; continue; }
            if (!t) return {};
            const auto k = t.kind();
            if (pj.k == bir::Proj::K::Deref)
                t = k == LogosType::Kind::Ref || k == LogosType::Kind::MutRef || k == LogosType::Kind::Ptr ? t.pointee()
                    : is_box(t) && !t.type_args().empty() ? t.type_args()[0] : TypeRef{};
            else if (pj.k == bir::Proj::K::Index)
                t = k == LogosType::Kind::Array || is_len_pointee(t) ? t.elem() : TypeRef{};
            else if (k == LogosType::Kind::Tuple) {
                auto elems = t.tuple_elems();
                size_t i = 0; bool num = !pj.field.empty();
                for (char c : pj.field) { if (c < '0' || c > '9') num = false; else i = i * 10 + size_t(c - '0'); }
                t = num && i < elems.size() ? elems[i] : TypeRef{};
            } else { t = k == LogosType::Kind::Struct ? field_type_(t, pj.field) : TypeRef{}; declared = true; }
        }
        return declared || !declared_only ? t : TypeRef{};
    }
    // Two types that differ at most in their regions: the unit a value is
    // stored as (`T` in `Vec<T>`) whatever regions the two spellings carry.
    static bool same_type_modulo_regions(TypeRef a, TypeRef b, int depth = 0) {
        if (!a || !b || depth > 16) return a == b;
        if (a.kind() != b.kind()) return false;
        using K = LogosType::Kind;
        switch (a.kind()) {
            case K::Ref: case K::MutRef:
                return same_type_modulo_regions(a.pointee(), b.pointee(), depth + 1);
            case K::UnsizedSlice:
                return same_type_modulo_regions(a.elem(), b.elem(), depth + 1);
            case K::Array:
                return a.arr_size() == b.arr_size() && same_type_modulo_regions(a.elem(), b.elem(), depth + 1);
            case K::Tuple: {
                auto ea = a.tuple_elems(), eb = b.tuple_elems();
                if (ea.size() != eb.size()) return false;
                for (size_t i = 0; i < ea.size(); ++i)
                    if (!same_type_modulo_regions(ea[i], eb[i], depth + 1)) return false;
                return true;
            }
            case K::Struct: case K::ZonedStruct: case K::Enum: case K::UnsizedDyn: {
                if (a.kind() == K::Enum ? a.enum_name() != b.enum_name()
                    : a.kind() == K::UnsizedDyn ? a.trait_name() != b.trait_name()
                    : a.struct_name() != b.struct_name()) return false;
                if (a.pkg_name() != b.pkg_name()) return false;
                auto ta = a.type_args(), tb = b.type_args();
                if (ta.size() != tb.size()) return false;
                for (size_t i = 0; i < ta.size(); ++i)
                    if (!same_type_modulo_regions(ta[i], tb[i], depth + 1)) return false;
                return true;
            }
            default:
                return types_equal(a, b);
        }
    }
    // Out-parameter store: argument `src` (of type `st`) is stored behind a
    // `&mut` whose pointee is `pointee` (origins `into`). When the pointee is a
    // generic container one of whose type arguments IS the value's type (a
    // `Vec<T>` receiving a `T`), the value's origins land PAIRWISE on that
    // argument's origins, invariant (behind `&mut`). Returns false when the
    // pointee has no such argument; the caller then relates every-to-every.
    bool relate_into_type_arg(const OList& src, TypeRef st, const OList& into,
                              TypeRef pointee, uint32_t p) {
        if (!pointee || !st || !src.exact || !into.exact) return false;
        auto k = pointee.kind();
        if (k != LogosType::Kind::Struct && k != LogosType::Kind::ZonedStruct &&
            k != LogosType::Kind::Enum)
            return false;
        size_t off = pointee.lifetime_args().size();
        for (auto& ta : pointee.type_args()) {
            OList tmp; walk_scratch_(ta, tmp);
            size_t n = tmp.os.size();
            if (same_type_modulo_regions(ta, st) && n == src.os.size() && off + n <= into.os.size()) {
                for (size_t i = 0; i < n; ++i) {
                    subset(src.os[i], into.os[off + i], p);
                    subset(into.os[off + i], src.os[i], p);
                }
                return true;
            }
            off += n;
        }
        return false;
    }
    // Loans in `src` flow into `dst` at point p. Pairwise when both shapes
    // are known and agree; every-to-every otherwise.
    // The slice of `dst` that operand `i` of a struct or tuple literal
    // initialises, when the destination's regions are laid out per field.
    std::optional<OList> aggregate_slot(const bir::Stmt& s, size_t i, const OList& dst) {
        if (s.rv.k != bir::Rvalue::K::Aggregate || !s.dest.proj.empty() || !dst.exact) return std::nullopt;
        TypeRef t = b_.locals[s.dest.local].type;
        if (!t) return std::nullopt;
        size_t total = 0; count_only(t, total);
        if (total != dst.os.size()) return std::nullopt;
        std::optional<std::pair<size_t, size_t>> span;
        std::optional<std::vector<size_t>> slots;
        TypeRef slot_ft;
        if (t.kind() == LogosType::Kind::Struct && i < s.rv.field_names.size())
            slots = field_slots(t, s.rv.field_names[i], &slot_ft);
        else if (t.kind() == LogosType::Kind::Enum && s.rv.what != "tuple" && s.rv.what != "array" &&
                 s.rv.what != "slice")
            slots = field_slots(t, s.rv.what + "#" + std::to_string(i), &slot_ft);
        if (slots) {
            OList sub;
            for (size_t ix : *slots) {
                if (ix == kStaticSlot) {
                    if (!static_origin_()) return std::nullopt;
                    sub.os.push_back(*static_origin_()); sub.inv.push_back(0);
                    continue;
                }
                if (ix >= dst.os.size()) return std::nullopt;
                sub.os.push_back(dst.os[ix]); sub.inv.push_back(dst.inv[ix]);
            }
            // THE VALUE MEETS THE FIELD AT THE FIELD'S OWN VARIANCE: `C { r }`
            // with `r: &'b i64` for `r: &'a i64` coerces (`'b: 'a`) even when
            // `C<'a>` is invariant in `'a` elsewhere (`*mut &'a i64`).
            if (slot_ft) {
                OList own;
                walk_scratch_(slot_ft, own);
                if (own.inv.size() == sub.inv.size()) sub.inv = own.inv;
            }
            return sub;
        }
        if (t.kind() == LogosType::Kind::Struct || t.kind() == LogosType::Kind::Enum) {
            return std::nullopt;
        } else if (t.kind() == LogosType::Kind::Array && s.rv.what == "array") {
            span = std::make_pair(size_t(0), total);   // every element has the element type's list
        } else if (t.kind() == LogosType::Kind::Closure && t.closure_literal_id()) {
            // A closure literal's captures are its elements, by capture order (walk_type): capture i's
            // operand meets only its own slot, as a tuple's element does.
            auto caps = t.closure_captures();
            if (i >= caps.size() || caps.size() != s.rv.ops.size()) return std::nullopt;
            size_t off = 0;
            for (size_t k = 0; k < i; ++k) { size_t n = 0; count_only(caps[k], n); off += n; }
            size_t n = 0; count_only(caps[i], n);
            span = std::make_pair(off, n);
        } else if (t.kind() == LogosType::Kind::Tuple && s.rv.what == "tuple") {
            auto elems = t.tuple_elems();
            if (i >= elems.size()) return std::nullopt;
            size_t off = 0;
            for (size_t k = 0; k < i; ++k) { size_t n = 0; count_only(elems[k], n); off += n; }
            size_t n = 0; count_only(elems[i], n);
            span = std::make_pair(off, n);
        }
        if (!span || span->first + span->second > dst.os.size()) return std::nullopt;
        OList sub;
        for (size_t k = 0; k < span->second; ++k) {
            sub.os.push_back(dst.os[span->first + k]); sub.inv.push_back(dst.inv[span->first + k]);
        }
        return sub;
    }
    void relate(const OList& src, const OList& dst, uint32_t p) {
        if (src.exact && dst.exact && src.os.size() == dst.os.size()) {
            for (size_t i = 0; i < src.os.size(); ++i) {
                const bool inv = dst.inv[i] == 1 || src.inv[i] == 1;
                const bool contra = !inv && (dst.inv[i] == 2 || src.inv[i] == 2);
                if (!contra) subset(src.os[i], dst.os[i], p);
                if (inv || contra) subset(dst.os[i], src.os[i], p);
            }
            return;
        }
        for (uint32_t a : src.os) for (uint32_t d : dst.os) subset(a, d, p);
    }
    void subset(uint32_t a, uint32_t d, uint32_t p) {
        if (a == d) return;
        row("subset_base", {o(a), o(d), pt(p)});
        if (b_.is_closure) edges_.emplace_back(a, d);
    }
    std::vector<std::pair<uint32_t, uint32_t>> edges_;   // a closure body's subset edges (ClosureRetPos)
public:
    // ClosureRetPos of this closure body (after emit); ret_n 0 when it returns no region.
    ClosureRetPos closure_ret_positions() {
        ClosureRetPos out;
        if (!b_.is_closure) return out;
        const OList& ro = local_origins(0);
        out.ret_n = ro.os.size();
        if (!out.ret_n) return out;
        std::map<uint32_t, std::vector<uint32_t>> adj;
        for (auto [a, d] : edges_) adj[a].push_back(d);
        for (auto [a, u] : point_ties_) { adj[a].push_back(u); adj[u].push_back(a); }
        std::map<uint32_t, uint32_t> at;
        for (uint32_t k = 0; k < ro.os.size(); ++k) at.emplace(ro.os[k], k);
        auto reach = [&](const std::vector<uint32_t>& seeds) {
            std::set<uint32_t> seen(seeds.begin(), seeds.end()), hit;
            std::vector<uint32_t> work(seeds.begin(), seeds.end());
            while (!work.empty()) {
                uint32_t x = work.back(); work.pop_back();
                if (auto it = at.find(x); it != at.end()) hit.insert(it->second);
                if (auto it = adj.find(x); it != adj.end())
                    for (uint32_t y : it->second) if (seen.insert(y).second) work.push_back(y);
            }
            return std::vector<uint32_t>(hit.begin(), hit.end());
        };
        for (bir::LocalId l = 1; l <= b_.n_captures && l < b_.locals.size(); ++l) {
            ClosureRetPos::Cap c;
            std::vector<uint32_t> seeds;
            for (const Loan& L : loans_) if (L.place.local == l) seeds.push_back(L.origin);
            c.loans = reach(seeds);
            for (uint32_t oo : local_origins(l).os) c.pos.push_back(reach({oo}));
            out.caps.push_back(std::move(c));
        }
        return out;
    }
private:
    // A local region EQUAL to a universal one, at every point. Only the points
    // where the local is written or read can change what either holds (a
    // subset or a loan names it there); elsewhere the tie adds nothing the
    // universal, live throughout, does not already carry. Every point was
    // points x ties rows, and the closure squared it (`emit_circuit_m`: 2.2M
    // rows, bad_alloc).
    std::vector<std::pair<uint32_t, uint32_t>> point_ties_;   // (local, universal)
    void point_ties(uint32_t entry) {
        if (point_ties_.empty()) return;
        std::set<uint32_t> local;
        for (auto& [a, u] : point_ties_) local.insert(a);
        std::map<uint32_t, std::set<uint32_t>> at;
        auto num = [](const std::string& s) { return uint32_t(std::stoul(s.substr(1))); };
        for (auto& [rel, vs] : rows_) {
            if (rel == "subset_base") {
                for (int c = 0; c < 2; ++c)
                    if (uint32_t x = num(vs[c]); local.count(x)) at[x].insert(num(vs[2]));
            } else if (rel == "loan_issued_at") {
                if (uint32_t x = num(vs[0]); local.count(x)) at[x].insert(num(vs[2]));
            }
        }
        for (auto& [a, u] : point_ties_) {
            std::set<uint32_t> ps = at[a];
            ps.insert(entry);
            for (uint32_t p : ps) {
                subset(a, u, p);
                subset(u, a, p);
            }
        }
    }

    // ── fn-pointer generality ──
    // A fn pointer's regions are BOUND (elided, `for<'x>`) or FREE (a
    // lifetime parameter of the function, `'static`). Free ones are
    // placeholders, so relating two fn-pointer types is decided by the
    // signature alone, as rustc's MIR typeck decides it: a free region where
    // the target binds one is "one type is more general than the other"
    // (`fn(&'a i64)` is not a `for<'x> fn(&'x i64)`), and two free ones need
    // the declared outlives at the position's variance. Outside fn pointers
    // regions are origins; this walk only finds the fn pointers.
    bool lt_free_(const std::string& l) const {
        return l == "'static" || b_.lifetime_params.count(l) || b_.impl_lifetime_params.count(l) ||
               lt_is_impl_anon(l);
    }
    bool lt_known_outlives_(const std::string& a, const std::string& b) const {
        if (a == b || a == "'static") return true;
        std::set<std::string> seen{a};
        std::vector<std::string> work{a};
        while (!work.empty()) {
            std::string x = work.back(); work.pop_back();
            for (auto& [lo, sh] : b_.outlives)
                if (lo == x && seen.insert(sh).second) { if (sh == b) return true; work.push_back(sh); }
        }
        return false;
    }
    // Relating a source to a target type that holds fn pointers. Inside a fn
    // pointer each region is a node: the source's bound regions (all of a fn
    // ITEM's) are instantiated, an inference variable each; the target's are
    // placeholders, any region at all; free ones (the function's, 'static) are
    // themselves, and a callee's (`wild`) are instantiated per call. Each
    // reference position adds the outlives its variance asks (co `src: dst`,
    // contra `dst: src`); every outlives between two non-variables that the
    // edges imply must hold, as rustc's higher-ranked subtyping decides it.
    struct FnGen {
        std::map<std::string, uint32_t> id;
        std::vector<std::string> name;      // "?.." variable, "!.." placeholder, else free
        std::vector<std::vector<uint32_t>> out;
        std::string el_s, el_d;             // what an ELIDED region names at this fn-pointer level ("" fresh)
        uint32_t node(const std::string& n) {
            auto [it, fresh] = id.emplace(n, uint32_t(name.size()));
            if (fresh) { name.push_back(n); out.emplace_back(); }
            return it->second;
        }
    };
    // pol: 0 co, 2 contra, 1 inv. `src_inst`: the source is a callee's
    // signature, every region of it but 'static instantiated.
    void fnptr_generality(TypeRef src, TypeRef dst, uint8_t pol, bool in_fn,
                          const std::set<std::string>& dst_free_names, bool wild,
                          uint32_t line, TypeRef src_top, TypeRef dst_top, bool src_inst = false, int depth = 0) {
        FnGen g;
        bool src_item = src_inst;
        fnptr_walk_(g, src, dst, pol, in_fn, src_item, dst_free_names, wild, depth);
        fnptr_report_(g, line, dst_top, src_top);
    }
    void fnptr_report_(const FnGen& g, uint32_t line, TypeRef dst_top, TypeRef src_top, std::string src_str = {}) {
        if (src_str.empty()) src_str = type_str(src_top);
        std::set<std::string> said;
        for (uint32_t a = 0; a < g.name.size(); ++a) {
            if (g.name[a][0] == '?') continue;
            std::vector<bool> seen(g.name.size());
            std::vector<uint32_t> work{a};
            while (!work.empty()) {
                uint32_t x = work.back(); work.pop_back();
                for (uint32_t y : g.out[x]) {
                    if (seen[y]) continue;
                    seen[y] = true;
                    work.push_back(y);
                    const std::string &la = g.name[a], &lb = g.name[y];
                    if (lb[0] == '?' || la == lb || la == "'static") continue;
                    std::string msg = la[0] == '!' || lb[0] == '!'
                        ? std::format("one type is more general than the other: expected `{}`, found `{}` (line {})",
                                      type_str(dst_top), src_str, line)
                        : lt_known_outlives_(la, lb) ? std::string()
                        : std::format("lifetime may not live long enough: consider adding the bound `{}: {}` (line {})",
                                      la, lb, line);
                    if (!msg.empty() && said.insert(msg).second) fnptr_errors_.emplace_back(line, msg);
                }
            }
        }
    }
    void fnptr_walk_(FnGen& g, TypeRef src, TypeRef dst, uint8_t pol, bool in_fn, bool src_item,
                     const std::set<std::string>& dst_free_names, bool wild, int depth) {
        using K = LogosType::Kind;
        if (!src || !dst || depth > 16) return;
        if (src.kind() == K::FnItem && dst.kind() == K::FnPtr) src_item = true;
        else if (!(src.kind() == dst.kind() || (src.kind() == K::Closure && dst.kind() == K::FnPtr))) return;
        auto q = [](std::string_view n) { std::string r(n); if (!r.empty() && r[0] != '\'') r = "'" + r; return r; };
        auto flip = [](uint8_t p) -> uint8_t { return p == 0 ? 2 : p == 2 ? 0 : 1; };
        auto rec = [&](TypeRef a, TypeRef b, uint8_t p, bool f) {
            fnptr_walk_(g, a, b, p, f, src_item, dst_free_names, wild, depth + 1);
        };
        // The outlives a region position asks, as nodes of the graph.
        auto edge = [&](std::string ls, std::string ld, uint8_t p) {
            ls = q(ls), ld = q(ld);
            if (ls == "'_") ls.clear();
            if (ld == "'_") ld.clear();
            if (ls.empty() && !g.el_s.empty() && g.el_s[0] != '#') ls = q(g.el_s);
            if (ld.empty() && !g.el_d.empty() && g.el_d[0] != '#') ld = q(g.el_d);
            const std::string fresh = std::to_string(g.name.size());
            const std::string ns = ls.empty() ? "?s" + (g.el_s.empty() ? fresh : g.el_s)
                                 : ls == "'static" || (!src_item && lt_free_(ls)) ? ls : "?s" + ls;
            const bool dst_free = ld == "'static" || lt_is_impl_anon(ld) || dst_free_names.count(ld);
            const std::string nd = ld.empty() ? "!d" + (g.el_d.empty() ? fresh : g.el_d)
                                 : !dst_free ? "!" + ld
                                 : wild && ld != "'static" && !lt_is_impl_anon(ld) ? "?d" + ld : ld;
            const uint32_t s = g.node(ns), d = g.node(nd);
            if (p != 2) g.out[s].push_back(d);
            if (p != 0) g.out[d].push_back(s);
        };
        switch (dst.kind()) {
            case K::Ref: case K::MutRef: {
                if (in_fn) edge(std::string(src.lifetime()), std::string(dst.lifetime()), pol);
                rec(src.pointee(), dst.pointee(), dst.kind() == K::MutRef ? uint8_t(1) : pol, in_fn);
                return;
            }
            case K::Array: case K::UnsizedSlice:
                rec(src.elem(), dst.elem(), pol, in_fn);
                return;
            case K::Tuple: {
                auto a = src.tuple_elems(), b = dst.tuple_elems();
                for (size_t i = 0; i < a.size() && i < b.size(); ++i) rec(a[i], b[i], pol, in_fn);
                return;
            }
            case K::Struct: case K::Enum: {
                auto a = src.type_args(), b = dst.type_args();
                for (size_t i = 0; i < a.size() && i < b.size(); ++i) {
                    const char v = bir_adt_variance(src, false, i, ts_);
                    rec(a[i], b[i], v == 'x' ? flip(pol) : (v == 'i' || v == '?') ? uint8_t(1) : pol, in_fn);
                }
                if (in_fn) {
                    auto la = src.lifetime_args(), lb = dst.lifetime_args();
                    for (size_t i = 0; i < la.size() && i < lb.size(); ++i) {
                        const char v = bir_adt_variance(dst, true, i, ts_);
                        if (v == 'b') continue;
                        edge(std::string(la[i]), std::string(lb[i]),
                             v == 'x' ? flip(pol) : (v == 'i' || v == '?' || v == 0) ? uint8_t(1) : pol);
                    }
                }
                return;
            }
            case K::FnPtr: {
                auto sp = src.closure_params(), dp = dst.closure_params();
                std::vector<TypeRef> a(sp.begin(), sp.end()), b(dp.begin(), dp.end());
                sig_walk_(g, a, src.closure_ret(), b, dst.closure_ret(), pol, src_item, dst_free_names, wild, depth);
                return;
            }
            default: return;
        }
    }
    // Two signatures, params contravariant and the return covariant.
    // Elision: the return's elided regions are the one input region when
    // there is exactly one; the inputs' are distinct.
    void sig_walk_(FnGen& g, const std::vector<TypeRef>& a, TypeRef ra, const std::vector<TypeRef>& b, TypeRef rb,
                   uint8_t pol, bool src_item, const std::set<std::string>& dst_free_names, bool wild, int depth) {
        auto flip = [](uint8_t p) -> uint8_t { return p == 0 ? 2 : p == 2 ? 0 : 1; };
        auto rec = [&](TypeRef x, TypeRef y, uint8_t p, bool f) {
            fnptr_walk_(g, x, y, p, f, src_item, dst_free_names, wild, depth + 1);
        };
        {   {
                const std::string ss = g.el_s, sd = g.el_d, tag = "#e" + std::to_string(g.name.size());
                auto sole = [&](std::span<const TypeRef> ps, std::string& el) {
                    std::vector<std::string> ls;
                    for (auto pt : ps) refs_lts_(pt, ls);
                    el = ls.size() == 1 ? (ls[0].empty() || ls[0] == "'_" || ls[0] == "_" ? tag : ls[0]) : std::string();
                };
                std::string rs, rd;
                sole(a, rs), sole(b, rd);
                g.el_s = rs.starts_with('#') ? rs : "", g.el_d = rd.starts_with('#') ? rd : "";
                for (size_t i = 0; i < a.size() && i < b.size(); ++i) rec(a[i], b[i], flip(pol), true);
                g.el_s = rs, g.el_d = rd;
                rec(ra, rb, pol, true);
                g.el_s = ss, g.el_d = sd;
            }
        }
    }
    // A closure literal's body coerced to a fn pointer: its signature as written.
    void closure_generality(lir_view::FunctionView cf, TypeRef dst, uint32_t line) {
        if (!cf || !dst || dst.kind() != LogosType::Kind::FnPtr) return;
        FnGen g;
        auto dp = dst.closure_params();
        std::vector<TypeRef> a, b(dp.begin(), dp.end());
        for (auto& pv : cf.params()) a.push_back(pv.decl_type(pool_));
        if (a.size() > b.size()) a.erase(a.begin(), a.begin() + (a.size() - b.size()));   // the environment
        sig_walk_(g, a, cf.decl_ret_type(pool_), b, dst.closure_ret(), 0, false, own_free_lts(), false, 0);
        fnptr_report_(g, line, dst, {}, std::string("closure"));
    }
    const std::set<std::string>& own_free_lts() {
        if (own_free_lts_.empty()) {
            own_free_lts_ = b_.lifetime_params;
            own_free_lts_.insert(b_.impl_lifetime_params.begin(), b_.impl_lifetime_params.end());
            own_free_lts_.insert("'static");
        }
        return own_free_lts_;
    }
    std::set<std::string> own_free_lts_;
    // The declared type of an aggregate's i-th operand's slot in the literal's type.
    TypeRef aggregate_field_type(const bir::Stmt& s, size_t i) {
        TypeRef t = b_.locals[s.dest.local].type;
        if (!t) return {};
        TypeRef ft;
        auto named = [&](std::optional<std::vector<std::pair<std::string, TypeRef>>> fs, const std::string& want) {
            if (fs) for (auto& [fn, t2] : *fs) if (fn == want) { ft = t2; return; }
        };
        if (t.kind() == LogosType::Kind::Struct && i < s.rv.field_names.size())
            named(bir_struct_named_fields(t, prog_, ts_), s.rv.field_names[i]);
        else if (t.kind() == LogosType::Kind::Enum && s.rv.what != "tuple" && s.rv.what != "array" &&
                 s.rv.what != "slice") {
            // The instance is found MODULO REGIONS, so its payload may carry
            // another use's (`Option<fn(&'r i64)>` for `Option<fn(&i64)>`):
            // the literal type's own argument of that shape is the slot's type
            // (and when two arguments share the shape, the instance's stands).
            named(bir_enum_named_payloads(t, prog_, ts_), s.rv.what + "#" + std::to_string(i));
            TypeRef hit;
            int n_hit = 0;
            for (auto a : t.type_args())
                if (ft && same_type_modulo_regions(ft, a)) { hit = a; ++n_hit; }
            if (n_hit == 1) ft = hit;
        } else if (t.kind() == LogosType::Kind::Tuple && s.rv.what == "tuple") {
            auto elems = t.tuple_elems();
            if (i < elems.size()) ft = elems[i];
        } else if (t.kind() == LogosType::Kind::Array && s.rv.what == "array")
            ft = t.elem();
        return ft;
    }
    // The regions of the references in `t`, outside nested fn pointers.
    static void refs_lts_(TypeRef t, std::vector<std::string>& out, int d = 0) {
        using K = LogosType::Kind;
        if (!t || d > 16) return;
        switch (t.kind()) {
            case K::Ref: case K::MutRef: out.emplace_back(t.lifetime()); refs_lts_(t.pointee(), out, d + 1); return;
            case K::Struct: case K::Enum:
                for (auto l : t.lifetime_args()) out.emplace_back(l);
                for (auto e : t.type_args()) refs_lts_(e, out, d + 1);
                return;
            case K::Array: case K::UnsizedSlice: refs_lts_(t.elem(), out, d + 1); return;
            case K::Tuple: for (auto e : t.tuple_elems()) refs_lts_(e, out, d + 1); return;
            default: return;
        }
    }
    TypeRef operand_type_(const bir::Operand& op) {
        if (op.k == bir::Operand::K::Const) return op.type;
        return op.place.valid() ? place_type(op.place) : TypeRef{};
    }
    static bool mentions_fnptr_(TypeRef t, int d = 0) {
        if (!t || d > 16) return false;
        using K = LogosType::Kind;
        switch (t.kind()) {
            case K::FnPtr: return true;
            case K::Ref: case K::MutRef: return mentions_fnptr_(t.pointee(), d + 1);
            case K::Array: case K::UnsizedSlice: return mentions_fnptr_(t.elem(), d + 1);
            case K::Tuple: for (auto e : t.tuple_elems()) if (mentions_fnptr_(e, d + 1)) return true; return false;
            case K::Struct: case K::Enum: for (auto e : t.type_args()) if (mentions_fnptr_(e, d + 1)) return true; return false;
            default: return false;
        }
    }

    // ── signatures ──
    // One label per origin `walk_type(actual)` produces, read off the DECLARED
    // type: a written lifetime's name, "" for an elided one, "T:<name>:<k>"
    // for the k-th origin a type parameter T brought in, "?" when the two
    // types do not line up.
    // What a TYPE PARAMETER'S position holds (label `T:X:k`) is stored through a parameter only where that
    // parameter's declared type names X (a `T:X:*` label there), or a region the callee bounds X by
    // (`X: 'r`), or where the position is not known. `field<T: Debug>(&mut self: &mut DebugStruct<'a, 'b>,
    // value: &T)` cannot keep `value` in `*self` (its type names no T), whatever its body passes it to:
    // the out-param summary saw `value.fmt(&mut *self.f)` and sent the caller's `'q` into the formatter's.
    // The type an argument's regions are labelled against: a generic callee's parameter (`value: &T` in an
    // instance still generic in T) lays out fewer regions than the argument (`&&'a U`), and a count that
    // does not match dropped the labels — the store then went all-to-all. The argument's own type, as
    // relate_call lays a generic parameter out.
    TypeRef arg_label_type_(TypeRef inst, const bir::Place& pl) {
        if (inst && has_type_var_(inst) && pl.valid() && pl.proj.empty())
            if (TypeRef at = b_.locals[pl.local].type) return at;
        return inst;
    }
    static bool tp_label_(const std::string& l) { return l.starts_with("T:") && l.rfind(':') > 1; }
    static bool tp_store_apart_(const std::string& from, const std::string& to,
                                const std::set<std::pair<std::string, std::string>>& tp_bounds) {
        if (!tp_label_(from)) return false;
        const std::string tp = from.substr(0, from.rfind(':'));   // "T:X"
        if (to.empty() || to == "?" || to == "~") return false;
        if (tp_label_(to)) return to.substr(0, to.rfind(':')) != tp;
        if (to == "'static" || to == "static") return false;      // a 'static slot: judged by its own rule
        return !tp_bounds.count({tp, to});
    }
    std::set<std::pair<std::string, std::string>> callee_tp_bounds_(lir_view::FunctionView fn) {
        std::set<std::pair<std::string, std::string>> out;
        if (!fn) return out;
        for (auto [lo, sh] : fn.lifetime_outlives())
            if (lo.starts_with("T:")) {
                std::string S(sh);
                if (!S.empty() && S[0] != '\'') S = "'" + S;
                out.emplace(std::string(lo), S);
            }
        return out;
    }
    void count_only(TypeRef t, size_t& n) {
        OList tmp;
        walk_scratch_(t, tmp);
        n = tmp.os.size();
    }
    // A closure literal's value, origin by origin: may the closure's result
    // hold it (its capture reaches the body's result, closure_requirements)?
    // Empty when not known, and then every origin may.
    // ClosureRetPos of a closure literal's type, when its body was checked and returns `ret_n` regions.
    const ClosureRetPos* closure_ret_pos_(TypeRef ct, size_t ret_n) const {
        if (!ct || ct.kind() != LogosType::Kind::Closure || !ct.closure_literal_id() || !tyreqs_) return nullptr;
        auto il = tyreqs_->lit.find(ct.closure_literal_id());
        if (il == tyreqs_->lit.end()) return nullptr;
        auto ir = tyreqs_->ret_pos.find(il->second);
        return ir == tyreqs_->ret_pos.end() || ir->second.ret_n != ret_n ? nullptr : &ir->second;
    }
    std::vector<uint8_t> ret_origin_mask_(TypeRef ct) {
        if (!ct || ct.kind() != LogosType::Kind::Closure || !ct.closure_literal_id() || !creqs_ || !tyreqs_)
            return {};
        auto il = tyreqs_->lit.find(ct.closure_literal_id());
        if (il == tyreqs_->lit.end()) return {};
        auto ir = creqs_->find(il->second);
        if (ir == creqs_->end() || !ir->second.count({kReqRet, kReqRet})) return {};
        std::vector<uint8_t> m;
        uint32_t c = 0;
        for (auto cap : ct.closure_captures()) {
            size_t n = 0;
            count_only(cap, n);
            m.insert(m.end(), n, ir->second.count({c++, kReqRet}) ? 1 : 0);
        }
        return m;
    }
    void labels(TypeRef decl, TypeRef actual, std::vector<std::string>& out, int depth = 0) {
        if (!actual || depth > 16) return;
        size_t n = 0;
        count_only(actual, n);
        if (!n) return;
        if (!decl) { out.insert(out.end(), n, "?"); return; }
        auto dk = decl.kind();
        // A GAT projection on both sides: its origins are its lifetime arguments
        // (walk_type), named as written — `'_` is the elided one.
        if (dk == LogosType::Kind::AssocType && actual.kind() == LogosType::Kind::AssocType &&
            !decl.lifetime_args().empty()) {
            for (auto& lt : decl.lifetime_args())
                out.push_back(lt.empty() || lt == "'_" || lt == "_" ? "" : (lt[0] == '\'' ? lt : "'" + lt));
            return;
        }
        // A GAT projection resolved at mono (`DT::View<'static>` → `&'static str`):
        // mono renamed the item's own lifetime parameters to the projection's
        // arguments, so when every region of the actual is one of those (or
        // `'static`), the actual names its regions as the signature wrote them.
        // Labelled as a type parameter instead, the result took its regions from
        // whichever argument mentions `DT` — `Buffer::get(&self) -> DT::View<'static>`
        // tied a `'static` view to the buffer's borrow.
        if (dk == LogosType::Kind::AssocType && !decl.lifetime_args().empty()) {
            auto norm = [](std::string l) { return (!l.empty() && l[0] != '\'') ? "'" + l : l; };
            std::set<std::string> args;
            bool arg_elided = false;
            for (auto& lt : decl.lifetime_args()) {
                if (lt.empty() || lt == "'_" || lt == "_") arg_elided = true;
                else args.insert(norm(lt));
            }
            size_t before = out.size();
            labels(actual, actual, out, depth + 1);
            bool own = out.size() - before == n;
            for (size_t k = before; own && k < out.size(); ++k) {
                const std::string& l = out[k];
                own = l.empty() ? arg_elided : (l == "'static" || args.count(norm(l)) != 0);
            }
            if (own) return;
            out.resize(before);
        }
        if (dk == LogosType::Kind::TypeVar || dk == LogosType::Kind::AssocType) {
            std::string nm = dk == LogosType::Kind::TypeVar ? std::string(decl.type_var_name())
                                                            : std::string(decl.assoc_type_name());
            for (size_t k = 0; k < n; ++k) out.push_back("T:" + nm + ":" + std::to_string(k));
            return;
        }
        auto ak = actual.kind();
        auto same = [&](LogosType::Kind a, LogosType::Kind b) { return a == b; };
        switch (ak) {
            case LogosType::Kind::Ref: case LogosType::Kind::MutRef: {
                if (dk != LogosType::Kind::Ref && dk != LogosType::Kind::MutRef) break;
                if (TypeRef o = dyn_pointee_of(decl); o && dyn_pointee_of(actual)) {
                    // `&'a (dyn Tr + 'b)`: walk_type gives it the borrow and the bound on what
                    // was erased. The bound is the written `+ 'b`, else rustc's default object
                    // lifetime: `&'a dyn Tr` is `+ 'a` (with "?" for both, related to everything,
                    // `fn f<'a, 'b>(x: &'a mut dyn Tr) -> &'b mut dyn Tr { x }` was admitted).
                    std::string lt(decl.lifetime());
                    if (lt == "'_") lt.clear();
                    std::string ob(o.lifetime());
                    if (ob.empty()) ob = lt;
                    if (!ob.empty() && ob[0] != '\'') ob = "'" + ob;
                    auto tl = dyn_trait_lts(o);
                    for (size_t k = 0; k < n; ++k) {
                        std::string l = k == 0 ? lt : k == 1 ? ob : k - 2 < tl.size() ? tl[k - 2] : std::string("?");
                        if (l == "'_" || l == "_") l.clear();
                        if (k >= 2 && !l.empty() && l[0] != '\'') l = "'" + l;
                        out.push_back(l);
                    }
                    return;
                }
                std::string lt(decl.lifetime());
                out.push_back(lt.empty() || lt == "'_" ? "" : lt);
                labels(decl.pointee(), actual.pointee(), out, depth + 1);
                return;
            }
            case LogosType::Kind::Ptr:
                // A RAW POINTER HAS NO REGION OF ITS OWN, and `walk_type`'s Ptr
                // arm says so: no origin for the pointer, the pointee's regions
                // laid out behind it. With no case here the switch fell through
                // and the caller made every label "?", which matches EVERY
                // source — so `fn parse_primary(doc: &Writ, lex: &mut Lexer,
                // src: str) -> *const WMap<..>` handed its raw-pointer result
                // the `&mut *lex` reborrow's region, the reborrow outlived its
                // use, and the next `lex.peek()` was a second mutable borrow of
                // a place the first still held.
                //
                // The pointee kinds skipped are the ones `walk_type` skips, for
                // its own stated reason, so the two stay one decision.
                if (!same(dk, ak)) break;
                {
                    TypeRef pt = actual.pointee();
                    if (!pt) return;
                    if (bir_raw_unsized_pointee(pt, prog_, ts_)) return;
                    labels(decl.pointee(), pt, out, depth + 1);
                }
                return;
            case LogosType::Kind::UnsizedDyn: {   // `Box<dyn Tr>`'s object: its written bound, else 'static
                if (!same(dk, ak)) break;
                std::string lt(decl.lifetime());
                if (lt.empty()) lt = "'static";
                else if (lt == "'_") lt.clear();
                auto tl = dyn_trait_lts(decl);
                for (size_t k = 0; k < n; ++k) {
                    std::string l = k == 0 ? lt : k - 1 < tl.size() ? tl[k - 1] : std::string("?");
                    if (k >= 1 && (l == "'_" || l == "_")) l.clear();
                    if (k >= 1 && !l.empty() && l[0] != '\'') l = "'" + l;
                    out.push_back(l);
                }
                return;
            }
            case LogosType::Kind::Array: case LogosType::Kind::UnsizedSlice: case LogosType::Kind::Str:
                if (!same(dk, ak)) break;
                labels(decl.elem(), actual.elem(), out, depth + 1);
                return;
            case LogosType::Kind::Tuple: {
                if (!same(dk, ak)) break;
                auto de = decl.tuple_elems(), ae = actual.tuple_elems();
                if (de.size() != ae.size()) break;
                for (size_t i = 0; i < ae.size(); ++i) labels(de[i], ae[i], out, depth + 1);
                return;
            }
            case LogosType::Kind::Struct: case LogosType::Kind::Enum: {
                if (!same(dk, ak)) break;
                auto alts = actual.lifetime_args(), dlts = decl.lifetime_args();
                size_t before = out.size();
                for (size_t i = 0, nl = struct_lifetime_count(actual); i < nl; ++i) {
                    std::string lt = i < dlts.size() ? dlts[i] : std::string();
                    if (!lt.empty() && lt[0] != '\'') lt = "'" + lt;
                    out.push_back(lt == "'_" ? "" : lt);
                }
                auto aa = actual.type_args(), da = decl.type_args();
                for (size_t i = 0; i < aa.size(); ++i)
                    labels(i < da.size() ? da[i] : TypeRef{}, aa[i], out, depth + 1);
                // The implicit origin of a loan-carrying type that declares no
                // lifetime: an unknown lifetime, labelled "~".
                if (out.size() == before && n == 1) { out.push_back("~"); return; }
                // An INSTANCE type carries no lifetime arguments (mono drops
                // them: `SliceIter<i64>` for the declared `SliceIter<'a, T>`),
                // so its regions are laid out from its fields. When the
                // DECLARED type names exactly one lifetime, every one of those
                // field regions is that lifetime — which is what lets
                // `next(&mut self) -> Option<&'a T>` take its result from the
                // iterator's `'a` and not from the `&mut self` autoref. With
                // "?" here every source fed the result, and `iter_max` /
                // `iter_min` held the loan of `it` in `best` (150 records).
                if (out.size() == before && alts.empty() && dlts.size() == 1) {
                    std::string lt = dlts[0];
                    if (!lt.empty() && lt[0] != '\'') lt = "'" + lt;
                    out.insert(out.end(), n, lt == "'_" ? std::string() : lt);
                    return;
                }
                // Declared with no lifetime either: all hidden.
                if (out.size() == before && alts.empty() && dlts.empty()) { out.insert(out.end(), n, "~"); return; }
                if (out.size() - before != n) { out.resize(before); break; }
                return;
            }
            default:
                break;
        }
        // Shapes differ (or a kind with no parts): every origin is unknown.
        size_t have = 0;
        (void)have;
        out.insert(out.end(), n, "?");
    }
    // Whether `t` names the type parameter `name` anywhere in its structure.
    // Whether the callee's bounds relate its type parameter `tp`: read off a
    // template's bounds, or an instance's `!tp` entry (mono: no bound relates it).
    bool bounds_relate_tp_(lir_view::FunctionView f, const std::string& tp) const {
        size_t own = 0;
        f.each_type_param([&](lir_view::FnTParamView) { ++own; });
        if (own || !f.impl_type_params().empty()) return lir_view::bounds_relate_type_param(f, tp, pool_);
        bool unrelated = false;
        f.each_infer_subst([&](lir_view::LParamView pv) {
            if (pv.name().size() == tp.size() + 1 && pv.name()[0] == '!' && pv.name().substr(1) == tp) unrelated = true;
        }, lir_schema::decl_keys::FN_BOUND_RETS);
        return !unrelated;
    }
    static bool mentions_type_var_(TypeRef t, std::string_view name) { return lir_view::type_mentions_var(t, name); }
    // Whether `t` names any type parameter (or an associated type of one).
    static bool has_type_var_(TypeRef t, int d = 0) {
        if (!t || d > 16) return false;
        const auto k = t.kind();
        if (k == LogosType::Kind::TypeVar || k == LogosType::Kind::AssocType) return true;
        if (t.pointee() && has_type_var_(t.pointee(), d + 1)) return true;
        if (t.elem() && has_type_var_(t.elem(), d + 1)) return true;
        for (auto a : t.type_args()) if (has_type_var_(a, d + 1)) return true;
        if (k == LogosType::Kind::Tuple) for (auto e : t.tuple_elems()) if (has_type_var_(e, d + 1)) return true;
        return false;
    }
    // The origin of the first trait object's lifetime bound among a value of type `t`'s
    // origins (walk_type's order), from `base`; false when `t` holds none.
    bool dyn_bound_origin_(TypeRef t, size_t& at, int depth = 0, TypeRef* obj = nullptr) {
        if (!t || depth > 16) return false;
        const HandleKind h = t.handle_kind();
        if (h.borrowed() && h.trait_object()) { ++at; if (obj) *obj = t; return true; }   // the borrow's region, then the bound
        if (h.form == HandleKind::Form::Pointee) { if (obj) *obj = t; return true; }      // `Box<dyn Tr>`'s object: its bound
        switch (t.kind()) {
            case LogosType::Kind::Ref: case LogosType::Kind::MutRef:
                ++at;
                return dyn_bound_origin_(t.pointee(), at, depth + 1, obj);
            case LogosType::Kind::Struct:
                if (struct_lifetime_count(t) == 0)
                    for (auto a : t.type_args()) {
                        if (dyn_bound_origin_(a, at, depth + 1, obj)) return true;
                        size_t n = 0; count_only(a, n); at += n;
                    }
                return false;
            default: return false;
        }
    }
    // A CALL THROUGH A VTABLE meets the trait method's `Self: 'x` (rustc E0521): Self is the
    // object, whose regions are its lifetime bound, so the bound outlives 'x where the
    // result holds 'x, or 'static. `fn go<'b>(t: &(dyn Tk + 'b)) -> &'static i64 { t.lk() }`
    // with `fn lk<'a>(&self) -> &'a i64 where Self: 'a` needs `'b: 'static`.
    void dyn_self_outlives_(const bir::Term& t, const OList& dst, uint32_t p) {
        if (!t.dyn_decl || t.args.empty() || t.args[0].k == bir::Operand::K::Const || !t.args[0].place.valid())
            return;
        std::set<std::string> need;
        for (auto [lo, sh] : t.dyn_decl.lifetime_outlives())
            if (lo == "T:Self") need.insert(quoted_lt_(sh));
        if (need.empty()) return;
        const bir::Place& rp = t.dyn_obj.valid() ? t.dyn_obj : t.args[0].place;
        const auto& R = b_.locals[rp.local];
        TypeRef rt = R.synth_ref && rp.proj.empty() ? R.synth_pointee : place_type(rp);
        size_t at = R.synth_ref && rp.proj.empty() ? 1 : 0;
        OList ro = place_origins(rp);
        if (!dyn_bound_origin_(rt, at)) return;
        uint32_t bound = UINT32_MAX;
        if (ro.exact && at < ro.os.size()) bound = ro.os[at];
        else if (!rp.proj.empty() && rp.proj.back().k == bir::Proj::K::Field) {
            // A field of a struct that declares its lifetimes (`h.d`, `d: &'a dyn Tr`):
            // the bound is the struct's region its definition names there.
            bir::Place bp = rp;
            bp.proj.pop_back();
            TypeRef bt = place_type(bp);
            OList bo = place_origins(bp);
            TypeRef ft = bt && bt.kind() == LogosType::Kind::Struct ? field_type_(bt, rp.proj.back().field) : TypeRef{};
            std::vector<std::string> fl;
            size_t fat = 0;
            if (ft && bo.exact && dyn_bound_origin_(ft, fat)) labels(ft, ft, fl);
            if (fat < fl.size()) {
                std::string want = concrete_struct_name(bt);
                auto it = struct_def_find(ts_.struct_by_name, bt, want);
                if (it != ts_.struct_by_name.end()) {
                    size_t i = 0;
                    for (auto lp : it->second.lifetime_params()) {
                        if (quoted_lt_(lp) == fl[fat] && i < bo.os.size() && i < struct_lifetime_count(bt))
                            bound = bo.os[i];
                        ++i;
                    }
                }
                if (is_static_lt_(fl[fat])) bound = named_origin_["'static"];
            }
        }
        if (bound == UINT32_MAX) return;
        std::vector<std::string> lret;
        TypeRef rdecl = t.dyn_decl.decl_ret_type(pool_);
        labels(rdecl, rdecl, lret);
        for (auto& l : need) {
            if (is_static_lt_(l)) { subset(bound, named_origin_["'static"], p); continue; }
            if (dst.exact && lret.size() == dst.os.size())
                for (size_t j = 0; j < lret.size(); ++j)
                    if (lret[j] == l) subset(bound, dst.os[j], p);
        }
    }
    // A CALL THROUGH A VTABLE binds the trait's lifetimes to the regions the object type gives
    // them (`s: &mut dyn Store<'a>`, walk_type's trait regions after the bound): an argument at
    // the trait's `'a` (`fn put(&mut self, x: &'a i64)`) outlives the object's `'a`, and a result
    // at it is that region's data. rustc E0597 for `s.put(&local)` in `fill<'a>`.
    void dyn_trait_lts_(const bir::Term& t, const OList& dst, uint32_t p) {
        if (!t.dyn_decl || t.args.empty() || t.args[0].k == bir::Operand::K::Const || !t.args[0].place.valid())
            return;
        auto tlp = t.dyn_decl.impl_lifetimes();   // the trait's own lifetimes, in order (sema)
        if (tlp.empty()) return;
        const bir::Place& rp = t.dyn_obj.valid() ? t.dyn_obj : t.args[0].place;
        const auto& R = b_.locals[rp.local];
        TypeRef rt = R.synth_ref && rp.proj.empty() ? R.synth_pointee : place_type(rp);
        size_t at = R.synth_ref && rp.proj.empty() ? 1 : 0;
        TypeRef obj;
        if (!dyn_bound_origin_(rt, at, 0, &obj) || !obj || dyn_trait_lts(obj).size() != tlp.size()) return;
        OList ro = place_origins(rp);
        if (!ro.exact || at + tlp.size() >= ro.os.size()) return;
        std::map<std::string, uint32_t> region;
        // A `dyn for<'a> Keep<'a>` binder (a minted `'%h` token) is no region of the object:
        // it is instantiated per call, as a fn pointer's is, and ties the call's arguments to
        // its result only (the signature does that), never to the object.
        const auto olts = dyn_trait_lts(obj);
        for (size_t k = 0; k < tlp.size(); ++k)
            if (!tlp[k].empty() && !lt_is_fnptr_binder(olts[k]))
                region[quoted_lt_(tlp[k])] = ro.os[at + 1 + k];   // "": unspelled here
        // The object's trait regions are the ones the call stores through: they stay live to it.
        // Its reborrow (`&mut *s`) is the last use of `s` otherwise, and with `s` dead the subset
        // that ties them to the unsized value's regions (`&mut v` cast) no longer holds there.
        use_var(rp.local, p);
        auto ps = t.dyn_decl.params();
        for (size_t i = 1; i < t.args.size() && i < ps.size(); ++i) {
            const auto& a = t.args[i];
            if (a.k == bir::Operand::K::Const || !a.place.valid()) continue;
            OList ao = place_origins(a.place);
            std::vector<std::string> pl;
            labels(ps[i].decl_type(pool_), place_type(a.place), pl);
            if (!ao.exact || pl.size() != ao.os.size()) continue;
            for (size_t k = 0; k < pl.size(); ++k)
                if (auto it = region.find(pl[k]); it != region.end()) subset(ao.os[k], it->second, p);
        }
        if (!dst.exact) return;
        std::vector<std::string> lret;
        TypeRef rdecl = t.dyn_decl.decl_ret_type(pool_);
        labels(rdecl, rdecl, lret);
        if (lret.size() != dst.os.size()) return;
        for (size_t j = 0; j < lret.size(); ++j)
            if (auto it = region.find(lret[j]); it != region.end()) subset(it->second, dst.os[j], p);
    }
    // Loans in the arguments flow into the call's result where the callee's
    // declared signature says so (Rust: written lifetimes by name, elided
    // result lifetime from `&self` or the single input lifetime, type
    // parameters position by position).
    bool relate_call(const bir::Term& t, const OList& dst, uint32_t p) {
        if (!dst.exact) return false;
        // AN INDIRECT CALL HAS NO BODY, BUT IT HAS A TYPE — and the type is
        // written by the author, so it is exactly as authoritative as a named
        // callee's signature. `QFn<'s> = fn(&[RtVal<'s>]) -> RtVal<'s>` says
        // the result comes from `'s`, not from the borrow of the argument
        // BUFFER; the one-bit-per-argument mask below cannot say that, so it
        // set the bit for `'s` and dragged `&argv` in with it. Matching region
        // LABELS is what the direct case already does.
        const bool indirect = !t.callee_fn;
        if (indirect && !t.callee_fty) return false;
        std::vector<TypeRef> pdecl, pact;
        TypeRef rdecl, ract;
        size_t arg_off = 0;   // indirect: args[0] is the callee itself
        auto ps = t.callee_fn ? t.callee_fn.params() : decltype(t.callee_fn.params()){};
        if (!indirect) {
            rdecl = t.callee_fn.decl_ret_type(pool_);
            ract  = t.callee_fn.ret_type(pool_);
            for (auto& pv : ps) { pdecl.push_back(pv.decl_type(pool_)); pact.push_back(pv.type(pool_)); }
        } else {
            const HandleKind h = t.callee_fty.handle_kind();   // ADR 0052 D5: a `dyn Fn*` object's signature
            rdecl = ract = h.fn != TypeRef::FnFamily::Unstated ? object_binding(h.object, "Output") : t.callee_fty.closure_ret();
            for (auto pt : h.fn != TypeRef::FnFamily::Unstated ? TypeRef(h.object).type_args() : t.callee_fty.closure_params()) {
                pdecl.push_back(pt);
                pact.push_back(pt);
            }
            arg_off = 1;
        }
        std::vector<std::string> lret;
        labels(rdecl, ract, lret);
        // A GENERIC callee's result at this call: the destination's type lays its
        // regions out (`In::new(c, h) -> In<'a, C>` into an `In<'a, &'b T>`: C's
        // regions are `&'b T`'s), as an argument's own type does below.
        if (lret.size() != dst.os.size() && !indirect && has_type_var_(ract) && t.dest.valid() && t.dest.proj.empty())
            if (TypeRef dt = b_.locals[t.dest.local].type) { lret.clear(); labels(rdecl, dt, lret); }
        if (lret.size() != dst.os.size()) {
            if (std::getenv("LOGOS_BIR_LABELS"))
                std::fprintf(stderr, "[labels-miss] %s lret=%zu dst=%zu ret=%s decl=%s dest=%s\n",
                             t.callee.c_str(), lret.size(), dst.os.size(),
                             type_str(ract).c_str(), type_str(rdecl).c_str(),
                             t.dest.valid() ? type_str(b_.locals[t.dest.local].type).c_str() : "-");
            return false;
        }
        struct Src { uint32_t origin; std::string label; bool outer_self; bool inv; bool to_ret = true; };
        std::vector<Src> srcs;
        std::vector<size_t> elided_positions;
        bool self_ref = false;
        for (size_t i = 0; i < t.args.size(); ++i) {
            const auto& a = t.args[i];
            if (a.k == bir::Operand::K::Const || !a.place.valid()) continue;
            // The callee of an indirect call is no parameter of the signature it is
            // related by: its regions (a `dyn Fn*` object's `+ 'r`) do not reach the result.
            if (i < arg_off) continue;
            OList ao = place_origins(a.place);
            std::vector<std::string> pl;
            size_t pi = i >= arg_off ? i - arg_off : ~size_t(0);
            // `&'r U` passed for a RAW pointer parameter `*const U`: the
            // reference's own region is erased by the coercion, the pointee's
            // regions meet the parameter's (see relate_pointee).
            if (pi != ~size_t(0) && pi < pdecl.size() && pdecl[pi] && pdecl[pi].kind() == LogosType::Kind::Ptr &&
                a.place.proj.empty() && ao.exact && !ao.os.empty()) {
                TypeRef at = b_.locals[a.place.local].type;
                if (at && (at.kind() == LogosType::Kind::Ref || at.kind() == LogosType::Kind::MutRef)) {
                    ao.os.erase(ao.os.begin()); ao.inv.erase(ao.inv.begin());
                    labels(pdecl[pi].pointee(), at.pointee(), pl);
                    pi = ~size_t(0);   // labelled here, by the pointees
                }
            }
            if (pi != ~size_t(0) && pi < pdecl.size()) {
                // A trait method's GENERIC signature: the regions are laid out
                // by the argument's own type (a type parameter's are its bounds').
                TypeRef act = pact[pi];
                const auto& AL = b_.locals[a.place.local];
                if (t.trait_decl && a.place.proj.empty()) act = AL.type;
                // So is a generic callee's: its parameter `c: C` lays out no region, the
                // argument `&'b T` passed for it one.
                else if (a.place.proj.empty() && has_type_var_(act)) act = AL.type;   // null for a synthesized borrow
                // A SYNTHESIZED RECEIVER BORROW (`&self.m` for `self.m.haystack()`, `self.m: T`) has no
                // type of its own, only its pointee: its first origin is the borrow, the rest are the
                // pointee's, which is what `labels` gives `&Self` against `&T`. Unlabelled, every
                // origin was "?" and the borrow of `self.m` flowed into a result the signature takes
                // from the trait's `'a` (`fn haystack(&self) -> &'a str`).
                if ((t.trait_decl || has_type_var_(pact[pi])) && a.place.proj.empty() && !act && AL.synth_ref &&
                    AL.synth_pointee && pdecl[pi] &&
                    (pdecl[pi].kind() == LogosType::Kind::Ref || pdecl[pi].kind() == LogosType::Kind::MutRef)) {
                    std::string lt(pdecl[pi].lifetime());
                    pl.push_back(lt.empty() || lt == "'_" ? "" : lt);
                    labels(pdecl[pi].pointee(), AL.synth_pointee, pl);
                } else
                    labels(pdecl[pi], act, pl);
            }
            if (std::getenv("LOGOS_BIR_LABELS") && (!ao.exact || pl.size() != ao.os.size()))
                std::fprintf(stderr, "[labels-arg] %s #%zu exact=%d pl=%zu os=%zu act=%s decl=%s\n", t.callee.c_str(), i, int(ao.exact), pl.size(), ao.os.size(),
                             type_str(b_.locals[a.place.local].type).c_str(), pi < pdecl.size() ? type_str(pdecl[pi]).c_str() : "-");
            if (!ao.exact || pl.size() != ao.os.size()) pl.assign(ao.os.size(), "?");
            bool is_self = !indirect && i == 0 && !ps.empty() && ps[0].name() == "self";
            TypeRef d0 = is_self ? pdecl[0] : TypeRef{};
            if (is_self && d0 && (d0.kind() == LogosType::Kind::Ref || d0.kind() == LogosType::Kind::MutRef))
                self_ref = true;
            // A closure literal passed for a type parameter: which of its origins its result may hold.
            std::vector<uint8_t> rmask;
            if (pi != ~size_t(0) && pi < pdecl.size() && pdecl[pi] && pdecl[pi].kind() == LogosType::Kind::TypeVar &&
                a.place.proj.empty() && ao.exact)
                rmask = ret_origin_mask_(b_.locals[a.place.local].type);
            if (rmask.size() != ao.os.size()) rmask.clear();
            for (size_t k = 0; k < ao.os.size(); ++k) {
                srcs.push_back({ao.os[k], pl[k], is_self && k == 0, bool(ao.inv[k]), rmask.empty() || rmask[k]});
                if (pl[k].empty() || (pl[k][0] == '\'' && pl[k] != "'static")) elided_positions.push_back(srcs.size() - 1);
            }
        }
        // A VALUE PASSED FOR `F: Fn*(..) -> R`, R naming the callee's `'x`: rustc deduces a
        // closure's signature from the bound, so what it returns (and so what it holds: its
        // origins reach a literal call's result the same way) must outlive `'x`. Its `T:F:k`
        // sources also take the label `'x`, and every rule below then binds it. A region
        // late-bound in the bound (`for<'b> Fn(&'b i64) -> &'b i64`, or elided `Fn(&i64) ->
        // &i64`) is not the callee's named `'x`: it is fresh per call of F and ties nothing.
        if (lir_view::FunctionView tf = t.callee_fn; !indirect && tf) {
            std::map<std::string, std::set<std::string>> out_lts;
            auto note = [&](std::string_view tp, TypeRef r, const auto& binders) {
                std::vector<std::string> ls;
                labels(r, r, ls);
                for (auto& l : ls)
                    if (l.size() > 1 && l[0] == '\'' && l != "'_" && l[1] != '%' &&
                        std::none_of(binders.begin(), binders.end(), [&](auto h) { return quoted_lt_(h) == l; }))
                        out_lts[std::string(tp)].insert(l);
            };
            auto bounds = [&](lir_view::FnTParamView tp) {   // a template callee's own
                tp.each_bound([&](lir_view::FnTraitBoundView b) {
                    if (TypeRef r = b.is_fn_family() ? b.fn_ret(pool_) : TypeRef{}) note(tp.name(), r, b.hrtb_binders());
                    // `T: Srch<'b>`: what the argument holds in T's positions is data the callee may hand
                    // out at `'b` (`fn h<'b, T: Srch<'b>>(t: &T) -> &'b str { t.haystack() }`). Which of
                    // T's regions the impl ties to `'b` is the impl's; every one of them, conservatively.
                    if (!b.is_fn_family() && b.hrtb_binders().empty())
                        for (auto l : b.lifetime_args()) {
                            std::string q = quoted_lt_(l);
                            if (q.size() > 1 && q != "'_" && q[1] != '%') out_lts[std::string(tp.name())].insert(q);
                        }
                });
            };
            tf.each_type_param(bounds);
            for (auto tp : tf.impl_type_params()) bounds(tp);
            for (auto tp : tf.where_param_bounds()) bounds(tp);
            tf.each_infer_subst([&](lir_view::LParamView pv) {   // an instance's: "F:b.." (FN_BOUND_RETS)
                if (std::string_view n = pv.name(); n.starts_with("~")) {   // `~T:'b`: `T: Tr<'b>`
                    auto c = n.find(':');
                    if (c != std::string_view::npos && c + 2 < n.size() && n[c + 2] != '%' && n.substr(c + 1) != "'_")
                        out_lts[std::string(n.substr(1, c - 1))].insert(std::string(n.substr(c + 1)));
                    return;
                }
                std::vector<std::string_view> parts;
                for (std::string_view n = pv.name();;) {
                    auto c = n.find(':');
                    parts.push_back(n.substr(0, c));
                    if (c == std::string_view::npos) break;
                    n.remove_prefix(c + 1);
                }
                if (TypeRef r = pv.type(pool_); r && r.kind() == LogosType::Kind::FnPtr && r.closure_ret())
                    note(parts[0], r.closure_ret(), std::vector<std::string_view>(parts.begin() + 1, parts.end()));
            }, lir_schema::decl_keys::FN_BOUND_RETS);
            for (size_t si = 0, n = out_lts.empty() ? 0 : srcs.size(); si < n; ++si) {
                const std::string lb = srcs[si].label;
                if (!srcs[si].to_ret) continue;   // a capture the closure's result does not hold
                auto it = lb.starts_with("T:") && lb.rfind(':') > 1 ? out_lts.find(lb.substr(2, lb.rfind(':') - 2))
                                                                    : out_lts.end();
                if (it != out_lts.end())
                    for (auto& l : it->second) srcs.push_back({srcs[si].origin, l, false, false});
            }
        }
        // Several input lifetimes, no `&self`, and an elided result: Rust
        // refuses the signature (E0106), Logos accepts it. Narrow by the body
        // by its flow summary when there is one; otherwise every input stays a
        // source. An over-approximate summary only ever adds bits, so it is a
        // safe superset to narrow by. (A divergence to close by enforcing
        // E0106; ADR 0028.)
        // ARGUMENT TO ARGUMENT, by the signature: `push(&mut self: &mut Vec<T>,
        // value: T)` names `T` in both, and the position behind `&mut` is
        // invariant, so whatever `value` holds is held by `*self` after the
        // call. This is how rustc knows a Vec keeps what was pushed into it;
        // the body-derived out-param summary below remains for callees whose
        // signature does not say (hidden regions).
        // AN INDIRECT CALL'S TYPE IS WRITTEN IN THE CALLER, so a lifetime it
        // names is the CALLER's: passing `&t` where `f: &dyn Fn(&'q i64)` asks
        // for `&'q i64` requires `t` to be borrowed for all of `'q`. (A direct
        // call's labels are the callee's own late-bound names and bind fresh.)
        // A TYPE PARAMETER BOUNDED BY 'static (`fn f<T: 'static>(t: T)`): what
        // the argument holds in T's positions must be `'static` — rustc E0597
        // for `f(&local)`. Mono carries the bound as ("T:<name>", "'static")
        // (#462); the argument's labels are `T:<name>:<k>`.
        if (!indirect) {
            std::set<std::string> static_tps;
            for (auto [lo, sh] : t.callee_fn.lifetime_outlives())
                if (lo.starts_with("T:") && (sh == "'static" || sh == "static"))
                    static_tps.insert(std::string(lo.substr(2)));
            if (!static_tps.empty())
                for (auto& sr : srcs) {
                    if (!sr.label.starts_with("T:")) continue;
                    std::string nm = sr.label.substr(2, sr.label.find(':', 2) - 2);
                    if (static_tps.count(nm)) subset(sr.origin, named_origin_["'static"], p);
                }
        }
        // A TRAIT METHOD'S SIGNATURE from a default template: the trait's
        // lifetimes are free in it (not the method's own late-bound ones) and
        // name the template's universal regions — `fn foo(self: &'a Self)`
        // called on `self: &Self` needs that borrow to outlive the trait's 'a.
        std::set<std::string> callee_own_lts;
        if (t.trait_decl)
            for (auto lp : t.callee_fn.lifetime_params()) {
                std::string n(lp);
                if (!n.empty() && n[0] != '\'') n = "'" + n;
                callee_own_lts.insert(n);
            }
        // THE TRAIT'S LIFETIMES THROUGH THE RECEIVER'S BOUND: `t.haystack()` with `t: &T`, `T: Srch<'b>` and
        // `fn haystack(&self) -> &'a str` in `trait Srch<'a>` — the trait's `'a` IS the bound's `'b` here.
        // Matched by NAME (below, the default-body reading) it bound the caller's own `'a`, or nothing when the
        // caller has none, and the result borrowed from no region at all (rustc refuses `-> &'static str`).
        std::map<std::string, std::string> trait_lt_as;
        if (t.trait_decl && t.recv_bound >= 0 && !t.args.empty() && t.args[0].place.valid() &&
            t.args[0].place.proj.empty()) {
            const auto& RL = b_.locals[t.args[0].place.local];
            TypeRef rt = RL.type ? RL.type : (RL.synth_ref ? RL.synth_pointee : TypeRef{});
            while (rt && (rt.kind() == LogosType::Kind::Ref || rt.kind() == LogosType::Kind::MutRef)) rt = rt.pointee();
            auto bit = rt && rt.kind() == LogosType::Kind::TypeVar
                ? b_.tv_bound_lts.find(std::string(rt.type_var_name())) : b_.tv_bound_lts.end();
            auto tlp = t.callee_fn.impl_lifetimes();   // the trait's own lifetimes, in order
            if (bit != b_.tv_bound_lts.end() && size_t(t.recv_bound) < bit->second.size() &&
                bit->second[t.recv_bound].size() == tlp.size())
                for (size_t k = 0; k < tlp.size(); ++k)
                    if (!tlp[k].empty()) trait_lt_as[quoted_lt_(tlp[k])] = bit->second[t.recv_bound][k];
        }
        auto caller_named = [&](const std::string& l) -> uint32_t {
            if (!t.trait_decl || l.size() < 2 || l[0] != '\'' || l == "'static" || callee_own_lts.count(l))
                return UINT32_MAX;
            const std::string& nl = trait_lt_as.count(l) ? trait_lt_as[l] : l;
            auto it = named_origin_.find(nl);
            return it == named_origin_.end() ? UINT32_MAX : it->second;
        };
        // THROUGH THE RECEIVER'S BOUND: `foo.bar(baz)` with `foo: F`, `F: Foo<&'x
        // i64>` and `fn bar(self, baz: T)` — `T` IS the bound's `&'x i64`, whose
        // region the receiver carries (walk_type's TypeVar arm), so what `baz`
        // holds must live in it.
        if (t.trait_decl && t.recv_bound >= 0 && !t.args.empty() && t.args[0].place.valid() &&
            t.args[0].place.proj.empty()) {
            TypeRef rt = b_.locals[t.args[0].place.local].type;
            if (rt && (rt.kind() == LogosType::Kind::Ref || rt.kind() == LogosType::Kind::MutRef)) rt = rt.pointee();
            auto bit = rt && rt.kind() == LogosType::Kind::TypeVar
                ? b_.tv_bounds.find(std::string(rt.type_var_name())) : b_.tv_bounds.end();
            if (bit != b_.tv_bounds.end() && size_t(t.recv_bound) < bit->second.size()) {
                size_t base = 0;
                for (int bi = 0; bi < t.recv_bound; ++bi)
                    for (auto a : bit->second[bi].second) { size_t n = 0; count_only(a, n); base += n; }
                const auto& bargs = bit->second[t.recv_bound].second;
                std::vector<size_t> arg_off;
                { size_t o = base; for (auto a : bargs) { arg_off.push_back(o); size_t n = 0; count_only(a, n); o += n; } }
                std::vector<uint32_t> recv;
                for (auto& sr : srcs) if (sr.label.starts_with("T:Self:")) recv.push_back(sr.origin);
                std::vector<std::string> ttps;
                for (auto tp : t.callee_fn.type_params()) ttps.emplace_back(tp.name());
                for (auto& sr : srcs) {
                    if (!sr.label.starts_with("T:") || sr.label.starts_with("T:Self:")) continue;
                    auto c2 = sr.label.find(':', 2);
                    if (c2 == std::string::npos) continue;
                    std::string tpn = sr.label.substr(2, c2 - 2);
                    size_t k = size_t(std::stoul(sr.label.substr(c2 + 1)));
                    for (size_t i = 1; i < ttps.size() && i - 1 < bargs.size(); ++i)
                        if (ttps[i] == tpn && arg_off[i - 1] + k < recv.size())
                            subset(sr.origin, recv[arg_off[i - 1] + k], p);
                }
            }
        }
        // A parameter position the CALLEE declares `'static` takes only
        // 'static data, whoever calls it (`keep(p: *const &'static i64)`).
        if (auto st = named_origin_.find("'static"); st != named_origin_.end())
            for (auto& sr : srcs)
                if (sr.label == "'static") subset(sr.origin, st->second, p);
        // THE CALLEE'S `where 'x: 'y` BINDS ITS ARGUMENTS: what the caller passes
        // at `'x` must outlive what it passes at `'y` (`check(x, y)` with
        // `'a: 'b`), and `'x: 'static` makes the `'x` argument 'static.
        if (!indirect && t.callee_fn) {
            auto q = [](std::string_view n) { std::string r(n); if (!r.empty() && r[0] != '\'') r = "'" + r; return r; };
            for (auto [lo, sh] : t.callee_fn.lifetime_outlives()) {
                if (lo.starts_with("T:")) continue;
                const std::string L = q(lo), S = q(sh);
                if (L == S) continue;
                if (S == "'static") {
                    if (auto st = named_origin_.find("'static"); st != named_origin_.end())
                        for (auto& sr : srcs) if (sr.label == L) subset(sr.origin, st->second, p);
                    continue;
                }
                for (auto& a : srcs) {
                    if (a.label != L) continue;
                    for (auto& b : srcs) if (b.label == S) subset(a.origin, b.origin, p);
                }
            }
        }
        if (t.trait_decl) {
            for (auto& sr : srcs)
                if (uint32_t no = caller_named(sr.label); no != UINT32_MAX) subset(sr.origin, no, p);
            for (size_t j = 0; j < dst.os.size() && j < lret.size(); ++j)
                if (uint32_t no = caller_named(lret[j]); no != UINT32_MAX) subset(no, dst.os[j], p);
        }
        if (indirect)
            for (auto& sr : srcs)
                if (auto it = named_origin_.find(sr.label); it != named_origin_.end())
                    subset(sr.origin, it->second, p);

        for (size_t a = 0; a < srcs.size(); ++a)
            for (size_t b = 0; b < srcs.size(); ++b) {
                if (a == b || !srcs[b].inv || srcs[a].label != srcs[b].label) continue;
                const std::string& lb = srcs[a].label;
                bool identity = lb.starts_with("T:") || (lb.size() > 1 && lb[0] == '\'' && lb != "'static" &&
                                                        lb[1] != '%');
                if (identity) subset(srcs[a].origin, srcs[b].origin, p);
            }
        if (std::getenv("LOGOS_BIR_LABELS")) {
            std::string m = "[labels] " + t.callee + " ret:";
            for (auto& x : lret) m += " '" + x + "'";
            m += " srcs:";
            for (auto& x : srcs) m += " '" + x.label + "'" + (x.outer_self ? "(self)" : "");
            std::fprintf(stderr, "%s\n", m.c_str());
        }
        // The callee's `T: 'a` bounds, as ("T:<name>", "'a") (mono_clone carries
        // them on the instance, #462).
        std::set<std::pair<std::string, std::string>> tp_outlives;
        if (!indirect && t.callee_fn)
            for (auto [lo, sh] : t.callee_fn.lifetime_outlives())
                if (lo.starts_with("T:")) {
                    std::string S(sh);
                    if (!S.empty() && S[0] != '\'') S = "'" + S;
                    tp_outlives.emplace(std::string(lo), S);
                }
        std::set<size_t> ambiguous_args;
        bool narrow = false;
        if (!self_ref && t.flow && t.flow->available) {
            std::set<size_t> args_with_lt;
            for (size_t i = 0, si = 0; i < t.args.size(); ++i) {
                const auto& a = t.args[i];
                if (a.k == bir::Operand::K::Const || !a.place.valid()) continue;
                size_t n = place_origins(a.place).os.size();
                for (size_t k = 0; k < n; ++k, ++si)
                    if (std::find(elided_positions.begin(), elided_positions.end(), si) != elided_positions.end())
                        args_with_lt.insert(i);
            }
            if (args_with_lt.size() > 1) {
                narrow = true;
                for (size_t i : args_with_lt)
                    if (i < 64 && ((t.flow->to_result >> i) & 1u)) ambiguous_args.insert(i);
            }
        }
        // The callee's `'x: 'y` between ITS OWN lifetimes, transitively closed:
        // an argument at `'x` reaches a result at `'y` (`fn f<'x, 'y>(a: &'x T)
        // -> &'y T where 'x: 'y` returns `a`; an impl's implied `'b: 'a` from
        // `Foo<'a, 'b>` joins the same list). Matching labels alone left the
        // result unrelated to `a`, and the caller kept it past `a`'s scope.
        std::set<std::pair<std::string, std::string>> lt_outlives;
        if (!indirect && t.callee_fn) {
            auto q = [](std::string_view n) { std::string r(n); if (!r.empty() && r[0] != '\'') r = "'" + r; return r; };
            for (auto [lo, sh] : t.callee_fn.lifetime_outlives())
                if (!lo.starts_with("T:") && q(lo) != q(sh)) lt_outlives.emplace(q(lo), q(sh));
            for (bool grew = true; grew;) {
                grew = false;
                for (auto& [a, b] : std::vector<std::pair<std::string, std::string>>(lt_outlives.begin(), lt_outlives.end()))
                    for (auto& [c, d] : std::vector<std::pair<std::string, std::string>>(lt_outlives.begin(), lt_outlives.end()))
                        if (b == c && a != d && lt_outlives.emplace(a, d).second) grew = true;
            }
        }
        // Map each source origin back to its argument index for the narrowing.
        std::vector<size_t> src_arg;
        for (size_t i = 0; i < t.args.size(); ++i) {
            const auto& a = t.args[i];
            if (a.k == bir::Operand::K::Const || !a.place.valid()) continue;
            size_t n = place_origins(a.place).os.size();
            for (size_t k = 0; k < n; ++k) src_arg.push_back(i);
        }
        for (size_t j = 0; j < dst.os.size(); ++j) {
            const std::string& L = lret[j];
            // A region the result type's DEFINITION writes `'static` (a hidden
            // field, labelled "~" like any other) takes no argument's data:
            // it is 'static, tied so at every point.
            if (def_static_origins_.count(dst.os[j])) continue;
            // A result position the callee declares `'static` holds 'static
            // data; behind `&mut` (invariant) it IS 'static, so the caller's
            // `Invariant<'a>` cannot take it unless 'a is 'static.
            if (L == "'static") {
                if (auto st = named_origin_.find("'static"); st != named_origin_.end()) {
                    subset(st->second, dst.os[j], p);
                    if (dst.inv[j]) subset(dst.os[j], st->second, p);
                }
                continue;
            }
            // A hidden region behind `&mut` in the result, with a hidden region
            // behind `&mut` among the arguments: those are the same position
            // of the same unnameable region, and ONLY they feed it. Letting
            // every source in as well (the "~" default below) put the
            // argument's own `&mut` loan into the region it is then tied back
            // to, so `vs` held the loan of itself (bc_flow_mask/a1_loopbreak).
            bool hidden_identity = false;
            if (L == "~" && dst.inv[j])
                for (auto& sr : srcs) if (sr.inv && sr.label == "~") { hidden_identity = true; break; }
            // A result position of a type parameter no parameter mentions
            // (`collect<C: FromIterator<Item>>(self) -> C`): Rust fixes C by
            // trait selection on a bound relating it to the arguments
            // (`Vec<&'a T>: FromIterator<&'a T>`), which labels cannot follow,
            // so every argument region may flow into it.
            // A parameter NO BOUND relates (`export<I: ?Sized>(&mut self) -> Ref<I>`)
            // takes nothing: its regions are the caller's choice at the call
            // (rustc: a fresh region variable), and no argument can reach them.
            bool unsourced_tp = false, unrelated_tp = false;
            if (!indirect && L.starts_with("T:") && L.rfind(':') > 1) {
                const std::string tp = L.substr(2, L.rfind(':') - 2);
                unsourced_tp = tp != "Self" &&
                    std::none_of(pdecl.begin(), pdecl.end(), [&](TypeRef pt) { return mentions_type_var_(pt, tp); });
                if (unsourced_tp && t.callee_fn) unrelated_tp = !bounds_relate_tp_(t.callee_fn, tp);
            }
            for (size_t si = 0; si < srcs.size(); ++si) {
                const Src& sr = srcs[si];
                bool from = false;
                if (hidden_identity) from = sr.inv && sr.label == "~";
                else if (L == "?" || sr.label == "?") from = true;
                else if (L.empty() || L == "~") {
                    // A hidden region in the result (`-> W` with `struct W { p:
                    // &mut i64 }`) is an ELIDED one: it follows the elision
                    // rule below like a written `&`, and it also takes any
                    // hidden region among the arguments (`fn id(b: B) -> B`).
                    // Letting every source in ignored the narrowing, and
                    // `keep(&mut b, &mut a) -> W` held `a` as well as `b`.
                    // (So does what a type parameter brought in: nothing in
                    // the signature separates it from the hidden region.)
                    if (L == "~" && (sr.label == "~" || sr.label.starts_with("T:"))) { from = true; }
                    else
                    // Elided result lifetime: from `&self`'s own lifetime,
                    // else from the one input lifetime, else from all.
                    if (self_ref) from = sr.outer_self;
                    else from = std::find(elided_positions.begin(), elided_positions.end(), si) !=
                                elided_positions.end() &&
                                (!narrow || ambiguous_args.count(src_arg[si]));
                    // ⚠ DO NOT NARROW THIS BY THE BODY SUMMARY. Tried and
                    // REFUTED, 2026-09-21, and the refutation is worth more
                    // than the attempt. The idea: a HIDDEN result region (`~`)
                    // is not a written contract, so the body should be the
                    // evidence — and `narrow` above consults the summary only
                    // when TWO OR MORE arguments are candidates, leaving the
                    // one-argument case tied unconditionally (`fn tvb(tag: i64,
                    // s: str) -> MyAny` holds `s` although its body returns
                    // `MyAny::Pod`; pass/bc_argcomp_tvbuild_byvalue_fat_admit is
                    // refused by this checker today because of it).
                    //
                    // MEASURED: clearing `from` when `to_result` has no bit for
                    // the argument closed that one over-refusal and OPENED SIX
                    // MISSES. Adding `!self_ref` recovered five — they were
                    // `&self` methods whose result legitimately holds the
                    // receiver (`fn mk(&self) -> B`, `cr.iter()`). The sixth
                    // survived and is the real answer: `fn thru(b: &B) -> B {
                    // return B { p: b.p }; }` summarises `to_result=0` with
                    // `available=1` — the body plainly stores `b.p` into the
                    // result. The summary's `taint_of` FieldRead arm
                    // short-circuits on `stored_shared_extract` (#77 r2 SEED),
                    // which is the right answer to the CHECKER's question
                    // ("where does a new loan root?") and the wrong answer to
                    // the SUMMARY's ("does a loan rooted at parameter i reach
                    // the result?"). One predicate, two notions.
                    //
                    // SO THE BIT UNDER-REPORTS, AND `narrow` ABOVE ALREADY
                    // TRUSTS IT: the two-argument spelling of that same program
                    // is a LIVE PERMISSIVE HOLE in this checker — `thru2(&b0,
                    // &bx); c.bump(); *b1.p` is admitted here and refused by the
                    // counter-based one. Rowed rather than patched: the repair
                    // is in the summary, which the OLD checker also consumes, so
                    // it moves verdicts on both sides and is priced on its own.
                } else if (unrelated_tp) {
                    from = false;
                } else if (unsourced_tp) {
                    from = sr.label != "'static";
                } else {
                    // Or what a type parameter brought in, where the callee
                    // bounds it by this region: `erase<'a, T: X + 'a>(v: T) ->
                    // Box<dyn X + 'a>` returns v's regions under 'a.
                    from = sr.label == L || lt_outlives.count({sr.label, L}) ||
                           (sr.label.starts_with("T:") && sr.label.rfind(':') > 1 &&
                            tp_outlives.count({sr.label.substr(0, sr.label.rfind(':')), L}));
                }
                if (from) {
                    subset(sr.origin, dst.os[j], p);
                    // A position behind `&mut` is invariant: the result's region
                    // IS the argument's (`index(&vs) -> &T` with T = `&mut
                    // Vec<&'y C>`: a store through the result lands in vs's 'y).
                    // Only where the match is an IDENTITY (the same type
                    // parameter's position, or the same named lifetime); the
                    // elided-result fallback relates every elided input and
                    // is an approximation, which must stay one-way.
                    if (dst.inv[j] && !L.empty() && L != "?" && L != "~" && sr.label == L)
                        subset(dst.os[j], sr.origin, p);
                    // A HIDDEN region ("~": a loan-carrying type that declares
                    // no lifetime, so the signature cannot name it) behind
                    // `&mut` on BOTH sides: `fn pick(v: &mut Vec<B>) -> &mut
                    // Vec<B>`. Rust would make the author name it and the two
                    // positions would be one region; with nothing written, a
                    // store through the result must be assumed to land in the
                    // argument. Hidden-to-hidden only, so a borrow's own region
                    // is never tied to what it points at.
                    else if (dst.inv[j] && sr.inv && L == "~" && sr.label == "~")
                        subset(dst.os[j], sr.origin, p);
                }
            }
        }
        return true;
    }

    // ── paths (moves / initialisation) ──
    // A move path is a local plus field projections, up to the first deref
    // or index. Returns ~0u when the place has no path (a temp-free const).
    // Move paths follow fields and the owning `*` of a Box (ADR 0028:
    // `(*b).s` is `b.*.s`); any other projection ends the path.
    // `exact`, when asked for, says whether EVERY projection became a path
    // segment. A truncated path names a container, not the written place.
    // `moved`: the place is the operand of a MOVE. Only then may an index
    // EXPRESSION with a literal (`xs[0]`) name its element — moving out of an
    // array by index is illegal in Rust (E0508), so a legal one is sema's
    // desugaring of `let [a, b] = xs;`, i.e. a pattern that lost its mark.
    // Anywhere else an index expression is MIR's `a[_]` and names the array.
    uint32_t path_of(const bir::Place& p, bool* exact = nullptr, bool moved = false) {
        if (exact) *exact = true;
        std::string key = "v" + std::to_string(p.local);
        uint32_t id = intern_path(key, ~0u, p.local);
        TypeRef t = b_.locals[p.local].synth_ref ? TypeRef{} : b_.locals[p.local].type;
        for (auto& pj : p.proj) {
            std::string seg;
            if (pj.k == bir::Proj::K::Field) {
                seg = pj.field;
                t = pj.ty ? pj.ty : field_type_(t, pj.field);
            } else if (pj.k == bir::Proj::K::Deref && is_box(t)) {
                seg = "*";
                t = pj.ty ? pj.ty : (t.type_args().empty() ? TypeRef{} : t.type_args()[0]);
            } else if (pj.k == bir::Proj::K::Index && pj.const_index >= 0 && !pj.from_end && t &&
                       t.kind() == LogosType::Kind::Array && (pj.pattern || moved)) {
                // ⚠ `!from_end`: an offset from the END is a different element
                // from the same offset from the start unless the length is
                // known, and it must not be given that element's move path. A
                // Subslice names a RANGE and has no single path either. Both
                // fall to the `break` below, which truncates to the container —
                // the conservative direction for a move.
                seg = "[" + std::to_string(pj.const_index) + "]";
                t = pj.ty ? pj.ty : t.elem();
            // ⚠ A Subslice gets NO path of its own, on purpose. Giving it one
            // made `a[2..3]` and `a[2]` distinct paths and MEASURED as four
            // missed moves — trading an over-refusal for silence, which is the
            // worse direction. A rest binding TAKEN BY VALUE over an array of
            // known length is bound to an AGGREGATE of the elements it covers
            // instead (see the Slice pattern arm), so each element moves by its
            // own precise path and this projection never reaches a move path.
            // Through a REFERENCE it stays here and truncates, which is the
            // conservative direction for a loan.
            } else {
                if (exact) *exact = false;
                break;
            }
            std::string child = key + "." + seg;
            id = intern_path(child, id, p.local);
            if (pj.k == bir::Proj::K::Deref) box_deref_paths_.insert(id);
            key = std::move(child);
        }
        return id;
    }
    uint32_t intern_path(const std::string& key, uint32_t parent, bir::LocalId l) {
        auto it = path_ids_.find(key);
        if (it != path_ids_.end()) return it->second;
        uint32_t id = static_cast<uint32_t>(paths_.size());
        std::string shown = b_.locals[l].name + key.substr(key.find('.') == std::string::npos ? key.size() : key.find('.'));
        // The key joins every segment with '.', which is right for a FIELD and
        // wrong on screen for an ELEMENT: the reader wrote `a[2]`, not `a.[2]`.
        for (size_t at; (at = shown.find(".[")) != std::string::npos;) shown.erase(at, 1);
        paths_.emplace_back(std::move(shown), parent);
        path_ids_.emplace(key, id);
        if (parent == ~0u) row("path_is_var", {pa(id), var(l)});
        else row("child_path", {pa(id), pa(parent)});
        return id;
    }

    // ── accesses ──
    enum class Access : uint8_t { Read, WriteShallow, WriteDeep, StorageDead, DropNoGlue, ReadShallow };
    struct Acc { uint32_t point; bir::Place place; Access kind; int32_t self_loan; bool mut_only = false; };
    std::vector<Acc> accesses_;
    // (loan, point) -> the access that invalidated it; see invalidations().
    std::map<std::pair<uint32_t, uint32_t>, Acc> why_;
    // Points inside a block that ends in `return`. A loan killed by a
    // StorageDead THERE was still live when the function returned, which is
    // what "returns a reference to a local" means.
    std::set<uint32_t> return_points_;
    std::set<uint32_t> drop_points_;   // points of a `Drop` statement
    std::set<uint32_t> replace_points_;   // those whose Drop is an assignment's (Stmt::replace)
    void access(uint32_t p, const bir::Place& pl, Access k, int32_t self_loan = -1) {
        accesses_.push_back({p, pl, k, self_loan});
    }
    void use_var(bir::LocalId l, uint32_t p) { row("var_used_at", {var(l), pt(p)}); }
    // A read of every local a place mentions: its root and its index locals.
    void use_place(const bir::Place& pl, uint32_t p) {
        use_var(pl.local, p);
        for (auto& pj : pl.proj) if (pj.k == bir::Proj::K::Index && pj.index != bir::kNoLocal) use_var(pj.index, p);
    }
    void read_operand(const bir::Operand& op, uint32_t p) {
        if (op.k == bir::Operand::K::Const || !op.place.valid()) return;
        use_place(op.place, p);
        uint32_t path = path_of(op.place, nullptr, op.k == bir::Operand::K::Move);
        row("path_accessed_at_base", {pa(path), pt(p)});
        if (op.k == bir::Operand::K::Move && derefs_through(op.place))
            row("move_out_of_ref", {pa(path), pt(p)});
        else if (op.k == bir::Operand::K::Move && !is_raw_pointer_primitive() &&
                 moves_through_raw_deref(op.place)) {
            row("move_out_of_ref", {pa(path), pt(p)});
            raw_move_paths_.insert(path);
        }
        if (op.k == bir::Operand::K::Move && field_of_drop_type(op.place))
            row("move_out_of_drop", {pa(path), pt(p)});
        if (op.k == bir::Operand::K::Move && !has_borrowing_deref(op.place)) {
            access(p, op.place, Access::WriteDeep);
            row("path_moved_at_base", {pa(path), pt(p)});
        } else {
            access(p, op.place, Access::Read);
        }
    }
    void write_place(const bir::Place& dest, uint32_t p) {
        for (auto& pj : dest.proj) if (pj.k == bir::Proj::K::Index && pj.index != bir::kNoLocal) use_var(pj.index, p);
        if (dest.proj.empty()) row("var_defined_at", {var(dest.local), pt(p)});
        else use_var(dest.local, p);   // writing through / into it uses it
        access(p, dest, Access::WriteShallow);
        kill_loans(dest, p);
        if (derefs_through(dest) & 1u) row("shared_deref_write", {var(dest.local), pt(p)});
        bool exact = true;
        const uint32_t dpath = path_of(dest, &exact);
        if (!has_borrowing_deref(dest) && !exact) {
            // A WRITE TO `a[i]` IS NOT AN ASSIGNMENT OF `a`. The element has no
            // move path of its own, so the path truncated to the container —
            // and assigning the container would REINITIALISE all of it, hiding
            // a pattern's earlier move of `a[2]`. rustc reads it the other way:
            // writing an element USES the array and needs it whole (E0382 "use
            // of partially moved value"). Same row as a write through a pointer.
            row("path_accessed_at_base", {pa(dpath), pt(p)});
        } else if (!has_borrowing_deref(dest)) {
            row("path_assigned_at_base", {pa(dpath), pt(p)});
        }
        if (!has_borrowing_deref(dest)) {
            if (!dest.proj.empty() && !b_.locals[dest.local].is_mut &&
                b_.locals[dest.local].kind != bir::LocalKind::Temp)
                row("immutable_write", {var(dest.local), pt(p)});
        } else {
            // A write THROUGH a reference reads the reference: `src.0 = 66`
            // after `let moved = src;` is a use of the moved `src`. path_of
            // stops at the borrowing deref, so this is the pointer's own path.
            row("path_accessed_at_base", {pa(path_of(dest)), pt(p)});
        }
    }
    void kill_loans(const bir::Place& dest, uint32_t p) {
        for (uint32_t i = 0; i < loans_.size(); ++i) {
            // A loan issued by this very statement (`r = &mut *r`) is not
            // killed by the assignment that stores it.
            if (loans_[i].issue == p) continue;
            const bir::Place& lp = loans_[i].place;
            if (lp.local != dest.local || lp.proj.size() < dest.proj.size()) continue;
            bool prefix = true;
            for (size_t k = 0; k < dest.proj.size() && prefix; ++k)
                prefix = same_proj(lp.proj[k], dest.proj[k]);
            if (prefix) row("loan_killed_at", {l(i), pt(p)});
        }
    }
    static bool same_proj(const bir::Proj& a, const bir::Proj& b) {
        if (a.k != b.k) return false;
        if (a.k == bir::Proj::K::Field) return a.field == b.field;
        if (a.k == bir::Proj::K::Index && a.const_index >= 0 && b.const_index >= 0)
            return a.const_index == b.const_index;
        return true;
    }
    bool is_union_type(TypeRef t) const {
        if (!t || t.kind() != LogosType::Kind::Struct) return false;
        std::string want = concrete_struct_name(t);
        if (auto it = struct_def_find(ts_.struct_by_name, t, want); it != ts_.struct_by_name.end()) return it->second.is_union();
        if (auto it = struct_def_find(ts_.spec_by_name, t, want); it != ts_.spec_by_name.end()) return it->second.is_union();
        return false;
    }
    // Two places may denote overlapping memory. Distinct fields are disjoint,
    // except the fields of a UNION, which share their storage: a borrow of
    // `u.s.a` and one of `u.z.c` overlap whatever follows the union's field.
    bool overlap(const bir::Place& a, const bir::Place& b) const {
        if (a.local != b.local) return false;
        size_t n = std::min(a.proj.size(), b.proj.size());
        TypeRef t = b_.locals[a.local].synth_ref ? TypeRef{} : b_.locals[a.local].type;
        for (size_t k = 0; k < n; ++k) {
            const auto& x = a.proj[k];
            const auto& y = b.proj[k];
            if (x.k == bir::Proj::K::Field && y.k == bir::Proj::K::Field && x.field != y.field)
                return is_union_type(t);
            if (x.k == bir::Proj::K::Index && y.k == bir::Proj::K::Index && x.pattern && y.pattern &&
                x.const_index >= 0 && y.const_index >= 0 && x.from_end == y.from_end &&
                x.const_index != y.const_index)
                return false;   // two pattern elements of one array
            // One element from the START (offset s) and one from the END (the
            // j-th last) of a pattern with min_length m are apart when s < m - j
            // — MIR's ConstantIndex rule: `[first, .., last]`.
            if (x.k == bir::Proj::K::Index && y.k == bir::Proj::K::Index && x.pattern && y.pattern &&
                x.const_index >= 0 && y.const_index >= 0 && x.from_end != y.from_end) {
                const auto& st = x.from_end ? y : x;
                const auto& en = x.from_end ? x : y;
                const int64_t m = std::max(st.min_length, en.min_length);
                if (m >= 0 && st.const_index < m - en.const_index) return false;
            }
            // A REST (Subslice [start, len - end)) and a pattern element outside
            // it: a prefix element before `start`, a suffix element within the
            // last `end`: `[first, rest @ ..]`.
            if ((x.k == bir::Proj::K::Subslice && y.k == bir::Proj::K::Index && y.pattern) ||
                (y.k == bir::Proj::K::Subslice && x.k == bir::Proj::K::Index && x.pattern)) {
                const auto& ss = x.k == bir::Proj::K::Subslice ? x : y;
                const auto& el = x.k == bir::Proj::K::Subslice ? y : x;
                if (ss.from_end && ss.const_index >= 0 && ss.sub_to >= 0 && el.const_index >= 0) {
                    if (!el.from_end && el.const_index < ss.const_index) return false;
                    if (el.from_end && el.const_index <= ss.sub_to) return false;
                }
            }
            // ⚠ `x.from_end != y.from_end` FALLS THROUGH TO OVERLAP ON PURPOSE:
            // `a[2]` and the element 1 FROM THE END are the same element of a
            // 3-array and different elements of a 4-array, and the length is
            // not known here. A Subslice names a RANGE and overlaps anything
            // this walk cannot separate, which is the default below.
            if (x.k == bir::Proj::K::Deref)
                t = x.ty ? x.ty : (t && t.pointee() ? TypeRef(t.pointee()) : TypeRef{});
            else if (x.k == bir::Proj::K::Field)
                t = x.ty ? x.ty : (t ? field_type_(t, x.field) : TypeRef{});
            else
                t = x.ty ? x.ty : (t && t.kind() == LogosType::Kind::Array ? t.elem() : TypeRef{});
        }
        return true;
    }
    // Does the extension from `shorter` to `longer` pass through the deref of a
    // SHARED reference? If it does, the two places are NOT in the same borrow
    // tree: what is reached past a `&T` is reachable only by reading that
    // reference, and the holder of `shorter` cannot write it.
    //
    // THE DEFECT THIS CLOSES: `let a = &(*w.v).a;` with `w: W<&P>`, then
    // `w = W { v: &s2, .. };`. The loan's path is `(*w.v).a` and it is rooted at
    // `s1`, not at `w` — overwriting `w` swaps the POINTER and does not touch
    // `*w.v`. The assignment's `drop w` is lowered as a DEEP write, which hit
    // everything overlapping, so the loan died and `*a` on the next line was
    // refused. rustc accepts the program (MEASURED); its own `places_conflict`
    // stops the walk at a shared deref for exactly this reason.
    bool extends_through_shared_deref(const bir::Place& longer, const bir::Place& shorter) const {
        if (longer.local != shorter.local) return false;
        if (longer.proj.size() <= shorter.proj.size()) return false;
        if (b_.locals[longer.local].synth_ref) return false;
        // ⚠ NOT WHEN A DESTRUCTOR CAN READ IT. A deep write is also how a DROP
        // is modelled, and rustc's dropck says a `Drop` impl observes what it
        // can name through `self` — including what a shared field points at. So
        // the exemption is withheld for a type whose drop reaches a reference;
        // `bir_drop_observes_borrow` is the same predicate the checker already
        // uses for that question, so the two cannot drift apart.
        {
            TypeRef at = shorter.proj.empty() ? b_.locals[shorter.local].type
                                              : shorter.proj.back().ty;
            if (bir_drop_observes_borrow(at, prog_, ts_)) return false;
        }
        TypeRef t = b_.locals[longer.local].type;
        for (size_t k = 0; k < longer.proj.size(); ++k) {
            const auto& pj = longer.proj[k];
            if (!t) return false;
            if (pj.k == bir::Proj::K::Deref) {
                const bool shared = t.kind() == LogosType::Kind::Ref ||
                                    (t.handle_kind().borrowed() && !t.handle_kind().mut);
                if (shared && k >= shorter.proj.size()) return true;
                if (t.kind() == LogosType::Kind::Ptr) return false;   // raw: outside the borrow system
                t = pj.ty ? pj.ty : t.pointee();
            } else if (pj.k == bir::Proj::K::Field) {
                t = pj.ty ? pj.ty : field_type_(t, pj.field);
            } else {
                t = pj.ty ? pj.ty : (t.kind() == LogosType::Kind::Array ? t.elem() : TypeRef{});
            }
        }
        return false;
    }
    // `longer` extends `shorter` with no deref in the extension.
    static bool extends_without_deref(const bir::Place& longer, const bir::Place& shorter) {
        if (longer.proj.size() < shorter.proj.size()) return false;
        for (size_t k = shorter.proj.size(); k < longer.proj.size(); ++k)
            if (longer.proj[k].k == bir::Proj::K::Deref) return false;
        return true;
    }
    // The same, but a Box's deref is part of its owner: the owner's storage ending ends the pointee.
    bool extends_without_borrowing_deref(const bir::Place& longer, const bir::Place& shorter) const {
        if (longer.proj.size() < shorter.proj.size()) return false;
        for (size_t k = shorter.proj.size(); k < longer.proj.size(); ++k)
            if (TypeRef t = k ? longer.proj[k - 1].ty : b_.locals[longer.local].type;
                longer.proj[k].k == bir::Proj::K::Deref && !is_box(t)) return false;   // a Box frees its content
        return true;
    }
    void invalidations() {
        for (auto& a : accesses_) {
            for (uint32_t i = 0; i < loans_.size(); ++i) {
                const Loan& L = loans_[i];
                // ⚠ THE BORROW ITSELF, ONE ITERATION AGO. A loan is in its origin
                // from its own issue point on, so checking it against the access
                // that issues it would refuse every borrow. But in a LOOP the
                // same statement issues the same loan again, and the previous
                // one may still be held (`strings.push(foo.get_string())`:
                // rustc E0499). At the statement's START the new loan does not
                // exist yet — only one carried round the back edge can be there
                // — so the self-conflict is checked at START (Mid - 1).
                // Only at the ISSUE point: a two-phase loan's ACTIVATION is an
                // access that names the same loan later, where it is certainly
                // live — that one is still skipped.
                if (int32_t(i) == a.self_loan && L.issue != a.point) continue;
                const bool self = L.issue == a.point;
                const uint32_t at = self ? a.point - 1 : a.point;
                if (self && a.point == 0) continue;
                if (!overlap(a.place, L.place)) continue;
                bool hit = false;
                switch (a.kind) {
                    case Access::ReadShallow:
                        // Only a loan of the place itself or of something it is
                        // inside of: `let r = &mut y.b; match y { .. }` reads y
                        // shallowly, and y.b's loan is not in its way.
                        if (L.place.proj.size() > a.place.proj.size()) break;
                        [[fallthrough]];
                    case Access::Read:
                        if (!L.mut_) break;
                        // Reads between a two-phase reservation and its
                        // activation are what two-phase borrowing allows.
                        if (L.activation != ~0u && point_order_[a.point] > point_order_[L.issue] &&
                            point_order_[a.point] < point_order_[L.activation]) break;
                        hit = true;
                        break;
                    case Access::WriteShallow:
                        // The written place, anything inside it without a
                        // deref, and anything it is inside of.
                        hit = extends_without_deref(L.place, a.place) ||
                              L.place.proj.size() <= a.place.proj.size();
                        break;
                    case Access::WriteDeep:
                        // …but not past a SHARED deref: see
                        // extends_through_shared_deref.
                        hit = !extends_through_shared_deref(L.place, a.place);
                        break;
                    case Access::StorageDead:
                        if (a.mut_only && !L.mut_) break;   // see the Return arm
                        [[fallthrough]];
                    // A DROP WITH NO DESTRUCTOR THAT CAN SEE A BORROW does not
                    // reach behind a reference (rustc's AccessDepth::Drop):
                    // `Pin<&mut T>` dropped after `&mut *self.pointer` was
                    // returned touches nothing the reborrow points at.
                    case Access::DropNoGlue:
                        hit = extends_without_borrowing_deref(L.place, a.place);
                        break;
                }
                if (hit) {
                    row("loan_invalidated_at", {l(i), pt(at)});
                    // ⚠ WHY the loan died is what the MESSAGE is made of, and it
                    // is known only here. The Datalog fact carries (loan,
                    // point); the kind of access, and whether that access was
                    // itself a borrow, decide between "cannot borrow as
                    // mutable", "cannot assign to", "cannot move" and "cannot
                    // use" — the wordings the corpus pins and the ones rustc
                    // uses. Keeping the first one per (loan, point): a later
                    // access at the same point cannot make the diagnosis more
                    // specific than the one that already fired.
                    why_.try_emplace({i, at}, a);
                }
            }
        }
    }

    // ── places behind raw pointers ──
    TypeRef field_type_(TypeRef st, std::string_view field) const {
        if (!st) return {};
        if (st.kind() == LogosType::Kind::Tuple) {
            auto elems = st.tuple_elems();
            uint32_t i = 0;
            for (char c : field) { if (c < '0' || c > '9') return {}; i = i * 10 + uint32_t(c - '0'); }
            return i < elems.size() ? elems[i] : TypeRef{};
        }
        if (st.kind() != LogosType::Kind::Struct) return {};
        std::string want = concrete_struct_name(st);
        auto look = [&](const auto& map) -> TypeRef {
            auto it = struct_def_find(map, st, want);
            if (it == map.end()) return {};
            for (auto& f : it->second.fields())
                if (f.name() == field) return f.type(pool_);
            return {};
        };
        if (TypeRef t = look(ts_.struct_by_name)) return t;
        return look(ts_.spec_by_name);
    }
    // Does the place go through a deref that does not own its target (a
    // reference or a raw pointer), as opposed to only through boxes?
    // The references a place is reached through, read off its types: bit 0 a
    // `&T` deref, bit 1 a `&mut T` deref. A Box deref is a move path and sets
    // nothing; a raw pointer, a synthesised autoref or an unknown type ends the
    // walk without an answer (nothing is guessed past it).
    unsigned derefs_through(const bir::Place& p) const {
        TypeRef t = b_.locals[p.local].type;
        if (b_.locals[p.local].synth_ref) return 0;
        unsigned out = 0;
        // bit 2: the place is inside a `static` item.
        if (b_.locals[p.local].static_addr && !p.proj.empty() && p.proj[0].k == bir::Proj::K::Deref)
            out |= 4u;
        for (auto& pj : p.proj) {
            if (!t) return out;
            if (pj.k == bir::Proj::K::Deref) {
                if (t.kind() == LogosType::Kind::Ref) out |= 1u;
                else if (t.kind() == LogosType::Kind::MutRef) out |= 2u;
                // A borrowed trait object (`&dyn Fn*`) is a reference: the fat
                // borrow IS the value, so its deref is a borrowing one and its
                // strength is the borrow's own.
                else if (t.handle_kind().borrowed()) out |= t.handle_kind().mut ? 2u : 1u;
                else if (t.kind() == LogosType::Kind::Ptr) return out & 4u;   // raw (thin or fat): outside the borrow system (a static's address is spelled as one)
                else if (!is_box(t)) return out;
                t = pj.ty ? pj.ty : (t.kind() == LogosType::Kind::Struct
                                         ? (t.type_args().empty() ? TypeRef{} : t.type_args()[0])
                                         : t.pointee());
            } else if (pj.k == bir::Proj::K::Field) {
                t = pj.ty ? pj.ty : field_type_(t, pj.field);
            } else {
                if (t.kind() == LogosType::Kind::Ptr) return out & 4u;   // `p[i]` on a raw pointer
                t = pj.ty ? pj.ty : (t.kind() == LogosType::Kind::Array || is_len_pointee(t)
                                         ? t.elem() : TypeRef{});
            }
        }
        return out;
    }
    // E0509: the place is a FIELD of a value whose own type implements Drop,
    // reached without leaving that value (a deref ends the walk: what lies
    // behind a pointer is not part of the owner). The destructor must see the
    // whole value, so nothing may be moved out of it first.
    bool field_of_drop_type(const bir::Place& p) const {
        TypeRef t = b_.locals[p.local].type;
        if (b_.locals[p.local].synth_ref) return false;
        bool hit = false;
        for (auto& pj : p.proj) {
            if (!t) return hit;
            if (pj.k == bir::Proj::K::Deref) {
                if (!is_box(t)) return hit;
                t = pj.ty ? pj.ty : (t.type_args().empty() ? TypeRef{} : t.type_args()[0]);
                hit = false;   // the Box's content is its own owner
            } else if (pj.k == bir::Proj::K::Field) {
                std::string owner = t.kind() == LogosType::Kind::Struct
                                        ? std::string(t.struct_name())
                                  : t.kind() == LogosType::Kind::Enum   ? std::string(t.enum_name())
                                                                        : std::string();
                if (!owner.empty() && has_drop_impl(ts_, t, owner)) hit = true;
                t = pj.ty ? pj.ty : field_type_(t, pj.field);
            } else {
                t = pj.ty ? pj.ty : (t.kind() == LogosType::Kind::Array ? t.elem() : TypeRef{});
            }
        }
        return hit;
    }
    bool has_borrowing_deref(const bir::Place& p) const {
        TypeRef t = b_.locals[p.local].type;
        bool synth = b_.locals[p.local].synth_ref;
        for (auto& pj : p.proj) {
            if (pj.k == bir::Proj::K::Deref) {
                if (synth || !is_box(t)) return true;
                t = pj.ty ? pj.ty : (t.type_args().empty() ? TypeRef{} : t.type_args()[0]);
            } else if (pj.k == bir::Proj::K::Field) {
                t = pj.ty ? pj.ty : field_type_(t, pj.field);
            } else {
                t = pj.ty ? pj.ty : (t && (t.kind() == LogosType::Kind::Array || is_len_pointee(t))
                                         ? t.elem() : TypeRef{});
            }
            synth = false;
        }
        return false;
    }
    // A place reached through `*p` with p a raw pointer: rustc does not check
    // loans there (the raw pointer took the place out of the borrow system).
    // A pointer whose deref is a REBORROW: `&'p T` (`&'p [T]` and `&'p Dst`
    // included, ADR 0055 D1), and a borrowed `&'p dyn Tr`. The reborrow
    // constraint listed only the first two, so `&*x` with `x: &'a dyn Tr`
    // issued a loan that forgot `'a`, and `-> &'b i64 { x.borrowed() }` went
    // unrefused.
    static bool is_borrowing_pointer(TypeRef t) {
        if (!t) return false;
        switch (t.kind()) {
            case LogosType::Kind::Ref: case LogosType::Kind::MutRef: return true;
            default: return false;
        }
    }
    // A `&T`, and the borrowed fat pointers written `&` (`&'a [T]`, `&'a dyn
    // Tr`): the deref that ends rustc's supporting-prefix walk. Only `Ref`
    // counted, so `&self.items[0]` with `items: &'a [i32]` walked on to `*self`
    // and demanded `'self: 'a`. A `&Dst` carries no mutability bit here and
    // stays non-shared (the walk goes on, which only refuses more).
    static bool is_shared_borrowing_pointer(TypeRef t) {
        if (!t || !is_borrowing_pointer(t)) return false;
        switch (t.kind()) {
            case LogosType::Kind::Ref:         return true;
            default: return false;
        }
    }
    // A MOVE out through a raw pointer written as a DEREF (`*x`, `(*x).f`) is
    // rustc's E0507 ("cannot move out of `*x` which is behind a raw pointer";
    // `ptr::read` is the legal way). An INDEX (`x[i]`, i.e. `(*x)[i]`) is Logos's
    // pointer-arithmetic read and stays allowed. The one place a deref-move is
    // DEFINED is `logos.lang.ptr` itself (`read`, `drop_in_place`), exempt below.
    // Judged at the LAST raw deref — the one that reaches the moved value: in
    // `self.buf[k]` with `self: *mut VecDeque<T>` the value is `(*buf)[k]`, an
    // index read; the earlier `*self` only reads the (Copy) pointer `buf`.
    bool moves_through_raw_deref(const bir::Place& p) const {
        TypeRef t = b_.locals[p.local].type;
        bool synth = b_.locals[p.local].synth_ref;
        int verdict = -1;   // -1 no raw deref seen, 0 indexed, 1 plain deref
        for (size_t k = 0; k < p.proj.size(); ++k) {
            const auto& pj = p.proj[k];
            if (pj.k == bir::Proj::K::Deref) {
                if (synth) { synth = false; t = pj.ty ? pj.ty : b_.locals[p.local].synth_pointee; continue; }
                if (t && t.kind() == LogosType::Kind::Ptr)
                    verdict = (k + 1 < p.proj.size() && p.proj[k + 1].k == bir::Proj::K::Index) ? 0 : 1;
                t = pj.ty ? pj.ty : (t ? t.pointee() : TypeRef{});
            } else if (pj.k == bir::Proj::K::Field) {
                t = pj.ty ? pj.ty : field_type_(t, pj.field);
            } else {
                t = pj.ty ? pj.ty : (t && (t.kind() == LogosType::Kind::Array || is_len_pointee(t))
                                         ? t.elem() : TypeRef{});
            }
        }
        return verdict == 1;
    }
    bool is_raw_pointer_primitive() const {
        return b_.name.find("logos.lang.ptr$") != std::string::npos;
    }
    bool through_raw_pointer(const bir::Place& p) const {
        TypeRef t = b_.locals[p.local].type;
        bool synth = b_.locals[p.local].synth_ref;
        for (auto& pj : p.proj) {
            if (pj.k == bir::Proj::K::Deref) {
                if (synth) { synth = false; t = pj.ty ? pj.ty : b_.locals[p.local].synth_pointee; continue; }
                if (t && t.kind() == LogosType::Kind::Ptr) return true;
                t = pj.ty ? pj.ty : (t ? t.pointee() : TypeRef{});
            } else if (pj.k == bir::Proj::K::Field) {
                t = pj.ty ? pj.ty : field_type_(t, pj.field);
            } else {
                t = pj.ty ? pj.ty : (t && (t.kind() == LogosType::Kind::Array || is_len_pointee(t))
                                         ? t.elem() : TypeRef{});
            }
        }
        return false;
    }

    // ── row helpers ──
    // ── initialisation as bitset dataflow (ADR 0028) ──────────────────────
    //
    // Maybe-initialised and maybe-uninitialised paths are forward "may"
    // dataflows over points x paths. As Datalog relations they cost a row per
    // (path, point): 14.8 M + 8.2 M rows on one 48 k-point body. rustc computes
    // them as bitset dataflow (MaybeInitializedPlaces / MaybeUninitializedPlaces)
    // and runs Polonius for loans only; this does the same, and hands the rules
    // exactly the three restrictions they consume:
    //   path_maybe_uninitialized_on_entry(X, Q)   X accessed at Q (move_errors)
    //   path_maybe_initialized_on_entry(X, P)     a variable's root path assigned
    //                                             at P (assign_twice, E0384)
    //   var_maybe_partly_initialized_on_exit(V, P) V's drop touches an origin
    //                                             (drop-liveness)
    // Transfer at a point q:
    //   init_exit   = assigned(q) U (init_in - moved(q) - dead(q))
    //   uninit_exit = moved(q)    U (uninit_in - assigned(q) - dead(q))
    // where assigned / moved reach every descendant path, a StorageDead every
    // path of its variable, and *_in(q) is the union over q's predecessors.
    void initialization() {
        auto num = [](const std::string& s) { return uint32_t(std::stoul(s.substr(1))); };
        const uint32_t npath = uint32_t(paths_.size());
        uint32_t npt = 0;
        std::vector<std::pair<uint32_t, uint32_t>> edges;
        std::vector<std::pair<uint32_t, uint32_t>> assigned, moved, accessed, accessed_shallow;
        std::vector<std::pair<uint32_t, uint32_t>> dead_var;   // (var, point)
        std::set<uint32_t> drop_vars;
        std::vector<uint32_t> var_of_root;                      // root path -> var
        var_of_root.assign(npath, ~0u);
        for (auto& [rel, vs] : rows_) {
            if (rel == "cfg_edge") {
                uint32_t a = num(vs[0]), b = num(vs[1]);
                edges.emplace_back(a, b);
                npt = std::max(npt, std::max(a, b) + 1);
            } else if (rel == "path_assigned_at_base") assigned.emplace_back(num(vs[0]), num(vs[1]));
            else if (rel == "path_moved_at_base") moved.emplace_back(num(vs[0]), num(vs[1]));
            else if (rel == "path_accessed_at_base") accessed.emplace_back(num(vs[0]), num(vs[1]));
            else if (rel == "path_accessed_shallow_at_base") accessed_shallow.emplace_back(num(vs[0]), num(vs[1]));
            else if (rel == "var_dead_at") dead_var.emplace_back(num(vs[0]), num(vs[1]));
            else if (rel == "drop_of_var_derefs_origin") drop_vars.insert(num(vs[0]));
            else if (rel == "path_is_var") var_of_root[num(vs[0])] = num(vs[1]);
        }
        if (npath == 0 || npt == 0) return;
        // Path tree: descendants of each path, paths of each variable.
        std::vector<std::vector<uint32_t>> kids(npath);
        std::vector<uint32_t> root(npath);
        for (uint32_t i = 0; i < npath; ++i) {
            if (paths_[i].second != ~0u) kids[paths_[i].second].push_back(i);
        }
        for (uint32_t i = 0; i < npath; ++i) {
            uint32_t r = i;
            while (paths_[r].second != ~0u) r = paths_[r].second;
            root[i] = r;
        }
        std::map<uint32_t, std::vector<uint32_t>> var_paths;   // var -> its paths
        for (uint32_t i = 0; i < npath; ++i)
            if (var_of_root[root[i]] != ~0u) var_paths[var_of_root[root[i]]].push_back(i);
        auto subtree = [&](uint32_t x, auto&& f) {
            std::vector<uint32_t> st{x};
            while (!st.empty()) {
                uint32_t y = st.back(); st.pop_back();
                f(y);
                for (uint32_t k : kids[y]) st.push_back(k);
            }
        };
        const size_t W = (npath + 63) / 64;
        auto bit_set = [&](std::vector<uint64_t>& v, size_t pt, uint32_t x) { v[pt * W + x / 64] |= 1ull << (x % 64); };
        auto bit_get = [&](const std::vector<uint64_t>& v, size_t pt, uint32_t x) {
            return (v[pt * W + x / 64] >> (x % 64)) & 1ull; };
        std::vector<uint64_t> g_asg(npt * W, 0), g_mov(npt * W, 0), g_dead(npt * W, 0),
                              g_realmov(npt * W, 0);
        for (auto& [x, q] : assigned) subtree(x, [&](uint32_t y) { bit_set(g_asg, q, y); });
        for (auto& [x, q] : moved)    subtree(x, [&](uint32_t y) { bit_set(g_mov, q, y); });
        for (auto& [x, q] : moved)
            if (!entry_uninit_.count({x, q})) subtree(x, [&](uint32_t y) { bit_set(g_realmov, q, y); });
        for (auto& [v, q] : dead_var)
            if (auto it = var_paths.find(v); it != var_paths.end())
                for (uint32_t y : it->second) bit_set(g_dead, q, y);
        std::vector<std::vector<uint32_t>> preds(npt), succs(npt);
        for (auto& [a, b] : edges) { preds[b].push_back(a); succs[a].push_back(b); }
        // Two forward may-dataflows, one worklist each.
        auto solve = [&](const std::vector<uint64_t>& gen, const std::vector<uint64_t>& kill1,
                         const std::vector<uint64_t>& kill2, std::vector<uint64_t>& exit) {
            exit.assign(npt * W, 0);
            std::vector<uint64_t> in(W);
            std::vector<char> queued(npt, 1);
            std::vector<uint32_t> work(npt);
            for (uint32_t i = 0; i < npt; ++i) work[i] = npt - 1 - i;
            while (!work.empty()) {
                uint32_t q = work.back(); work.pop_back(); queued[q] = 0;
                std::fill(in.begin(), in.end(), 0);
                for (uint32_t p : preds[q])
                    for (size_t w = 0; w < W; ++w) in[w] |= exit[p * W + w];
                bool changed = false;
                for (size_t w = 0; w < W; ++w) {
                    uint64_t nv = gen[q * W + w] | (in[w] & ~kill1[q * W + w] & ~kill2[q * W + w]);
                    if (nv != exit[q * W + w]) { exit[q * W + w] = nv; changed = true; }
                }
                if (changed)
                    for (uint32_t s2 : succs[q]) if (!queued[s2]) { queued[s2] = 1; work.push_back(s2); }
            }
        };
        std::vector<uint64_t> init_exit, uninit_exit, moved_exit;
        solve(g_asg, g_mov, g_dead, init_exit);
        solve(g_mov, g_asg, g_dead, uninit_exit);
        solve(g_realmov, g_asg, g_dead, moved_exit);
        auto on_entry = [&](const std::vector<uint64_t>& exit, uint32_t q, uint32_t x) {
            for (uint32_t p : preds[q]) if (bit_get(exit, p, x)) return true;
            return false;
        };
        std::set<std::pair<uint32_t, uint32_t>> seen;
        auto note_moved = [&](uint32_t y, uint32_t q) {
            maybe_moved_.insert({y, q});
            uint32_t r = y;
            while (box_deref_paths_.count(r) && on_entry(moved_exit, q, paths_[r].second)) r = paths_[r].second;
            if (r != y) moved_shown_.emplace(std::pair{y, q}, r);
        };
        for (auto& [xb, q] : accessed)
            subtree(xb, [&](uint32_t y) {
                if (on_entry(uninit_exit, q, y) && seen.emplace(y, q).second) {
                    row("path_maybe_uninitialized_on_entry", {pa(y), pt(q)});
                    if (on_entry(moved_exit, q, y)) note_moved(y, q);
                }
            });
        for (auto& [x, q] : accessed_shallow)   // the path itself, no subtree
            if (on_entry(uninit_exit, q, x) && seen.emplace(x, q).second) {
                row("path_maybe_uninitialized_on_entry", {pa(x), pt(q)});
                if (on_entry(moved_exit, q, x)) note_moved(x, q);
            }
        for (auto& [x, q] : assigned)
            if (paths_[x].second == ~0u && on_entry(init_exit, q, x))
                row("path_maybe_initialized_on_entry", {pa(x), pt(q)});
        for (auto& [x, q] : assigned)
            for (uint32_t a = paths_[x].second; a != ~0u; a = paths_[a].second)
                if (on_entry(uninit_exit, q, a)) {
                    row("partial_reinit", {pa(x), pt(q)});
                    partial_points_.insert(q);
                    if (on_entry(moved_exit, q, a)) partial_moved_.insert({x, q});
                    uint32_t r = x;   // only Box derefs up to the moved ancestor: rustc reports a use of it
                    while (r != a && box_deref_paths_.count(r)) r = paths_[r].second;
                    if (r == a && on_entry(moved_exit, q, a)) box_reinit_moved_.emplace(std::pair{x, q}, a);
                    break;
                }
        for (uint32_t v : drop_vars) {
            auto it = var_paths.find(v);
            if (it == var_paths.end()) continue;
            for (uint32_t q = 0; q < npt; ++q)
                for (uint32_t y : it->second)
                    if (bit_get(init_exit, q, y)) { row("var_maybe_partly_initialized_on_exit", {var(v), pt(q)}); break; }
        }
    }

    void row(const char* rel, std::initializer_list<std::string> vals) {
        rows_.emplace_back(rel, std::vector<std::string>(vals));
    }
    static std::string o(uint32_t x)  { return "o" + std::to_string(x); }
    static std::string l(uint32_t x)  { return "l" + std::to_string(x); }
    static std::string pt(uint32_t x) { return "p" + std::to_string(x); }
    static std::string pa(uint32_t x) { return "x" + std::to_string(x); }
    static std::string var(bir::LocalId x) { return "v" + std::to_string(x); }

    const bir::Body&                   b_;
    const lir::LProgram&               prog_;
    const TypeSets&                    ts_;
    const TypePoolImpl*                pool_;
    uint32_t                           n_origins_ = 0;
    std::unordered_map<bir::LocalId, OList> local_os_;
    std::vector<Loan>                  loans_;
    std::vector<std::pair<std::string, uint32_t>> paths_;   // display, parent
    std::unordered_map<std::string, uint32_t>     path_ids_;
    std::vector<std::pair<std::string, std::vector<std::string>>> rows_;
    std::vector<uint32_t>              point_order_;   // point id -> linear order
    std::vector<uint32_t>              point_lines_;
    std::vector<uint32_t>              point_place_lines_;

public:
    const std::vector<std::pair<std::string, std::vector<std::string>>>& rows() const { return rows_; }
};

void BirFacts::emit(dl::Database& db, dl::Symbols& syms) {
    // Points: block by block, statement by statement, Start then Mid.
    struct BP { uint32_t first = 0; uint32_t n = 0; };
    std::vector<BP> bp(b_.blocks.size());
    uint32_t np = 0;
    for (size_t bi = 0; bi < b_.blocks.size(); ++bi) {
        bp[bi].first = np;
        bp[bi].n = uint32_t(b_.blocks[bi].stmts.size() + 1) * 2;
        np += bp[bi].n;
    }
    point_order_.resize(np);
    point_lines_.resize(np);
    point_place_lines_.assign(np, 0);
    for (uint32_t i = 0; i < np; ++i) point_order_[i] = i;
    auto S = [&](size_t bi, size_t si) { return bp[bi].first + uint32_t(si) * 2; };
    auto M = [&](size_t bi, size_t si) { return bp[bi].first + uint32_t(si) * 2 + 1; };
    for (size_t bi = 0; bi < b_.blocks.size(); ++bi) {
        const auto& blk = b_.blocks[bi];
        size_t n = blk.stmts.size();
        for (size_t si = 0; si <= n; ++si) {
            uint32_t line = si < n ? blk.stmts[si].line : blk.term.line;
            point_lines_[S(bi, si)] = point_lines_[M(bi, si)] = line;
            if (si < n) point_place_lines_[S(bi, si)] = point_place_lines_[M(bi, si)] = blk.stmts[si].place_line;
            row("cfg_edge", {pt(S(bi, si)), pt(M(bi, si))});
            if (si < n) row("cfg_edge", {pt(M(bi, si)), pt(S(bi, si + 1))});
        }
        if (blk.terminated)
            for (bir::BlockId t : blk.term.targets) row("cfg_edge", {pt(M(bi, n)), pt(S(t, 0))});
        if (blk.terminated && blk.term.k == bir::Term::K::Return)
            for (size_t si = 0; si <= n; ++si) {
                return_points_.insert(S(bi, si));
                return_points_.insert(M(bi, si));
            }
    }

    // Parameters are initialised at entry; every other local starts
    // uninitialised. Parameter and return-type origins are universal.
    uint32_t entry = S(0, 0);
    for (bir::LocalId li = 0; li < b_.locals.size(); ++li) {
        const auto& L = b_.locals[li];
        const OList& os = local_origins(li);
        for (uint32_t oo : os.os) row("use_of_var_derefs_origin", {var(li), o(oo)});
        if (L.kind == bir::LocalKind::Param || L.kind == bir::LocalKind::Return)
            for (uint32_t oo : os.os) row("universal_region", {o(oo)});
        // `let x: &'a i64 = &v;` with `'a` a lifetime PARAMETER of the
        // function: the annotation names a region that outlives the body, so
        // that origin is universal exactly as a parameter's is, and a loan of a
        // local that reaches it is refused when the local dies (E0597).
        // USER bindings only: a temporary's type is inferred, not declared, and
        // an unresolved callee's result (`g1.get()` through a bound, returning
        // `&'a i64`) would make the receiver's autoref loan universal.
        // ... and only when the program WROTE the lifetime (sema's
        // ANNOT_LIFETIME): `let m: &mut i32 = v;` gets `&'a mut i32` by
        // inference, and a reborrow that ends at `m`'s last use is not a loan
        // for all of `'a` (nll/poll-reborrow-then-remut).
        // `'static` is universal too, and needs no lifetime parameter to be
        // written: `let e: E<&'static i64> = E::V::<&'static i64>(&c);` must
        // borrow `c` for ever (rustc E0597). Sema's let-vs-value check catches
        // the unannotated right-hand side; a turbofish makes both sides say
        // `'static`, and then only this reaches it.
        else if (L.kind == bir::LocalKind::User && L.annot_lifetime && L.type && !L.synth_ref) {
            std::vector<std::string> ls;
            labels(L.type, L.type, ls);
            if (ls.size() == os.os.size())
                for (size_t k = 0; k < ls.size(); ++k)
                    if (ls[k] == "'static" || b_.lifetime_params.count(ls[k]))
                        row("universal_region", {o(os.os[k])});
        }
        if (L.kind == bir::LocalKind::Param)
            row("path_assigned_at_base", {pa(path_of({li, {}})), pt(entry)});
        else {
            row("path_moved_at_base", {pa(path_of({li, {}})), pt(entry)});
            entry_uninit_.insert({path_of({li, {}}), entry});
        }
        if (L.is_mut) row("var_mut", {var(li)});
        if (bir_drop_observes_borrow(L.type, prog_, ts_))
            for (uint32_t oo : os.os) row("drop_of_var_derefs_origin", {var(li), o(oo)});
    }

    // ── placeholders: what the SIGNATURE says about the universal regions ──
    // Each universal origin holds a placeholder loan; one flowing into another
    // universal origin is an error unless the signature relates them
    // (subset_errors in polonius.dl): the same written or elided-and-minted
    // lifetime, the same type parameter's position, a declared `'a: 'b`, or
    // `'static`, which outlives everything. "return type has lifetime 'a but
    // 'y' has lifetime 'b" is this rule; without the facts it never fired.
    {
        struct U { uint32_t origin; std::string label; bool claim; bool capture; bool ret = false; };
        std::vector<U> us;
        // Which regions the check may make a CLAIM about: the regions of plain
        // references (through tuples and arrays). A region that is an ADT's
        // lifetime or sits inside an ADT's type argument has the variance that
        // ADT's definition gives it — `Cb<&'a i32>` with `f: fn(T)` is
        // contravariant, `Marker<'a>` with `'a` unused is bivariant — and the
        // L-IR does not carry variance. No claim there is a miss at worst,
        // never a refusal of a legal program.
        std::function<void(TypeRef, bool, std::vector<bool>&, int, bool)> claim_mask =
            [&](TypeRef t, bool claim, std::vector<bool>& out, int depth, bool inv) {
                if (!t || depth > 16) return;
                switch (t.kind()) {
                    case LogosType::Kind::Ref: case LogosType::Kind::MutRef:
                        out.push_back(claim);
                        claim_mask(t.pointee(), claim, out, depth + 1,
                                   inv || t.kind() == LogosType::Kind::MutRef);
                        return;
                    case LogosType::Kind::UnsizedDyn:   // `Box<dyn Tr>`'s bound, and the trait's lifetimes
                        out.insert(out.end(), 1 + dyn_trait_lts(t).size(), claim);
                        return;
                    case LogosType::Kind::Array: case LogosType::Kind::UnsizedSlice: case LogosType::Kind::Str:
                        claim_mask(t.elem(), claim, out, depth + 1, inv); return;
                    // A RAW POINTER has no region of its own, and its pointee's
                    // variance is known (`*const T` covariant, `*mut T`
                    // invariant): those regions claim as a reference's pointee's
                    // do. Same skip list as walk_type's Ptr arm.
                    case LogosType::Kind::Ptr: {
                        TypeRef pt = t.pointee();
                        if (!pt) return;
                        if (bir_raw_unsized_pointee(pt, prog_, ts_)) return;
                        claim_mask(pt, claim, out, depth + 1, inv || t.mut_ptr());
                        return;
                    }
                    case LogosType::Kind::Tuple:
                        for (auto& e : t.tuple_elems()) claim_mask(e, claim, out, depth + 1, inv);
                        return;
                    // A GAT projection is INVARIANT in its lifetime arguments (Rust):
                    // a known variance, so each carries the claim.
                    case LogosType::Kind::AssocType:
                        out.insert(out.end(), t.lifetime_args().size(), claim);
                        return;
                    // BEHIND `&mut` EVERYTHING IS INVARIANT, whatever the ADT's own
                    // variance: `&'1 mut Buffer<'a>` fixes `'a` exactly. The
                    // unknown variance that makes an ADT's regions claim-free
                    // does not exist there, so they carry the claim — and an
                    // unclaimed one is not neutral (it relates to everything, and
                    // the known relation is transitive).
                    // An enum without lifetime parameters: a type argument it holds only
                    // COVARIANTLY (`Option<T>`) claims as a shared reference's pointee does;
                    // any other keeps its unknown variance.
                    case LogosType::Kind::Enum:
                        if (!inv && claim && t.lifetime_args().empty() && struct_lifetime_count(t) == 0) {
                            auto ta = t.type_args();
                            for (size_t j = 0; j < ta.size(); ++j) {
                                if (enum_tp_covariant(t, j) || bir_adt_variance(t, false, j, ts_) == 'x' ||
                                    bir_adt_variance(t, false, j, ts_) == 'c')
                                    claim_mask(ta[j], claim, out, depth + 1, false);
                                else { size_t n = 0; count_only(ta[j], n); out.insert(out.end(), n, false); }
                            }
                            return;
                        }
                        [[fallthrough]];
                    case LogosType::Kind::Struct:
                        if (!inv && claim && t.lifetime_args().size() == struct_lifetime_count(t)) {
                            // A lifetime parameter its definition uses only
                            // covariantly claims like a plain `&'a` (see
                            // struct_lt_covariant). A type argument the
                            // definition holds INVARIANTLY (`*mut T`,
                            // UnsafeCell) has a known variance too and claims
                            // as behind `&mut`; any other keeps its unknown one.
                            size_t nl = struct_lifetime_count(t);
                            for (size_t i = 0; i < nl; ++i)
                            {
                                // sema's variance is KNOWN: 'c' (no invariant or
                                // contravariant occurrence) claims where the
                                // structural walk cannot read the definition (a
                                // generic instance), and 'i' as behind `&mut`.
                                const char v = bir_adt_variance(t, true, i, ts_);
                                out.push_back(struct_lt_covariant(t, i) || v == 'x' || v == 'c' || v == 'i');
                            }
                            auto ta = t.type_args();
                            for (size_t j = 0; j < ta.size(); ++j) {
                                if ((t.kind() == LogosType::Kind::Struct &&
                                     (struct_tp_invariant(t, j) ||
                                      (bir_adt_variance(t, false, j, ts_) == 'i' && struct_tp_fn_use(t, j)))) ||
                                    (t.kind() == LogosType::Kind::Enum && bir_adt_variance(t, false, j, ts_) == 'i')) {
                                    claim_mask(ta[j], claim, out, depth + 1, true);
                                } else if (t.kind() == LogosType::Kind::Enum && bir_adt_variance(t, false, j, ts_) == 'c') {
                                    claim_mask(ta[j], claim, out, depth + 1, false);
                                } else if (bir_adt_variance(t, false, j, ts_) == 'x') {
                                    // Known CONTRAVARIANT (only behind fn-pointer
                                    // arguments, sema's fixpoint): walk_type flips
                                    // the polarity, so the regions claim too.
                                    claim_mask(ta[j], claim, out, depth + 1, false);
                                } else if (t.kind() == LogosType::Kind::Struct && !struct_tp_fn_use(t, j)) {
                                    // Known COVARIANT (`Vec<T>`, `Box<T>`): claims
                                    // as a shared reference's pointee does.
                                    claim_mask(ta[j], claim, out, depth + 1, false);
                                } else {
                                    size_t n = 0; count_only(ta[j], n); out.insert(out.end(), n, false);
                                }
                            }
                            return;
                        }
                        [[fallthrough]];
                    default: { size_t n = 0; count_only(t, n); out.insert(out.end(), n, inv && claim); return; }
                }
            };
        // `'a: 'b, 'b: 'c` — closed over the NAMES, since `'b` may appear in no
        // parameter and so have no origin to carry the chain.
        std::set<std::pair<std::string, std::string>> outl(b_.outlives.begin(), b_.outlives.end());
        for (bool grew = true; grew;) {
            grew = false;
            for (auto& x : std::vector<std::pair<std::string, std::string>>(outl.begin(), outl.end()))
                for (auto& y : std::vector<std::pair<std::string, std::string>>(outl.begin(), outl.end()))
                    if (x.second == y.first && outl.emplace(x.first, y.second).second) grew = true;
        }
        for (bir::LocalId li = 0; li < b_.locals.size(); ++li) {
            const auto& L = b_.locals[li];
            if (L.kind != bir::LocalKind::Param && L.kind != bir::LocalKind::Return) continue;
            const OList& os = local_origins(li);
            std::vector<std::string> ls;
            labels(L.decl_type ? L.decl_type : L.type, L.type, ls);
            if (ls.size() != os.os.size()) ls.assign(os.os.size(), "?");
            std::vector<bool> cm;
            claim_mask(L.type, true, cm, 0, false);
            if (cm.size() != os.os.size()) cm.assign(os.os.size(), false);
            for (size_t k = 0; k < os.os.size(); ++k) {
                us.push_back({os.os[k], ls[k], bool(cm[k]), L.is_capture,
                              L.kind == bir::LocalKind::Return});
                placeholder_owner_.emplace(os.os[k], Universal{li, ls[k]});
            }
        }
        // ONE REGION PER DECLARED LIFETIME. `'q` may be written only inside a
        // parameter's ERASED type (`f: &dyn Fn(&'q i64) -> &'q i64`), which
        // walks to a single stand-in origin — so the function had no region
        // that IS `'q`, and `f(&t)` could not be required to borrow `t` for
        // `'q` (rustc: E0597). A named origin per lifetime parameter is that
        // region; it is universal and related to the rest by its label like
        // any parameter region. relate_call ties an indirect call's arguments
        // to it.
        for (auto& lp : b_.lifetime_params) {
            if (lp.empty() || lp == "'static" || lp == "'_") continue;
            uint32_t no = fresh_origin();
            named_origin_[lp] = no;
            placeholder_owner_.emplace(no, Universal{bir::kNoLocal, lp});
            row("universal_region", {o(no)});
            us.push_back({no, lp, true, false});
        }
        // `'static` is a region of every body. Anything may be made FROM it
        // (`related` says so for its label) and nothing flows INTO it unless it
        // is `'static` too — which is what a `&'static` field of a struct
        // literal demands of the value stored in it.
        {
            uint32_t no = fresh_origin();
            named_origin_["'static"] = no;
            placeholder_owner_.emplace(no, Universal{bir::kNoLocal, "'static"});
            row("universal_region", {o(no)});
            us.push_back({no, "'static", true, false});
        }
        // A TYPE PARAMETER'S REGION: what `T: 'x` speaks of. rustc relates it only by
        // type tests (the bounds declared or implied, a callee's `U: 'x` and `U: 'static`
        // at a call), never by loan flow; type_test_call_ is its only source of subsets.
        if (!b_.tv_lt.empty())
            for (const auto& blk : b_.blocks)
                if (blk.term.k == bir::Term::K::Call) type_test_call_(blk.term, 0, true);
        if (!b_.tv_lt.empty())
            for (const auto& blk : b_.blocks) {
                for (const auto& s : blk.stmts)
                    if (s.k == bir::Stmt::K::Assign && s.rv.k == bir::Rvalue::K::Aggregate && !s.rv.what.empty())
                        type_test_closure_(&s, nullptr, 0, true);
                if (blk.term.k == bir::Term::K::Call) type_test_closure_(nullptr, &blk.term, 0, true);
            }
        for (auto& x : tv_needed_) {
            uint32_t no = fresh_origin();
            tv_univ_[x] = no;
            placeholder_owner_.emplace(no, Universal{bir::kNoLocal, "T:" + x + ":@"});
            row("universal_region", {o(no)});
            us.push_back({no, "T:" + x + ":@", true, false});
        }
        // USER TYPE ASCRIPTION: `let z: Covariant<'short> = c;` makes z's region
        // EQUAL to the declared `'short` (rustc relates the annotation
        // invariantly), so `c`'s `'long` reaching `z` must outlive `'short`.
        // Universal origins are live everywhere: tied at entry, tied throughout.
        for (bir::LocalId li = 0; li < b_.locals.size(); ++li) {
            const auto& L = b_.locals[li];
            const bool ascribed = L.ascribed;
            const bool user = L.kind == bir::LocalKind::User && L.annot_lifetime;
            if ((!user && !ascribed) || !L.type || L.synth_ref) continue;
            const OList& os = local_origins(li);
            std::vector<std::string> ls;
            labels(L.type, L.type, ls);
            if (ls.size() != os.os.size()) continue;
            for (size_t k = 0; k < ls.size(); ++k) {
                // An impl header lifetime no parameter names (`'q` of `impl<'q>
                // E<'q>` in a `fn mk<'a>`) is still a free region of the body:
                // universal, related to nothing the signature does not say.
                if ((ascribed || user) && b_.impl_header_lts.count(ls[k]) && !named_origin_.count(ls[k])) {
                    uint32_t no = fresh_origin();
                    named_origin_[ls[k]] = no;
                    placeholder_owner_.emplace(no, Universal{bir::kNoLocal, ls[k]});
                    row("universal_region", {o(no)});
                    us.push_back({no, ls[k], true, false});
                }
                if (auto it = named_origin_.find(ls[k]); it != named_origin_.end()) {
                    subset(os.os[k], it->second, entry);
                    subset(it->second, os.os[k], entry);
                    // Tied at every point: a subset is per point, and the local
                    // (a literal's temporary above all) may be dead where the
                    // universal is not.
                    if (ascribed || user) point_ties_.emplace_back(os.os[k], it->second);
                }
            }
        }
        // A minted region repeated in a binding's declared type is ONE inference
        // variable (an alias hole, `DoubleCell<_>` = `Cell<(_, _)>`: sema mints the
        // hole's regions once): its positions are tied at every point.
        for (bir::LocalId li = 0; li < b_.locals.size(); ++li) {
            const auto& L = b_.locals[li];
            if (L.kind != bir::LocalKind::User || !L.type || L.synth_ref) continue;
            const OList& os = local_origins(li);
            std::vector<std::string> ls;
            labels(L.type, L.type, ls);
            if (ls.size() != os.os.size()) continue;
            std::unordered_map<std::string, uint32_t> first;
            for (size_t k = 0; k < ls.size(); ++k) {
                if (!lt_is_minted(ls[k])) continue;
                auto [it, fresh] = first.emplace(ls[k], os.os[k]);
                if (fresh) continue;
                subset(os.os[k], it->second, entry);
                subset(it->second, os.os[k], entry);
                point_ties_.emplace_back(os.os[k], it->second);
            }
        }
        // Regions a struct definition writes `'static` (walk_type's hidden
        // fields): 'static at every point, whatever the value is.
        if (!def_static_origins_.empty())
            if (auto st = named_origin_.find("'static"); st != named_origin_.end())
                for (uint32_t o : def_static_origins_) point_ties_.emplace_back(o, st->second);
        // A `mut` PARAMETER is a binding of the parameter's own type: lowering
        // copies the hidden `__mutparam_*` into the user's local, and that
        // local's regions ARE the signature's (`fn foo(mut y: Ref, x: &u64) {
        // y.b = x; }` is "lifetime may not live long enough" in rustc).
        for (const auto& blk : b_.blocks)
            for (const auto& s : blk.stmts) {
                if (s.k != bir::Stmt::K::Assign || !s.dest.proj.empty() || s.rv.k != bir::Rvalue::K::Use ||
                    s.rv.ops.empty() || s.rv.ops[0].k == bir::Operand::K::Const ||
                    !s.rv.ops[0].place.valid() || !s.rv.ops[0].place.proj.empty())
                    continue;
                const auto& P = b_.locals[s.rv.ops[0].place.local];
                const auto& D = b_.locals[s.dest.local];
                if (P.kind != bir::LocalKind::Param || !P.name.starts_with("__mutparam_") ||
                    D.kind != bir::LocalKind::User)
                    continue;
                const OList& po = local_origins(s.rv.ops[0].place.local);
                const OList& dd = local_origins(s.dest.local);
                if (po.os.size() != dd.os.size()) continue;
                // At every point: the local may be dead where the universal is
                // not, and a subset is per point.
                for (size_t k = 0; k < po.os.size(); ++k) point_ties_.emplace_back(dd.os[k], po.os[k]);
            }
        // ⚠ A REGION THE CHECK MAKES NO CLAIM ABOUT IS NOT A PLACEHOLDER. It used
        // to be one, "known" to relate to every other in both directions — and
        // known_subset is TRANSITIVE, so it BRIDGED: `buf -> ?ret -> 'static`,
        // `x -> ADT-arg -> result`. Not a placeholder, it raises no error of its
        // own (which is all "no claim" ever meant), while a REAL flow through it
        // between two claimed regions is still a subset chain and is judged by
        // their labels. No claim: unclaimed (variance unknown), an unknown or
        // hidden label ("?", "~"), or a type parameter's region in an instance.
        // A CAPTURE always claims: its regions are the PARENT's, and a
        // parameter's data flowing into one is E0521 whatever the capture's
        // type (an `Option<&i64>` capture is unclaimed by variance alone).
        auto claims = [](const U& u) {
            if (u.capture) return true;
            if (tv_univ_label_(u.label)) return true;
            return u.claim && u.label != "?" && u.label != "~" && !u.label.starts_with("T:");
        };
        uint32_t next_loan = 1000000;   // placeholder loans never meet a real loan's id
        for (auto& u : us) if (claims(u)) row("placeholder", {o(u.origin), l(next_loan++)});
        auto elided = [](const std::string& l) { return l.empty() || l.starts_with("'%"); };
        // THE ELISION SOURCE of an elided result, from the signature itself
        // (sema mints it only for some declarations): `&self`'s own region
        // (rule 3), else the one input region (rule 2). #461.
        uint32_t elision_src = UINT32_MAX, self_outer = UINT32_MAX;
        if (!b_.is_closure) {
            std::vector<uint32_t> ins;
            bir::LocalId self_l = bir::kNoLocal;
            for (bir::LocalId li = 0; li < b_.locals.size(); ++li) {
                const auto& L = b_.locals[li];
                if (L.kind != bir::LocalKind::Param) continue;
                const OList& os = local_origins(li);
                if (L.name == "self" && L.type && (L.type.kind() == LogosType::Kind::Ref ||
                                                   L.type.kind() == LogosType::Kind::MutRef) && !os.os.empty())
                    self_l = li;
                for (auto o : os.os) ins.push_back(o);
            }
            if (self_l != bir::kNoLocal) elision_src = local_origins(self_l).os[0];
            else if (ins.size() == 1) elision_src = ins[0];
            self_outer = self_l != bir::kNoLocal ? elision_src : UINT32_MAX;
        }
        auto related = [&](const U& a, const U& b) {   // may a's data flow into b?
            // A type parameter's region is related by its bounds alone — never both ways to an
            // unnamed region, which would BRIDGE (the known relation is transitive).
            if (tv_univ_label_(a.label)) {
                if (b.label.size() < 2 || b.label[0] != '\'') return false;
                // In a closure the captures are known to relate (the parent decides) and so would
                // BRIDGE; a closure's own regions are the parent's to relate T to (ClosureTyReqs).
                if (b_.is_closure && placeholder_owner(b.origin) && placeholder_owner(b.origin)->local != bir::kNoLocal)
                    return false;
                const auto& own = b_.tv_lt.at(a.label.substr(2, a.label.size() - 4));
                for (auto& x : own)
                    if (x == b.label || x == "'static" || outl.count({x, b.label})) return true;
                return false;
            }
            if (tv_univ_label_(b.label)) return false;
            // ⚠ A CLOSURE PARAMETER'S REGION IS BOUND BY THE CALL; A CAPTURE'S
            // IS THE PARENT FRAME'S. That asymmetry IS E0521: the parent chose
            // the capture's region before any call existed, so nothing the call
            // binds can be known to outlive it, while the reverse — a capture's
            // data reaching a parameter — is always fine. Without this the two
            // were both elided placeholders, `related` took the elided-target
            // branch ("elision decides on the caller's side"), and every
            // `give(|y| { x = y; })` was admitted: ten fixtures, all E0521/E0597
            // upstream. A parameter whose region is WRITTEN (`|y: &'a i64|`) is
            // early-bound from the parent and falls through to the label rules,
            // exactly as rustc treats it.
            if (b_.is_closure && b.capture && !a.capture && !a.ret && elided(a.label)) return false;
            // A CLOSURE'S RESULT IS NOT ELIDED FROM ITS PARAMETERS. rustc gives
            // `|y: &i64| y`'s return its own region; only an `Fn*` bound the
            // closure was checked against can tie them (CL_RET_TIED). Sema's
            // inference copies the parameter's region onto the return type,
            // so the labels are equal and prove nothing here.
            if (b_.is_closure && b.ret && !b_.ret_tied && !a.capture && !a.ret &&
                elided(a.label)) return false;
            // …and where the bound DID tie them, the closure may return what its
            // parameters point at (the labels need not agree: sema rewrites the
            // types only for a plain `&`).
            // A parameter the bound's tie names is HIGHER-RANKED (`for<'x>
            // Fn(&'x T) -> &'x T`): a capture's region is not known to outlive
            // it, or the tie would carry the capture into the result.
            if (b_.is_closure && b_.ret_tied && b_.ret_tied_mask && a.capture && !b.capture && !b.ret) {
                const uint32_t pi = param_index_(b.origin);
                if (pi < 64 && ((b_.ret_tied_mask >> pi) & 1u)) return a.label == "'static";
            }
            // …to the parameters it tied, when the bound says which
            // (`for<'a> Fn(&'a T, &U) -> &'a T`: only the first), and then a
            // capture's region is not one of them either.
            if (b_.is_closure && b.ret && b_.ret_tied && b_.ret_tied_mask && !a.ret) {
                if (a.capture) return a.label == "'static";
                const uint32_t pi = param_index_(a.origin);
                return pi < 64 && ((b_.ret_tied_mask >> pi) & 1u);
            }
            if (b_.is_closure && b.ret && b_.ret_tied && !a.capture && !a.ret) return true;
            // A CAPTURE's data into the closure's result is fine: the capture's
            // region is the parent's, and the result's is inferred there.
            if (b_.is_closure && b.ret && a.capture) return true;
            // …and back: an INFERRED region of the closure's result (`-> &mut S<dyn Tr>`'s object region, which
            // `&mut` makes invariant with the capture returned there) is the parent's too, as is the result's
            // own `'d: 'r` (well-formedness of `&'r mut S<dyn Tr + 'd>`).
            if (b_.is_closure && a.ret && elided(a.label) && (b.capture || b.ret)) return true;
            if (!a.claim || !b.claim) return true;
            if (a.label == "?" || b.label == "?" || a.label == "~" || b.label == "~") return true;   // unknown: no claim
            // An ELIDED target (`-> &i64`, which sema mints a fresh name for):
            // elision decides what may reach it, and that is relate_call's
            // rule on the caller's side, not a named relation to check here.
            // ⚠ NOT FOR A CLOSURE'S RESULT: a closure signature is not elided
            // (sema gives its return its own region unless an `Fn*` bound tied
            // it), so there is no elision rule to defer to.
            // TWO PARAMETERS' elided regions are two regions of the
            // call — higher-ranked when a bound gave them — so one's data may
            // not reach the other: rustc "lifetime may not live long enough"
            // (propagate-fail-to-approximate-longer-no-bounds). A fn's are the
            // same: two elided parameter regions are two late-bound regions
            // (ex3-both-anon-regions, #466).
            if (!a.capture && !b.capture && !a.ret && !b.ret &&
                elided(a.label) && elided(b.label) && a.label != b.label)
                return false;
            // AN ELIDED RESULT IS BOUND TO ITS ELISION SOURCE IN THE BODY TOO
            // (#461): sema minted it the source's own name (`&self`'s region by
            // rule 3, the one input region by rule 2), so a MINTED result label
            // admits exactly that source — `fn thru(&self, s: &str) -> &str { s }`
            // is "lifetime may not live long enough", as rustc says.
            // Nothing is ever stored INTO the receiver's own borrow `&'s self`
            // (fields are other regions): relating another parameter's data to
            // it only BRIDGES — `s -> self -> result` let `fn thru(&self, s:
            // &str) -> &str { s }` through.
            if (!b_.is_closure && b.origin == self_outer && a.origin != b.origin && !a.ret)
                return false;
            if (!b_.is_closure && b.ret && b.label.empty() && !a.ret && !a.capture &&
                elision_src != UINT32_MAX && a.origin != elision_src && elided(a.label) &&
                !outl.count({a.label, b.label}))
                return false;
            if (!b_.is_closure && b.ret && b.label.starts_with("'%") && a.label != b.label &&
                !a.label.starts_with("T:") && a.label != "'static" && !outl.count({a.label, b.label}))
                return false;
            // …only an elided RESULT: an elided PARAMETER region is a late-bound
            // region of its own, and a named one reaches it only by a bound
            // (`fn s<'a>(o: &mut H, s: &'a i64) { o.p = s; }` is refused by rustc).
            if (elided(b.label) && !(b_.is_closure && b.ret) && (b.ret || b.capture || a.capture)) return true;
            // A region a TYPE PARAMETER brought in: in an instance `iter_max<I
            // = SliceIter<'x, i32>, T = &'x i32>` the two are one region, but
            // the declared signature relates `I` and `T` only through a trait
            // bound the instance no longer shows. rustc decides this on the
            // generic body, and so does the template pass (#434); an instance
            // makes no claim.
            if (a.label.starts_with("T:") || b.label.starts_with("T:")) return true;
            if (a.label.empty()) return false;
            if (a.label == b.label) return true;
            if (a.label == "'static") return true;
            if (outl.count({a.label, b.label})) return true;
            return false;
        };
        for (auto& a : us) for (auto& b : us)
            if (a.origin != b.origin && claims(a) && claims(b) && related(a, b))
                row("known_placeholder_subset", {o(a.origin), o(b.origin)});
    }

    // Loans first (the kill and invalidation passes need all of them).
    std::vector<std::vector<int32_t>> loan_at(b_.blocks.size());
    for (size_t bi = 0; bi < b_.blocks.size(); ++bi) {
        loan_at[bi].assign(b_.blocks[bi].stmts.size(), -1);
        for (size_t si = 0; si < b_.blocks[bi].stmts.size(); ++si) {
            const auto& s = b_.blocks[bi].stmts[si];
            if (s.k != bir::Stmt::K::Assign || s.rv.k != bir::Rvalue::K::Ref) continue;
            if (through_raw_pointer(s.rv.place)) continue;
            Loan L;
            L.place = s.rv.place;
            L.mut_ = s.rv.mut_;
            L.issue = M(bi, si);
            L.origin = fresh_origin();
            L.line = s.line;
            L.fake = s.rv.fake;
            loan_at[bi][si] = int32_t(loans_.size());
            loans_.push_back(std::move(L));
        }
    }
    for (auto& tp : b_.two_phase) {
        int32_t li = loan_at[tp.ref_block][tp.ref_stmt];
        if (li < 0) continue;
        loans_[li].activation = M(tp.act_block, b_.blocks[tp.act_block].stmts.size());
    }

    for (size_t bi = 0; bi < b_.blocks.size(); ++bi) {
        const auto& blk = b_.blocks[bi];
        for (size_t si = 0; si < blk.stmts.size(); ++si) {
            const auto& s = blk.stmts[si];
            uint32_t p = M(bi, si);
            switch (s.k) {
                case bir::Stmt::K::Assign: {
                    OList dst = place_origins(s.dest);
                    if (s.rv.k == bir::Rvalue::K::Use && !s.rv.ops.empty()) {
                        TypeRef dt = place_type(s.dest), st = operand_type_(s.rv.ops[0]);
                        if (st && mentions_fnptr_(dt))
                            fnptr_generality(st, dt, 0, false, own_free_lts(), false, s.line, st, dt);
                    }
                    if (s.rv.k == bir::Rvalue::K::Aggregate && s.rv.closure_fn)
                        closure_generality(s.rv.closure_fn, place_type(s.dest), s.line);
                    // Each operand of a literal meets its field's type.
                    if (s.rv.k == bir::Rvalue::K::Aggregate && s.dest.proj.empty())
                        for (size_t i = 0; i < s.rv.ops.size(); ++i) {
                            TypeRef ft = aggregate_field_type(s, i), st = operand_type_(s.rv.ops[i]);
                            if (!st || !mentions_fnptr_(ft)) continue;
                            fnptr_generality(st, ft, 0, false, own_free_lts(), false, s.line, st, ft);
                        }
                    // A CONSTANT whose type names a region of this body (`<U as
                    // Foo<'a>>::C: &'a i64`) holds data of that region: it is no
                    // more 'static than the type says (`-> &'static i64` is
                    // "lifetime may not live long enough" in rustc).
                    if (s.rv.k == bir::Rvalue::K::Use && s.rv.ops.size() == 1 &&
                        s.rv.ops[0].k == bir::Operand::K::Const && s.rv.ops[0].type) {
                        std::vector<std::string> ls;
                        labels(s.rv.ops[0].type, s.rv.ops[0].type, ls);
                        OList dd = place_origins(s.dest);
                        if (dd.exact && ls.size() == dd.os.size())
                            for (size_t k = 0; k < ls.size(); ++k)
                                if (ls[k] != "'static")
                                    if (auto it = named_origin_.find(ls[k]); it != named_origin_.end())
                                        subset(it->second, dd.os[k], p);
                    }
                    // A WRITE INTO A STATIC's storage (through a local holding its
                    // address): the value lives for ever, so what it holds must be
                    // 'static — `BAR = s.as_str()`, `*p = &n` are E0597 in rustc.
                    if (!s.dest.proj.empty() && s.dest.proj[0].k == bir::Proj::K::Deref &&
                        b_.locals[s.dest.local].static_addr) {
                        auto st = named_origin_.find("'static");
                        if (st != named_origin_.end()) {
                            if (s.rv.k == bir::Rvalue::K::Ref && loan_at[bi][si] >= 0)
                                subset(loans_[loan_at[bi][si]].origin, st->second, p);
                            for (auto& op : s.rv.ops)
                                if (op.k != bir::Operand::K::Const && op.place.valid())
                                    for (uint32_t oo : place_origins(op.place).os) subset(oo, st->second, p);
                        }
                    }
                    if (s.rv.k == bir::Rvalue::K::Ref && loan_at[bi][si] < 0) {
                        // A borrow through a raw pointer: no loan, but still a
                        // use of the pointer and a value flowing into dest.
                        use_place(s.rv.place, p);
                    } else if (s.rv.k == bir::Rvalue::K::Ref) {
                        const Loan& L = loans_[loan_at[bi][si]];
                        row("loan_issued_at", {o(L.origin), l(uint32_t(loan_at[bi][si])), pt(p)});
                        // A borrow of this body's own storage (no borrowing deref on the way):
                        // it dies before any region of the caller ends.
                        if (extends_without_borrowing_deref(L.place, bir::Place{L.place.local, {}}) &&
                            !b_.locals[L.place.local].is_capture && !b_.locals[L.place.local].static_addr)
                            row("local_storage_loan", {l(uint32_t(loan_at[bi][si]))});
                        use_place(s.rv.place, p);
                        row("path_accessed_at_base", {pa(path_of(s.rv.place)), pt(p)});
                        // Creating a shared borrow reads the place; a `&mut`
                        // writes it (a two-phase one reads until activation).
                        access(p, s.rv.place,
                               s.rv.mut_ && !s.rv.two_phase ? Access::WriteDeep : Access::Read,
                               loan_at[bi][si]);
                        if (s.rv.mut_ && (derefs_through(s.rv.place) & 1u))
                            row("shared_deref_write", {var(s.rv.place.local), pt(p)});
                        if (s.rv.mut_ && !s.rv.unique && !has_borrowing_deref(s.rv.place) &&
                            !b_.locals[s.rv.place.local].is_mut &&
                            b_.locals[s.rv.place.local].kind != bir::LocalKind::Temp)
                            row("immutable_write", {var(s.rv.place.local), pt(p)});
                        // Reborrow: borrowing through `*r` where r: &'p T
                        // keeps what r holds alive as long as the new loan
                        // ('p: 'loan), for every reference deref'd on the way.
                        {
                            bir::Place prefix{s.rv.place.local, {}};
                            const bir::Local& root = b_.locals[prefix.local];
                            TypeRef pt = root.type;
                            bool synth = root.synth_ref;
                            // rustc's SUPPORTING PREFIXES: from the innermost
                            // deref outwards, every reference deref'd keeps what
                            // it holds alive for the new loan — and a SHARED
                            // reference ends the walk (`&(*self).data.n` with
                            // `data: &'a Row` needs 'a, not `self`'s borrow).
                            std::vector<std::pair<bir::Place, bool>> derefs;   // prefix, is shared
                            for (auto& pj : s.rv.place.proj) {
                                bool ref_deref = pj.k == bir::Proj::K::Deref &&
                                    (synth || is_borrowing_pointer(pt));
                                if (ref_deref)
                                    derefs.emplace_back(prefix, !synth && is_shared_borrowing_pointer(pt));
                                if (pj.k == bir::Proj::K::Deref && synth) { pt = root.synth_pointee; synth = false; }
                                else if (pj.k == bir::Proj::K::Deref) pt = pt ? pt.pointee() : TypeRef{};
                                else if (pj.k == bir::Proj::K::Field) pt = pj.ty;   // the field's type, when the place recorded it
                                else pt = pt && pt.kind() == LogosType::Kind::Array ? pt.elem() : TypeRef{};
                                prefix = prefix.with(pj);
                            }
                            for (size_t di = derefs.size(); di-- > 0;) {
                                OList po = place_origins(derefs[di].first);
                                if (po.exact && !po.os.empty()) subset(po.os[0], L.origin, p);
                                else for (uint32_t oo : po.os) subset(oo, L.origin, p);
                                if (derefs[di].second) break;
                            }
                        }
                        // A BORROW STORED AS A RAW POINTER (`let q: *mut &'static
                        // i64 = &mut r;`): a raw pointer has no region of its own
                        // — walk_type lays out only its pointee's — so there is
                        // no outer origin for the loan, and `dst.os[0]` is the
                        // pointee's first region. Relating the loan there made
                        // `r` itself borrowed for `'static`. The referent's
                        // regions still meet the pointee's, one to one.
                        const TypeRef dty = s.dest.proj.empty() ? TypeRef(b_.locals[s.dest.local].type) : TypeRef{};
                        if (dty && dty.kind() == LogosType::Kind::Ptr) {
                            OList referent = place_origins(s.rv.place);
                            if (s.rv.mut_) for (auto&& f : referent.inv) f = true;
                            relate(referent, dst, p);
                        } else if (!dst.os.empty()) {
                            subset(L.origin, dst.os[0], p);
                            OList inner = dst;
                            inner.os.erase(inner.os.begin()); inner.inv.erase(inner.inv.begin());
                            OList referent = place_origins(s.rv.place);
                            // WELL-FORMEDNESS OF `&'r T`: every region of T
                            // outlives 'r (rustc's implied `T: 'r`). Without it
                            // `s.get()` on `s: S<'x>` with `fn get(&self) -> B`
                            // returned a B that held only the borrow of `s`,
                            // not what `s` holds (#465).
                            for (uint32_t oo : referent.os) subset(oo, dst.os[0], p);
                            if (s.rv.mut_) {
                                // `&mut *x` at `*x: dyn Tr + 'b`: the bound keeps the place's own polarity —
                                // the reborrow is unsized on to `dyn Tr + 'a` (`'b: 'a`), as walk_type says.
                                const TypeRef rty = place_type(s.rv.place);
                                const uint8_t bound = referent.inv.empty() ? 1 : referent.inv[0];
                                for (auto&& f : referent.inv) f = true;
                                if (rty && rty.kind() == LogosType::Kind::UnsizedDyn && !referent.inv.empty())
                                    referent.inv[0] = bound;
                            }
                            relate(referent, inner, p);
                        }
                    } else {
                        // A CAST TO A RAW POINTER ERASES PROVENANCE, which is
                        // this file's own established rule one screen up: a
                        // DEREF of a raw pointer drops the tracked origins and
                        // mints fresh ones ("raw: untracked"). The write side
                        // had no such rule, so `let p: *const F = &d.f.value as
                        // *const F;` related the REFERENCE's own loan into the
                        // pointer and kept it live for as long as `p` was used
                        // — `read::<F>(p)` on the next line then read "through"
                        // a borrow that Rust ends at the cast. Three pass
                        // fixtures were refused this way. The operand is still
                        // READ here, so the borrow must be live AT the cast,
                        // which is exactly Rust's requirement and no more.
                        //
                        // ⚠ ONLY THE CAST. A raw-pointer FIELD still takes what
                        // is stored into it (`MH { q: &r }` with
                        // `q: *mut &'a mut i64`), because there the region 'a
                        // lives INSIDE the pointee type and is what the callee's
                        // signature names.
                        const bool cast_to_raw =
                            s.rv.k == bir::Rvalue::K::Op && s.rv.what == "cast" &&
                            s.dest.proj.empty() && b_.locals[s.dest.local].type &&
                            TypeRef(b_.locals[s.dest.local].type).kind() == LogosType::Kind::Ptr;
                        // A FIELD DECLARED `&'static` takes only `'static` data:
                        // `Bytes { b: buf }` with `b: &'static [u8]` and `buf` a
                        // parameter's slice is refused by rustc ("'1 must outlive
                        // 'static"). A struct with no lifetime parameter lays
                        // out no origin for such a field, so without this the
                        // value vanished into it unconstrained.
                        const TypeRef agg_t = s.rv.k == bir::Rvalue::K::Aggregate && s.dest.proj.empty()
                            ? TypeRef(b_.locals[s.dest.local].type) : TypeRef{};
                        // `&'r U -> *const U` (an `as` cast, or the coercion a
                        // plain assignment makes): the reference's own region is
                        // erased, the POINTEE's regions are not — rustc relates
                        // them (`& &'a i64` as `*const &'b i64` needs 'a: 'b).
                        auto relate_pointee = [&](const bir::Operand& op) -> bool {
                            if (!s.dest.proj.empty() || !op.place.valid()) return false;
                            TypeRef dt = b_.locals[s.dest.local].type;
                            if (!dt || dt.kind() != LogosType::Kind::Ptr) return false;
                            OList src = place_origins(op.place);
                            TypeRef st = op.place.proj.empty() ? TypeRef(b_.locals[op.place.local].type) : TypeRef{};
                            if (!st || (st.kind() != LogosType::Kind::Ref && st.kind() != LogosType::Kind::MutRef) ||
                                !src.exact || src.os.empty())
                                return false;
                            OList inner = src;
                            inner.os.erase(inner.os.begin()); inner.inv.erase(inner.inv.begin());
                            OList dst = place_origins(s.dest);
                            if (dt.mut_ptr()) { for (auto&& f : inner.inv) f = true; for (auto&& f : dst.inv) f = true; }
                            if (inner.os.size() == dst.os.size()) relate(inner, dst, p);
                            else { inner.exact = false; relate(inner, dst, p); }
                            return true;
                        };
                        for (auto& op : s.rv.ops) {
                            read_operand(op, p);
                            if (cast_to_raw) { relate_pointee(op); continue; }
                            if (s.rv.k == bir::Rvalue::K::Use && relate_pointee(op)) continue;
                            if (agg_t && agg_t.kind() == LogosType::Kind::Struct && op.place.valid()) {
                                const size_t fi = size_t(&op - s.rv.ops.data());
                                TypeRef ft = fi < s.rv.field_names.size()
                                    ? field_type_(agg_t, s.rv.field_names[fi]) : TypeRef{};
                                if (std::getenv("LOGOS_BIR_LABELS"))
                                    std::fprintf(stderr, "[aggfield] pkg=%s %s.%s fi=%zu names=%zu ft=%s lt='%s'\n", std::string(agg_t.pkg_name()).c_str(), concrete_struct_name(agg_t).c_str(), s.rv.field_names[fi].c_str(), fi, s.rv.field_names.size(),
                                                 ft ? type_str(ft).c_str() : "-", ft ? std::string(ft.lifetime()).c_str() : "");
                                // Every `'static` POSITION of the field's declared
                                // type, not only its outer reference: `p: *const
                                // &'static i64` given `& &'a i64` needs 'a: 'static.
                                if (ft) {
                                    OList so = place_origins(op.place);
                                    TypeRef ot = op.place.proj.empty() ? TypeRef(b_.locals[op.place.local].type) : TypeRef{};
                                    TypeRef fl_t = ft, ol_t = ot;
                                    if (ft.kind() == LogosType::Kind::Ptr && ot &&
                                        (ot.kind() == LogosType::Kind::Ref || ot.kind() == LogosType::Kind::MutRef) &&
                                        so.exact && !so.os.empty()) {
                                        so.os.erase(so.os.begin()); so.inv.erase(so.inv.begin());
                                        fl_t = ft.pointee(); ol_t = ot.pointee();
                                    }
                                    std::vector<std::string> fl;
                                    if (ol_t) labels(fl_t, ol_t, fl);
                                    if (so.exact && fl.size() == so.os.size()) {
                                        for (size_t k = 0; k < fl.size(); ++k)
                                            if (fl[k] == "'static") subset(so.os[k], named_origin_["'static"], p);
                                    } else if (is_borrowing_pointer(ft) && ft.lifetime() == "'static" && !so.os.empty()) {
                                        subset(so.os[0], named_origin_["'static"], p);
                                    }
                                }
                            }
                            if (op.k != bir::Operand::K::Const && op.place.valid()) {
                                OList src = place_origins(op.place);
                                // A FIELD DECLARED `&'static` takes only `'static`
                                // data through a store too, as through the struct
                                // literal above: `w.a = x`, `w.arr[0] = x`. A type
                                // with no lifetime parameter lays out no origin for
                                // such a position, so the value vanished.
                                if (s.rv.k == bir::Rvalue::K::Use) {
                                    const TypeRef dst_t = place_type(s.dest, true), src_t = place_type(op.place);
                                    std::vector<std::string> fl;
                                    if (dst_t && src_t) labels(dst_t, src_t, fl);
                                    if (src.exact && fl.size() == src.os.size())
                                        for (size_t k = 0; k < fl.size(); ++k)
                                            if (fl[k] == "'static") subset(src.os[k], named_origin_["'static"], p);
                                }
                                // AN UNSIZING `slice(&mut [T; N], N)` (a SliceLit — an
                                // Aggregate, not an Op) KEEPS THE SHAPE:
                                // the borrow stays the borrow and the element stays the
                                // element — and behind `&mut` the element is INVARIANT.
                                // Related all-to-all, `(*s)[0] = y` flowed into `s`'s
                                // element region and never back into the array's, so
                                // `let s: &mut [&i64] = &mut out; s[0] = y; out[0]` was
                                // admitted (rustc E0621 on `y`).
                                const bool unsize = s.rv.k == bir::Rvalue::K::Aggregate && s.rv.what == "slice" &&
                                                    &op == &s.rv.ops[0] && src.exact && dst.exact &&
                                                    src.os.size() == dst.os.size();
                                // `&mut U -> &U`: the pointee becomes covariant
                                // (`&'a mut Vec<&'static i64>` read as `&'a
                                // Vec<&'a i64>`); only the TARGET's variance holds.
                                if (s.rv.k == bir::Rvalue::K::Use && s.dest.proj.empty() && op.place.proj.empty()) {
                                    TypeRef dt_ = b_.locals[s.dest.local].type, st_ = b_.locals[op.place.local].type;
                                    if (dt_ && st_ && dt_.kind() == LogosType::Kind::Ref && st_.kind() == LogosType::Kind::MutRef)
                                        for (auto&& f : src.inv) f = false;
                                }
                                // `&T -> *const T` (and `&mut`): the reference's own region
                                // is dropped (a raw pointer has none), the pointee's line up.
                                if (s.rv.k == bir::Rvalue::K::Use && src.exact && dst.exact &&
                                    src.os.size() == dst.os.size() + 1) {
                                    TypeRef dt_ = place_type(s.dest, true), st_ = place_type(op.place);
                                    if (dt_ && st_ && dt_.kind() == LogosType::Kind::Ptr &&
                                        (st_.kind() == LogosType::Kind::Ref || st_.kind() == LogosType::Kind::MutRef)) {
                                        src.os.erase(src.os.begin());
                                        src.inv.erase(src.inv.begin());
                                    }
                                }
                                // `&'r X` unsized to `&'r (dyn Tr + 'o)`: the borrow stays the
                                // borrow, and what X holds goes behind the bound 'o (X: 'o). The
                                // loan of X itself is not erased into 'o: `go(&w)` with
                                // `go(t: &'b (dyn Tr + 'static))` borrows `w` for 'b only.
                                const TypeRef ud_ = s.rv.k == bir::Rvalue::K::Op && s.rv.what == "cast" &&
                                                    s.dest.proj.empty() ? TypeRef(b_.locals[s.dest.local].type) : TypeRef{};
                                const TypeRef us_ = ud_ ? place_type(op.place) : TypeRef{};
                                if (ud_ && ud_.handle_kind().borrowed() && ud_.handle_kind().trait_object() && us_ &&
                                    (us_.kind() == LogosType::Kind::Ref || us_.kind() == LogosType::Kind::MutRef) &&
                                    src.exact && dst.exact && dst.os.size() == 2 + dyn_trait_lts(ud_).size() &&
                                    !src.os.empty()) {
                                    OList b0, d0, in, d1;
                                    b0.os = {src.os[0]}; b0.inv = {src.inv[0]};
                                    d0.os = {dst.os[0]}; d0.inv = {dst.inv[0]};
                                    relate(b0, d0, p);
                                    in.os.assign(src.os.begin() + 1, src.os.end());
                                    in.inv.assign(src.inv.begin() + 1, src.inv.end());
                                    in.exact = false;
                                    d1.os = {dst.os[1]}; d1.inv = {dst.inv[1]};
                                    if (!in.os.empty()) relate(in, d1, p);
                                    // `X: Tr<'t>` names X's regions in the impl the vtable is
                                    // taken from; with no impl at hand every region X holds is
                                    // taken as 't, both ways (the trait argument is invariant).
                                    // `&mut V<'x>` as `&mut dyn Store<'t>` makes 'x and 't one, so
                                    // what `put` stores through the object outlives `v`'s uses.
                                    for (size_t k = 2; k < dst.os.size(); ++k)
                                        for (auto so : in.os) { subset(so, dst.os[k], p); subset(dst.os[k], so, p); }
                                    continue;
                                }
                                // `&'r S<X>` unsized to `&'r S<dyn Tr + 'o>` (a custom DST, ADR 0055 D1):
                                // the same split — the borrow stays the borrow, what X holds goes
                                // behind the new bound regions; the loan is not erased into them.
                                const TypeRef cd_ = s.rv.k == bir::Rvalue::K::Op && s.rv.what == "cast" &&
                                                    s.dest.proj.empty() ? TypeRef(b_.locals[s.dest.local].type) : TypeRef{};
                                const TypeRef cs_ = cd_ ? place_type(op.place) : TypeRef{};
                                if (cd_ && cs_ && cd_.kind() == cs_.kind() &&
                                    (cd_.kind() == LogosType::Kind::Ref || cd_.kind() == LogosType::Kind::MutRef) &&
                                    src.exact && dst.exact && !src.os.empty() && dst.os.size() > src.os.size()) {
                                    OList b0, d0, in, rest;
                                    b0.os = {src.os[0]}; b0.inv = {src.inv[0]};
                                    d0.os = {dst.os[0]}; d0.inv = {dst.inv[0]};
                                    relate(b0, d0, p);
                                    in.os.assign(src.os.begin() + 1, src.os.end());
                                    in.inv.assign(src.inv.begin() + 1, src.inv.end());
                                    in.exact = false;
                                    rest.os.assign(dst.os.begin() + 1, dst.os.end());
                                    rest.inv.assign(dst.inv.begin() + 1, dst.inv.end());
                                    if (!in.os.empty()) relate(in, rest, p);
                                    continue;
                                }
                                if (s.rv.k == bir::Rvalue::K::Use || unsize) relate(src, dst, p);
                                else if (auto sub = aggregate_slot(s, size_t(&op - s.rv.ops.data()), dst)) relate(src, *sub, p);
                                else { src.exact = false; relate(src, dst, p); }
                            }
                        }
                        if (s.rv.k == bir::Rvalue::K::RawAddr) use_place(s.rv.place, p);
                    }
                    // A LITERAL WHOSE TYPE NAMES THIS BODY'S OWN LIFETIME (`Self {
                    // r: &v }` in `impl<'s> Foo<'s>` is a `Foo<'s>`): its region
                    // IS that universal region, so `&v` must live for all of 's.
                    if (s.rv.k == bir::Rvalue::K::Aggregate && s.dest.proj.empty()) {
                        TypeRef at_ = b_.locals[s.dest.local].type;
                        if (at_ && at_.kind() == LogosType::Kind::Struct) {
                            auto la_ = at_.lifetime_args();
                            for (size_t i = 0; i < la_.size() && i < dst.os.size(); ++i) {
                                std::string n(la_[i]);
                                if (!n.empty() && n[0] != '\'') n = "'" + n;
                                if (n == "'static" || n.starts_with("'%") || n == "'_") continue;
                                // The body's own declared lifetime, or — an impl's
                                // `'s`, not declared on the method — the region a
                                // PARAMETER carries under that name.
                                // A FUNCTION's own lifetime in a literal's type is
                                // sema's instantiation from the values (`P { a: x,
                                // b: x }` reads as `P<'a, 'a>`) — an inference, not
                                // a spelling; only an IMPL's (`Self`) is fixed.
                                if (b_.lifetime_params.count(n)) continue;
                                uint32_t target = UINT32_MAX;
                                for (bir::LocalId pl = 0; target == UINT32_MAX && pl < b_.locals.size(); ++pl) {
                                    const auto& PL = b_.locals[pl];
                                    if (PL.kind != bir::LocalKind::Param || PL.is_capture) continue;
                                    std::vector<std::string> lb;
                                    labels(PL.decl_type ? PL.decl_type : PL.type, PL.type, lb);
                                    const OList& po = local_origins(pl);
                                    for (size_t k = 0; k < lb.size() && k < po.os.size(); ++k)
                                        if (lb[k] == n) { target = po.os[k]; break; }
                                }
                                if (target == UINT32_MAX) continue;
                                subset(dst.os[i], target, p);
                                subset(target, dst.os[i], p);
                            }
                        }
                    }
                    // WHAT THE CLOSURE BODY REQUIRES OF THIS FRAME. The
                    // construction is where the parent hands the body its
                    // captures, so it is where the body's answer comes back:
                    // capture a's loan must end up inside capture b's region.
                    if (s.rv.k == bir::Rvalue::K::Aggregate && creqs_ && !s.rv.what.empty()) {
                        auto it = creqs_->find(s.rv.what);
                        if (it != creqs_->end())
                            for (auto& [ia, ib] : it->second) {
                                if (ib == kReqStatic && ia < s.rv.ops.size() && s.rv.ops[ia].place.valid()) {
                                    OList oa = place_origins(s.rv.ops[ia].place);
                                    if (!oa.os.empty()) subset(oa.os[0], named_origin_["'static"], p);
                                    continue;
                                }
                                if (ia >= s.rv.ops.size() || ib >= s.rv.ops.size()) continue;
                                const bir::Place& pa = s.rv.ops[ia].place;
                                const bir::Place& pb = s.rv.ops[ib].place;
                                if (!pa.valid() || !pb.valid()) continue;
                                OList oa = place_origins(pa), ob = place_origins(pb);
                                // A by-reference capture's operand IS the
                                // reference; the body writes into its POINTEE,
                                // so the target regions start one past the
                                // reference's own.
                                const size_t skip = pb.proj.empty() &&
                                                    b_.locals[pb.local].synth_ref ? 1u : 0u;
                                if (oa.os.empty() || ob.os.size() <= skip) continue;
                                for (size_t k = skip; k < ob.os.size(); ++k)
                                    subset(oa.os[0], ob.os[k], p);
                            }
                    }
                    if (s.rv.k == bir::Rvalue::K::Aggregate && !s.rv.what.empty())
                        type_test_closure_(&s, nullptr, p, false);
                    write_place(s.dest, p);
                    break;
                }
                case bir::Stmt::K::Read:
                    for (auto& op : s.rv.ops) {
                        if (s.rv.fake == 3 && op.k != bir::Operand::K::Const && op.place.valid()) {
                            use_place(op.place, p);
                            row("path_accessed_shallow_at_base", {pa(path_of(op.place)), pt(p)});
                            access(p, op.place, Access::ReadShallow);
                            continue;
                        }
                        read_operand(op, p);
                    }
                    break;
                case bir::Stmt::K::StorageDead:
                    access(p, {s.local, {}}, Access::StorageDead);
                    row("var_defined_at", {var(s.local), pt(p)});
                    // A dead local stops existing: its initialisation state ends
                    // here (a loop body's `let` is a first assignment on every
                    // iteration). See var_dead_at in polonius.dl.
                    row("var_dead_at", {var(s.local), pt(p)});
                    break;
                case bir::Stmt::K::Drop:
                    access(p, s.dest,
                           s.dest.proj.empty() && !bir_drop_observes_borrow(b_.locals[s.dest.local].type, prog_, ts_)
                               ? Access::DropNoGlue : Access::WriteDeep);
                    drop_points_.insert(p);
                    if (s.replace) replace_points_.insert(p);
                    if (s.dest.proj.empty()) row("var_dropped_at", {var(s.dest.local), pt(p)});
                    else use_place(s.dest, p);
                    if (!has_borrowing_deref(s.dest)) {
                        // Dropping `a[i]`'s old value (before `a[i] = v`) does not
                        // deinitialise `a`: the element has no move path, so a
                        // truncated path is a USE of the array, as in write_place.
                        bool exact = true;
                        const uint32_t dp = path_of(s.dest, &exact);
                        row(exact ? "path_moved_at_base" : "path_accessed_at_base", {pa(dp), pt(p)});
                    }
                    break;
            }
        }
        if (!blk.terminated) continue;
        uint32_t p = M(bi, blk.stmts.size());
        const auto& t = blk.term;
        switch (t.k) {
            case bir::Term::K::Branch:
                read_operand(t.discr, p);
                break;
            case bir::Term::K::Return:
                use_var(0, p);
                // THE ENVIRONMENT LIVES FOR ONE CALL. A closure body reaches its
                // captures through `self: &'env (mut) Env`, and `'env` ends
                // when the call does: a loan of a BY-VALUE capture's place, or
                // of a `&mut`-captured place (a reborrow through `&'env mut`),
                // may not outlive the return (rustc E0521 / "captured variable
                // cannot escape `FnMut` closure body"). A SHARED by-reference
                // capture is exempt — `&*env.x` through `&'env &'x T` may be
                // copied out at `'x` — and so is anything past a deref, which
                // StorageDead does not reach.
                // A reborrow through a captured `&mut` (`&'env mut &'a mut T`) lives
                // at `'env` too, unless the body is `FnOnce` and owns its environment.
                // ⚠ WHATEVER THE CAPTURE'S MODE. Sema records ImmBorrow for a
                // `&mut` the body only reborrows (`o = Some(&mut *q)`), but a
                // MUTABLE reborrow needs the capture uniquely (rustc's unique
                // borrow), so it is bounded by `'env` all the same; a shared
                // reborrow of an ImmBorrow capture is not (`&*q` copies out).
                if (b_.is_closure)
                    for (bir::LocalId li = 1; li <= b_.n_captures && li < b_.locals.size(); ++li) {
                        const uint8_t mode = b_.locals[li].capture_mode;
                        if (mode != 0) access(p, {li, {}}, Access::StorageDead);
                        if (!b_.fn_once && b_.locals[li].type && b_.locals[li].type.exclusive_borrow())
                            accesses_.push_back({p, {li, {bir::Proj(bir::Proj::K::Deref)}}, Access::StorageDead,
                                                 -1, /*mut_only=*/mode == 0});
                    }
                break;
            case bir::Term::K::Call: {
                for (auto& a : t.args) read_operand(a, p);
                if (t.callee_fn) {
                    std::set<std::string> callee_lts;
                    for (auto lp : t.callee_fn.lifetime_params()) {
                        std::string n(lp);
                        if (!n.empty() && n[0] != '\'') n = "'" + n;
                        callee_lts.insert(std::move(n));
                    }
                    auto ps = t.callee_fn.params();
                    size_t ai = 0;
                    for (auto& pv : ps) {
                        if (ai >= t.args.size()) break;
                        TypeRef dt = pv.decl_type(pool_), st = operand_type_(t.args[ai++]);
                        if (st && mentions_fnptr_(dt))
                            fnptr_generality(st, dt, 0, false, callee_lts, true, t.line, st, dt);
                    }
                    // The result meets its destination: the callee's regions are instantiated.
                    if (t.dest.valid()) {
                        TypeRef rt = t.callee_fn.decl_ret_type(pool_), dt = place_type(t.dest);
                        if (rt && mentions_fnptr_(dt))
                            fnptr_generality(rt, dt, 0, false, own_free_lts(), false, t.line, rt, dt, true);
                    }
                }
                type_test_call_(t, p);
                type_test_closure_(nullptr, &t, p, false);
                dyn_trait_lts_(t, t.dest.valid() ? place_origins(t.dest) : OList{}, p);
                // Two-phase activations happen here.
                for (uint32_t i = 0; i < loans_.size(); ++i)
                    if (loans_[i].activation == p) access(p, loans_[i].place, Access::WriteDeep, int32_t(i));
                if (t.dest.valid()) {
                    OList dst = place_origins(t.dest);
                    // NO CALLEE AND NO TYPE (`T::C` through a bound, resolved at
                    // mono): the result's type is all there is, and a region of
                    // this body it names (`&'a i64` from `T: Foo<'a>`) is data of
                    // that region.
                    if (!t.callee_fn && !t.callee_fty && dst.exact) {
                        std::vector<std::string> ls;
                        TypeRef dt = place_type(t.dest);
                        labels(dt, dt, ls);
                        if (ls.size() == dst.os.size())
                            for (size_t k = 0; k < ls.size(); ++k)
                                if (ls[k] != "'static")
                                    if (auto it = named_origin_.find(ls[k]); it != named_origin_.end())
                                        subset(it->second, dst.os[k], p);
                    }
                    dyn_self_outlives_(t, dst, p);
                    if (!relate_call(t, dst, p))
                    for (size_t ai = 0; ai < t.args.size(); ++ai) {
                        const auto& a = t.args[ai];
                        if (a.k == bir::Operand::K::Const || !a.place.valid()) continue;
                        bool reaches = t.has_sig ? (ai < 64 && (t.sig_to_result >> ai) & 1u)
                                     : (!t.flow || !t.flow->available ||
                                        (ai < 64 && (t.flow->to_result >> ai) & 1u));
                        if (reaches) { OList src = place_origins(a.place); src.exact = false; relate(src, dst, p); }
                    }
                    // A CLOSURE CALL CARRIES WHAT THE CLOSURE HOLDS. The
                    // per-argument mask above can only keep or drop the whole
                    // receiver, and dropping it drops the captures with the
                    // autoref. Relate the receiver's origins PAST the autoref:
                    // those are the closure's own, and `Self::Output` may hold
                    // them.
                    if (t.closure_recv >= 0 && !t.args.empty() &&
                        t.args[0].k != bir::Operand::K::Const && t.args[0].place.valid()) {
                        OList rec = place_origins(t.args[0].place);
                        OList inner;
                        // …those its result may hold, when the literal's body says which.
                        const auto& RL = b_.locals[t.args[0].place.local];
                        TypeRef rct = RL.synth_ref ? RL.synth_pointee : RL.type;
                        while (rct && (rct.kind() == LogosType::Kind::Ref || rct.kind() == LogosType::Kind::MutRef))
                            rct = rct.pointee();
                        std::vector<uint8_t> rmask = t.args[0].place.proj.empty() ? ret_origin_mask_(rct)
                                                                                 : std::vector<uint8_t>{};
                        if (rmask.size() + size_t(t.closure_recv) != rec.os.size()) rmask.clear();
                        // Region by region, where the literal's body said which result regions each reaches.
                        if (const auto* rp = rec.exact && dst.exact && t.args[0].place.proj.empty()
                                                 ? closure_ret_pos_(rct, dst.os.size()) : nullptr) {
                            std::vector<std::vector<uint32_t>> flat;
                            bool ok = true;
                            auto caps = rct.closure_captures();
                            size_t ci = 0;
                            for (auto cap : caps) {
                                if (ci >= rp->caps.size()) { ok = false; break; }
                                const auto& C = rp->caps[ci++];
                                size_t n = 0; count_only(cap, n);
                                if (n == C.pos.size() + 1) {   // held by reference: the env's own `&`, then the place's
                                    flat.push_back(C.loans);
                                    for (auto& v : C.pos) flat.push_back(v);
                                } else if (n == C.pos.size()) {
                                    for (size_t k = 0; k < n; ++k) {
                                        std::vector<uint32_t> v = C.pos[k];
                                        if (k == 0) v.insert(v.end(), C.loans.begin(), C.loans.end());
                                        flat.push_back(std::move(v));
                                    }
                                } else { ok = false; break; }
                            }
                            if (ok && ci == rp->caps.size() && flat.size() + size_t(t.closure_recv) == rec.os.size()) {
                                for (size_t k = 0; k < flat.size(); ++k) {
                                    if (!rmask.empty() && !rmask[k]) continue;
                                    for (uint32_t m : flat[k])
                                        if (m < dst.os.size()) subset(rec.os[size_t(t.closure_recv) + k], dst.os[m], p);
                                }
                                goto closure_result_related;
                            }
                        }
                        for (size_t k = size_t(t.closure_recv); k < rec.os.size(); ++k) {
                            if (!rmask.empty() && !rmask[k - size_t(t.closure_recv)]) continue;
                            inner.os.push_back(rec.os[k]);
                            inner.inv.push_back(rec.inv[k]);
                        }
                        if (!inner.os.empty()) { inner.exact = false; relate(inner, dst, p); }
                    }
                    closure_result_related:;
                    // ⚠ AN INDIRECT CALL HAS NO BODY TO SUMMARISE, so its
                    // out-param flow is the CONSERVATIVE one: anything handed
                    // to it may be stored through any argument it can write
                    // through. `let g: fn(&C, &mut Vec<B>) = stash2; g(&c, &mut
                    // vs); c.bump();` held a loan of `c` inside `vs` and went
                    // unrefused, because this loop is gated on a summary a fn
                    // POINTER cannot have — the pointer could be any function
                    // with that signature. The mask comes from the TYPE, the
                    // only thing the call site knows.
                    if (!t.flow && t.has_sig && t.sig_mut_params) {
                        for (size_t j = 0; j < t.args.size() && j < 64; ++j) {
                            if (!((t.sig_mut_params >> j) & 1u)) continue;
                            if (!t.args[j].place.valid()) continue;
                            // INTO WHAT THE REFERENCE POINTS AT: a store through a
                            // `&mut` writes its pointee, not the reference's own
                            // region (which only says how long the borrow lasts).
                            OList dstj = place_origins(t.args[j].place);
                            const bir::Place& jpl = t.args[j].place;
                            const bool jref = jpl.proj.empty() &&
                                (b_.locals[jpl.local].synth_ref || is_borrowing_pointer(b_.locals[jpl.local].type));
                            if (jref && dstj.exact && dstj.os.size() > 1) {
                                dstj.os.erase(dstj.os.begin()); dstj.inv.erase(dstj.inv.begin());
                            }
                            if (dstj.os.empty()) continue;
                            // BY THE CALLEE'S SIGNATURE, where it has one: an
                            // argument's region can be stored through parameter j
                            // only if that region is NAMED in j's pointee — the
                            // same lifetime, or a type parameter. An ELIDED one is
                            // a fresh late-bound region of the call and can never
                            // be (`fn f(v: &mut Vec<&i64>, x: &i64) { v.push(x) }`
                            // is refused in `f` itself). Without this, a callee with
                            // no summary — `WMap::set(&mut self, k: str, ..)`,
                            // which copies `k` — was taken to keep the key's loan.
                            std::vector<std::string> lj;
                            auto cps = t.callee_fn ? t.callee_fn.params() : decltype(t.callee_fn.params()){};
                            auto decl_of = [&](size_t k) {
                                TypeRef d = cps[k].decl_type(pool_);
                                return d ? d : cps[k].type(pool_);
                            };
                            if (t.callee_fn && j < cps.size()) {
                                labels(decl_of(j), cps[j].type(pool_), lj);
                                if (lj.size() == dstj.os.size() + 1) lj.erase(lj.begin());
                                else if (lj.size() != dstj.os.size()) lj.clear();
                            }
                            for (size_t i2 = 0; i2 < t.args.size(); ++i2) {
                                if (i2 == j) continue;
                                const auto& ai = t.args[i2];
                                if (ai.k == bir::Operand::K::Const || !ai.place.valid()) continue;
                                OList src = place_origins(ai.place);
                                if (src.os.empty()) continue;
                                std::vector<std::string> la;
                                if (!lj.empty() && i2 < cps.size()) {
                                    labels(decl_of(i2), arg_label_type_(cps[i2].type(pool_), ai.place), la);
                                    if (la.size() != src.os.size()) la.clear();
                                }
                                if (la.empty() || lj.empty()) {
                                    src.exact = false;
                                    relate(src, dstj, p);
                                    continue;
                                }
                                auto elided_l = [](const std::string& l) { return l.empty() || l.starts_with("'%"); };
                                auto concrete = [](const std::string& l) {
                                    return l.size() > 1 && l[0] == '\'' && l[1] != '%' && l != "'static";
                                };
                                const auto tpb = callee_tp_bounds_(t.callee_fn);
                                for (size_t k = 0; k < src.os.size(); ++k) {
                                    if (elided_l(la[k])) continue;          // never storable
                                    for (size_t m = 0; m < dstj.os.size(); ++m) {
                                        if (concrete(la[k]) && concrete(lj[m]) && la[k] != lj[m]) continue;
                                        if (tp_store_apart_(la[k], lj[m], tpb)) continue;
                                        subset(src.os[k], dstj.os[m], p);
                                    }
                                }
                            }
                        }
                    }
                    // Out-params: argument i stored behind `&mut` argument j.
                    if (t.flow && t.flow->available)
                        for (size_t j = 0; j < t.flow->to_outparam.size() && j < t.args.size(); ++j) {
                            uint64_t mask = t.flow->to_outparam[j];
                            if (!mask || !t.args[j].place.valid()) continue;
                            // Only a parameter whose DECLARED type can be written
                            // through is an out-parameter (a `&mut`, or a value
                            // holding one). A generic `value: T` is moved in, and
                            // the generic body cannot write through it, whatever
                            // `T` is at this call (Vec::push with T = &mut X).
                            if (t.callee_fn) {
                                auto ps = t.callee_fn.params();
                                if (j < ps.size()) {
                                    TypeRef dt = ps[j].decl_type(pool_) ? ps[j].decl_type(pool_) : ps[j].type(pool_);
                                    bool writable = dt && bc_holds_mut_ref_type(ts_, dt);
                                    if (!writable) continue;
                                }
                            }
                            const bir::Place& jp = t.args[j].place;
                            OList into = place_origins(jp.with(bir::Proj(bir::Proj::K::Deref)));

                            TypeRef pointee;
                            if (jp.proj.empty()) {
                                if (b_.locals[jp.local].synth_ref) pointee = b_.locals[jp.local].synth_pointee;
                                else if (TypeRef jt = b_.locals[jp.local].type;
                                         jt && (jt.kind() == LogosType::Kind::MutRef || jt.kind() == LogosType::Kind::Ref))
                                    pointee = jt.pointee();
                            }
                            for (size_t ai = 0; ai < t.args.size() && ai < 64; ++ai) {
                                if (!((mask >> ai) & 1u) || !t.args[ai].place.valid()) continue;
                                // An argument is never stored behind ITS OWN
                                // reference: `&'s mut v` flowing into `*v` would
                                // make `v` hold a loan of itself, which Rust's
                                // region check rejects in the callee.
                                if (ai == j) continue;
                                const bir::Place& ap = t.args[ai].place;
                                OList src = place_origins(ap);
                                TypeRef st;
                                if (ap.proj.empty()) {
                                    if (b_.locals[ap.local].synth_ref) {
                                        auto sp = b_.locals[ap.local].synth_pointee;
                                        (void)sp;   // a synthetic reference: its own type is not recorded
                                    } else {
                                        st = b_.locals[ap.local].type;
                                    }
                                }
                                if (relate_into_type_arg(src, st, into, pointee, p)) continue;
                                // BY THE CALLEE'S LABELS, where both ends have one.
                                // `fn set(&mut self, l: &'a i64, r: &'b i64)` on
                                // `P<'a, 'b>` stores `l` into the `'a` field and
                                // `r` into the `'b` one; the all-to-all relation
                                // below also sent `l` into `'b`, which is invisible
                                // while a `&mut`'s inner regions make no claim and
                                // a false "'x: 'y" the moment they do. Two DIFFERENT
                                // written or minted labels never meet; anything
                                // unknown, a type parameter's, or 'static still does.
                                if (t.callee_fn) {
                                    auto cps = t.callee_fn.params();
                                    if (ai < cps.size() && j < cps.size()) {
                                        auto decl = [&](size_t k) {
                                            TypeRef d = cps[k].decl_type(pool_);
                                            return d ? d : cps[k].type(pool_);
                                        };
                                        std::vector<std::string> la, lj;
                                        labels(decl(ai), arg_label_type_(cps[ai].type(pool_), t.args[ai].place), la);
                                        labels(decl(j), cps[j].type(pool_), lj);
                                        if (la.size() == src.os.size() && lj.size() == into.os.size() + 1) {
                                            auto concrete = [](const std::string& l) {
                                                return l.size() > 1 && l[0] == '\'' && l != "'static";
                                            };
                                            // The callee's own `'b: 'a` lets `'b` data be
                                            // stored under `'a` (closed over the names).
                                            std::set<std::pair<std::string, std::string>> co;
                                            for (auto [lo, sh] : t.callee_fn.lifetime_outlives())
                                                co.emplace(std::string(lo), std::string(sh));
                                            for (bool grew = true; grew;) {
                                                grew = false;
                                                for (auto x : std::vector(co.begin(), co.end()))
                                                    for (auto y : std::vector(co.begin(), co.end()))
                                                        if (x.second == y.first && co.emplace(x.first, y.second).second) grew = true;
                                            }
                                            const auto tpb = callee_tp_bounds_(t.callee_fn);
                                            for (size_t k = 0; k < src.os.size(); ++k)
                                                for (size_t m = 0; m < into.os.size(); ++m) {
                                                    const std::string& from = la[k];
                                                    const std::string& to = lj[m + 1];
                                                    // A 'static slot takes only 'static data: the callee's checked
                                                    // body stores no `'a` there without `'a: 'static` (`&mut &'a
                                                    // S<dyn Tr>` holds `'a` and the object's default 'static).
                                                    const bool apart = (concrete(from) && concrete(to) && from != to &&
                                                                        !co.count({from, to})) ||
                                                                       (concrete(from) && to == "'static" &&
                                                                        !co.count({from, to})) ||
                                                                       tp_store_apart_(from, to, tpb);
                                                    // A region the definition writes 'static takes only
                                                    // what the callee's own (checked) body stores there.
                                                    if (!apart && !def_static_origins_.count(into.os[m]))
                                                        subset(src.os[k], into.os[m], p);
                                                }
                                            continue;
                                        }
                                    }
                                }
                                OList srcx = src; srcx.exact = false;
                                OList intox; intox.exact = false;
                                for (size_t m = 0; m < into.os.size(); ++m)
                                    if (!def_static_origins_.count(into.os[m])) {
                                        intox.os.push_back(into.os[m]); intox.inv.push_back(into.inv[m]);
                                    }
                                relate(srcx, intox, p);
                            }
                        }
                    write_place(t.dest, p);
                }
                break;
            }
            default:
                break;
        }
    }
    point_ties(entry);
    invalidations();
    initialization();

    insert_into(db, syms);
}

// The facts `emit` computed, into a database (of either rule program, ADR
// 0028 O1). `emit` builds this object's state — points, loans, origins — so it
// runs once; a second database is filled from the rows it recorded.
void BirFacts::insert_into(dl::Database& db, dl::Symbols& syms) const {
    const dl::Program& prog = db.program();
    std::vector<dl::Value> vals;
    for (auto& [rel, vs] : rows_) {
        auto r = prog.relation(rel);
        if (!r) continue;
        vals.clear();
        for (auto& v : vs) vals.push_back(syms.intern(v));
        db.insert(*r, vals);
    }
}

// ── Running the rules ────────────────────────────────────────────────────────

static std::string bir_dump(const bir::Body& b) {
    auto place = [&](const bir::Place& p) {
        if (!p.valid()) return std::string("_");
        std::string s = b.locals[p.local].name;
        for (auto& pj : p.proj) {
            if (pj.k == bir::Proj::K::Deref) s = "(*" + s + ")";
            else if (pj.k == bir::Proj::K::Field) s += "." + pj.field;
            else s += "[" + (pj.index == bir::kNoLocal ? std::string("c") : b.locals[pj.index].name) + "]";
        }
        return s;
    };
    auto opnd = [&](const bir::Operand& o) {
        switch (o.k) {
            case bir::Operand::K::Const: return std::string("const");
            case bir::Operand::K::Copy:  return "copy " + place(o.place);
            default:                     return "move " + place(o.place);
        }
    };
    std::string out = "bir " + b.name + "\n";
    for (size_t i = 0; i < b.locals.size(); ++i) {
        const auto& l = b.locals[i];
        const char* k = l.kind == bir::LocalKind::Return ? "ret" : l.kind == bir::LocalKind::Param ? "param"
                      : l.kind == bir::LocalKind::User ? "let" : "tmp";
        std::string extra;
        if (l.type && (l.type.kind() == LogosType::Kind::Enum || l.type.kind() == LogosType::Kind::Struct))
            extra = std::format("  [targs={} lts={} name={}]", l.type.type_args().size(),
                                l.type.lifetime_args().size(),
                                l.type.kind() == LogosType::Kind::Enum ? std::string(l.type.enum_name())
                                                                       : std::string(l.type.struct_name()));
        out += std::format("  {} {}{}: {}{}\n", k, l.is_mut ? "mut " : "", l.name,
                           l.type ? std::string(type_str(l.type)) : std::string("?"), extra);
    }
    for (size_t bi = 0; bi < b.blocks.size(); ++bi) {
        out += std::format("  bb{}:\n", bi);
        for (auto& s : b.blocks[bi].stmts) {
            switch (s.k) {
                case bir::Stmt::K::Assign: {
                    std::string rv;
                    if (s.rv.k == bir::Rvalue::K::Ref)
                        rv = std::format("{}{} {}", s.rv.what, s.rv.two_phase ? "(2ph)" : "", place(s.rv.place));
                    else if (s.rv.k == bir::Rvalue::K::RawAddr) rv = "raw " + place(s.rv.place);
                    else {
                        rv = s.rv.k == bir::Rvalue::K::Use ? "" : s.rv.what + "(";
                        for (size_t i = 0; i < s.rv.ops.size(); ++i) rv += (i ? ", " : "") + opnd(s.rv.ops[i]);
                        if (s.rv.k != bir::Rvalue::K::Use) rv += ")";
                    }
                    out += std::format("    {} = {}    @{}\n", place(s.dest), rv, s.line);
                    break;
                }
                case bir::Stmt::K::StorageDead: out += "    dead " + b.locals[s.local].name + "\n"; break;
                case bir::Stmt::K::Drop:        out += "    drop " + place(s.dest) + "\n"; break;
                case bir::Stmt::K::Read: {
                    out += "    read";
                    for (auto& o : s.rv.ops) out += " " + opnd(o);
                    out += "\n";
                    break;
                }
            }
        }
        const auto& t = b.blocks[bi].term;
        std::string tg;
        for (auto x : t.targets) tg += std::format(" bb{}", x);
        switch (t.k) {
            case bir::Term::K::Goto:   out += "    goto" + tg + "\n"; break;
            case bir::Term::K::Branch: out += "    branch " + opnd(t.discr) + " ->" + tg + "\n"; break;
            case bir::Term::K::Return: out += "    return\n"; break;
            case bir::Term::K::Unreachable: out += "    unreachable\n"; break;
            case bir::Term::K::Call: {
                std::string as;
                for (size_t i = 0; i < t.args.size(); ++i) as += (i ? ", " : "") + opnd(t.args[i]);
                std::string rs = t.callee_fn ? std::string(t.callee_fn.name()) : std::string("-");
                bool decl = t.callee_fn && t.callee_fn.decl_ret_type(nullptr).addr() !=
                                               t.callee_fn.ret_type(nullptr).addr();
                out += std::format("    {} = call {}({}) ->{}    @{}   [resolved={} decl={}]\n", place(t.dest),
                                   t.callee, as, tg, t.line, rs, decl ? "yes" : "no");
                break;
            }
        }
    }
    for (auto& u : b.unsupported) out += "  unsupported: " + u + "\n";
    return out;
}

// A verdict error keeps its source line as DATA (ADR 0030 H0), not only
// inside the message text: the diagnostic it becomes carries file and line.
struct BirError {
    std::string msg;
    uint32_t    line = 0;
    // Ordered and deduplicated by the message first, as the plain strings were.
    bool operator<(const BirError& o) const { return msg != o.msg ? msg < o.msg : line < o.line; }
    bool operator==(const BirError& o) const { return msg == o.msg && line == o.line; }
};
struct BirVerdict {
    std::vector<std::string> unsupported;
    std::vector<BirError> errors;
    bool ran = false;
    void add(uint32_t line, std::string msg) { errors.push_back({std::move(msg), line}); }
};

// The two rule programs over ONE symbol table, so one fact emission serves
// either: logos_bc.dl (precise) and logos_bc_pre.dl (the location-insensitive
// pre-pass, ADR 0028 O1). The rules' constants are interned here at parse time.
static dl::Symbols& bc_symbols() { static dl::Symbols syms; return syms; }
static dl::Program bc_parse_(const char* file) {
    dl::IncludeResolver inc = [](std::string_view n) -> std::optional<std::string> {
        if (auto t = dl::embedded_rule_file(n)) return std::string(*t);
        return std::nullopt;
    };
    auto text = dl::embedded_rule_file(file);
    if (!text) { std::fprintf(stderr, "logosc: internal: %s is not embedded\n", file); std::abort(); }
    auto p = dl::Program::parse(*text, file, bc_symbols(), inc);
    if (!p) { std::fprintf(stderr, "logosc: internal: %s\n", p.error().str().c_str()); std::abort(); }
    return std::move(*p);
}
static const dl::Program& bc_rules_pre() {
    static const dl::Program prog = bc_parse_("logos_bc_pre.dl");
    return prog;
}
static const dl::Program& bc_rules_full() {
    static const dl::Program prog = bc_parse_("logos_bc.dl");
    return prog;
}
// Each thread's facts are interned into its own copy of the rules' table
// (ADR 0049 R4), cut back to the rules' strings before each function: a
// symbol's id is a function of the body alone, never of the schedule.
static dl::Symbols& bc_thread_symbols() {
    thread_local dl::Symbols syms = (bc_rules_pre(), bc_rules_full(), bc_symbols());
    return syms;
}
static const dl::Program& bc_rules(dl::Symbols*& syms_out) {
    syms_out = &bc_thread_symbols();
    return bc_rules_full();
}

// `LOGOS_BC_SLOW=<ms>` names every function whose check costs more than that,
// with the size of the body it cost it on. A whole-module time says the checker
// is slow; only a per-function one says WHERE, and the shape of the blow-up
// (locals, loans, points) is the first thing a cubic rule set shows.
struct BirSlowTimer {
    const bir::Body& b; std::chrono::steady_clock::time_point t0; long thresh;
    // What actually drives the rules' cost: `locals` and `stmts` say how big the
    // SOURCE is, and two sibling functions of the same size can differ 200x.
    size_t loans = 0, origins = 0, points = 0, subset = 0, ocl = 0, rounds = 0, derived = 0;
    explicit BirSlowTimer(const bir::Body& body) : b(body), thresh(threshold()) {
        if (thresh >= 0) t0 = std::chrono::steady_clock::now();
    }
    // Read ONCE: this runs per function, and the probe must not be a cost of
    // its own in the path it is there to price.
    static long threshold() {
        static const long t = [] {
            const char* e = std::getenv("LOGOS_BC_SLOW");
            return e ? std::atol(e) : -1L;
        }();
        return t;
    }
    ~BirSlowTimer() {
        if (thresh < 0) return;
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - t0).count();
        if (ms >= thresh) {
            size_t stmts = 0;
            for (auto& blk : b.blocks) stmts += blk.stmts.size();
            std::fprintf(stderr, "bc-slow: %7lld ms  loans=%-5zu origins=%-6zu points=%-6zu "
                                 "SUBSET=%-8zu ocl=%-8zu ROUNDS=%-6zu DERIVED=%-10zu stmts=%-5zu %s\n",
                         (long long)ms, loans, origins, points, subset, ocl,
                         rounds, derived, stmts, b.name.c_str());
            std::fflush(stderr);  // redirected stderr is BLOCK-buffered: without
                                  // this the list only appears at exit, which is
                                  // useless for watching a run that takes 20 min
        }
    }
};

// Check ONE body and append what it says to `v`. A function and a closure are
// the same question asked of different bodies, so they run the same rules.
// What one closure body requires of the frame that built it: pairs of CAPTURE
// INDICES (a, b) meaning "a loan of capture a's place reaches capture b". Read
// off the body's own statements — a small flow over locals, not a second
// analysis — and closed over an INNER closure's requirements, whose operands
// name this body's captures.
static void closure_requirements(const bir::Body& b, ClosureReqs& out) {
    if (!b.is_closure || !b.n_captures || b.name.size() <= 8) return;
    auto cap = [&](bir::LocalId l) { return l >= 1 && l <= b.n_captures ? int(l) - 1 : -1; };
    std::map<bir::LocalId, std::set<uint32_t>> carry;   // local -> captures it holds a loan of
    std::map<bir::LocalId, int> desig;                  // local -> the capture it points AT
    auto& reqs = out[b.name.substr(8)];
    auto note = [&](const std::set<uint32_t>& from, int to) {
        if (to < 0) return;
        for (uint32_t f : from) if (f != uint32_t(to)) reqs.emplace(f, uint32_t(to));
    };
    // A loop's back edge can make a carry visible only on a second reading, so
    // this repeats until nothing new is learned.
    for (int round = 0; round < 4; ++round) {
        const size_t before = reqs.size();
        size_t carried = 0;
        for (auto& [l, cs] : carry) carried += cs.size();
        for (auto& blk : b.blocks) for (auto& st : blk.stmts) {
            if (st.k != bir::Stmt::K::Assign) continue;
            std::set<uint32_t> src;
            if (st.rv.k == bir::Rvalue::K::Ref) {
                if (int c = cap(st.rv.place.local); c >= 0) src.insert(uint32_t(c));
                if (auto it = carry.find(st.rv.place.local); it != carry.end())
                    src.insert(it->second.begin(), it->second.end());
                if (st.dest.proj.empty()) desig[st.dest.local] = cap(st.rv.place.local);
            } else {
                for (auto& op : st.rv.ops)
                    if (op.place.valid())
                        if (auto it = carry.find(op.place.local); it != carry.end())
                            src.insert(it->second.begin(), it->second.end());
                if (st.rv.k == bir::Rvalue::K::Aggregate && !st.rv.what.empty())
                    if (auto ir = out.find(st.rv.what); ir != out.end())
                        for (auto& [ia, ib] : ir->second) {
                            if (ia >= st.rv.ops.size() || ib >= st.rv.ops.size()) continue;
                            const bir::Place& pa = st.rv.ops[ia].place;
                            const bir::Place& pb = st.rv.ops[ib].place;
                            if (!pa.valid() || !pb.valid()) continue;
                            std::set<uint32_t> from;
                            if (auto it = carry.find(pa.local); it != carry.end()) from = it->second;
                            if (int c = cap(pa.local); c >= 0) from.insert(uint32_t(c));
                            auto d = desig.find(pb.local);
                            note(from, d != desig.end() ? d->second : cap(pb.local));
                        }
            }
            if (src.empty()) continue;
            // A RESULT TIED BY AN `Fn*` BOUND (`for<'z> FnOnce(&'z i64) -> &'z
            // i64`) is the call's late-bound region: a capture's loan returned
            // there must outlive EVERY such region, i.e. be 'static — rustc
            // E0597 on the captured local in the parent (regions-nested-fns-2).
            if (st.dest.local == 0 && st.dest.proj.empty() && b.ret_tied)
                for (uint32_t f : src) reqs.emplace(f, kReqStatic);
            note(src, cap(st.dest.local));
            carry[st.dest.local].insert(src.begin(), src.end());
        }
        size_t after = 0;
        for (auto& [l, cs] : carry) after += cs.size();
        if (reqs.size() == before && after == carried) break;
    }
    // The captures the result may hold: locals a statement or a call mentions
    // together are one class (a flow in either direction, through a reference
    // taken, written through or handed to a call alike), and a capture in the
    // result's class may reach it. Coarse in one direction only: it can only
    // add a capture.
    {
        std::vector<uint32_t> up(b.locals.size());
        for (uint32_t i = 0; i < up.size(); ++i) up[i] = i;
        std::function<uint32_t(uint32_t)> find = [&](uint32_t x) { return up[x] == x ? x : up[x] = find(up[x]); };
        auto join = [&](bir::LocalId a, bir::LocalId c) {
            if (a < up.size() && c < up.size()) up[find(a)] = find(c);
        };
        // A local whose type holds no loan (a scalar, a `&'static T`) carries no capture's: what is
        // written into it is not joined (`g()` of a closure returning `&'static i64`).
        std::function<bool(TypeRef, int)> no_loan = [&](TypeRef t, int d) -> bool {
            if (!t || d > 16) return false;
            switch (t.kind()) {
                using K = LogosType::Kind;
                case K::Void: case K::Bool: case K::Char: case K::F32: case K::F64:
                case K::I8: case K::I16: case K::I24: case K::I32: case K::I56: case K::I64: case K::I128:
                case K::U8: case K::U16: case K::U24: case K::U32: case K::U56: case K::U64: case K::U128:
                case K::Usize: case K::Isize: case K::IntLit: case K::FloatLit:
                    return true;
                case K::Ref: case K::MutRef:   // `&'static T` requires `T: 'static`
                    return t.lifetime() == "'static" || t.lifetime() == "static";
                case K::Array: return no_loan(t.elem(), d + 1);
                case K::Tuple:
                    for (auto e : t.tuple_elems()) if (!no_loan(e, d + 1)) return false;
                    return true;
                default: return false;
            }
        };
        auto join_place = [&](bir::LocalId d, const bir::Place& q) {
            if (!q.valid() || (d < b.locals.size() && !b.locals[d].synth_ref && no_loan(b.locals[d].type, 0))) return;
            join(d, q.local);
            for (auto& pj : q.proj) if (pj.index != bir::kNoLocal) join(d, pj.index);
        };
        for (auto& blk : b.blocks) {
            for (auto& st : blk.stmts) {
                if (st.k != bir::Stmt::K::Assign || !st.dest.valid()) continue;
                join_place(st.dest.local, st.dest);
                join_place(st.dest.local, st.rv.place);
                for (auto& op : st.rv.ops) if (op.k != bir::Operand::K::Const) join_place(st.dest.local, op.place);
            }
            if (blk.term.k == bir::Term::K::Call && blk.term.dest.valid()) {
                join_place(blk.term.dest.local, blk.term.dest);
                for (auto& op : blk.term.args) if (op.k != bir::Operand::K::Const) join_place(blk.term.dest.local, op.place);
            }
        }
        for (uint32_t c = 0; c < b.n_captures && c + 1 < up.size(); ++c)
            if (find(c + 1) == find(0)) reqs.emplace(c, kReqRet);
        reqs.emplace(kReqRet, kReqRet);
    }
    if (reqs.empty()) out.erase(b.name.substr(8));
}

static void bir_check_body(bir::Body& body, const lir::LProgram& prog,
                           const TypeSets& ts, BirVerdict& v,
                           const ClosureReqs* creqs = nullptr, ClosureTyReqs* tyreqs = nullptr) {
    BirSlowTimer slow_timer_(body);
    const char* dump = std::getenv("LOGOS_BIR_DUMP");
    bool want_dump = dump && body.name.find(dump) != std::string::npos;
    if (want_dump) std::fputs(bir_dump(body).c_str(), stderr);

    dl::Symbols* syms = nullptr;
    const dl::Program& rules_full = bc_rules(syms);
    BirFacts facts(body, prog, ts, creqs, tyreqs);
    bool emitted = false;
    // One database per program per thread, cleared between functions: the
    // rules are planned and the relations' memory allocated once.
    // ADR 0028 O1: the location-insensitive pre-pass first. When it finds no
    // potential loan error (no loan reaches a live origin where it is
    // invalidated, no placeholder loan reaches another placeholder unrelated
    // to it — even ignoring WHERE), the precise analysis cannot find one, and
    // the pre-pass's verdicts are the checker's. A dump wants the precise
    // program's provenance, so it always runs.
    const dl::Program* rp = &rules_full;
    dl::Database* dbp = nullptr;
    const bool dumping = want_dump || std::getenv("LOGOS_DL_DUMP");
    if (!dumping) {
        const dl::Program& rules_pre = bc_rules_pre();
        thread_local std::unique_ptr<dl::Database> tl_pre;
        if (!tl_pre || &tl_pre->program() != &rules_pre)
            tl_pre = std::make_unique<dl::Database>(rules_pre, *syms, /*provenance=*/false);
        else
            tl_pre->clear(/*provenance=*/false);
        facts.emit(*tl_pre, *syms);
        emitted = true;
        if (body.is_closure && tyreqs && body.name.size() > 8) tyreqs->ret_pos[body.name.substr(8)] = facts.closure_ret_positions();
        tl_pre->run();
        auto prel = [&](const char* n) -> const dl::Relation& { return tl_pre->relation(*rules_pre.relation(n)); };
        if (prel("potential_errors").size() == 0 && prel("potential_subset_errors").size() == 0 &&
            prel("potential_escape_errors").size() == 0) {
            rp = &rules_pre;
            dbp = tl_pre.get();
        }
    }
    if (!dbp) {
        thread_local std::unique_ptr<dl::Database> tl_db;
        if (!tl_db || &tl_db->program() != &rules_full)
            tl_db = std::make_unique<dl::Database>(rules_full, *syms, /*provenance=*/want_dump);
        else
            tl_db->clear(/*provenance=*/want_dump);
        if (emitted) facts.insert_into(*tl_db, *syms);
        else {
            facts.emit(*tl_db, *syms);
            if (body.is_closure && tyreqs && body.name.size() > 8) tyreqs->ret_pos[body.name.substr(8)] = facts.closure_ret_positions();
        }
        dbp = tl_db.get();
        const dl::Program& rules = rules_full;
        if (const char* dir = std::getenv("LOGOS_DL_DUMP"); dir && (!dump || want_dump)) {
            std::string sub = body.name;
            for (char& c : sub) if (!std::isalnum(static_cast<unsigned char>(c))) c = '_';
            std::filesystem::path d = std::filesystem::path(dir) / sub.substr(0, 120);
            std::error_code ec;
            std::filesystem::create_directories(d, ec);
            std::map<std::string, std::string> files;
            for (uint32_t r = 0; r < rules.relations().size(); ++r)
                if (rules.relations()[r].input) files[rules.relations()[r].name];
            for (auto& [rel, vals] : facts.rows()) {
                std::string line;
                for (size_t i = 0; i < vals.size(); ++i) line += (i ? "\t" : "") + vals[i];
                files[rel] += line + "\n";
            }
            for (auto& [rel, text] : files) {
                if (std::FILE* f = std::fopen((d / (rel + ".facts")).c_str(), "w")) {
                    std::fputs(text.c_str(), f);
                    std::fclose(f);
                }
            }
        }
        dbp->run();
    }
    dl::Database& db = *dbp;
    const dl::Program& rules = *rp;
    slow_timer_.loans   = facts.loans().size();
    slow_timer_.origins = facts.n_origins();
    slow_timer_.points  = facts.n_points();
    v.ran = true;
    auto rel = [&](const char* n) -> const dl::Relation& { return db.relation(*rules.relation(n)); };
    slow_timer_.subset = rel("subset").size();
    slow_timer_.ocl    = rel("origin_contains_loan_on_entry").size();
    slow_timer_.rounds  = db.stats().rounds;
    slow_timer_.derived = db.stats().derived;
    auto sym = [&](dl::Value x) { return std::string(syms->name(x)); };
    auto num = [](const std::string& s) { return uint32_t(std::stoul(s.substr(1))); };
    {
        const dl::Relation& R = rel("errors");
        for (size_t i = 0; i < R.size(); ++i) {
            auto row = R.row(i);
            uint32_t L = num(sym(row[0])), P = num(sym(row[1]));
            const auto& loan = facts.loans()[L];
            // ⚠ THE WORDING IS RUSTC'S, NOT POLONIUS'S. "borrow ... is used
            // after an access ... invalidated it" describes the RULE that
            // fired; a reader needs to know what they did — borrowed again,
            // assigned, moved, or read — and that is exactly what the
            // invalidating access says. 1029 pinned diagnostics across the
            // corpus spell these, and rustc spells them the same way.
            const std::string nm = facts.place_str(loan.place);
            const uint32_t at = facts.point_line(P);
            std::string msg;
            const unsigned ik = facts.invalidation_kind(L, P);
            // A conflict over a BOX'S CONTENT names the Box when the access
            // touched the Box itself: `&*x` then `free(x)` is rustc's "cannot
            // move out of `x`", the loan being of `*x`. A death (ik 3, a drop)
            // keeps the borrowed place (`*bx` does not live long enough).
            const bir::Place* ap = facts.invalidating_place(L, P);
            const std::string an = ap && facts.box_content_of(loan.place, *ap) ? facts.place_str(*ap) : nm;
            // E0510: a FAKE borrow was hit — the program changed what an index
            // is reading, or what a match is testing, while that was going on.
            // rustc names the construct, not the borrow.
            if (loan.fake && (ik == 4 || ik == 2)) {
                const char* where = loan.fake == 1 ? "indexing expression" : "match guard";
                msg = ik == 4 ? std::format("cannot assign '{}' in {}", an, where)
                              : std::format("cannot mutably borrow '{}' in {}", an, where);
                v.add(at, std::format("line {}: {}", at, msg));
                continue;
            }
            switch (ik) {
                case 1:
                    // A new SHARED borrow only conflicts with a mutable loan.
                    msg = std::format("cannot borrow '{}' as immutable because it is also "
                                      "borrowed as mutable", an);
                    break;
                case 2:
                    msg = loan.mut_
                        ? std::format("cannot borrow '{}' as mutable more than once at a time", an)
                        : std::format("cannot borrow '{}' as mutable because it is also "
                                      "borrowed as immutable", an);
                    break;
                case 3: {
                    // A loan killed by a StorageDead in a block that RETURNS was
                    // still live at the return, and rustc splits that three ways
                    // by WHOSE datum escapes and HOW — the reader's mistake is a
                    // different one in each, and answering all three with
                    // "cannot return reference to local variable" was wrong on a
                    // function that returns nothing and borrows a PARAMETER.
                    //   param            → E0521 borrowed data escapes (out-param)
                    //   local, ret carries a region → E0515 cannot return reference
                    //   otherwise        → E0597 does not live long enough
                    const bir::LocalKind lk = body.locals[loan.place.local].kind;
                    const bool ret_carries =
                        bir_type_carries_loans(body.locals[0].type, prog, ts, 0, nullptr, /*statics=*/true);
                    const bir::Local& lroot = body.locals[loan.place.local];
                    if (facts.at_return(P) && body.is_closure && lroot.is_capture)
                        // The capture's place is the closure's ENVIRONMENT, which
                        // the call only borrows (see the Return arm in BirFacts).
                        msg = lroot.capture_mode == 1 || loan.place.has_deref()
                            ? std::string("captured variable cannot escape `FnMut` closure body")
                            : std::format("borrowed data escapes outside of closure: '{}'", nm);
                    else if (facts.at_return(P) && lk == bir::LocalKind::Param)
                        msg = std::format("borrowed data escapes outside of function: '{}'", nm);
                    else if (facts.at_return(P) && ret_carries)
                        msg = loan.place.proj.empty() && lk == bir::LocalKind::Temp
                            ? std::string("cannot return reference to temporary value: dangling reference")
                            : std::format("cannot return reference to local variable '{}': "
                                          "dangling reference", nm);
                    // A TEMPORARY HAS NO NAME THE READER WROTE. `_t3` is this
                    // lowering's own bookkeeping, and printing it asks the
                    // reader to find a local that does not exist in the source;
                    // rustc calls the same thing a temporary value (E0716).
                    else if (lk == bir::LocalKind::Temp && loan.place.proj.empty())
                        msg = "temporary value dropped while borrowed";
                    else
                        msg = std::format("'{}' does not live long enough: it is borrowed here and "
                                          "used after '{}' goes out of scope", nm, nm);
                    break;
                }
                case 4:  msg = std::format("cannot assign to '{}' because it is borrowed", an); break;
                case 5:
                    // A DESTRUCTOR running over a value while a reborrow of
                    // what it points at is live (`fn f(s: S) -> &mut i64 {
                    // return s.url; }` with `impl Drop for S`): rustc E0713.
                    msg = facts.at_replace(P)
                        ? std::format("cannot assign to '{}' because it is borrowed", an)
                        : facts.at_drop(P) && facts.place_has_borrowing_deref(loan.place)
                        ? std::format("borrow may still be in use when destructor runs: '{}' (E0713)", nm)
                        // A DROP of a still-borrowed value: rustc's E0716 for a
                        // temporary, E0597 for a named local — the drop is the
                        // "does not live long enough" point, not a move.
                        : facts.at_drop(P) && (body.locals[loan.place.local].kind == bir::LocalKind::Temp ||
                                               body.locals[loan.place.local].name.starts_with("__rtmp"))
                        ? std::string("temporary value dropped while borrowed")
                        : facts.at_drop(P)
                        ? std::format("'{}' does not live long enough: it is borrowed here and "
                                      "used after '{}' goes out of scope", nm, nm)
                        : std::format("cannot move out of '{}' because it is borrowed", an);
                    break;
                case 6:  msg = std::format("cannot use '{}' because it was mutably borrowed", an); break;
                default:
                    msg = loan.mut_
                        ? std::format("cannot use '{}' because it was mutably borrowed", an)
                        : std::format("cannot borrow '{}' as mutable because it is also "
                                      "borrowed as immutable", an);
            }
            v.add(at, std::format("line {}: {}", at, msg));
        }
    }
    {
        // A loan of the body's own storage held by a caller's region, where no
        // invalidation reported it (the storage's end is unreachable).
        std::set<uint32_t> reported;
        const dl::Relation& E = rel("errors");
        for (size_t i = 0; i < E.size(); ++i) reported.insert(num(sym(E.row(i)[0])));
        const dl::Relation& R = rel("escape_errors");
        for (size_t i = 0; i < R.size(); ++i) {
            const uint32_t L = num(sym(R.row(i)[0]));
            if (!reported.insert(L).second) continue;
            const auto& loan = facts.loans()[L];
            const std::string nm = facts.place_str(loan.place);
            v.add(loan.line, std::format("line {}: '{}' does not live long enough: it is borrowed for a region "
                                         "of the caller, which outlives this function", loan.line, nm));
        }
    }
    {
        const dl::Relation& R = rel("move_errors");
        for (size_t i = 0; i < R.size(); ++i) {
            auto row = R.row(i);
            const uint32_t x = num(sym(row[0])), q = num(sym(row[1]));
            v.add(facts.point_line(q), facts.maybe_moved(x, q)
                ? std::format("use of moved value: '{}' at line {}", facts.path_str(facts.moved_path_shown(x, q)),
                              facts.point_line(q))
                : std::format("used binding '{}' isn't initialized at line {}", facts.path_str(x),
                              facts.point_line(q)));
        }
    }
    {
        const dl::Relation& R = rel("assign_twice");
        for (size_t i = 0; i < R.size(); ++i) {
            auto row = R.row(i);
            v.add(facts.point_line(num(sym(row[1]))), std::format("cannot assign twice to immutable '{}' at line {}",
                                           facts.path_str(num(sym(row[0]))),
                                           facts.point_line(num(sym(row[1])))));
        }
    }
    {
        const dl::Relation& R = rel("mut_errors");
        for (size_t i = 0; i < R.size(); ++i) {
            auto row = R.row(i);
            // A field write into an uninitialised binding is E0381 alone.
            if (facts.partial_points_.count(num(sym(row[1])))) continue;
            // rustc's wording, and the corpus's: the reader wants "you cannot
            // borrow this as mutable, because it was not declared `mut`".
            v.add(facts.point_line(num(sym(row[1]))), std::format("line {}: cannot borrow '{}' as mutable, as it is "
                                           "not declared as mutable",
                                           facts.point_line(num(sym(row[1]))),
                                           body.locals[num(sym(row[0]))].name));
        }
    }
    {
        const dl::Relation& R = rel("deref_write_errors");
        for (size_t i = 0; i < R.size(); ++i) {
            auto row = R.row(i);
            v.add(facts.point_line(num(sym(row[1]))), std::format("'{}' is written or mutably borrowed behind a `&` reference (line {})",
                                           body.locals[num(sym(row[0]))].name,
                                           facts.point_line(num(sym(row[1])))));
        }
    }
    {
        const dl::Relation& R = rel("move_ref_errors");
        for (size_t i = 0; i < R.size(); ++i) {
            auto row = R.row(i);
            if (facts.raw_move_paths_.count(num(sym(row[0]))))
                // The path stops at the pointer itself; the place moved out of
                // is its deref, which rustc prints as `*x`.
                v.add(facts.point_line(num(sym(row[1]))), std::format("cannot move out of '*{}', which is behind a raw pointer (line {})",
                                               facts.path_str(num(sym(row[0]))),
                                               facts.point_line(num(sym(row[1])))));
            else
            v.add(facts.point_line(num(sym(row[1]))), std::format("cannot move out of '{}', which is behind a reference (line {})",
                                           facts.path_str(num(sym(row[0]))),
                                           facts.point_line(num(sym(row[1])))));
        }
    }
    for (auto& [line, msg] : facts.fnptr_errors_) v.add(line, msg);
    {
        const dl::Relation& R = rel("subset_errors");
        std::set<std::pair<std::string, std::string>> seen;
        // A `mut` parameter is named by the user's binding the hidden
        // `__mutparam_*` is copied into.
        auto pname = [&](bir::LocalId li) -> std::string {
            const std::string& n = body.locals[li].name;
            if (!n.starts_with("__mutparam_")) return n;
            for (const auto& blk : body.blocks)
                for (const auto& s : blk.stmts)
                    if (s.k == bir::Stmt::K::Assign && s.dest.proj.empty() && s.rv.k == bir::Rvalue::K::Use &&
                        !s.rv.ops.empty() && s.rv.ops[0].place.valid() && s.rv.ops[0].place.local == li &&
                        s.rv.ops[0].place.proj.empty())
                        return body.locals[s.dest.local].name;
            return n;
        };
        for (size_t i = 0; i < R.size(); ++i) {
            auto row = R.row(i);
            if (!seen.emplace(sym(row[0]), sym(row[1])).second) continue;
            const uint32_t line = facts.point_line(num(sym(row[2])));
            // E0521 IS A SUBSET ERROR WITH TWO NAMES. Inside a closure the two
            // regions belong to a PARAMETER (bound by the call) and a CAPTURE
            // (the parent frame's), and rustc's headline for that pair is
            // "borrowed data escapes outside of closure" — the twin of the
            // function case two hundred lines up. Without the names the reader
            // got region numbers, which name nothing they wrote.
            const BirFacts::Universal* ua = facts.placeholder_owner(num(sym(row[0])));
            const BirFacts::Universal* ub = facts.placeholder_owner(num(sym(row[1])));
            const bool la_ok = ua && ua->local != bir::kNoLocal && ua->local < body.locals.size();
            const bool lb_ok = ub && ub->local != bir::kNoLocal && ub->local < body.locals.size();
            if (ua && ua->label.starts_with("T:") && ua->label.ends_with(":@") && ub) {
                const std::string x = ua->label.substr(2, ua->label.size() - 4);
                // The closure's return, capture or parameter region is the parent's: the
                // test goes to the parent (ClosureTyReqs).
                if (body.is_closure && tyreqs && lb_ok && body.locals[ub->local].kind != bir::LocalKind::User) {
                    const bir::LocalId l = ub->local;
                    const auto& L = body.locals[l];
                    const uint32_t k = facts.origin_pos(l, num(sym(row[1])));
                    const TyReq::Kind kd = L.kind == bir::LocalKind::Return ? TyReq::kRet
                                         : L.is_capture ? TyReq::kCap : TyReq::kParam;
                    if (k != ~0u && (kd != TyReq::kParam || l > body.n_captures)) {
                        tyreqs->reqs[body.name.substr(8)].insert(
                            {x, kd, kd == TyReq::kParam ? l - 1 - body.n_captures : l - 1, k});
                        continue;
                    }
                }
                v.add(line, std::format(
                    "the parameter type '{}' may not live long enough: the call requires `{}: {}` (line {})", x, x,
                    ub->label.size() > 1 && ub->label[1] != '%' ? ub->label : std::string("'_"), line));
                continue;
            }
            // A capture's INFERRED region (the parent's `dyn Tr + '_`) into 'static: the parent knows the
            // region, the body does not — rustc propagates `'1: 'static` as a closure requirement.
            if (body.is_closure && tyreqs && la_ok && ub && ub->label == "'static" &&
                body.locals[ua->local].is_capture && (ua->label.empty() || ua->label.starts_with("'%"))) {
                const uint32_t k = facts.origin_pos(ua->local, num(sym(row[0])));
                if (k != ~0u) {
                    tyreqs->reqs[body.name.substr(8)].insert(
                        {std::string(TyReq::kStaticTv), TyReq::kCap, uint32_t(ua->local - 1), k});
                    continue;
                }
            }
            if (la_ok && lb_ok && body.is_closure &&
                !body.locals[ua->local].is_capture && body.locals[ub->local].is_capture) {
                v.add(line, std::format(
                    "borrowed data escapes outside of closure: '{}' escapes the closure body "
                    "here, and '{}' is declared outside of it (line {})",
                    pname(ua->local), pname(ub->local), line));
                continue;
            }
            // A closure returning its PARAMETER's data where no bound tied the
            // two: rustc's "lifetime may not live long enough" with
            // "returning this value requires that '1 must outlive '2".
            if (la_ok && lb_ok && body.is_closure && !body.locals[ua->local].is_capture &&
                body.locals[ua->local].kind == bir::LocalKind::Param &&
                body.locals[ub->local].kind == bir::LocalKind::Return && ub->label != "'static") {
                v.add(line, std::format(
                    "lifetime may not live long enough: returning this value requires that the "
                    "region of '{}' outlives the closure's return (line {})",
                    pname(ua->local), line));
                continue;
            }
            // RUSTC HAS TWO SENTENCES FOR A SUBSET BETWEEN UNIVERSAL REGIONS,
            // and which one it uses is decided by whether the SOURCE region was
            // written. Elided (`y: &i64` feeding a `-> &'a i64`): E0621,
            // "explicit lifetime required in the type of `y`", because the
            // repair is to write `'a` on `y`. Both written (`'b` feeding `'a`):
            // "lifetime may not live long enough", because the repair is a
            // BOUND, not an annotation. The region numbers this used to print
            // named nothing the programmer wrote.
            // A region sema MINTED for an elision (`'%1`) is not a name the
            // programmer wrote, so it may not appear in a suggested bound —
            // `consider adding the bound `'%1: 'a`` is unactionable. It counts
            // as elided, which is the branch that suggests an ANNOTATION.
            // An impl header's anonymous `'_` is minted `'__anonN`; the reader wrote `'_`.
            auto shown_lt = [](const std::string& l) { return lt_is_impl_anon(l) ? std::string("'_") : l; };
            auto written = [](const std::string& l) {
                return l.size() > 1 && l[0] == '\'' && l[1] != '%';
            };
            const bool named_a = ua && written(ua->label);
            const bool named_b = ub && written(ub->label);
            if (named_a && named_b && ua->label != ub->label) {
                v.add(line, std::format(
                    "lifetime may not live long enough: consider adding the bound `{}: {}` (line {})",
                    shown_lt(ua->label), shown_lt(ub->label), line));
                continue;
            }
            // Into `'static`, from a region the reader did not name: rustc says
            // "lifetime may not live long enough" and points at "'1 must
            // outlive 'static" — there is no annotation that would help.
            if (la_ok && !named_a && ub && ub->label == "'static") {
                v.add(line, std::format(
                    "lifetime may not live long enough: the region of '{}' must outlive 'static (line {})",
                    pname(ua->local), line));
                continue;
            }
            // rustc suggests an annotation only for an ordinary parameter; for
            // the RECEIVER (`&self` feeding a `'a` of the trait or impl) it says
            // "lifetime may not live long enough".
            if (la_ok && !named_a && named_b &&
                body.locals[ua->local].kind == bir::LocalKind::Param &&
                body.locals[ua->local].name == "self") {
                v.add(line, std::format(
                    "lifetime may not live long enough: the region of 'self' must outlive {} (line {})",
                    shown_lt(ub->label), line));
                continue;
            }
            if (la_ok && !named_a && named_b &&
                body.locals[ua->local].kind == bir::LocalKind::Param) {
                v.add(line, std::format(
                    "explicit lifetime required in the type of '{}': lifetime {} required (line {})",
                    pname(ua->local), shown_lt(ub->label), line));
                continue;
            }
            // A parameter's elided region returned through an elided RESULT
            // whose source is another input (`fn thru(&self, s: &str) -> &str
            // { s }`): rustc "lifetime may not live long enough … returning
            // this value requires that '2 must outlive '1".
            if (la_ok && lb_ok && !named_a && !named_b &&
                body.locals[ua->local].kind == bir::LocalKind::Param &&
                body.locals[ub->local].kind == bir::LocalKind::Return) {
                v.add(line, std::format(
                    "lifetime may not live long enough: returning data from '{}' requires its region "
                    "to outlive the elided result's (line {})",
                    pname(ua->local), line));
                continue;
            }
            // Two PARAMETERS' elided regions: rustc's "lifetime may not live
            // long enough … requires that '2 must outlive '1" — each elided
            // region is its own late-bound lifetime (#465).
            if (la_ok && lb_ok && !named_a && !named_b &&
                body.locals[ua->local].kind == bir::LocalKind::Param &&
                body.locals[ub->local].kind == bir::LocalKind::Param) {
                v.add(line, std::format(
                    "lifetime may not live long enough: the elided lifetime of parameter '{}' must "
                    "outlive the elided lifetime of parameter '{}' (line {})",
                    pname(ua->local), pname(ub->local), line));
                continue;
            }
            // A NAMED region into a parameter's ELIDED one: `o.p = s` with
            // `o: &mut H` and `s: &'a i64` — the elided region is its own.
            if (named_a && la_ok && lb_ok && !named_b &&
                body.locals[ub->local].kind == bir::LocalKind::Param) {
                v.add(line, std::format(
                    "lifetime may not live long enough: data with lifetime {} flows into the elided lifetime "
                    "of parameter '{}' (line {})", shown_lt(ua->label), pname(ub->local), line));
                continue;
            }
            v.add(line, std::format("lifetime mismatch: data with region {} flows into region {}, "
                                           "which the signature does not allow (line {})",
                                           sym(row[0]), sym(row[1]), line));
        }
    }
    {
        const dl::Relation& R = rel("partial_reinit_errors");
        for (size_t i = 0; i < R.size(); ++i) {
            auto row = R.row(i);
            const uint32_t x = num(sym(row[0])), q = num(sym(row[1]));
            if (auto bm = facts.box_reinit_moved_.find({x, q}); bm != facts.box_reinit_moved_.end())
                v.add(facts.point_line(q), std::format("use of moved value: '{}' at line {}",
                                               facts.path_str(bm->second), facts.point_line(q)));
            else if (facts.partial_moved_.count({x, q}))
                v.add(facts.point_line(q), std::format("assign to part of moved value '{}' at line {}",
                                               facts.path_str(x), facts.point_line(q)));
            else {
                uint32_t r = x;
                while (facts.path_parent(r) != ~0u) r = facts.path_parent(r);
                v.add(facts.point_line(q), std::format("partially assigned binding '{}' isn't fully initialized "
                                               "at line {}", facts.path_str(r), facts.point_line(q)));
            }
        }
    }
    {
        const dl::Relation& R = rel("move_drop_errors");
        for (size_t i = 0; i < R.size(); ++i) {
            auto row = R.row(i);
            const uint32_t ln = facts.point_place_line(num(sym(row[1])));
            v.add(ln, std::format("cannot move out of '{}': its owner implements Drop (E0509, line {})",
                                  facts.path_str(num(sym(row[0]))), ln));
        }
    }
    std::sort(v.errors.begin(), v.errors.end());
    v.errors.erase(std::unique(v.errors.begin(), v.errors.end()), v.errors.end());
    if (want_dump) {
        for (auto& e : v.errors) std::fprintf(stderr, "  bir-error: %s\n", e.msg.c_str());
        const dl::Relation& R = rel("errors");
        for (size_t i = 0; i < R.size(); ++i)
            if (auto d = db.explain(*rules.relation("errors"), R.row(i), 64))
                std::fputs(db.render(*d).c_str(), stderr);
    }
}

static BirVerdict bir_check(lir_view::FunctionView fn, const lir::LProgram& prog,
                            const TypeSets& ts, const FnIndex& idx,
                            const FlowSummaryMap* flows) {
    bc_thread_symbols().truncate(bc_symbols().size());
    BirVerdict v;
    BirBuilder builder(prog, ts, idx, flows);
    bir::Body body = builder.build(fn);
    v.unsupported = body.unsupported;
    if (!body.unsupported.empty()) return v;
    // ADR 0029 S5b — every closure the body mentions, and every closure THOSE
    // mention. A worklist rather than recursion so a closure inside a closure
    // is reached without the builder re-entering itself.
    // ⚠ LOWERED BEFORE ANYTHING IS CHECKED, AND THE PARENT IS CHECKED LAST.
    // A closure body's escape question is the parent's to answer
    // (closure_requirements), so the parent's facts need the bodies' answers
    // before they are emitted — and an inner closure's answer is an outer
    // one's input, which is why the requirements are read deepest-first.
    std::vector<lir_view::ExprRef> queue(builder.closures().begin(), builder.closures().end());
    std::vector<bir::Body> cbodies;
    for (size_t qi = 0; qi < queue.size(); ++qi) {
        BirBuilder cb(prog, ts, idx, flows);
        cb.set_parent_tv_bounds(body.tv_bounds);
        cb.set_parent_tv_bound_lts(body.tv_bound_lts);
        cb.set_parent_fn_bound_sigs(body.fn_bound_sigs);
        cb.set_parent_instance_tvs(body.instance_tvs);
        cb.set_parent_tv_lt(body.tv_lt);
        cb.set_parent_copy_tvs(builder.copy_tvs());
        // The literal's body function, by the block they share: a miss is a
        // literal no lowering gave a function — a compiler defect.
        lir_view::EClosureBoxView qv{queue[qi]};
        auto cit = qv.body() ? idx.closure_by_body.find(qv.body().addr()) : idx.closure_by_body.end();
        if (cit == idx.closure_by_body.end()) {
            std::fprintf(stderr, "internal compiler error: borrow check: closure `%s` in `%s` has no body function\n",
                         std::string(qv.closure_id()).c_str(), std::string(fn.name()).c_str());
            std::abort();
        }
        bir::Body cbody = cb.build_closure(cit->second);
        const TypeRef lit_t = queue[qi].type(prog.type_pool.impl());
        cbody.fn_once = (lit_t && lit_t.kind() == LogosType::Kind::Closure &&
                         lit_t.closure_fn_family() == TypeRef::FnFamily::FnOnce) ||
                        qv.once_bound();
        // ⚠ «CONSERVATIVE» HAS A DIRECTION. A closure body this lowering cannot
        // express makes the ENCLOSING function's verdict incomplete too, so the
        // whole function falls back to the old checker rather than reporting a
        // partial answer as a complete one.
        if (!cbody.unsupported.empty()) {
            v.unsupported = cbody.unsupported;
            v.errors.clear();
            return v;
        }
        for (auto x : cb.closures()) queue.push_back(x);
        cbodies.push_back(std::move(cbody));
    }
    ClosureReqs reqs;
    for (size_t i = cbodies.size(); i-- > 0;) closure_requirements(cbodies[i], reqs);
    // A closure's type tests go to the body that builds or calls it, so the deepest is checked first.
    ClosureTyReqs tyreqs;
    for (const bir::Body* b : [&] { std::vector<const bir::Body*> all{&body};
                                    for (auto& c : cbodies) all.push_back(&c); return all; }())
        for (auto& blk : b->blocks)
            for (auto& s : blk.stmts)
                if (s.k == bir::Stmt::K::Assign && s.rv.k == bir::Rvalue::K::Aggregate && !s.rv.what.empty() &&
                    s.dest.proj.empty() && b->locals[s.dest.local].type)
                    if (uint32_t id = b->locals[s.dest.local].type.closure_literal_id()) tyreqs.lit[id] = s.rv.what;
    // …and a closure another one builds or calls is checked before it.
    std::map<std::string, size_t> by_name;
    for (size_t i = 0; i < cbodies.size(); ++i) by_name[cbodies[i].name.substr(8)] = i;
    std::vector<uint8_t> seen(cbodies.size(), 0);
    std::function<void(size_t)> check = [&](size_t i) {
        if (seen[i]) return;
        seen[i] = 1;
        auto dep = [&](const std::string& n) { if (auto it = by_name.find(n); it != by_name.end()) check(it->second); };
        for (auto& blk : cbodies[i].blocks) {
            for (auto& s : blk.stmts)
                if (s.k == bir::Stmt::K::Assign && s.rv.k == bir::Rvalue::K::Aggregate) dep(s.rv.what);
            dep(tyreqs.called(cbodies[i], blk.term));
        }
        bir_check_body(cbodies[i], prog, ts, v, &reqs, &tyreqs);
    };
    for (size_t i = 0; i < cbodies.size(); ++i) check(i);
    bir_check_body(body, prog, ts, v, &reqs, &tyreqs);
    std::sort(v.errors.begin(), v.errors.end());
    v.errors.erase(std::unique(v.errors.begin(), v.errors.end()), v.errors.end());
    return v;
}

