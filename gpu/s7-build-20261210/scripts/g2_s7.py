#!/usr/bin/env python3
"""RULES-s7.md G2: no patched PTX changes; the timed probes' dumped modules (dumpv/<obj>-s5|s7)
must be byte-identical on S5's variant and S7. usage: g2_s7.py"""
import glob, os, sys
here = os.path.dirname(os.path.abspath(__file__))
ok = True
for obj in ('empty_tgk', 'big1533_tgk', 'mo1533_tgk'):
    mods = {}
    for b in ('5', '7'):
        d = os.path.join(here, 'dumpv', '%s-s%s' % (obj, b))
        ptx = [p for p in sorted(glob.glob(d + '/*.ptx')) if '__retprobe_func__' in open(p, errors='replace').read()]
        mods[b] = open(ptx[0]).read() if len(ptx) == 1 else None
    same = mods['5'] is not None and mods['5'] == mods['7']
    print('  %s: S5 variant and S7 probed modules %s' % (obj, 'byte-identical' if same else 'DIFFER or missing'))
    ok = ok and same
print('  G2 %s' % ('PASSES' if ok else 'FAILS'))
sys.exit(0 if ok else 1)
