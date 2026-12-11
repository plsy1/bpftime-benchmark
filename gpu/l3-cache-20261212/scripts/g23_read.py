#!/usr/bin/env python3
"""RULES-l3.md G2/G3: per run of runs.sh g23 (and g4): client time, compiles, cache hits and
stores, the 1532 count; then the cache directories: the cold entries of A and B compared byte
for byte. usage: g23_read.py LOG"""
import glob, hashlib, os, re, sys
L = open(sys.argv[1]).read().split('\n')
for i, l in enumerate(L):
    m = re.match(r'acc pass (\S+) \d{8}-', l)
    if not m:
        continue
    p = m.group(1)
    for l2 in L[i:i + 40]:
        u = re.match(r'===== UNIT (\w+):(\S+?)(#\d+)? rc=\d+ .*client_ms=(\d+).* (VALID|INVALID)$', l2)
        if u:
            break
    d = sorted(glob.glob('/home/jetson/src/bpftime-gpu-work/runs/acc-%s-*-%s-%s-1' % (p, u.group(1), u.group(2))))[-1]
    log = open(d + '/client.log', errors='replace').read()
    s = re.search(r'type 1532: sum (\d+)', open(d + '/server.log', errors='replace').read())
    warn = re.findall(r'CUDA module cache: (.{0,90})', log)
    print('%-22s %-7s client %6.2f s  compiles %d  cache hits %d  stores %d  1532 sum %s%s' % (
        p, u.group(5), int(u.group(4)) / 1000, log.count('Start compiling'), log.count('loaded from the module cache'),
        log.count('stored in the module cache'), s.group(1) if s else '-', ('  warning: ' + warn[0]) if warn else ''))
print()
for c in ('fsel', 'fivf'):
    def files(x):
        return {os.path.basename(f): hashlib.sha256(open(f, 'rb').read()).hexdigest() for f in glob.glob('cache/%s-%s/*.cubin' % (c, x))}
    a, b, cc = files('A'), files('B'), files('C')
    print('%s: entries A %d B %d C %d; A and B same names and bytes: %s; C (eager) = A: %s; sizes %s' % (
        c, len(a), len(b), len(cc), a == b, cc == a, [os.path.getsize(f) for f in glob.glob('cache/%s-A/*.cubin' % c)]))
