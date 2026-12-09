#!/usr/bin/env python3
"""RULES-k11.md static check 2: the probed kernel's own code, entry to its EXIT, from cuobjdump -sass
of cubin/<item>.cubin; addresses and immediates normalized (as body-k10.txt). opcode = opcode
sequence; renamed = registers and predicates replaced by R/P. Counts are differing lines as GNU
diff counts them ('<' and '>' lines), as body-k10.txt did.
usage: body_k11.py [MODE]  (MODE first|last: the code up to the first EXIT, or up to the last EXIT
before the first subroutine label)"""
import difflib, re, subprocess, sys, os
here = os.path.dirname(os.path.abspath(__file__))
K = '_ZN5faiss3gpu12l2SelectMinKIifLi32ELi2ELi128EEEvNS0_6TensorIT0_Li2ELb1ElNS0_6traits16DefaultPtrTraitsEEENS2_IS3_Li1ELb1ElS5_EES6_NS2_IlLi2ELb1ElS5_EEiS3_'
MODE = sys.argv[1] if len(sys.argv) > 1 else 'first'
ITEMS = [('em', 'empty_fsel/asbuilt'), ('as', 'mo1532_fsel/asbuilt'), ('fa', 'mo1532_fsel/faithful'),
         ('in', 'mo1532_fsel/inl'), ('r48', 'mo1532_fsel/r48'), ('nw', 'mo1532_fsel/nowarn'),
         ('nh', 'mo1532_fsel/nohost'), ('ba', 'mo1532_fsel/bare')]

def body(c):
    out = subprocess.run(['/usr/local/cuda/bin/cuobjdump', '-sass', '-fun', K, os.path.join(here, 'cubin', c + '.cubin')],
                         capture_output=True, text=True).stdout
    ins = []
    for l in out.splitlines():
        m = re.match(r'\s+/\*[0-9a-f]{4,}\*/\s+(.*?)\s*;?\s*/\*', l)
        if m:
            ins.append(re.sub(r'0x[0-9a-f]+', 'X', m.group(1)).strip())
    ex = [i for i, s in enumerate(ins) if re.search(r'\bEXIT\b', s)]
    if MODE == 'first':
        return ins[:ex[0] + 1]
    return ins[:ex[-1] + 1]

def op(s):
    m = re.match(r'(?:@!?U?P\w+\s+)?([A-Z][A-Z0-9_]*(?:\.[A-Z0-9_.]+)?)', s)
    return m.group(1) if m else s.split()[0]

def ren(s):
    return re.sub(r'\bU?P[0-9T]\b', 'P', re.sub(r'\bU?R[0-9Z]+\b', 'R', s))

def nd(a, b):  # differing lines as GNU diff counts them ('<' and '>'), as body-k10.txt did
    import tempfile
    with tempfile.NamedTemporaryFile('w', suffix='.txt') as fa, tempfile.NamedTemporaryFile('w', suffix='.txt') as fb:
        fa.write('\n'.join(a) + '\n'); fb.write('\n'.join(b) + '\n'); fa.flush(); fb.flush()
        out = subprocess.run(['diff', fa.name, fb.name], capture_output=True, text=True).stdout
    return sum(1 for l in out.splitlines() if l[:1] in '<>')


B = {k: body(c) for k, c in ITEMS}
print('K11 static check 2 (mode %s): the probed kernel\'s own code, entry to its EXIT' % MODE)
for k, c in ITEMS:
    print('  %-4s %-22s %5d instructions, STL/LDL %d' % (k, c, len(B[k]), sum(1 for s in B[k] if op(s).startswith(('STL', 'LDL')))))
PAIRS = [('as', 'fa'), ('fa', 'in'), ('in', 'em'), ('fa', 'em'), ('as', 'em'),
         ('r48', 'as'), ('r48', 'fa'), ('nw', 'as'), ('nw', 'fa'), ('nh', 'as'), ('nh', 'fa'), ('ba', 'fa'), ('ba', 'as')]
for a, b in PAIRS:
    print('  %-3s vs %-3s: lines differing %4d, opcode sequence %4d, renamed %4d' % (
        a, b, nd(B[a], B[b]), nd([op(s) for s in B[a]], [op(s) for s in B[b]]), nd([ren(s) for s in B[a]], [ren(s) for s in B[b]])))
