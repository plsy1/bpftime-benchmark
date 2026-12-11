#!/usr/bin/env python3
"""RULES-l2.md G2: every L2 dump equals the L1 dump of the same probe object byte for byte
(dump files are named by the sha256 of their content; the contents are compared too).
usage: g2_l2.py   (in proto/l2, after dumps.sh l2)"""
import glob, os
L1 = '../l1'
pairs = [(os.path.basename(d)[:-3], d, 'dumpv/%s-l2' % os.path.basename(d)[:-3]) for d in sorted(glob.glob(L1 + '/dumpv/*-l1'))]
pairs += [(os.path.basename(d), d, 'dump-l2/%s' % os.path.basename(d)) for d in sorted(glob.glob(L1 + '/dump-l1/*'))]
same = 0; bad = []
for obj, a, b in pairs:
    fa = sorted(os.listdir(a)) if os.path.isdir(a) else []
    fb = sorted(os.listdir(b)) if os.path.isdir(b) else []
    ok = fa and fa == fb and all(open(os.path.join(a, f), 'rb').read() == open(os.path.join(b, f), 'rb').read() for f in fa)
    if ok:
        same += 1
    else:
        bad.append((obj, fa, fb))
print('G2: %d of %d probe objects byte-identical on L1 and L2' % (same, len(pairs)))
for obj, fa, fb in bad:
    print('  DIFFER %s: l1 %s l2 %s' % (obj, fa, fb))
