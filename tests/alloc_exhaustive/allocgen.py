#!/usr/bin/env python3
"""tests/alloc_exhaustive — Box<T, A> over allocators, checked against rustc (ADR 0056 G0).

The pointee table, the Box op templates and their redundant() / infeasible() rules are
tests/box_exhaustive/boxgen.py's, imported, not copied; this file adds the allocator axis,
the allocator ops, the hard facts of D7 and the refuse tier. rustc 1.98.1 `--edition 2024`
with RUSTC_BOOTSTRAP=1 and `#![feature(allocator_api)]` is the oracle (stdout and exit code).
See README.md for the axes, the pending-row facts, the tiers, verdicts and classes.
"""
import argparse, itertools, json, os, re, shutil, subprocess, sys, tempfile  # noqa: E401
from collections import Counter
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.path.dirname(HERE), "box_exhaustive"))
os.environ["RUSTC_BOOTSTRAP"] = "1"  # allocator_api is unstable on 1.98.1; read by the harness's rustc runs
import boxgen as B  # noqa: E402
H = B.H             # tests/dyn_exhaustive/dyngen.py: compilers, verdicts, digest, ledger drift
KITS = dict(B.KITS)  # boxgen's pointees as boxgen writes them (render() swaps B.KITS per allocator)

# ── ALLOCATORS ──────────────────────────────────────────────────────────────
# alloc → (the A of Box<T, A> as written, or None for `Box<T>`; the allocator value)
ALLOCS = {
    "dflt": (None, "Global"),             # Box<T>
    "glob": ("Global", "Global"),         # Box<T, Global> written
    "bump": ("&'static Bump", "&BUMP"),   # a stateful counting arena by reference
    "own": ("Pool", "Pool::new()"),       # an owned allocator by value: Clone, a Drop, !Send
    "zsta": ("Zs", "Zs"),                 # a user ZST allocator by value, not Clone
    "ga": (None, None),                   # dflt under a counting #[global_allocator]
}
STATEFUL = ("bump", "own", "zsta")        # the allocators that count and print

# Every allocator prints each allocate / deallocate with its Layout, so every cell measures
# the layout and the order (content drop, deallocate, the allocator's own drop: ADR Q12).
# Pool and Zs print their drop: a Drop also keeps them non-Copy under DIVERGENCES A16. No
# `#[derive]`: Logos spells a derive `#[derive_<trait>]`, a question this gate does not ask.
ALLOC_ITEMS = """static mut NA: usize = 0;
static mut ND: usize = 0;
fn counts() -> (usize, usize) { unsafe { (NA, ND) } }
fn note(who: &str, what: &str, l: Layout) {
    unsafe { if what == "alloc" { NA += 1; } else { ND += 1; } }
    println!("{} {} {} {}", who, what, l.size(), l.align());
}
struct Bump { id: i64 }
static BUMP: Bump = Bump { id: 1 };
unsafe impl Allocator for Bump {
    fn allocate(&self, l: Layout) -> Result<NonNull<[u8]>, AllocError> { note("bump", "alloc", l); Global.allocate(l) }
    unsafe fn deallocate(&self, p: NonNull<u8>, l: Layout) { note("bump", "dealloc", l); unsafe { Global.deallocate(p, l) } }
}
struct Pool { id: i64, ns: *const u8 }
impl Pool { fn new() -> Pool { Pool { id: 2, ns: 0 as *const u8 } } }
impl Clone for Pool { fn clone(&self) -> Pool { println!("clone Pool"); Pool { id: self.id, ns: self.ns } } }
impl Drop for Pool { fn drop(&mut self) { println!("drop Pool"); } }
unsafe impl Allocator for Pool {
    fn allocate(&self, l: Layout) -> Result<NonNull<[u8]>, AllocError> { note("pool", "alloc", l); Global.allocate(l) }
    unsafe fn deallocate(&self, p: NonNull<u8>, l: Layout) { note("pool", "dealloc", l); unsafe { Global.deallocate(p, l) } }
}
struct Zs;
impl Drop for Zs { fn drop(&mut self) { println!("drop Zs"); } }
unsafe impl Allocator for Zs {
    fn allocate(&self, l: Layout) -> Result<NonNull<[u8]>, AllocError> { note("zs", "alloc", l); Global.allocate(l) }
    unsafe fn deallocate(&self, p: NonNull<u8>, l: Layout) { note("zs", "dealloc", l); unsafe { Global.deallocate(p, l) } }
}
trait Tag { fn tag(&self) -> i64; }
impl Tag for Global { fn tag(&self) -> i64 { 0 } }
impl Tag for Bump { fn tag(&self) -> i64 { self.id } }
impl Tag for Pool { fn tag(&self) -> i64 { self.id } }
impl Tag for Zs { fn tag(&self) -> i64 { 3 } }
impl<X: Tag + ?Sized> Tag for &X { fn tag(&self) -> i64 { (**self).tag() } }
"""
# A counting global allocator (the `ga` family): counters only, no print (stdout allocates).
GA_ITEMS = """struct Counting;
static mut GN: usize = 0;
static mut GD: usize = 0;
unsafe impl GlobalAlloc for Counting {
    unsafe fn alloc(&self, l: Layout) -> *mut u8 { unsafe { GN += 1; System.alloc(l) } }
    unsafe fn dealloc(&self, p: *mut u8, l: Layout) { unsafe { GD += 1; System.dealloc(p, l) } }
}
fn live() -> isize { unsafe { GN as isize - GD as isize } }
"""
GA_STATIC = "#[global_allocator]\nstatic GA: Counting = Counting;\n"
FAIL_ITEMS = """struct Fail;
unsafe impl Allocator for Fail {
    fn allocate(&self, l: Layout) -> Result<NonNull<[u8]>, AllocError> { Err(AllocError) }
    unsafe fn deallocate(&self, p: NonNull<u8>, l: Layout) {}
}
"""
# boxgen's W and pass, generic over the allocator as ADR 0056's contexts are (`Al`: boxgen has a struct A)
GEN_ITEMS = B.ITEMS.replace(
    "struct W<T: ?Sized> { b: Box<T> }", "struct W<T: ?Sized, Al: Allocator = Global> { b: Box<T, Al> }").replace(
    "fn pass<T: ?Sized>(b: Box<T>) -> Box<T> { b }",
    "fn pass<T: ?Sized, Al: Allocator>(b: Box<T, Al>) -> Box<T, Al> { b }")
assert GEN_ITEMS != B.ITEMS and GEN_ITEMS.count("Al: Allocator") == 2, "boxgen's W / pass changed: re-derive GEN_ITEMS"

RUST_HEADER = ("#![feature(allocator_api)]\n" + B.RUST_HEADER +
               "use std::alloc::{Allocator, Global, Layout, AllocError, GlobalAlloc, System};\nuse std::ptr::NonNull;\n")
# `#![feature]` is accepted before `package` and after it, before the first `use` (ADR 0056 R1).
LOGOS_HEADER = ("#![feature(allocator_api)]\n" + B.LOGOS_HEADER.replace("package bxx;", "package alx;") +
                "use logos.lang.ptr;\nuse logos.lang.alloc;\nuse logos.std.alloc;\n")

# ── AXES ────────────────────────────────────────────────────────────────────
# the allocator ops (ADR 0056 §Gate); boxgen's ops are crossed too. Aliases, not separate ops:
# `coa` is boxgen's co* family at a non-default alloc, `dflta` its `default`, `leakal` its `leak`.
AOPS = {"newin": "R3", "rawrt": "R4", "nnrt": "R4", "getal": "R4", "clonea": "R4", "layout": "R1",
        "count": "R3", "zstnoalloc": "R3", "dispatch": "R4", "send": "R4", "eqmix": "R4", "fail": "R3"}
AXES = {"alloc": list(ALLOCS), "t": list(KITS), "op": list(B.OPS) + list(AOPS), "ctx": ["conc", "gfn", "gst"]}
AXIS_ORDER = list(AXES)
AOWN = {"newin", "zstnoalloc", "dispatch", "fail"}  # allocator ops that build their own value
GA_OPS = {o for o, cl in B.OPS.items() if cl in ("DROP", "MOVE")} | {"rd", "size", "zstnoalloc"}
COUNTED = {"count", "zstnoalloc"}                   # print the counters after the scope


def cid(c):
    return "_".join(c[a] for a in AXIS_ORDER)


def parse(name):
    return dict(zip(AXIS_ORDER, name.split("_")))


def bx(c):
    """The boxgen config of a Box op (wrap is always bare here)."""
    return {"t": c["t"], "op": c["op"], "ctx": c["ctx"], "wrap": "bare"}


def src_val(t):
    """A sized value new_in can take that coerces to T, or None (str)."""
    k = KITS[t]
    if k.val is not None:
        return k.val
    return k.src[len("Box::new("):-1] if k.src else None


def redundant(c):
    """Not a Rust rule: the axis does not apply, so only one value of it is generated."""
    al, t, op, ctx = c["alloc"], c["t"], c["op"], c["ctx"]
    if op in B.OPS:
        if al == "dflt":
            return "dflt x a Box op is logos_31's cell"
        if al == "ga" and op not in GA_OPS:
            return "ga crosses the ops that allocate or free"
        return B.redundant(bx(c))
    if al == "ga" and op != "zstnoalloc":
        return "ga crosses the ops that allocate or free"
    if op in AOWN and ctx != "conc":
        return "the op builds its own value: context does not apply"
    if op == "zstnoalloc" and (t != "zst" or al in ("dflt", "glob")):
        return "a ZST pointee, counted: Global has no counter here (ga counts it)"
    if op == "dispatch" and t != "sized":
        return "the receiver is a fixed `dyn Dsp`"
    if op == "fail" and al != "dflt":
        return "the failing allocator is its own (Fail)"
    if op in ("count", "eqmix") and al in ("dflt", "glob"):
        return "Global: no counter (ga counts it) / both sides Global (logos_31 eq)"
    if op == "clonea" and al == "dflt":
        return "an untyped clone of Box<T> is logos_31's"
    return None


def infeasible(c):
    """Why `c` is not a valid Rust program by construction, or None. One Rust rule each."""
    al, t, op = c["alloc"], c["t"], c["op"]
    if t == "str" and al in STATEFUL:
        return "no constructor of Box<str, A> on the stable surface but from_raw_in"
    if op in ("newin", "fail") and src_val(t) is None:
        return "new_in takes a sized value: none coerces to str"
    if op == "inh" and al in STATEFUL:
        return "Vec<T, A> is a later row (ADR 0056 §Rows); into_string is Global only"
    if op in B.OPS:
        return B.infeasible(bx(c))
    return None


# ── RENDERING ───────────────────────────────────────────────────────────────
def in_ctor(expr, ae):
    """boxgen's Global constructor of a Box<T> rewritten through new_in, or None."""
    if expr.startswith("Box::new(") and expr.endswith(")"):
        return f"Box::new_in({expr[len('Box::new('):-1]}, {ae})"
    m = re.fullmatch(r"vec!\[(.*)\]\.into_boxed_slice\(\)", expr)
    return f"Box::new_in([{m.group(1)}], {ae})" if m else None


def kits_at(al):
    """boxgen's KITS with every Box constructor through the allocator (stateful allocs)."""
    if al not in STATEFUL:
        return KITS
    ae, out = ALLOCS[al][1], {}
    for t, k in KITS.items():
        out[t] = B.K(k.ty, in_ctor(k.ctor, ae), in_ctor(k.new, ae), k.show, k.mut,
                     k.src and in_ctor(k.src, ae), k.val, k.field)
    return out


def retype(s, T, at):
    """`Box<T>` / `W<T>` as written in a boxgen template → with the allocator argument."""
    return s if at is None else s.replace(f"Box<{T}>", f"Box<{T}, {at}>").replace(f"W<{T}>", f"W<{T}, {at}>")


def regen(item):
    """A boxgen generic item over `Box<U>` → generic over the allocator too."""
    if "Box<U>" not in item:
        return item
    return re.sub(r"<U((?::[^<>]*)?)>", r"<U\1, Al: Allocator>", item.replace("Box<U>", "Box<U, Al>"))


def aop_body(c, S):
    """(statements, items) of an allocator op over the place S.place / the move-out S.take."""
    al, t, op = c["alloc"], c["t"], c["op"]
    k, T = KITS[t], KITS[t].ty
    at, ae = ALLOCS[al]
    TY = f"Box<{T}, {at}>" if at else f"Box<{T}>"
    P, take, show = S.place, S.take, k.show
    if op == "newin":
        return [f"let m: {TY} = Box::new_in({src_val(t)}, {ae});", show("m")], []
    if op == "rawrt":
        return [f"let (p, al) = Box::into_raw_with_allocator({take});",
                f"let m: {TY} = unsafe {{ Box::from_raw_in(p, al) }};", show("m")], []
    if op == "nnrt":
        return [f"let (p, al) = Box::into_non_null_with_allocator({take});",
                f"let m: {TY} = unsafe {{ Box::from_non_null_in(p, al) }};", show("m")], []
    if op == "getal":
        return [f'println!("al {{}}", Box::allocator(&{P}).tag());'], []
    if op == "clonea":  # untyped: at a non-Clone A (or T) the probe falls to `&Box` (ADR Q6)
        return [f"let m = {P}.clone();", show("m")], []
    if op == "layout":
        return [f"let l = Layout::for_value(&*{P});", f'println!("layout {{}} {{}}", l.size(), l.align());'], []
    if op == "count":
        return [show(P)], []
    if op == "zstnoalloc":
        return [f"let z: Box<Z, {at}> = Box::new_in(Z, {ae});", "drop(z);"] if at else \
               ["let z: Box<Z> = Box::new(Z);", "drop(z);"], []
    if op == "dispatch":
        rt = f"Box<Self, {at}>" if at else "Box<Self>"
        mk = f"Box::new_in(A {{ x: 3 }}, {ae})" if at else "Box::new(A { x: 3 })"
        dt = f"Box<dyn Dsp, {at}>" if at else "Box<dyn Dsp>"
        return [f"let d: {dt} = {mk};", 'println!("go {}", d.go());'], [
            f"trait Dsp {{ fn go(self: {rt}) -> i64; }}\nimpl Dsp for A {{ fn go(self: {rt}) -> i64 {{ self.x }} }}"]
    if op == "send":
        return [f"need_send({take});"], ['fn need_send<X: Send>(x: X) { println!("sent"); }']
    if op == "eqmix":  # Box<T, A1> == Box<T, A2> is E0308 (refuse tier); the contents compare
        return [f"let q: Box<{T}> = {KITS[t].ctor};", f'println!("{{}} {{}}", *{P} == *q, *q == *{P});'], []
    if op == "fail":
        return ['println!("before");', f"let m: Box<{T}, Fail> = Box::new_in({src_val(t)}, Fail);", show("m")], [FAIL_ITEMS]
    raise SystemExit(f"unknown op {op}")


def render(c):
    al, t, op = c["alloc"], c["t"], c["op"]
    at = ALLOCS[al][0]
    T = KITS[t].ty
    saved = B.KITS
    B.KITS = kits_at(al)  # boxgen's Store / op_body read B.KITS at call time (single-threaded rendering)
    try:
        S = B.Store(bx(c))
        if op in B.OPS:
            stmts, items = B.op_body(bx(c), S)
            own = op in B.OWN_VALUE
        else:
            stmts, items = aop_body(c, S)
            own = op in AOWN
    finally:
        B.KITS = saved
    decl = [] if own else S.decl
    if al == "ga":
        inner, base = decl + stmts, B.ITEMS + GA_ITEMS + GA_STATIC
        head, tail = ['println!("start");', "let l0 = live();"], ['println!("ga live {}", live() - l0);']
    else:
        inner = [retype(s, T, at) for s in decl + stmts]
        items = [i if al == "dflt" else regen(retype(i, T, at)) for i in items]
        # at dflt boxgen's own W / pass: a program there needs no Box<T, A> unless its op does (need_row)
        base, head = (B.ITEMS if al == "dflt" else GEN_ITEMS) + ALLOC_ITEMS, []
        tail = ['let (a, d) = counts();', 'println!("count {} {}", a, d);'] if op in COUNTED else []
    inner = inner + ['println!("scope end");']
    main = ("fn main() {\n" + "".join(f"    {s}\n" for s in head) + "    {\n" +
            "".join(f"        {s}\n" for s in inner) + '    }\n    println!("end");\n' +
            "".join(f"    {s}\n" for s in tail) + "}\n")
    return base + "".join(i + "\n" for i in items) + main


def program(c):
    body = render(c)
    return RUST_HEADER + body, LOGOS_HEADER + body


# ── REFUSE TIER ─────────────────────────────────────────────────────────────
# One template per Rust rule of ADR 0056; rustc's code is written by hand here and checked on
# every run (GATE BROKEN otherwise). Each has a TWIN, the same program legal (`negok_*`): while
# the twin does not agree, the template's BOTH_REFUSE measures the twin's defect, not the rule
# (MASKED, a ledger row with the twin's class).
DSP = "trait Dsp {{ fn go(self: {r}) -> i64; }}\nimpl Dsp for A {{ fn go(self: {r}) -> i64 {{ self.x }} }}\n"
NS = 'fn need_send<X: Send>(x: X) { println!("sent"); }\n'
NEG = {  # name: (row, expected rustc code or "msg:<text>", items, body, twin items, twin body)
    "dispatch": ("R4", "E0038", DSP.format(r="Box<Self, &'static Bump>"),
                 "let d: Box<dyn Dsp, &'static Bump> = Box::new_in(A { x: 3 }, &BUMP); println!(\"{}\", d.go());",
                 DSP.format(r="Box<Self>"), "let d: Box<dyn Dsp> = Box::new(A { x: 3 }); println!(\"{}\", d.go());"),
    "dflta": ("R4", "E0277", "", "let d: Box<i64, &'static Bump> = Default::default(); println!(\"{}\", *d);",
              "", "let d: Box<i64> = Default::default(); println!(\"{}\", *d);"),
    "eqmix": ("R4", "E0308", "",
              "let a: Box<i64, &'static Bump> = Box::new_in(1, &BUMP); let b: Box<i64> = Box::new(1); println!(\"{}\", a == b);",
              "", "let a: Box<i64, &'static Bump> = Box::new_in(1, &BUMP); let b: Box<i64> = Box::new(1); println!(\"{}\", *a == *b);"),
    "clonea": ("R4", "E0308", "", "let b: Box<i64, Zs> = Box::new_in(1, Zs); let c: Box<i64, Zs> = b.clone(); println!(\"{}\", *c);",
               "", "let b: Box<i64, Pool> = Box::new_in(1, Pool::new()); let c: Box<i64, Pool> = b.clone(); println!(\"{}\", *c);"),
    "leakal": ("R4", "E0597", "",
               "let p = Pool::new(); let b = Box::new_in(1i64, &p); let r: &'static mut i64 = Box::leak(b); println!(\"{}\", *r);",
               "", "let b = Box::new_in(1i64, &BUMP); let r: &'static mut i64 = Box::leak(b); println!(\"{}\", *r);"),
    "send": ("R4", "E0277", NS, "need_send(Box::new_in(1i64, Pool::new()));", NS, "need_send(Box::new_in(1i64, Zs));"),
    "newglob": ("R3", "E0308", "", "let b: Box<i64, Zs> = Box::new(1); println!(\"{}\", *b);",
                "", "let b: Box<i64, Zs> = Box::new_in(1, Zs); println!(\"{}\", *b);"),
    "gatwo": ("R2c", "msg:global_allocator", GA_ITEMS + GA_STATIC + "#[global_allocator]\nstatic GB: Counting = Counting;\n",
              "let b = Box::new(1i64); println!(\"{}\", live() > 0);", GA_ITEMS + GA_STATIC,
              "let b = Box::new(1i64); println!(\"{}\", live() > 0);"),  # live() alone counts rustc's pre-main allocations
    "ganot": ("R2c", "E0277", GA_ITEMS + "#[global_allocator]\nstatic GA: Zs = Zs;\n", "println!(\"{}\", live());",
              GA_ITEMS + GA_STATIC, "let b = Box::new(1i64); println!(\"{}\", live() > 0);"),
}


def neg_programs():
    out = {}
    for n, (_, _, it, body, tit, tbody) in NEG.items():
        for name, i, b in ((f"neg_{n}", it, body), (f"negok_{n}", tit, tbody)):
            text = B.ITEMS + ALLOC_ITEMS + i + "fn main() { " + b + " }\n"
            out[name] = (RUST_HEADER + text, LOGOS_HEADER + text)
    return out


def neg_codes_bad(results):
    """rustc against the hand-written NEG codes: refused with exactly that code, twins run."""
    bad = []
    for r in results:
        n, rs = r["name"], r["rust"]
        if n.startswith("negok_"):
            if not (rs["compiled"] and rs.get("rc") == 0):
                bad.append(f"{n}: the twin must compile and exit 0 in rustc")
            continue
        want = NEG[n[len("neg_"):]][1]
        err = rs.get("err", "")
        ok = (not rs["compiled"]) and (want[4:] in err if want.startswith("msg:") else B.inv_codes(err) == [want])
        if not ok:
            bad.append(f"{n}: expected {want}, rustc {'compiles' if rs['compiled'] else B.inv_codes(err)}")
    return bad


def settle(results, rows):
    """BOTH_REFUSE measures the rule only where Logos could have compiled the program: a neg_
    template's twin agrees, a product cell's row (need_row) has landed. Otherwise MASKED."""
    by = {r["name"]: r for r in results}
    for r in results:
        n = r["name"]
        if r["verdict"] != "BOTH_REFUSE" or n.startswith("negok_"):
            continue
        if n.startswith("neg_"):
            tw = by.get("negok_" + n[4:])
            masked = tw is not None and tw["verdict"] != "AGREE"
        else:
            masked = not rows.get(need_row(parse(n)), True)
        if masked:
            r["verdict"] = "MASKED"


# ── HARD FACTS (D7) AND PENDING ROWS ────────────────────────────────────────
# A fact whose row has not landed is PENDING: it runs, and its state is printed, never a verdict.
# A row LANDS by property: its probe compiles under logosc and agrees with rustc (or, for the
# shim, the lib archives define `__logos_alloc`). From then on the fact holds or the gate is BROKEN.
PROBES = {
    "R1": "fn need<A: Allocator>(a: A) -> i64 { 1 }\nfn main() { let l = Layout::from_size_align(16, 8).unwrap(); "
          "println!(\"{} {} {}\", l.size(), l.align(), need(Global)); }\n",
    "R3": "fn main() { let b: Box<i64, Global> = Box::new(5); println!(\"{} {}\", *b, size_of::<Box<i64, Global>>()); }\n",
    "R2c": GA_ITEMS + GA_STATIC + "fn main() { let b = Box::new(1i64); println!(\"{} {}\", *b, live() > 0); }\n",
    "R4": "fn main() { let b = Box::new_in(5i64, Global); let (p, a) = Box::into_raw_with_allocator(b); "
          "let c = unsafe { Box::from_raw_in(p, a) }; println!(\"{}\", *c); }\n",
}


def thin_fat(t):
    return 16 if t in B.UNSIZED else 8


FACT_A0 = B.ITEMS + "fn main() {\n" + "".join(
    f'    println!("{t} {{}} {{}}", size_of::<Box<{k.ty}>>(), size_of::<Option<Box<{k.ty}>>>());\n'
    for t, k in KITS.items()) + "}\n"
WANT_A0 = "".join(f"{t} {thin_fat(t)} {thin_fat(t)}\n" for t in KITS)
FACT_A1 = B.ITEMS + ALLOC_ITEMS + "fn main() {\n" + "".join(
    f'    println!("{t} {{}} {{}} {{}} {{}}", size_of::<Box<{k.ty}, Global>>(), size_of::<Option<Box<{k.ty}, Global>>>(), '
    f"size_of::<Box<{k.ty}, &'static Bump>>(), size_of::<Option<Box<{k.ty}, &'static Bump>>>());\n"
    for t, k in KITS.items()) + "}\n"
WANT_A1 = "".join(f"{t} {thin_fat(t)} {thin_fat(t)} {thin_fat(t) + 8} {thin_fat(t) + 8}\n" for t in KITS)
FACT_B = "#[inline(never)]\nfn mk() -> Box<i64> { Box::new(5i64) }\nfn main() { let b = mk(); println!(\"{}\", *b); }\n"
FACT_C = ALLOC_ITEMS + "struct G;\n" + "".join(
    f"#[inline(never)]\nfn take_{n}(_g: {ty}, x: i64) -> i64 {{ x + 1 }}\n" for n, ty in (("g", "G"), ("gl", "Global"), ("zs", "Zs"))) + \
    "fn main() { println!(\"{}\", take_g(G, 1) + take_gl(Global, 2) + take_zs(Zs, 3)); }\n"


def run_tool(args, timeout=120):
    try:
        p = subprocess.run(args, capture_output=True, text=True, timeout=timeout, errors="replace")
        return p.returncode, p.stdout, p.stderr
    except subprocess.TimeoutExpired:
        return "TIMEOUT", "", ""


def logos_ir(workdir, name, text, flags):
    path = os.path.join(workdir, name + ".logos")
    open(path, "w").write(LOGOS_HEADER + text)
    rc, out, err = run_tool([H.LOGOSC, path, *flags])
    return out if rc == 0 else None, (out + err)[-400:]


def ir_define(ir, fn):
    """The `define` line and body of the function whose symbol contains `$<fn>__`."""
    m = re.search(r"^define [^\n]*\$" + re.escape(fn) + r"__[^\n]*\{\n(.*?)^\}", ir or "", re.M | re.S)
    return (m.group(0).split("\n", 1)[0], m.group(1)) if m else (None, None)


def shim_defined():
    for a in H.archives():
        rc, out, _ = run_tool(["nm", "--defined-only", a], 60)
        if rc == 0 and re.search(r" [TtWw] __logos_alloc$", out, re.M):
            return True
    return False


def landed(workdir):
    rows = {}
    for row, text in PROBES.items():
        r = H.check_one((f"probe_{row}", RUST_HEADER + text, LOGOS_HEADER + text, "valid"), workdir, False)
        if not (r["rust"]["compiled"] and r["rust"].get("rc") == 0):
            raise SystemExit(f"GATE BROKEN: the {row} probe does not run under rustc")
        rows[row] = r["verdict"] == "AGREE"
    rows["shim"] = shim_defined()
    return rows


def check_facts(workdir, rows):
    """[(fact, on, holds, detail)] for D7 (a)-(c); rustc's side of (a) must equal the hand table."""
    out = []
    for name, text, want, row in (("D7a-dflt", FACT_A0, WANT_A0, None), ("D7a-glob-bump", FACT_A1, WANT_A1, "R3")):
        r = H.check_one((f"fact_{name}", RUST_HEADER + text, LOGOS_HEADER + text, "valid"), workdir, False)
        if r["rust"].get("out") != want:
            raise SystemExit(f"GATE BROKEN: rustc's sizes for {name} are not the hand table:\n{r['rust']}")
        lg = r["logos"]
        holds = lg["compiled"] and lg.get("out") == want
        out.append((name, row is None or rows[row], holds,
                    "" if holds else (lg.get("out") or lg.get("err", "")[-160:]).strip().replace("\n", " | ")))
    ir, err = logos_ir(workdir, "fact_D7b", FACT_B, ["-O2", "--emit-llvm-opt"])
    head, body = ir_define(ir, "mk")
    calls = re.findall(r"call [^@]*(@\"?[^\"(]+\"?)\(([^)]*)\)", body or "")
    one = len(calls) == 1
    out.append(("D7b-one-call", True, one, f"{calls}" if not one else ""))
    shim = one and calls[0][0].strip('@"') == "__logos_alloc" and re.sub(r"\s+", " ", calls[0][1]) == "i64 8, i64 8"
    out.append(("D7b-shim", rows["shim"] or rows["R3"], shim, "" if shim else f"today: {calls or err}"))
    ir, err = logos_ir(workdir, "fact_D7c", FACT_C, ["--emit-llvm"])
    bad = []
    for fn in ("take_g", "take_gl", "take_zs"):
        head, _ = ir_define(ir, fn)
        params = re.search(r"\((.*)\)", head or "")
        if head is None or params.group(1).count(",") != 0:
            bad.append(f"{fn}: {params.group(1) if params else 'no define'}")
    out.append(("D7c-zst-param", rows["R3"], not bad, "; ".join(bad) if ir else "refused: " + err.strip()[-120:]))
    return out


# ── RUNNING ONE PROGRAM (valgrind on the layout / count / DROP cells) ───────
VG_OPS = {"layout", "count", "zstnoalloc"} | {o for o, cl in B.OPS.items() if cl == "DROP"}


def check(task, workdir, keep):
    r = H.check_one(task, workdir, True)
    name = r["name"]
    d = os.path.join(workdir, name)
    c = parse(name) if len(name.split("_")) == len(AXIS_ORDER) and not name.startswith("neg") else None
    if r["verdict"] == "AGREE" and c and c["op"] in VG_OPS:
        rc, _, err = run_tool(["valgrind", "-q", "--error-exitcode=99", "--leak-check=no", os.path.join(d, "p.bin")], 180)
        if rc == 99:
            r["verdict"], r["logos"]["err"] = "VALGRIND", err[-2000:]
    if not keep and r["verdict"] in H.GOOD:
        shutil.rmtree(d, ignore_errors=True)
    return r


# ── TIERS ───────────────────────────────────────────────────────────────────
def all_configs():
    out = []
    for vals in itertools.product(*(AXES[a] for a in AXIS_ORDER)):
        c = dict(zip(AXIS_ORDER, vals))
        if redundant(c) is None and infeasible(c) is None:
            out.append(c)
    return out


def tier_tasks(tier):
    if tier == "refuse":
        return [(n, rs, lg, "invalid" if n.startswith("neg_") else "valid") for n, (rs, lg) in sorted(neg_programs().items())]
    every = all_configs()
    cs = H.pairwise(every, order=AXIS_ORDER)[0] if tier == "smoke" else every
    return [(cid(c), *program(c), "mixed") for c in cs]


# ── CLASSES: the ADR 0056 row that closes a failure, by the constructs the program needs ──
ROWS = ["R1", "R2a", "R2b", "R2c", "R3", "R4", "R5"]


def need_row(c):
    al, op = c["alloc"], c["op"]
    if al == "ga":  # Box::leak is refused at dflt too (logos_31's MOVE rows): R4's surface (D6)
        return "R4" if op == "leak" else "R2c"
    need = ["R1"]  # every non-ga program implements Allocator
    if al != "dflt":
        need.append("R3")  # Box<T, A> written
    if op in AOPS and not (al == "dflt" and op in ("dispatch", "send")):
        need.append(AOPS[op])
    if op in B.OPS and al != "dflt" and B.OPS[op] in ("TRAITS", "COERCE", "METHOD"):
        need.append("R4")  # Box's impls by A (D6)
    return max(need, key=ROWS.index)


def cluster_of(r):
    n, v = r["name"], r["verdict"]
    if n.startswith("neg_"):
        return "ADMIT" if v in ("ADMITS", "ICE") else NEG[n[4:]][0]
    if v in ("DIFFERS", "CRASH"):
        return "WRONG"
    if v == "VALGRIND":
        return "VALGRIND"
    if n.startswith("negok_"):
        return NEG[n[6:]][0]
    if r["kind"] == "invalid" and v in ("ADMITS", "ICE"):
        return "ADMIT"
    return need_row(parse(n))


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
        rs, lg = neg_programs()[a.emit] if a.emit.startswith("neg") else program(parse(a.emit))
        print("// ---- Rust\n" + rs + "\n// ---- Logos\n" + lg)
        return 0
    if a.count:
        every = all_configs()
        print(f"full {len(every)}; smoke {len(H.pairwise(every, order=AXIS_ORDER)[0])}; refuse {len(neg_programs())}")
        print("by alloc: " + ", ".join(f"{k} {v}" for k, v in Counter(c["alloc"] for c in every).items()))
        return 0
    tasks = tier_tasks(a.tier)
    if a.digest:
        return print(H.digest(tasks)) or 0
    if a.digest_file:
        want, got = open(a.digest_file).read().split()[0], H.digest(tasks)
        if want != got:
            print(f"FAIL: corpus digest {got} != committed {want} ({a.digest_file}).\n"
                  f"      Regenerate deliberately (allocgen.py --tier {a.tier} --digest), re-measure,\n"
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
    workdir = a.workdir or tempfile.mkdtemp(prefix="alx_")
    os.makedirs(workdir, exist_ok=True)
    base = {"alloc": "dflt", "t": "sized", "op": "rd", "ctx": "conc", "wrap": "bare"}
    crs, clg = B.program(base)
    canary = H.check_one(("canary_" + B.cid(base), RUST_HEADER + crs[len(B.RUST_HEADER):],
                          LOGOS_HEADER + clg[len(B.LOGOS_HEADER):], "valid"), workdir, False)
    if canary["verdict"] != "AGREE":
        print(f"GATE BROKEN: the canary (logos_31's {B.cid(base)} under this generator's headers) is "
              f"{canary['verdict']}: {H.signature(canary)}")
        return 4
    rows = landed(workdir)
    print(f"# {ver}\n# {rver}\n# rows landed (by probe): " + ", ".join(f"{k} {'yes' if v else 'no'}" for k, v in rows.items()))
    broken = False
    for name, on, holds, detail in check_facts(workdir, rows):
        state = "holds" if holds else ("BROKEN" if on else "PENDING")
        print(f"# fact {name}: {state}{'' if holds else ': ' + detail}")
        broken |= on and not holds
    if broken:
        print("GATE BROKEN: a hard fact of ADR 0056 D7 fails at a landed row")
        return 4
    print(f"# tier {a.tier}: {len(tasks)} programs, workdir {workdir}", flush=True)
    with ThreadPoolExecutor(a.jobs) as ex:
        results = list(ex.map(lambda t: check(t, workdir, a.keep), tasks))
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
        print(f"# refuse tier: rustc as written for all {len(NEG)} templates and twins")
    settle(results, rows)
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
