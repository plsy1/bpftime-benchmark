#!/usr/bin/env python3
"""RULES-l3.md G5: every L3 dump equals the L2 dump of the same probe object byte for byte
(dump files are named by the sha256 of their content; the contents are compared too).
usage: g2_l2.py   (in proto/l2, after dumps.sh l3)"""
import glob, os
L1 = '../l2'
pairs = [(os.path.basename(d)[:-3], d, 'dumpv/%s-l3' % os.path.basename(d)[:-3]) for d in sorted(glob.glob(L1 + '/dumpv/*-l2'))]
pairs += [(os.path.basename(d), d, 'dump-l3/%s' % os.path.basename(d)) for d in sorted(glob.glob(L1 + '/dump-l2/*'))]
same = 0; bad = []
for obj, a, b in pairs:
    fa = sorted(os.listdir(a)) if os.path.isdir(a) else []
    fb = sorted(os.listdir(b)) if os.path.isdir(b) else []
    ok = fa and fa == fb and all(open(os.path.join(a, f), 'rb').read() == open(os.path.join(b, f), 'rb').read() for f in fa)
    if ok:
        same += 1
    else:
        bad.append((obj, fa, fb))
print('G5: %d of %d probe objects byte-identical on L2 and L3' % (same, len(pairs)))
for obj, fa, fb in bad:
    print('  DIFFER %s: l2 %s l3 %s' % (obj, fa, fb))
