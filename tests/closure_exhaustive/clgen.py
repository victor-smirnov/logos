#!/usr/bin/env python3
"""tests/closure_exhaustive — closure and fn-item values, checked against rustc (ADR 0053 R1).

One MODEL renders one text; the Rust program and its Logos twin differ only in the header.
rustc 1.98.1 `--edition 2024` is the oracle (stdout and exit code, or its refusal). The harness
is tests/dyn_exhaustive/dyngen.py's. See README.md for the axes, tiers, verdicts and clusters.
"""
import argparse, itertools, json, os, subprocess, sys, tempfile  # noqa: E401
from collections import Counter
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.path.dirname(HERE), "dyn_exhaustive"))
import dyngen as H  # noqa: E402  (LOGOSC / LOGOS_LIB_DIR / RUSTC are read there)

# ── AXES ────────────────────────────────────────────────────────────────────
AXES = {
    # captures: 0, 1 (`a`), 3 (`a`, `b`, `e`, first mentioned as b, a, e);
    # `fi` a fn item, `fp` a fn pointer (no capture: mode and ty do not apply)
    "caps": ["1", "0", "3", "fi", "fp"],
    # ref: read by reference; mut: written through `&mut`; move: `move`, read;
    # movemut: `move`, written (state in the closure); consume: moved in the
    # body; mixed (3 captures): b by reference, a by `&mut`, e consumed;
    # narrow: `move` reading only the field `X.f` of `N { f, g }`
    "mode": ["move", "ref", "mut", "movemut", "consume", "mixed", "narrow"],
    # d: `D { n }` printing its drop (and its clone); struct: `P { u, v: D }`
    "ty": ["i64", "d", "string", "str", "struct"],
    "carrier": ["local", "field", "vec", "option", "array", "box", "dyn", "wrap",
                "ret", "retfield", "retwrap", "retopt", "rettup", "retvec"],
    "op": ["call2", "size", "copy", "copyb", "clone", "consume", "drop"],
}
AXIS_ORDER = list(AXES)
BASELINE = {"caps": "1", "mode": "move", "ty": "i64", "carrier": "local", "op": "call2"}

COPY_TY = {"i64", "str"}
NOCAP = {"0", "fi", "fp"}
ESCAPING = {"vec", "ret", "retfield", "retwrap", "retopt", "rettup", "retvec"}
KS = {"a": 3, "b": 5, "e": 8}         # base values: distinct, so a lucky layout reads wrong
W = {"a": 1, "b": 100, "e": 10000}   # weights: each capture owns its digits of the result


def cid(c):
    return "_".join(c[a] for a in AXIS_ORDER)


def family(c):
    m, t = c["mode"], c["ty"]
    if c["caps"] in NOCAP or m in ("ref", "move", "narrow"):
        return "Fn"
    if m in ("mut", "movemut"):
        return "FnMut"
    if m == "consume":
        return "Fn" if t in COPY_TY else "FnOnce"
    return "FnMut" if t in COPY_TY else "FnOnce"  # mixed


def borrows(c):
    """Some capture is a reference (edition 2021: a copy of a Copy value is a by-reference use)."""
    if c["caps"] in NOCAP:
        return False
    return c["mode"] in ("ref", "mut", "mixed") or (c["mode"] == "consume" and c["ty"] in COPY_TY)


def is_copy(c):
    if c["caps"] in NOCAP or c["mode"] == "ref":
        return True
    return c["mode"] not in ("mut", "mixed") and c["ty"] in COPY_TY


def is_clone(c):
    return c["caps"] in NOCAP or c["mode"] not in ("mut", "mixed")


def redundant(c):
    """Not a Rust rule: the axis does not apply, so only one value of it is generated."""
    if c["caps"] in NOCAP and (c["mode"] != "move" or c["ty"] != "i64"):
        return "no capture: mode and ty do not apply"
    if c["mode"] == "mixed" and c["caps"] != "3":
        return "mixed needs three captures"
    return None


def infeasible(c):
    """Why `c` is not a valid Rust program by construction, or None. One Rust rule each."""
    car, op = c["carrier"], c["op"]
    if car in ESCAPING and borrows(c):
        return "a by-reference capture cannot outlive its frame or loop iteration (E0373/E0597)"
    if op == "call2" and family(c) == "FnOnce":
        return "an FnOnce closure is called once (E0382)"
    if op in ("copy", "copyb") and (not is_copy(c) or car in ("box", "dyn")):
        return "a closure with a &mut or a non-Copy by-value capture, and a Box, are not Copy (E0382/E0277)"
    if op == "clone" and (not is_clone(c) or car == "dyn"):
        return "a &mut capture and Box<dyn Fn*> are not Clone (E0599)"
    return None


# ── RENDERING ───────────────────────────────────────────────────────────────
def val(t, n):
    # `as i64`: an unsuffixed literal in `N { f: 3 }` is i32 in Logos whatever
    # a later use asks (README "found on the way"), which would hide every cell
    return {"i64": f"({n}) as i64", "d": f"D {{ n: {n} }}", "string": f"mks({n})", "str": f"mkt({n})",
            "struct": f"P {{ u: {n}, v: D {{ n: {n} + 1 }} }}"}[t]


def read(t, x):
    return {"i64": x, "d": f"{x}.n", "string": f"({x}.len() as i64)", "str": f"({x}.len() as i64)",
            "struct": f"({x}.u + {x}.v.n)"}[t]


def write(t, x):
    return {"i64": f"{x} += 1;", "d": f"{x}.n += 1;", "string": f"{x}.push('z');",
            "str": f"{x} = &{x}[1..];", "struct": f"{x}.u += 1;"}[t]


def consume(t, x):
    return f"{{ let t0 = {x}; {read(t, 't0')} }}"


def capvars(c):
    return ["b", "a", "e"] if c["caps"] == "3" else ["a"]  # mention order


def decls(c, i):
    """Statements declaring the captured values; `i` is the loop / mk index expression."""
    if c["caps"] in NOCAP:
        return []
    mut = "mut " if c["mode"] in ("mut", "movemut", "mixed") else ""
    out = []
    for x in sorted(capvars(c)):
        n = str(KS[x]) if i == "0" else f"{KS[x]} + 10 * {i}"
        v = val(c["ty"], n)
        out.append(f"let {mut}{x} = " + (f"N {{ f: {v}, g: 99 }};" if c["mode"] == "narrow" else f"{v};"))
    return out


def closure(c):
    caps, m, t = c["caps"], c["mode"], c["ty"]
    if caps == "fi":
        return "fi1"
    if caps == "fp":
        return "(fi1 as fn(i64) -> i64)"
    if caps == "0":
        return "|x: i64| -> i64 { x + 7 }"
    xs = capvars(c)

    def total(f):
        return " + ".join(f"{W[x]} * {f(x)}" for x in xs)
    if m == "mixed":
        return (f"|x: i64| -> i64 {{ let r = 100 * {read(t, 'b')}; {write(t, 'a')} "
                f"x + r + {read(t, 'a')} + 10000 * {consume(t, 'e')} }}")
    mv = "move " if m in ("move", "movemut", "narrow") else ""
    pre = " ".join(write(t, x) for x in xs) + " " if m in ("mut", "movemut") else ""
    f = {"consume": lambda x: consume(t, x), "narrow": lambda x: read(t, x + ".f")}.get(m, lambda x: read(t, x))
    return f"{mv}|x: i64| -> i64 {{ {pre}x + {total(f)} }}"


def call(e, tag):
    return f'println!("{tag} {{}}", ({e})(10));'


class Carrier:
    """Where the closure value lives: build statements, places, a move-out, items."""

    def __init__(self, c):
        self.c = c
        car = c["carrier"]
        self.n = 3 if car in ("vec", "retvec") else 1
        fam = family(c)
        # a bound decides the kind of a closure literal passed to it (rustc's
        # expected-kind deduction): wrap's bound is the closure's own family
        self.items = [f"fn wrap<F: {fam}(i64) -> i64>(f: F) -> H<F> {{ H {{ f: f, tag: 77 }} }}"]
        bound = {"copy": " + Copy", "copyb": " + Copy", "clone": " + Clone"}.get(c["op"], "")
        imp = f"impl {fam}(i64) -> i64{bound}"
        cl, body = closure(c), " ".join(decls(c, "i"))
        mk = lambda ret, e: self.items.append(f"fn mk(i: i64) -> {ret} {{ {body} {e} }}")
        if car in ("local", "ret"):
            self.kind, self.build = "local", [f"let mut c = {cl};"]
            if car == "ret":
                mk(imp, cl)
                self.build = ["let mut c = mk(0);"]
        elif car in ("field", "wrap", "retfield", "retwrap"):
            self.kind = "field"
            self.build = [{"field": f"let mut h = H {{ f: {cl}, tag: 77 }};", "wrap": f"let mut h = wrap({cl});"}
                          .get(car, "let mut h = mk(0);")]
            if car == "retfield":
                mk(f"H<{imp}>", f"let h = H {{ f: {cl}, tag: 77 }}; return h;")
            if car == "retwrap":
                mk(f"H<{imp}>", f"wrap({cl})")
        elif car in ("vec", "retvec"):
            self.kind = "vec"
            loop = f"let mut v = Vec::new(); for i in 0..3i64 {{ {' '.join(decls(c, 'i'))} v.push({cl}); }}"
            self.build = [loop]
            if car == "retvec":
                self.items.append(f"fn mk() -> Vec<{imp}> {{ {loop} v }}")
                self.build = ["let mut v = mk();"]
        elif car in ("option", "retopt"):
            self.kind, self.build = "option", [f"let mut o = Some({cl});"]
            if car == "retopt":
                mk(f"Option<{imp}>", f"Some({cl})")
                self.build = ["let mut o = mk(0);"]
        elif car == "rettup":
            self.kind, self.build = "tuple", ["let mut t = mk(0);"]
            mk(f"({imp}, i64)", f"({cl}, 77)")
        elif car == "array":
            self.kind, self.build = "array", [f"let mut arr = [{cl}];"]
        else:  # box, dyn
            self.kind = "box"
            ty = f": Box<dyn {fam}(i64) -> i64>" if car == "dyn" else ""
            self.build = [f"let mut bx{ty} = Box::new({cl});"]
        if car not in ESCAPING:
            self.build = decls(c, "0") + self.build

    def place(self, i):
        # the callee is the closure itself, not a wrapper: an `Fn*` obligation on
        # `Box<C>` registered before C's kind is inferred picks `Fn` (E0525)
        return {"local": "c", "field": "h.f", "vec": f"v[{i}]", "option": "(*o.as_mut().unwrap())",
                "tuple": "t.0", "array": "arr[0]", "box": "(*bx)"}[self.kind]

    def ro(self, i):
        """A read-only place (receiver of `.clone()`, operand of a copy)."""
        return {"option": "o.as_ref().unwrap()", "box": "bx"}.get(self.kind, self.place(i))

    def ref(self, i):
        return {"option": "o.as_ref().unwrap()", "box": "&*bx"}.get(self.kind, "&" + self.place(i))

    def take(self, i):
        """(pre, expr) moving element i out."""
        k = self.kind
        if k == "array":
            return ["let [t1] = arr;"], "t1"
        return [], {"local": "c", "field": "h.f", "vec": "v.remove(0)", "option": "o.unwrap()",
                    "tuple": "t.0", "box": "bx"}[k]


def op_lines(c, K):
    op, once = c["op"], family(c) == "FnOnce"

    def use(i, tag):
        if once:  # called directly, a Box<C> is moved out of first (Carrier.place)
            pre, e = K.take(i)
            return pre + [call("*bx" if c["carrier"] == "box" else e, tag)]
        return [call(K.place(i), tag)]
    if op == "call2":
        return [s for i in range(K.n) for s in [call(K.place(i), f"c{i}a"), call(K.place(i), f"c{i}b")]]
    if op == "size":
        r = K.ref(0)
        sz = (f'println!("size {{}}", size_of_val({r}));' if c["carrier"] == "dyn" else
              f'println!("size {{}} {{}} {{}}", size_of_val({r}), szh({r}), sza({r}));')
        return [sz] + use(0, "sz")
    if op in ("copy", "copyb"):
        src = K.ro(0) if op == "copy" else f"dup({K.ref(0)})"
        if op == "copy" and K.kind == "option":
            src = "*" + src
        return [f"let mut d = {src};"] + use(0, "o1") + use(0, "o2") + [call("d", "d")]
    if op == "clone":
        return [f"let mut d = {K.ro(0)}.clone();"] + use(0, "orig") + [call("(*d)" if K.kind == "box" else "d", "clone")]
    pre, e = K.take(0)
    if op == "consume":
        return pre + [f'println!("eat {{}}", eat({e}));', 'println!("after eat");']
    return pre + [f"drop({e});", 'println!("after drop");']  # drop


ITEMS = """struct D { n: i64 }
impl Drop for D { fn drop(&mut self) { println!("drop D{}", self.n); } }
impl Clone for D { fn clone(&self) -> D { println!("clone D{}", self.n); D { n: self.n } } }
struct P { u: i64, v: D }
impl Clone for P { fn clone(&self) -> P { P { u: self.u, v: self.v.clone() } } }
struct N<T> { f: T, g: i64 }
struct H<F> { f: F, tag: i64 }
fn eat<F: FnOnce(i64) -> i64>(f: F) -> i64 { f(10) }
fn dup<T: Copy>(t: &T) -> T { *t }
fn szh<F>(f: &F) -> usize { size_of::<H<F>>() }
fn sza<F>(f: &F) -> usize { size_of::<[F; 3]>() }
fn mks(n: i64) -> String { let mut s = String::new(); let mut j = 0; while j < n { s.push('a'); j += 1; } s }
fn mkt(n: i64) -> &'static str { let s: &'static str = "abcdefghijklmnopqrstuvwxyz0123456789"; &s[..n as usize] }
fn fi1(x: i64) -> i64 { x + 9 }
"""


def render(c):
    K = Carrier(c)
    inner = K.build + op_lines(c, K) + ['println!("scope end");']
    main = "fn main() {\n    {\n" + "".join(f"        {s}\n" for s in inner) + '    }\n    println!("end");\n}\n'
    return ITEMS + "".join(i + "\n" for i in K.items) + main


RUST_HEADER = "#![allow(warnings)]\nuse std::mem::{size_of, size_of_val};\n"
LOGOS_HEADER = ("package clx;\nuse logos.mem.boxed; use logos.std.fmt; use logos.mem.collections.vec;\n"
                "use logos.lang.mem; use logos.mem.string; use logos.lang.option;\n")


def program(c):
    body = render(c)
    return RUST_HEADER + body, LOGOS_HEADER + body


# ── REFUSAL FAMILY ──────────────────────────────────────────────────────────
# One template per Rust rule a closure or fn-item value is refused by; rustc's
# refusal is checked at run time (GEN_ACCEPTED_BY_RUSTC otherwise).
def refusal_programs():
    s = 'let s = String::from("ab");'
    m = {
        # W4: a &mut capture is not Copy
        "mut_capture_copy": "let mut cnt = 0i64; let mut c = || { cnt += 1; }; let mut d = c; c(); d();",
        "mut_capture_copy_bound": "let mut cnt = 0i64; let mut c = || { cnt += 1; }; let d = dup(&c);",
        "mut_capture_clone": "let mut cnt = 0i64; let mut c = || { cnt += 1; }; let d = c.clone();",
        # E0382: a by-value non-Copy capture makes the closure move-only; FnOnce twice
        "move_string_copy": s + " let c = move || s.len(); let d = c; c();",
        "fnonce_twice": s + " let c = move || { let t = s; t.len() }; c(); c();",
        "use_after_move_capture": s + " let c = move || s.len(); println!(\"{}\", s.len());",
        # E0596: an FnMut called through an immutable binding
        "fnmut_immutable_binding": "let mut k = 0i64; let c = || { k += 1; }; c();",
        # E0499 / E0502: a live &mut capture conflicts with another use
        "mut_capture_conflict": "let mut k = 0i64; let mut c = || { k += 1; }; k += 5; c();",
        # E0373 / E0597: a borrowing closure outlives the borrowed local
        "ret_borrow_local": "let f = mk_borrow(); println!(\"{}\", f(1)); } fn mk_borrow() -> impl Fn(i64) -> i64 { "
                            "let k = 5i64; |x: i64| x + k",
        "loop_borrow_escapes": "let mut v = Vec::new(); for i in 0..3i64 { let k = i; v.push(|x: i64| x + k); } println!(\"{}\", v[0](1));",
        # E0308: a capturing closure is not a fn pointer; two literals or two fn items are two types
        "capturing_to_fn_ptr": "let k = 1i64; let f: fn(i64) -> i64 = |x: i64| x + k;",
        "two_literals_one_type": "let mut c = |x: i64| x + 1; c = |x: i64| x + 2;",
        "two_fn_items_one_type": "let mut c = fi1; c = fi2;",
        # E0277: a closure owning an Rc is not Send
        "rc_capture_not_send": "let r = Rc::new(1i64); need_send(move || *r);",
        # E0525: a closure that moves its capture out is not Fn
        "fn_bound_on_fnonce": s + " need_fn(move || { let t = s; t.len() as i64 });",
    }
    items = ("fn dup<T: Copy>(t: &T) -> T { *t }\nfn need_send<T: Send>(t: T) {}\n"
             "fn need_fn<F: Fn() -> i64>(f: F) {}\nfn fi1(x: i64) -> i64 { x + 1 }\nfn fi2(x: i64) -> i64 { x + 2 }\n")
    return {k: items + "fn main() { " + v + " }\n" for k, v in m.items()}


REFUSE_HEADERS = (RUST_HEADER + "use std::rc::Rc;\n", LOGOS_HEADER + "use logos.lang.rc;\n")


# ── TIERS ───────────────────────────────────────────────────────────────────
def all_configs():
    out = []
    for vals in itertools.product(*(AXES[a] for a in AXIS_ORDER)):
        c = dict(zip(AXIS_ORDER, vals))
        if redundant(c) is None and infeasible(c) is None:
            out.append(c)
    return out


def tier_configs(tier):
    every = all_configs()
    return H.pairwise(every, order=AXIS_ORDER)[0] if tier == "smoke" else every


def tier_tasks(tier):
    if tier == "refuse":
        return [(f"neg_{k}", REFUSE_HEADERS[0] + v, REFUSE_HEADERS[1] + v, "invalid")
                for k, v in sorted(refusal_programs().items())]
    return [(cid(c), *program(c), "mixed") for c in tier_configs(tier)]


# A failing program's cluster (ADR 0053 §Problem: W1-W6; SZ sizes; F fn items).
# Labels ledger rows; never decides a verdict. First match wins.
def _ax(n, k):
    p = n.split("_")
    return p[AXIS_ORDER.index(k)] if len(p) == len(AXIS_ORDER) else ""


W4_TEMPLATES = ("neg_mut_capture_copy", "neg_mut_capture_copy_bound", "neg_mut_capture_clone")
CLUSTER_RULES = [
    ("W4", lambda r, s, n: n in W4_TEMPLATES),
    ("N1", lambda r, s, n: "'size_of_val'" in s and "unsized" in s),
    ("N2", lambda r, s, n: _ax(n, "caps") in ("fi", "fp") and _ax(n, "op") == "clone"),
    ("F", lambda r, s, n: _ax(n, "caps") in ("fi", "fp")),
    ("W5", lambda r, s, n: "trait 'Copy'" in s or "trait 'Clone'" in s or
                           (_ax(n, "op") == "clone" and r["verdict"] in ("REFUSES", "ICE"))),
    ("W6", lambda r, s, n: "'impl Fn" in s and "does not implement" in s),
    ("SZ", lambda r, s, n: _ax(n, "op") == "size" and s.startswith("want 'size")),
    ("W2", lambda r, s, n: _ax(n, "carrier") in ("vec", "retvec")),
    ("W3", lambda r, s, n: _ax(n, "carrier").startswith("ret")),
    ("W1", lambda r, s, n: _ax(n, "op") in ("copy", "copyb")),
    ("PC", lambda r, s, n: _ax(n, "ty") == "struct" and ("drop D" in s or "clone D" in s)),
]


def cluster_of(r):
    s = H.signature(r)
    return next((cl for cl, f in CLUSTER_RULES if f(r, s, r["name"])), "UNCLASSIFIED")


# ── MAIN ────────────────────────────────────────────────────────────────────
def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--tier", choices=["smoke", "full", "refuse"], default="smoke")
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 8)
    ap.add_argument("--only", action="append", default=[], help="program id (repeatable)")
    for f in ("--keep", "--list", "--digest"):
        ap.add_argument(f, action="store_true")
    for f in ("--workdir", "--json", "--emit", "--digest-file", "--ledger", "--write-ledger"):
        ap.add_argument(f, default=None)  # --emit ID: print both texts of one program and exit
    a = ap.parse_args()
    if a.emit:
        rs, lg = (next(t[1:3] for t in tier_tasks("refuse") if t[0] == a.emit) if a.emit.startswith("neg_")
                  else program(dict(zip(AXIS_ORDER, a.emit.split("_")))))
        print("// ---- Rust\n" + rs + "\n// ---- Logos\n" + lg)
        return 0
    tasks = tier_tasks(a.tier)
    if a.digest:
        return print(H.digest(tasks)) or 0
    if a.digest_file:
        want, got = open(a.digest_file).read().split()[0], H.digest(tasks)
        if want != got:
            print(f"FAIL: corpus digest {got} != committed {want} ({a.digest_file}).\n"
                  f"      Regenerate deliberately (clgen.py --tier {a.tier} --digest), re-measure,\n"
                  f"      and rewrite this tier's ledger rows.")
            return 1
        print(f"# corpus digest {got} matches")
    if a.only:
        tasks = [t for t in tasks if t[0] in a.only]
    if a.list:
        print("\n".join(t[0] for t in tasks))
        return 0
    ver = subprocess.run([H.LOGOSC, "--version"], capture_output=True, text=True).stdout.strip()
    rver = subprocess.run([H.RUSTC, "--version"], capture_output=True, text=True).stdout.strip()
    workdir = a.workdir or tempfile.mkdtemp(prefix="clx_")
    os.makedirs(workdir, exist_ok=True)
    canary = H.check_one(("canary_" + cid(BASELINE), *program(BASELINE), "mixed"), workdir, False)
    if canary["verdict"] != "AGREE":
        print(f"GATE BROKEN: the canary {cid(BASELINE)} is {canary['verdict']}: {H.signature(canary)}")
        return 4
    print(f"# {ver}\n# {rver}\n# tier {a.tier}: {len(tasks)} programs, workdir {workdir}", flush=True)
    with ThreadPoolExecutor(a.jobs) as ex:
        results = list(ex.map(lambda t: H.check_one(t, workdir, a.keep), tasks))
    ver2 = subprocess.run([H.LOGOSC, "--version"], capture_output=True, text=True).stdout.strip()
    broken = [r["name"] for r in results if H.TOOLCHAIN_PAT.search(r["logos"].get("err", ""))]
    if ver2 != ver or broken:
        print(f"GATE BROKEN: logosc changed ({ver} -> {ver2}) or the toolchain failed ({broken[:1]}); rerun")
        return 4
    bad = [r for r in results if r["verdict"] not in H.GOOD]
    counts = dict(Counter(r["verdict"] for r in results))
    print("# verdicts: " + ", ".join(f"{k} {v}" for k, v in sorted(counts.items())))
    print("# open failures by cluster: " + ", ".join(f"{k} {v}" for k, v in sorted(Counter(map(cluster_of, bad)).items())))
    clusters = {}
    for r in bad:
        clusters.setdefault((r["verdict"], H.signature(r)), []).append(r["name"])
    for (v, s), names in sorted(clusters.items(), key=lambda kv: -len(kv[1])):
        print(f"{len(names):5d}  {v:10s} {s}\n       e.g. {sorted(names, key=len)[0]}")
    if a.json:
        json.dump({"logosc": ver, "rustc": rver, "counts": counts, "results": results}, open(a.json, "w"), indent=1)
    if a.write_ledger:
        with open(a.write_ledger, "a") as f:
            for r in sorted(results, key=lambda r: (cluster_of(r), r["name"])):
                if r["verdict"] not in H.GOOD:
                    f.write(f"{r['name']} {r['verdict']} {cluster_of(r)}\n")
    if a.ledger:
        rows = H.read_ledger(a.ledger)
        all_names = {t[0] for t in tier_tasks("full")} | {t[0] for t in tier_tasks("refuse")}
        drift = H.ledger_check(results, rows, {t[0] for t in tasks}, all_names, cluster=cluster_of)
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
