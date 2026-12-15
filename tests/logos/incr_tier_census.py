#!/usr/bin/env python3
"""ADR 0033 I0 — census of the compiled incremental tier.

Every element of the tier is measured from the tree and must carry a row in the
ledger with its FATE under ADR 0033 D1-D10; every ledger row must name an
element that still exists. A fate is a decision, so the ledger is written by
hand (there is no --write): a new element fails the gate until someone decides.

Populations (each by a property of the tree, not by a list):
  GROUND   every `pub fn IR_/RT_/DR_/RI_<NAME>() -> i32` (stdlib/mem/wql): the
           admission / retraction / DRed / row-identity grounds;
  DERIVED  every suffix a query fn name is derived with
           (`prep_derived_name(<fn>, "<suffix>", ...)` in stdlib): the handle
           surface, and the one-shot names beside it;
  FIXTURE  every file under tests/ and examples/ that opens a handle
           (`<q>_incremental(`);
  GATE     every lt registry entry whose arguments name a FIXTURE, or whose
           script (outside comments) reads a tier artifact (TIER_TOKENS);
  EMITTER  the tier's own functions (D10), checked to still be defined;
  GATEX    a gate whose dependence on the tier no token shows (added by hand),
           checked to still be registered.

Usage: incr_tier_census.py <repo> <ledger>
"""
import os
import re
import sys

FATES = {'DELETE', 'PORT', 'REDERIVE', 'REPLACE', 'MOVE', 'KEEP'}
# The tier's own artifacts as a gate script would read them: emitted handle and
# driver names, the state arrays, the planner's incremental facts, the oracle's
# incremental snapshot floors.
TIER_TOKENS = re.compile(r'_incremental\b|_epoch_in\b|__gk\b|incremental rule=|ISNAP_|incremental snapshot')
ROWS = {'I2', 'I3', 'I4', 'I5', 'I6', 'I7', 'I8', 'I9', '-'}


def read(p):
    return open(p, errors='replace').read()


def files_under(repo, top, exts):
    for d, _, fs in os.walk(os.path.join(repo, top)):
        for f in fs:
            if f.endswith(exts):
                p = os.path.join(d, f)
                yield os.path.relpath(p, repo), p


def measure(repo):
    pop = {}
    for rel, p in files_under(repo, 'stdlib/mem/wql', ('.logos',)):
        for name in re.findall(r'^pub fn ((?:IR|RT|DR|RI)_[A-Z0-9_]+)\(\)\s*->\s*i32', read(p), re.M):
            pop[('GROUND', name)] = rel
    for rel, p in files_under(repo, 'stdlib', ('.logos',)):
        for suf in re.findall(r'prep_derived_name\([^,]+,\s*"([^"]+)"', read(p)):
            pop[('DERIVED', suf)] = rel
    fixtures = set()
    for top in ('tests', 'examples'):
        for rel, p in files_under(repo, top, ('.logos',)):
            if re.search(r'[A-Za-z0-9]_incremental\(', read(p)):
                fixtures.add(rel)
                pop[('FIXTURE', rel)] = rel
    reg = read(os.path.join(repo, 'tests/lt_registry.py'))
    for m in re.finditer(r"T\('([^']+)'(?:\s*%\s*\w+)?,\s*\[(.*?)\]", reg, re.S):
        name, args = m.group(1), m.group(2)
        hits = [f for f in fixtures if os.path.basename(f) in args]
        uses = False
        for script in re.findall(r"\{tsrc\}/([A-Za-z0-9_]+\.(?:sh|py))", args):
            sp = os.path.join(repo, 'tests/logos', script)
            if os.path.exists(sp) and script != 'incr_tier_census.py':
                code = '\n'.join(l for l in read(sp).splitlines() if not l.lstrip().startswith('#'))
                uses = uses or bool(TIER_TOKENS.search(code))
        if hits or uses:
            pop[('GATE', name)] = 'tests/lt_registry.py'
    return pop


def emitter_defined(repo, name):
    rx = re.compile(r'^(?:pub\s+)?(?:fn|struct)\s+' + re.escape(name) + r'\b', re.M)
    for rel, p in files_under(repo, 'stdlib/mem/wql', ('.logos',)):
        if rx.search(read(p)):
            return True
    return False


def main():
    repo, ledger = sys.argv[1], sys.argv[2]
    pop = measure(repo)
    rows = {}
    bad = []
    for n, line in enumerate(read(ledger).splitlines(), 1):
        if not line.strip() or line.startswith('#'):
            continue
        cols = line.split('\t')
        if len(cols) < 4:
            bad.append(f'line {n}: expected KIND<TAB>NAME<TAB>FATE<TAB>ROW<TAB>note')
            continue
        kind, name, fate, row = cols[:4]
        if fate not in FATES:
            bad.append(f'line {n}: fate `{fate}` is not one of {sorted(FATES)}')
        if row not in ROWS:
            bad.append(f'line {n}: row `{row}` is not one of {sorted(ROWS)}')
        if (kind, name) in rows:
            bad.append(f'line {n}: {kind} {name} has two rows')
        rows[(kind, name)] = (fate, row)
    for key in sorted(pop):
        if key not in rows:
            bad.append(f'unclassified {key[0]} {key[1]} ({pop[key]}): give it a fate')
    for key in sorted(rows):
        kind, name = key
        if kind == 'EMITTER':
            if not emitter_defined(repo, name):
                bad.append(f'EMITTER {name} is no longer defined in stdlib/mem/wql: retire its row')
        elif kind == 'GATEX':
            if ("T('" + name + "'") not in read(os.path.join(repo, 'tests/lt_registry.py')):
                bad.append(f'GATEX {name} is no longer registered: retire its row')
        elif key not in pop:
            bad.append(f'stale row {kind} {name}: no longer in the tree')
    if bad:
        print('FAIL: the incremental-tier census does not match ' + os.path.relpath(ledger, repo))
        for b in bad:
            print('  ' + b)
        sys.exit(1)
    count = {}
    for (kind, _), (fate, _) in rows.items():
        count[kind] = count.get(kind, 0) + 1
    print('incremental-tier census: ' + ', '.join(f'{k} {count[k]}' for k in sorted(count)) + ' — every element has a fate')


main()
