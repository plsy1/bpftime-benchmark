#!/usr/bin/env python3
"""opcodes.py CELL KERNEL: opcode histogram of the probed kernel's SASS per probe object,
shown as the difference from the empty exit probe; local-memory (LDL/STL), global (LDG/STG/
RED/ATOM), calls and branches singled out."""
import re, subprocess, sys, collections
cell, kern = sys.argv[1:3]
def ops(path):
    out = subprocess.run(['/usr/local/cuda/bin/cuobjdump', '-sass', '-fun', kern, path], capture_output=True, text=True).stdout
    c = collections.Counter()
    for l in out.splitlines():
        m = re.match(r'\s+/\*[0-9a-f]{4,}\*/\s+(?:@!?U?P\w+\s+)?([A-Z][A-Z0-9_]*)(\.\S+)?', l)
        if m: c[m.group(1)] += 1
    return c
base = ops('empty_%s.cubin' % cell)
groups = {'local mem (LDL/STL)': {'LDL', 'STL'}, 'global mem (LDG/STG/RED/ATOM*)': {'LDG', 'STG', 'RED', 'ATOM', 'ATOMG', 'REDG'}, 'const/shared loads (LDC/ULDC/LDS)': {'LDC', 'ULDC', 'LDS'}, 'calls/returns (CALL/RET)': {'CALL', 'RET'}, 'branches (BRA/BSSY/BSYNC/WARPSYNC)': {'BRA', 'BSSY', 'BSYNC', 'WARPSYNC'}}
for v in ['mo1530', 'mo1531', 'mo1532', 'mo1533', 'mo1534']:
    c = ops('%s_%s.cubin' % (v, cell)); d = {k: c[k] - base[k] for k in set(c) | set(base)}
    tot = sum(d.values()); line = []
    for g, s in groups.items():
        line.append('%s %+d' % (g.split(' ')[0] + ' ' + g.split(' ')[1], sum(d.get(k, 0) for k in s)))
    other = tot - sum(sum(d.get(k, 0) for k in s) for s in groups.values())
    top = ', '.join('%s %+d' % (k, n) for k, n in sorted(d.items(), key=lambda x: -abs(x[1]))[:6] if n)
    print('%s: total %+d | %s | other %+d\n    top: %s' % (v, tot, ' | '.join(line), other, top))
