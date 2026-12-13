#!/usr/bin/env python3
"""RULES-rsx.md N2: tg128 overhead of kernelretsnoop-port by stream size E, two passes, every
record delivered. usage: read_n2.py OUTDIR..."""
import json, os, re, statistics, sys
res = {}
for out in sys.argv[1:]:
    p = re.match(r'(\w+)-\d{8}-\d{6}$', os.path.basename(out.rstrip('/'))).group(1)
    for d in os.listdir(out):
        m = re.match(r'run-tg-(.+)$', d)
        if not m: continue
        run = os.path.join(out, d)
        t = open(run + '/client.log', errors='replace').read()
        s = re.search(r'"samples_ts":\s*\[([^\]]*)\]', t)
        meta = open(run + '/meta.txt').read()
        ok = 'client_rc=0' in meta and s is not None
        med = statistics.median(float(x) for x in s.group(1).split(',')) if s else None
        info = ''
        if os.path.exists(run + '/rec.json'):
            r = json.load(open(run + '/rec.json')); st = r.get('status', {})
            info = 'delivered %d of %d' % (r['records'], st.get('ATTEMPTS', 0))
            ok = ok and r['records'] == st.get('ATTEMPTS', -1)
        res[(p, m.group(1))] = (med, ok, info)
passes = sorted(set(k[0] for k in res))
base = {p: res[(p, 'base')][0] for p in passes}; aa = {p: res[(p, 'base-aa')][0] for p in passes}
r = {p: abs(base[p] - aa[p]) / base[p] * 100 for p in passes}
print('passes %s; invalid %s' % (passes, [k for k, v in res.items() if not v[1]]))
print('tg128 base %s, resolution %% %s' % (' / '.join('%.2f' % base[p] for p in passes), ' / '.join('%.3f' % r[p] for p in passes)))
for v in sorted({k[1] for k in res if k[1].startswith('krs-port-e')}, key=lambda x: int(x.split('e')[-1])):
    x = [res[(p, v)] for p in passes]
    print('  E=%-9s t/s %-15s overhead %-16s %s' % (v.split('e')[-1], ' / '.join('%.2f' % y[0] for y in x),
          ' / '.join('%.2f%%' % ((base[p] - y[0]) / base[p] * 100) for p, y in zip(passes, x)), ' | '.join(y[2] for y in x)))
