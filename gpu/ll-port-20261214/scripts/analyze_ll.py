#!/usr/bin/env python3
"""RULES-ll.md: launchlate, gpu_ext's form (ll-orig) against the port (ll-port) and the uprobe alone
(up-only), graphs off (A3). Validity, the pairing gate, the histograms, overhead against base,
resolution |base - base-aa|; differences between items beyond 2 x resolution (as analyze_gx.py).
usage: analyze_ll.py OUTDIR..."""
import json, os, re, statistics, sys
WANT = {'pp': 132, 'tg': 14102}
def samples(run):
    t = open(os.path.join(run, 'client.log'), errors='replace').read()
    m = re.search(r'"samples_ts":\s*\[([^\]]*)\]', t)
    return [float(x) for x in m.group(1).split(',')] if m else []
res = {}
for out in sys.argv[1:]:
    p = re.match(r'(\w+)-\d{8}-\d{6}$', os.path.basename(out.rstrip('/'))).group(1)
    drv = open(os.path.join(out, 'driver.log'), errors='replace').read()
    for m in re.finditer(r'===== ITEM (\w+):(\S+) rc=(\d+) wall=\d+s client_rc=(\d+)(?: client_ms=\d+)?(?: passlines=(\d+))?', drv):
        wl, var, rc, crc, pl = m.group(1), m.group(2), int(m.group(3)), int(m.group(4)), m.group(5)
        run = os.path.join(out, 'run-%s-%s' % (wl, var))
        s = samples(run); bad = []; info = ''
        if rc or crc: bad.append('rc')
        if len(s) != 5: bad.append('%d samples' % len(s))
        if var not in ('base', 'base-aa') and (not pl or int(pl) == 0): bad.append('no pass path')
        if 'GGML_CUDA_DISABLE_GRAPHS=1' not in open(os.path.join(run, 'meta.txt')).read(): bad.append('graphs on')
        if var not in ('base', 'base-aa'):
            j = json.load(open(os.path.join(run, 'll.json')))
            w = WANT[wl]
            if var == 'll-orig':
                q = j['queue_state']; h = j['orig_hist']
                info = 'queue %s hist %s' % (q, h)
                if q[0] != w or q[1] != w or q[2] or q[3] or sum(h) != w: bad.append('gate ' + info)
            else:
                info = 'host %d' % j['host']
                if j['host'] != w or j['host_order']: bad.append('gate host')
                if var == 'll-port':
                    info += ' device %d paired %d neg %d hist %s p50 %.3f ms' % (j['device'], j['paired'], j['negative'], j['hist'], j['delta_ns']['p50'] / 1e6)
                    if j['device'] != w or j['paired'] != w or j['device_order'] or j['negative']: bad.append('gate device')
        res[(p, wl, var)] = (statistics.median(s) if s else None, bad, info)
passes = sorted(set(k[0] for k in res))
print('passes %s; items %d; invalid %d' % (passes, len(res), sum(1 for v in res.values() if v[1])))
for k, v in sorted(res.items()):
    if v[1]: print('  INVALID %s %s' % (k, v[1]))
for wl in ('pp', 'tg'):
    base = {p: res[(p, wl, 'base')][0] for p in passes}
    aa = {p: res[(p, wl, 'base-aa')][0] for p in passes}
    r = {p: abs(base[p] - aa[p]) / base[p] * 100 for p in passes}
    print('\n== %s: base %s t/s, resolution %%: %s' % (wl, ' / '.join('%.2f' % base[p] for p in passes), ' / '.join('%.3f' % r[p] for p in passes)))
    oh = {}
    for v in ('up-only', 'll-orig', 'll-port'):
        x = [res[(p, wl, v)] for p in passes]
        oh[v] = [(base[p] - y[0]) / base[p] * 100 for p, y in zip(passes, x)]
        vs = ['beyond' if abs(o) > r[p] else 'within' for o, p in zip(oh[v], passes)]
        print('  %-8s t/s %-18s overhead %-18s (%s)' % (v, ' / '.join('%.2f' % y[0] for y in x), ' / '.join('%.2f%%' % o for o in oh[v]), ', '.join(vs)))
        for y in x: print('           ' + y[2])
    for a, b in (('ll-port', 'll-orig'), ('ll-port', 'up-only'), ('ll-orig', 'up-only')):
        d = [oh[a][i] - oh[b][i] for i in range(len(passes))]
        beyond = [abs(x) > 2 * r[p] for x, p in zip(d, passes)]
        v = ('cheaper' if d[0] < 0 else 'dearer') + ' in both passes' if all(beyond) and len(set(x < 0 for x in d)) == 1 else ('within' if not any(beyond) else 'mixed')
        print('  %s - %s: %s points -> %s' % (a, b, ' / '.join('%+.2f' % x for x in d), v))
