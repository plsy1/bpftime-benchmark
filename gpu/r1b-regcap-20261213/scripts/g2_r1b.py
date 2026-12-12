#!/usr/bin/env python3
"""RULES-r1.md amendment R1b, G2: the R1b dump pass and tool pass with empty caches. Per run, the
final "register cap" line per kernel; then every compiled program R1b stored (cache entries'
payloads) looked up among L3's compiled programs of the same objects and tools (byte for byte).
usage: g2_r1b.py"""
import glob, hashlib, os, re
R = '/home/jetson/src/bpftime-gpu-work/runs'
rows = []
for d in sorted(glob.glob(R + '/*-dumpr1b-*')) + sorted(glob.glob(R + '/rt-r1bg2-*')):
    if not os.path.isdir(d):
        continue
    log = open(d + '/client.log', errors='replace').read()
    last = {}
    for m in re.finditer(r'register cap: (\S+): original (\d+) registers, uncapped (\d+), capped (\d+) \(\.maxnreg (\d+)\); blocks per SM at (\d+) threads: original (\d+), uncapped (\d+), capped (\d+)', log):
        last[m.group(1)] = m.groups()[1:]
    kept = len(re.findall(r'register cap: .*keeping the previous program', log))
    rows.append((re.sub(r'-\d{8}-\d{6}', '', os.path.basename(d)), last, kept))
print('runs %d; runs with a cap %d' % (len(rows), sum(1 for r in rows if r[1])))
for name, last, kept in rows:
    if last or kept:
        print('  %s' % name)
        for k, g in last.items():
            print('      %-50s original %s uncapped %s capped %s (.maxnreg %s); blocks at %s threads: %s / %s / %s' % ((k[:50],) + g))
        if kept:
            print('      kept the previous program %d time(s)' % kept)
def payloads(dirs):
    out = {}
    for dd in dirs:
        for f in glob.glob(dd + '/*.cubin'):
            out[hashlib.sha256(open(f, 'rb').read()[48:]).hexdigest()] = f
    return out
l3 = payloads(['/home/jetson/src/bpftime-gpu-work/proto/l3/xdg-dumps/bpftime/cuda-modules',
               '/home/jetson/src/bpftime-gpu-work/proto/rt/cache-l3'])
b = payloads(['xdg-dumps-b/bpftime/cuda-modules', 'cache-tools-b-g2'])
missing = {h: f for h, f in b.items() if h not in l3}
print('\ncompiled programs: R1b stored %d distinct, L3 %d; R1b programs not among L3\'s: %d' % (len(b), len(l3), len(missing)))
for h, f in missing.items():
    print('  %s  %s' % (h[:12], f))
