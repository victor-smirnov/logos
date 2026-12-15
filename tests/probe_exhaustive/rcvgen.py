#!/usr/bin/env python3
"""tests/probe_exhaustive/rcvgen.py — the `rcv_*` family: declared receiver types (ADR 0057 G0).

Arbitrary self types as rustc has them: a method's `self: R` with R a wrapper of Self (Box, Rc,
Arc, Pin, a user Deref, a user Receiver, a derived pointee handle) or an invalid one, declared
inherent / in a trait / as a trait default / under `where Self: Sized`, called at every receiver
site (the handle, a borrow of it, a Box of it, a plain S, the handle over `dyn Tr`, a generic, a
path, twice), beside a same-named method on the wrapper. rustc 1.98.1 `--edition 2024`,
RUSTC_BOOTSTRAP=1 with `#![feature(arbitrary_self_types, derive_coerce_pointee)]`, is the oracle:
stdout and exit code, or its refusal. The harness is tests/dyn_exhaustive/dyngen.py's; valgrind runs
on the `dyn` and `twice` cells that agree. See README.md (`rcv_*`) for the axes and the ledger.
"""
import argparse, itertools, json, os, re, shutil, subprocess, sys, tempfile  # noqa: E401
from collections import Counter
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.path.dirname(HERE), "dyn_exhaustive"))
os.environ["RUSTC_BOOTSTRAP"] = "1"  # arbitrary_self_types is unstable on 1.98.1
import dyngen as H  # noqa: E402

# ── AXES ────────────────────────────────────────────────────────────────────
# wrap → (R[X] as written with X the Self type, the value of R[S] built from `S { n: 5 }` in `{v}`,
#         the statements that build R[dyn Tr] into `d`, or None when it does not coerce)
WRAPS = {
    "box": ("Box<{X}>", "Box::new({v})", "let d: Box<dyn Tr> = Box::new({v});"),
    "rc": ("Rc<{X}>", "Rc::new({v})", "let d: Rc<dyn Tr> = Rc::new({v});"),
    "arc": ("Arc<{X}>", "Arc::new({v})", "let d: Arc<dyn Tr> = Arc::new({v});"),
    "pinm": ("Pin<&mut {X}>", "unsafe {{ Pin::new_unchecked(&mut {v}) }}",
             "let mut d0 = {v}; let d1: &mut dyn Tr = &mut d0; let d: Pin<&mut dyn Tr> = unsafe { Pin::new_unchecked(d1) };"),
    "pinb": ("Pin<Box<{X}>>", "unsafe {{ Pin::new_unchecked(Box::new({v})) }}",
             "let d0: Box<dyn Tr> = Box::new({v}); let d: Pin<Box<dyn Tr>> = unsafe { Pin::new_unchecked(d0) };"),
    "rbox": ("&Box<{X}>", "&Box::new({v})", "let d0: Box<dyn Tr> = Box::new({v}); let d = &d0;"),
    "rrc": ("&Rc<{X}>", "&Rc::new({v})", "let d0: Rc<dyn Tr> = Rc::new({v}); let d = &d0;"),
    "bbox": ("Box<Box<{X}>>", "Box::new(Box::new({v}))", "let d: Box<Box<dyn Tr>> = Box::new(Box::new({v}));"),
    "deref": ("D<{X}>", "D {{ v: Box::new({v}) }}", "let d0: Box<dyn Tr> = Box::new({v}); let d: D<dyn Tr> = D { v: d0 };"),
    "recv": ("R<{X}>", "R {{ v: Box::new({v}) }}", "let d0: Box<dyn Tr> = Box::new({v}); let d: R<dyn Tr> = R { v: d0 };"),
    "hdl": ("Hd<{X}>", "Hd {{ v: Box::new({v}) }}", "let d: Hd<dyn Tr> = Hd { v: Box::new({v}) };"),
    # invalid receivers (rustc E0307 / E0307 / E0658 / E0801)
    "vec": ("Vec<{X}>", "vec![{v}]", None),
    "di32": ("D<i32>", "D {{ v: Box::new(5i32) }}", None),
    "ptr": ("*const {X}", "&{v} as *const S", None),
    "tpar": ("P", "D {{ v: Box::new({v}) }}", None),
}
INVALID = ("vec", "di32", "ptr", "tpar")
DEREFS = ("box", "rc", "arc", "pinm", "pinb", "rbox", "rrc", "bbox", "deref")  # `self.n` reads through
AXES = {
    "decl": ["inh", "trm", "trd", "tsz"],
    "wrap": list(WRAPS),
    "site": ["own", "ref", "boxed", "plain", "dyn", "gen", "path", "twice"],
    "shadow": ["none", "sv", "sr", "sm", "st"],
    "ctx": ["conc", "gfn"],
}
AXIS_ORDER = list(AXES)
BASELINE = {"decl": "trm", "wrap": "box", "site": "own", "shadow": "none", "ctx": "conc"}
SHADOW_SELF = {"sv": "self", "sr": "&self", "sm": "&mut self", "st": "&self"}

USER = {  # the user wrappers, as written in both languages
    "D": "struct D<T: ?Sized> { v: Box<T> }\n"
         "impl<T: ?Sized> Deref for D<T> { type Target = T; fn deref(&self) -> &T { &*self.v } }\n",
    "R": "struct R<T: ?Sized> { v: Box<T> }\nimpl<T: ?Sized> Receiver for R<T> { type Target = T; }\n",
    "Hd": "#[derive(CoercePointee)]\n#[repr(transparent)]\nstruct Hd<T: ?Sized> { v: Box<T> }\n"
          "impl<T: ?Sized> Receiver for Hd<T> { type Target = T; }\n",
}


def cid(c):
    return "rcv_" + "_".join(c[a] for a in AXIS_ORDER)


def parse(name):
    return dict(zip(AXIS_ORDER, name[len("rcv_"):].split("_")))


def redundant(c):
    if c["wrap"] in INVALID and c["shadow"] != "none":
        return "an invalid receiver has no shadowing axis"
    if c["site"] == "gen" and c["ctx"] == "gfn":
        return "the gen site is already in a generic fn"
    if c["shadow"] == "st" and c["wrap"] not in ("deref", "recv", "hdl"):
        return "a std wrapper's shadow is a trait method already (sv/sr/sm)"
    return None


def infeasible(c):
    if c["decl"] == "inh" and c["site"] in ("dyn", "gen"):
        return "an inherent method has no trait to name"
    if c["site"] == "dyn" and WRAPS[c["wrap"]][2] is None:
        return "the receiver has no form over dyn Tr"
    if c["site"] == "dyn" and c["wrap"] == "hdl":
        return "dispatch through a derived handle needs ADR 0055 R4p (#[derive_coerce_pointee])"
    return None


# ── RENDER ──────────────────────────────────────────────────────────────────
def rty(w, X):
    return WRAPS[w][0].replace("{X}", X)


def mk(w, v="S { n: 5 }"):
    return WRAPS[w][1].replace("{v}", v).replace("{{", "{").replace("}}", "}")


def render(c):
    decl, w, site, sh, ctx = c["decl"], c["wrap"], c["site"], c["shadow"], c["ctx"]
    L = ["struct S { n: i64 }", 'impl Drop for S { fn drop(&mut self) { println!("drop {}", self.n); } }']
    users = {"deref": "D", "di32": "D", "tpar": "D", "recv": "R", "hdl": "Hd"}
    if w in users:
        L.append(USER[users[w]].rstrip("\n"))
    body = "self.n" if w in DEREFS else "5"
    gen = "<P: Deref<Target = Self>>" if w == "tpar" else ""
    gen_s = "<P: Deref<Target = S>>" if w == "tpar" else ""
    sig = f"fn m{gen}(self: {rty(w, 'Self')}) -> i64"
    sig_s = f"fn m{gen_s}(self: {rty(w, 'S')}) -> i64"
    if decl == "inh":
        L.append(f"impl S {{ {sig} {{ {body} }} }}")
    elif decl == "trd":
        L += [f"trait Tr {{ {sig} {{ 70 }} }}", "impl Tr for S {}"]
    else:
        wh = " where Self: Sized" if decl == "tsz" else ""
        L += [f"trait Tr {{ {sig}{wh}; }}", f"impl Tr for S {{ {sig_s} {{ {body} }} }}"]
    if sh != "none":
        head = rty(w, "T").lstrip("&")
        lt = "'a, " if "&" in head else ""
        head = head.replace("&mut", "&'a mut")
        if sh == "st" or w not in ("deref", "recv", "hdl"):
            L += [f"trait Sh {{ fn m({SHADOW_SELF[sh]}) -> i64; }}",
                  f"impl<{lt}T: ?Sized> Sh for {head} {{ fn m({SHADOW_SELF[sh]}) -> i64 {{ 1 }} }}"]
        else:
            L.append(f"impl<T: ?Sized> {head.split('<')[0]}<T> {{ fn m({SHADOW_SELF[sh]}) -> i64 {{ 1 }} }}")
    pin_local = w == "pinm"
    pre = "let mut s0 = S { n: 5 }; " if pin_local else ""
    val = mk(w, "s0") if pin_local else mk(w)
    if w == "ptr":
        pre, val = "let s0 = S { n: 5 }; ", "&s0 as *const S"
    caller = "S" if decl == "inh" else "Tr"
    if site == "own":
        stm = f"{pre}let r = {val}; println!(\"{{}}\", r.m());"
    elif site == "ref":
        stm = f"{pre}let r = {val}; println!(\"{{}}\", (&r).m());"
    elif site == "boxed":
        stm = f"{pre}let r = Box::new({val}); println!(\"{{}}\", r.m());"
    elif site == "plain":
        stm = 'let r = S { n: 5 }; println!("{}", r.m());'
    elif site == "dyn":
        stm = WRAPS[w][2].replace("{v}", "S { n: 5 }") + ' println!("{}", d.m());'
    elif site == "gen":
        L.append(f"fn via<T: Tr>(r: {rty(w, 'T')}) -> i64 {{ r.m() }}")
        stm = f"{pre}println!(\"{{}}\", via({val}));"
    elif site == "path":
        stm = f"{pre}let r = {val}; println!(\"{{}}\", {caller}::m(r));"
    else:
        stm = f"{pre}let r = {val}; let a = r.m(); println!(\"{{}}\", a + r.m());"
    if ctx == "gfn":
        L.append(f"fn go<U>(u: U) {{ {stm} }}")
        stm = "go(0i64);"
    L.append(f'fn main() {{ {stm} println!("end"); }}')
    return "\n".join(L) + "\n"


RUST_HEADER = ("#![feature(arbitrary_self_types, derive_coerce_pointee)]\n#![allow(warnings)]\n"
               "use std::rc::Rc;\nuse std::sync::Arc;\nuse std::pin::Pin;\nuse std::ops::{Deref, Receiver};\n"
               "use std::marker::CoercePointee;\n")
# `#![feature]` precedes `package` (DIVERGENCES A5: accepted, ignored).
LOGOS_HEADER = ("#![feature(arbitrary_self_types, derive_coerce_pointee)]\npackage rcvx;\n"
                "use logos.mem.boxed; use logos.std.fmt; use logos.lang.rc; use logos.mem.sync;\n"
                "use logos.lang.pin; use logos.lang.ops; use logos.mem.collections.vec;\n")


def program(c):
    body = render(c)
    return RUST_HEADER + body, LOGOS_HEADER + body


# ── REFUSE TIER ─────────────────────────────────────────────────────────────
# One template per rule of ADR 0057 (its battery as01..as21); the code is written here by hand and
# checked against rustc on every run (GATE BROKEN otherwise).
_S = 'struct S { n: i64 }\nimpl Drop for S { fn drop(&mut self) { println!("drop {}", self.n); } }\n'
_BR = USER["R"] + "struct W<T: ?Sized> { v: Box<T> }\nimpl<T: ?Sized> Receiver for W<T> { type Target = T; }\n"
NEG = {  # name: (rustc code, items, main body)
    "e0307_vec": ("E0307", "impl S { fn m(self: Vec<Self>) -> i64 { 1 } }\n", 'println!("{}", S::m(vec![S { n: 5 }]));'),
    "e0307_other": ("E0307", USER["D"] + "impl S { fn m(self: D<i32>) -> i64 { 1 } }\n",
                    'println!("{}", S::m(D { v: Box::new(5i32) }));'),
    "e0801_tparam": ("E0801", USER["D"] + "impl S { fn m<P: Deref<Target = Self>>(self: P) -> i64 { 1 } }\n",
                     'println!("{}", S::m(D { v: Box::new(S { n: 5 }) }));'),
    "e0658_ptr": ("E0658", "impl S { fn m(self: *const Self) -> i64 { 1 } }\n",
                  'let s = S { n: 5 }; println!("{}", (&s as *const S).m());'),
    "e0053_mismatch": ("E0053", "trait Tr { fn m(self: Box<Self>) -> i64; }\nimpl Tr for S { fn m(self: Rc<Self>) -> i64 { 1 } }\n",
                       'println!("{}", Rc::new(S { n: 5 }).m());'),
    "e0034_byval": ("E0034", USER["R"] + "impl<T: ?Sized> R<T> { fn m(self) -> i64 { 1 } }\nimpl S { fn m(self: R<Self>) -> i64 { 2 } }\n",
                    'let r = R { v: Box::new(S { n: 5 }) }; println!("{}", r.m());'),
    "e0034_byref": ("E0034", USER["R"] + "impl<T: ?Sized> R<T> { fn m(self) -> i64 { 1 } }\nimpl S { fn m(self: &R<Self>) -> i64 { 2 } }\n",
                    'let r = R { v: Box::new(S { n: 5 }) }; println!("{}", r.m());'),
    "e0038_nodispatch": ("E0038", USER["R"] + "trait Tr { fn m(self: R<Self>) -> i64; }\nimpl Tr for S { fn m(self: R<Self>) -> i64 { 1 } }\n",
                         'let d: Box<dyn Tr> = Box::new(S { n: 5 }); println!("end");'),
    "e0038_refbox": ("E0038", "trait Tr { fn m(self: &Box<Self>) -> i64; }\nimpl Tr for S { fn m(self: &Box<Self>) -> i64 { 1 } }\n",
                     'let d: Box<dyn Tr> = Box::new(S { n: 5 }); println!("end");'),
    "e0382_twice": ("E0382", "trait Tr { fn m(self: Rc<Self>) -> i64; }\nimpl Tr for S { fn m(self: Rc<Self>) -> i64 { self.n } }\n",
                    'let d: Rc<dyn Tr> = Rc::new(S { n: 5 }); let a = d.m(); println!("{}", a + d.m());'),
    "e0507_borrow": ("E0507", "trait Tr { fn m(self: Box<Self>) -> i64; }\nimpl Tr for S { fn m(self: Box<Self>) -> i64 { self.n } }\n"
                     "fn f(b: &Box<dyn Tr>) -> i64 { b.m() }\n",
                     'let d: Box<dyn Tr> = Box::new(S { n: 5 }); println!("{}", f(&d));'),
    "e0599_second_step": ("E0599", _BR + "impl S { fn m(self: W<Self>) -> i64 { 1 } }\n",
                          'let r = R { v: Box::new(W { v: Box::new(S { n: 5 }) }) }; println!("{}", r.m());'),
    "e0599_plain": ("E0599", "impl S { fn m(self: Rc<Self>) -> i64 { 1 } }\n", 'let s = S { n: 5 }; println!("{}", s.m());'),
    "e0119_both": ("E0119", USER["D"] + "impl<T: ?Sized> Receiver for D<T> { type Target = T; }\n", 'println!("end");'),
}


def neg_programs():
    return {f"rcvneg_{n}": (RUST_HEADER + _S + it + "fn main() { " + b + " }\n",
                            LOGOS_HEADER + _S + it + "fn main() { " + b + " }\n") for n, (_, it, b) in NEG.items()}


def neg_codes_bad(results):
    bad = []
    for r in results:
        want, rs = NEG[r["name"][len("rcvneg_"):]][0], r["rust"]
        got = sorted(set(re.findall(r"^error\[(E\d{4})\]", rs.get("err", ""), re.M)))
        if rs["compiled"] or want not in got:
            bad.append(f"{r['name']}: expected {want}, rustc {'compiles' if rs['compiled'] else got}")
    return bad


# ── RUN (valgrind on dyn / twice cells that agree) ──────────────────────────
def check(task, workdir, keep):
    r = H.check_one(task, workdir, True)
    d = os.path.join(workdir, r["name"])
    if r["verdict"] == "AGREE" and r["name"].startswith("rcv_") and parse(r["name"])["site"] in ("dyn", "twice"):
        try:
            p = subprocess.run(["valgrind", "-q", "--error-exitcode=99", "--leak-check=full",
                                "--errors-for-leak-kinds=definite", os.path.join(d, "p.bin")],
                               capture_output=True, text=True, timeout=180, errors="replace")
            if p.returncode == 99:
                r["verdict"], r["logos"]["err"] = "VALGRIND", p.stderr[-2000:]
        except subprocess.TimeoutExpired:
            r["verdict"] = "VALGRIND"
    if not keep and r["verdict"] in H.GOOD:
        shutil.rmtree(d, ignore_errors=True)
    return r


def all_configs():
    out = []
    for vals in itertools.product(*(AXES[a] for a in AXIS_ORDER)):
        c = dict(zip(AXIS_ORDER, vals))
        if redundant(c) is None and infeasible(c) is None:
            out.append(c)
    return out


def tier_tasks(tier):
    if tier == "refuse":
        return [(n, rs, lg, "invalid") for n, (rs, lg) in sorted(neg_programs().items())]
    every = all_configs()
    cs = H.pairwise(every, order=AXIS_ORDER)[0] if tier == "smoke" else every
    return [(cid(c), *program(c), "mixed") for c in cs]


# ── CLASSES: the ADR 0057 row that closes a failure (labels ledger rows, never a verdict) ──
def need_row(c):
    w = c["wrap"]
    if w == "hdl":
        return "R4p"  # ADR 0055 D8 / R4p: #[derive_coerce_pointee]
    if w in INVALID:
        return "R2"   # D2 validity (a user `Receiver` cell is R3's or R4's since D1 landed)
    if w == "deref" or c["site"] == "boxed" or c["shadow"] != "none":
        return "R3"   # D3 Receiver steps and shadowing
    if c["site"] == "dyn":
        return "R1"   # D4 DispatchFromDyn
    return "R4"       # D5 receiver kinds by type


def cluster_of(r):
    n, v = r["name"], r["verdict"]
    if n.startswith("rcvneg_"):
        return {"E0307": "R2", "E0801": "R2", "E0658": "R2", "E0053": "R2", "E0119": "R2", "E0034": "R3",
                "E0038": "R1", "E0599": "R3"}.get(NEG[n[len("rcvneg_"):]][0], "R4")
    if v == "VALGRIND":
        return "VALGRIND"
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
        rs, lg = neg_programs()[a.emit] if a.emit.startswith("rcvneg_") else program(parse(a.emit))
        print("// ---- Rust\n" + rs + "\n// ---- Logos\n" + lg)
        return 0
    if a.count:
        every = all_configs()
        print(f"full {len(every)}; smoke {len(H.pairwise(every, order=AXIS_ORDER)[0])}; refuse {len(NEG)}")
        return 0
    tasks = tier_tasks(a.tier)
    if a.digest:
        return print(H.digest(tasks)) or 0
    if a.digest_file:
        want, got = open(a.digest_file).read().split()[0], H.digest(tasks)
        if want != got:
            print(f"FAIL: corpus digest {got} != committed {want} ({a.digest_file}).\n"
                  f"      Regenerate deliberately (rcvgen.py --tier {a.tier} --digest), re-measure,\n"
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
    workdir = a.workdir or tempfile.mkdtemp(prefix="rcvx_")
    os.makedirs(workdir, exist_ok=True)
    canary = H.check_one(("canary_" + cid(BASELINE), *program(BASELINE), "mixed"), workdir, False)
    if canary["verdict"] != "AGREE":
        print(f"GATE BROKEN: the canary {cid(BASELINE)} is {canary['verdict']}: {H.signature(canary)}")
        return 4
    print(f"# {ver}\n# {rver}\n# tier {a.tier}: {len(tasks)} programs, workdir {workdir}", flush=True)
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
        print(f"# refuse tier: rustc as written for all {len(NEG)} templates")
    bad = [r for r in results if r["verdict"] not in H.GOOD]
    counts = dict(Counter(r["verdict"] for r in results))
    print("# verdicts: " + ", ".join(f"{k} {v}" for k, v in sorted(counts.items())))
    print("# open failures by row: " + ", ".join(f"{k} {v}" for k, v in sorted(Counter(map(cluster_of, bad)).items())))
    clusters = {}
    for r in bad:
        clusters.setdefault((r["verdict"], H.signature(r)), []).append(r["name"])
    for (v, s), names in sorted(clusters.items(), key=lambda kv: -len(kv[1]))[:40]:
        print(f"{len(names):5d}  {v:10s} {s}\n       e.g. {sorted(names, key=len)[0]}")
    if a.json:
        json.dump({"logosc": ver, "rustc": rver, "counts": counts, "results": results}, open(a.json, "w"), indent=1)
    if a.write_ledger:
        with open(a.write_ledger, "a") as f:
            for r in sorted(bad, key=lambda r: (cluster_of(r), r["name"])):
                f.write(f"{r['name']} {r['verdict']} {cluster_of(r)}\n")
    if a.ledger:
        rows = {k: v for k, v in H.read_ledger(a.ledger).items() if k.startswith("rcv")}
        all_names = {t[0] for t in tier_tasks("full")} | {t[0] for t in tier_tasks("refuse")}
        drift = H.ledger_check(results, rows, {t[0] for t in tasks}, all_names, cluster=cluster_of)
        for d in drift:
            print(d)
        if drift:
            print(f"FAIL: {len(drift)} line(s) of drift from {a.ledger}")
            return 1
        print(f"OK: every failure of tier {a.tier} is a ledger row and every row of it still fails as recorded")
        return 0
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
