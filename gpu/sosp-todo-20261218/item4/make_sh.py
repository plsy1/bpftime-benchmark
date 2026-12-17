#!/usr/bin/env python3
# make_sh.py (SOSP to-do item 4, 2026-12-18): the sum array's shard choice as PTX overrides of the
# agent's dumps (the lookup computes (SM mod slots) x 32 + lane; adds go to that shard of the key's row):
#   same:  unchanged (the override path's A/A)
#   persm: lane 0 of the SM's group: one counter per (key, SM group)
#   one:   shard 0: one counter per key for the whole GPU
# The host sums every shard of a row, so totals are unchanged in every form.
import os, re, glob, sys
LANE = re.compile(r'(\tmov\.u32 \t%bpsm_l\d+, )%laneid;')
SM = re.compile(r'(\tmov\.u32 \t%bpsm_s\d+, )%smid;')
def make(t, name):
    if name == 'same': return t, 0
    t, n = LANE.subn(r'\g<1>0;', t)
    if name == 'one':
        t, m = SM.subn(r'\g<1>0;', t); assert m == n, (m, n)
    return t, n
MMVQ = '_Z13mul_mat_vec_qIL9ggml_type12ELi1ELb1ELb0ELb0EEvPKvS2_PKi31ggml_cuda_mm_fusion_args_devicePfj5uint3jjjS7_jjjS7_jjjj'
for d in ('mo1531_ludi', 'mo1531_tgk', 'mo1531k_ludi', 'mo1531k_tgk', 'lat'):
    for name in ('same', 'persm', 'one'):
        od = 'ovr-sh/%s/%s' % (d, name); os.makedirs(od, exist_ok=True)
        for f in sorted(glob.glob('dump/%s/*.ptx' % d) + (glob.glob('dump/pp-lat/*.ptx') if d == 'lat' else [])):
            t, n = make(open(f).read(), name)
            if d == 'lat':  # the agent's register cap, as in make_wa.py (addendum 1 of RULES-wa)
                k = '.entry ' + MMVQ; i = t.find(k)
                if i >= 0:
                    c = t.find(')', t.find('(', i + len(k))); t = t[:c + 1] + '\n.maxnreg 60' + t[c + 1:]
            open(os.path.join(od, os.path.basename(f)), 'w').write(t)
            print(od, os.path.basename(f)[:12], 'lookups changed', n)
