#!/usr/bin/env python3
"""tests/opaque_exhaustive — opaque types: RPIT, RPITIT, TAIT and ATPIT, checked against rustc (ADR 0058 G0).

One MODEL renders one text; the Rust program and its Logos twin differ only in the header and in the
spelling of `vec::IntoIter`. The twin keeps `#[define_opaque]`. rustc 1.98.1 `--edition 2021` with
RUSTC_BOOTSTRAP=1 and `#![feature(type_alias_impl_trait)]` / `#![feature(impl_trait_in_assoc_type)]`
is the oracle (stdout and exit code, or its refusal). The harness is tests/dyn_exhaustive/dyngen.py's.
See README.md for the axes, the tiers, the verdicts and the classes.
"""
import argparse, itertools, json, os, re, shutil, subprocess, sys, tempfile  # noqa: E401
from collections import Counter
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.path.dirname(HERE), "dyn_exhaustive"))
os.environ["RUSTC_BOOTSTRAP"] = "1"  # both features are unstable on 1.98.1; read by the rustc runs
import dyngen as H  # noqa: E402  (LOGOSC / LOGOS_LIB_DIR / RUSTC are read there)


@H.cached_rust
def run_rust(d, src):
    """dyngen's rustc run at edition 2021 (the ADR's oracle); nothing else differs."""
    path = os.path.join(d, "p.rs")
    open(path, "w").write(src)
    rc, out, err = H.sh([H.RUSTC, "--edition", "2021", "-A", "warnings", "-C", "opt-level=0",
                         "-C", "debuginfo=0", path, "-o", os.path.join(d, "p.rsbin")], cwd=d)
    if rc != 0:
        return {"compiled": False, "err": err[-3000:]}
    rc, out, err = H.sh([os.path.join(d, "p.rsbin")], timeout=20)
    return {"compiled": True, "rc": rc, "out": out}


H.run_rust = run_rust

# ── AXES ────────────────────────────────────────────────────────────────────
AXES = {
    "form": ["rpit", "rpitit", "tait", "taitg", "atpit"],
    "bound": ["copy", "debug", "iter", "fn", "tr", "trsend"],
    "hidden": ["r", "i32", "clo", "viter", "opq"],
    "use": ["bmeth", "field", "inh", "name", "gen", "copy", "send", "eqty", "annot", "fieldpos", "thru"],
    "defs": ["one", "two", "twodiff", "none", "letdef", "nondef"],
}
AXIS_ORDER = list(AXES)
ALIAS = ("tait", "taitg", "atpit")  # the forms with a defining scope (the `defs` axis)

BOUND = {"copy": "Copy", "debug": "Debug", "iter": "Iterator<Item = i64>", "fn": "Fn() -> i32",
         "tr": "Tr", "trsend": "Tr + Send"}
HIDDEN = {"r": "R { w: 1 }", "i32": "5i32", "clo": "|| 7", "viter": "vec![1i64, 2, 3].into_iter()",
          "opq": "inner()"}
HTYPE = {"r": "R", "i32": "i32"}  # the hidden types a program can name
# Which hidden types satisfy which bound (R: Copy + Debug + Tr; a non-capturing closure: Copy + Fn;
# vec::IntoIter<i64>: Debug + Iterator + Tr; the other opaque type: its own bound, the same one).
SAT = {"copy": {"r", "i32", "clo", "opq"}, "debug": {"r", "i32", "viter", "opq"}, "iter": {"viter", "opq"},
       "fn": {"clo", "opq"}, "tr": {"r", "i32", "viter", "opq"}, "trsend": {"r", "i32", "viter", "opq"}}
BASE = {"copy": "i32", "debug": "i32", "iter": "viter", "fn": "clo", "tr": "i32", "trsend": "i32"}  # inner()'s


def alt(c):
    """The second defining use's hidden type at `twodiff`: one that satisfies the bound and differs."""
    return "opq" if c["hidden"] != "opq" else BASE[c["bound"]]


def cid(c):
    return "_".join(c[a] for a in AXIS_ORDER)


def parse(name):
    return dict(zip(AXIS_ORDER, name.split("_")))


def redundant(c):
    """One value of an axis that does not apply."""
    f, u, d = c["form"], c["use"], c["defs"]
    if f not in ALIAS and d != "one":
        return "rpit / rpitit have no defining scope beyond their fn"
    if d == "nondef" and f != "taitg":
        return "E0792 needs a generic alias"
    if d in ("twodiff", "none", "nondef") and u not in ("bmeth", "thru"):
        return "rustc refuses the definition whatever the use: `bmeth`, and `thru` (a non-defining fn)"
    if f not in ALIAS and u in ("annot", "fieldpos"):
        return "no name to write (a bare `impl` in a `let` is the refuse tier's E0562)"
    return None


def infeasible(c):
    """One Rust rule per excluded combination; anything else rustc refuses stays a verdict."""
    b, h, u, d = c["bound"], c["hidden"], c["use"], c["defs"]
    if h not in SAT[b]:
        return "the hidden type does not satisfy the bound"
    if u in ("field", "inh") and h != "r":
        return "only R has a field and an inherent method"
    if u == "name" and h not in HTYPE:
        return "a closure or an opaque type cannot be named"
    if d == "two" and h == "clo":
        return "two closure expressions are two types: `two` would be `twodiff`"
    return None


def configs():
    out = []
    for vals in itertools.product(*(AXES[a] for a in AXIS_ORDER)):
        c = dict(zip(AXIS_ORDER, vals))
        if redundant(c) is None and infeasible(c) is None:
            out.append(c)
    return out


# ── RENDERING ───────────────────────────────────────────────────────────────
RUST_HEADER = ("#![feature(type_alias_impl_trait)]\n#![feature(impl_trait_in_assoc_type)]\n"
               "use std::fmt::{Debug, Formatter, Error};\n")
LOGOS_HEADER = ("package opx;\n#![feature(type_alias_impl_trait)]\n#![feature(impl_trait_in_assoc_type)]\n"
                "use logos.std.fmt; use logos.mem.collections.vec;\n")

ITEMS = """struct R { w: i32 }
impl Clone for R { fn clone(&self) -> R { R { w: self.w } } }
impl Copy for R {}
impl Debug for R { fn fmt(&self, f: &mut Formatter) -> Result<(), Error> { return write!(f, "R({})", self.w); } }
impl R { fn get(&self) -> i32 { self.w + 10 } }
trait Tr { fn tv(&self) -> i32; }
impl Tr for R { fn tv(&self) -> i32 { self.w + 20 } }
impl Tr for i32 { fn tv(&self) -> i32 { *self + 30 } }
fn show<T: Debug>(t: T) { println!("{:?}", t); }
fn need<T: Send>(_t: T) {}
"""
VITER_TR = "impl Tr for std::vec::IntoIter<i64> { fn tv(&self) -> i32 { self.len() as i32 + 40 } }\n"


def say(b, e):
    """A statement that uses the value `e` through its bound and prints what it learned."""
    return {"copy": f'let _d = ({e}).clone(); println!("cp");',
            "debug": f'println!("{{:?}}", {e});',
            "iter": f'let s: i64 = ({e}).sum(); println!("{{}}", s);',
            "fn": f'println!("{{}}", ({e})());',
            "tr": f'println!("{{}}", ({e}).tv());',
            "trsend": f'println!("{{}}", ({e}).tv());'}[b]


def defining(c):
    """(items, producer expression, its type as written or None): the opaque type and its defining uses."""
    f, b, h, d = c["form"], c["bound"], c["hidden"], c["defs"]
    B, hx, ax = BOUND[b], HIDDEN[h], HIDDEN[alt(c)]
    two = d in ("two", "twodiff")
    hx2 = ax if d == "twodiff" else hx
    if f == "rpit":
        return [f"fn mk() -> impl {B} {{ {hx} }}"], "mk()", None
    if f == "rpitit":
        return ["struct X;", f"trait Mk {{ fn it(&self) -> impl {B}; }}",
                f"impl Mk for X {{ fn it(&self) -> impl {B} {{ {hx} }} }}"], "X.it()", None
    if f == "atpit":
        body = {"none": "panic!()", "letdef": f"let x: Self::It = {hx}; x"}.get(d, hx)
        sig2 = " fn it2(&self) -> Self::It;" if two else ""
        def2 = f" fn it2(&self) -> Self::It {{ {hx2} }}" if two else ""
        return ["struct X;", f"trait Mk {{ type It: {B}; fn it(&self) -> Self::It;{sig2} }}",
                f"impl Mk for X {{ type It = impl {B}; fn it(&self) -> Self::It {{ {body} }}{def2} }}"], \
            "X.it()", "<X as Mk>::It"
    g = f == "taitg"
    alias = "It<T>" if g else "It"
    gp, arg = ("<T>", "_t: T") if g else ("", "")
    ret = "It<i32>" if d == "nondef" else alias
    attr = "" if d == "none" else "#[define_opaque(It)]\n"
    body = f"let x: {alias} = {hx}; x" if d == "letdef" else hx
    items = [f"type {alias} = impl {B};", f"{attr}fn mk{gp}({arg}) -> {ret} {{ {body} }}"]
    if two:
        items.append(f"#[define_opaque(It)]\nfn mk2{gp}({arg}) -> {alias} {{ {hx2} }}")
    return items, ("mk(0i32)" if g else "mk()"), ("It<i32>" if g else "It")


def render(c):
    b, h, u, d = c["bound"], c["hidden"], c["use"], c["defs"]
    items, p, tn = defining(c)
    if "opq" in (h, alt(c) if d == "twodiff" else h):
        items.insert(0, f"fn inner() -> impl {BOUND[b]} {{ {HIDDEN[BASE[b]]} }}")
    extra = VITER_TR if b in ("tr", "trsend") and "viter" in (h, alt(c)) else ""
    main = []
    if d in ("two", "twodiff"):
        main.append(f"let _z = {p.replace('mk(', 'mk2(').replace('.it(', '.it2(')};")
    if u == "bmeth":
        main += [f"let x = {p};", say(b, "x")]
    elif u == "field":
        main += [f"let x = {p};", 'println!("{}", x.w);']
    elif u == "inh":
        main += [f"let x = {p};", 'println!("{}", x.get());']
    elif u == "name":
        main += [f"let x: {HTYPE[h]} = {p};", 'println!("name");']
    elif u == "gen":
        main += [f"show({p});"]
    elif u == "copy":
        main += [f"let a = {p};", "let b = a;", "let c = a;", 'println!("copy");']
    elif u == "send":
        main += [f"need({p});", 'println!("send");']
    elif u == "eqty":
        main += [f"let mut a = {p};", f"a = {p};", say(b, "a")]
    elif u == "annot":
        main += [f"let x: {tn} = {p};", say(b, "x")]
    elif u == "fieldpos":
        items.append(f"struct H {{ it: {tn} }}")
        main += [f"let h = H {{ it: {p} }};", say(b, "h.it")]
    elif u == "thru":
        items.append(f"fn thru() -> {tn or 'impl ' + BOUND[b]} {{ {p} }}")
        main += ["let x = thru();", say(b, "x")]
    return ITEMS + extra + "".join(i + "\n" for i in items) + \
        "fn main() {\n" + "".join(f"    {s}\n" for s in main) + "}\n"


def to_logos(body):
    return LOGOS_HEADER + body.replace("std::vec::IntoIter<", "VecIntoIter<")


def program(c):
    body = render(c)
    return RUST_HEADER + body, to_logos(body)


# ── REFUSE TIER ─────────────────────────────────────────────────────────────
# One template per Rust rule of ADR 0058's gate section; rustc's code (or message) is written by
# hand here and checked against rustc on every run (GATE BROKEN otherwise). Each has a legal TWIN
# (`negok_*`): while the twin does not agree, the template's BOTH_REFUSE measures the twin's
# defect, not the rule (MASKED, a ledger row with the twin's class). `ok_*` are legal programs of
# rustc's battery the product does not render (ta06, ta16, ta19; ta20, a `pub` alias of another
# module, is R4's: Logos has no inline `mod`, a module is a package).
TA = "type It = impl {b};\n#[define_opaque(It)]\nfn mk() -> It {{ {h} }}\n"
ATP = ("struct X;\ntrait Mk { type It: Iterator<Item = i64>; fn it(&self) -> Self::It; }\n"
       "impl Mk for X { type It = impl Iterator<Item = i64>; fn it(&self) -> Self::It { vec![1i64, 2].into_iter() } }\n")
NEG = {  # name: (row, rustc's code or "msg:<text>", items, main, twin items, twin main)
    "field": ("R1", "E0609", TA.format(b="Copy", h="R { w: 1 }"), 'println!("{}", mk().w);',
              TA.format(b="Tr", h="R { w: 1 }"), 'println!("{}", mk().tv());'),
    "inhatpit": ("R3", "E0599", ATP, 'println!("{}", X.it().len());', ATP, 'println!("{}", X.it().count());'),
    "name": ("R1", "E0308", TA.format(b="Copy", h="R { w: 1 }"), 'let r: R = mk(); println!("n");',
             TA.format(b="Copy", h="R { w: 1 }"), 'let r: It = mk(); println!("n");'),
    "copy": ("R1", "E0382", TA.format(b="Debug", h="5i32"), 'let a = mk(); let b = a; println!("{:?} {:?}", a, b);',
             TA.format(b="Debug + Copy", h="5i32"), 'let a = mk(); let b = a; println!("{:?} {:?}", a, b);'),
    "gen": ("R1", "E0277", TA.format(b="Copy", h="5i32"), "show(mk());",
            TA.format(b="Copy + Debug", h="5i32"), "show(mk());"),
    "differ": ("R1", "msg:concrete type differs from previous defining opaque type use",
               TA.format(b="Debug", h="R { w: 1 }") + "#[define_opaque(It)]\nfn b() -> It { 5i32 }\n",
               'println!("{:?} {:?}", mk(), b());',
               TA.format(b="Debug", h="R { w: 1 }") + "#[define_opaque(It)]\nfn b() -> It { R { w: 2 } }\n",
               'println!("{:?} {:?}", mk(), b());'),
    "unconstrained": ("R1", "msg:unconstrained opaque type", "type It = impl Copy;\nfn mk() -> It { R { w: 1 } }\n",
                      "let _ = mk();", TA.format(b="Copy", h="R { w: 1 }"), 'let _ = mk(); println!("u");'),
    "nondef": ("R1", "E0792", "type It<T> = impl Debug;\n#[define_opaque(It)]\nfn mk() -> It<i32> { 5i32 }\n",
               'println!("{:?}", mk());', "type It<T> = impl Debug;\n#[define_opaque(It)]\nfn mk<T>(_t: T) -> It<T> { 5i32 }\n",
               'println!("{:?}", mk(0i32));'),
    "cycle": ("R1", "E0720", "type It = impl Debug;\n#[define_opaque(It)]\nfn mk() -> It { (mk(),) }\n", "let _ = mk();",
              "type It = impl Debug;\n#[define_opaque(It)]\nfn mk() -> It { (5i32,) }\n", 'println!("{:?}", mk());'),
    "barelet": ("R2", "E0562", "", 'let x: impl Debug = 5i32; println!("{:?}", x);',
                TA.format(b="Debug", h="5i32"), 'let x: It = mk(); println!("{:?}", x);'),
}
OK = {  # rustc's legal shapes the product does not render: (row, items, main)
    "fielddef": ("R2", "type It = impl Iterator<Item = i64>;\nstruct H { it: It }\n#[define_opaque(It)]\n"
                 "fn mk() -> H { H { it: vec![1i64, 2, 3].into_iter() } }\n",
                 'let h = mk(); let s: i64 = h.it.sum(); println!("{}", s);'),
    "atpitbound": ("R3", "struct X;\ntrait Mk { type It: Iterator<Item = i64>; fn it(&self) -> Self::It; "
                   "fn sum2(&self) -> i64 { self.it().sum() } }\nimpl Mk for X { type It = impl Iterator<Item = i64>; "
                   "fn it(&self) -> Self::It { vec![1i64, 2].into_iter() } }\nfn g<T: Mk>(t: &T) -> i64 { t.it().count() as i64 }\n",
                   'println!("{} {}", X.sum2(), g(&X));'),
    "letonly": ("R1", TA.format(b="Debug", h="5i32") + "#[define_opaque(It)]\nfn peek() { let x: It = 3i32; println!(\"{:?}\", x); }\n",
                'peek(); println!("{:?}", mk());'),
}


def neg_programs():
    out = {}
    for n, (_, _, it, body, tit, tbody) in NEG.items():
        for name, i, b in ((f"neg_{n}", it, body), (f"negok_{n}", tit, tbody)):
            text = ITEMS + i + "fn main() { " + b + " }\n"
            out[name] = (RUST_HEADER + text, to_logos(text))
    for n, (_, i, b) in OK.items():
        text = ITEMS + i + "fn main() { " + b + " }\n"
        out[f"ok_{n}"] = (RUST_HEADER + text, to_logos(text))
    return out


def codes(err):
    return sorted(set(re.findall(r"^error\[(E\d{4})\]", err, re.M)))


def neg_codes_bad(results):
    """rustc against the hand-written NEG codes: refused with that code, twins and ok_ run."""
    bad = []
    for r in results:
        n, rs = r["name"], r["rust"]
        if not n.startswith("neg_"):
            if not (rs["compiled"] and rs.get("rc") == 0):
                bad.append(f"{n}: must compile and exit 0 in rustc: {rs.get('err', '')[-200:]}")
            continue
        want = NEG[n[len("neg_"):]][1]
        err = rs.get("err", "")
        ok = (not rs["compiled"]) and (want[4:] in err if want.startswith("msg:") else want in codes(err))
        if not ok:
            bad.append(f"{n}: expected {want}, rustc {'compiles' if rs['compiled'] else codes(err) or err[:160]}")
    return bad


# A refusal that is vec::IntoIter's, not the opaque type's: Logos's VecIntoIter<T> is neither
# Debug nor Send (rustc: both, at T: Debug / T: Send); the squeue row vec_into_iter_not_debug_not_send.
STD_PAT = re.compile(r"VecIntoIter<i64>' does not implement trait 'Debug'|`VecIntoIter<i64>` doesn't implement `Debug`|"
                     r"does not satisfy auto trait 'Send' \(field 'data' of type '\*const i64'")


# ── VERDICTS: MASKED ────────────────────────────────────────────────────────
# A refusal Logos gives every program of the cell's shape, legal or not, measures nothing about the
# rule the cell asks: `#[define_opaque]` unknown before R1 (the 6 admits of ADR 0058's battery hide
# there), and an ATPIT impl refused at its own associated type before R3 (lt08: "the trait bound
# `impl Iterator: Iterator` is not satisfied, required by the bound on `Mk::It`"). A program rustc
# refuses that Logos refuses there (or at VecIntoIter's missing impls, STD_PAT), and a neg_ template
# whose twin does not agree, are MASKED.
ATTR_PAT = re.compile(r"cannot find attribute `define_opaque`|required by the bound on `Mk::It`")


def settle(results):
    by = {r["name"]: r for r in results}
    for r in results:
        n = r["name"]
        if r["verdict"] != "BOTH_REFUSE":
            continue
        if n.startswith("neg_"):
            tw = by.get("negok_" + n[4:])
            masked = tw is not None and tw["verdict"] != "AGREE"
        else:
            err = r["logos"].get("err", "")
            masked = bool(ATTR_PAT.search(err) or STD_PAT.search(err))
        if masked:
            r["verdict"] = "MASKED"


# ── CLASSES: the ADR 0058 row that closes a failure ─────────────────────────
def need_row(c):
    f, u = c["form"], c["use"]
    if f in ("rpit", "rpitit"):
        return "A41"  # ADR 0041's regression family: no row of 0058 closes it
    if f == "atpit":
        return "R3"
    if u in ("annot", "fieldpos"):
        return "R2"
    return "R1"


def cluster_of(r):
    n, v = r["name"], r["verdict"]
    if v in ("DIFFERS", "CRASH"):
        return "WRONG"
    err = r["logos"].get("err", "")
    if v in ("REFUSES", "MASKED") and STD_PAT.search(err) and not ATTR_PAT.search(err):
        return "STD"
    if n.startswith(("neg_", "negok_")):
        return NEG[n.split("_", 1)[1]][0]
    if n.startswith("ok_"):
        return OK[n[3:]][0]
    return need_row(parse(n))


# ── TIERS ───────────────────────────────────────────────────────────────────
def tier_tasks(tier):
    if tier == "refuse":
        return [(n, rs, lg, "invalid" if n.startswith("neg_") else "valid")
                for n, (rs, lg) in sorted(neg_programs().items())]
    every = configs()
    cs = H.pairwise(every, order=AXIS_ORDER)[0] if tier == "smoke" else every
    return [(cid(c), *program(c), "mixed") for c in cs]


CANARY = {"form": "rpit", "bound": "tr", "hidden": "r", "use": "bmeth", "defs": "one"}


# ── MAIN ────────────────────────────────────────────────────────────────────
def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--tier", choices=["smoke", "full", "refuse"], default="smoke")
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 8)
    ap.add_argument("--only", action="append", default=[], help="program id (repeatable)")
    for f in ("--keep", "--list", "--digest", "--count"):
        ap.add_argument(f, action="store_true")
    for f in ("--workdir", "--json", "--emit", "--digest-file", "--ledger", "--write-ledger"):
        ap.add_argument(f, default=None)
    a = ap.parse_args()
    if a.emit:
        rs, lg = neg_programs()[a.emit] if a.emit.startswith(("neg", "ok_")) else program(parse(a.emit))
        print("// ---- Rust\n" + rs + "\n// ---- Logos\n" + lg)
        return 0
    if a.count:
        every = configs()
        print(f"full {len(every)}; smoke {len(H.pairwise(every, order=AXIS_ORDER)[0])}; refuse {len(neg_programs())}")
        print("by form: " + ", ".join(f"{k} {v}" for k, v in Counter(c["form"] for c in every).items()))
        return 0
    tasks = tier_tasks(a.tier)
    if a.digest:
        return print(H.digest(tasks)) or 0
    if a.digest_file:
        want, got = open(a.digest_file).read().split()[0], H.digest(tasks)
        if want != got:
            print(f"FAIL: corpus digest {got} != committed {want} ({a.digest_file}).\n"
                  f"      Regenerate deliberately (opaquegen.py --tier {a.tier} --digest), re-measure,\n"
                  f"      and rewrite this tier's ledger rows.")
            return 1
        print(f"# corpus digest {got} matches")
    if a.only:
        tasks = [t for t in tasks if t[0] in set(a.only)]
    if a.list:
        print("\n".join(t[0] for t in tasks))
        return 0
    ver = subprocess.run([H.LOGOSC, "--version"], capture_output=True, text=True).stdout.strip()
    rver = subprocess.run([H.RUSTC, "--version"], capture_output=True, text=True).stdout.strip()
    workdir = a.workdir or tempfile.mkdtemp(prefix="opx_")
    os.makedirs(workdir, exist_ok=True)
    canary = H.check_one(("canary_" + cid(CANARY), *program(CANARY), "valid"), workdir, False)
    if canary["verdict"] != "AGREE":
        print(f"GATE BROKEN: the canary {cid(CANARY)} is {canary['verdict']}: "
              f"{H.signature(canary) or canary['logos'].get('err', '')[-300:]}")
        return 4
    print(f"# {ver}\n# {rver}\n# tier {a.tier}: {len(tasks)} programs, workdir {workdir}", flush=True)
    with ThreadPoolExecutor(a.jobs) as ex:
        results = list(ex.map(lambda t: H.check_one(t, workdir, a.keep), tasks))
    ver2 = subprocess.run([H.LOGOSC, "--version"], capture_output=True, text=True).stdout.strip()
    tb = [r["name"] for r in results if H.TOOLCHAIN_PAT.search(r["logos"].get("err", ""))]
    if ver2 != ver or tb:
        print(f"GATE BROKEN: logosc changed ({ver} -> {ver2}) or the toolchain failed ({tb[:1]}); rerun")
        return 4
    if a.tier == "refuse":
        bad = neg_codes_bad(results)
        if bad:
            print("GATE BROKEN: rustc disagrees with the hand-written refuse codes (NEG):\n  " + "\n  ".join(bad))
            return 4
        print(f"# refuse tier: rustc as written for all {len(NEG)} templates, their twins and {len(OK)} ok_ programs")
    settle(results)
    rref = Counter("compiles" if r["rust"]["compiled"] else "refuses" for r in results)
    print("# rustc: " + ", ".join(f"{k} {v}" for k, v in sorted(rref.items())))
    bad = [r for r in results if r["verdict"] not in H.GOOD]
    counts = dict(Counter(r["verdict"] for r in results))
    print("# verdicts: " + ", ".join(f"{k} {v}" for k, v in sorted(counts.items())))
    print("# open failures by class: " + ", ".join(f"{k} {v}" for k, v in sorted(Counter(map(cluster_of, bad)).items())))
    clusters = {}
    for r in bad:
        clusters.setdefault((r["verdict"], H.signature(r)), []).append(r["name"])
    for (v, s), names in sorted(clusters.items(), key=lambda kv: -len(kv[1]))[:40]:
        print(f"{len(names):5d}  {v:10s} {s}\n       e.g. {sorted(names, key=len)[0]}")
    if a.json:
        json.dump({"logosc": ver, "rustc": rver, "counts": counts, "results": results}, open(a.json, "w"), indent=1)
    if a.write_ledger:
        with open(a.write_ledger, "a") as f:
            for r in sorted(results, key=lambda r: (cluster_of(r), r["name"])):
                if r["verdict"] not in H.GOOD:
                    f.write(f"{r['name']} {r['verdict']} {cluster_of(r)}\n")
    if a.ledger:
        rows_l = H.read_ledger(a.ledger)
        all_names = {t[0] for t in tier_tasks("full")} | {t[0] for t in tier_tasks("refuse")}
        drift = H.ledger_check(results, rows_l, {t[0] for t in tasks}, all_names, cluster=cluster_of)
        for d in drift:
            print(d)
        if drift:
            print(f"FAIL: {len(drift)} line(s) of drift from {a.ledger}")
            return 1
        print(f"OK: every failure of tier {a.tier} is a ledger row and every row of it still fails as recorded")
        return 0
    return 1 if any(k not in H.GOOD for k in counts) else 0


if __name__ == "__main__":
    sys.exit(main())
