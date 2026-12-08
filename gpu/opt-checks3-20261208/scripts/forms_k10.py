#!/usr/bin/env python3
"""forms_k10.py K KSUB (RULES-k10.md, from ../optck2/forms_ok2.py): for every pair of check K10,
the SASS difference between the two items, over the probed kernel and the
functions it reaches (names containing KSUB, probe functions, bpftime/bpf helpers), opcode counts
in full (no truncation), plus the kernel's registers and stack from ptxas. A rung whose SASS does
not differ by the intended instructions is not timed."""
import collections, os, re, subprocess, sys

K, KSUB = sys.argv[1:3]
here = os.path.dirname(os.path.abspath(__file__))

def path(name, ext='.cubin'):  # 'mo1532' as built, 'mo1532/inl' a rung; this round's cubins only
    obj, _, v = name.partition('/')
    return os.path.join(here, 'cubin', '%s_%s' % (obj, K), (v or 'asbuilt') + ext)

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
    t = open(path(name, '.ptxas.txt')).read()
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
    ('K10', 'empty', 'mo1532'), ('K10', 'mo1532/faithful', 'mo1532'), ('K10', 'mo1532/inl', 'mo1532/faithful'),
    ('K10', 'mo1532/nolk', 'mo1532/inl'), ('K10', 'empty', 'mo1532/nolk'),
]
for k, a, b in PAIRS:
    if not (os.path.exists(path(a)) and os.path.exists(path(b))):
        print('%-4s %-16s -> %-16s MISSING' % (k, a, b))
        continue
    same, lines = compare(a, b)
    print('%-4s %-16s -> %-16s %s   [%s -> %s]' % (k, a, b, 'IDENTICAL SASS' if same else '', regs(a), regs(b)))
    for l in lines:
        print(l)
