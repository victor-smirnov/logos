#!/usr/bin/env python3
"""slope.py <out-dir>: least-squares slope against N of every column of phases.tsv,
trace.tsv and time.tsv (per archive), largest first; then the functions whose
self Ir grows most from the smallest to the largest N (cg_<prog>_<N>.self)."""
import collections
import glob
import os
import re
import sys

d = sys.argv[1]


def fit(pts):
    n = len(pts)
    mx = sum(x for x, _ in pts) / n
    my = sum(y for _, y in pts) / n
    sxx = sum((x - mx) ** 2 for x, _ in pts)
    return (sum((x - mx) * (y - my) for x, y in pts) / sxx) if sxx else 0.0


def table(path, key_cols, val_from):
    rows = [l.rstrip("\n").split("\t") for l in open(path)]
    head, rows = rows[0], rows[1:]
    series = collections.defaultdict(list)
    for r in rows:
        if head[2] == "phase":   # long form: prog N phase ms
            series[(r[0], r[2])].append((int(r[1]), float(r[3])))
        else:
            for c in range(2, len(head)):
                series[(r[0], head[c])].append((int(r[1]), float(r[c])))
    return series


for name, unit in (("phases.tsv", "Ir"), ("trace.tsv", "ms"), ("time.tsv", "")):
    p = os.path.join(d, name)
    if not os.path.exists(p):
        continue
    s = table(p, 2, 2)
    print(f"== {name}: value at each N, slope per archive")
    out = []
    for (prog, col), pts in s.items():
        pts.sort()
        out.append((prog, fit(pts), col, pts))
    out.sort(key=lambda t: (t[0], -t[1]))
    for prog, sl, col, pts in out:
        vals = "  ".join(f"N={x}:{y:,.0f}" if y >= 100 else f"N={x}:{y:g}" for x, y in pts)
        print(f"{prog:3} {col:34} slope {sl:>14,.2f}/archive   {vals}")

fn_re = re.compile(r"^\s*([0-9,]+)\s+\([^)]*\)\s+(\S.*)$")


def selfcost(path):
    acc = collections.Counter()
    for l in open(path, errors="replace"):
        m = fn_re.match(l)
        if m and "PROGRAM TOTALS" not in l:
            f = re.sub(r" \[[^\]]*\]$", "", m.group(2))
            f = re.sub(r"\(.*", "", f)
            acc[f] += int(m.group(1).replace(",", ""))
    return acc


for prog in ("hw", "vp"):
    fs = sorted(glob.glob(os.path.join(d, f"cg_{prog}_*.self")), key=lambda f: int(re.findall(r"_(\d+)\.self$", f)[0]))
    if len(fs) < 2:
        continue
    lo, hi = fs[0], fs[-1]
    nlo, nhi = (int(re.findall(r"_(\d+)\.self$", f)[0]) for f in (lo, hi))
    a, b = selfcost(lo), selfcost(hi)
    delta = sorted(((b[k] - a.get(k, 0), k) for k in b), reverse=True)[:30]
    print(f"== {prog}: self Ir growth N={nlo} -> N={nhi}, per archive")
    for v, k in delta:
        print(f"{v / max(1, nhi - nlo):>14,.0f}  {k[:150]}")
