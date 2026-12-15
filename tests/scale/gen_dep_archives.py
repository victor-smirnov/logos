#!/usr/bin/env python3
"""ADR 0046 R1: N synthetic dependency modules for the compile-cost scaling benchmark.

    gen_dep_archives.py <out-dir> <n> [--packages P] [--items I]

Writes <out-dir>/sd<k>/sd<k>.module and its sources for k in 0..n-1. Module k
has P packages `sd<k>.p<j>`; each package has I item groups. A group is a
concrete and a generic struct, a concrete and a generic enum, a trait with a
default method, impls of it for both structs, a blanket impl of a second trait,
inherent impls, and concrete and generic functions that call each other and
the previous package. Every module depends on logos-lang and logos-std only.
The default size (P=20, I=8) is about 2,000 functions and 20,000 lines per
module, of the order of liblogos-lang (70 files, 23,314 lines, ~1,900 fns).
The output is deterministic in (n, P, I).
"""
import argparse
import os


def group(k, j, i):
    t = f"K{k}P{j}I{i}"
    return f"""
pub struct S{t} {{ pub a: i64, pub b: i64, pub c: bool }}

pub struct G{t}<T> {{ pub v: T, pub n: i64 }}

pub enum E{t} {{ Zero, One(i64), Two(i64, i64), Named {{ x: i64, y: bool }} }}

pub enum H{t}<T> {{ Nothing, Some(T), Pair(T, T) }}

pub trait Tr{t} {{
    fn weight(&self) -> i64;
    fn doubled(&self) -> i64 {{ return self.weight() * 2i64; }}
}}

pub trait Bl{t} {{
    fn tag_of(&self) -> i64;
}}

impl<T> Bl{t} for T {{
    fn tag_of(&self) -> i64 {{ return {i + 1}i64; }}
}}

impl Tr{t} for S{t} {{
    fn weight(&self) -> i64 {{
        if self.c {{ return self.a + self.b; }}
        return self.a - self.b;
    }}
}}

impl<T> Tr{t} for G{t}<T> {{
    fn weight(&self) -> i64 {{ return self.n * 3i64; }}
}}

impl S{t} {{
    pub fn new(a: i64, b: i64) -> S{t} {{ return S{t} {{ a: a, b: b, c: a > b }}; }}
    pub fn sum(&self) -> i64 {{ return self.a + self.b; }}
    pub fn scale(&mut self, f: i64) {{ self.a = self.a * f; self.b = self.b * f; }}
}}

impl<T: Copy> G{t}<T> {{
    pub fn get(&self) -> T {{ return self.v; }}
    pub fn bump(&mut self) {{ self.n = self.n + 1i64; }}
}}

impl E{t} {{
    pub fn value(&self) -> i64 {{
        match self {{
            E{t}::Zero => 0i64,
            E{t}::One(a) => *a,
            E{t}::Two(a, b) => *a + *b,
            E{t}::Named {{ x, y }} => {{ if *y {{ *x }} else {{ 0i64 - *x }} }},
        }}
    }}
}}

pub fn count{t}<T>(h: &H{t}<T>) -> i64 {{
    match h {{
        H{t}::Nothing => 0i64,
        H{t}::Some(_) => 1i64,
        H{t}::Pair(_, _) => 2i64,
    }}
}}

pub fn total{t}<T: Tr{t}>(xs: &Vec<T>) -> i64 {{
    let mut s: i64 = 0i64;
    for x in xs.iter() {{ s = s + x.weight() + x.doubled(); }}
    return s;
}}

pub fn mix{t}(n: i64) -> i64 {{
    let mut v: Vec<S{t}> = Vec::new();
    let mut i: i64 = 0i64;
    while i < n {{
        v.push(S{t}::new(i, n - i));
        i = i + 1i64;
    }}
    let e = E{t}::Two(n, 2i64);
    let g = G{t} {{ v: n, n: 4i64 }};
    return total{t}(&v) + e.value() + g.get() + g.weight() + n.tag_of() + count{t}(&H{t}::Pair(1i64, 2i64));
}}

pub fn fold{t}(xs: &Vec<i64>, seed: i64) -> i64 {{
    let mut acc = seed;
    for x in xs.iter() {{
        if *x % 2i64 == 0i64 {{ acc = acc + *x; }} else {{ acc = acc * 3i64 - *x; }}
    }}
    return acc + mix{t}(3i64);
}}
"""


def package(k, j, items):
    body = "".join(group(k, j, i) for i in range(items))
    uses = "" if j == 0 else f"\nuse sd{k}.p{j - 1};\n"
    link = "" if j == 0 else f"\npub fn chain_K{k}P{j}(n: i64) -> i64 {{ return mix_K{k}P{j - 1}(n) + mixK{k}P{j - 1}I0(n); }}\n"
    tail = f"\npub fn mix_K{k}P{j}(n: i64) -> i64 {{ return mixK{k}P{j}I0(n) + {items}i64; }}\n"
    return f"package sd{k}.p{j};\n{uses}{body}{tail}{link}"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out")
    ap.add_argument("n", type=int)
    ap.add_argument("--packages", type=int, default=20)
    ap.add_argument("--items", type=int, default=8)
    a = ap.parse_args()
    for k in range(a.n):
        d = os.path.join(a.out, f"sd{k}")
        os.makedirs(d, exist_ok=True)
        with open(os.path.join(d, f"sd{k}.module"), "w") as f:
            f.write(f"module sd{k}\nid sd{k}_scale\nversion 0.1\nroot {d}/\n"
                    "depends logos-lang\ndepends logos-std\n")
        for j in range(a.packages):
            with open(os.path.join(d, f"p{j}.logos"), "w") as f:
                f.write(package(k, j, a.items))


if __name__ == "__main__":
    main()
