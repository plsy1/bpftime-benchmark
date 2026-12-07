#!/usr/bin/env python3
"""forms.py K KSUB: for every rung of the ladders (RULES-ovr.md), the SASS difference between
the variant and the rung below it, over the probed kernel and the functions it reaches (names
containing KSUB, probe functions, bpftime/bpf helpers). A rung that does not differ by the
intended piece is dropped from the timed passes (the rules). Cubins: as built from
../static/<probe>_<K>.cubin, variants from cubin/<obj>/<variant>.cubin."""
import collections, os, re, subprocess, sys

K, KSUB = sys.argv[1:3]
here = os.path.dirname(os.path.abspath(__file__))

def path(name):
    if name.startswith('o'):  # o1531-ldst
        m, v = name[1:].split('-', 1)
        return os.path.join(here, 'cubin', 'mo%s_%s' % (m, K), v + '.cubin')
    return os.path.join(here, '..', 'static', '%s_%s.cubin' % (name, K))

cache = {}
def funcs(name):
    if name in cache:
        return cache[name]
    out = subprocess.run(['/usr/local/cuda/bin/cuobjdump', '-sass', path(name)], capture_output=True, text=True).stdout
    fs, cur = {}, None
    for l in out.splitlines():
        m = re.match(r'\s+Function : (\S+)', l)
        if m:
            n = m.group(1)
            keep = KSUB in n or 'probe_func' in n or 'bpftime' in n or 'bpf_helper' in n
            cur = fs.setdefault(n, []) if keep else None
            continue
        if cur is None:
            continue
        m = re.match(r'\s+/\*[0-9a-f]{4,}\*/\s+(.*?)\s*;?\s*/\*', l)
        if m:
            ins = re.sub(r'0x[0-9a-f]+', 'X', m.group(1))  # branch targets, constants
            cur.append(ins)
    cache[name] = fs
    return fs

def op(ins):
    m = re.match(r'(?:@!?U?P\w+\s+)?([A-Z][A-Z0-9_]*(?:\.[A-Z0-9_.]+)?)', ins)
    return m.group(1) if m else ins.split()[0]

def compare(a, b):
    fa, fb = funcs(a), funcs(b)
    names = sorted(set(fa) | set(fb))
    same = all(fa.get(n) == fb.get(n) for n in names)
    lines = []
    for n in names:
        ca = collections.Counter(op(i) for i in fa.get(n, []))
        cb = collections.Counter(op(i) for i in fb.get(n, []))
        d = {k: cb[k] - ca[k] for k in set(ca) | set(cb) if cb[k] != ca[k]}
        if fa.get(n) != fb.get(n):
            tot = len(fb.get(n, [])) - len(fa.get(n, []))
            short = n if len(n) < 50 else n[:47] + '...'
            lines.append('    %-50s %+4d  %s' % (short, tot, ', '.join('%s %+d' % (k, v) for k, v in sorted(d.items(), key=lambda x: (-abs(x[1]), x[0])))[:400] or '(reordered only)'))
    return same, lines

LADDERS = {
    '1530': ['empty2', 'o1530-notv', 'mo1530'], '1530g': ['empty2', 'o1530-nogate', 'mo1530'],
    '1531g': ['o1531-nogate', 'mo1531'],
    '1531': ['empty', 'o1531-nop', 'o1531-ldst', 'mo1531'],
    '1531x': ['mo1531', 'o1531-one'], '1531w': ['mo1531', 'o1531-wide'],
    '1533': ['empty', 'o1533-nop', 'o1533-dir', 'mo1533'], '1533x': ['mo1531', 'mo1533'],
    '1533f': ['o1533-nop', 'o1533-dirfix', 'o1533-dir'],
    '1534': ['empty', 'o1534-nocall', 'o1534-retnp', 'o1534-ret', 'o1534-nored', 'mo1534'],
    '1532': ['empty', 'o1532-null', 'o1532-lane', 'o1532-tidmask', 'o1532-faithful', 'mo1532'],
    '1532w': ['o1532-faithful', 'o1532-warpmajor'],
}
for lad, seq in LADDERS.items():
    for a, b in zip(seq, seq[1:]):
        if not (os.path.exists(path(a)) and os.path.exists(path(b))):
            continue
        same, lines = compare(a, b)
        print('%-6s %-16s -> %-16s %s' % (lad, a, b, 'IDENTICAL SASS' if same else ''))
        for l in lines:
            print(l)
