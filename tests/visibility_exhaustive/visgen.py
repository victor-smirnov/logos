#!/usr/bin/env python3
"""tests/visibility_exhaustive — item visibility, checked against rustc (ADR 0054 R0).

A Logos PACKAGE is Rust's MODULE, a Logos MODULE is Rust's CRATE (ADR 0054). Each program
defines one item in package `a.b` of a library module (`--emit-module`) and reads it from a
site: the same package, a child `a.b.d`, the parent `a`, a sibling `a.c`, an unrelated `x`
(all in the library), or another module (the consumer, linked with `-l`). The Rust twin is
`pub mod a { pub mod b { pub mod d {} } pub mod c {} } pub mod x {}` in one crate, or a
library crate read with `--extern`. rustc 1.98.1 `--edition 2021` is the oracle: its
verdict (compiles or not) and, when it compiles, its stdout. See README.md.
"""
import argparse, hashlib, itertools, json, os, re, shutil, subprocess, sys, tempfile  # noqa: E401
from collections import Counter
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.path.dirname(HERE), "dyn_exhaustive"))
import dyngen as H  # noqa: E402  (LOGOSC / LOGOS_LIB_DIR / RUSTC, sh, ICE_PAT, ledger)

# ── AXES ────────────────────────────────────────────────────────────────────
# vis: (id, Logos marker, Rust marker). `pub(module)` is deleted (ADR 0054 Q2, R1).
VIS = [("priv", "", ""), ("self", "pub(self) ", "pub(self) "), ("super", "pub(super) ", "pub(super) "),
       ("in_a", "pub(in a) ", "pub(in crate::a) "), ("crate", "pub(crate) ", "pub(crate) "),
       ("pub", "pub ", "pub ")]
VIS_L = {v: l for v, l, _ in VIS}
VIS_R = {v: r for v, _, r in VIS}
SITES = ["same", "child", "parent", "sibling", "unrel", "other"]
SITE_PKG = {"same": "a.b", "child": "a.b.d", "parent": "a", "sibling": "a.c", "unrel": "x"}
SITE_RMOD = {"same": "a::b", "child": "a::b::d", "parent": "a", "sibling": "a::c", "unrel": "x"}
# form: q = the item named by a qualified path, g = bare, after `use a.b;` (Rust: a glob)
FORMS = ["q", "g"]

# Kinds: item text ({V} the marker); q / g the body of `run() -> i32` ({Q} the item path
# prefix, {QT} the type path prefix; Logos `a.b::` / `a.b.`, Rust `crate::a::b::` for both);
# site: items written at the site ({SQT} a type path prefix, q form only).
K = {}


def kind(name, item, q=None, g=None, site=""):
    K[name] = dict(item=item, q=q, g=g, site=site)


kind("fn", "{V}fn f() -> i32 { 11 }", q="{Q}f()", g="f()")
kind("struct_lit", "{V}struct S { pub v: i32 }", g="let s = S { v: 12 }; s.v")
kind("struct_type", "{V}struct S2 { pub v: i32 }\npub fn mk2() -> S2 { S2 { v: 12 } }",
     q="let s: {QT}S2 = {Q}mk2(); s.v", g="let s: S2 = mk2(); s.v")
kind("tctor", "{V}struct T(pub i32);", q="let t = {Q}T(13); t.0", g="let t = T(13); t.0")
kind("enum", "{V}enum E { A, B }", q="match {QT}E::B { {QT}E::A => 1, _ => 14 }",
     g="match E::B { E::A => 1, _ => 14 }")
kind("field_read", "pub struct F { {V}v: i32 }\npub fn mkf() -> F { F { v: 15 } }", q="{Q}mkf().v", g="mkf().v")
kind("field_lit", "pub struct F2 { {V}v: i32 }", g="let f = F2 { v: 15 }; 15")
kind("field_pat", "pub struct F3 { {V}v: i32 }\npub fn mkf3() -> F3 { F3 { v: 15 } }", g="let F3 { v } = mkf3(); v")
kind("tfield", "pub struct TF({V}i32);\npub fn mkt() -> TF { TF(16) }", q="{Q}mkt().0", g="mkt().0")
kind("tctor_field", "pub struct TC({V}i32);", q="let t = {Q}TC(13); 13", g="let t = TC(13); 13")
kind("method", "pub struct M { pub v: i32 }\nimpl M { {V}fn get(&self) -> i32 { self.v } }\n"
     "pub fn mkm() -> M { M { v: 17 } }", q="{Q}mkm().get()", g="mkm().get()")
kind("assoc_fn", "pub struct N { pub v: i32 }\nimpl N { {V}fn new() -> i32 { 18 } }", q="{QT}N::new()", g="N::new()")
kind("assoc_const", "pub struct KK { pub v: i32 }\nimpl KK { {V}const KC: i32 = 19; }", q="{QT}KK::KC", g="KK::KC")
kind("trait_call", "{V}trait Tr { fn t(&self) -> i32; }\nimpl Tr for i32 { fn t(&self) -> i32 { *self } }",
     q="<i32 as {QT}Tr>::t(&20)", g="let x: i32 = 20; x.t()")
kind("trait_impl", "{V}trait Tr { fn t(&self) -> i32; }",
     q="let l = L { v: 26 }; <L as {QT}Tr>::t(&l)", g="let l = L { v: 26 }; l.t()",
     site="pub struct L { pub v: i32 }\nimpl {SQT}Tr for L { fn t(&self) -> i32 { self.v } }")
kind("trait_bound", "{V}trait Tr { fn t(&self) -> i32; }\nimpl Tr for i32 { fn t(&self) -> i32 { *self } }",
     q="gb(27)", g="gb(27)", site="fn gb<X: {SQT}Tr>(x: X) -> i32 { x.t() }")
kind("const", "{V}const C: i32 = 21;", q="{Q}C", g="C")
kind("static", "{V}static ST: i32 = 22;", q="{Q}ST", g="ST")
kind("alias", "{V}type Al = i32;", q="let v: {QT}Al = 23; v", g="let v: Al = 23; v")
kind("extern_fn", 'extern "C" {{ {V}fn abs(x: i32) -> i32; }}', q="unsafe {{ {Q}abs(-24) }}", g="unsafe {{ abs(-24) }}")
# ADR 0054 D5 (R4), type privacy: the item is never named at the site, only reached through a pub fn.
kind("tpriv_method", "{V}struct TP { pub v: i32 }\nimpl TP { pub fn get(&self) -> i32 { self.v } }\n"
     "pub fn mktp() -> TP { TP { v: 28 } }", q="{Q}mktp().get()", g="mktp().get()")
kind("tpriv_generic", "{V}struct TQ { pub v: i32 }\npub struct GW<X>(pub X);\nimpl<X> GW<X> { pub fn k(&self) -> i32 { 29 } }\n"
     "pub fn mkgw() -> GW<TQ> { GW(TQ { v: 1 }) }", q="let g = {Q}mkgw(); g.k()", g="let g = mkgw(); g.k()")
kind("tpriv_dyn", "{V}trait TD { fn d(&self) -> i32; }\nimpl TD for i32 { fn d(&self) -> i32 { *self } }\n"
     "pub fn mktd() -> Box<dyn TD> { Box::new(30) }", q="let b = {Q}mktd(); 30", g="let b = mktd(); 30")

AXIS_ORDER = ["kind", "vis", "site", "form"]
BASELINE = {"kind": "fn", "vis": "pub", "site": "sibling", "form": "q"}

RUST_HDR = "#![allow(dead_code, unused_imports, unused_variables)]\n"
LOGOS_MAIN_RUN = ("package main;\nuse logos.std.fmt;\nuse {p};\n"
                  "fn main() -> i32 {{ println!(\"{{}}\", {p}::run()); return 0; }}\n")
LOGOS_MAIN_OTHER = ("package main;\nuse logos.std.fmt;\n{use}\n{items}\nfn run() -> i32 {{ {body} }}\n"
                    "fn main() -> i32 {{ println!(\"{{}}\", run()); return 0; }}\n")
MANIFEST = "module vism\nversion 0.1\nroot src/\n"  # relative to the program directory


def fmt(s, **kw):
    s = s.replace("{{", "\x01").replace("}}", "\x02")
    for k, v in kw.items():
        s = s.replace("{" + k + "}", v)
    return s.replace("\x01", "{").replace("\x02", "}")


def cid(c):
    return ".".join(c[a] for a in AXIS_ORDER)


def feasible(c):
    return K[c["kind"]][c["form"]] is not None and not (c["site"] == "same" and c["form"] == "q")


def lpath(p):
    return "src/" + p.replace(".", "/") + ".logos"


def program(c):
    """(Rust files, Logos files) of one grid program; paths relative to its directory."""
    k, vis, site, form = K[c["kind"]], c["vis"], c["site"], c["form"]
    # Logos
    q = "" if site == "same" else "a.b::"
    qt = "" if site == "same" else "a.b."
    body = fmt(k[form], Q=q, QT=qt)
    items = fmt(k["site"], SQT=qt if form == "q" else "")
    use = "" if site == "same" else "use a.b;\n"
    pk = {p: f"pub fn stub_{p.replace('.', '_')}() -> i32 {{ 0 }}\n" for p in ("a", "a.b.d", "a.c", "x")}
    pk["a.b"] = fmt(k["item"], V=VIS_L[vis]) + "\n"
    hdr = {p: f"package {p};\n" for p in pk}
    if site == "other":
        main = LOGOS_MAIN_OTHER.format(use=use, items=items, body=body)
    else:
        p = SITE_PKG[site]
        hdr[p] += use  # a `use` precedes the items
        pk[p] += f"{items}\npub fn run() -> i32 {{ {body} }}\n"
        main = LOGOS_MAIN_RUN.format(p=p)
    lg = {lpath(p): hdr[p] + t for p, t in pk.items()}
    lg.update({"main.logos": main, "m.module": MANIFEST})
    # Rust
    rq = {"same": "", "other": "vlib::a::b::"}.get(site, "crate::a::b::")
    rbody = fmt(k[form], Q=rq, QT=rq)
    ritems = fmt(k["site"], SQT=rq if form == "q" else "")
    ruse = "" if form == "q" or site == "same" else f"use {'vlib' if site == 'other' else 'crate'}::a::b::*;\n"
    run = f"{ruse}{ritems}\npub fn run() -> i32 {{ {rbody} }}\n"
    m = {s: (run if s == site else "") for s in SITE_RMOD}
    tree = (f"pub mod a {{\n{m['parent']}\npub mod b {{\n{fmt(k['item'], V=VIS_R[vis])}\n{m['same']}\n"
            f"pub mod d {{\n{m['child']}\n}}\n}}\npub mod c {{\n{m['sibling']}\n}}\n}}\npub mod x {{\n{m['unrel']}\n}}\n")
    if site == "other":
        rs = {"lib.rs": RUST_HDR + tree,
              "main.rs": RUST_HDR + run.replace("pub fn run", "fn run") + "fn main() { println!(\"{}\", run()); }\n"}
    else:
        rs = {"main.rs": RUST_HDR + tree + f"fn main() {{ println!(\"{{}}\", crate::{SITE_RMOD[site]}::run()); }}\n"}
    return rs, lg


# ── HAND-WRITTEN PROGRAMS (outside the grid) ────────────────────────────────
# (id, ADR class, Logos packages {pkg: body}, site, Rust module tree, Rust run).
# site "other": Logos `run` body + its `use` lines go to the consumer; Rust `run` is the
# consumer's text. Otherwise site is the Logos package (and Rust module) holding `run`.
HAND = [
    ("x01_priv_type_in_pub_sig", "V10", {"a.b": "struct P { pub v: i32 }\npub fn mk() -> P { P { v: 31 } }"},
     ("other", "use a.b;", "a.b::mk().v"),
     "pub mod a { pub mod b { struct P { pub v: i32 } pub fn mk() -> P { P { v: 31 } } } }",
     "fn run() -> i32 { vlib::a::b::mk().v }"),
    ("x02_pub_method_of_priv_type", "V10",
     {"a.b": "struct P { v: i32 }\nimpl P { pub fn get(&self) -> i32 { self.v } }\npub fn mk() -> P { P { v: 32 } }"},
     ("other", "use a.b;", "a.b::mk().get()"),
     "pub mod a { pub mod b { struct P { v: i32 } impl P { pub fn get(&self) -> i32 { self.v } } "
     "pub fn mk() -> P { P { v: 32 } } } }", "fn run() -> i32 { vlib::a::b::mk().get() }"),
    ("x03_use_item_private", "V7", {"a.b": "fn h() -> i32 { 33 }", "a.c": "use a.b.h;\npub fn run() -> i32 { h() }"},
     "a.c", "pub mod a { pub mod b { fn h() -> i32 { 33 } } pub mod c { use crate::a::b::h; pub fn run() -> i32 { h() } } }", None),
    ("x04_pub_use_reexport_private", "V7", {"a.b": "fn h() -> i32 { 34 }", "a.c": "pub use a.b.h;\npub fn run() -> i32 { 34 }"},
     "a.c", "pub mod a { pub mod b { fn h() -> i32 { 34 } } pub mod c { pub use crate::a::b::h; pub fn run() -> i32 { 34 } } }", None),
    ("x05_pub_use_reexport_crate_item_other", "V7", {"a.b": "pub(crate) fn h() -> i32 { 35 }", "a.c": "pub use a.b.h;"},
     ("other", "use a.c;", "a.c::h()"),
     "pub mod a { pub mod b { pub(crate) fn h() -> i32 { 35 } } pub mod c { pub use crate::a::b::h; } }",
     "fn run() -> i32 { vlib::a::c::h() }"),
    ("x05b_pub_use_reexport_crate_item_decl", "V7",
     {"a.b": "pub(crate) fn h() -> i32 { 35 }", "a.c": "pub use a.b.h;\npub fn run() -> i32 { 35 }"},
     "a.c", "pub mod a { pub mod b { pub(crate) fn h() -> i32 { 35 } } pub mod c { pub use crate::a::b::h; pub fn run() -> i32 { 35 } } }", None),
    ("x06_pkg_reexport_crate_item", "PKG_REEXPORT", {"a.b": "pub(crate) fn h() -> i32 { 36 }", "a.c": "pub use a.b;"},
     ("other", "use a.c;", "a.c::h()"),
     "pub mod a { pub mod b { pub(crate) fn h() -> i32 { 36 } } pub mod c { pub use crate::a::b::*; } }",
     "fn run() -> i32 { vlib::a::c::h() }"),
    ("x06b_pkg_reexport_pub_item", "PKG_REEXPORT", {"a.b": "pub fn h() -> i32 { 36 }", "a.c": "pub use a.b;"},
     ("other", "use a.c;", "a.c::h()"),
     "pub mod a { pub mod b { pub fn h() -> i32 { 36 } } pub mod c { pub use crate::a::b::*; } }",
     "fn run() -> i32 { vlib::a::c::h() }"),
    ("x07_glob_private_vs_local", "V11",
     {"a.b": "fn f() -> i32 { 11 }", "x": "use a.b;\nfn f() -> i32 { 37 }\npub fn run() -> i32 { f() }"},
     "x", "pub mod a { pub mod b { fn f() -> i32 { 11 } } } pub mod x { use crate::a::b::*; fn f() -> i32 { 37 } "
     "pub fn run() -> i32 { f() } }", None),
    ("x08_two_globs_private_and_pub", "V11",
     {"a.b": "fn f() -> i32 { 11 }", "a.c": "pub fn f() -> i32 { 38 }", "x": "use a.b;\nuse a.c;\npub fn run() -> i32 { f() }"},
     "x", "pub mod a { pub mod b { fn f() -> i32 { 11 } } pub mod c { pub fn f() -> i32 { 38 } } } pub mod x { "
     "use crate::a::b::*; use crate::a::c::*; pub fn run() -> i32 { f() } }", None),
    ("x09_two_globs_crate_and_pub_other", "V11",
     {"a.b": "pub(crate) fn f() -> i32 { 11 }", "a.c": "pub fn f() -> i32 { 39 }"},
     ("other", "use a.b;\nuse a.c;", "f()"),
     "pub mod a { pub mod b { pub(crate) fn f() -> i32 { 11 } } pub mod c { pub fn f() -> i32 { 39 } } }",
     "use vlib::a::b::*; use vlib::a::c::*;\nfn run() -> i32 { f() }"),
    ("x10_pub_in_non_ancestor", "V8",
     {"a.c": "pub(in a::b) fn g() -> i32 { 40 }\npub fn run() -> i32 { g() }", "a.b": "pub fn s() -> i32 { 0 }"},
     "a.c", "pub mod a { pub mod b { } pub mod c { pub(in crate::a::b) fn g() -> i32 { 40 } pub fn run() -> i32 { g() } } }", None),
    ("x11_pub_in_unknown_path", "V8", {"a.c": "pub(in zz) fn g() -> i32 { 41 }\npub fn run() -> i32 { g() }"},
     "a.c", "pub mod a { pub mod c { pub(in crate::zz) fn g() -> i32 { 41 } pub fn run() -> i32 { g() } } }", None),
    ("x12_vis_on_trait_impl_item", "V9", {"a.b": "pub trait Tr { fn t(&self) -> i32; }\nimpl Tr for i32 { pub fn t(&self) -> i32 { *self } }\n"
                                          "pub fn run() -> i32 { let x: i32 = 42; x.t() }"},
     "a.b", "pub mod a { pub mod b { pub trait Tr { fn t(&self) -> i32; } impl Tr for i32 { pub fn t(&self) -> i32 { *self } } "
     "pub fn run() -> i32 { let x: i32 = 42; x.t() } } }", None),
    ("x13_vis_on_enum_variant", "V9", {"a.b": "pub enum E { pub A, B }\npub fn run() -> i32 { match E::A { E::A => 43, E::B => 0 } }"},
     "a.b", "pub mod a { pub mod b { pub enum E { pub A, B } pub fn run() -> i32 { match E::A { E::A => 43, E::B => 0 } } } }", None),
    ("x14_vis_on_trait_decl_item", "V9", {"a.b": "pub trait Tr { pub fn t(&self) -> i32; }\nimpl Tr for i32 { fn t(&self) -> i32 { *self } }\n"
                                          "pub fn run() -> i32 { let x: i32 = 44; x.t() }"},
     "a.b", "pub mod a { pub mod b { pub trait Tr { pub fn t(&self) -> i32; } impl Tr for i32 { fn t(&self) -> i32 { *self } } "
     "pub fn run() -> i32 { let x: i32 = 44; x.t() } } }", None),
    ("x15_pub_alias_of_private_type", "V6",
     {"a.b": "struct P { pub v: i32 }\npub type A = P;\npub fn mk() -> A { P { v: 45 } }"},
     ("other", "use a.b;", "let p: a.b.A = a.b::mk(); p.v"),
     "pub mod a { pub mod b { struct P { pub v: i32 } pub type A = P; pub fn mk() -> A { P { v: 45 } } } }",
     "fn run() -> i32 { let p: vlib::a::b::A = vlib::a::b::mk(); p.v }"),
    ("x16_private_bound_on_pub_fn", "V13",
     {"a.b": "trait Pt { fn t(&self) -> i32; }\nimpl Pt for i32 { fn t(&self) -> i32 { *self } }\npub fn g<X: Pt>(x: X) -> i32 { x.t() }"},
     ("other", "use a.b;", "a.b::g(46)"),
     "pub mod a { pub mod b { trait Pt { fn t(&self) -> i32; } impl Pt for i32 { fn t(&self) -> i32 { *self } } "
     "pub fn g<X: Pt>(x: X) -> i32 { x.t() } } }", "fn run() -> i32 { vlib::a::b::g(46) }"),
    ("x17_grandchild_reads_private", "G_CHILD_PRIV", {"a": "fn f() -> i32 { 47 }", "a.b.d": "pub fn run() -> i32 { a::f() }"},
     "a.b.d", "pub mod a { fn f() -> i32 { 47 } pub mod b { pub mod d { pub fn run() -> i32 { crate::a::f() } } } }", None),
    ("x18_string_prefix_not_child", "G_CHILD_PRIV", {"a": "fn f() -> i32 { 48 }", "ab": "pub fn run() -> i32 { a::f() }"},
     "ab", "pub mod a { fn f() -> i32 { 48 } } pub mod ab { pub fn run() -> i32 { crate::a::f() } }", None),
    ("x19_private_tuple_field_pattern_other", "V1", {"a.b": "pub struct T(i32);\npub fn mk() -> T { T(49) }"},
     ("other", "use a.b;", "let T(v) = a.b::mk(); v"),
     "pub mod a { pub mod b { pub struct T(i32); pub fn mk() -> T { T(49) } } }",
     "fn run() -> i32 { let vlib::a::b::T(v) = vlib::a::b::mk(); v }"),
    ("x20_fru_private_field", "V1",
     {"a.b": "pub struct S { pub v: i32, w: i32 }\npub fn mk() -> S { S { v: 0, w: 50 } }",
      "a.c": "use a.b;\npub fn run() -> i32 { let s = S { v: 50, ..mk() }; s.v }"},
     "a.c", "pub mod a { pub mod b { pub struct S { pub v: i32, w: i32 } pub fn mk() -> S { S { v: 0, w: 50 } } } "
     "pub mod c { use crate::a::b::*; pub fn run() -> i32 { let s = S { v: 50, ..mk() }; s.v } } }", None),
    ("x22_dyn_private_trait", "V5",
     {"a.b": "trait Tr { fn t(&self) -> i32; }\nimpl Tr for i32 { fn t(&self) -> i32 { *self } }",
      "a.c": "use a.b;\nfn f(x: &dyn Tr) -> i32 { x.t() }\npub fn run() -> i32 { 52 }"},
     "a.c", "pub mod a { pub mod b { trait Tr { fn t(&self) -> i32; } impl Tr for i32 { fn t(&self) -> i32 { *self } } } "
     "pub mod c { use crate::a::b::*; fn f(x: &dyn Tr) -> i32 { x.t() } pub fn run() -> i32 { 52 } } }", None),
    ("x23_impl_trait_private", "V5",
     {"a.b": "trait Tr { fn t(&self) -> i32; }\nimpl Tr for i32 { fn t(&self) -> i32 { *self } }",
      "x": "use a.b;\nfn h(v: impl a.b.Tr) -> i32 { v.t() }\npub fn run() -> i32 { 53 }"},
     "x", "pub mod a { pub mod b { trait Tr { fn t(&self) -> i32; } impl Tr for i32 { fn t(&self) -> i32 { *self } } } } "
     "pub mod x { fn h(v: impl crate::a::b::Tr) -> i32 { v.t() } pub fn run() -> i32 { 53 } }", None),
    ("x24_tpriv_field_of_pub_type", "V10", {"a.b": "struct P { pub v: i32 }\npub struct W { pub p: P, pub n: i32 }\nimpl W { pub fn p(&self) -> &P { &self.p } }\npub fn mkw() -> W { W { p: P { v: 1 }, n: 2 } }\npub fn take(_p: Option<&P>) -> i32 { 10 }\npub type A = P;\npub fn mk() -> P { P { v: 3 } }\npub fn usep() -> i32 { mk().v }"},
     ("other", "use a.b;\nfn id<T>(t: T) -> T { t }", "a.b::mkw().p.v"),
     "pub mod a { pub mod b { struct P { pub v: i32 } pub struct W { pub p: P, pub n: i32 } impl W { pub fn p(&self) -> &P { &self.p } } pub fn mkw() -> W { W { p: P { v: 1 }, n: 2 } } pub fn take(_p: Option<&P>) -> i32 { 10 } pub type A = P; pub fn mk() -> P { P { v: 3 } } pub fn usep() -> i32 { mk().v } } }",
     "fn id<T>(t: T) -> T { t }\nfn run() -> i32 { vlib::a::b::mkw().p.v }"),
    ("x25_tpriv_other_field_ok", "V10", {"a.b": "struct P { pub v: i32 }\npub struct W { pub p: P, pub n: i32 }\nimpl W { pub fn p(&self) -> &P { &self.p } }\npub fn mkw() -> W { W { p: P { v: 1 }, n: 2 } }\npub fn take(_p: Option<&P>) -> i32 { 10 }\npub type A = P;\npub fn mk() -> P { P { v: 3 } }\npub fn usep() -> i32 { mk().v }"},
     ("other", "use a.b;\nfn id<T>(t: T) -> T { t }", "a.b::mkw().n"),
     "pub mod a { pub mod b { struct P { pub v: i32 } pub struct W { pub p: P, pub n: i32 } impl W { pub fn p(&self) -> &P { &self.p } } pub fn mkw() -> W { W { p: P { v: 1 }, n: 2 } } pub fn take(_p: Option<&P>) -> i32 { 10 } pub type A = P; pub fn mk() -> P { P { v: 3 } } pub fn usep() -> i32 { mk().v } } }",
     "fn id<T>(t: T) -> T { t }\nfn run() -> i32 { vlib::a::b::mkw().n }"),
    ("x26_tpriv_alias_in_annotation", "V10", {"a.b": "struct P { pub v: i32 }\npub struct W { pub p: P, pub n: i32 }\nimpl W { pub fn p(&self) -> &P { &self.p } }\npub fn mkw() -> W { W { p: P { v: 1 }, n: 2 } }\npub fn take(_p: Option<&P>) -> i32 { 10 }\npub type A = P;\npub fn mk() -> P { P { v: 3 } }\npub fn usep() -> i32 { mk().v }"},
     ("other", "use a.b;\nfn id<T>(t: T) -> T { t }", "let x: Option<a.b.A> = None; 26"),
     "pub mod a { pub mod b { struct P { pub v: i32 } pub struct W { pub p: P, pub n: i32 } impl W { pub fn p(&self) -> &P { &self.p } } pub fn mkw() -> W { W { p: P { v: 1 }, n: 2 } } pub fn take(_p: Option<&P>) -> i32 { 10 } pub type A = P; pub fn mk() -> P { P { v: 3 } } pub fn usep() -> i32 { mk().v } } }",
     "fn id<T>(t: T) -> T { t }\nfn run() -> i32 { let x: Option<vlib::a::b::A> = None; 26 }"),
    ("x27_tpriv_arg_of_pub_fn", "V10", {"a.b": "struct P { pub v: i32 }\npub struct W { pub p: P, pub n: i32 }\nimpl W { pub fn p(&self) -> &P { &self.p } }\npub fn mkw() -> W { W { p: P { v: 1 }, n: 2 } }\npub fn take(_p: Option<&P>) -> i32 { 10 }\npub type A = P;\npub fn mk() -> P { P { v: 3 } }\npub fn usep() -> i32 { mk().v }"},
     ("other", "use a.b;\nfn id<T>(t: T) -> T { t }", "a.b::take(None)"),
     "pub mod a { pub mod b { struct P { pub v: i32 } pub struct W { pub p: P, pub n: i32 } impl W { pub fn p(&self) -> &P { &self.p } } pub fn mkw() -> W { W { p: P { v: 1 }, n: 2 } } pub fn take(_p: Option<&P>) -> i32 { 10 } pub type A = P; pub fn mk() -> P { P { v: 3 } } pub fn usep() -> i32 { mk().v } } }",
     "fn id<T>(t: T) -> T { t }\nfn run() -> i32 { vlib::a::b::take(None) }"),
    ("x28_tpriv_closure_result", "V10", {"a.b": "struct P { pub v: i32 }\npub struct W { pub p: P, pub n: i32 }\nimpl W { pub fn p(&self) -> &P { &self.p } }\npub fn mkw() -> W { W { p: P { v: 1 }, n: 2 } }\npub fn take(_p: Option<&P>) -> i32 { 10 }\npub type A = P;\npub fn mk() -> P { P { v: 3 } }\npub fn usep() -> i32 { mk().v }"},
     ("other", "use a.b;\nfn id<T>(t: T) -> T { t }", "let c = || a.b::mk(); 28"),
     "pub mod a { pub mod b { struct P { pub v: i32 } pub struct W { pub p: P, pub n: i32 } impl W { pub fn p(&self) -> &P { &self.p } } pub fn mkw() -> W { W { p: P { v: 1 }, n: 2 } } pub fn take(_p: Option<&P>) -> i32 { 10 } pub type A = P; pub fn mk() -> P { P { v: 3 } } pub fn usep() -> i32 { mk().v } } }",
     "fn id<T>(t: T) -> T { t }\nfn run() -> i32 { let c = || vlib::a::b::mk(); 28 }"),
    ("x29_tpriv_pattern_binding", "V10", {"a.b": "struct P { pub v: i32 }\npub struct W { pub p: P, pub n: i32 }\nimpl W { pub fn p(&self) -> &P { &self.p } }\npub fn mkw() -> W { W { p: P { v: 1 }, n: 2 } }\npub fn take(_p: Option<&P>) -> i32 { 10 }\npub type A = P;\npub fn mk() -> P { P { v: 3 } }\npub fn usep() -> i32 { mk().v }"},
     ("other", "use a.b;\nfn id<T>(t: T) -> T { t }", "let a.b.W { p, .. } = a.b::mkw(); 29"),
     "pub mod a { pub mod b { struct P { pub v: i32 } pub struct W { pub p: P, pub n: i32 } impl W { pub fn p(&self) -> &P { &self.p } } pub fn mkw() -> W { W { p: P { v: 1 }, n: 2 } } pub fn take(_p: Option<&P>) -> i32 { 10 } pub type A = P; pub fn mk() -> P { P { v: 3 } } pub fn usep() -> i32 { mk().v } } }",
     "fn id<T>(t: T) -> T { t }\nfn run() -> i32 { let vlib::a::b::W { p, .. } = vlib::a::b::mkw(); 29 }"),
    ("x30_tpriv_pattern_other_field_ok", "V10", {"a.b": "struct P { pub v: i32 }\npub struct W { pub p: P, pub n: i32 }\nimpl W { pub fn p(&self) -> &P { &self.p } }\npub fn mkw() -> W { W { p: P { v: 1 }, n: 2 } }\npub fn take(_p: Option<&P>) -> i32 { 10 }\npub type A = P;\npub fn mk() -> P { P { v: 3 } }\npub fn usep() -> i32 { mk().v }"},
     ("other", "use a.b;\nfn id<T>(t: T) -> T { t }", "let a.b.W { n, .. } = a.b::mkw(); n"),
     "pub mod a { pub mod b { struct P { pub v: i32 } pub struct W { pub p: P, pub n: i32 } impl W { pub fn p(&self) -> &P { &self.p } } pub fn mkw() -> W { W { p: P { v: 1 }, n: 2 } } pub fn take(_p: Option<&P>) -> i32 { 10 } pub type A = P; pub fn mk() -> P { P { v: 3 } } pub fn usep() -> i32 { mk().v } } }",
     "fn id<T>(t: T) -> T { t }\nfn run() -> i32 { let vlib::a::b::W { n, .. } = vlib::a::b::mkw(); n }"),
    ("x31_tpriv_body_only_ok", "V10", {"a.b": "struct P { pub v: i32 }\npub struct W { pub p: P, pub n: i32 }\nimpl W { pub fn p(&self) -> &P { &self.p } }\npub fn mkw() -> W { W { p: P { v: 1 }, n: 2 } }\npub fn take(_p: Option<&P>) -> i32 { 10 }\npub type A = P;\npub fn mk() -> P { P { v: 3 } }\npub fn usep() -> i32 { mk().v }"},
     ("other", "use a.b;\nfn id<T>(t: T) -> T { t }", "a.b::usep()"),
     "pub mod a { pub mod b { struct P { pub v: i32 } pub struct W { pub p: P, pub n: i32 } impl W { pub fn p(&self) -> &P { &self.p } } pub fn mkw() -> W { W { p: P { v: 1 }, n: 2 } } pub fn take(_p: Option<&P>) -> i32 { 10 } pub type A = P; pub fn mk() -> P { P { v: 3 } } pub fn usep() -> i32 { mk().v } } }",
     "fn id<T>(t: T) -> T { t }\nfn run() -> i32 { vlib::a::b::usep() }"),
    ("x32_tpriv_through_generic_fn", "V10", {"a.b": "struct P { pub v: i32 }\npub struct W { pub p: P, pub n: i32 }\nimpl W { pub fn p(&self) -> &P { &self.p } }\npub fn mkw() -> W { W { p: P { v: 1 }, n: 2 } }\npub fn take(_p: Option<&P>) -> i32 { 10 }\npub type A = P;\npub fn mk() -> P { P { v: 3 } }\npub fn usep() -> i32 { mk().v }"},
     ("other", "use a.b;\nfn id<T>(t: T) -> T { t }", "id(a.b::mk()).v"),
     "pub mod a { pub mod b { struct P { pub v: i32 } pub struct W { pub p: P, pub n: i32 } impl W { pub fn p(&self) -> &P { &self.p } } pub fn mkw() -> W { W { p: P { v: 1 }, n: 2 } } pub fn take(_p: Option<&P>) -> i32 { 10 } pub type A = P; pub fn mk() -> P { P { v: 3 } } pub fn usep() -> i32 { mk().v } } }",
     "fn id<T>(t: T) -> T { t }\nfn run() -> i32 { id(vlib::a::b::mk()).v }"),
    ("x33_tpriv_method_returns_ref", "V10", {"a.b": "struct P { pub v: i32 }\npub struct W { pub p: P, pub n: i32 }\nimpl W { pub fn p(&self) -> &P { &self.p } }\npub fn mkw() -> W { W { p: P { v: 1 }, n: 2 } }\npub fn take(_p: Option<&P>) -> i32 { 10 }\npub type A = P;\npub fn mk() -> P { P { v: 3 } }\npub fn usep() -> i32 { mk().v }"},
     ("other", "use a.b;\nfn id<T>(t: T) -> T { t }", "a.b::mkw().p().v"),
     "pub mod a { pub mod b { struct P { pub v: i32 } pub struct W { pub p: P, pub n: i32 } impl W { pub fn p(&self) -> &P { &self.p } } pub fn mkw() -> W { W { p: P { v: 1 }, n: 2 } } pub fn take(_p: Option<&P>) -> i32 { 10 } pub type A = P; pub fn mk() -> P { P { v: 3 } } pub fn usep() -> i32 { mk().v } } }",
     "fn id<T>(t: T) -> T { t }\nfn run() -> i32 { vlib::a::b::mkw().p().v }"),
    ("x34_tpriv_whole_value_ok", "V10", {"a.b": "struct P { pub v: i32 }\npub struct W { pub p: P, pub n: i32 }\nimpl W { pub fn p(&self) -> &P { &self.p } }\npub fn mkw() -> W { W { p: P { v: 1 }, n: 2 } }\npub fn take(_p: Option<&P>) -> i32 { 10 }\npub type A = P;\npub fn mk() -> P { P { v: 3 } }\npub fn usep() -> i32 { mk().v }"},
     ("other", "use a.b;\nfn id<T>(t: T) -> T { t }", "let w = a.b::mkw(); 34"),
     "pub mod a { pub mod b { struct P { pub v: i32 } pub struct W { pub p: P, pub n: i32 } impl W { pub fn p(&self) -> &P { &self.p } } pub fn mkw() -> W { W { p: P { v: 1 }, n: 2 } } pub fn take(_p: Option<&P>) -> i32 { 10 } pub type A = P; pub fn mk() -> P { P { v: 3 } } pub fn usep() -> i32 { mk().v } } }",
     "fn id<T>(t: T) -> T { t }\nfn run() -> i32 { let w = vlib::a::b::mkw(); 34 }"),
    ("x35_tpriv_impl_trait_ok", "V10",
     {"a.b": "pub trait Tr { fn t(&self) -> i32; }\nstruct P { v: i32 }\nimpl Tr for P { fn t(&self) -> i32 { self.v } }\n"
             "pub fn mk() -> impl Tr { P { v: 35 } }", "a.c": "use a.b;\npub fn run() -> i32 { a.b::mk().t() }"},
     "a.c", "pub mod a { pub mod b { pub trait Tr { fn t(&self) -> i32; } struct P { v: i32 } impl Tr for P { fn t(&self) -> i32 { self.v } } "
     "pub fn mk() -> impl Tr { P { v: 35 } } } pub mod c { use crate::a::b::*; pub fn run() -> i32 { crate::a::b::mk().t() } } }", None),
    # ADR 0054 R4 neighbour: restricted re-exports `pub(crate|super|in a) use` (D4).
    ("x36_crate_use_of_pub_read_unrel", "V7", {"a.b": "pub fn h() -> i32 { 36 }", "x": "use a.c;\npub fn run() -> i32 { a.c::h() }", "a.c": "pub(crate) use a.b.h;"},
     "x", "pub mod a { pub mod b { pub fn h() -> i32 { 36 } pub mod d { } } pub mod c { pub(crate) use crate::a::b::h; } } pub mod x { pub fn run() -> i32 { crate::a::c::h() } }", None),
    ("x37_crate_use_of_pub_read_other", "V7", {"a.b": "pub fn h() -> i32 { 37 }", "a.c": "pub(crate) use a.b.h;"},
     ("other", "use a.c;", "a.c::h()"),
     "pub mod a { pub mod b { pub fn h() -> i32 { 37 } pub mod d { } } pub mod c { pub(crate) use crate::a::b::h; } } pub mod x { }",
     "fn run() -> i32 { vlib::a::c::h() }"),
    ("x38_crate_use_of_crate_item", "V7", {"a.b": "pub(crate) fn h() -> i32 { 38 }", "x": "use a.c;\npub fn run() -> i32 { a.c::h() }", "a.c": "pub(crate) use a.b.h;"},
     "x", "pub mod a { pub mod b { pub(crate) fn h() -> i32 { 38 } pub mod d { } } pub mod c { pub(crate) use crate::a::b::h; } } pub mod x { pub fn run() -> i32 { crate::a::c::h() } }", None),
    ("x39_crate_use_of_private_in_child", "V7", {"a.b": "fn h() -> i32 { 39 }", "a.b.d": "pub(crate) use a.b.h;\npub fn run() -> i32 { 39 }"},
     "a.b.d", "pub mod a { pub mod b { fn h() -> i32 { 39 } pub mod d { pub(crate) use crate::a::b::h; pub fn run() -> i32 { 39 } } } pub mod c { } } pub mod x { }", None),
    ("x40_crate_use_of_super_item", "V7", {"a.b": "pub(super) fn h() -> i32 { 40 }", "a.c": "pub(crate) use a.b.h;\npub fn run() -> i32 { 40 }"},
     "a.c", "pub mod a { pub mod b { pub(super) fn h() -> i32 { 40 } pub mod d { } } pub mod c { pub(crate) use crate::a::b::h; pub fn run() -> i32 { 40 } } } pub mod x { }", None),
    ("x41_super_use_of_pub_read_unrel", "V7", {"a.b": "pub fn h() -> i32 { 41 }", "x": "use a.c;\npub fn run() -> i32 { a.c::h() }", "a.c": "pub(super) use a.b.h;"},
     "x", "pub mod a { pub mod b { pub fn h() -> i32 { 41 } pub mod d { } } pub mod c { pub(super) use crate::a::b::h; } } pub mod x { pub fn run() -> i32 { crate::a::c::h() } }", None),
    ("x42_super_use_of_pub_read_parent", "V7", {"a.b": "pub fn h() -> i32 { 42 }", "a": "use a.c;\npub fn run() -> i32 { a.c::h() }", "a.c": "pub(super) use a.b.h;"},
     "a", "pub mod a { pub fn run() -> i32 { crate::a::c::h() } pub mod b { pub fn h() -> i32 { 42 } pub mod d { } } pub mod c { pub(super) use crate::a::b::h; } } pub mod x { }", None),
    ("x43_in_a_use_of_pub_read_unrel", "V7", {"a.b": "pub fn h() -> i32 { 43 }", "x": "use a.c;\npub fn run() -> i32 { a.c::h() }", "a.c": "pub(in a) use a.b.h;"},
     "x", "pub mod a { pub mod b { pub fn h() -> i32 { 43 } pub mod d { } } pub mod c { pub(in crate::a) use crate::a::b::h; } } pub mod x { pub fn run() -> i32 { crate::a::c::h() } }", None),
    ("x44_in_a_use_of_in_a_item_read_parent", "V7", {"a.b": "pub(in a) fn h() -> i32 { 44 }", "a": "use a.c;\npub fn run() -> i32 { a.c::h() }", "a.c": "pub(in a) use a.b.h;"},
     "a", "pub mod a { pub fn run() -> i32 { crate::a::c::h() } pub mod b { pub(in crate::a) fn h() -> i32 { 44 } pub mod d { } } pub mod c { pub(in crate::a) use crate::a::b::h; } } pub mod x { }", None),
    ("x45_super_use_of_private_in_child", "V7", {"a.b": "fn h() -> i32 { 45 }", "a.b.d": "pub(super) use a.b.h;\npub fn run() -> i32 { 45 }"},
     "a.b.d", "pub mod a { pub mod b { fn h() -> i32 { 45 } pub mod d { pub(super) use crate::a::b::h; pub fn run() -> i32 { 45 } } } pub mod c { } } pub mod x { }", None),
    ("x46_crate_glob_use_read_other", "V7", {"a.b": "pub fn h() -> i32 { 46 }", "a.c": "pub(crate) use a.b;"},
     ("other", "use a.c;", "a.c::h()"),
     "pub mod a { pub mod b { pub fn h() -> i32 { 46 } pub mod d { } } pub mod c { pub(crate) use crate::a::b::*; } } pub mod x { }",
     "fn run() -> i32 { vlib::a::c::h() }"),
    ("x47_crate_glob_use_read_unrel", "V7", {"a.b": "pub fn h() -> i32 { 47 }", "x": "use a.c;\npub fn run() -> i32 { a.c::h() }", "a.c": "pub(crate) use a.b;"},
     "x", "pub mod a { pub mod b { pub fn h() -> i32 { 47 } pub mod d { } } pub mod c { pub(crate) use crate::a::b::*; } } pub mod x { pub fn run() -> i32 { crate::a::c::h() } }", None),
    ("x21_field_pub_crate_other", "V1", {"a.b": "pub struct F { pub(crate) v: i32 }\npub fn mk() -> F { F { v: 51 } }"},
     ("other", "use a.b;", "a.b::mk().v"),
     "pub mod a { pub mod b { pub struct F { pub(crate) v: i32 } pub fn mk() -> F { F { v: 51 } } } }",
     "fn run() -> i32 { vlib::a::b::mk().v }"),
]


# ADR 0054 R5 (V13): the lints `private_interfaces` / `private_bounds` warn, so a verdict differs
# only under `#[deny]`; rustc's `-A warnings` leaves a source `#[deny]` in force. Items and `run`
# are one text in package `a.b` (Rust module `a::b`); the `_ok` programs are the controls.
def v13(name, items, run):
    return (name, "V13", {"a.b": f"{items}\npub fn run() -> i32 {{ {run} }}"}, "a.b",
            f"pub mod a {{ pub mod b {{ {items} pub fn run() -> i32 {{ {run} }} }} }}", None)


P_ = "struct P { pub v: i32 }\n"
PT_ = "trait Pt { fn t(&self) -> i32; }\nimpl Pt for i32 { fn t(&self) -> i32 { *self } }\n"
HAND += [
    v13("x48_deny_iface_fn_result", P_ + "#[deny(private_interfaces)]\npub fn mk() -> P { P { v: 48 } }", "mk().v"),
    v13("x49_deny_iface_private_fn_ok", P_ + "#[deny(private_interfaces)]\nfn mk() -> P { P { v: 49 } }", "mk().v"),
    v13("x50_deny_iface_crate_type_crate_fn_ok",
        "pub(crate) struct P { pub v: i32 }\n#[deny(private_interfaces)]\npub(crate) fn mk() -> P { P { v: 50 } }", "mk().v"),
    v13("x51_deny_iface_crate_type_pub_fn",
        "pub(crate) struct P { pub v: i32 }\n#[deny(private_interfaces)]\npub fn mk() -> P { P { v: 51 } }", "mk().v"),
    v13("x52_deny_iface_pub_field", P_ + "#[deny(private_interfaces)]\npub struct W { pub p: P }", "W { p: P { v: 52 } }.p.v"),
    v13("x53_deny_iface_private_field_ok", P_ + "#[deny(private_interfaces)]\npub struct W { p: P }", "W { p: P { v: 53 } }.p.v"),
    v13("x54_deny_iface_method_param", P_ + "pub struct S { pub n: i32 }\n#[deny(private_interfaces)]\n"
        "impl S { pub fn m(&self, p: P) -> i32 { p.v + self.n } }", "S { n: 4 }.m(P { v: 50 })"),
    v13("x55_deny_iface_alias", P_ + "#[deny(private_interfaces)]\npub type A = P;", "let p: A = P { v: 55 }; p.v"),
    v13("x56_deny_iface_opaque_bound", PT_ + "#[deny(private_interfaces)]\npub fn mk() -> impl Pt { 56 }", "mk().t()"),
    v13("x57_deny_iface_trait_method", P_ + "#[deny(private_interfaces)]\npub trait T { fn m(&self) -> P; }\n"
        "impl T for i32 { fn m(&self) -> P { P { v: *self } } }", "57.m().v"),
    v13("x58_deny_bounds_fn", PT_ + "#[deny(private_bounds)]\npub fn g<X: Pt>(x: X) -> i32 { x.t() }", "g(58)"),
    v13("x59_deny_bounds_where", PT_ + "#[deny(private_bounds)]\npub fn g<X>(x: X) -> i32 where X: Pt { x.t() }", "g(59)"),
    v13("x60_deny_bounds_pub_trait_ok", "pub trait Pt { fn t(&self) -> i32; }\nimpl Pt for i32 { fn t(&self) -> i32 { *self } }\n"
        "#[deny(private_bounds)]\npub fn g<X: Pt>(x: X) -> i32 { x.t() }", "g(60)"),
    v13("x61_deny_bounds_supertrait", PT_ + "#[deny(private_bounds)]\npub trait T: Pt {}\nimpl T for i32 {}", "61.t()"),
    v13("x62_deny_bounds_impl_header", PT_ + "pub struct G<X> { pub x: X }\n#[deny(private_bounds)]\n"
        "impl<X: Pt> G<X> { pub fn get(&self) -> i32 { self.x.t() } }", "G { x: 62 }.get()"),
    v13("x63_deny_bounds_struct", PT_ + "#[deny(private_bounds)]\npub struct G<X: Pt> { pub x: X }", "G { x: 63 }.x.t()"),
    v13("x64_deny_iface_bound_is_bounds_ok", PT_ + "#[deny(private_interfaces)]\npub fn g<X: Pt>(x: X) -> i32 { x.t() }", "g(64)"),
    v13("x65_deny_iface_const", P_ + "#[deny(private_interfaces)]\npub const C: P = P { v: 65 };", "C.v"),
    v13("x66_warn_iface_fn_result_ok", P_ + "pub fn mk() -> P { P { v: 66 } }", "mk().v"),
    v13("x67_warn_bounds_fn_ok", PT_ + "pub fn g<X: Pt>(x: X) -> i32 { x.t() }", "g(67)"),
]

# A body is checked where it is DEFINED (rustc: privacy is a property of the definition site,
# checked once there): a trait's default method, a generic fn or method, a blanket impl, each in
# package `a.b` and naming a.b's private items, used from an unrelated package `x` (`_x`) and
# from another module (`_other`). Every program compiles in rustc.
def xdef(name, items, site_items, body):
    rlib = f"pub mod a {{ pub mod b {{ {items} }} }}"
    run = f"pub fn run() -> i32 {{ {body} }}"
    return [(name + "_x", "XDEF", {"a.b": items, "x": f"use a.b;\n{site_items}\n{run}"}, "x",
             f"{rlib} pub mod x {{ use crate::a::b::*; {site_items} {run} }}", None),
            (name + "_other", "XDEF", {"a.b": items}, ("other", f"use a.b;\n{site_items}", body), rlib,
             f"use vlib::a::b::*;\n{site_items}\n{run.replace('pub fn', 'fn')}")]


L_ = "pub struct L { pub v: i32 }"
L_IMPL = L_ + "\nimpl Tr for L {}"
L_RUN = "let l = L { v: 0 }; l.t()"


def xdflt(name, items, dbody):
    return xdef(name, f"{items}\npub trait Tr {{ fn t(&self) -> i32 {{ {dbody} }} }}", L_IMPL, L_RUN)


HAND += [
    *xdflt("y01_dflt_field", "pub struct P { v: i32 }\npub fn mkp() -> P { P { v: 101 } }", "mkp().v"),
    *xdflt("y02_dflt_fn", "fn h() -> i32 { 102 }", "h()"),
    *xdflt("y03_dflt_const", "const C: i32 = 103;", "C"),
    *xdflt("y04_dflt_static", "static S: i32 = 104;", "S"),
    *xdflt("y05_dflt_method", "pub struct P { pub v: i32 }\nimpl P { fn m(&self) -> i32 { self.v } }", "P { v: 105 }.m()"),
    *xdflt("y06_dflt_assoc_fn", "pub struct P { pub v: i32 }\nimpl P { fn new() -> i32 { 106 } }", "P::new()"),
    *xdflt("y07_dflt_assoc_const", "pub struct P { pub v: i32 }\nimpl P { const K: i32 = 107; }", "P::K"),
    *xdflt("y08_dflt_struct_lit", "pub struct P { v: i32 }", "let p = P { v: 108 }; p.v"),
    *xdflt("y09_dflt_tfield", "pub struct T(i32);\npub fn mkt() -> T { T(109) }", "mkt().0"),
    *xdflt("y10_dflt_tctor", "pub struct T(i32);", "let t = T(110); t.0"),
    *xdflt("y11_dflt_priv_type", "struct Q { v: i32 }", "let q: Q = Q { v: 111 }; q.v"),
    *xdflt("y12_dflt_priv_trait", "trait Pt { fn pt(&self) -> i32; }\nimpl Pt for i32 { fn pt(&self) -> i32 { *self } }",
           "let n: i32 = 112; n.pt()"),
    *xdflt("y13_dflt_priv_enum", "enum E { A, B }", "match E::B { E::A => 1, _ => 113 }"),
    *xdflt("y14_dflt_closure", "fn h() -> i32 { 114 }", "let f = || h(); f()"),
    *xdflt("y15_dflt_field_pat", "pub struct P { v: i32 }\npub fn mkp() -> P { P { v: 115 } }", "let P { v } = mkp(); v"),
    *xdflt("y16_dflt_alias", "type A = i32;", "let a: A = 116; a"),
    *xdflt("y17_dflt_generic_priv_fn", "fn h<X: ?Sized>(x: &X) -> i32 { 117 }", "h(self)"),
    *xdef("y18_dflt_assoc_const_default", "const C: i32 = 118;\npub trait Tr { const K: i32 = C; }", L_IMPL, "<L as Tr>::K"),
    *xdef("y19_dflt_generic_method", "fn h() -> i32 { 119 }\npub trait Tr { fn t<X>(&self, x: X) -> i32 { h() } }",
          L_IMPL, "let l = L { v: 0 }; l.t(1)"),
    *xdef("y20_generic_fn", "fn h() -> i32 { 120 }\npub fn g<X>(x: X) -> i32 { h() }", L_, "g(L { v: 0 })"),
    *xdef("y21_generic_method", "fn h() -> i32 { 121 }\npub struct W<X> { pub x: X }\nimpl<X> W<X> { pub fn k(&self) -> i32 { h() } }",
          L_, "let w = W { x: L { v: 0 } }; w.k()"),
    *xdef("y22_blanket_impl", "fn h() -> i32 { 122 }\npub trait Mk {}\npub trait Tr { fn t(&self) -> i32; }\n"
          "impl<X: Mk> Tr for X { fn t(&self) -> i32 { h() } }", L_ + "\nimpl Mk for L {}", L_RUN),
    *xdef("y23_generic_fn_priv_field", "pub struct P<X> { x: X, v: i32 }\npub fn mk<X>(x: X) -> P<X> { P { x: x, v: 123 } }\n"
          "pub fn g<X>(p: &P<X>) -> i32 { p.v }", L_, "let p = mk(L { v: 0 }); g(&p)"),
    *xdef("y24_generic_fn_priv_type", "struct Q<X> { x: X }\npub fn g<X>(x: X) -> i32 { let q = Q { x: x }; 124 }", L_, "g(L { v: 0 })"),
    *xdef("y25_generic_trait_bound_priv", "fn h() -> i32 { 125 }\npub trait Tr { fn t(&self) -> i32; }\n"
          "pub fn g<X: Tr>(x: &X) -> i32 { x.t() + h() }", L_ + "\nimpl Tr for L { fn t(&self) -> i32 { self.v } }", "g(&L { v: 0 })"),
    # a name in the body resolves where it is written, not where it is used: the site's own `h`
    *xdef("y26_dflt_name_resolves_at_def", "fn h() -> i32 { 126 }\npub trait Tr { fn t(&self) -> i32 { h() } }",
          L_IMPL + "\nfn h() -> i32 { 999 }", L_RUN),
    *xdef("y27_generic_name_resolves_at_def", "fn h() -> i32 { 127 }\npub fn g<X>(x: X) -> i32 { h() }",
          L_ + "\nfn h() -> i32 { 999 }", "g(L { v: 0 })"),
    # a constant's VALUE is a body too: an associated const (inherent, trait impl) or a const / static
    *xdef("y28_inherent_assoc_const_value", "const C: i32 = 128;\npub struct P { pub v: i32 }\nimpl P { pub const K: i32 = C; }",
          L_, "P::K"),
    *xdef("y29_impl_assoc_const_value", "const C: i32 = 129;\npub trait Tr { const K: i32; }\npub struct P { pub v: i32 }\n"
          "impl Tr for P { const K: i32 = C; }", L_, "<P as Tr>::K"),
    *xdef("y30_const_value", "const C: i32 = 130;\npub const D: i32 = C;", L_, "D"),
    *xdef("y31_static_value", "const C: i32 = 131;\npub static D: i32 = C;", L_, "D"),
    *xdef("y32_inherent_assoc_const_name_resolves_at_def",
          "const C: i32 = 132;\npub struct P { pub v: i32 }\nimpl P { pub const K: i32 = C; }", L_ + "\nconst C: i32 = 999;", "P::K"),
    *xdef("y33_dflt_assoc_const_name_resolves_at_def", "const C: i32 = 133;\npub trait Tr { const K: i32 = C; }",
          L_IMPL + "\nconst C: i32 = 999;", "<L as Tr>::K"),
    *xdef("y34_assoc_const_value_array_len", "const C: usize = 4;\npub struct P { pub v: i32 }\nimpl P { pub const K: usize = C; }",
          L_, "let a = [134i32; P::K]; a[3]"),
    *xdef("y36_assoc_const_value_pattern", "const C: i32 = 4;\npub struct P { pub v: i32 }\nimpl P { pub const K: i32 = C; }",
          L_, "match 4 { P::K => 136, _ => 0 }"),
    *xdef("y35_dflt_sig_priv_type", "struct Q { v: i32 }\npub trait Tr { fn q(&self) -> Option<Q> { None } "
          "fn t(&self) -> i32 { match self.q() { Some(q) => q.v, None => 135 } } }", L_IMPL, L_RUN),
    # the default body's `Self` is the site's PRIVATE type: the body is checked generic over `Self`
    *xdef("y38_dflt_self_is_site_private_type", "pub trait Tr { fn t(&self) -> i32 { let s: &Self = self; let o = Some(s); 138 } }",
          "struct L { v: i32 }\nimpl Tr for L {}", L_RUN),
]

HAND_CLASS = {h[0]: h[1] for h in HAND}
# Not a visibility class: `--emit-module` of a trait whose default body holds a closure, with no impl
# of the trait in the module, is an ICE ("writes LProgram state ... the LIR document does not carry").
HAND_CLASS["y14_dflt_closure_other"] = "DFLT_CLOSURE_ICE"


def hand_program(h):
    name, _, pk, site, rtree, rrun = h
    lg = {lpath(p): f"package {p};\n{t}\n" for p, t in pk.items()}
    lg["m.module"] = MANIFEST
    if isinstance(site, tuple):
        _, use, body = site
        lg["main.logos"] = LOGOS_MAIN_OTHER.format(use=use, items="", body=body)
        rs = {"lib.rs": RUST_HDR + rtree + "\n", "main.rs": RUST_HDR + rrun + "\nfn main() { println!(\"{}\", run()); }\n"}
    else:
        lg["main.logos"] = LOGOS_MAIN_RUN.format(p=site)
        rs = {"main.rs": RUST_HDR + rtree + f"\nfn main() {{ println!(\"{{}}\", crate::{site.replace('.', '::')}::run()); }}\n"}
    return rs, lg


# ── TIERS ───────────────────────────────────────────────────────────────────
def all_configs():
    cs = [dict(zip(AXIS_ORDER, v)) for v in itertools.product(list(K), [v[0] for v in VIS], SITES, FORMS)]
    return [c for c in cs if feasible(c)]


def tier_tasks(tier):
    cs = all_configs()
    if tier == "smoke":
        cs = sorted(H.pairwise(cs, order=AXIS_ORDER)[0], key=cid)
    return [(cid(c), *program(c)) for c in cs] + [(h[0], *hand_program(h)) for h in HAND]


def digest(tasks):
    h = hashlib.sha256()
    for name, rs, lg in sorted(tasks, key=lambda t: t[0]):
        for part in [name] + [x for f in (rs, lg) for p in sorted(f) for x in (p, f[p])]:
            h.update(part.encode())
            h.update(b"\0")
    return h.hexdigest()


# ── RUNNING ─────────────────────────────────────────────────────────────────
# Any `error` diagnostic is a refusal, whatever the exit code: `--emit-module` exits 0 and
# writes the archive when one of several files fails to parse (ADR 0054 §Out of scope).
ERROR_LINE = re.compile(r"\berror\b")


def write(d, files):
    for p, t in files.items():
        os.makedirs(os.path.dirname(os.path.join(d, p)), exist_ok=True)
        open(os.path.join(d, p), "w").write(t)


@H.cached_rust
def run_rust(d, files):
    write(d, files)
    rc = lambda *a: H.sh([H.RUSTC, "--edition", "2021", "-A", "warnings", "-C", "opt-level=0",  # noqa: E731
                          "-C", "debuginfo=0", *a], cwd=d)
    if "lib.rs" in files:
        r, _, err = rc("--crate-type", "lib", "--crate-name", "vlib", "lib.rs", "-o", "libvlib.rlib")
        if r != 0:
            return {"compiled": False, "err": err[-3000:]}
        r, _, err = rc("main.rs", "--extern", "vlib=libvlib.rlib", "-o", "main.rsbin")
    else:
        r, _, err = rc("main.rs", "-o", "main.rsbin")
    if r != 0:
        return {"compiled": False, "err": err[-3000:]}
    r, out, _ = H.sh([os.path.join(d, "main.rsbin")], timeout=20)
    return {"compiled": True, "rc": r, "out": out}


def run_logos(d, files):
    write(d, files)
    msg = ""
    for cmd in (["--emit-module", "m.module", "-o", "libvism.a"], ["main.logos", "-l", "libvism.a", "-o", "main.o"]):
        rc, out, err = H.sh([H.LOGOSC, *cmd, "-L", H.LIBDIR], cwd=d)
        msg += out + err
        if rc != 0 or ERROR_LINE.search(out + err):
            ice = rc == "TIMEOUT" or (isinstance(rc, int) and (rc < 0 or rc >= 128)) or bool(H.ICE_PAT.search(msg))
            return {"compiled": False, "ice": ice, "rc": rc, "err": msg[-6000:]}
    binp = os.path.join(d, "main.bin")
    lrc, _, lerr = H.sh(["cc", os.path.join(d, "main.o"), "-Wl,--start-group", *H.archives(), os.path.join(d, "libvism.a"),
                         "-Wl,--end-group", "-lpthread", "-lm", "-lstdc++", "-Wl,--gc-sections",
                         "-Wl,--allow-multiple-definition", "-o", binp])
    if lrc != 0:
        return {"compiled": False, "ice": True, "rc": "LINK", "err": "LINK_FAIL\n" + lerr[-3000:]}
    rc, out, err = H.sh([binp], timeout=20)
    return {"compiled": True, "rc": rc, "out": out, "stderr": err[-2000:]}


def check_one(task, workdir, keep):
    name, rsrc, lsrc = task
    d = os.path.join(workdir, name)
    rs = run_rust(os.path.join(d, "R"), rsrc)
    lg = run_logos(os.path.join(d, "L"), lsrc)
    if rs["compiled"]:
        kind, v = "valid", H.verdict_valid(rs, lg)
    else:
        kind = "invalid"
        v = "ADMITS" if lg["compiled"] else ("ICE" if lg["ice"] else "BOTH_REFUSE")
    if not keep and v in H.GOOD:
        shutil.rmtree(d, ignore_errors=True)
    return {"name": name, "kind": kind, "verdict": v, "rust": rs, "logos": lg}


# ── CLASSES (ADR 0054 §Census) ──────────────────────────────────────────────
# A failing program's class: the grid classes (G_CHILD_PRIV a child refused a private item;
# G_SELF / G_SUPER / G_IN a restricted item admitted beyond its scope) or V1..V14 of the
# deviations table. Labels ledger rows; never decides a verdict. First match wins.
FIELDS = {"field_read", "field_lit", "field_pat", "tfield", "tctor_field"}
CLASS_RULES = [
    ("V2", lambda k, v, s, sig: k in ("tfield", "tctor_field") and "syntax error" in sig),
    ("V4", lambda k, v, s, sig: k == "assoc_const" and "syntax error" in sig),
    ("V12", lambda k, v, s, sig: "undefined variable" in sig),
    ("V10", lambda k, v, s, sig: k.startswith("tpriv_")),
    ("G_CHILD_PRIV", lambda k, v, s, sig: v == "priv" and s == "child"),
    ("V1", lambda k, v, s, sig: k in FIELDS),
    ("V3", lambda k, v, s, sig: k == "assoc_const"),
    ("V5", lambda k, v, s, sig: k in ("trait_call", "trait_bound")),
    ("V6", lambda k, v, s, sig: k == "alias"),
    ("G_SELF", lambda k, v, s, sig: v == "self"),
    ("G_SUPER", lambda k, v, s, sig: v == "super"),
    ("G_IN", lambda k, v, s, sig: v == "in_a"),
]


def class_of(r):
    n = r["name"]
    if n in HAND_CLASS:
        return HAND_CLASS[n]
    k, v, s, _ = n.split(".")
    sig = H.signature(r)
    return next((cl for cl, f in CLASS_RULES if f(k, v, s, sig)), "UNCLASSIFIED")


def emit(name):
    t = next(t for t in tier_tasks("full") if t[0] == name)
    for side, files in (("Rust", t[1]), ("Logos", t[2])):
        for p, x in sorted(files.items()):
            print(f"// ---- {side} {p}\n{x}")


# ── MAIN ────────────────────────────────────────────────────────────────────
def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--tier", choices=["smoke", "full"], default="smoke")
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 8)
    ap.add_argument("--only", action="append", default=[], help="program id (repeatable)")
    for f in ("--keep", "--list", "--digest"):
        ap.add_argument(f, action="store_true")
    for f in ("--workdir", "--json", "--emit", "--digest-file", "--ledger", "--write-ledger"):
        ap.add_argument(f, default=None)  # --emit ID: print both sides of one program and exit
    a = ap.parse_args()
    if a.emit:
        return emit(a.emit) or 0
    tasks = tier_tasks(a.tier)
    if a.digest:
        return print(digest(tasks)) or 0
    if a.digest_file:
        want, got = open(a.digest_file).read().split()[0], digest(tasks)
        if want != got:
            print(f"FAIL: corpus digest {got} != committed {want} ({a.digest_file}).\n"
                  f"      Regenerate deliberately (visgen.py --tier {a.tier} --digest), re-measure,\n"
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
    workdir = a.workdir or tempfile.mkdtemp(prefix="visx_")
    os.makedirs(workdir, exist_ok=True)
    canary = check_one(("canary_" + cid(BASELINE), *program(BASELINE)), workdir, False)
    if canary["verdict"] != "AGREE":
        print(f"GATE BROKEN: the canary {cid(BASELINE)} is {canary['verdict']}: {H.signature(canary)}")
        return 4
    print(f"# {ver}\n# {rver}\n# tier {a.tier}: {len(tasks)} programs, workdir {workdir}", flush=True)
    with ThreadPoolExecutor(a.jobs) as ex:
        results = list(ex.map(lambda t: check_one(t, workdir, a.keep), tasks))
    ver2 = subprocess.run([H.LOGOSC, "--version"], capture_output=True, text=True).stdout.strip()
    broken = [r["name"] for r in results if H.TOOLCHAIN_PAT.search(r["logos"].get("err", ""))]
    if ver2 != ver or broken:
        print(f"GATE BROKEN: logosc changed ({ver} -> {ver2}) or the toolchain failed ({broken[:1]}); rerun")
        return 4
    bad = [r for r in results if r["verdict"] not in H.GOOD]
    counts = dict(Counter(r["verdict"] for r in results))
    print("# verdicts: " + ", ".join(f"{k} {v}" for k, v in sorted(counts.items())))
    print("# open failures by class: " + ", ".join(f"{k} {v}" for k, v in sorted(Counter(map(class_of, bad)).items())))
    groups = {}
    for r in bad:
        groups.setdefault((r["verdict"], class_of(r), H.signature(r)), []).append(r["name"])
    for (v, cl, s), names in sorted(groups.items(), key=lambda kv: (-len(kv[1]), kv[0])):
        print(f"{len(names):5d}  {v:8s} {cl:13s} {s}\n       e.g. {sorted(names)[0]}")
    if a.json:
        json.dump({"logosc": ver, "rustc": rver, "counts": counts, "results": results}, open(a.json, "w"), indent=1)
    if a.write_ledger:
        with open(a.write_ledger, "a") as f:
            for r in sorted(bad, key=lambda r: (class_of(r), r["name"])):
                f.write(f"{r['name']} {r['verdict']} {class_of(r)}\n")
    if a.ledger:
        rows = H.read_ledger(a.ledger)
        all_names = {t[0] for t in tier_tasks("full")}
        drift = H.ledger_check(results, rows, {t[0] for t in tasks}, all_names, cluster=class_of)
        for r in bad:  # the class is part of the row: a reclassified failure is drift too
            if r["name"] in rows and rows[r["name"]] == (r["verdict"], rows[r["name"]][1]) and rows[r["name"]][1] != class_of(r):
                drift.append(f"CLASS   {r['name']} ledger {rows[r['name']][1]} now {class_of(r)}")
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
