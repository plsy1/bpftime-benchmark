#!/usr/bin/env python3
"""static_table.py CELL KERNEL ORIG_BINARY: per probe object, the probed kernel's registers,
stack frame, spills (ptxas -v) and SASS instruction count (cuobjdump -sass of the compiled
patched module), against the original kernel in ORIG_BINARY (its sm_87 SASS)."""
import re, subprocess, sys
cell, kern, orig = sys.argv[1:4]
def sass_counts(path):
    out = subprocess.run(['/usr/local/cuda/bin/cuobjdump', '-sass', path], capture_output=True, text=True).stdout
    cnt, f = {}, None
    for l in out.splitlines():
        m = re.match(r'\s+Function : (\S+)', l)
        if m: f = m.group(1); cnt[f] = 0; continue
        if f and re.match(r'\s+/\*[0-9a-f]{4,}\*/', l): cnt[f] += 1
    return cnt
def res(txt):
    t = open(txt).read()
    m = re.search(r"Function properties for %s\n\s+(\d+) bytes stack frame, (\d+) bytes spill stores, (\d+) bytes spill loads\nptxas info\s+: Used (\d+) registers" % re.escape(kern), t)
    return m.groups() if m else ('?',) * 4
oc = sass_counts(orig).get(kern, '?')
print('%-8s %6s %6s %6s %6s %8s' % ('probe', 'regs', 'stack', 'spillS', 'spillL', 'SASS'))
print('%-8s %6s %6s %6s %6s %8s' % ('original', '-', '-', '-', '-', oc))
for v in ['empty', 'empty2', 'mo1530', 'mo1531', 'mo1532', 'mo1533', 'mo1534']:
    st, ss, sl, rg = res('%s_%s.ptxas.txt' % (v, cell))
    n = sass_counts('%s_%s.cubin' % (v, cell)).get(kern, '?')
    print('%-8s %6s %6s %6s %6s %8s' % (v, rg, st, ss, sl, n))
