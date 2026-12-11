#!/usr/bin/env python3
"""RULES-fivf.md steps 1 and A1 (static): from cubin/<item>.sass.raw (cuobjdump -sass of the offline
cubins, ptxas sm_87 -O3), the probed kernel's instruction counts and normalised diffs (addresses
and .reuse removed) against the empty probe and against each variant's source.
usage: sass_fivf.py   (in proto/fivf)"""
import difflib, re
from collections import Counter
K = '_ZN5faiss3gpu18ivfInterleavedScan'
def sass(c):
    t = open('cubin/%s.sass.raw' % c).read()
    body = [p for p in re.split(r'\n\s*Function : ', t) if p.startswith(K)][0]
    return [m.group(1) for m in (re.match(r'\s*/\*[0-9a-f]{4,}\*/\s+(.*?)\s*;', l) for l in body.split('\n')) if m]
def regs(c):
    t = open('cubin/%s.ptxas.txt' % c).read()
    return re.search(r"ivfInterleavedScan.*?\n.*?(\d+) bytes stack frame.*?\n.*?Used (\d+) registers", t, re.S).groups()
def norm(ins, regs_too):
    out = []
    for i in ins:
        i = re.sub(r'0x[0-9a-f]+', 'ADDR', i).replace('.reuse', '')
        if regs_too:
            i = re.sub(r'\bU?R\d+\b', 'R', re.sub(r'\bU?P\d\b', 'P', i))
        out.append(i)
    return out
items = ['empty-p0', 'empty-s10', 'mo1532-p0', 'mo1532-s10', 'gateoff-p0', 'gateoff-s10']
S = {c: sass(c) for c in items}
print('probed kernel per offline cubin: registers, stack frame, SASS instructions, memory instructions, CALLs')
for c in items:
    ops = Counter(re.sub(r'^@!?U?P\w+\s+', '', i).split()[0].split('.')[0] for i in S[c])
    mem = sum(ops[k] for k in ('LDG', 'STG', 'LDS', 'STS', 'LDL', 'STL', 'LD', 'ST', 'ATOM', 'RED', 'LDC'))
    st, rg = regs(c)
    print('  %-11s regs %s  stack %4s B  instructions %5d  memory %4d  CALL %3d  STL %2d' % (c, rg, st, len(S[c]), mem, ops['CALL'], ops['STL']))
def diffcount(a, b, regs_too):
    sm = difflib.SequenceMatcher(None, norm(S[a], regs_too), norm(S[b], regs_too), autojunk=False)
    ch = [op for op in sm.get_opcodes() if op[0] != 'equal']
    first = len(S['empty-s10']) - 11  # the empty's main body ends before its exit sequence
    inside = [op for op in ch if op[1] < first]
    return len(ch), len(inside)
print('\nnormalised SASS differences (changed blocks; of them inside the empty main body, i.e. before its exit)')
for a, b, r in (('empty-p0', 'empty-s10', False), ('empty-s10', 'mo1532-s10', True), ('empty-s10', 'mo1532-p0', True),
                ('mo1532-p0', 'gateoff-p0', False), ('mo1532-s10', 'gateoff-s10', False)):
    n, ins = diffcount(a, b, r)
    print('  %-11s -> %-11s %s: %3d blocks, %3d before the exit' % (a, b, '(registers renamed away)' if r else '(registers kept)       ', n, ins))
