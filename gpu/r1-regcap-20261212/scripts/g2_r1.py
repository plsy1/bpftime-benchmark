#!/usr/bin/env python3
"""RULES-r1.md G2: where the register cap applies. Per run of the R1 dump passes and the tool
pass: the final "register cap" line per kernel (the last try kept), and whether the dumps equal
L3's byte for byte (the dump is written before compiling, so the cap cannot change it).
usage: g2_r1.py"""
import glob, os, re
R = '/home/jetson/src/bpftime-gpu-work/runs'
def caps(log):
    last = {}
    for m in re.finditer(r'register cap: (\S+): original (\d+) registers, uncapped (\d+), capped (\d+) \(\.maxnreg (\d+)\)', log):
        last[m.group(1)] = tuple(int(x) for x in m.groups()[1:])
    kept_prev = len(re.findall(r'register cap: .*keeping the previous program', log))
    return last, kept_prev
rows = []
for d in sorted(glob.glob(R + '/*-dumpr1-*')) + sorted(glob.glob(R + '/rt-r1g2-*')):
    if not os.path.isdir(d):
        continue
    log = open(d + '/client.log', errors='replace').read()
    c, kp = caps(log)
    rows.append((os.path.basename(d), c, kp))
capped = [r for r in rows if r[1]]
print('runs %d; runs with a capped kernel %d' % (len(rows), len(capped)))
for name, c, kp in rows:
    if c or kp:
        print('  %s' % re.sub(r'-\d{8}-\d{6}', '', name))
        for k, (o, u, cp, n) in sorted(c.items()):
            print('      %-60s original %2d uncapped %2d capped %2d (.maxnreg %d)%s' % (k[:60], o, u, cp, n,
                  '' if (cp + 7) // 8 <= (o + 7) // 8 else '  STILL ABOVE'))
        if kp:
            print('      kept the previous program %d time(s)' % kp)
# dumps against L3
L3 = '/home/jetson/src/bpftime-gpu-work/proto/l3'
pairs = [(os.path.basename(d)[:-3], d, 'dumpv/%s-r1' % os.path.basename(d)[:-3]) for d in sorted(glob.glob(L3 + '/dumpv/*-l3'))]
pairs += [(os.path.basename(d), d, 'dump-r1/%s' % os.path.basename(d)) for d in sorted(glob.glob(L3 + '/dump-l3/*'))]
same = sum(1 for o, a, b in pairs if os.path.isdir(b) and sorted(os.listdir(a)) == sorted(os.listdir(b)) and
           all(open(os.path.join(a, f), 'rb').read() == open(os.path.join(b, f), 'rb').read() for f in os.listdir(a)))
print('\ndumps: %d of %d probe objects byte-identical on L3 and R1' % (same, len(pairs)))
