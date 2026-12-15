#!/usr/bin/env python3
"""tests/probe_exhaustive — a generator for method-probe programs, checked against rustc.

One MODEL renders one text; the Rust program and its Logos twin differ only in
the header. rustc 1.98.1 `--edition 2024` is the oracle: its stdout and exit
code, or its refusal, are the expected answer. The harness (running both
compilers, verdicts, digest, ledger drift) is tests/dyn_exhaustive/dyngen.py's.

See README.md for the axes, the tiers and the verdicts.
"""
import argparse
import itertools
import json
import os
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.path.dirname(HERE), "dyn_exhaustive"))
import dyngen as H  # noqa: E402  (LOGOSC / LOGOS_LIB_DIR / RUSTC are read there)

# ── AXES ────────────────────────────────────────────────────────────────────
# recv: the receiver's type around the bound type X, outermost layer first:
#   r = `&_`, m = `&mut _`, b = `Box<_>`; `v` = X itself. Up to 3 layers.
LAYERS = "rmb"
RECVS = ["v"] + ["".join(p) for n in (1, 2, 3) for p in itertools.product(LAYERS, repeat=n)]
# impl: which forwarding impls exist beside `impl Tr for S` (subset of r/m/b).
IMPLS = ["none"] + ["".join(p) for n in (1, 2, 3) for p in itertools.combinations(LAYERS, n)]
AXES = {
    "recv": RECVS,
    "impl": IMPLS,
    "src": ["gen", "proj", "conc", "field"],  # T param, `G::A` projection, S, a generic struct's field
    "selfk": ["ref", "mut", "val"],           # `&self`, `&mut self`, `self`
}
AXIS_ORDER = list(AXES)
BASELINE = {"recv": "r", "impl": "none", "src": "gen", "selfk": "ref"}

# S has a printing Drop: it is move-only in both languages (Logos makes a
# Drop-free all-Copy struct Copy, DIVERGENCES A16), and a double or missing
# drop is a wrong stdout.
# Each impl answers with a digit, so stdout is the call path: the base impl
# returns 5, a forwarding impl `10 * inner + tag` (r 1, m 2, b 3) when it can
# delegate, else its tag alone (`&mut self` through `&U`, `self` through a
# reference: delegating would be the refusal the refuse tier owns).
TAG = {"r": 1, "m": 2, "b": 3}
SELF = {"ref": "&self", "mut": "&mut self", "val": "self"}


def cid(c):
    return "_".join(c[a] for a in AXIS_ORDER)


def shape_ty(recv, x, lt=False):
    if recv == "v":
        return x
    t = x
    for l in reversed(recv):
        a = "&'a " if lt else "&"
        t = {"r": f"{a}{t}", "m": f"{a}mut {t}", "b": f"Box<{t}>"}[l]
    return t


def shape_arg(recv, x):
    if recv == "v":
        return x
    e = x
    for l in reversed(recv):
        e = {"r": f"&{e}", "m": f"&mut {e}", "b": f"Box::new({e})"}[l]
    return e


def fwd_impl(l, selfk):
    sized = "" if selfk == "val" else " + ?Sized"
    head = {"r": "&U", "m": "&mut U", "b": "Box<U>"}[l]
    can = l == "b" or (selfk == "ref") or (selfk == "mut" and l == "m")
    inner = "(*self)" if selfk == "val" else "(**self)"
    body = f"10 * {inner}.get() + {TAG[l]}" if can else f"{TAG[l]}"
    return f"impl<U: Tr{sized}> Tr for {head} {{ fn get({SELF[selfk]}) -> i64 {{ {body} }} }}"


def render(c):
    recv, impl, src, selfk = c["recv"], c["impl"], c["src"], c["selfk"]
    L = [f"trait Tr {{ fn get({SELF[selfk]}) -> i64; }}",
         "struct S { n: i64 }",
         'impl Drop for S { fn drop(&mut self) { println!("drop {}", self.n); } }',
         f"impl Tr for S {{ fn get({SELF[selfk]}) -> i64 {{ self.n }} }}"]
    if impl != "none":
        L += [fwd_impl(l, selfk) for l in impl]
    mt = "mut " if selfk == "mut" else ""
    call = "via"
    if src == "gen":
        L.append(f"fn via<T: Tr>({mt}t: {shape_ty(recv, 'T')}) -> i64 {{ t.get() }}")
    elif src == "proj":
        L += ["trait Has { type A: Tr; }", "struct H;", "impl Has for H { type A = S; }",
              f"fn via<G: Has>({mt}t: {shape_ty(recv, 'G::A')}) -> i64 {{ t.get() }}"]
        call = "via::<H>"
    elif src == "conc":
        L.append(f"fn via({mt}t: {shape_ty(recv, 'S')}) -> i64 {{ t.get() }}")
    else:
        lt = "r" in recv or "m" in recv
        gp, ga = ("<'a, T: Tr>", "<'a, T>") if lt else ("<T: Tr>", "<T>")
        recvw = "self" if selfk == "val" else "&mut self"
        L += [f"struct W{gp} {{ t: {shape_ty(recv, 'T', lt)} }}",
              f"impl{gp} W{ga} {{ fn call({recvw}) -> i64 {{ self.t.get() }} }}",
              f"fn via<T: Tr>(t: {shape_ty(recv, 'T')}) -> i64 {{ let mut w = W {{ t: t }}; w.call() }}"]
    L.append(f"fn main() {{ let mut s = S {{ n: 5 }}; let v: i64 = {call}({shape_arg(recv, 's')}); "
             'println!("{}", v); }')
    return "\n".join(L) + "\n"


RUST_HEADER = "#![allow(warnings)]\n"
LOGOS_HEADER = "package probex;\nuse logos.std.fmt; use logos.mem.boxed;\n"


def program(c):
    body = render(c)
    return RUST_HEADER + body, LOGOS_HEADER + body


# ── REFUSAL FAMILY ──────────────────────────────────────────────────────────
# One template per Rust rule of the method probe; rustc's refusal is checked
# at run time (GEN_ACCEPTED_BY_RUSTC otherwise).
_TR = "trait Tr { fn get(&self) -> i64; }\nstruct S { n: i64 }\nimpl Tr for S { fn get(&self) -> i64 { self.n } }\n"
_MAIN = 'fn main() { let mut s = S { n: 5 }; println!("{}", f(&s)); }\n'


def refusal_programs():
    ab = ("trait A { fn get(&self) -> i64; }\ntrait B { fn get(&self) -> i64; }\nstruct S { n: i64 }\n"
          "impl A for S { fn get(&self) -> i64 { 1 } }\nimpl B for S { fn get(&self) -> i64 { 2 } }\n")
    mtr = "trait Tr { fn get(&mut self) -> i64; }\nstruct S { n: i64 }\nimpl Tr for S { fn get(&mut self) -> i64 { self.n } }\n"
    vtr = ("trait Tr { fn get(self) -> i64; }\nstruct S { n: i64 }\nimpl Tr for S { fn get(self) -> i64 { self.n } }\n"
           "impl Drop for S { fn drop(&mut self) {} }\n")  # move-only: not A16's auto-Copy
    fwd_b = "trait B {}\nimpl<U: B + ?Sized> Tr for &U { fn get(&self) -> i64 { 1 } }\n"
    return {
        # E0034: two traits' methods at the same probe step
        "ambiguous_two_traits": ab + 'fn main() { let s = S { n: 5 }; println!("{}", s.get()); }\n',
        "ambiguous_two_bounds": ab + "fn f<T: A + B>(t: &T) -> i64 { t.get() }\n" + _MAIN,
        # E0599: no bound, no method
        "unbounded_param": _TR + "fn f<T>(t: &T) -> i64 { t.get() }\n" + _MAIN,
        # E0599: the only candidate's where-clause is unproven, for a param and for a projection
        "fwd_bound_unproven_param": _TR.replace("impl Tr for S { fn get(&self) -> i64 { self.n } }\n", "") + fwd_b
            + "fn f<T>(t: &T) -> i64 { t.get() }\n" + _MAIN,
        "fwd_bound_unproven_proj": _TR + fwd_b + "trait Has { type A; }\nstruct H;\nimpl Has for H { type A = S; }\n"
            "fn f<G: Has>(t: &G::A) -> i64 { t.get() }\n"
            'fn main() { let s = S { n: 5 }; println!("{}", f::<H>(&s)); }\n',
        # E0596: `&mut self` through a shared reference / an immutable binding
        "mut_self_through_ref": mtr + "fn f<T: Tr>(t: &T) -> i64 { t.get() }\n" + _MAIN,
        "mut_self_immutable_binding": mtr + 'fn main() { let s = S { n: 5 }; println!("{}", s.get()); }\n',
        # E0507: `self` out of a borrow (param, field behind &mut self)
        "val_self_out_of_ref": vtr + "fn f<T: Tr>(t: &T) -> i64 { t.get() }\n" + _MAIN,
        "val_self_out_of_field": vtr + "struct W<T> { t: T }\nimpl<T: Tr> W<T> { fn call(&mut self) -> i64 { self.t.get() } }\n"
            'fn main() { let mut w = W { t: S { n: 5 } }; println!("{}", w.call()); }\n',
        # E0382: `self` consumed twice
        "val_self_use_after_move": vtr + 'fn main() { let s = S { n: 5 }; let a = s.get(); println!("{}", a + s.get()); }\n',
        # E0119: a forwarding impl overlaps a concrete one
        "conflicting_fwd_impls": _TR + "impl<U: Tr + ?Sized> Tr for &U { fn get(&self) -> i64 { 1 } }\n"
            "impl Tr for &S { fn get(&self) -> i64 { 2 } }\n" + 'fn main() { let s = S { n: 5 }; println!("{}", (&s).get()); }\n',
        # E0592: bound-discriminated inherent duplicates
        "inherent_dup_by_bound": "trait A {}\ntrait B {}\nstruct W<T> { t: T }\n"
            "impl<T: A> W<T> { fn get(&self) -> i64 { 1 } }\nimpl<T: B> W<T> { fn get(&self) -> i64 { 2 } }\n"
            "struct S;\nimpl A for S {}\n" + 'fn main() { let w = W { t: S }; println!("{}", w.get()); }\n',
    }


# ── TIERS ───────────────────────────────────────────────────────────────────
def all_configs():
    return [dict(zip(AXIS_ORDER, vals)) for vals in itertools.product(*(AXES[a] for a in AXIS_ORDER))]


def tier_configs(tier):
    every = all_configs()
    return H.pairwise(every, order=AXIS_ORDER)[0] if tier == "smoke" else every


def tier_tasks(tier):
    if tier == "refuse":
        return [(f"neg_{k}", RUST_HEADER + v, LOGOS_HEADER + v, "invalid")
                for k, v in sorted(refusal_programs().items())]
    return [(cid(c), *program(c), "mixed") for c in tier_configs(tier)]


# A failing program's root-cause cluster (README "Open clusters"). Labels
# ledger rows; never decides a verdict. First match wins.
CLUSTER_RULES = [
    ("P01", lambda r: r["verdict"] == "ADMITS" and "E0507" in r["rust"].get("err", "")),
    ("P02", lambda r: r["verdict"] == "REFUSES" and "cannot move out of" in r["logos"].get("err", "")),
]


def cluster_of(r):
    return next((cl for cl, f in CLUSTER_RULES if f(r)), "UNCLASSIFIED")


# ── MAIN ────────────────────────────────────────────────────────────────────
def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--tier", choices=["smoke", "full", "refuse"], default="smoke")
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 8)
    ap.add_argument("--workdir", default=None)
    ap.add_argument("--json", default=None)
    ap.add_argument("--keep", action="store_true")
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--emit", default=None, help="print both texts of one config id and exit")
    ap.add_argument("--digest", action="store_true")
    ap.add_argument("--digest-file", default=None)
    ap.add_argument("--ledger", default=None)
    ap.add_argument("--write-ledger", default=None)
    a = ap.parse_args()
    if a.emit:
        rs, lg = program(dict(zip(AXIS_ORDER, a.emit.split("_"))))
        print("// ---- Rust\n" + rs + "\n// ---- Logos\n" + lg)
        return 0
    tasks = tier_tasks(a.tier)
    if a.digest:
        print(H.digest(tasks))
        return 0
    if a.digest_file:
        want, got = open(a.digest_file).read().split()[0], H.digest(tasks)
        if want != got:
            print(f"FAIL: corpus digest {got} != committed {want} ({a.digest_file}).\n"
                  f"      Regenerate deliberately (probegen.py --tier {a.tier} --digest), re-measure,\n"
                  f"      and rewrite this tier's ledger rows.")
            return 1
        print(f"# corpus digest {got} matches")
    if a.list:
        print("\n".join(t[0] for t in tasks))
        return 0
    ver = subprocess.run([H.LOGOSC, "--version"], capture_output=True, text=True).stdout.strip()
    rver = subprocess.run([H.RUSTC, "--version"], capture_output=True, text=True).stdout.strip()
    workdir = a.workdir or tempfile.mkdtemp(prefix="probex_")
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
    counts = {}
    for r in results:
        counts[r["verdict"]] = counts.get(r["verdict"], 0) + 1
    print("# verdicts: " + ", ".join(f"{k} {v}" for k, v in sorted(counts.items())))
    clusters = {}
    for r in results:
        if r["verdict"] not in H.GOOD:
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
