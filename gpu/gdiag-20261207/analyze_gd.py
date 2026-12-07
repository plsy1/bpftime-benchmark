#!/usr/bin/env python3
"""analyze_gd.py g1 OUTDIR | g2 OUT_T1 OUT_T2 [OUT_G2]  (RULES-gd.md, 2026-12-07)

g1: per run of the diagnostic pass, validity (rc, overrides on csg, ATTEMPTS, identities),
whether P11 is reproduced, and each mid-run 1534 pass split into call, wait, consume and idle
(from the `rec diag` lines), with the due-time terms; 1531's deliveries (`map diag` lines).
g2: fsel region medians per item and pass, resolution, added / held / delivery part and the
rule's outcome; deliveries, delivery and set-up time from the exit summaries; with OUT_G2,
every delivery of the diagnostic runs."""
import glob
import json
import os
import re
import statistics
import sys

ATT = {'hot': 946688000, 'csg': 5963776, 'fsel': 4456448}
DELIV_1203 = {'hot': 10, 'csg': 6}


def units(out):
    for d in sorted(glob.glob(out.rstrip('/') + '/run-*')):
        m = re.match(r'run-([a-z0-9]+)-(.+)-(\d+)$', os.path.basename(d))
        yield m.group(1), m.group(2), int(m.group(3)), os.path.realpath(d)


def text(p):
    try:
        return open(p, errors='replace').read()
    except OSError:
        return ''


def meta_ok(rd):
    m = text(rd + '/meta.txt')
    return 'client_rc=0' in m and 'server_rc=0' in m


def region(client):
    for pat in (r'^MB-METRIC ms=([0-9.]+)', r'^Region-ms: ([0-9.]+)',
                r'^Time consumed\(ms\): ([0-9.]+)'):
        mm = re.search(pat, client, re.M)
        if mm:
            return float(mm.group(1))
    return None


def rec_ok(rd, cell):
    try:
        d = json.load(open(rd + '/rec.json'))
    except (OSError, ValueError):
        return False, 'no rec.json', None
    s = d.get('status') or {}
    why = []
    if s.get('ATTEMPTS') != ATT[cell]:
        why.append('ATTEMPTS %s' % s.get('ATTEMPTS'))
    if s.get('FAULTS') or s.get('UNACCOUNTED_MAX'):
        why.append('faults/unaccounted')
    if s.get('ENQUEUED') != s.get('CONSUMED') or d.get('records') != s.get('CONSUMED'):
        why.append('enqueued %s consumed %s received %s' % (s.get('ENQUEUED'), s.get('CONSUMED'), d.get('records')))
    return not why, ' '.join(why), d


REC = re.compile(r'rec diag: pass (\d+)( exit)? flags (\w+) launch_at (\d+) us call (\d+) us wait (\d+) us '
                 r'consume (\d+) us; notes (\d+)->(\d+) syncs (\d+)->(\d+); enq (\d+) took (\d+) left (\d+) '
                 r'changed (\d) room (\d) reserve (\d+); due \+(-?\d+) \(guard \+(-?\d+) base \+(-?\d+) '
                 r'rec_timer (\d) rescan \+(-?\d+) sync (\d)\) work (\d+) us')
MAPD = re.compile(r'map diag: delivery (\d+) kind (\d+) at (\d+) us: (\d+) us \(launch (\d+), wait (\d+), '
                  r'copy (\d+)\), set-up so far (\d+) us, syncs (\d+), notes (\d+)')


def g1(out):
    for cell, var, rep, rd in units(out):
        client = text(rd + '/client.log')
        print('== %s %s #%d  (%s)' % (cell, var, rep, os.path.basename(rd)))
        valid = meta_ok(rd)
        why = [] if valid else ['rc']
        if cell == 'csg' and client.count('PTX override') != 1:
            valid = False; why.append('overrides %d' % client.count('PTX override'))
        reg = region(client)
        print('  region %s ms' % reg)
        if var.startswith('mo1534'):
            ok, w, d = rec_ok(rd, cell)
            if not ok:
                valid = False; why.append(w)
            if d:
                s = d['status']
                print('  records %s DELIVERIES %s ATTEMPTS %s RESERVED %s DROP_FULL %s SYNCS_COVERED %s HELD_PASSES %s' % (
                    d['records'], s.get('DELIVERIES'), s.get('ATTEMPTS'), s.get('RESERVED'), s.get('DROP_FULL'),
                    s.get('SYNCS_COVERED'), s.get('HELD_PASSES')))
                if var == 'mo1534':
                    rep11 = d['records'] <= 65536 and s.get('DELIVERIES', 99) <= 2 * DELIV_1203[cell]
                    print('  P11 reproduced: %s' % ('yes' if rep11 else 'NO'))
        else:
            mm = re.search(r'type (153\d): sum (\d+), nonzero words (\d+), failed lookups (\d+)', text(rd + '/server.log'))
            if not mm or int(mm.group(2)) != ATT[cell] or int(mm.group(4)) != 0:
                valid = False; why.append('sum %s' % (mm.groups() if mm else None))
        print('  VALID' if valid else '  INVALID: ' + ', '.join(why))
        passes = [m.groups() for m in REC.finditer(client)]
        if passes:
            rows = []
            for g in passes:
                (pn, ex, fl, at, call, wait, cons, n0, n1, s0, s1, enq, took, left, ch, room, res,
                 due, guard, base, rt, resc, sy, work) = g
                rows.append(dict(pass_=int(pn), exit=bool(ex), flags=fl, at=int(at), call=int(call), wait=int(wait),
                                 cons=int(cons), n0=int(n0), n1=int(n1), s0=int(s0), s1=int(s1), enq=int(enq),
                                 took=int(took), left=int(left), room=int(room), due=int(due), guard=int(guard),
                                 base=int(base), rt=int(rt), resc=int(resc), sync=int(sy), work=int(work)))
            t_first = rows[0]['at'] - rows[0]['call']
            print('  pass  exit  flags  start_ms  call_us   wait_us  cons_us  idle_us   notes      syncs  enq  room  '
                  'due_ms guard_ms base_ms rt resc sync')
            mid = [r for r in rows if not r['exit']]
            tot = dict(call=0, wait=0, cons=0, idle=0)
            for i, r in enumerate(rows):
                end = r['at'] + r['wait'] + r['cons']
                nxt = rows[i + 1] if i + 1 < len(rows) else None
                idle = (nxt['at'] - nxt['call'] - end) if nxt else 0
                if not r['exit']:
                    tot['call'] += r['call']; tot['wait'] += r['wait']; tot['cons'] += r['cons']
                    # the rule's span: from the first launch to the exit passes
                    # (the idle before the first exit pass included)
                    if nxt:
                        tot['idle'] += idle
                print('  %4d  %4s  %5s  %8.1f %8d %9d %8d %8d %5d->%-5d %2d->%-2d %5d %4d %7.1f %7.1f %7.1f %2d %5d %4d' % (
                    r['pass_'], 'exit' if r['exit'] else '', r['flags'], (r['at'] - r['call'] - t_first) / 1000,
                    r['call'], r['wait'], r['cons'], idle, r['n0'], r['n1'], r['s0'], r['s1'], r['enq'], r['room'],
                    r['due'] / 1000, r['guard'] / 1000, r['base'] / 1000, r['rt'], r['resc'], r['sync']))
            span = sum(tot.values())
            if span:
                print('  mid-run passes %d, span %.1f ms: call %.0f%%, wait %.0f%%, consume %.0f%%, idle %.0f%%' % (
                    len(mid), span / 1000, 100 * tot['call'] / span, 100 * tot['wait'] / span,
                    100 * tot['cons'] / span, 100 * tot['idle'] / span))
                top = max(tot, key=tot.get)
                print('  term above half: %s' % (top if tot[top] > span / 2 else 'none'))
        dl = [m.groups() for m in MAPD.finditer(client)]
        if dl:
            print('  1531 deliveries %d: launch us %s; wait us %s' % (
                len(dl), [int(g[4]) for g in dl[:12]], [int(g[5]) for g in dl[:12]]))
            ws = sorted(int(g[5]) for g in dl)
            print('  1531 wait median %d us, max %d us; launch max %d us' % (
                statistics.median(ws), ws[-1], max(int(g[4]) for g in dl)))
        for line in re.findall(r'GPU (?:record stream: \d+ passes.*|map delivery: (?:exit|map).*)', client):
            print('  ' + line[:200])


SUMLINE = re.compile(r'GPU map delivery: map \((\d+) words, (\d+) shards\): (\d+) deliveries, (\d+) us in all, '
                     r'longest (\d+) us, syncs covered (\d+)')
EXITLINE = re.compile(r'GPU map delivery: exit delivery of (\d+) maps; (\d+) deliveries in all, (\d+) us of snapshots, '
                      r'(\d+) us of set-up, (\d+) waits given up, (\d+) application syncs')


def g2(o1, o2, og=None):
    VARS = ['empty', 'empty-aa', 'mo1532', 'mo1532-hold']
    med = []
    for k, out in enumerate((o1, o2), 1):
        vals = {v: [] for v in VARS}
        info = {v: [] for v in VARS}
        for cell, var, rep, rd in units(out):
            client = text(rd + '/client.log')
            reg = region(client)
            why = []
            if not meta_ok(rd):
                why.append('rc')
            if reg is None:
                why.append('no metric')
            if var.startswith('mo1532'):
                mm = re.search(r'type 1532: sum (\d+), nonzero words (\d+), failed lookups (\d+)', text(rd + '/server.log'))
                if not mm or int(mm.group(1)) != ATT['fsel'] or int(mm.group(3)) != 0:
                    why.append('sum %s' % (mm.groups() if mm else None))
                sl = SUMLINE.search(client); el = EXITLINE.search(client)
                if var == 'mo1532-hold' and (not sl or int(sl.group(3)) != 1):
                    why.append('deliveries %s' % (sl.group(3) if sl else None))
                if sl and el:
                    info[var].append((int(sl.group(3)), int(sl.group(4)), int(sl.group(5)), int(el.group(4)),
                                      int(el.group(6))))
            if why:
                print('  pass %d INVALID %s #%d: %s' % (k, var, rep, ', '.join(why)))
                continue
            vals[var].append(reg)
        m = {v: statistics.median(vals[v]) for v in VARS if len(vals[v]) >= 3}
        med.append(m)
        print('pass %d (%s): valid %s' % (k, out, {v: len(vals[v]) for v in VARS}))
        for v in VARS:
            if v in m:
                print('  %-12s %9.2f ms  (%s)' % (v, m[v], ' '.join('%.1f' % x for x in sorted(vals[v]))))
        for v in ('mo1532', 'mo1532-hold'):
            for row in info[v]:
                print('  %-12s deliveries %d, %d us in all, longest %d us; set-up %d us; app syncs %d' % ((v,) + row))
    if len(med) == 2 and all(set(VARS) <= set(m) for m in med):
        aa = [abs(m['empty'] - m['empty-aa']) for m in med]
        shift = abs(med[0]['empty'] - med[1]['empty'])
        res = [max(a, shift) for a in aa]
        print('resolution: A/A %.2f / %.2f ms, empty pass shift %.2f ms' % (aa[0], aa[1], shift))
        rows = {}
        for name, a, b in (('added', 'mo1532', 'empty'), ('held', 'mo1532-hold', 'empty'),
                           ('delivery part', 'mo1532', 'mo1532-hold')):
            d = [m[a] - m[b] for m in med]
            beyond = all(abs(x) > r for x, r in zip(d, res)) and (d[0] > 0) == (d[1] > 0)
            rows[name] = (d, beyond)
            print('  %-14s %s - %s: %+.2f / %+.2f ms (%+.2f%% / %+.2f%% of %s)  %s' % (
                name, a, b, d[0], d[1], 100 * d[0] / med[0][a], 100 * d[1] / med[1][a], a,
                'BEYOND' if beyond else 'within'))
        dp, bd = rows['delivery part']; ad, _ = rows['added']
        frac = [x / y if y else 0 for x, y in zip(dp, ad)]
        print('  delivery part / added: %.0f%% / %.0f%%' % (100 * frac[0], 100 * frac[1]))
        if bd and dp[0] > 0 and all(f >= 2 / 3 for f in frac):
            out = 'the deliveries explain P14'
        elif bd and dp[0] > 0:
            out = 'the deliveries are part of P14'
        elif not any(abs(x) > r for x, r in zip(dp, res)):
            out = 'not the deliveries'
        else:
            out = 'passes disagree: unsettled'
        print('outcome: ' + out)
    if og:
        for cell, var, rep, rd in units(og):
            client = text(rd + '/client.log')
            dl = [tuple(int(x) for x in m.groups()) for m in MAPD.finditer(client)]
            print('== g2 %s #%d: region %s ms, %d deliveries' % (var, rep, region(client), len(dl)))
            for g in dl:
                print('  delivery %3d kind %d at %8.1f ms: %6d us (launch %6d, wait %6d, copy %6d) set-up %d us syncs %d notes %d' % (
                    g[0], g[1], (g[2] - dl[0][2]) / 1000, g[3], g[4], g[5], g[6], g[7], g[8], g[9]))
            for line in re.findall(r'GPU map delivery: (?:exit|map).*', client):
                print('  ' + line[:200])


if __name__ == '__main__':
    if sys.argv[1] == 'g1':
        g1(sys.argv[2])
    else:
        g2(*sys.argv[2:5])
