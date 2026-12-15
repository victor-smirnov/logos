#!/usr/bin/env python3
"""mp_spelling_parse_census.py REPO_ROOT [--print] — ADR 0059 row G: metaprog stdlib re-parsing type text may only fall.

ADR 0059 gives a metaprogram the program's types as handles (`TypeH`, D1) and splices them
into quotes as tokens (`#ty`, D5), so generated code never needs to re-parse a type or an
expression from a spelling assembled at run time. Until rows R4 (Canon), R5 (Deem) and R6
(derives) land, every such re-parse is a call `parse_type(x)` / `parse_expr(x)` (the
metaprog `ExprBlob` parsers) whose argument is not one string literal: a spelling built from
a host answer, a spec line or a natspec. This census counts those calls per file over the
metaprog stdlib (stdlib/lcm, stdlib/mem/wql, stdlib/mem/core/compiler/metaprog), comments
stripped. A file above its pin is RED (answer the type through a handle instead); a file
below its pin is reported, and the row that lowered it lowers the pin in the same commit.
A file not in PINS has pin 0.

Not counted: a call whose argument is one string literal (a fixed fragment, which quotes
retire under the separate 100%-quotes rule); the two-argument `parse_expr(src, doc)` of the
WQL text front end (it parses a query, not a type); definitions; method calls `x.parse_…(`.
A planted canary proves the pattern fires and that each exclusion holds.

Two classes, each pinned and monotone (split):
  TYPE  `parse_type` of a spelling (ADR 0059's class, target 0: answer it with a TypeH, `#ty`);
  EXPR  `parse_expr` / `parse_block` / `parse_wstatic` / `parse_raw` of emitted expression or
        statement text (the quotes-cover-100%-of-codegen rule, a separate class).
A wrapper counts in the class of the parser its parameter reaches (TYPE if it reaches parse_type).
Not counted: `parse_params` / `parse_type_params` re-parse the user's own written parameter and
generic lists verbatim (user source text, no host answer re-spelled), and USER_SITES below: a
parser call that takes the user's own text whole (named by file, callee and argument, so a new
call of the same parser on built text still counts).
"""
import os, re, sys

DIRS = ["stdlib/lcm", "stdlib/mem/wql", "stdlib/mem/core/compiler/metaprog"]
TYPE_PARSERS = ["parse_type"]
EXPR_PARSERS = ["parse_expr", "parse_block", "parse_wstatic", "parse_raw"]
PARSERS = TYPE_PARSERS + EXPR_PARSERS
# The deem query body, re-parsed verbatim as the program the user wrote (bucket U).
USER_SITES = {("stdlib/lcm/canon/wql/deem_bind.logos", "parse_raw", "query"),
              ("stdlib/lcm/canon/alg_kernel.logos", "parse_expr", "decide_src")}   # the metacall's decision text (X1c)
# Measured on deem a6d599384 (ADR 0059 R0/G): total 578; 448 after deem R4 (circuit 247 → 117, 277ebde00). Only ever lowered: R4 (Canon),
# R5 (Deem), R6 (derives) lower the pins of the files they migrate in the same commit.
# Split (deem, ADR 0059 R4 T1): the 448 of one counter were 76 type + 345 expr + 11
# user-source (parse_params / parse_type_params, now not counted) + 16 wrapper calls that reached
# only those; T1 then lowered type 76 -> 66 and expr 345 -> 344; T2 type 66 -> 58 (emit_ctr_statistics
# now reaches only parse_expr, so its 4 calls moved to expr, offsetting zk_to/zk_from's 4).
# T3 (quote_type!): type 58 -> 33; expr 344 -> 345 (emit_branch_node's 2 calls moved from type to
# expr, its kty still reaches parse_expr; deem_bind's query body left the count as USER_SITES).
# T4 (emit_cfg_doc splices the column TypeH as `<type:#h>`, the codec via quote_type!): type 33 -> 25.
# T5 (the rowkey surface/source/keyset take the key/value TypeH; codec_key_blob spells `str` as `String` by handle): type 25 -> 11.
# T6 (the BTFL bytes family, the key walk and the Writ surface take handles; the codec by cfg_col_handle; codec_key_type gone): type 11 -> 2, container_item 0.
# X1a (Canon's literal fragments by value antiquote — lit_bool / lit_u32, the family id as a u64 —, fixed ones by quote_expr!, emit_ctr_statistics takes fragments): expr 345 -> 302.
# X1c (alg_kernel's literals by value antiquote, its entry calls by Ident, the with_entry decision a fragment): expr 302 -> 296, alg_kernel 0.
# gap (b) (`x.#i` with an unsigned integer is a tuple index; the rowkey statistic accessor `self.key_at(i).#ix`): expr 296 -> 295.
# X1b (the six CFG documents are quoted Writ literals: columns by `#( { … } ),*`, optional entries over 0/1 cursors): expr 295 -> 289, container_item 0.
# X2a (circuit: lattice keys/order, dref, integral fields, explain's self paths and methods, row tags, limit by quotes): expr 289 -> 249, circuit 117 -> 77.
# gap (c) + X2b (`#(…)||*`; circuit's closure-moves test, the accumulator's zero and non-zero test, its out rows by quotes): expr 249 -> 242, circuit 77 -> 70.
# X2c (circuit's `new` literal and DeltaIn by `#name { #( #f: #v ),* }`): expr 242 -> 240, circuit 70 -> 68.
# X2d (explain's derivation records, why_lit returns a quoted struct literal): expr 240 -> 238, circuit 68 -> 66.
# X3a (rexpr_walk: why literals, rj_at census, batch row / length / column hoist by quotes): expr 238 -> 222, rexpr_walk 167 -> 151.
# X3b (rexpr_walk: an outer var's fields, its re-bind index, the limit, a slice scan's stream, the sort's row indexes by quotes): expr 222 -> 202, rexpr_walk 151 -> 131.
# X3c (rexpr_walk: aggregate cells, seeds by value antiquote, fixed literals by quotes): expr 202 -> 184, rexpr_walk 131 -> 113.
# X3d (plan sources by src_e: a traversal's field path folded from the planned core's literal, else an Ident): expr 184 -> 143, rexpr_walk 113 -> 76, circuit 66 -> 62.
# trama text runs (a run's value as a string value antiquote): expr 143 -> 142, trama_render 4 -> 3.
# schema_catalog! (the document quoted: entries and fields repeat over quoted fragments, target/src optional): expr 142 -> 141, catalog_macro 1 -> 0.
# candidate discriminant (disc_e: order index / deferred pick / forced order by quotes): expr 141 -> 140, rexpr_walk 76 -> 75.
# X5 the rel prelude by fragments (plan_walker builds it by quotes; the batch row rule lives once, in params): expr 140 -> 139, rexpr_walk 75 -> 74, circuit 62 -> 61; plan_walker 0 -> 1 is the narrowed producer call, whose argument list is the access plan's text (AccessPlan.arg), parsed where the prelude used to be.
# X6 the circuit's binding table typed (CBind) and the oracle tick quoted: expr unchanged (four parses out, four upstream texts named). X7 the inserted value as a fragment: the EL text parsed once where it is made, incr_rowid's tuple by quotes: expr 139 -> 128, circuit 61 -> 50.
# X8 the binding paths as field lists and the own/view rule by quotes (own_view_e, own_ex over fragments): expr 128 -> 125, circuit 50 -> 47.
# X9 the filter and anti-join conditions as fragments (pred_push parses each conjunct once, and_all folds them with &&): expr 125 -> 99, circuit 47 -> 21.
# X10 a fragment is Copy: 149 duplicate fragment bindings merged (circuit, rexpr_walk, plan_walker, Canon container_item; generated code byte-identical over 695 fixtures): expr 99 -> 98, circuit 21 -> 20.
# X4 the EL translator builds fragments (codegen emit_sexpr and its callers in circuit, rexpr_walk, trama_render; dl_export's oracle writers): expr 98 -> 17, circuit 20 -> 0, rexpr_walk 74 -> 12, trama_render 3 -> 0; codegen 0 -> 4, a literal kept by its spelling (a float, gap (g); an integer above i64::MAX; an integer type of another width).
# X13c the query return type is a RetTy (shape + elem text); the wrapper is quote_type!, the elem one parse (its regions are text: TypeH has none): type 3 -> 1.
# X13b user and lattice types by handle (rexpr_walk col_ty, trama_render lty = cty): type 86 -> 3 (the emitter-composed return type, X13c).
# X13a the wrapper rule follows one local (`push_logos_col_ty(&mut lt, t); parse_type(lt)`): parse_col_ty and parse_lty were invisible; type 2 -> 86 (rexpr_walk 82, trama_render 4) — a MEASUREMENT, nothing changed in stdlib.
# X12 plan records carry code (SzFacts, NarrowArgs, Prepared.pre/tbl, agg_call): expr 9 -> 4, rexpr_walk 5 -> 0.
# X11 rexpr_walk texts outside plan records (facade, state rebind, full-join order var, reporter cell, lattice row; dx_ctor = mat_call_e): expr 17 -> 9, rexpr_walk 12 -> 5, plan_walker 1 -> 0.
PINS_TYPE = {
    "stdlib/mem/wql/rexpr_walk.logos": 1,
}
PINS_EXPR = {
    "stdlib/mem/wql/codegen.logos": 4,
}

def strip_comments(src):
    out, i, n = [], 0, len(src)
    while i < n:
        c = src[i]
        if c == '"':
            j = i + 1
            while j < n and src[j] != '"':
                j += 2 if src[j] == '\\' else 1
            out.append(src[i:j + 1]); i = j + 1
        elif src.startswith("//", i):
            j = src.find("\n", i); i = n if j < 0 else j
        elif src.startswith("/*", i):
            j = src.find("*/", i + 2); i = n if j < 0 else j + 2
        else:
            out.append(c); i += 1
    return "".join(out)

def arg_of(src, k):
    """The argument text from just after '(' at k to its matching ')', and whether it has a top-level comma."""
    depth, i, comma = 0, k, False
    while i < len(src):
        c = src[i]
        if c == '"':
            j = i + 1
            while j < len(src) and src[j] != '"':
                j += 2 if src[j] == '\\' else 1
            i = j + 1; continue
        if c in "([{": depth += 1
        elif c in ")]}":
            if depth == 0: return src[k:i], comma
            depth -= 1
        elif c == "," and depth == 0: comma = True
        i += 1
    return src[k:], comma

LIT = re.compile(r'^\s*"(?:[^"\\]|\\.)*"\s*$')

def call_re(names):
    return re.compile(r"(?<![\w.])(" + "|".join(map(re.escape, names)) + r")\s*\(")

def sites(src, names):
    """(position, callee, argument) of each counted call in comment-stripped src."""
    out = []
    for m in call_re(names).finditer(src):
        if re.search(r"\bfn\s*$", src[max(0, m.start() - 8):m.start()]):
            continue
        a, comma = arg_of(src, m.end())
        if m.group(1) == "parse_expr" and comma:    # the WQL text front end parse_expr(src, doc)
            continue
        if LIT.match(a):
            continue
        out.append((m.start(), m.group(1), a))
    return out

FN = re.compile(r"\bfn\s+(\w+)\s*(?:<[^>]*>)?\s*\(([^)]*)\)")

def wrappers(srcs, parsers=PARSERS):
    """Fns of the population that forward one of their parameters into a parser: calling one
    with a built spelling is the same re-parse, so its call sites count too (one level)."""
    w = set()
    for src in srcs:
        fns = [(m.start(), m.group(1), [re.sub(r"^mut\s+", "", x.split(":")[0].strip())
                                       for x in m.group(2).split(",") if ":" in x]) for m in FN.finditer(src)]
        for pos, callee, a in sites(src, parsers):
            owner = None
            for fp, name, params in fns:
                if fp < pos: owner = (name, params)
                else: break
            if owner and owner[0] not in PARSERS and any(re.search(r"\b" + re.escape(p) + r"\b", a) for p in owner[1] if p):
                w.add(owner[0])
            elif owner and owner[0] not in PARSERS:
                # One step of data flow: the parser reads a LOCAL the fn built from a
                # parameter (`push_x(&mut lt, t); parse_type(lt.as_str())`).
                body = src[[fp for fp, n, _ in fns if n == owner[0]][-1]:pos]
                for lv in set(re.findall(r"\b([A-Za-z_][A-Za-z0-9_]*)\b", a)):
                    if any(re.search(r"\b" + re.escape(p) + r"\b", st) and re.search(r"\b" + re.escape(lv) + r"\b", st)
                           for st in body.split(";") for p in owner[1] if p and p != lv):
                        w.add(owner[0]); break
    return w

def count(src, names=PARSERS):
    return len(sites(strip_comments(src), names))

def canary():
    planted = ('fn parse_type(s: &str) -> ExprBlob { }\n'
               'let a = parse_type(ty);\n'            # counts
               'let b = parse_expr(s.as_str());\n'    # counts
               'let c = parse_type("i64");\n'          # literal: no
               'let d = parse_expr(src, doc);\n'       # WQL front end: no
               'let e = p.parse_expr(x);\n'            # method: no
               '// parse_type(ty)\n')                  # comment: no
    planted += 'fn wrap(t: &str) -> ExprBlob { return parse_type(t); }\nlet f = wrap(ty);\nlet g = wrap("u8");\n'
    planted += 'fn wrapx(t: &str) -> ExprBlob { return parse_expr(t); }\nlet h = wrapx(e);\nlet i = parse_params(p);\n'
    planted += 'fn wrapl(t: &str) -> ExprBlob { let mut lt: String = String::new(); push_ty(&mut lt, t); return parse_type(lt.as_str()); }\nlet j = wrapl(ty);\n'
    sp = strip_comments(planted)
    wt = wrappers([sp], TYPE_PARSERS); we = wrappers([sp], EXPR_PARSERS) - wt
    return (wt == {"wrap", "wrapl"} and we == {"wrapx"} and count(planted, TYPE_PARSERS + sorted(wt)) == 5
            and count(planted, EXPR_PARSERS + sorted(we)) == 3)

def main():
    root = sys.argv[1]
    if not canary():
        print("mp_spelling_parse_census: CANARY failed (the pattern or an exclusion is broken)"); return 1
    files = {}
    for d in DIRS:
        for dp, _, fs in os.walk(os.path.join(root, d)):
            for f in sorted(fs):
                if f.endswith(".logos"):
                    p = os.path.join(dp, f)
                    files[os.path.relpath(p, root)] = strip_comments(open(p, encoding="utf-8").read())
    wt = wrappers(files.values(), TYPE_PARSERS)
    we = wrappers(files.values(), EXPR_PARSERS) - wt
    red = False
    for cls, names, pins in (("type", TYPE_PARSERS + sorted(wt), PINS_TYPE), ("expr", EXPR_PARSERS + sorted(we), PINS_EXPR)):
        got = {}
        for k, src in files.items():
            c = len([1 for _, cal, a in sites(src, names) if (k, cal, a.strip()) not in USER_SITES])
            if c: got[k] = c
        if "--print" in sys.argv:
            print(f"[{cls}] wrappers:", " ".join(names[len(TYPE_PARSERS if cls == 'type' else EXPR_PARSERS):]))
            for k in sorted(got): print(f'    "{k}": {got[k]},')
            print(f"[{cls}] total", sum(got.values())); continue
        for k in sorted(set(got) | set(pins)):
            g, p = got.get(k, 0), pins.get(k, 0)
            if g > p: print(f"RED [{cls}] {k}: {g} > pin {p}"); red = True
            elif g < p: print(f"lower [{cls}] {k}: {g} < pin {p} (lower the pin)")
        print(f"mp_spelling_parse_census [{cls}]: total {sum(got.values())}, pinned {sum(pins.values())}")
    return 1 if red else 0

if __name__ == "__main__":
    sys.exit(main())
