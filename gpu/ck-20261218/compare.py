#!/usr/bin/env python3
# compare.py: ck dumps against wf dumps, per directory (files are named by content hash).
# A changed file must differ only by its sum lookups' lane lines.
import glob, os, difflib
X = '/home/jetson/src/bpftime-gpu-work/proto/x5'
pairs = [(d, d.replace('-ck', '-wf')) for d in glob.glob(X + '/dumpv/*-ck')] + \
        [(a, a.replace('/dump-ck/', '/dump-wf/')) for a in glob.glob(X + '/dump-ck/*')]
tot = same = changed = bad = 0
for a, b in sorted(pairs):
    fa = {os.path.basename(f): open(f).read() for f in glob.glob(a + '/*.ptx')}
    fb = {os.path.basename(f): open(f).read() for f in glob.glob(b + '/*.ptx')}
    common = set(fa) & set(fb); tot += len(fb); same += len(common)
    ra = [fa[k] for k in sorted(set(fa) - common)]; rb = [fb[k] for k in sorted(set(fb) - common)]
    name = os.path.basename(a)
    if len(ra) != len(rb):
        print('COUNT MISMATCH', name, len(ra), len(rb)); bad += 1; continue
    for tb in rb:
        # pair each changed wf file with the ck file it differs least from
        best = min(ra, key=lambda ta: sum(1 for l in difflib.unified_diff(tb.splitlines(), ta.splitlines(), lineterm='', n=0)))
        ra.remove(best); changed += 1
        d = [l for l in difflib.unified_diff(tb.splitlines(), best.splitlines(), lineterm='', n=0) if l[:1] in '+-' and l[:3] not in ('+++', '---')]
        rm = [l for l in d if l.startswith('-')]; add = [l for l in d if l.startswith('+')]
        ok = not add and all('%laneid' in l or ('or.b32' in l and '%bpsm_l' in l) for l in rm)
        print('CHANGED %-24s removed %d added %d %s' % (name, len(rm), len(add), 'lane lines only' if ok else 'OTHER CHANGE'))
        if not ok: bad += 1; print('\n'.join(d[:12]))
print('files', tot, 'identical', same, 'changed', changed, 'other changes', bad)
