#!/usr/bin/env python3
"""W (PREREG-W.md): kernel consumer policies vs Tern on x86, and CPU per request.

Usage: analyze_w.py raw/W-.../rows.jsonl [more rows.jsonl ...]
Paired GMRs use analyze_c2.py's estimator (pairs over (round, rep), 95 % t-CI on log ratios).
CPU per request (descriptive): nginx and consumer on-CPU ns from schedstat, and all-CPU busy time
(sum over CPUs of busy_all x wall_s), each divided by the requests wrk completed.
Also usable on C2 rows (any leg names): pass --legs to choose them.
"""
import argparse, collections, json, math, os, statistics, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from analyze_c2 import effect, index, pairs, tci  # noqa: E402

KB = 'K+SSLSNIFF_PB_WAKEUP=32'
NAMES = {
    'B': 'B (untraced)', 'K': 'K (wakeup per sample)', KB: 'Kb (wakeup every 32)',
    'K+SSLSNIFF_PB_WAKEUP=64': 'K wakeup every 64', 'K+SSLSNIFF_PB_WAKEUP=128': 'K wakeup every 128',
    'K+SSLSNIFF_PB_WAKEUP=256': 'K wakeup every 256',
    'K@S4poll+SSLSNIFF_PB_WATERMARK=32768': 'Kwm (watermark 32 KiB)',
    'K@S4poll+SSLSNIFF_POLL_US=100+SSLSNIFF_PB_WAKEUP=1000000': 'Knap (nap 100 us, no wakeup)',
    'K@S4poll+SSLSNIFF_POLL_US=100+SSLSNIFF_PB_WATERMARK=32768': 'Knapwm (nap 100 us + watermark)',
    'Dnpc': 'Tern checked', 'Dn': 'Tern unchecked', 'Dxn+BPFTIME_DIAG_EXACT=1': 'Tern exact, checked',
}
KERNEL = [k for k in NAMES if k.startswith('K')]
TERN = ['Dnpc', 'Dn', 'Dxn+BPFTIME_DIAG_EXACT=1']


def load(paths):
    rows = []
    for p in paths:
        for line in open(p):
            r = json.loads(line)
            if r.get('warmup'):
                continue
            rows.append(r)
    return rows


def ci(xs):
    if len(xs) < 2:
        return (statistics.fmean(xs), None, None) if xs else (None, None, None)
    m, lo, hi, _ = tci(xs, 0.95)
    return m, lo, hi


def f3(t, nd=3):
    m, lo, hi = t
    if m is None:
        return 'n/a'
    return f'{m:.{nd}f}' + (f' [{lo:.{nd}f}, {hi:.{nd}f}]' if lo is not None else '')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('rows', nargs='+')
    ap.add_argument('--legs', help='comma-separated legs for the CPU table (default: all W legs present)')
    a = ap.parse_args()
    rows = load(a.rows)
    by = index(rows)
    legs = a.legs.split(',') if a.legs else [l for l in NAMES if any(l in d for d in by.values())]
    valid = collections.Counter(r['leg'] for r in rows if r.get('valid'))
    total = collections.Counter(r['leg'] for r in rows)

    print('## Throughput and losses (valid rows only)\n')
    print('| leg | n valid/all | req/s mean | reported lost / run (mean, max) | unreported ev / run (max) |')
    print('|---|---|---:|---:|---:|')
    for l in legs:
        rs = [r for r in rows if r['leg'] == l and r.get('valid')]
        if not rs:
            continue
        lost = [((r.get('cnt') or {}).get('lost') or 0) for r in rs]
        unrep = [r.get('unreported_ev') or 0 for r in rs]
        print(f"| {NAMES.get(l, l)} | {valid[l]}/{total[l]} | {statistics.fmean(r['rps'] for r in rs):,.0f} | "
              f"{statistics.fmean(lost):.1f}, {max(lost)} | {max(unrep)} |")

    print('\n## Paired GMRs (95 % CI), x = per-event difference in us\n')
    print('| contrast | n | GMR [95 % CI] | dx us/event [95 % CI] |')
    print('|---|---:|---|---|')
    def line(x, y):
        prs = pairs(by, x, y)
        if len(prs) < 3:
            return
        e = effect(prs)
        print(f"| {NAMES.get(x, x)} / {NAMES.get(y, y)} | {e['n']} | {e['gmr']:.4f} [{e['gmr95'][0]:.4f}, {e['gmr95'][1]:.4f}] | "
              f"{e['dx']:+.3f} [{e['dx95'][0]:+.3f}, {e['dx95'][1]:+.3f}] |")
    for v in KERNEL:
        if v != KB:
            line(v, KB)
    for t in TERN:
        for v in KERNEL:
            line(t, v)
    kmeans = {v: statistics.fmean(r['rps'] for r in rows if r['leg'] == v and r.get('valid'))
              for v in KERNEL if valid[v]}
    if kmeans:
        best = max(kmeans, key=kmeans.get)
        print(f'\nBest kernel variant by mean throughput: {NAMES.get(best, best)} ({kmeans[best]:,.0f} req/s)')

    print('\n## CPU per request, us (mean [95 % CI] over runs)\n')
    print('| leg | nginx | consumer | all CPUs (busy x wall) | all CPUs minus B\'s |')
    print('|---|---|---|---|---|')
    allb = None
    stats_by = {}
    for l in legs:
        rs = [r for r in rows if r['leg'] == l and r.get('valid') and r.get('req_wrk')]
        if not rs:
            continue
        ng = [r['nginx_cpu_ns'] / r['req_wrk'] / 1e3 for r in rs if r.get('nginx_cpu_ns')]
        sn = [r['sniff_cpu_ns'] / r['req_wrk'] / 1e3 for r in rs if r.get('sniff_cpu_ns')]
        al = [sum(v or 0 for v in r['busy_all'].values()) * r['wall_s'] / r['req_wrk'] * 1e6 for r in rs if r.get('busy_all')]
        stats_by[l] = (ng, sn, al)
        if l == 'B':
            allb = statistics.fmean(al)
    for l, (ng, sn, al) in stats_by.items():
        extra = f'{statistics.fmean(al) - allb:.2f}' if allb is not None else 'n/a'
        print(f'| {NAMES.get(l, l)} | {f3(ci(ng), 2)} | {f3(ci(sn), 2) if sn else "-"} | {f3(ci(al), 2)} | {extra} |')


if __name__ == '__main__':
    main()
