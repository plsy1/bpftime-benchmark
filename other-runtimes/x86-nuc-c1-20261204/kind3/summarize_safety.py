#!/usr/bin/env python3
"""Kind-3 safety: per leg/mode, records by (pointer class, return value, word read)."""
import collections, glob, os
K = '/home/y/src/c1-hidden-tax/kind3/out'
for d in sorted(glob.glob(K + '/*')):
    f = d + '/dump'
    if not os.path.exists(f):
        print(os.path.basename(d), 'no dump'); continue
    c = collections.Counter()
    for l in list(open(f))[1:]:
        p = l.split()
        if len(p) != 8: continue
        ret = int(p[4]); ret = ret - (1 << 64) if ret >= 1 << 63 else ret
        w, ptr = int(p[5]), int(p[6])
        cls = 'NULL' if ptr == 0 else 'kernel' if ptr >= 0xffff800000000000 else 'user'
        c[(cls, ret, hex(w) if ret == 0 else w)] += 1
    rc = open(d + '/rc').read().strip()
    print(os.path.basename(d), 'rc', rc, dict(c))
