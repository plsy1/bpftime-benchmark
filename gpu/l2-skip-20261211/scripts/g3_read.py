#!/usr/bin/env python3
"""RULES-l2.md G3: per unit of the eager and lazy start-up runs, from run_l2.sh's log and the
unit's client log: client time, cuobjdump calls, PTX pass runs, the patched module's compile
time, the lowest MemAvailable during the unit, the 1532 count.
usage: g3_read.py LOG..."""
import glob, re, sys
from datetime import datetime
for logp in sys.argv[1:]:
    L = open(logp).read().split('\n')
    mode = 'eager' if 'eager' in logp else 'lazy'
    for i, l in enumerate(L):
        m = re.match(r'===== UNIT (\S+?)(#\d+)? rc=(\d+) wall=(\d+)s.*client_ms=(\d+).* (VALID|INVALID)', l)
        if not m:
            continue
        item = m.group(1); blk = '\n'.join(L[max(0, i - 3):i + 12])
        mem = re.search(r'memavail-min-MiB (\d+)', blk)
        cell, var = item.split(':')
        pas = re.search(r'acc pass (\S+) ', '\n'.join(L[:i]))
        d = sorted(glob.glob('/home/jetson/src/bpftime-gpu-work/runs/acc-%s-*-%s-%s-1' % (pas.group(1) if pas else '*', cell, var)))[-1]
        log = open(d + '/client.log', errors='replace').read()
        s = re.search(r'type 1532: sum (\d+)', open(d + '/server.log', errors='replace').read())
        ts = [datetime.strptime(t, '%Y-%m-%d %H:%M:%S') for t in re.findall(r'^\[([\d-]+ [\d:]+)\]\[info\]\[\d+\] (?:Start compiling|Compile of)', log, re.M)]
        comp = '%d s' % (ts[-1] - ts[0]).total_seconds() if len(ts) >= 2 else '-'
        print('%-5s %-16s %s  client %6.1f s  cuobjdump %4d  pass runs %4d  compile %5s  MemAvailable min %5s MiB  1532 sum %s' % (
            mode, item, m.group(6), int(m.group(5)) / 1000, log.count('Calling cuobjdump'), log.count('Patching PTX:'),
            comp, mem.group(1) if mem else '?', s.group(1) if s else '-'))
