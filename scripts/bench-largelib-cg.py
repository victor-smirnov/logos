#!/usr/bin/env python3
"""bench-largelib-cg.py CG.OUT — the phase table and top functions of one
`logosc --emit-module` callgrind profile (see scripts/bench-largelib.sh).

A phase is the CALL-EDGE cost from its parent (callgrind_annotate
--tree=calling), not a function's inclusive total: mono, mlir_gen and sema also
run inside the metaprog dispatch, so inclusive totals of nested phases overlap
and do not sum. Each parent's rows sum to at most the parent; the residue is the
parent's own code plus callees under 0.3%. Phase table on stdout; the named
suspects and the top 20 by self and inclusive Ir on stderr."""
import re
import subprocess
import sys

f = sys.argv[1]
LINE = re.compile(r'^\s*([\d,]+) \([^)]*\)\s+([*<>])?\s*(?:\S*?\.\w+:|\?\?\?:)?(.*?)(?: \((\d[\d,]*)x\))?(?: \[[^]]*\])?$')


def annotate(*flags):
    return subprocess.run(['callgrind_annotate', '--auto=no', *flags, '--threshold=100', f],
                          capture_output=True, text=True, check=True).stdout


def short(fn):
    fn = re.sub(r'\[abi:cxx11\]|\(anonymous namespace\)::', '', fn)
    depth, out = 0, []
    for ch in fn:  # drop the argument list, keep the qualified name
        if ch == '(' and depth == 0 and out and not ''.join(out).endswith('operator'):
            break
        depth += ch == '<'
        depth -= ch == '>'
        out.append(ch)
    return ''.join(out).replace('logos::compiler::', '')[:90]


tree = annotate('--tree=calling', '--inclusive=yes')
total = int(re.search(r'([\d,]+) \([^)]*\)\s+PROGRAM TOTALS', tree).group(1).replace(',', ''))
blocks, cur = {}, None  # fn -> (inclusive, [(edge Ir, callee, calls)])
for line in tree.splitlines():
    m = LINE.match(line)
    if not m:
        cur = None if not line.strip() else cur
        continue
    ir, mark, fn, calls = int(m.group(1).replace(',', '')), m.group(2), m.group(3), m.group(4)
    if mark == '*':
        cur = fn
        if ir > blocks.get(fn, (0, []))[0]:
            blocks[fn] = (ir, [])
        else:
            cur = None
    elif mark == '>' and cur is not None:
        blocks[cur][1].append((ir, fn, calls or '1'))


def block(rx):
    hits = [(v[0], k) for k, v in blocks.items() if re.search(rx, k)]
    return max(hits) if hits else (0, None)


PARENTS = [('emit_module', r'^logos::compiler::emit_module\('),
           ('compile_to_object', r'^logos::compiler::compile_to_object\(std::vector'),
           ('run_metaprog_dispatch', r'^logos::compiler::run_metaprog_dispatch\('),
           ('sema_lower', r'^logos::compiler::sema_lower\('),
           ('Mono::run', r'^logos::compiler::Mono::run\('),
           ('borrow_check', r'^logos::compiler::borrow_check\('),
           ('lower_and_emit_object', r'^logos::compiler::lower_and_emit_object\(')]
print(f'TOTAL {total:,} Ir')
for label, rx in PARENTS:
    ir, key = block(rx)
    if not key:
        continue
    print(f'\n[{label}] {ir:,} ({100 * ir / total:.1f}% of total)')
    rows = [r for r in blocks[key][1] if r[0] >= 0.003 * total]
    for e, fn, calls in sorted(rows, reverse=True):
        print(f'  {e:16,} {100 * e / total:5.1f}%  x{calls:<7} {short(fn)}')
    rest = ir - sum(r[0] for r in rows)
    print(f'  {rest:16,} {100 * rest / total:5.1f}%  (own code + callees < 0.3%)')

flat = []
for line in annotate('--inclusive=yes').splitlines():
    m = re.match(r'\s*([\d,]+) \([^)]*\)\s+(?:\S*?:)?(.*?)( \[[^]]*\])?$', line)
    if m and 'PROGRAM TOTALS' not in line:
        flat.append((int(m.group(1).replace(',', '')), m.group(2).strip()))
selfc = []
for line in annotate('--inclusive=no').splitlines():
    m = re.match(r'\s*([\d,]+) \([^)]*\)\s+(?:\S*?:)?(.*?)( \[[^]]*\])?$', line)
    if m and 'PROGRAM TOTALS' not in line:
        selfc.append((int(m.group(1).replace(',', '')), m.group(2).strip()))
SUSPECTS = [('load_modules (all calls)', r'^logos::compiler::load_modules\('),
            ('persist_install_ (all calls)', r'::persist_install_\('),
            ('check_lint_attrs_ (A19)', r'::check_lint_attrs_\('),
            ('Mono::select_trait_item_', r'Mono::select_trait_item_'),
            ('LogosParser::parse_module', r'LogosParser::parse_module\('),
            ('mlir SymbolTable::lookupSymbolIn', r'^mlir::SymbolTable::lookupSymbolIn\(mlir::Operation\*, mlir::StringAttr\)'),
            ('dl::Database::run (BIR Datalog)', r'^logos::dl::Database::run\('),
            ('seal_archive', r'seal_archive\('),
            ('sha256 (all calls)', r'sha256_detail::process_block')]
print('\n[suspects, inclusive over every call]')
for label, rx in SUSPECTS:
    v = max((ir for ir, fn in flat if re.search(rx, fn)), default=0)
    print(f'  {v:16,} {100 * v / total:5.1f}%  {label}')
agg = {'SELF': {}, 'INCLUSIVE': {}}  # one row per (file, fn): sum self, max inclusive
for ir, fn in selfc:
    agg['SELF'][short(fn)] = agg['SELF'].get(short(fn), 0) + ir
for ir, fn in flat:
    agg['INCLUSIVE'][short(fn)] = max(agg['INCLUSIVE'].get(short(fn), 0), ir)
for name, rows in agg.items():
    print(f'== top 20 by {name} Ir (total {total:,})', file=sys.stderr)
    for ir, fn in sorted(((v, k) for k, v in rows.items()), reverse=True)[:20]:
        print(f'{ir:16,} {100 * ir / total:5.1f}%  {short(fn)}', file=sys.stderr)
