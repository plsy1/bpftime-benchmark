#!/usr/bin/env python3
# compare_pw.py: sc dumps against pw dumps, per directory (files named by content hash): all identical.
import glob, os
X = '/home/jetson/src/bpftime-gpu-work/proto/x5'
pairs = [(d, d[:-3] + '-sc') for d in glob.glob(X + '/dumpv/*-pw')] + \
        [(a, a.replace('/dump-pw/', '/dump-sc/')) for a in glob.glob(X + '/dump-pw/*')]
tot = same = bad = 0
for a, b in sorted(pairs):
    fa = set(os.path.basename(f) for f in glob.glob(a + '/*.ptx')); fb = set(os.path.basename(f) for f in glob.glob(b + '/*.ptx'))
    tot += 1
    if fa == fb and fa: same += 1
    else: bad += 1; print('DIFFERS', os.path.basename(a), len(fa), len(fb))
print('objects', tot, 'identical', same, 'different', bad)
