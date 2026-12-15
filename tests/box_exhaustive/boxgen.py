#!/usr/bin/env python3
"""tests/box_exhaustive — Box<T> over sized and unsized pointees, checked against rustc (ADR 0055 R0).

One MODEL renders one text; the Rust program and its Logos twin differ only in the header.
rustc 1.98.1 `--edition 2024` is the oracle (stdout and exit code, or its refusal). The harness
is tests/dyn_exhaustive/dyngen.py's. See README.md for the axes, tiers, verdicts and classes.
"""
import argparse, itertools, json, os, re, subprocess, sys, tempfile  # noqa: E401
from collections import Counter
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.path.dirname(HERE), "dyn_exhaustive"))
import dyngen as H  # noqa: E402  (LOGOSC / LOGOS_LIB_DIR / RUSTC are read there)


# ── POINTEES ────────────────────────────────────────────────────────────────
class K:
    """One pointee T: its spelling, a Box<T> value, a second one, an unsizing source,
    a read of `x` (any expression that autoderefs to T), a write through it, and a sized value."""

    def __init__(self, ty, ctor, new, show, mut=None, src=None, val=None, field=None):
        self.ty, self.ctor, self.new, self.show, self.mut = ty, ctor, new, show, mut
        self.src, self.val, self.field = src, val, field


def pa(a, b):
    return f"P {{ a: A {{ x: {a} }}, b: A {{ x: {b} }} }}"


KITS = {
    "sized": K("P", f"Box::new({pa(1, 2)})", f"Box::new({pa(5, 6)})",
               lambda x: f'println!("P {{}} {{}}", {x}.a.x, {x}.b.x);', lambda x: f"{x}.a.x += 10;",
               val=pa(8, 9), field="a"),
    "zst": K("Z", "Box::new(Z)", "Box::new(Z)", lambda x: f'println!("Z {{}}", {x}.hi());',
             lambda x: f"{x}.touch();", val="Z"),
    "arr": K("[i64; 3]", "Box::new([1i64, 2, 3])", "Box::new([7i64, 8, 9])",
             lambda x: f'println!("ar {{}} {{}} {{}}", {x}.len(), {x}[0], {x}[2]);', lambda x: f"{x}[0] += 10;",
             val="[4i64, 5, 6]"),
    "slice": K("[i64]", "vec![1i64, 2, 3].into_boxed_slice()", "vec![7i64, 8].into_boxed_slice()",
               lambda x: f'println!("sl {{}} {{}} {{}}", {x}.len(), {x}[0], {x}[{x}.len() - 1]);',
               lambda x: f"{x}[0] += 10;", src="Box::new([4i64, 5, 6])"),
    "slicea": K("[A]", "vec![A { x: 1 }, A { x: 2 }].into_boxed_slice()", "vec![A { x: 7 }].into_boxed_slice()",
                lambda x: f'println!("sa {{}} {{}}", {x}.len(), {x}[0].x);', lambda x: f"{x}[0].x += 10;",
                src="Box::new([A { x: 4 }, A { x: 5 }])"),
    "str": K("str", 'String::from("abc").into_boxed_str()', 'String::from("xy").into_boxed_str()',
             lambda x: f'println!("st {{}} {{}}", {x}.len(), {x}.starts_with("a"));',
             lambda x: f"{x}.make_ascii_uppercase();"),
    "dyn": K("dyn Tr", "Box::new(A { x: 1 })", "Box::new(A { x: 5 })",
             lambda x: f'println!("dy {{}}", {x}.get());', lambda x: f"{x}.bump();", src="Box::new(A { x: 4 })"),
    "dynfn": K("dyn Fn(i64) -> i64", "Box::new(|v: i64| v + 1)", "Box::new(|v: i64| v + 5)",
               lambda x: f'println!("fn {{}}", ({x})(10));', src="Box::new(|v: i64| v + 3)"),
    "sdyn": K("S<dyn Tr>", "Box::new(S { tag: 7, t: A { x: 1 } })", "Box::new(S { tag: 9, t: A { x: 5 } })",
              lambda x: f'println!("sd {{}} {{}}", {x}.tag, {x}.t.get());', lambda x: f"{x}.tag += 10; {x}.t.bump();",
              src="Box::new(S { tag: 3, t: A { x: 4 } })", field="tag"),
    "sslice": K("S<[i64]>", "Box::new(S { tag: 7, t: [1i64, 2] })", "Box::new(S { tag: 9, t: [5i64] })",
                lambda x: f'println!("ss {{}} {{}} {{}}", {x}.tag, {x}.t.len(), {x}.t[0]);',
                lambda x: f"{x}.t[0] += 10;", src="Box::new(S { tag: 3, t: [4i64, 5] })", field="tag"),
    "bbdyn": K("Box<dyn Tr>", "Box::new(Box::new(A { x: 1 }))", "Box::new(Box::new(A { x: 5 }))",
               lambda x: f'println!("bd {{}}", {x}.get());', lambda x: f"{x}.bump();",
               val="Box::new(A { x: 8 })"),
    "bbslice": K("Box<[i64]>", "Box::new(vec![1i64, 2].into_boxed_slice())",
                 "Box::new(vec![7i64].into_boxed_slice())",
                 lambda x: f'println!("bs {{}} {{}}", {x}.len(), {x}[0]);', lambda x: f"{x}[0] += 10;",
                 val="vec![8i64, 9].into_boxed_slice()"),
}
UNSIZED = {"slice", "slicea", "str", "dyn", "dynfn", "sdyn", "sslice"}

# ── AXES ────────────────────────────────────────────────────────────────────
# op → class (the report's classes; the ledger's cluster column, ADR 0055 §R0)
OPS = {
    "rd": "PLACE", "rdref": "PLACE", "rdrr": "PLACE", "dcoerce": "PLACE", "argco": "PLACE",
    "wr": "PLACE", "wrref": "PLACE", "wrrr": "PLACE", "asg": "PLACE", "matchref": "PLACE", "iflet": "PLACE",
    "gmatch": "PLACE", "gwr": "PLACE",
    "mv": "MOVE", "mvout": "MOVE", "part": "MOVE", "leak": "MOVE", "gmv": "MOVE",
    "reasg": "DROP", "tmp": "DROP", "eat": "DROP", "geat": "DROP",
    "gview": "GENERIC",
    "inh": "METHOD", "usert": "METHOD", "poke": "METHOD",
    "userbox": "TRAITS", "eq": "TRAITS", "ord": "TRAITS", "clone": "TRAITS", "debug": "TRAITS",
    "display": "TRAITS", "default": "TRAITS", "asref": "TRAITS", "cmpref": "TRAITS", "gcmp": "TRAITS",
    "capref": "CAPTURE", "capmut": "CAPTURE", "capmove": "CAPTURE", "gcap": "CAPTURE",
    "size": "LAYOUT",
    "colet": "COERCE", "coarg": "COERCE", "coret": "COERCE", "cofield": "COERCE", "covariant": "COERCE",
    "coarray": "COERCE", "coas": "COERCE", "cogst": "COERCE", "covec": "COERCE",
}
AXES = {
    "t": list(KITS),
    "op": list(OPS),
    # conc: a local; gfn: through `fn pass<T: ?Sized>(Box<T>) -> Box<T>`; gst: `W<T: ?Sized> { b: Box<T> }`
    "ctx": ["conc", "gfn", "gst"],
    "wrap": ["bare", "opt", "vec"],
}
AXIS_ORDER = list(AXES)
BASELINE = {"t": "sized", "op": "rd", "ctx": "conc", "wrap": "bare"}
# ops that build their own value (no place): measured once, concrete and bare
OWN_VALUE = {o for o, cl in OPS.items() if cl == "COERCE"} | {"tmp", "default"}


def cid(c):
    return "_".join(c[a] for a in AXIS_ORDER)


def redundant(c):
    """Not a Rust rule: the axis does not apply, so only one value of it is generated."""
    k, op = KITS[c["t"]], c["op"]
    if op in OWN_VALUE and (c["ctx"], c["wrap"]) != ("conc", "bare"):
        return "the op builds its own value: context and wrap do not apply"
    if c["ctx"] != "conc" and c["wrap"] == "vec":
        return "a generic context is crossed with bare and Option only"
    if op.startswith("co") and k.src is None:
        return "no unsizing source for a sized pointee or str"
    if op in ("wr", "wrref", "wrrr", "capmut", "poke", "gwr") and k.mut is None:
        return "no write through this pointee"
    if op == "part" and k.field is None:
        return "no field"
    if op == "inh" and c["t"] not in ("slice", "slicea", "str"):
        return "no inherent Box<T> method beyond Box::leak"
    return None


def infeasible(c):
    """Why `c` is not a valid Rust program by construction, or None. One Rust rule each;
    anything else rustc refuses stays in the product as a refusal verdict (`mixed`)."""
    t, op = c["t"], c["op"]
    if op in ("asg", "mvout") and t in UNSIZED:
        return "an unsized value is never assigned or moved by value (E0161/E0277): the refuse tier"
    if op == "part" and c["wrap"] == "vec":
        return "a field move out of an index needs a move out of the Vec first (E0507)"
    return None


# ── RENDERING ───────────────────────────────────────────────────────────────
class Store:
    """Where the Box<T> lives: declarations, a place of type Box<T>, a move-out of it."""

    def __init__(self, c):
        ctx, wrap = c["ctx"], c["wrap"]
        self.decl = [f"let mut b0: Box<{KITS[c['t']].ty}> = {KITS[c['t']].ctor};"]
        cur, fld = "b0", ""
        if ctx == "gfn":
            self.decl.append("let mut b1 = pass(b0);")
            cur = "b1"
        elif ctx == "gst":
            self.decl.append("let mut w = W { b: b0 };")
            cur, fld = "w", ".b"
        if wrap == "bare":
            self.place, self.take = cur + fld, cur + fld
        elif wrap == "opt":
            # one `as_mut()`, bound: a fresh one per use is two `&mut o` in one expression (E0499)
            # and makes a capturing closure FnMut (E0596); the place is still `*` of a `&mut Box<T>`
            self.decl += [f"let mut o = Some({cur});", "let ob = o.as_mut().unwrap();"]
            self.place = f"(*ob){fld}"
            self.take = f"o.unwrap(){fld}"
        else:
            self.decl.append(f"let mut v = Vec::new(); v.push({cur});")
            self.place, self.take = f"v[0]{fld}", f"v.remove(0){fld}"


def op_body(c, S):
    """(statements, items) of one op over the place S.place / the move-out S.take."""
    k, op, P, T = KITS[c["t"]], c["op"], S.place, KITS[c["t"]].ty
    show, mut = k.show, k.mut
    look = f"fn look(x: &{T}) {{ {show('x')} }}"
    eat = f"fn eat(b: Box<{T}>) {{ {show('b')} println!(\"eaten\"); }}"
    if op == "rd":
        return [show(P)], []
    if op == "rdref":
        return [f"let r: &{T} = &*{P};", show("r")], []
    if op == "rdrr":
        return [f"let rb = &{P};", f"let r: &{T} = &**rb;", show("r")], []
    if op == "dcoerce":
        return [f"let r: &{T} = &{P};", show("r")], []
    if op == "argco":
        return [f"look(&{P});"], [look]
    if op == "wr":
        return [mut(P), show(P)], []
    if op == "wrref":
        return [f"let r: &mut {T} = &mut *{P};", mut("r"), show(P)], []
    if op == "wrrr":
        return [f"let rb = &mut {P};", f"let r: &mut {T} = &mut **rb;", mut("r"), show(P)], []
    if op == "asg":
        return [f"*{P} = {k.val};", show(P)], []
    if op == "matchref":
        return [f"match *{P} {{ ref r => {{ {show('r')} }} }}"], []
    if op == "iflet":  # an `if let` over the place `*b` (ADR 0055 R3 producer census)
        return [f"if let ref r = *{P} {{ {show('r')} }}"], []
    if op == "cmpref":  # an operator desugaring that takes `&*b` (`PartialEq::eq(&*b, &*n)`)
        return [f"let n: Box<{T}> = {k.new};", f'println!("{{}} {{}}", *{P} == *n, *{P} != *n);'], []
    if op == "mv":
        return [f"let mut m: Box<{T}> = {S.take};", show("m"), 'println!("moved");'], []
    if op == "mvout":
        return [f"let m: {T} = *{S.take};", show("m"), 'println!("moved out");'], []
    if op == "part":
        return [f"let m = {S.take}.{k.field};", 'println!("part");'], []
    if op == "leak":
        return [f"let r: &'static mut {T} = Box::leak({S.take});"] + ([mut("r")] if mut else []) + [show("r")], []
    if op == "reasg":
        return [f"{P} = {k.new};", show(P)], []
    if op == "tmp":
        return [f"look(&*mk());", 'println!("after tmp");'], [look, f"fn mk() -> Box<{T}> {{ {k.new} }}"]
    if op == "eat":
        return [f"eat({S.take});", 'println!("after eat");'], [eat]
    if op == "geat":
        return [f"geat({S.take});", 'println!("after geat");'], [
            'fn geat<U: ?Sized>(b: Box<U>) { println!("geat"); }']
    if op == "gview":
        return [f"let r: &{T} = gview(&{P});", show("r")], [
            "fn gview<U: ?Sized>(b: &Box<U>) -> &U { &**b }"]
    # The Box-content place produced inside a `U: ?Sized` body, one cell per producer (ADR 0055 R3).
    if op == "gmatch":
        return [f"let r: &{T} = gmatch(&{P});", show("r")], [
            "fn gmatch<U: ?Sized>(b: &Box<U>) -> &U { match **b { ref r => r } }"]
    if op == "gwr":
        return [f"let r: &mut {T} = gwr(&mut {P});", mut("r"), show(P)], [
            "fn gwr<U: ?Sized>(b: &mut Box<U>) -> &mut U { &mut **b }"]
    if op == "gcap":
        return [f"let r: &{T} = gcap(&{P});", show("r")], [
            "fn gcap<U: ?Sized>(b: &Box<U>) -> &U { let f = || &**b; f() }"]
    if op == "gmv":
        return [f"let m: {T} = gmv({S.take});", show("m"), 'println!("moved out");'], [
            "fn gmv<U>(b: Box<U>) -> U { *b }"]
    if op == "gcmp":
        return [f'println!("{{}}", gcmp(&{P}));'], [
            "fn gcmp<U: ?Sized + PartialEq>(b: &Box<U>) -> bool { **b == **b }"]
    if op == "inh":
        e = {"str": "let s: String = {}.into_string(); println!(\"{{}}\", s);"}.get(
            c["t"], "let s = {}.into_vec(); println!(\"{{}}\", s.len());")
        return [e.format(S.take)], []
    if op == "usert":
        return [f'println!("mark {{}}", {P}.mark());'], [
            f"trait Mark {{ fn mark(&self) -> i64; }}\nimpl Mark for {T} {{ fn mark(&self) -> i64 {{ 3 }} }}"]
    if op == "poke":
        return [f"{P}.poke();", show(P)], [
            f"trait Poke {{ fn poke(&mut self); }}\nimpl Poke for {T} {{ fn poke(&mut self) {{ println!(\"poke\"); }} }}"]
    if op == "userbox":
        return [f'println!("name {{}}", {P}.name());'], [
            "trait Name { fn name(&self) -> i64; }\nimpl<U: ?Sized> Name for Box<U> { fn name(&self) -> i64 { 42 } }"]
    if op == "eq":
        return [f"let q: Box<{T}> = {k.ctor};", f"let n: Box<{T}> = {k.new};",
                f'println!("{{}} {{}} {{}}", {P} == q, {P} != q, {P} == n);'], []
    if op == "ord":
        return [f"let n: Box<{T}> = {k.new};", f'println!("{{}} {{}} {{}}", {P} < n, {P} >= n, n > {P});'], []
    if op == "clone":
        return [f"let m: Box<{T}> = {P}.clone();", show("m")], []
    if op == "debug":
        return [f'println!("{{:?}}", {P});'], []
    if op == "display":
        return [f'println!("{{}}", {P});'], []
    if op == "default":
        # the default slice is empty: its length only (show() indexes [0])
        empty = c["t"] in ("slice", "slicea", "bbslice")
        return [f"let d: Box<{T}> = Default::default();", 'println!("len {}", d.len());' if empty else show("d")], []
    if op == "asref":
        return [f"let r: &{T} = {P}.as_ref();", show("r")], []
    if op == "capref":
        return [f"let f = || {{ {show('(*' + P + ')')} }};", "f();", "f();"], []
    if op == "capmut":
        return [f"let mut f = || {{ {mut('(*' + P + ')')} }};", "f();", show(P)], []
    if op == "capmove":
        return [f"let m: Box<{T}> = {S.take};", f"let f = move || {{ {show('m')} }};", "f();",
                'println!("before drop");', "drop(f);", 'println!("after drop");'], []
    if op == "size":
        return [f'println!("{{}} {{}} {{}}", size_of_val(&*{P}), size_of::<Box<{T}>>(), '
                f'size_of::<Option<Box<{T}>>>());'], []
    # coercion sites: an unsizing source becomes Box<T>
    s = k.src
    if op == "colet":
        return [f"let m: Box<{T}> = {s};", show("m")], []
    if op == "coarg":
        return [f"eat({s});"], [eat]
    if op == "coret":
        return ["let m = mkc();", show("m")], [f"fn mkc() -> Box<{T}> {{ {s} }}"]
    if op == "cofield":
        return [f"let h = Hd {{ b: {s} }};", show("h.b")], [f"struct Hd {{ b: Box<{T}> }}"]
    if op == "covariant":
        return [f"let o: Option<Box<{T}>> = Some({s});", f"if let Some(m) = o {{ {show('m')} }}"], []
    if op == "coarray":
        return [f"let a: [Box<{T}>; 2] = [{s}, {s}];", show("a[1]")], []
    if op == "coas":
        return [f"let m = {s} as Box<{T}>;", show("m")], []
    if op == "cogst":
        return [f"let w: W<{T}> = W {{ b: {s} }};", show("w.b")], []
    if op == "covec":
        return [f"let v: Vec<Box<{T}>> = vec![{s}];", show("v[0]")], []
    raise SystemExit(f"unknown op {op}")


ITEMS = """trait Tr { fn get(&self) -> i64; fn bump(&mut self); }
struct A { x: i64 }
impl Tr for A { fn get(&self) -> i64 { self.x } fn bump(&mut self) { self.x += 1; } }
impl Drop for A { fn drop(&mut self) { println!("drop A{}", self.x); } }
struct Z;
impl Z { fn hi(&self) -> i64 { 7 } fn touch(&mut self) { println!("touch"); } }
impl Drop for Z { fn drop(&mut self) { println!("drop Z"); } }
struct P { a: A, b: A }
struct S<T: ?Sized> { tag: i64, t: T }
struct W<T: ?Sized> { b: Box<T> }
fn pass<T: ?Sized>(b: Box<T>) -> Box<T> { b }
"""


def render(c):
    S = Store(c)
    own = c["op"] in OWN_VALUE
    stmts, items = op_body(c, S)
    inner = ([] if own else S.decl) + stmts + ['println!("scope end");']
    main = "fn main() {\n    {\n" + "".join(f"        {s}\n" for s in inner) + '    }\n    println!("end");\n}\n'
    return ITEMS + "".join(i + "\n" for i in items) + main


RUST_HEADER = "#![allow(warnings)]\nuse std::mem::{size_of, size_of_val};\n"
LOGOS_HEADER = ("package bxx;\nuse logos.mem.boxed; use logos.std.fmt; use logos.mem.collections.vec;\n"
                "use logos.lang.mem; use logos.mem.string; use logos.lang.option;\n")


def program(c):
    body = render(c)
    return RUST_HEADER + body, LOGOS_HEADER + body


# ── REFUSAL FAMILY ──────────────────────────────────────────────────────────
# One template per Rust rule a Box program is refused by; rustc's refusal is
# checked at run time (GEN_ACCEPTED_BY_RUSTC otherwise).
def refusal_programs():
    sl, st, dy = ("let b: Box<[i64]> = Box::new([1i64, 2]);", 'let b: Box<str> = String::from("a").into_boxed_str();',
                  "let b: Box<dyn Tr> = Box::new(A { x: 1 });")
    m = {
        # E0161 / E0277: an unsized value moved or assigned by value
        "move_out_slice": sl + " let x = *b;",
        "move_out_str": st + " let x = *b;",
        "move_out_dyn": dy + " let x = *b;",
        "assign_unsized": sl + " let c: Box<[i64]> = Box::new([3i64, 4]); *b = *c;",
        "unsized_param": "} fn f(x: [i64]) {",
        # E0382: use after move, sized and unsized
        "use_after_move_sized": "let b = Box::new(A { x: 1 }); let c = b; println!(\"{}\", b.x);",
        "use_after_move_slice": sl + " let c = b; println!(\"{}\", b.len());",
        "use_after_move_dyn": dy + " let c = b; println!(\"{}\", b.get());",
        "use_after_deref_move": "let b = Box::new(A { x: 1 }); let a = *b; println!(\"{}\", b.x);",
        # E0596 / E0594: a write through an immutable Box
        "write_immutable_box": "let b = Box::new(A { x: 1 }); b.x = 2;",
        "mut_borrow_immutable_box": sl + " let r: &mut [i64] = &mut *b;",
        "mut_method_immutable_dyn": dy + " b.bump();",
        # E0507: a move out of a Box behind a reference
        "move_out_through_ref": "} fn f(r: &Box<A>) -> A { **r } fn g() {",
        # E0505 / E0502: a Box moved or written while borrowed
        "move_while_borrowed": sl + " let r = &b[0]; let c = b; println!(\"{}\", r);",
        "write_while_borrowed": "let mut b: Box<[i64]> = Box::new([1i64]); let r = &b[0]; b[0] = 2; println!(\"{}\", r);",
        # E0277: Box<dyn Tr> is not Tr, a slice of non-PartialEq elements has no ==
        "box_dyn_not_tr": dy + " need_tr(b);",
        "eq_slice_no_partialeq": "let a: Box<[A]> = Box::new([A { x: 1 }]); let c: Box<[A]> = Box::new([A { x: 1 }]); let e = a == c;",
        "eq_ref_slice_no_partialeq": "let a = [A { x: 1 }]; let e = &a[..] == &a[..];",
        "ord_slice_no_ord": "let a: Box<[A]> = Box::new([A { x: 1 }]); let e = a < a;",
        "eq_slice_elem_mismatch": "let a: Box<[i64]> = Box::new([1i64]); let c: Box<[i32]> = Box::new([1i32]); let e = a == c;",
        "eq_box_vs_ref": sl + " let r: &[i64] = &b; let e = b == r;",
        # E0599: Box<dyn Tr> is not Clone; Box<[A]> is not Clone without A: Clone
        "clone_box_dyn": dy + " let c = b.clone();",
        "clone_box_slice_noclone": "let b: Box<[A]> = Box::new([A { x: 1 }]); let c = b.clone();",
        # E0010 / E0015: Box in a const
        "box_in_const": "} const C: Box<i64> = Box::new(1); fn g() {",
        # E0308: an unsizing source of the wrong shape
        "unsize_wrong_elem": "let b: Box<[i64]> = Box::new([1i32, 2]);",
        "unsize_not_impl": "let b: Box<dyn Tr> = Box::new(5i64);",
        # E0605: a Box cast to an unrelated Box
        "cast_box_slice_to_str": sl + " let s = b as Box<str>;",
    }
    items = "fn need_tr<T: Tr>(t: T) {}\n"
    return {k: ITEMS + items + "fn main() { " + v + " }\n" for k, v in m.items()}


# ── INVALIDATION FAMILY ─────────────────────────────────────────────────────
# A loan through the owner's Box, the owner invalidated, then the loan used.
# rustc's rule: a Box deref is an OWNING step (the content is part of the owner),
# so overwriting, moving, dropping or ending the owner kills a loan of `*q`; a
# `&`/`&mut` deref is a borrowing step. Every cell's verdict is written by hand
# in inv_expect() and checked against rustc's error code on every run.
INV_AXES = {
    # the owner of the Box: `q: Box<T>`; `q: Box<Box<T>>`; `q: H<T> { tag, b: Box<T> }`;
    # `q: D<T>` with a user Deref; `p = &q` and the loan through p; `m = &mut q` and the loan through m
    "own": ["box", "bb", "st", "dimpl", "viaref", "viamut"],
    # The loan: a reference whose PROVENANCE is the Box's content (its lifetime comes from `*q`), by every
    # producer (ADR 0055 R1): the direct place `&q.f`, `&mut q.f`, `&*q`, `&mut *q`, `&q[0]` (`&q[0..1]` at
    # str, `&q.t[0]` at S<[T]>); a method of `&Box` itself (`q.as_ref()`; `q.deref()` at the user Deref
    # owner); the autoderef'd receiver of a trait method (`q.me()`, `q.me_m()`: `Look` for every pointee,
    # `dyn Tr`'s too); an inherent method of S / P (`pre`, `pre_m` into the prefix, `tl`, `tl_m` into the
    # tail); a generic fn passing it through (`idr(&*q)`, `idr_m(&mut *q)`, `fn idr<T: ?Sized>(x: &T) -> &T`);
    # a closure returning it (`(|| &*q)()`). The user Deref / AsRef producer is the `dimpl` owner, x every loan.
    "loan": ["fld", "fldm", "all", "allm", "idx", "meth", "rcv", "rcvm", "mpre", "mprem", "mtl", "mtlm",
             "gfn", "gfnm", "clo"],
    # `q = new`; one level in (`*q = v`, `*q = Box`, `q.b = Box`, `**m = v`); `let z = q;`; `eat(q)`;
    # `drop(q)`; the owner's block ends; `replace(&mut q, new)`; `swap(&mut q, &mut z)`; a SIBLING field write;
    # keep: no invalidation, the control every other kill of the cell is measured against (inv_settle)
    "kill": ["asg", "inner", "mv", "eat", "drop", "scope", "repl", "swap", "sib", "keep"],
    "t": ["sized", "slice", "str", "dyn", "sdyn", "sslice"],
    "g": ["conc", "gen"],  # gen: the body inside `fn run<T: ?Sized + Look>` instantiated at t
    "use": ["rd", "wr", "meth", "none"],  # none: the NLL control, always admitted
}
INV_ORDER = list(INV_AXES)
INV_MUT = {"fldm", "allm", "rcvm", "mprem", "mtlm", "gfnm"}
INV_PART = {"mpre", "mprem", "mtl", "mtlm"}   # a method into a struct pointee's prefix / tail
INV_GEN_T = {"sized": "P", "slice": "[i64]", "str": "str", "dyn": "dyn Tr", "sdyn": "dyn Tr", "sslice": "[i64]"}


def inv_cid(c):
    return "inv_" + "_".join(c[a] for a in INV_ORDER)


def inv_infeasible(c):
    """One Rust rule per excluded combination, or None."""
    own, loan, kill, t, g, use = (c[a] for a in INV_ORDER)
    if loan in INV_MUT and own in ("dimpl", "viaref"):
        return "a mutable loan through Deref without DerefMut, or through `&` (E0596)"
    if use == "wr" and loan not in INV_MUT:
        return "a write through a shared loan (E0594/E0596)"
    if (loan in ("fld", "fldm") or loan in INV_PART) and (t not in ("sized", "sdyn", "sslice") or (g, t) == ("gen", "sized")):
        return "the pointee has no field"
    if loan == "idx" and (t not in ("slice", "str", "sslice") or g == "gen"):
        return "the pointee is not indexable"
    if kill == "inner" and (own in ("viaref", "dimpl") or
                            (own in ("box", "viamut") and (t != "sized" or g == "gen"))):
        return "no assignment one level in: through `&`/Deref (E0594), or an unsized value (E0161/E0277)"
    if kill == "sib" and (t not in ("sized", "sdyn", "sslice") or (g, t) == ("gen", "sized") or own == "dimpl"):
        return "no sibling field, or a write through Deref without DerefMut (E0594)"
    return None


def inv_expect(c):
    """rustc's error code for the cell, or None when it compiles. Written by hand from
    the rule (an owning deref is part of its owner), checked against rustc on every run."""
    own, loan, kill, t, use = c["own"], c["loan"], c["kill"], c["t"], c["use"]
    if use == "none" or kill == "keep":
        return None  # NLL: a loan never used again is dead before the kill
    if kill == "sib":
        # a write to a sibling of a FIELD loan is disjoint; through `p = &q` the loan is all of q
        disjoint = own != "viaref" and (loan in ("fld", "fldm") or (loan == "idx" and t == "sslice"))
        return None if disjoint else "E0506"
    return {"asg": "E0506", "inner": "E0506", "mv": "E0505", "eat": "E0505", "drop": "E0505",
            "scope": "E0597"}.get(kill) or ("E0499" if loan in INV_MUT else "E0502")


def inv_rtype(c, PT, GT):
    """The loan's target type (spelled) and its kind for the use spellings."""
    loan, t, g = c["loan"], c["t"], c["g"]
    if loan in ("mpre", "mprem"):
        return ("A", "A") if t == "sized" else ("i64", "i64")
    if loan in ("fld", "fldm", "mtl", "mtlm"):
        if t == "sized":
            return "A", "A"
        return ("T", "T") if g == "gen" else (INV_GEN_T[t], {"sdyn": "dyn", "sslice": "slice"}[t])
    if loan == "idx":
        return ("str", "str") if t == "str" else ("i64", "i64")
    kind = "T" if g == "gen" and t in ("sized", "slice", "str", "dyn") else \
        "S" if t in ("sdyn", "sslice") else {"sized": "P", "slice": "slice", "str": "str", "dyn": "dyn"}[t]
    return PT, kind


INV_RD = {"A": "r.x", "P": "r.b.x", "i64": "*r", "str": "r.len()", "dyn": "r.get()", "slice": "r[0]",
          "S": "r.tag", "T": "size_of_val(r)"}
INV_WR = {"A": "r.x = 7;", "P": "r.b.x = 7;", "i64": "*r = 7;", "str": "r.make_ascii_uppercase();",
          "dyn": "r.bump();", "slice": "r[0] = 7;", "S": "r.tag = 7;", "T": "r.poke();"}

INV_ITEMS = """trait Look { fn look(&self) -> i64; fn poke(&mut self); fn me(&self) -> &Self; fn me_m(&mut self) -> &mut Self; }
impl Look for A { fn look(&self) -> i64 { self.x } fn poke(&mut self) { self.x += 100; } fn me(&self) -> &Self { self } fn me_m(&mut self) -> &mut Self { self } }
impl Look for P { fn look(&self) -> i64 { self.b.x } fn poke(&mut self) { self.b.x += 100; } fn me(&self) -> &Self { self } fn me_m(&mut self) -> &mut Self { self } }
impl Look for i64 { fn look(&self) -> i64 { *self } fn poke(&mut self) { *self += 100; } fn me(&self) -> &Self { self } fn me_m(&mut self) -> &mut Self { self } }
impl Look for str { fn look(&self) -> i64 { self.len() as i64 } fn poke(&mut self) { self.make_ascii_uppercase(); } fn me(&self) -> &Self { self } fn me_m(&mut self) -> &mut Self { self } }
impl Look for [i64] { fn look(&self) -> i64 { self[0] } fn poke(&mut self) { self[0] += 100; } fn me(&self) -> &Self { self } fn me_m(&mut self) -> &mut Self { self } }
impl Look for dyn Tr { fn look(&self) -> i64 { self.get() } fn poke(&mut self) { self.bump(); } fn me(&self) -> &Self { self } fn me_m(&mut self) -> &mut Self { self } }
impl<U: ?Sized> Look for S<U> { fn look(&self) -> i64 { self.tag } fn poke(&mut self) { self.tag += 100; } fn me(&self) -> &Self { self } fn me_m(&mut self) -> &mut Self { self } }
impl P { fn pre(&self) -> &A { &self.a } fn pre_m(&mut self) -> &mut A { &mut self.a } fn tl(&self) -> &A { &self.b } fn tl_m(&mut self) -> &mut A { &mut self.b } }
impl<U: ?Sized> S<U> { fn pre(&self) -> &i64 { &self.tag } fn pre_m(&mut self) -> &mut i64 { &mut self.tag } fn tl(&self) -> &U { &self.t } fn tl_m(&mut self) -> &mut U { &mut self.t } }
struct H<T: ?Sized> { tag: i64, b: Box<T> }
struct D<T: ?Sized> { bx: Box<T> }
impl<T: ?Sized> Deref for D<T> { type Target = T; fn deref(&self) -> &T { &*self.bx } }
fn eat<X>(x: X) { println!("eaten"); }
fn idr<X: ?Sized>(x: &X) -> &X { x }
fn idr_m<X: ?Sized>(x: &mut X) -> &mut X { x }
"""


def inv_render(c):
    own, loan, kill, t, g, use = (c[a] for a in INV_ORDER)
    k = KITS[t]
    GT = "S<T>" if t in ("sdyn", "sslice") else "T"
    PT = GT if g == "gen" else k.ty
    RT, rk = inv_rtype(c, PT, GT)
    mut = "mut " if loan in INV_MUT else ""
    # the owner: its declaration, the expression the loan is taken through, its number of
    # derefs down to T, the fresh owner value, the place a kill writes, the owner a sibling write goes through
    decl, oe, stars, fresh, O, wex = {
        "box": (["let mut q = q0;"], "q", "*", "n", "q", "q"),
        "bb": (["let mut q = Box::new(q0);"], "q", "**", "Box::new(n)", "q", "q"),
        "st": (["let mut q = H { tag: 0, b: q0 };"], "q.b", "*", "H { tag: 1, b: n }", "q", "q.b"),
        "dimpl": (["let mut q = D { bx: q0 };"], "q", "*", "D { bx: n }", "q", "q"),
        "viaref": (["let mut q = q0;", "let p = &q;"], "p", "**", "n", "q", "q"),
        "viamut": (["let mut q = q0;", "let m = &mut q;"], "m", "**", "n", "*m", "m"),
    }[own]
    fld = "b" if t == "sized" else "t"
    if loan in ("fld", "fldm"):
        lexpr = f"&{mut}{oe}.{fld}"
    elif loan == "idx":
        lexpr = f"&{mut}{oe}" + {"slice": "[0]", "str": "[0..1]", "sslice": ".t[0]"}[t]
    elif loan in ("all", "allm"):
        lexpr = f"&{mut}{stars}{oe}"
    elif loan == "meth":  # a method that returns the reference
        lexpr = {"bb": "(*q).as_ref()", "dimpl": "q.deref()"}.get(own, f"{oe}.as_ref()")
    elif loan in ("gfn", "gfnm"):
        lexpr = f"idr{'_m' if loan == 'gfnm' else ''}(&{mut}{stars}{oe})"
    elif loan == "clo":
        lexpr = f"(|| &{stars}{oe})()"
    else:  # the receiver of a method of the pointee, autoderef'd through the owner
        lexpr = f"{oe}." + {"rcv": "me", "rcvm": "me_m", "mpre": "pre", "mprem": "pre_m", "mtl": "tl", "mtlm": "tl_m"}[loan] + "()"
    kills = {
        "asg": [f"{O} = {fresh};"],
        "inner": [{"box": f"*q = {k.val};", "bb": "*q = n;", "st": "q.b = n;", "viamut": f"**m = {k.val};"}.get(own, "")],
        "mv": ["let z = q;"],
        "eat": ["eat(q);"],
        "drop": ["drop(q);"],
        "repl": [f"let o = replace(&mut {O}, {fresh});"],
        "swap": [f"let mut z = {fresh};", f"swap(&mut {O}, &mut z);"],
        "sib": [f"{wex}.a.x = 9;" if t == "sized" else f"{wex}.tag = 9;"],
        "scope": [],
        "keep": [],
    }[kill]
    uses = {"rd": [f'println!("rd {{}}", {INV_RD[rk]});'], "wr": [INV_WR[rk], 'println!("wr");'],
            "meth": ['println!("look {}", r.look());'], "none": []}[use]
    rdecl = f"let r: &{mut}{RT}"
    if kill == "scope":
        body = [f"{rdecl};", "{"] + ["    " + s for s in decl] + [f"    r = {lexpr};", '    println!("inner end");', "}"]
    else:
        body = decl + [f"{rdecl} = {lexpr};"] + kills
    body += uses + ['println!("body end");']
    vals = [f"let q0: Box<{k.ty}> = {k.ctor};", f"let n: Box<{k.ty}> = {k.new};"]
    if g == "gen":
        bound = "T: ?Sized + Look"
        fn = f"fn run<{bound}>(q0: Box<{PT}>, n: Box<{PT}>) {{\n" + "".join(f"    {s}\n" for s in body) + "}\n"
        inner = vals + ["run(q0, n);"]
    else:
        fn, inner = "", vals + body
    inner += ['println!("scope end");']
    main = "fn main() {\n    {\n" + "".join(f"        {s}\n" for s in inner) + '    }\n    println!("end");\n}\n'
    return ITEMS + INV_ITEMS + fn + main


INV_RUST_HEADER = RUST_HEADER + "use std::mem::{replace, swap};\nuse std::ops::Deref;\n"
INV_LOGOS_HEADER = LOGOS_HEADER + "use logos.lang.ops;\n"


def inv_program(c):
    body = inv_render(c)
    return INV_RUST_HEADER + body, INV_LOGOS_HEADER + body


def inv_configs():
    out = []
    for vals in itertools.product(*(INV_AXES[a] for a in INV_ORDER)):
        c = dict(zip(INV_ORDER, vals))
        if inv_infeasible(c) is None:
            out.append(c)
    return out


def inv_parse(name):
    return dict(zip(INV_ORDER, name[len("inv_"):].split("_")))


def inv_twin(name):
    c = inv_parse(name)
    c["kill"] = "keep"
    return inv_cid(c)


def inv_keep_class(r):
    """The class of a failing `keep` cell (no invalidation): the axis that carries the defect."""
    c = inv_parse(r["name"])
    if r["verdict"] in ("DIFFERS", "CRASH"):
        return "WRONG"
    if c["own"] == "dimpl" or c["use"] == "meth" or (c["loan"] == "meth" and c["own"] in ("viaref", "viamut")):
        return "METHOD"  # autoderef through a user Deref; a method on the loan; `as_ref` through `&`/`&mut`
    return "GENERIC" if c["g"] == "gen" else "PLACE"


def inv_settle(results):
    """Classes of the invalidation family, by property. A cell whose `keep` twin (the same loan
    and use, no invalidation) fails measures the twin's defect: it takes the twin's class, and a
    rustc-refused cell Logos refuses only that way is MASKED (the invalidation rule was never
    reached there). A failure whose twin agrees depends on the kill: INVAL, this axis's class."""
    by = {r["name"]: r for r in results}
    for r in results:
        if not r["name"].startswith("inv_"):
            continue
        tw = by.get(inv_twin(r["name"]))
        if tw is None:
            raise SystemExit(f"GATE BROKEN: {r['name']} has no keep twin in the tier")
        twin_bad = tw["verdict"] not in H.GOOD
        # masked only when the twin does not COMPILE: a twin that compiles and then crashes leaves the
        # cell's refusal to the kill
        if r["verdict"] == "BOTH_REFUSE" and tw["verdict"] in ("REFUSES", "ICE"):
            r["verdict"] = "MASKED"
        if r is tw:
            r["inv_class"] = inv_keep_class(r)
        else:
            r["inv_class"] = inv_keep_class(tw) if twin_bad else "INVAL"
    return results


def inv_codes(err):
    return sorted(set(re.findall(r"^error\[(E\d{4})\]", err, re.M)))


# ── THE UNSIZED-TAIL FAMILY (`tail_*`, ADR 0055 R1) ─────────────────────────
# Every producer of an unsized place's metadata through a struct tail, by property: the tail
# projection `&q.t`, size_of_val / align_of_val of the tail and of the whole `*q`, a method on the
# tail, a method returning `&self.t`, a closure capturing the tail, a Box built by a generic unsize.
# Program id `tail_<prod>_<t>_<g>_<path>`.
TAIL_AXES = {
    "prod": ["fld", "szv", "alv", "meth", "tlm", "cap", "uns"],
    # the tail: sized `A` (control), `dyn Tr`, `[i64]`; `n*`: nested one struct down, `O<X> { k: u8, s: S<X> }`
    "t": ["sized", "dyn", "slice", "ndyn", "nslice"],
    "g": ["conc", "gen"],  # gen: the reading body in `fn run<T: ?Sized + Look>` instantiated at the tail
    # how the Box is reached: a local `q`; the field of `H { tag, b }`; through a call `hb(&h)` -> &Box
    "path": ["loc", "st", "call"],
}
TAIL_ORDER = list(TAIL_AXES)
TAIL_TY = {"sized": "A", "dyn": "dyn Tr", "slice": "[i64]"}
TAIL_VAL = {"sized": "A { x: 3 }", "dyn": "A { x: 3 }", "slice": "[4i64, 5, 6]"}
TAIL_ITEMS = """trait Look { fn look(&self) -> i64; }
impl Look for A { fn look(&self) -> i64 { self.x } }
impl Look for [i64] { fn look(&self) -> i64 { self[0] + self.len() as i64 } }
impl Look for dyn Tr { fn look(&self) -> i64 { self.get() } }
struct O<T: ?Sized> { k: u8, s: S<T> }
struct H<T: ?Sized> { tag: i64, b: Box<T> }
impl<U: ?Sized> S<U> { fn tl(&self) -> &U { &self.t } }
fn hb<U: ?Sized>(h: &H<U>) -> &Box<U> { &h.b }
fn mkd<X: Tr + 'static>(x: X) -> Box<S<dyn Tr>> { Box::new(S { tag: 7, t: x }) }
fn mks<X: Copy>(x: X) -> Box<S<[X]>> { Box::new(S { tag: 7, t: [x, x, x] }) }
fn mknd<X: Tr + 'static>(x: X) -> Box<O<dyn Tr>> { Box::new(O { k: 1, s: S { tag: 7, t: x } }) }
fn mkns<X: Copy>(x: X) -> Box<O<[X]>> { Box::new(O { k: 1, s: S { tag: 7, t: [x, x, x] } }) }
"""


def tail_cid(c):
    return "tail_" + "_".join(c[a] for a in TAIL_ORDER)


def tail_parse(name):
    return dict(zip(TAIL_ORDER, name[len("tail_"):].split("_")))


def tail_infeasible(c):
    if c["prod"] == "uns" and c["t"] == "sized":
        return "no unsize to a sized tail"
    return None


def tail_render(c):
    prod, t, g, path = (c[a] for a in TAIL_ORDER)
    base = t.lstrip("n") if t.startswith("n") else t
    nested = t != base
    X = "T" if g == "gen" else TAIL_TY[base]
    W = (lambda x: f"O<{x}>") if nested else (lambda x: f"S<{x}>")
    fp = "s.t" if nested else "t"
    sv = f"S {{ tag: 7, t: {TAIL_VAL[base]} }}"
    if prod == "uns":
        ctor = {"dyn": "mkd(A { x: 3 })", "slice": "mks(4i64)", "ndyn": "mknd(A { x: 3 })", "nslice": "mkns(4i64)"}[t]
    else:
        ctor = f"Box::new(O {{ k: 1, s: {sv} }})" if nested else f"Box::new({sv})"
    decl, B = {"loc": (["let q = q0;"], "q"), "st": (["let h = H { tag: 0, b: q0 };"], "h.b"),
               "call": (["let h = H { tag: 0, b: q0 };"], "(*hb(&h))")}[path]
    tl = f"{B}.s.tl()" if nested else f"{B}.tl()"
    use = {
        "fld": [f"let r: &{X} = &{B}.{fp};", 'println!("fld {} {}", size_of_val(r), r.look());'],
        "szv": [f'println!("szv {{}} {{}}", size_of_val(&**&{B}), size_of_val(&{B}.{fp}));'],
        "alv": [f'println!("alv {{}} {{}}", align_of_val(&{B}.{fp}), align_of_val(&**&{B}));'],
        "meth": [f'println!("meth {{}}", {B}.{fp}.look());'],
        "tlm": [f"let r: &{X} = {tl};", 'println!("tlm {} {}", size_of_val(r), r.look());'],
        "cap": [f"let f = || size_of_val(&{B}.{fp}) as i64 + {B}.{fp}.look();", 'println!("cap {}", f());'],
        "uns": [f"let r: &{X} = &{B}.{fp};", 'println!("uns {} {}", size_of_val(r), r.look());'],
    }[prod]
    body = decl + use + ['println!("body end");']
    vals = [f"let q0: Box<{W(TAIL_TY[base])}> = {ctor};"]
    if g == "gen":
        fn = f"fn run<T: ?Sized + Look>(q0: Box<{W('T')}>) {{\n" + "".join(f"    {s}\n" for s in body) + "}\n"
        inner = vals + ["run(q0);"]
    else:
        fn, inner = "", vals + body
    inner += ['println!("scope end");']
    main = "fn main() {\n    {\n" + "".join(f"        {s}\n" for s in inner) + '    }\n    println!("end");\n}\n'
    return ITEMS + TAIL_ITEMS + fn + main


TAIL_RUST_HEADER = RUST_HEADER + "use std::mem::align_of_val;\n"


def tail_program(c):
    body = tail_render(c)
    return TAIL_RUST_HEADER + body, LOGOS_HEADER + body


def tail_configs():
    out = []
    for vals in itertools.product(*(TAIL_AXES[a] for a in TAIL_ORDER)):
        c = dict(zip(TAIL_ORDER, vals))
        if tail_infeasible(c) is None:
            out.append(c)
    return out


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
        return [(f"neg_{k}", RUST_HEADER + v, LOGOS_HEADER + v, "invalid")
                for k, v in sorted(refusal_programs().items())]
    every = inv_configs()
    inv = H.pairwise(every, order=INV_ORDER)[0] if tier == "smoke" else every
    names = {inv_cid(c) for c in inv}
    inv = inv + [inv_parse(n) for n in sorted({inv_twin(n) for n in names} - names)]  # every keep twin
    tails = tail_configs()
    if tier == "smoke":
        tails = H.pairwise(tails, order=TAIL_ORDER)[0]
    return ([(cid(c), *program(c), "mixed") for c in tier_configs(tier)] +
            [(inv_cid(c), *inv_program(c), "mixed") for c in inv] +
            [(tail_cid(c), *tail_program(c), "mixed") for c in tails])


# A failing program's class (ADR 0055 §Rows: the row that closes it). Labels
# ledger rows; never decides a verdict. First match wins.
def _ax(n, k):
    p = n.split("_")
    return p[AXIS_ORDER.index(k)] if len(p) == len(AXIS_ORDER) else ""


CLUSTER_RULES = [
    ("ADMIT", lambda r, s, n: r["kind"] == "invalid"),  # a program rustc refuses, admitted or ICE
    ("WRONG", lambda r, s, n: r["verdict"] in ("DIFFERS", "CRASH")),  # silent wrong answer or crash
    ("GENERIC", lambda r, s, n: _ax(n, "ctx") in ("gfn", "gst") or _ax(n, "op") in ("gview", "geat", "cogst")),
    ("CLASS", lambda r, s, n: True),  # the op's class (OPS)
]


def cluster_of(r):
    if "inv_class" in r:
        return r["inv_class"]
    if r["name"].startswith("tail_"):  # the struct tail's metadata (R1): a wrong answer, else LAYOUT
        return "WRONG" if r["verdict"] in ("DIFFERS", "CRASH") else "LAYOUT"
    s, n = H.signature(r), r["name"]
    cl = next(cl for cl, f in CLUSTER_RULES if f(r, s, n))
    if cl == "CLASS":
        return OPS.get(_ax(n, "op"), "UNCLASSIFIED")
    return cl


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
                  else inv_program(inv_parse(a.emit)) if a.emit.startswith("inv_")
                  else tail_program(tail_parse(a.emit)) if a.emit.startswith("tail_")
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
                  f"      Regenerate deliberately (boxgen.py --tier {a.tier} --digest), re-measure,\n"
                  f"      and rewrite this tier's ledger rows.")
            return 1
        print(f"# corpus digest {got} matches")
    if a.only:
        want = set(a.only) | {inv_twin(n) for n in a.only if n.startswith("inv_")}
        tasks = [t for t in tasks if t[0] in want]
    if a.list:
        print("\n".join(t[0] for t in tasks))
        return 0
    ver = subprocess.run([H.LOGOSC, "--version"], capture_output=True, text=True).stdout.strip()
    rver = subprocess.run([H.RUSTC, "--version"], capture_output=True, text=True).stdout.strip()
    workdir = a.workdir or tempfile.mkdtemp(prefix="bxx_")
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
    # the invalidation family: rustc's verdict must be the one written by hand (inv_expect)
    inv = [r for r in results if r["name"].startswith("inv_")]
    gen_bad = []
    for r in inv:
        want, rs = inv_expect(inv_parse(r["name"])), r["rust"]
        got = None if rs["compiled"] and rs.get("rc") == 0 else inv_codes(rs.get("err", "")) or ["rc=%s" % rs.get("rc")]
        if (want is None and got is not None) or (want is not None and got != [want]):
            gen_bad.append(f"{r['name']}: expected {want or 'compiles'}, rustc {got or 'compiles'}")
    if inv:
        refused = Counter(inv_expect(inv_parse(r["name"])) or "valid" for r in inv)
        print(f"# invalidation family: {len(inv)} programs, rustc as expected {len(inv) - len(gen_bad)}: "
              + ", ".join(f"{k} {v}" for k, v in sorted(refused.items())))
    if gen_bad:
        print("GATE BROKEN: rustc disagrees with the generator's expectation (inv_expect):\n  " + "\n  ".join(gen_bad[:40]))
        return 4
    inv_settle(results)
    bad = [r for r in results if r["verdict"] not in H.GOOD]
    counts = dict(Counter(r["verdict"] for r in results))
    print("# verdicts: " + ", ".join(f"{k} {v}" for k, v in sorted(counts.items())))
    print("# open failures by class: " + ", ".join(f"{k} {v}" for k, v in sorted(Counter(map(cluster_of, bad)).items())))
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
