#!/usr/bin/env python3
"""forms_ok.py K KSUB (RULES-ok.md, from ../mbench/ovrgen/forms.py): for every rung of the checks
K1-K7, the SASS difference against the item it is compared with, over the probed kernel and the
functions it reaches (names containing KSUB, probe functions, bpftime/bpf helpers), opcode counts
in full (no truncation), plus the kernel's registers and stack from ptxas. A rung whose SASS does
not differ by the intended instructions is not timed."""
import collections, os, re, subprocess, sys

K, KSUB = sys.argv[1:3]
here = os.path.dirname(os.path.abspath(__file__))

def path(name):  # 'mo1531' as built, 'mo1531/sm' a variant
    obj, _, v = name.partition('/')
    return os.path.join(here, 'cubin', '%s_%s' % (obj, K), (v or 'asbuilt') + '.cubin')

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
            cur.append(re.sub(r'0x[0-9a-f]+', 'X', m.group(1)))
    cache[name] = fs
    return fs

def op(ins):
    m = re.match(r'(?:@!?U?P\w+\s+)?([A-Z][A-Z0-9_]*(?:\.[A-Z0-9_.]+)?)', ins)
    return m.group(1) if m else ins.split()[0]

def regs(name):
    obj, _, v = name.partition('/')
    t = open(os.path.join(here, 'cubin', '%s_%s' % (obj, K), (v or 'asbuilt') + '.ptxas.txt')).read()
    m = re.search(r"Compiling entry function '[^']*%s[^']*'.*?\n.*?(\d+) bytes stack frame.*?\n.*?Used (\d+) registers" % re.escape(KSUB), t, re.S)
    return ('%s regs, %s B stack' % (m.group(2), m.group(1))) if m else '?'

def compare(a, b):
    fa, fb = funcs(a), funcs(b)
    names = sorted(set(fa) | set(fb))
    lines = []
    for n in names:
        if fa.get(n) == fb.get(n):
            continue
        ca = collections.Counter(op(i) for i in fa.get(n, []))
        cb = collections.Counter(op(i) for i in fb.get(n, []))
        d = {k: cb[k] - ca[k] for k in set(ca) | set(cb) if cb[k] != ca[k]}
        tot = len(fb.get(n, [])) - len(fa.get(n, []))
        short = n if len(n) < 50 else n[:47] + '...'
        lines.append('    %-50s %+4d  %s' % (short, tot, ', '.join('%s %+d' % (k, v) for k, v in sorted(d.items(), key=lambda x: (-abs(x[1]), x[0]))) or '(reordered only)'))
    return not lines, lines

PAIRS = [
    ('K1', 'mo1530l', 'mo1530l/reg'), ('K1g', 'mo1530l', 'mo1530l/nogate'),
    ('K2', 'mo1531', 'mo1531/cgate'), ('K2', 'mo1531/cgate', 'mo1531/nogate'),
    ('K3', 'mo1531', 'mo1531/sm'), ('K3', 'mo1531', 'mo1531/one'), ('K3k', 'mo1531k', 'mo1531k/sm'),
    ('K4', 'mo1533', 'mo1533/crow'),
    ('K5', 'mo1533', 'mo1533/weak'), ('K5', 'mo1534', 'mo1534/weak'),
    ('K6', 'mo1534', 'mo1534/inl'), ('K6', 'mo1534/inl', 'mo1534/inlsm'),
    ('K7', 'empty', 'empty/jit'),
]
for k, a, b in PAIRS:
    if not (os.path.exists(path(a)) and os.path.exists(path(b))):
        print('%-4s %-14s -> %-14s MISSING' % (k, a, b))
        continue
    same, lines = compare(a, b)
    print('%-4s %-14s -> %-14s %s   [%s -> %s]' % (k, a, b, 'IDENTICAL SASS' if same else '', regs(a), regs(b)))
    for l in lines:
        print(l)
