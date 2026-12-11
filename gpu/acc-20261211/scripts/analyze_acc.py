#!/usr/bin/env python3
"""analyze_acc.py OUTDIR...  (RULES-acc.md, 2026-12-11; units as analyze_mb.py, with a build dimension)

OUTDIR = out/acc-<pass><chunk>-<stamp> (pass a1, a2; chunk A or B; or pre). Units run-<cell>-<var>-<build>-<rep>.
Per unit: validity (RULES-acc.md). Per cell, build and pass: medians of the valid samples, the cost of
each map against the same build's zero (1530: empty2), the resolution, and s10 - p0. Counts: 1531-1533
sums against the cell's 1534 attempts and 12-03's numbers. Items with fewer than 3 valid samples (pp: 1)
are not read."""
import collections
import glob
import json
import os
import re
import statistics
import sys

sys.path.insert(0, '/home/jetson/src/bpftime-gpu-work/proto/mbench')
import analyze_mb as M  # noqa: E402  (metric, check_1534 of 12-03)

CELLS = ['hot', 'srad1', 'fivf', 'csg', 'chg', 'chc', 'fsel', 'pp']
VARS = ['empty', 'empty-aa', 'empty2', 'mo1530', 'mo1531', 'mo1532', 'mo1533', 'mo1534', 'mo1534-absent']
MAPS = ['mo1530', 'mo1531', 'mo1532', 'mo1533', 'mo1534', 'mo1534-absent']
COUNTS_1203 = {'hot': 946688000, 'srad1': 419430400, 'fsel': 4456448, 'fivf': 54525952,
               'csg': 5963776, 'chg': 10616832, 'chc': 45208576}
BUILDS = {'p0': '/home/jetson/src/bpftime-gpu-work/builds/p0-9cbfc34e1',
          's10': '/home/jetson/src/bpftime-gpu-work/builds/s10-92d68ce8c'}


def pp_metric(log):
    m = re.findall(r'"samples_ts": \[([^\]]*)\]', log)
    if not m:
        return None
    s = [float(x) for x in m[-1].split(',')]
    s = s[2:5] if len(s) >= 5 else s
    return statistics.median(s)


def unit(d, cell, var, build):
    bad = []
    meta = open(d + '/meta.txt').read() if os.path.exists(d + '/meta.txt') else ''
    log = open(d + '/client.log', errors='replace').read() if os.path.exists(d + '/client.log') else ''
    for k in ('client_rc', 'server_rc'):
        m = re.search(k + r'=(\d+)', meta)
        if not m or m.group(1) != '0':
            bad.append('%s %s' % (k, m.group(1) if m else 'missing'))
    t = pp_metric(log) if cell == 'pp' else M.metric(log)
    if t is None:
        bad.append('no timer')
    if 'loaded the patched image' not in log:
        bad.append('not patched')
    if 'could not be patched' in log:
        bad.append('could not be patched')
    if BUILDS[build] + '/attach/nv_attach_impl/pass' not in log:
        bad.append('not its own pass libraries')
    errs = re.findall(r'^.*\]\[error\].*$', log, re.M)
    if errs:
        bad.append('error lines: %s' % errs[0][:120])
    if 'is outside map' in log:
        bad.append('thread outside the map')
    ovr = 'PTX override' in log
    if cell in ('csg', 'chg', 'chc') and not ovr:
        bad.append('no PTX override')
    if cell not in ('csg', 'chg', 'chc') and ovr:
        bad.append('unexpected PTX override')
    if cell in ('fsel', 'fivf'):
        w, r = log.find('MB-PHASE warm-up done'), log.find('MB-PHASE region done')
        if w < 0 or r < 0:
            bad.append('phase marks missing')
        elif 'Temporary fatbin' in log[w:r]:
            bad.append('a fatbin loaded inside the timed region')
    extra = None
    if var.startswith('mo1534'):
        b2, extra = M.check_1534(d, var, log)
        bad += b2
    sums = None
    if var in ('mo1531', 'mo1532', 'mo1533'):
        s = open(d + '/server.log', errors='replace').read() if os.path.exists(d + '/server.log') else ''
        mm = re.search(r'type (153\d): sum (\d+), nonzero words (\d+), failed lookups (\d+)', s)
        sums = (int(mm.group(2)), int(mm.group(4))) if mm else None
        if sums is None:
            bad.append('no sum line')
    return t, bad, extra, sums


def cost(a, b, cell):
    """throughput lost in %: map item a against zero b (times in ms; pp: tokens/s)"""
    if cell == 'pp':
        return 100.0 * (b - a) / b
    return 100.0 * (a - b) / a


def main():
    data = {}
    for p in sys.argv[1:]:
        pl = re.match(r'acc-([a-z0-9]+?)[AB]?-\d', os.path.basename(p.rstrip('/'))).group(1)
        for d in sorted(glob.glob(p + '/run-*')):
            m = re.match(r'([a-z0-9]+)-(.+)-(p0|s10)-(\d+)$', os.path.basename(d)[4:])
            cell, var, build, rep = m.group(1), m.group(2), m.group(3), int(m.group(4))
            data.setdefault((pl, cell, var, build), []).append(unit(os.path.realpath(d), cell, var, build) + (rep,))
    pls = sorted({k[0] for k in data})
    print('passes', pls, 'units', sum(len(v) for v in data.values()),
          'invalid', sum(1 for v in data.values() for u in v if u[1]))
    print('\n== invalid units')
    for k in sorted(data):
        for t, bad, extra, sums, rep in data[k]:
            if bad:
                print('  %s %s %s %s #%d: t=%s %s' % (k + (rep, t, '; '.join(bad))))
    print('\n== counts (1531-1533 sums; 1534 attempts; 12-03)')
    for c in CELLS:
        for b in ('p0', 's10'):
            att = sorted({u[2][0]['ATTEMPTS'] for k, v in data.items() if k[1] == c and k[3] == b
                          and k[2].startswith('mo1534') for u in v if u[2]})
            for var in ('mo1531', 'mo1532', 'mo1533'):
                rows = [u[3] for k, v in data.items() if k[1:] == (c, var, b) for u in v]
                if not rows:
                    continue
                vals = sorted({r[0] for r in rows if r}); fl = sorted({r[1] for r in rows if r})
                exp = COUNTS_1203.get(c)
                ok = vals == att and (exp is None or vals == [exp]) and fl == [0]
                print('  %-6s %-4s %-7s runs %2d sums %s failed %s attempts %s 12-03 %s  %s' % (
                    c, b, var, len(rows), vals, fl, att, exp, 'OK' if ok else 'DIFFERENT'))
    med = {}
    for k, v in data.items():
        ok = [u[0] for u in v if not u[1]]
        n_need = 1 if k[1] == 'pp' or k[0] == 'pre' else 3
        med[k] = (statistics.median(ok), len(ok), min(ok), max(ok)) if len(ok) >= n_need else (None, len(ok), None, None)
    for c in CELLS:
        if not any(k[1] == c for k in data):
            continue
        unitname = 'tokens/s' if c == 'pp' else 'ms'
        print('\n== cell %s: median %s (n, min-max) per pass' % (c, unitname))
        for v in VARS:
            for b in ('p0', 's10'):
                row = []
                for p in pls:
                    m, n, lo, hi = med.get((p, c, v, b), (None, 0, None, None))
                    row.append('%10s (%d, %s)' % ('%.3f' % m if m else '-', n, '%.2f-%.2f' % (lo, hi) if m else '-'))
                print('    %-14s %-3s %s' % (v, b, ' | '.join(row)))
        res = {}
        for b in ('p0', 's10'):
            es = [med.get((p, c, 'empty', b), (None,))[0] for p in pls]
            shift = abs(cost(es[0], es[1], c)) if len(es) == 2 and all(es) else 0.0
            for p in pls:
                e, n, lo, hi = med.get((p, c, 'empty', b), (None,) * 4)
                a = med.get((p, c, 'empty-aa', b), (None,))[0]
                r = [shift]
                if e and a:
                    r.append(abs(cost(e, a, c)))
                if e and c != 'pp' and n > 1:
                    r.append(100.0 * (hi - lo) / e)
                res[(p, b)] = max(r)
        print('  resolution % (max of A/A, empty max-min, pass shift): ' + '  '.join(
            '%s %s %.3f' % (p, b, res[(p, b)]) for b in ('p0', 's10') for p in pls if (p, b) in res))
        print('  cost % (throughput lost against the same build\'s zero), per pass; s10 - p0; verdict:')
        for mp in MAPS:
            z = 'empty2' if mp == 'mo1530' else 'empty'
            cs = {}
            for b in ('p0', 's10'):
                for p in pls:
                    a = med.get((p, c, mp, b), (None,))[0]
                    zz = med.get((p, c, z, b), (None,))[0]
                    cs[(p, b)] = cost(a, zz, c) if a and zz else None
            if not any(cs.values()):
                continue
            diffs, verdict = [], []
            for p in pls:
                if cs.get((p, 'p0')) is None or cs.get((p, 's10')) is None:
                    diffs.append(None); continue
                dd = cs[(p, 's10')] - cs[(p, 'p0')]
                diffs.append(dd)
                lim = res[(p, 'p0')] + res[(p, 's10')]
                verdict.append('dearer' if dd > lim else ('cheaper' if dd < -lim else 'within'))
            v = verdict[0] if verdict and len(set(verdict)) == 1 else 'mixed %s' % verdict
            print('    %-14s p0 %s || s10 %s | s10-p0 %s | %s' % (
                mp, ' / '.join('%6.3f' % cs[(p, 'p0')] if cs.get((p, 'p0')) is not None else '   -  ' for p in pls),
                ' / '.join('%6.3f' % cs[(p, 's10')] if cs.get((p, 's10')) is not None else '   -  ' for p in pls),
                ' / '.join('%+6.3f' % x if x is not None else '-' for x in diffs), v))
        for b in ('p0', 's10'):
            for p in pls:
                recs = [(u[2][1]['records'], u[2][0].get('DELIVERIES')) for u in data.get((p, c, 'mo1534', b), []) if u[2]]
                if recs:
                    print('    1534 consumer %s %s: records/deliveries per run %s' % (b, p, sorted(recs)))


if __name__ == '__main__':
    main()
