#!/usr/bin/env python3
"""L2 addendum: client time per probe object in the two untimed dump passes (L1, L2), one
process each, each cell in its harness's loading mode. Descriptive only.
usage: startup_cmp.py L1_LOG L2_LOG"""
import re, sys, statistics
def read(p):
    out = {}
    for l in open(p):
        m = re.match(r'===== UNIT (\w+):(\S+?)-(l1|l2)(#\d+)? rc=\d+ wall=\d+s client_rc=\d+ client_ms=(\d+)', l)
        if m:
            out[(m.group(1), m.group(2))] = int(m.group(5)) / 1000
    return out
a, b = read(sys.argv[1]), read(sys.argv[2])
by_cell = {}
for k in sorted(a):
    if k in b:
        by_cell.setdefault(k[0], []).append((k[1], a[k], b[k]))
print('client time per start, s: L1 -> L2 (one untimed process each; dumps, so a PTX dump is written in both)')
for c, rows in by_cell.items():
    d = [y - x for _, x, y in rows]
    print('  %-6s %2d objects  L1 median %7.2f  L2 median %7.2f  L2-L1 median %+6.2f  min %+6.2f  max %+6.2f' % (
        c, len(rows), statistics.median(x for _, x, _ in rows), statistics.median(y for _, _, y in rows),
        statistics.median(d), min(d), max(d)))
