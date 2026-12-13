#!/usr/bin/env python3
"""RULES-r2.md G3: R1b against R2, kernelretsnoop-port by stream size, tg128 and pp512."""
import json, os, re, statistics, sys
res = {}
for out in sys.argv[1:]:
    p = re.match(r'(\w+)-\d{8}-\d{6}$', os.path.basename(out.rstrip('/'))).group(1)
    for d in os.listdir(out):
        m = re.match(r'run-(pp|tg)-(.+)$', d)
        if not m: continue
        run = os.path.join(out, d)
        t = open(run + '/client.log', errors='replace').read()
        s = re.search(r'"samples_ts":\s*\[([^\]]*)\]', t)
        ok = 'client_rc=0' in open(run + '/meta.txt').read() and s is not None and len(s.group(1).split(',')) == 5
        info = ''
        if os.path.exists(run + '/rec.json'):
            r = json.load(open(run + '/rec.json')); st = r.get('status', {})
            info = '%d/%d' % (r['records'], st.get('ATTEMPTS', 0)); ok = ok and r['records'] == st.get('ATTEMPTS', -1)
        res[(p, m.group(1), m.group(2))] = (statistics.median(float(x) for x in s.group(1).split(',')) if s else None, ok, info)
passes = sorted(set(k[0] for k in res))
print('passes %s; items %d; invalid %s' % (passes, len(res), [k for k, v in res.items() if not v[1]]))
for wl in ('tg', 'pp'):
    base = {p: res[(p, wl, 'base')][0] for p in passes}; aa = {p: res[(p, wl, 'base-aa')][0] for p in passes}
    r = {p: abs(base[p] - aa[p]) / base[p] * 100 for p in passes}
    print('\n== %s: base %s, resolution %% %s' % (wl, ' / '.join('%.2f' % base[p] for p in passes), ' / '.join('%.3f' % r[p] for p in passes)))
    for v in sorted({k[2] for k in res if k[1] == wl and k[2].startswith('krs') and not k[2].endswith('@r2')}):
        oh = {}
        for b in ('', '@r2'):
            x = [res[(p, wl, v + b)] for p in passes]
            oh[b] = [(base[p] - y[0]) / base[p] * 100 for p, y in zip(passes, x)]
            print('  %-24s t/s %-15s overhead %-15s delivered %s' % (v + (b or '@r1b'), ' / '.join('%.2f' % y[0] for y in x), ' / '.join('%.2f%%' % o for o in oh[b]), ' | '.join(y[2] for y in x)))
        d = [oh['@r2'][i] - oh[''][i] for i in range(len(passes))]
        beyond = [abs(x) > 2 * r[p] for x, p in zip(d, passes)]
        verdict = ('cheaper' if d[0] < 0 else 'dearer') + ' in both passes' if all(beyond) and len(set(x < 0 for x in d)) == 1 else ('within' if not any(beyond) else 'mixed')
        print('  %-24s r2 - r1b: %s points -> %s' % ('', ' / '.join('%+.2f' % x for x in d), verdict))
