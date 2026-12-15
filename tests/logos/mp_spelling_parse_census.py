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
"""
import os, re, sys

DIRS = ["stdlib/lcm", "stdlib/mem/wql", "stdlib/mem/core/compiler/metaprog"]
PARSERS = ["parse_type", "parse_expr", "parse_block", "parse_wstatic", "parse_raw", "parse_params",
           "parse_type_params"]
# Measured on deem a6d599384 (ADR 0059 R0/G): total 578. Only ever lowered: R4 (Canon),
# R5 (Deem), R6 (derives) lower the pins of the files they migrate in the same commit.
PINS = {
    "stdlib/lcm/canon/alg_kernel.logos": 5,
    "stdlib/lcm/canon/container_item.logos": 133,
    "stdlib/lcm/canon/wql/deem_bind.logos": 2,
    "stdlib/mem/wql/catalog_macro.logos": 1,
    "stdlib/mem/wql/circuit.logos": 247,
    "stdlib/mem/wql/rexpr_walk.logos": 180,
    "stdlib/mem/wql/trama_render.logos": 7,
    "stdlib/mem/wql/wql.logos": 3,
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

def wrappers(srcs):
    """Fns of the population that forward one of their parameters into a parser: calling one
    with a built spelling is the same re-parse, so its call sites count too (one level)."""
    w = set()
    for src in srcs:
        fns = [(m.start(), m.group(1), [re.sub(r"^mut\s+", "", x.split(":")[0].strip())
                                       for x in m.group(2).split(",") if ":" in x]) for m in FN.finditer(src)]
        for pos, callee, a in sites(src, PARSERS):
            owner = None
            for fp, name, params in fns:
                if fp < pos: owner = (name, params)
                else: break
            if owner and owner[0] not in PARSERS and any(re.search(r"\b" + re.escape(p) + r"\b", a) for p in owner[1] if p):
                w.add(owner[0])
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
    w = wrappers([strip_comments(planted)])
    return w == {"wrap"} and count(planted, PARSERS + sorted(w)) == 4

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
    names = PARSERS + sorted(wrappers(files.values()))
    got = {}
    for k, src in files.items():
        c = len(sites(src, names))
        if c: got[k] = c
    if "--print" in sys.argv: print("wrappers:", " ".join(names[len(PARSERS):]))
    if "--print" in sys.argv:
        for k in sorted(got): print(f'    "{k}": {got[k]},')
        print("total", sum(got.values())); return 0
    red = False
    for k in sorted(set(got) | set(PINS)):
        g, p = got.get(k, 0), PINS.get(k, 0)
        if g > p: print(f"RED {k}: {g} > pin {p}"); red = True
        elif g < p: print(f"lower {k}: {g} < pin {p} (lower the pin)")
    print(f"mp_spelling_parse_census: total {sum(got.values())}, pinned {sum(PINS.values())}")
    return 1 if red else 0

if __name__ == "__main__":
    sys.exit(main())
