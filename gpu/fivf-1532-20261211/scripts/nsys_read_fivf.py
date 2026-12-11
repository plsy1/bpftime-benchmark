#!/usr/bin/env python3
"""RULES-fivf.md step 3: from each item's nsys trace (CUPTI_ACTIVITY_KIND_KERNEL), the probed
kernel's launches (registers, grid, block, shared memory as run, durations) and every other
kernel's summed duration. usage: nsys_read_fivf.py OUTDIR..."""
import os, sqlite3, statistics, sys
K = '_ZN5faiss3gpu18ivfInterleavedScanINS0_10CodecFloatENS0_10L2DistanceELi64ELi32ELi2EEEvNS0_6TensorIfLi2ELb1ElNS0_6traits16DefaultPtrTraitsEEENS4_IfLi3ELb1ElS6_EENS4_IlLi2ELb1ElS6_EEPPvSB_NS0_14IndicesOptionsEPlT_T0_iS8_NS4_IlLi3ELb1ElS6_EEbb'
ITEMS = ['empty-p0', 'mo1532-p0', 'empty-s10', 'mo1532-s10']
for out in sys.argv[1:]:
    print('== %s' % os.path.basename(out.rstrip('/')))
    for it in ITEMS:
        p = os.path.join(out, it + '.sqlite')
        if not os.path.exists(p):
            print('  %-11s no trace' % it); continue
        c = sqlite3.connect(p)
        rows = list(c.execute(
            'select s.value, k.registersPerThread, k.gridX, k.gridY, k.gridZ, k.blockX, k.blockY, k.blockZ, '
            'k.staticSharedMemory, k.dynamicSharedMemory, k.localMemoryPerThread, k.end - k.start '
            'from CUPTI_ACTIVITY_KIND_KERNEL k join StringIds s on s.id = k.mangledName order by k.start'))
        pk = [r for r in rows if r[0] == K]
        other = [r for r in rows if r[0] != K]
        if not pk:
            print('  %-11s probed kernel not found (%d launches of other kernels)' % (it, len(rows))); continue
        shapes = sorted(set(r[1:11] for r in pk))
        d = [r[11] for r in pk]
        print('  %-11s probed: %3d launches, sum %8.3f ms, median %7.1f us | other kernels: %4d launches, sum %8.3f ms' % (
            it, len(pk), sum(d) / 1e6, statistics.median(d) / 1e3, len(other), sum(r[11] for r in other) / 1e6))
        for s in shapes:
            print('      regs %d grid %dx%dx%d block %dx%dx%d smem static %d dyn %d local/thread %d  (%d launches)' % (s + (sum(1 for r in pk if r[1:11] == s),)))
