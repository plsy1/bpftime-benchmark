#!/usr/bin/env python3
"""RULES-gx.md: gpu_ext's threadhist and kernelretsnoop, original maps against ported, on R1b.
Validity, threadhist's map sum against RoPE-K's exits, kernelretsnoop's records against RoPE-K's
warps (1534: ATTEMPTS and its accounting), overhead against base, resolution, orig vs port.
usage: analyze_gx.py OUTDIR..."""
import json, os, re, statistics, struct, sys
PER = {'pp': 11534336, 'tg': 2883584}  # RoPE-K exits per prompt / per run's token (step0 e7)
def exits_ok(wl, got):
    per = PER[wl]
    if wl == 'pp':
        return got == 6 * per, '%d' % (6 * per)
    return 5 * per <= got <= 5 * per + per // 64, '%d-%d' % (5 * per, 5 * per + per // 64)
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
        if var.startswith('th-'):
            b = open(os.path.join(run, 'call_count.bin'), 'rb').read()
            tot = sum(struct.unpack('<%dQ' % (len(b) // 8), b))
            ok, want = exits_ok(wl, tot)
            info = 'sum %d (want %s)' % (tot, want)
            if not ok: bad.append(info)
        if var.startswith('krs-'):
            r = json.load(open(os.path.join(run, 'rec.json')))
            st = r.get('status') or {}
            delivered = r['records']
            warps_lo = (6 * PER[wl] if wl == 'pp' else 5 * PER[wl]) // 32
            if st:
                acc = st['RESERVED'] + st.get('OPEN', 0) + st['DROP_FULL'] + st.get('DROP_CLOSED', 0) + st.get('DROP_SIZE', 0) + st.get('DROP_ALIGN', 0) + st.get('DROP_UNROUTED', 0)
                info = 'attempts %d delivered %d drop_full %d (warps from step0 %d)' % (st['ATTEMPTS'], delivered, st['DROP_FULL'], warps_lo)
                if acc != st['ATTEMPTS'] or st['ENQUEUED'] != delivered: bad.append('accounting')
                if var == 'krs-port-full' and delivered != st['ATTEMPTS']: bad.append('not all delivered')
            else:
                info = 'delivered %d (warps from step0 %d)' % (delivered, warps_lo)
        res[(p, wl, var)] = (statistics.median(s) if s else None, bad, info)
passes = sorted(set(k[0] for k in res))
print('passes %s; items %d; invalid %d' % (passes, len(res), sum(1 for v in res.values() if v[1])))
for k, v in sorted(res.items()):
    if v[1]: print('  INVALID %s %s' % (k, v[1]))
for wl in ('pp', 'tg'):
    base = {p: res.get((p, wl, 'base'), (None,))[0] for p in passes}
    aa = {p: res.get((p, wl, 'base-aa'), (None,))[0] for p in passes}
    if not all(base.values()) or not all(aa.values()): continue
    r = {p: abs(base[p] - aa[p]) / base[p] * 100 for p in passes}
    print('\n== %s: base %s, resolution %%: %s' % (wl, ' / '.join('%.2f' % base[p] for p in passes), ' / '.join('%.3f' % r[p] for p in passes)))
    oh = {}
    for v in ('empty', 'th-orig', 'th-port', 'krs-orig', 'krs-port', 'krs-port-full'):
        x = [res.get((p, wl, v)) for p in passes]
        if not all(x): continue
        oh[v] = [(base[p] - y[0]) / base[p] * 100 for p, y in zip(passes, x)]
        print('  %-9s t/s %-18s overhead %-16s %s' % (v, ' / '.join('%.2f' % y[0] for y in x), ' / '.join('%.2f%%' % o for o in oh[v]), ' | '.join(y[2] for y in x if y[2])))
    for a, b in (('th-port', 'th-orig'), ('krs-port', 'krs-orig'), ('krs-port-full', 'krs-orig')):
        if a in oh and b in oh:
            d = [oh[a][i] - oh[b][i] for i in range(len(passes))]
            beyond = [abs(x) > 2 * r[p] for x, p in zip(d, passes)]
            v = ('cheaper' if d[0] < 0 else 'dearer') + ' in both passes' if all(beyond) and len(set(x < 0 for x in d)) == 1 else ('within' if not any(beyond) else 'mixed')
            print('  %s - %s: %s points -> %s' % (a, b, ' / '.join('%+.2f' % x for x in d), v))
