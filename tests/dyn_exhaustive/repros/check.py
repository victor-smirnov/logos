#!/usr/bin/env python3
"""repros/check.py [ID...] — run each minimal repro under rustc and logosc.

Each repro is a pair `<id>.rs` / `<id>.logos` (the same text, two headers, as
dyngen.py writes them) plus `<id>.rustc`, rustc's recorded answer: `rc <n>`
followed by stdout, or `refuses <first error line>`. This script recomputes
rustc's answer (a drifted `.rustc` is reported) and prints what logosc does
now. It asserts nothing about logosc: a repro that now agrees is a cluster
closing, to be recorded in ../failures.ledger and CENSUS.md.

  --write   rewrite the `.rustc` files from a fresh rustc run
"""
import os, re, sys, tempfile
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import dyngen as d


def answer(r):
    if not r["compiled"]:
        m = re.search(r"^error(\[E\d+\])?: .*$", r.get("err", ""), re.M)
        return "refuses " + (m.group(0) if m else "?")
    return f"rc {r['rc']}\n{r['out']}"


def main():
    write = "--write" in sys.argv
    ids = [a for a in sys.argv[1:] if not a.startswith("--")]
    if not ids:
        ids = sorted(f[:-3] for f in os.listdir(HERE) if f.endswith(".rs"))
    bad = 0
    for i in ids:
        wd = tempfile.mkdtemp(prefix="dynrepro_")
        rs = d.run_rust(wd, open(os.path.join(HERE, i + ".rs")).read())
        lg = d.run_logos(wd, open(os.path.join(HERE, i + ".logos")).read())
        want = answer(rs)
        path = os.path.join(HERE, i + ".rustc")
        if write:
            open(path, "w").write(want)
        elif open(path).read() != want:
            print(f"!! {i}: rustc's answer drifted from {i}.rustc")
            bad = 1
        if lg["compiled"]:
            got = f"rc {lg['rc']}\n{lg['out']}"
            v = ("AGREE" if got == want else "DIFFERS") if rs["compiled"] else "ADMITS"
        else:
            v = "ICE" if lg["ice"] else "REFUSES"
            got = "refuses " + next((l for l in lg["err"].splitlines()
                                     if "error" in l or "internal" in l), "?")
        print(f"{i:52s} rustc: {want.splitlines()[0]:42.42s} logos: {v:8s} {got.splitlines()[0][:110]}")
    return bad


if __name__ == "__main__":
    sys.exit(main())
