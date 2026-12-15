#!/usr/bin/env python3
"""tests/dyn_exhaustive — a generator for trait-object programs, checked against rustc.

One MODEL produces both texts: the Rust program and its Logos twin differ only
in the header (package + `use` lines) and in two path spellings. rustc 1.98.1
`--edition 2024` compiles and runs the Rust text; its stdout and exit code are
the expected answer. Nothing is written by hand.

See README.md for the axes, the tiers, the verdicts and how to read a run.
"""
import argparse
import hashlib
import itertools
import json
import os
import random
import re
import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
LOGOSC = os.path.abspath(os.environ.get("LOGOSC") or os.path.join(REPO, "build", "bin", "logosc"))
LIBDIR = os.path.abspath(os.environ.get("LOGOS_LIB_DIR") or os.path.join(os.path.dirname(os.path.dirname(LOGOSC)), "lib", "logos"))
if "LOGOS_LIB_DIR" in os.environ:  # logosc reads it too, from the program's directory
    os.environ["LOGOS_LIB_DIR"] = LIBDIR
RUSTC = os.environ.get("RUSTC") or "/home/logos/.cargo/bin/rustc"

# ── AXES ────────────────────────────────────────────────────────────────────
AXES = {
    "handle": ["box", "ref", "mut", "rc", "arc"],
    "pos":    ["local", "field", "vec", "array", "option", "tuple", "enum"],
    "mark":   ["none", "send", "sync", "sendsync"],
    "trait":  ["plain", "default", "super", "sizedwhere", "generic", "assoc",
               "display", "debug", "fn", "fnmut", "fnonce", "iter"],
    "impl":   ["drop", "string", "zst", "generic", "align16", "fnitem", "fnptr", "cl0", "clref", "clstr"],
    "origin": ["let", "lit", "arg", "ret", "as", "genfn"],
    "op":     ["call", "gcall", "fwd", "move", "dropexp", "replace", "take",
               "reassign", "matchopt", "closure", "iter", "clone", "upcast", "temp",
               "weak", "raw", "size"],
}
AXIS_ORDER = list(AXES)
# The value a minimiser reduces each axis toward: the simplest program.
BASELINE = {"handle": "box", "pos": "local", "mark": "none", "trait": "plain",
            "impl": "drop", "origin": "let", "op": "call"}

USER_TRAITS = {"plain", "default", "super", "sizedwhere", "generic", "assoc", "display", "debug"}
CLOSURES = {"fn", "fnmut", "fnonce"}
FN_VALUES = {"fnitem", "fnptr"}  # implementors of the Fn traits that are not closures
# ADR 0053 R1: closure implementors of their own kind: capture-free, one `i64`
# by reference, a printing-drop `S { s: String, n }` by `move`. Kept out of the
# pre-R1 corpus (tier_configs), which stays byte-identical.
NEW_IMPLS = {"cl0", "clref", "clstr"}


def infeasible(c):
    """Why `c` is not a valid Rust program by construction, or None.
    Every rule is a Rust rule, named; nothing here is about Logos."""
    h, p, t, o, op = c["handle"], c["pos"], c["trait"], c["origin"], c["op"]
    if t in ("fnmut", "iter") and h not in ("box", "mut"):
        return "FnMut/Iterator::next need &mut access: no &dyn/Rc/Arc"
    if t == "fnonce" and h != "box":
        return "only Box<dyn FnOnce> can be called"
    if o == "lit" and p == "local":
        return "lit origin needs an aggregate literal (== let at local)"
    if o == "ret" and h in ("ref", "mut") and t in CLOSURES:
        return "a closure type cannot be named in a non-generic fn"
    if op == "gcall" and t == "fnonce":
        return "FnOnce + ?Sized cannot be called through &F"
    if op == "fwd" and t == "fn" and h in ("rc", "arc", "mut"):
        return "Rc<dyn Fn> and &&mut dyn Fn do not implement Fn"
    if op == "clone" and h not in ("rc", "arc", "ref"):
        return "Box<dyn>/&mut dyn are not Clone"
    if op == "upcast" and t != "super":
        return "upcast needs a supertrait"
    if c["impl"] in FN_VALUES | NEW_IMPLS and t not in CLOSURES:
        return "a fn value implements no user trait (none is written for it)"
    if c["impl"] == "clref" and h in ("box", "rc", "arc"):
        return "Box/Rc/Arc<dyn Fn*> is + 'static: a closure borrowing a local is not (E0597)"
    if op == "weak" and h not in ("rc", "arc"):
        return "Weak exists for Rc and Arc only"
    if op == "raw" and t == "fnonce":
        return "FnOnce cannot be called through a raw pointer (moves out of *r)"
    return None


def cid(c):
    return "_".join(c[a] for a in AXIS_ORDER)


# ── RENDERING ───────────────────────────────────────────────────────────────
class R:
    """Renders one configuration to Rust-syntax text (the Logos twin is a
    mechanical rewrite of it, see `to_logos`)."""

    def __init__(self, c):
        self.c = c
        self.h, self.p, self.m, self.t, self.i, self.o, self.op = (c[a] for a in AXIS_ORDER)
        self.items = []      # top-level items
        self.helpers = set()

    # types
    def marks(self):
        return {"none": "", "send": " + Send", "sync": " + Sync", "sendsync": " + Send + Sync"}[self.m]

    def core(self, base="Tr"):
        t = self.t
        if base != "Tr":
            return base
        return {"generic": "Tr<i64>", "assoc": "Tr<Out = i64>", "fn": "Fn(i64) -> i64",
                "fnmut": "FnMut(i64) -> i64", "fnonce": "FnOnce(i64) -> i64",
                "iter": "Iterator<Item = i64>"}.get(t, "Tr")

    def dyn(self, base="Tr"):
        return "dyn " + self.core(base) + self.marks()

    def ht(self, lt=None, base="Tr"):
        d = self.dyn(base)
        paren = "(" + d + ")" if (self.m != "none") else d
        l = ("'" + lt + " ") if lt else ""
        return {"box": f"Box<{d}>", "rc": f"Rc<{d}>", "arc": f"Arc<{d}>",
                "ref": f"&{l}{paren}", "mut": f"&{l}mut {paren}"}[self.h]

    def lt_param(self):
        return "<'a>" if self.h in ("ref", "mut") else ""

    def htf(self):
        return self.ht("a") if self.h in ("ref", "mut") else self.ht()

    def st(self):
        return "S<u8>" if self.i == "generic" else "S"

    def bound(self, extra_static):
        b = self.core() + self.marks()
        if extra_static:
            b += " + 'static"
        return b

    # concrete values
    def conc(self, k):
        i = self.i
        if i == "drop":
            return f"S {{ n: {k} }}"
        if i in ("string", "clstr"):
            return f"S {{ s: String::from(\"ab\"), n: {k} }}"
        if i == "zst":
            return "S"
        if i == "align16":
            return f"S {{ n: {k}, w: 0u128 }}"
        return f"S {{ v: 0u8, n: {k} }}"

    def clo(self, cap):
        t = self.t
        if t == "fn":
            return f"move |x: i64| -> i64 {{ return x + {cap}.k(); }}"
        if t == "fnmut":
            return f"move |x: i64| -> i64 {{ {cap}.inc(); return x + {cap}.k(); }}"
        return f"move |x: i64| -> i64 {{ let c = {cap}; return x + c.k(); }}"

    def obj(self, k):
        """(pre-statements, expression) of the concrete implementor value k."""
        if self.i == "fnitem":
            return [], f"f{k}"
        if self.i == "fnptr":
            return [], f"(f{k} as fn(i64) -> i64)"
        if self.i == "cl0":
            return [], f"|x: i64| -> i64 {{ return x + {k}; }}"
        if self.i == "clref":
            return [f"let cap{k}: i64 = {k} * 10 + 3;"], f"|x: i64| -> i64 {{ return x + cap{k}; }}"
        if self.t in CLOSURES:
            return [f"let mut cap{k} = {self.conc(k)};"], self.clo(f"cap{k}")
        return [], self.conc(k)

    def hconc(self, k):
        """(pre, expr): a CONCRETE handle (not yet coerced) to object k."""
        if self.h in ("ref", "mut"):
            amp = "&" if self.h == "ref" else "&mut "
            return [], f"{amp}o{k}"
        pre, e = self.obj(k)
        ctor = {"box": "Box::new", "rc": "Rc::new", "arc": "Arc::new"}[self.h]
        return pre, f"{ctor}({e})"

    def referents(self, ks):
        out = []
        if self.h in ("ref", "mut"):
            for k in ks:
                pre, e = self.obj(k)
                out += pre + [f"let mut o{k} = {e};"]
        return out

    def hval(self, k):
        """(pre, expr) of an expression of type HT for object k, built by ORIGIN."""
        o, HT = self.o, self.ht()
        if o == "let":
            pre, e = self.hconc(k)
            return pre + [f"let h{k}: {HT} = {e};"], f"h{k}"
        if o == "lit":
            return self.hconc(k)
        if o == "arg":
            self.helpers.add("pass")
            pre, e = self.hconc(k)
            return pre, f"pass({e})"
        if o == "ret":
            self.helpers.add("make")
            if self.h == "ref":
                return [], f"make(&o{k})"
            if self.h == "mut":
                return [], f"make(&mut o{k})"
            return [], f"make({k})"
        if o == "as":
            pre, e = self.hconc(k)
            return pre, f"{e} as {HT}"
        if o == "genfn":
            self.helpers.add("mk")
            if self.h == "ref":
                return [], f"mk(&o{k})"
            if self.h == "mut":
                return [], f"mk(&mut o{k})"
            pre, e = self.obj(k)
            return pre, f"mk({e})"
        raise ValueError(o)

    # calls
    def has_bump(self):
        return self.t in USER_TRAITS

    def mutable(self):
        return self.h in ("box", "mut")

    def call(self, e, tag):
        t = self.t
        if t in ("plain", "generic", "assoc", "sizedwhere"):
            return f'println!("{tag} {{}}", {e}.get());'
        if t == "default":
            return f'println!("{tag} {{}} {{}}", {e}.get(), {e}.twice());'
        if t == "super":
            return f'println!("{tag} {{}} {{}}", {e}.base(), {e}.get());'
        if t == "display":
            return f'println!("{tag} {{}} {{}}", {e}, {e}.get());'
        if t == "debug":
            return f'println!("{tag} {{:?}} {{}}", {e}, {e}.get());'
        if t in CLOSURES:
            return f'println!("{tag} {{}}", ({e})(3));'
        if t == "iter":
            self.helpers.add("show")
            return f'println!("{tag} {{}}", show({e}.next()));'
        raise ValueError(t)

    def bump(self, e):
        if self.has_bump():
            return [f"{e}.bump();"]
        if self.t in ("fnmut", "iter"):
            return [self.call(e, "bump")]
        return []

    # positions
    def build(self):
        """Statements that build the container; objects 1 (and 2 for vec/array)."""
        p, HT = self.p, self.ht()
        ks = [1, 2] if p in ("vec", "array") else [1]
        pre, es = [], []
        for k in ks:
            pr, e = self.hval(k)
            pre += pr
            es.append(e)
        if p == "local":
            return pre + [f"let mut h: {HT} = {es[0]};"]
        if p == "field":
            self.items.append(f"struct W{self.lt_param()} {{ h: {self.htf()}, tag: i64 }}")
            return pre + [f"let mut w = W {{ h: {es[0]}, tag: 0 }};"]
        if p == "vec":
            return pre + [f"let mut v: Vec<{HT}> = vec![{es[0]}, {es[1]}];"]
        if p == "array":
            return pre + [f"let mut a: [{HT}; 2] = [{es[0]}, {es[1]}];"]
        if p == "option":
            return pre + [f"let mut o: Option<{HT}> = Some({es[0]});"]
        if p == "tuple":
            return pre + [f"let mut t: (i64, {HT}) = (0, {es[0]});"]
        if p == "enum":
            self.items.append(f"enum E{self.lt_param()} {{ A({self.htf()}), B(i64) }}")
            return pre + [f"let mut e = E::A({es[0]});"]
        raise ValueError(p)

    def place(self):
        """(open, place, close): a mutable place of type HT inside the container."""
        p = self.p
        simple = {"local": "h", "field": "w.h", "vec": "v[0]", "array": "a[0]", "tuple": "t.1"}
        if p in simple:
            return [], simple[p], []
        if p == "option":
            return ["if let Some(p) = &mut o {"], "(*p)", ["}"]
        return ["if let E::A(p) = &mut e {"], "(*p)", ["}"]

    def takeout(self):
        """Statements moving the handle out of the container into `mut x`."""
        p = self.p
        if p == "local":
            return ["let mut x = h;"]
        if p == "field":
            return ["let mut x = w.h;"]
        if p == "vec":
            return ["let mut x = v.remove(0);"]
        if p == "array":
            return ["let [x0, x2] = a;", "let mut x = x0;"]
        if p == "option":
            return ["let mut x = o.unwrap();"]
        if p == "tuple":
            return ["let mut x = t.1;"]
        return ["let mut x = match e { E::A(q) => q, E::B(_) => return, };"]

    # operations
    def op_lines(self):
        op, t = self.op, self.t
        once = t == "fnonce"
        po, P, pc = self.place()
        L = []
        if op == "call":
            if once:
                return self.takeout() + [self.call("x", "call")]
            L = po + [self.call(P, "call")]
            if self.mutable():
                L += self.bump(P) + [self.call(P, "after")]
            return L + pc
        if op == "gcall":
            self.helpers.add("g")
            amp = "&mut *" if t in ("fnmut", "iter") else "&*"
            return po + [f"g({amp}{P});"] + pc
        if op == "fwd":
            self.helpers.add("g2")
            if t in USER_TRAITS:
                self.helpers.add("fwdimpl")
                return po + [f"g2(&{P});", self.call(P, "direct")] + pc
            if t == "fn":
                return po + [f"g2(&{P});"] + pc
            if t in ("fnmut", "iter"):
                return po + [f"g2(&mut {P});"] + pc
            return self.takeout() + ["g2(x);"]
        if op == "move":
            return self.takeout() + ["let mut y = x;", self.call("y", "moved")]
        if op == "dropexp":
            return self.takeout() + ["drop(x);", 'println!("dropped");']
        if op == "replace":
            pre, e5 = self.hval(5)
            L = po + pre + [f"let mut old = std::mem::replace(&mut {P}, {e5});",
                            self.call("old", "old")]
            if not once:
                L.append(self.call(P, "new"))
            return L + pc
        if op == "reassign":
            pre, e5 = self.hval(5)
            # `(*p) = v` skips the old value's drop for EVERY Drop type (not
            # dyn-specific; README "found on the way"), so the assignment is
            # spelled `*p = v`; reads keep the parentheses a method call needs.
            PA = "*p" if P == "(*p)" else P
            L = po + pre + [f"{PA} = {e5};", 'println!("reassigned");']
            if not once:
                L.append(self.call(P, "new"))
            return L + pc
        if op == "take":
            HT = self.ht()
            if self.p == "option":
                L = ["let got = o.take();"]
                name = "o"
            else:
                L = self.takeout() + [f"let mut oo: Option<{HT}> = Some(x);", "let got = oo.take();"]
                name = "oo"
            return L + ["match got { Some(mut q) => { " + self.call("q", "took") +
                        ' } None => { println!("none"); } }',
                        f'println!("is_none {{}}", {name}.is_none());']
        if op == "matchopt":
            HT = self.ht()
            if self.p == "option":
                L, name = [], "o"
            else:
                L, name = self.takeout() + [f"let mut o2: Option<{HT}> = Some(x);"], "o2"
            if not once:
                L.append(f"match &mut {name} {{ Some(q) => {{ " + self.call("(*q)", "ref") + " } None => {} }")
            L.append(f"match {name} {{ Some(mut q) => {{ " + self.call("q", "val") +
                     ' } None => { println!("none"); } }')
            return L
        if op == "closure":
            HT = self.ht()
            # `&mut` is not Copy: returning the capture itself would make an
            # FnMut closure leak a reference to its own state (rustc refuses);
            # moving it into a local first makes the closure FnOnce.
            ret = "let y = x; return y;" if self.h == "mut" else "return x;"
            return self.takeout() + [f"let c = move || -> {HT} {{ {ret} }};",
                                     "let mut y = c();", self.call("y", "clo")]
        if op == "iter":
            HT = self.ht()
            if self.p == "vec":
                L, V = [], "v"
            elif self.p == "array":
                L, V = [], "a"
            else:
                L, V = self.takeout() + [f"let mut vv: Vec<{HT}> = vec![x];"], "vv"
            # `&mut dyn Fn` is not Fn: through `&&mut` it cannot be called.
            needs_mut = t in ("fnmut", "iter") or (t == "fn" and self.h == "mut")
            if self.mutable() and (self.has_bump() or needs_mut):
                L.append(f"for p in {V}.iter_mut() {{ " + " ".join(self.bump("p")) + " }")
            if not once and not needs_mut:
                L.append(f"for p in {V}.iter() {{ " + self.call("p", "it") + " }")
            L.append(f"for mut p in {V} {{ " + self.call("p", "own") + " }")
            return L
        if op == "temp":
            # A method call on a TEMPORARY handle: it is dropped at the end of
            # the statement, before "after temp".
            self.helpers.add("pass")
            t = self.t
            e = "pass(x)"
            if t == "display":
                st = f'println!("temp {{}}", {e});'
            elif t == "debug":
                st = f'println!("temp {{:?}}", {e});'
            elif t == "super":
                st = f'println!("temp {{}}", {e}.base());'
            else:  # every other shape's call names the receiver once
                st = self.call(e, "temp") if t not in ("default",) else f'println!("temp {{}}", {e}.twice());'
            return self.takeout() + [st, 'println!("after temp");']
        if op == "clone":
            return po + [f"let c2 = {P}.clone();", self.call("c2", "clone"), "drop(c2);"] + pc
        if op == "upcast":
            B = self.ht(base="Base")
            if self.h in ("box", "mut"):
                return self.takeout() + [f"let u: {B} = x;", 'println!("up {}", u.base());']
            if self.h == "ref":
                return po + [f"let u: {B} = {P};", 'println!("up {}", u.base());'] + pc
            return po + [f"let u: {B} = {P}.clone();", 'println!("up {}", u.base());'] + pc
        if op == "weak":  # downgrade, upgrade while alive, upgrade after the last strong drop
            K = "Rc" if self.h == "rc" else "Arc"
            up = "match w.upgrade() { Some(u) => { " + self.call("u", "up") + ' } None => { println!("gone"); } }'
            return self.takeout() + [f"let w = {K}::downgrade(&x);",
                                     f'println!("counts {{}} {{}}", {K}::strong_count(&x), {K}::weak_count(&x));',
                                     up, "drop(x);", up]
        if op == "raw":  # a raw pointer to the object, called in `unsafe`
            ptr, amp = ("*mut", "&mut *") if t in ("fnmut", "iter") else ("*const", "&*")
            return po + [f"let r: {ptr} ({self.dyn()}) = {amp}{P};",
                         "unsafe { " + self.call(f"({amp}r)", "raw") + " }"] + pc
        if op == "size":  # the handle's size and its Option's (the null niche)
            HT = self.ht()
            L = [f'println!("size {{}} {{}}", std::mem::size_of::<{HT}>(), std::mem::size_of::<Option<{HT}>>());']
            return po + L + ([] if once else [self.call(P, "sz")]) + pc
        raise ValueError(op)

    # items
    def trait_items(self):
        t, I = self.t, []
        gm = "fn get(&self) -> i64;\n    fn bump(&mut self);"
        if t == "plain":
            I.append(f"trait Tr {{\n    {gm}\n}}")
        elif t == "default":
            I.append(f"trait Tr {{\n    {gm}\n    fn twice(&self) -> i64 {{ return self.get() * 2; }}\n}}")
        elif t == "super":
            I.append("trait Base { fn base(&self) -> i64; }")
            I.append(f"trait Tr: Base {{\n    {gm}\n}}")
        elif t == "sizedwhere":
            I.append(f"trait Tr {{\n    {gm}\n    fn consume(self) -> i64 where Self: Sized {{ return self.get() + 9000; }}\n}}")
        elif t == "generic":
            I.append("trait Tr<U> {\n    fn get(&self) -> U;\n    fn bump(&mut self);\n}")
        elif t == "assoc":
            I.append("trait Tr {\n    type Out;\n    fn get(&self) -> Self::Out;\n    fn bump(&mut self);\n}")
        elif t == "display":
            I.append(f"trait Tr: Display {{\n    {gm}\n}}")
        elif t == "debug":
            I.append(f"trait Tr: Debug {{\n    {gm}\n}}")
        return I

    def impl_items(self):
        i, t = self.i, self.t
        G = "impl<T>" if i == "generic" else "impl"
        S = "S<T>" if i == "generic" else "S"
        I = []
        if i in FN_VALUES:  # the implementors are fn items, one per object
            return [f'fn f{k}(x: i64) -> i64 {{ println!("f{k}"); return x + {k}; }}' for k in (1, 2, 5, 70)]
        if i in ("cl0", "clref"):  # the implementors are closure literals: nothing to declare
            return []
        if i == "drop":
            I.append("struct S { n: i64 }")
        elif i == "align16":
            I.append("struct S { n: i64, w: u128 }")
        elif i in ("string", "clstr"):
            I.append("struct S { s: String, n: i64 }")
        elif i == "zst":
            I.append("struct S;")
        else:
            I.append("struct S<T> { v: T, n: i64 }")
        if i == "zst":
            I.append('impl S {\n    fn k(&self) -> i64 { return 7; }\n    fn inc(&mut self) { println!("inc zst"); }\n}')
        else:
            kv = {"string": "self.n + self.s.len() as i64", "clstr": "self.n + self.s.len() as i64", "align16": "self.n + self.w as i64"}.get(i, "self.n")
            I.append(f"{G} {S} {{\n    fn k(&self) -> i64 {{ return {kv}; }}\n    fn inc(&mut self) {{ self.n = self.n + 1; }}\n}}")
        if i in ("drop", "generic", "align16", "clstr"):
            I.append(f'{G} Drop for {S} {{ fn drop(&mut self) {{ println!("drop S{{}}", self.n); }} }}')
        if t in USER_TRAITS:
            body = "fn get(&self) -> i64 { return self.k(); }\n    fn bump(&mut self) { self.inc(); }"
            tr = "Tr<i64>" if t == "generic" else "Tr"
            assoc = "type Out = i64;\n    " if t == "assoc" else ""
            I.append(f"{G} {tr} for {S} {{\n    {assoc}{body}\n}}")
            if t == "super":
                I.append(f"{G} Base for {S} {{ fn base(&self) -> i64 {{ return self.k() + 500; }} }}")
            if t == "display":
                I.append(f'{G} Display for {S} {{ fn fmt(&self, f: &mut Formatter) -> Result<(), Error> {{ return write!(f, "S{{}}", self.k()); }} }}')
            if t == "debug":
                I.append(f'{G} Debug for {S} {{ fn fmt(&self, f: &mut Formatter) -> Result<(), Error> {{ return write!(f, "D{{}}", self.k()); }} }}')
        if t == "iter":
            I.append(f"{G} Iterator for {S} {{\n    type Item = i64;\n    fn next(&mut self) -> Option<i64> {{ self.inc(); let v = self.k(); if v % 10 < 4 {{ return Some(v); }} return None; }}\n}}")
        return I

    def helper_items(self):
        I, HT, h, t = [], self.ht(), self.h, self.t
        if "pass" in self.helpers:
            I.append(f"fn pass(h: {HT}) -> {HT} {{ return h; }}")
        if "make" in self.helpers:
            if h == "ref":
                I.append(f"fn make(s: &{self.st()}) -> {HT} {{ return s; }}")
            elif h == "mut":
                I.append(f"fn make(s: &mut {self.st()}) -> {HT} {{ return s; }}")
            else:
                ctor = {"box": "Box::new", "rc": "Rc::new", "arc": "Arc::new"}[h]
                conc = self.conc("n")
                if self.i in FN_VALUES or self.i == "cl0":
                    _, fv = self.obj(70)
                    I.append(f"fn make(n: i64) -> {HT} {{ return {ctor}({fv}); }}")
                elif t in CLOSURES:
                    I.append(f"fn make(n: i64) -> {HT} {{ let mut cap = {conc}; return {ctor}({self.clo('cap')}); }}")
                else:
                    I.append(f"fn make(n: i64) -> {HT} {{ return {ctor}({conc}); }}")
        if "mk" in self.helpers:
            P = "F" if t in CLOSURES else "T"
            if h in ("ref", "mut"):
                amp = "&" if h == "ref" else "&mut "
                I.append(f"fn mk<{P}: {self.bound(False)}>(t: {amp}{P}) -> {HT} {{ return t; }}")
            else:
                ctor = {"box": "Box::new", "rc": "Rc::new", "arc": "Arc::new"}[h]
                I.append(f"fn mk<{P}: {self.bound(True)}>(t: {P}) -> {HT} {{ return {ctor}(t); }}")
        if "g" in self.helpers:
            if t in ("fn",):
                I.append("fn g<F: Fn(i64) -> i64 + ?Sized>(t: &F) { " + self.call("t", "g") + " }")
            elif t == "fnmut":
                I.append("fn g<F: FnMut(i64) -> i64 + ?Sized>(t: &mut F) { " + self.call("t", "g") + " }")
            elif t == "iter":
                I.append("fn g<I: Iterator<Item = i64> + ?Sized>(t: &mut I) { " + self.call("t", "g") + " }")
            else:
                I.append(f"fn g<T: {self.core()} + ?Sized>(t: &T) {{ " + self.call("t", "g") + " }")
        if "g2" in self.helpers:
            if t in USER_TRAITS:
                I.append(f"fn g2<T: {self.core()}>(t: &T) {{ " + self.call("t", "g2") + " }")
            elif t == "fn":
                I.append("fn g2<F: Fn(i64) -> i64>(t: F) { " + self.call("t", "g2") + " }")
            elif t == "fnmut":
                I.append("fn g2<F: FnMut(i64) -> i64>(mut t: F) { " + self.call("t", "g2") + " }")
            elif t == "fnonce":
                I.append("fn g2<F: FnOnce(i64) -> i64>(t: F) { " + self.call("t", "g2") + " }")
            elif t == "iter":
                I.append("fn g2<I: Iterator<Item = i64>>(mut t: I) { " + self.call("t", "g2") + " }")
        if "fwdimpl" in self.helpers:
            form = {"box": "Box<T>", "rc": "Rc<T>", "arc": "Arc<T>", "ref": "&'a T", "mut": "&'a mut T"}[h]
            lt = "'a, " if h in ("ref", "mut") else ""
            core = self.core()
            fwd_bump = "(**self).bump();" if h in ("box", "mut") else 'println!("fwd bump");'
            assoc = "type Out = i64;\n    " if t == "assoc" else ""
            I.append(f"impl<{lt}T: {core} + ?Sized> {'Tr<i64>' if t == 'generic' else 'Tr'} for {form} {{\n"
                     f"    {assoc}fn get(&self) -> i64 {{ return (**self).get() + 1000; }}\n"
                     f"    fn bump(&mut self) {{ {fwd_bump} }}\n}}")
            if t == "super":
                I.append(f"impl<{lt}T: Base + ?Sized> Base for {form} {{ fn base(&self) -> i64 {{ return (**self).base() + 2000; }} }}")
        if "show" in self.helpers:  # last: the helpers above may ask for it
            I.append("fn show(o: Option<i64>) -> i64 { match o { Some(v) => { return v; } None => { return -1; } } }")
        return I

    def render(self):
        body = []
        if self.t == "sizedwhere":
            body.append(f"let cv = {self.conc(9)};")
            body.append('println!("consume {}", cv.consume());')
        ks = [1, 2, 5] if self.h in ("ref", "mut") else []
        inner = self.referents(ks) + self.build() + self.op_lines() + ['println!("scope end");']
        body.append("{")
        body += ["    " + s for s in inner]
        body.append("}")
        body.append('println!("end");')
        items = self.trait_items() + self.impl_items() + self.items + self.helper_items()
        return "\n".join(items) + "\nfn main() {\n" + "\n".join("    " + s for s in body) + "\n}\n"


RUST_HEADER = ("#![allow(warnings)]\nuse std::rc::Rc;\nuse std::sync::Arc;\n"
               "use std::fmt::{Display, Debug, Formatter, Error};\n")
LOGOS_HEADER = ("package dynx;\nuse logos.mem.boxed; use logos.std.fmt; use logos.mem.collections.vec;\n"
                "use logos.lang.rc; use logos.mem.sync; use logos.lang.mem; use logos.mem.string;\n"
                "use logos.lang.option; use logos.lang.iter;\n")


def to_rust(body):
    return RUST_HEADER + body


def to_logos(body):
    # The two spellings that differ; everything else is shared text.
    # `logos.lang.mem::replace(..)` is the qualified spelling, but a static
    # call in ITS argument list fails to resolve ("call to undefined static
    # method 'Box::new'", any type, not dyn-specific: see README "found on the
    # way"). The bare name, imported by `use logos.lang.mem`, has no such
    # defect, so it keeps the dyn census about dyn.
    return LOGOS_HEADER + body.replace("std::mem::replace(", "replace(").replace("std::mem::size_of::<", "size_of::<")


def program(c):
    body = R(c).render()
    return to_rust(body), to_logos(body)


# ── COVERING ARRAYS ─────────────────────────────────────────────────────────
def all_feasible():
    out = []
    for vals in itertools.product(*(AXES[a] for a in AXIS_ORDER)):
        c = dict(zip(AXIS_ORDER, vals))
        if infeasible(c) is None:
            out.append(c)
    return out


def pairs_of(c, order=None):
    ks = order or AXIS_ORDER
    return {(ks[i], c[ks[i]], ks[j], c[ks[j]]) for i in range(len(ks)) for j in range(i + 1, len(ks))}


def pairwise(feasible, seed=1, order=None):
    """Greedy all-pairs over the FEASIBLE set: every value pair that occurs in
    at least one feasible program occurs in at least one chosen program.
    Deterministic for a seed."""
    rnd = random.Random(seed)
    uncovered = set()
    for c in feasible:
        uncovered |= pairs_of(c, order)
    total = len(uncovered)
    chosen = []
    pool = feasible[:]
    while uncovered:
        best, best_n = None, -1
        for c in rnd.sample(pool, min(3000, len(pool))):
            n = len(pairs_of(c, order) & uncovered)
            if n > best_n:
                best, best_n = c, n
        if best_n <= 0:
            # pick any program covering some remaining pair
            want = next(iter(uncovered))
            best = next(c for c in pool if want in pairs_of(c, order))
        chosen.append(best)
        uncovered -= pairs_of(best, order)
    return chosen, total


def tier_configs(tier):
    every = all_feasible()
    feas = [c for c in every if c["impl"] not in NEW_IMPLS]  # the pre-R1 corpus, unchanged
    new = [c for c in every if c["impl"] in NEW_IMPLS]
    pw, _ = pairwise(feas)
    pwn, _ = pairwise(new)
    if tier == "smoke":
        return pw + pwn
    rnd = random.Random(20261107)
    seen = {cid(c) for c in pw}
    extra = [c for c in rnd.sample(feas, 2500) if cid(c) not in seen][:1600]
    seen |= {cid(c) for c in pwn}
    extra_n = [c for c in random.Random(20261113).sample(new, 800) if cid(c) not in seen][:400]
    return pw + extra + pwn + extra_n


# ── REFUSAL FAMILY ──────────────────────────────────────────────────────────
def refusal_programs():
    """Programs rustc REFUSES, from one small template per Rust rule. Each is
    verified to be refused by rustc at run time (a generator that wrote a
    valid program here would be caught, not trusted)."""
    progs = {}
    base = ("trait Tr { fn get(&self) -> i64; fn bump(&mut self); "
            "fn consume(self) -> i64 where Self: Sized { return 1; } }\n"
            "trait Other { fn o(&self) -> i64; }\n"
            "struct S { n: i64 }\n"
            # A Drop impl keeps S from being auto-Copy (a Logos divergence),
            # so a move of S is a move in both languages.
            "impl Drop for S { fn drop(&mut self) {} }\n"
            "impl Tr for S { fn get(&self) -> i64 { return self.n; } fn bump(&mut self) { self.n = self.n + 1; } }\n"
            "fn need_send<T: Send>(t: T) {}\nfn need_sync<T: Sync>(t: T) {}\n")
    HT = {"box": "Box<dyn Tr{m}>", "ref": "&(dyn Tr{m})", "mut": "&mut (dyn Tr{m})",
          "rc": "Rc<dyn Tr{m}>", "arc": "Arc<dyn Tr{m}>"}
    MK = {"box": "Box::new(S {{ n: 1 }})", "ref": "&s", "mut": "&mut s",
          "rc": "Rc::new(S {{ n: 1 }})", "arc": "Arc::new(S {{ n: 1 }})"}
    MS = {"none": "", "send": " + Send", "sync": " + Sync", "sendsync": " + Send + Sync"}

    def add(name, body):
        progs[name] = base + "fn main() {\n    let mut s = S { n: 1 };\n" + body + "\n}\n"

    for h in HT:
        for m, ms in MS.items():
            ht = HT[h].format(m=ms)
            mk = MK[h].format()
            decl = f"    let mut x: {ht} = {mk};\n"
            # Self: Sized method through the object
            if m == "none":
                add(f"sized_method_{h}", decl + "    let r = x.consume();")
                add(f"use_after_move_{h}", decl + "    let y = x;\n    let z = x;" if h != "ref" else decl + "    drop(s);\n    x.get();")
                add(f"clone_object_{h}", decl + "    let y = x.clone();" if h in ("box", "mut") else decl + "    let y: Box<dyn Tr> = Box::new(*x);")
                add(f"wrong_trait_{h}", decl + "    x.o();")
                if h in ("ref", "rc", "arc"):
                    add(f"mut_method_shared_{h}", decl + "    x.bump();")
                if h != "ref":  # &dyn is Copy: indexing copies it
                    add(f"move_out_{h}", f"    let v: Vec<{ht}> = vec![{mk}];\n    let y = v[0];")
                add(f"unsized_local_{h}", decl + "    let y = *x;")
            # Send / Sync
            sends = (h == "box" and "send" in m) or (h == "mut" and "send" in m) or \
                    (h == "ref" and "sync" in m) or (h == "arc" and m == "sendsync")
            syncs = (h in ("box", "mut", "ref") and "sync" in m) or (h == "arc" and m == "sendsync")
            if not sends:
                add(f"not_send_{h}_{m}", decl + "    need_send(x);")
            if not syncs:
                add(f"not_sync_{h}_{m}", decl + "    need_sync(x);")
    # coercion refusals
    add("unsize_non_impl_box", "    let b: Box<dyn Tr> = Box::new(5i64);")
    add("unsize_non_impl_ref", "    let n = 5i64;\n    let b: &dyn Tr = &n;")
    add("unsize_wrong_trait", "    let b: Box<dyn Tr> = Box::new(S { n: 1 });\n    let c: Box<dyn Other> = b;")
    add("drop_mark", "    let b: Box<dyn Tr + Send> = Box::new(S { n: 1 });\n    let c: Box<dyn Tr> = b;\n    let d: Box<dyn Tr + Send> = c;")
    add("ref_to_owned", "    let b: &dyn Tr = &s;\n    let c: Box<dyn Tr> = b;")
    add("borrow_outlives", "    let r: &dyn Tr;\n    { let t = S { n: 2 }; r = &t; }\n    r.get();")
    add("move_while_borrowed", "    let r: &dyn Tr = &s;\n    let m = s;\n    r.get();")
    add("two_mut_borrows", "    let a: &mut dyn Tr = &mut s;\n    let b: &mut dyn Tr = &mut s;\n    a.bump();\n    b.bump();")
    add("not_object_safe_generic", "    let b: Box<dyn NG> = Box::new(S { n: 1 });")
    add("not_object_safe_self", "    let b: Box<dyn NS> = Box::new(S { n: 1 });")
    add("assoc_mismatch", "    let b: Box<dyn As<Out = bool>> = Box::new(S { n: 1 });")
    add("assoc_unspecified", "    let b: Box<dyn As> = Box::new(S { n: 1 });")
    add("closure_escapes_mut_ref", "    let x: &mut dyn Tr = &mut s;\n    let mut c = move || -> &mut dyn Tr { return x; };\n    let mut y = c();\n    y.bump();")
    add("fn_bound_through_ref_mut", "    let f = move |x: i64| -> i64 { return x; };\n    let mut g = f;\n    let h: &mut dyn Fn(i64) -> i64 = &mut g;\n    need_fn(&h);")
    add("fnmut_through_ref", "    let mut k = 0i64;\n    let f = move |x: i64| -> i64 { k = k + 1; return x + k; };\n    let r: &dyn FnMut(i64) -> i64 = &f;\n    r(1);")
    add("fnonce_through_ref", "    let f = move |x: i64| -> i64 { return x; };\n    let r: &dyn FnOnce(i64) -> i64 = &f;\n    r(1);")
    add("fnonce_twice", "    let t = S { n: 1 };\n    let f: Box<dyn FnOnce(i64) -> i64> = Box::new(move |x: i64| -> i64 { let c = t; return x + c.n; });\n    f(1);\n    f(2);")
    add("fn_from_fnmut", "    let mut k = 0i64;\n    let f: Box<dyn Fn(i64) -> i64> = Box::new(move |x: i64| -> i64 { k = k + 1; return x + k; });")
    add("rc_fnmut_call", "    let mut k = 0i64;\n    let f: Rc<dyn FnMut(i64) -> i64> = Rc::new(move |x: i64| -> i64 { k = k + 1; return x + k; });\n    f(1);")
    add("ref_dyn_meets_trait", "    let r: &dyn Tr = &s;\n    need_tr(r);")
    add("box_dyn_meets_trait", "    let b: Box<dyn Tr> = Box::new(S { n: 1 });\n    need_tr(b);")
    add("downcast_assign", "    let b: Box<dyn Tr> = Box::new(S { n: 1 });\n    let c: Box<S> = b;")
    add("deref_move_box", "    let b: Box<dyn Tr> = Box::new(S { n: 1 });\n    let r = &b;\n    let c: Box<dyn Tr> = *r;")
    extra = ("trait NG { fn g<T>(&self, t: T); }\nimpl NG for S { fn g<T>(&self, t: T) {} }\n"
             "trait NS { fn me(&self) -> Self; }\nimpl NS for S { fn me(&self) -> Self { return S { n: self.n }; } }\n"
             "trait As { type Out; fn a(&self) -> Self::Out; }\nimpl As for S { type Out = i64; fn a(&self) -> i64 { return 1; } }\n"
             "fn need_tr<T: Tr>(t: T) {}\nfn need_fn<F: Fn(i64) -> i64>(f: F) {}\n")
    return {k: extra + v for k, v in progs.items()}


# ── RUNNING ─────────────────────────────────────────────────────────────────
def sh(cmd, timeout=180, cwd=None):
    try:
        p = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout, cwd=cwd,
                           errors="replace")
        return p.returncode, p.stdout, p.stderr
    except subprocess.TimeoutExpired as e:
        return "TIMEOUT", (e.stdout or b"").decode("utf8", "replace") if isinstance(e.stdout, bytes) else (e.stdout or ""), ""


def archives():
    return sorted(os.path.join(LIBDIR, a) for a in os.listdir(LIBDIR) if a.endswith(".a"))


# ── RUSTC ORACLE CACHE ──────────────────────────────────────────────────────
# rustc's answer for a program is a function of the rustc build, the runner and
# the program text; a gate used to re-ask it for every unchanged program on every
# run. Keyed by all of them (`rustc -vV`, the runner's own source, RUSTC_BOOTSTRAP,
# the text). LOGOS_RUSTC_CACHE=<dir> moves the store, =off bypasses it. Only a
# final answer is stored: a run that timed out or died on a signal, and a refusal
# that is not a rustc diagnostic (linker, resources, rustc ICE), are re-asked.
RUST_CACHE = os.environ.get("LOGOS_RUSTC_CACHE") or os.path.join(
    os.environ.get("XDG_CACHE_HOME") or os.path.expanduser("~/.cache"), "logos", "rustc-oracle")
RUST_TRANSIENT = re.compile(r"linking with|could not exec|internal compiler error|panicked at|"
                            r"Resource temporarily|No space left|Cannot allocate|failed to (?:spawn|run|write)")
_rustc_id = []


def cached_rust(fn):
    import inspect
    tag = hashlib.sha256(inspect.getsource(fn).encode()).hexdigest()

    def run(d, src):
        if RUST_CACHE == "off":
            return fn(d, src)
        if not _rustc_id:
            _rustc_id.append(subprocess.run([RUSTC, "-vV"], capture_output=True, text=True).stdout)
        key = hashlib.sha256(json.dumps([_rustc_id[0], tag, os.environ.get("RUSTC_BOOTSTRAP", ""), src],
                                        sort_keys=True).encode()).hexdigest()
        path = os.path.join(RUST_CACHE, key[:2], key + ".json")
        try:
            hit = json.load(open(path))
            for name, text in ({"p.rs": src} if isinstance(src, str) else src).items():  # kept for reading
                os.makedirs(os.path.dirname(os.path.join(d, name)), exist_ok=True)
                open(os.path.join(d, name), "w").write(text)
            return {k: v.replace("\0D\0", d) if isinstance(v, str) else v for k, v in hit.items()}
        except (OSError, ValueError):
            pass
        r = fn(d, src)
        final = (isinstance(r.get("rc"), int) and r["rc"] >= 0) if r["compiled"] else \
            ("error" in r["err"] and not RUST_TRANSIENT.search(r["err"]))
        if final:
            try:
                os.makedirs(os.path.dirname(path), exist_ok=True)
                tmp = f"{path}.{os.getpid()}.{id(r)}"
                with open(tmp, "w") as f:
                    json.dump({k: v.replace(d, "\0D\0") if isinstance(v, str) else v for k, v in r.items()}, f)
                os.replace(tmp, path)
            except OSError:
                pass
        return r
    return run


@cached_rust
def run_rust(d, src):
    path = os.path.join(d, "p.rs")
    open(path, "w").write(src)
    rc, out, err = sh([RUSTC, "--edition", "2024", "-A", "warnings", "-C", "opt-level=0",
                       "-C", "debuginfo=0", path, "-o", os.path.join(d, "p.rsbin")], cwd=d)
    if rc != 0:
        return {"compiled": False, "err": err[-3000:]}
    rc, out, err = sh([os.path.join(d, "p.rsbin")], timeout=20)
    return {"compiled": True, "rc": rc, "out": out}


# A refusal is a sema diagnostic. Anything from the backend (an MLIR verifier
# failure, an `internal:` line, a signal) is an ICE whatever its exit code.
ICE_PAT = re.compile(r"internal compiler error|\bICE\b|Assertion .* failed|LLVM ERROR|"
                     r"Segmentation fault|Aborted|terminate called|UNREACHABLE|stack dump|"
                     r"'llvm\.|'func\.|'builtin\.|op operand|mlir_gen: internal|internal:", re.I)


def run_logos(d, src):
    path = os.path.join(d, "p.logos")
    open(path, "w").write(src)
    obj = os.path.join(d, "p.o")
    rc, out, err = sh([LOGOSC, path, "-o", obj], cwd=d)
    msg = (out + err)[-6000:]
    if rc != 0 or not os.path.exists(obj):
        ice = rc == "TIMEOUT" or (isinstance(rc, int) and (rc < 0 or rc >= 128)) or bool(ICE_PAT.search(msg))
        return {"compiled": False, "ice": ice, "rc": rc, "err": msg}
    binp = os.path.join(d, "p.bin")
    lrc, _, lerr = sh(["cc", obj, "-Wl,--start-group", *archives(), "-Wl,--end-group",
                       "-lpthread", "-lm", "-lstdc++", "-Wl,--gc-sections",
                       "-Wl,--allow-multiple-definition", "-o", binp])
    if lrc != 0:
        return {"compiled": False, "ice": True, "rc": "LINK", "err": "LINK_FAIL\n" + lerr[-3000:]}
    rc, out, err = sh([binp], timeout=20)
    return {"compiled": True, "rc": rc, "out": out, "stderr": err[-2000:]}


# Failures of the TOOLCHAIN, not of the program: a half-rebuilt build/ (archives
# on different digests, a stdlib package not found). Such a run measures nothing.
TOOLCHAIN_PAT = re.compile(r"was built against another version|invalid metadata files|"
                           r"cannot find package 'logos\.|whose archive is not on the search path")


def canary(workdir):
    """The simplest program must agree, or the run is about the toolchain."""
    c = dict(BASELINE)
    rs, lg = program(c)
    r = check_one(("canary_" + cid(c), rs, lg, "valid"), workdir, False)
    if r["verdict"] != "AGREE":
        print(f"GATE BROKEN: the canary {cid(c)} is {r['verdict']}, not AGREE: "
              f"{signature(r) or r['logos'].get('err', '')[-300:]}")
        return False
    return True


def verdict_valid(rs, lg):
    if not rs["compiled"]:
        if lg["compiled"]:
            return "GEN_INVALID_LOGOS_ADMITS"
        return "GEN_INVALID"
    if not lg["compiled"]:
        return "ICE" if lg["ice"] else "REFUSES"
    if lg["rc"] != rs["rc"]:
        if lg["rc"] == "TIMEOUT" or (isinstance(lg["rc"], int) and (lg["rc"] < 0 or lg["rc"] >= 128)):
            return "CRASH"
    if lg["out"] == rs["out"] and lg["rc"] == rs["rc"]:
        return "AGREE"
    return "DIFFERS"


def check_one(task, workdir, keep):
    name, rsrc, lsrc, kind = task
    d = os.path.join(workdir, name)
    os.makedirs(d, exist_ok=True)
    rs = run_rust(d, rsrc)
    lg = run_logos(d, lsrc)
    if kind == "mixed":  # the axis product holds programs rustc refuses: its verdict picks the kind
        kind = "valid" if rs["compiled"] else "invalid"
    if kind == "valid":
        v = verdict_valid(rs, lg)
    else:
        if rs["compiled"]:
            v = "GEN_ACCEPTED_BY_RUSTC"
        elif lg["compiled"]:
            v = "ADMITS"
        elif lg["ice"]:
            v = "ICE"
        else:
            v = "BOTH_REFUSE"
    res = {"name": name, "kind": kind, "verdict": v, "rust": rs, "logos": lg}
    if not keep and v in ("AGREE", "BOTH_REFUSE"):
        shutil.rmtree(d, ignore_errors=True)
    return res


def signature(r):
    """A clustering key: the first error line with paths and numbers blanked."""
    lg = r["logos"]
    if r["verdict"] in ("REFUSES", "ICE"):
        lines = [l for l in lg["err"].splitlines() if re.search(r"error|ICE|internal|Assert|LINK", l, re.I)
                 and "was built with" not in l]
        s = lines[0] if lines else lg["err"].strip().splitlines()[-1:] and lg["err"].strip().splitlines()[-1]
        s = re.sub(r"/\S+", "<p>", s or "")
        s = re.sub(r"\b\d+\b", "N", s)
        s = re.sub(r"'S<u8>'|'S'", "'S'", s)
        return s[:200]
    if r["verdict"] == "CRASH":
        return f"crash rc={lg['rc']}"
    if r["verdict"] == "DIFFERS":
        a = r["rust"]["out"].splitlines()
        b = lg["out"].splitlines()
        for x, y in itertools.zip_longest(a, b, fillvalue="<none>"):
            if x != y:
                return re.sub(r"\d+", "N", f"want {x!r} got {y!r}")
        return f"rc want {r['rust']['rc']} got {lg['rc']}"
    return ""


# ── CLUSTERS ────────────────────────────────────────────────────────────────
# A failing program's ROOT-CAUSE cluster, named as in CENSUS.md / ADR 0047. The
# rules read the verdict, the signature and the axis values; the first match
# wins. They label ledger rows; they never decide a verdict.
def _ax(n, i):
    parts = n.split("_")
    return parts[i] if len(parts) == len(AXIS_ORDER) else ""


CLUSTER_RULES = [
    # ADR 0052 (the W-rows of its Problem section; the step that closes each).
    ("F5", lambda r, s, n: _ax(n, 4) in FN_VALUES or
                           (_ax(n, 6) == "size" and _ax(n, 3) in CLOSURES and _ax(n, 0) in ("box", "rc", "arc"))),
    ("N7", lambda r, s, n: _ax(n, 6) == "size" and s.startswith("want 'size")),
    ("W13", lambda r, s, n: "type mismatch — expected *const" in s or "type mismatch — expected *mut" in s),
    ("W1", lambda r, s, n: _ax(n, 4) == "align16" and _ax(n, 0) in ("rc", "arc")),
    ("R01", lambda r, s, n: "requires `T:" in s),
    ("R02", lambda r, s, n: "expression-as-callee" in s or "call to undefined function" in s),
    ("R03", lambda r, s, n: "llvm.intr.memcpy" in s),
    ("R04", lambda r, s, n: r["verdict"] == "DIFFERS" and s.startswith("want 'direct")),
    ("R05", lambda r, s, n: r["verdict"] == "DIFFERS" and n.endswith("_temp")),
    ("R06", lambda r, s, n: "casting" in s and "E0606" in s),
    ("R07", lambda r, s, n: "fn mk" in s and "mismatch" in s),
    ("R08", lambda r, s, n: "Arc" in s and ("doesn't implement" in s or "missing impl" in s)),
    ("R09", lambda r, s, n: "required by parameter 'T'" in s),
    ("R10", lambda r, s, n: "let 'o': type mismatch" in s),
    ("R11", lambda r, s, n: "array literal: element" in s),
    ("R12", lambda r, s, n: "E0392" in s),
    ("R13", lambda r, s, n: "syntax error" in s),
    ("R14", lambda r, s, n: "behind a `&` reference" in s),
    ("R15", lambda r, s, n: r["verdict"] == "CRASH" and n.endswith("_fwd")),
    ("R16", lambda r, s, n: r["verdict"] == "CRASH" and _ax(n, 0) in ("rc", "arc") and _ax(n, 3) in ("fn", "fnmut")),
    ("R17", lambda r, s, n: _ax(n, 0) in ("ref", "mut") and _ax(n, 3) in ("fn", "fnmut") and r["verdict"] in ("DIFFERS", "CRASH")),
    ("R18", lambda r, s, n: "unsupported cast" in s),
    ("R19", lambda r, s, n: "no method named" in s and "found for type" in s),
]
# The refuse tier: one cluster per template family (CENSUS.md, "admits").
REFUSE_CLUSTERS = [
    ("A01", ("use_after_move_mut", "move_out_mut", "clone_object_mut")),
    ("A02", ("not_object_safe_self", "not_object_safe_generic")),
    ("A03", ("unsized_local_rc", "unsized_local_arc", "clone_object_rc", "clone_object_arc", "clone_object_ref")),
    ("A04", ("assoc_unspecified",)),
    ("A05", ("fnonce_through_ref",)),
    ("A06", ("fn_bound_through_ref_mut",)),
    ("A07", ("closure_escapes_mut_ref",)),
]


def cluster_of(r):
    n = r["name"]
    if r["kind"] == "invalid":
        base = n[len("neg_"):]
        for cl, names in REFUSE_CLUSTERS:
            if base in names:
                return cl
        return "UNCLASSIFIED"
    s = signature(r)
    for cl, f in CLUSTER_RULES:
        if f(r, s, n):
            return cl
    return "UNCLASSIFIED"


GOOD = ("AGREE", "BOTH_REFUSE")


def tier_tasks(tier):
    if tier == "refuse":
        return [(f"neg_{k}", to_rust(v), to_logos(v), "invalid") for k, v in sorted(refusal_programs().items())]
    out = []
    for c in tier_configs(tier):
        rs, lg = program(c)
        out.append((cid(c), rs, lg, "valid"))
    return out


def digest(tasks):
    h = hashlib.sha256()
    for name, rs, lg, kind in sorted(tasks):
        for part in (name, kind, rs, lg):
            h.update(part.encode())
            h.update(b"\0")
    return h.hexdigest()


def read_ledger(path):
    rows = {}
    for ln in open(path):
        ln = ln.split("#", 1)[0].strip()
        if not ln:
            continue
        f = ln.split()
        if len(f) != 3:
            raise SystemExit(f"GATE BROKEN: malformed ledger line (want '<program> <verdict> <cluster>'): {ln}")
        rows[f[0]] = (f[1], f[2])
    return rows


def ledger_check(results, rows, tier_names, all_names, cluster=None):
    """Three directions, as tests/exhaustive's refusal ledger: a failure the
    ledger does not list is NEW; a listed program of this tier that now agrees
    CLOSED (delete its row in the same commit); a row naming no program of any
    tier asserts nothing. A listed failure whose verdict changed is red too:
    a REFUSES that became a CRASH is a measurement, not the same row."""
    cluster = cluster or cluster_of
    bad = []
    for r in results:
        n, v = r["name"], r["verdict"]
        if v in GOOD:
            if n in rows:
                bad.append(f"CLOSED  {n} (ledger: {rows[n][0]} {rows[n][1]}) now {v}: delete its row")
        elif n not in rows:
            bad.append(f"NEW     {n} {v} {cluster(r)}  {signature(r)[:140]}")
        elif rows[n][0] != v:
            bad.append(f"CHANGED {n} ledger {rows[n][0]} now {v} {cluster(r)}  {signature(r)[:120]}")
    for n in rows:
        if n not in all_names:
            bad.append(f"ORPHAN  {n}: names no program of any tier")
        elif n in tier_names and not any(r["name"] == n for r in results):
            bad.append(f"UNSEEN  {n}: listed, not run")
    return bad


# ── MINIMISER ───────────────────────────────────────────────────────────────
_MEMO = {}
_SEQ = itertools.count()


def minimize(c, workdir, verdict, sig):
    """Reduce each axis toward BASELINE (then toward any simpler value) while
    the program still fails with the same verdict and signature. Works on the
    MODEL, not the text, so every step is a program the generator could emit."""
    def same(cc):
        if infeasible(cc):
            return False
        k = cid(cc)
        if k not in _MEMO:
            rs, lg = program(cc)
            r = check_one((f"{k}_min{next(_SEQ)}", rs, lg, "valid"), workdir, False)
            _MEMO[k] = (r["verdict"], signature(r))
        return _MEMO[k] == (verdict, sig)
    cur = dict(c)
    changed = True
    while changed:
        changed = False
        for ax in AXIS_ORDER:
            if cur[ax] == BASELINE[ax]:
                continue
            for v in [BASELINE[ax]] + [x for x in AXES[ax] if x not in (BASELINE[ax], cur[ax])]:
                cc = dict(cur, **{ax: v})
                if AXES[ax].index(v) >= AXES[ax].index(cur[ax]) and v != BASELINE[ax]:
                    continue  # only move toward the front of the axis
                if same(cc):
                    cur = cc
                    changed = True
                    break
    return cur


def minimize_report(path, workdir, jobs, per_cluster):
    d = json.load(open(path))
    clusters = {}
    for r in d["results"]:
        if r["kind"] != "valid" or r["verdict"] in ("AGREE", "GEN_INVALID", "GEN_INVALID_LOGOS_ADMITS"):
            continue
        clusters.setdefault((r["verdict"], signature(r)), []).append(r["name"])
    jobsl = []
    for key, names in clusters.items():
        for n in sorted(names, key=len)[:per_cluster]:
            jobsl.append((key, n))

    def go(j):
        (v, sg), n = j
        c = dict(zip(AXIS_ORDER, n.split("_")))
        m = minimize(c, workdir, v, sg)
        return {"verdict": v, "sig": sg, "size": len(clusters[(v, sg)]), "from": n, "min": cid(m)}
    with ThreadPoolExecutor(jobs) as ex:
        out = list(ex.map(go, jobsl))
    for o in sorted(out, key=lambda o: -o["size"]):
        print(f"{o['size']:5d} {o['verdict']:8s} {o['min']:55s} <- {o['from']}\n      {o['sig'][:160]}")
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--tier", choices=["smoke", "full", "refuse"], default="smoke")
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 8)
    ap.add_argument("--workdir", default=None)
    ap.add_argument("--json", default=None)
    ap.add_argument("--keep", action="store_true", help="keep agreeing programs on disk")
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--only", action="append", default=[], help="config id (axis values joined by _)")
    ap.add_argument("--emit", default=None, help="print the Rust/Logos text of one config id and exit")
    ap.add_argument("--stats", action="store_true", help="covering statistics only")
    ap.add_argument("--minimize", default=None, help="a --json result file: minimise each failure cluster")
    ap.add_argument("--per-cluster", type=int, default=1)
    ap.add_argument("--digest", action="store_true", help="print the tier's corpus digest and exit")
    ap.add_argument("--digest-file", default=None, help="the committed digest; a mismatch stops the run")
    ap.add_argument("--ledger", default=None, help="the failure ledger; the run is red on any drift from it")
    ap.add_argument("--write-ledger", default=None, help="write this tier's failures as ledger rows to the file")
    a = ap.parse_args()
    if a.minimize:
        wd = a.workdir or tempfile.mkdtemp(prefix="dynx_min_")
        out = minimize_report(a.minimize, wd, a.jobs, a.per_cluster)
        if a.json:
            json.dump(out, open(a.json, "w"), indent=1)
        return 0

    if a.emit:
        c = dict(zip(AXIS_ORDER, a.emit.split("_")))
        rs, lg = program(c)
        print("// ---- Rust\n" + rs + "\n// ---- Logos\n" + lg)
        return 0
    if a.stats:
        feas = all_feasible()
        pw, total = pairwise(feas)
        print(f"product {len(list(itertools.product(*AXES.values())))}, feasible {len(feas)}, "
              f"feasible value pairs {total}, pairwise programs {len(pw)}")
        return 0

    tasks = tier_tasks(a.tier)
    if a.digest:
        print(digest(tasks))
        return 0
    if a.digest_file:
        want = open(a.digest_file).read().split()[0]
        got = digest(tasks)
        if want != got:
            print(f"FAIL: corpus digest {got} != committed {want} ({a.digest_file}).\n"
                  f"      The generator no longer produces the corpus the ledger was measured on.\n"
                  f"      Regenerate deliberately: dyngen.py --tier {a.tier} --digest > {a.digest_file},\n"
                  f"      re-measure, and rewrite the ledger rows of this tier.")
            return 1
        print(f"# corpus digest {got} matches")
    if a.only:
        if a.tier == "refuse":
            tasks = [t for t in tasks if t[0] in a.only]
        else:
            tasks = []
            for o in a.only:
                c = dict(zip(AXIS_ORDER, o.split("_")))
                rs, lg = program(c)
                tasks.append((cid(c), rs, lg, "valid"))
    if a.list:
        for t in tasks:
            print(t[0])
        return 0

    ver = subprocess.run([LOGOSC, "--version"], capture_output=True, text=True).stdout.strip()
    canary_dir = a.workdir or tempfile.mkdtemp(prefix="dynx_")
    if not canary(canary_dir):
        return 4
    rver = subprocess.run([RUSTC, "--version"], capture_output=True, text=True).stdout.strip()
    workdir = a.workdir or tempfile.mkdtemp(prefix="dynx_")
    os.makedirs(workdir, exist_ok=True)
    print(f"# {ver}\n# {rver}\n# tier {a.tier}: {len(tasks)} programs, workdir {workdir}", flush=True)
    results = []
    with ThreadPoolExecutor(a.jobs) as ex:
        for r in ex.map(lambda t: check_one(t, workdir, a.keep), tasks):
            results.append(r)
    ver2 = subprocess.run([LOGOSC, "--version"], capture_output=True, text=True).stdout.strip()
    if ver2 != ver:
        print(f"GATE BROKEN: logosc changed during the run: {ver} -> {ver2}; rerun", flush=True)
        return 4
    broken = [r["name"] for r in results if TOOLCHAIN_PAT.search(r["logos"].get("err", ""))]
    if broken or not canary(canary_dir):
        print(f"GATE BROKEN: the toolchain itself failed ({len(broken)} program(s), e.g. "
              f"{broken[:1]}): stale or half-rebuilt stdlib archives. No verdict is one; rerun.")
        return 4
    counts = {}
    for r in results:
        counts[r["verdict"]] = counts.get(r["verdict"], 0) + 1
    print("# verdicts: " + ", ".join(f"{k} {v}" for k, v in sorted(counts.items())))
    clusters = {}
    for r in results:
        if r["verdict"] in ("AGREE", "BOTH_REFUSE"):
            continue
        key = (r["verdict"], signature(r))
        clusters.setdefault(key, []).append(r["name"])
    for (v, s), names in sorted(clusters.items(), key=lambda kv: -len(kv[1])):
        print(f"{len(names):5d}  {v:10s} {s}")
        print(f"       e.g. {sorted(names, key=len)[0]}")
    if a.json:
        json.dump({"logosc": ver, "rustc": rver, "tier": a.tier, "counts": counts,
                   "results": results}, open(a.json, "w"), indent=1)
    if a.write_ledger:
        with open(a.write_ledger, "a") as f:
            for r in sorted(results, key=lambda r: (cluster_of(r), r["name"])):
                if r["verdict"] not in GOOD:
                    f.write(f"{r['name']} {r['verdict']} {cluster_of(r)}\n")
    if a.ledger:
        rows = read_ledger(a.ledger)
        names = {t[0] for t in tasks}
        all_names = {t[0] for t in tier_tasks("full")} | {t[0] for t in tier_tasks("refuse")}
        drift = ledger_check(results, rows, names, all_names)
        per = {}
        for r in results:
            if r["verdict"] not in GOOD:
                per[cluster_of(r)] = per.get(cluster_of(r), 0) + 1
        print("# open failures by cluster: " + ", ".join(f"{k} {v}" for k, v in sorted(per.items())))
        for d in drift:
            print(d)
        if drift:
            print(f"FAIL: {len(drift)} line(s) of drift from {a.ledger}")
            return 1
        print(f"OK: every failure of tier {a.tier} is a ledger row and every row of it still fails as recorded")
        return 0
    bad = sum(v for k, v in counts.items() if k not in GOOD)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
