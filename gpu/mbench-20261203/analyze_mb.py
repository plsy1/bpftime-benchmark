#!/usr/bin/env python3
"""analyze_mb.py OUTDIR_PASS1 OUTDIR_PASS2  (RULES-mbench.md, 2026-12-03)

Per unit (run-<cell>-<var>-<rep> in each pass's out dir): validity (loader and
victim rc 0, the timer printed, the probe patched in, no [error] line in the
client log, no thread outside the 1532 slots; 1534: routing and the identities)
and the time of the victim's timed region (ms). Per cell and pass: medians of
the valid samples, drops against the zero point (1530 against empty2, the other
maps against empty) in % of the map item's time, the framework, the A/A pair,
the resolution; 1534's delivery figures. Items with fewer than 3 valid samples
are not read."""
import glob
import json
import os
import re
import statistics
import sys

SHARE = {'hot': 0.998, 'srad1': 0.38, 'ludi': 0.73, 'fsel': 0.318, 'fivf': 0.96,
         'csg': 0.996, 'chg': 0.99, 'chc': 0.994}  # the probed kernel's share of the region (census)
VARS = ['base', 'empty', 'empty-aa', 'empty2', 'mo1530', 'mo1531', 'mo1532',
        'mo1533', 'mo1534', 'mo1534-absent']
MAPS = ['mo1530', 'mo1531', 'mo1532', 'mo1533', 'mo1534', 'mo1534-absent']
NAMES = {'mo1530': '线程本地 map(1530)', 'mo1531': '求和数组(1531)',
         'mo1532': '每线程数组(1532)', 'mo1533': '设备哈希表(1533)',
         'mo1534': '记录流(1534), a consumer', 'mo1534-absent': '记录流(1534), no consumer'}


def metric(log):
    for pat in (r'^Region-ms: ([0-9.]+)', r'^Time consumed\(ms\): ([0-9.]+)',
                r'^MB-METRIC ms=([0-9.]+)'):
        m = re.findall(pat, log, re.M)
        if m:
            return float(m[-1])
    return None


def check_1534(d, var, log):
    bad = []
    routes = re.findall(r'Record streams in \S+: (\d+) output calls made emit calls, '
                        r'(\d+) made count calls, (\d+) left to the trampoline', log)
    if not routes or not all(int(e) >= 1 and int(n) == 0 and int(l) == 0 for e, n, l in routes):
        bad.append('routing %s' % routes)
    try:
        rec = json.load(open(d + '/rec.json'))
    except Exception as e:
        return bad + ['rec.json %s' % e], None
    s = rec['status']
    if not (s['OPEN'] == 0 and s['ATTEMPTS'] == s['RESERVED'] + s['OPEN'] + s['DROP_FULL'] +
            s['DROP_CLOSED'] + s['DROP_SIZE'] + s['DROP_ALIGN'] + s['DROP_UNROUTED']):
        bad.append('attempts identity')
    if not (s['DROP_NO_ROOM'] == 0 and s['PENDING'] == 0 and s['RESERVED'] == s['ENQUEUED'] +
            s['PENDING'] + s['DROP_NO_ROOM'] + s['DROP_EXIT_QUEUE_FULL'] + s['LOST_PENDING_AT_EXIT']):
        bad.append('reserved identity')
    if not (s['ENQUEUED'] == s['CONSUMED'] == rec['records']):
        bad.append('enqueued/consumed/records')
    if not (s['FAULTS'] == 0 and s['UNACCOUNTED_MAX'] == 0 and s['READER_STATE'] == 0 and
            s['EXIT_DELIVERY'] == 1 and s['STATE'] == 2 and s['OWNER_PID'] == 0):
        bad.append('state words')
    # the loader's record checks are for part 1's 32-B check records of B7 (pt_srec);
    # the minimal probe writes 8-B constants, so they do not apply (as in B7's part 2)
    return bad, (s, rec)


def unit(d, cell, var):
    bad = []
    meta = open(d + '/meta.txt').read() if os.path.exists(d + '/meta.txt') else ''
    log = open(d + '/client.log', errors='replace').read() if os.path.exists(d + '/client.log') else ''
    for k in ('client_rc', 'server_rc'):
        m = re.search(k + r'=(\d+)', meta)
        if not m or m.group(1) != '0':
            bad.append('%s %s' % (k, m.group(1) if m else 'missing'))
    t = metric(log)
    if t is None:
        bad.append('no timer')
    if var != 'base' and 'loaded the patched image' not in log:
        bad.append('not patched')
    errs = re.findall(r'^.*\]\[error\].*$', log, re.M)
    if errs:
        bad.append('error lines: %s' % errs[0][:120])
    if 'is outside map' in log:
        bad.append('thread outside the map')
    if cell in ('csg', 'chg', 'chc') and var != 'base' and 'PTX override' not in log:
        bad.append('no PTX override (CUTLASS: the patched module needs .version 9.2)')
    if cell in ('fsel', 'fivf'):
        w, r = log.find('MB-PHASE warm-up done'), log.find('MB-PHASE region done')
        if w < 0 or r < 0:
            bad.append('phase marks missing')
        elif 'Temporary fatbin' in log[w:r]:
            bad.append('a fatbin loaded inside the timed region')
    extra = None
    if var.startswith('mo1534'):
        b2, extra = check_1534(d, var, log)
        bad += b2
    return t, bad, extra


def pct(a, b):
    return 100.0 * (a - b) / a


def main():
    passes = sys.argv[1:]
    data = {}  # (pass, cell, var) -> list of (t, bad, extra, rep)
    for p in passes:
        pl = os.path.basename(p.rstrip('/')).split('-')[1]
        for d in sorted(glob.glob(p + '/run-*')):
            name = os.path.basename(d)[4:]
            m = re.match(r'([a-z0-9]+)-(.+)-(\d+)$', name)
            cell, var, rep = m.group(1), m.group(2), int(m.group(3))
            t, bad, extra = unit(os.path.realpath(d), cell, var)
            data.setdefault((pl, cell, var), []).append((t, bad, extra, rep))
    pls = sorted({k[0] for k in data})
    cells = [c for c in SHARE if any(k[1] == c for k in data)]
    print('passes', pls)
    print('\n== invalid samples')
    for k in sorted(data):
        for t, bad, extra, rep in data[k]:
            if bad:
                print('  %s %s %s #%d: t=%s %s' % (k[0], k[1], k[2], rep, t, '; '.join(bad)))
    med = {}
    for k, v in data.items():
        ok = [t for t, bad, e, r in v if not bad]
        med[k] = (statistics.median(ok), len(ok), min(ok), max(ok)) if len(ok) >= 3 else (None, len(ok), None, None)
    for c in cells:
        print('\n== cell %s (probed kernel %.1f%% of the region)' % (c, 100 * SHARE[c]))
        print('  median ms (valid samples, min-max) per pass:')
        for v in VARS:
            row = []
            for p in pls:
                m, n, lo, hi = med.get((p, c, v), (None, 0, None, None))
                row.append('%10s (%d, %s)' % ('%.2f' % m if m else '-', n,
                                              '%.2f-%.2f' % (lo, hi) if m else '-'))
            print('    %-14s %s' % (v, ' | '.join(row)))
        res = []
        for p in pls:
            e, n, lo, hi = med.get((p, c, 'empty'), (None,) * 4)
            a = med.get((p, c, 'empty-aa'), (None,))[0]
            r = []
            if e and a:
                r.append(abs(pct(e, a)))
            if e:
                r.append(100.0 * (hi - lo) / e)
            res.append(r)
        es = [med.get((p, c, 'empty'), (None,))[0] for p in pls]
        shift = abs(100.0 * (es[0] - es[1]) / es[0]) if len(es) == 2 and all(es) else 0.0
        resol = [max(r + [shift]) if r else None for r in res]
        print('  resolution per pass (max of A/A, empty max-min, pass shift %.2f%%): %s'
              % (shift, ' | '.join('%.2f%%' % x if x is not None else '-' for x in resol)))
        print('  drop in %% of the item\'s time (per pass), [divided by the kernel share]:')
        for v, z in [('empty', 'base'), ('empty2', 'base')] + [(m, 'empty2' if m == 'mo1530' else 'empty') for m in MAPS] + [('mo1534', 'mo1534-absent')]:
            ds = []
            for p in pls:
                a = med.get((p, c, v), (None,))[0]
                b = med.get((p, c, z), (None,))[0]
                ds.append(pct(a, b) if a and b else None)
            label = NAMES.get(v, v) if (v, z) != ('mo1534', 'mo1534-absent') else '1534 delivery (consumer vs none)'
            sgn = ''
            if all(x is not None for x in ds) and len(ds) == 2 and ds[0] * ds[1] < 0:
                sgn = '  signs differ'
            within = ''
            if all(x is not None for x in ds) and all(r is not None and abs(x) < r for x, r in zip(ds, resol)):
                within = '  within resolution'
            print('    %-34s vs %-13s %s  [%s]%s%s' % (label, z,
                  ' / '.join('%6.2f%%' % x if x is not None else '   -   ' for x in ds),
                  ' / '.join('%6.2f%%' % (x / SHARE[c]) if x is not None else '-' for x in ds), sgn, within))
        for v in ('mo1534', 'mo1534-absent'):
            for p in pls:
                for t, bad, extra, rep in data.get((p, c, v), []):
                    if extra:
                        s, rec = extra
                        print('    1534 %s %s #%d: attempts %d kept %d (%.4f%%) records %d deliveries %d held %d syncs_covered %d batches %s t=%s'
                              % (v, p, rep, s['ATTEMPTS'], s['RESERVED'], 100.0 * s['RESERVED'] / max(1, s['ATTEMPTS']),
                                 rec['records'], s['DELIVERIES'], s['HELD_PASSES'], s['SYNCS_COVERED'],
                                 rec.get('stream', {}).get('batches'), t))


if __name__ == '__main__':
    main()
