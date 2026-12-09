#!/usr/bin/env python3
"""RULES-k11.md, A4: the small extract of pass s1 that the results keep instead of the traces.
usage: nsys_extract_k11.py OUT > nsys-launches-k11.csv  (OUT = out/k11-s1-*)
One row per launch of the probed kernel (68 per item), in start order, from each item's
CUPTI_ACTIVITY_KIND_KERNEL table; start is relative to the item's first launch."""
import os, sqlite3, sys

K = ('_ZN5faiss3gpu12l2SelectMinKIifLi32ELi2ELi128EEEvNS0_6TensorIT0_Li2ELb1ElNS0_6traits16Default'
     'PtrTraitsEEENS2_IS3_Li1ELb1ElS5_EES6_NS2_IlLi2ELb1ElS5_EEiS3_')
ITEMS = ('empty', 'empty-aa', 'mo1532', 'o1532-faithful', 'o1532-r48', 'o1532-nowarn', 'o1532-nohost',
         'o1532-bare')
COLS = ('start', 'end', 'registersPerThread', 'gridX', 'gridY', 'gridZ', 'blockX', 'blockY', 'blockZ',
        'staticSharedMemory', 'dynamicSharedMemory', 'localMemoryPerThread')
out = sys.argv[1]
print('item,launch,start_ns,duration_ns,registers,grid,block,static_smem,dynamic_smem,local_per_thread')
for it in ITEMS:
    c = sqlite3.connect(os.path.join(out, '%s.sqlite' % it))
    q = ('select %s from CUPTI_ACTIVITY_KIND_KERNEL k join StringIds s on s.id = k.mangledName '
         'where s.value = ? order by k.start' % ', '.join('k.' + x for x in COLS))
    rows = list(c.execute(q, (K,)))
    t0 = rows[0][0]
    for i, r in enumerate(rows):
        d = dict(zip(COLS, r))
        print('%s,%d,%d,%d,%d,%dx%dx%d,%dx%dx%d,%d,%d,%d' % (
            it, i, d['start'] - t0, d['end'] - d['start'], d['registersPerThread'], d['gridX'], d['gridY'],
            d['gridZ'], d['blockX'], d['blockY'], d['blockZ'], d['staticSharedMemory'],
            d['dynamicSharedMemory'], d['localMemoryPerThread']))
