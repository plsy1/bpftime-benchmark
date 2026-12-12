#!/usr/bin/env python3
"""RULES-rt.md: the real tools on llama.cpp, p0 against l3. Validity (rc, five samples, the
build's pass path, every count check of proto/meas/analyze.py), medians, overhead against the
pass's base, resolution |base - base-aa| / base per workload and pass, and the p0/l3 verdict.
usage: analyze_rt.py OUTDIR..."""
import os, re, statistics, sys
sys.path.insert(0, '/home/jetson/src/bpftime-gpu-work/proto/meas')
import analyze as A

TOOLS = ['lat', 'latmix', 'latold', 'hist', 'histold']
res = {}   # (pass, wl, var) -> (median t/s, valid, problems)
for out in sys.argv[1:]:
    p = re.match(r'(\w+)-\d{8}-\d{6}$', os.path.basename(out.rstrip('/'))).group(1)
    drv = open(os.path.join(out, 'driver.log'), errors='replace').read()
    for m in re.finditer(r'===== ITEM (\w+):(\S+) rc=(\d+) wall=\d+s client_rc=(\d+)(?: client_ms=\d+)?(?: passlines=(\d+))?(?: overrides=(\d+))?', drv):
        wl, var, rc, crc, pl = m.group(1), m.group(2), int(m.group(3)), int(m.group(4)), m.group(5)
        run = os.path.join(out, 'run-%s-%s' % (wl, var))
        s = A.samples(run)
        bad = []
        if rc or crc:
            bad.append('rc %d/%d' % (rc, crc))
        if len(s) != 5:
            bad.append('%d samples' % len(s))
        tool = var.rsplit('-', 1)[0] if var.endswith(('-p0', '-l3', '-r1', '-r1b')) else 'base'
        nov = m.group(6)
        if nov is not None and int(nov) != (1 if '~' in tool else 0):
            bad.append('overrides %s' % nov)
        tool = tool.split('~')[0]
        if tool != 'base':
            if not pl or int(pl) == 0:
                bad.append('no own pass path')
            try:
                for label, ok, detail in A.check(wl, tool, run):
                    if not ok:
                        bad.append('%s: %s' % (label, detail))
            except Exception as e:
                bad.append('check: %s' % e)
        res[(p, wl, var)] = (statistics.median(s) if s else None, not bad, bad)
passes = sorted(set(k[0] for k in res))
print('passes %s; items %d; invalid %d' % (passes, len(res), sum(1 for v in res.values() if not v[1])))
for k, v in sorted(res.items()):
    if not v[1]:
        print('  INVALID %s %s' % (k, v[2]))
for wl in ('pp', 'tg'):
    print('\n== %s: tokens/s (median of 5) per pass, overhead against base' % wl)
    base = {p: res.get((p, wl, 'base'), (None,))[0] for p in passes}
    aa = {p: res.get((p, wl, 'base-aa'), (None,))[0] for p in passes}
    if not all(base.values()) or not all(aa.values()):
        print('  (no base in some pass)'); continue
    r = {p: abs(base[p] - aa[p]) / base[p] * 100 if base[p] and aa[p] else None for p in passes}
    print('  base %s   base-aa %s   resolution %%: %s' % (
        ' / '.join('%.2f' % base[p] for p in passes), ' / '.join('%.2f' % aa[p] for p in passes),
        ' / '.join('%.3f' % r[p] for p in passes)))
    for t in TOOLS:
        row = {}
        for b in ('p0', 'l3', 'r1', 'r1b'):
            v = [res.get((p, wl, '%s-%s' % (t, b))) for p in passes]
            if not any(v):
                continue
            row[b] = [((base[p] - x[0]) / base[p] * 100) if x and x[0] else None for p, x in zip(passes, v)]
            ts = ' / '.join('%.2f' % x[0] if x and x[0] else '-' for x in v)
            print('  %-8s %-3s t/s %-22s overhead %s' % (t, b, ts, ' / '.join('%.2f%%' % o if o is not None else '-' for o in row[b])))
        for x_, y_ in (('l3', 'p0'), ('r1', 'l3'), ('r1', 'p0'), ('r1b', 'l3'), ('r1b', 'p0')):
            if x_ not in row or y_ not in row or not all(o is not None for o in row[x_] + row[y_]):
                continue
            d = [row[x_][i] - row[y_][i] for i in range(len(passes))]
            beyond = [abs(x) > 2 * r[p] for x, p in zip(d, passes)]
            verdict = ('cheaper' if d[0] < 0 else 'dearer') + ' in both passes' if all(beyond) and len(set(x < 0 for x in d)) == 1 else ('within' if not any(beyond) else 'mixed')
            print('  %-8s %s - %s: %s points  -> %s' % (t, x_, y_, ' / '.join('%+.2f' % x for x in d), verdict))

# A2: the register-limited variant, tg128
if any('~' in k[2] for k in res):
    print('\n== A2 (tg128): overhead per item and pass')
    base = {p: res.get((p, 'tg', 'base'), (None,))[0] for p in passes}
    aa = {p: res.get((p, 'tg', 'base-aa'), (None,))[0] for p in passes}
    r = {p: abs(base[p] - aa[p]) / base[p] * 100 for p in passes}
    print('  resolution %%: %s' % ' / '.join('%.3f' % r[p] for p in passes))
    oh = {}
    for v in ('lat-p0', 'lat-l3', 'lat~ctl-l3', 'lat~r56-l3', 'lat~r60-l3'):
        x = [res.get((p, 'tg', v)) for p in passes]
        if not any(x):
            continue
        oh[v] = [(base[p] - y[0]) / base[p] * 100 if y and y[0] else None for p, y in zip(passes, x)]
        print('  %-11s t/s %s  overhead %s' % (v, ' / '.join('%.2f' % y[0] for y in x if y), ' / '.join('%.2f%%' % o for o in oh[v] if o is not None)))
    for a_, b_ in (('lat~ctl-l3', 'lat-l3'), ('lat~r56-l3', 'lat-l3'), ('lat~r56-l3', 'lat-p0'), ('lat~r60-l3', 'lat-l3'), ('lat~r60-l3', 'lat-p0'), ('lat~r60-l3', 'lat~ctl-l3'), ('lat~r56-l3', 'lat~ctl-l3'), ('lat-l3', 'lat-p0')):
        if a_ not in oh or b_ not in oh:
            continue
        d = [oh[a_][i] - oh[b_][i] for i in range(len(passes))]
        beyond = [abs(x) > 2 * r[p] for x, p in zip(d, passes)]
        v = ('cheaper' if d[0] < 0 else 'dearer') + ' in both passes' if all(beyond) and len(set(x < 0 for x in d)) == 1 else ('within' if not any(beyond) else 'mixed')
        print('  %s - %s: %s points -> %s' % (a_, b_, ' / '.join('%+.2f' % x for x in d), v))

