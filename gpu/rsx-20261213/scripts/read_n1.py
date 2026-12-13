#!/usr/bin/env python3
"""RULES-rsx.md N1: per stream size, the agent's record-stream kernels (launches, grid, summed
and median duration) and the stream's passes; plus the run's tokens/s. usage: read_n1.py E..."""
import glob, json, re, sqlite3, statistics, sys
for e in sys.argv[1:]:
    c = sqlite3.connect('nsys/e%s.sqlite' % e)
    rows = c.execute("select s.value, k.gridX, k.end-k.start from CUPTI_ACTIVITY_KIND_KERNEL k join StringIds s on s.id=k.shortName where s.value like 'bpftime_rec%'").fetchall()
    run = sorted(glob.glob('/home/jetson/src/bpftime-gpu-work/runs/rsx-n1-e%s-*' % e))[-1]
    rec = json.load(open(run + '/rec.json')); st = rec.get('status', {})
    ts = re.findall(r'"samples_ts":\s*\[([^\]]*)\]', open(run + '/client.log', errors='replace').read())
    print('E=%s: tokens/s %s; records %d of %d attempts; DELIVERIES %s' % (e, ts[-1].strip() if ts else '-', rec['records'], st.get('ATTEMPTS', 0), st.get('DELIVERIES')))
    for name in sorted(set(r[0] for r in rows)):
        d = [r[2] for r in rows if r[0] == name]; g = sorted(set(r[1] for r in rows if r[0] == name))
        print('   %-18s launches %5d  grid %s  total %8.2f ms  median %7.1f us' % (name, len(d), g[:3], sum(d) / 1e6, statistics.median(d) / 1e3))
