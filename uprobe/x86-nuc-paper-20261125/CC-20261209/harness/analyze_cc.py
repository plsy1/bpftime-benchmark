#!/usr/bin/env python3
"""CC (12-09): record contents of sslsniff -x captures. Parses each run's sniff-stdout.txt into records
(header: RW, time, comm, pid, len, uid, tid; data between DATA markers), then checks every WRITE against the canonical
response and every non-empty READ against the canonical request (canonical = most frequent payload per direction in
the kernel leg of the same policy), and len == data length (data shorter than len counts as truncated, not bad)."""
import collections, json, re, sys, glob, os
RAW = sys.argv[1]
rows = [json.loads(l) for l in open(f'{RAW}/rows.jsonl')]
HDR = re.compile(r'^(READ/RECV|WRITE/SEND|HANDSHAKE)\s+\S+\s+(\S+)\s+(-?\d+)\s+(-?\d+)\s+(-?\d+)\s+(-?\d+)\s*$')
def parse(path):
    recs = []; cur = None; data = None
    with open(path, 'r', errors='surrogateescape') as f:
        for line in f:
            if data is not None:
                if line.startswith('----- END DATA'):
                    cur['data'] = ''.join(data)[:-1] if data else ''; recs.append(cur); cur = None; data = None
                else:
                    data.append(line)
                continue
            m = HDR.match(line.rstrip('\n'))
            if m:
                if cur is not None: cur['data'] = None; recs.append(cur)
                cur = dict(rw=m.group(1), comm=m.group(2), pid=int(m.group(3)), len=int(m.group(4)), tid=int(m.group(6)))
            elif line.startswith('----- DATA -----') and cur is not None:
                data = []
    if cur is not None: cur['data'] = None; recs.append(cur)
    return recs
runs = []
for r in rows:
    cap = r.get('stdout_capture')
    if not cap: continue
    p = cap.replace('/out/', f'{RAW}/') if cap.startswith('/out/') else cap
    runs.append((r['leg'], r['rep'], r.get('valid'), p))
canon = {}
for pol in ('H4', 'H8O'):
    c = {'READ/RECV': collections.Counter(), 'WRITE/SEND': collections.Counter()}
    for leg, rep, v, p in runs:
        if leg.startswith('K#' + pol + '+'):
            for x in parse(p):
                if x['rw'] in c and x.get('data'): c[x['rw']][x['data']] += 1
    canon[pol] = {k: (v.most_common(1)[0][0] if v else None) for k, v in c.items()}
agg = collections.defaultdict(collections.Counter); examples = {}
for leg, rep, v, p in runs:
    pol = leg.split('#')[1].split('+')[0]
    for x in parse(p):
        a = agg[leg]; a['records'] += 1
        if x['rw'] not in canon[pol]: a['other'] += 1; continue
        if x['len'] <= 0: a['empty'] += 1; continue
        d = x.get('data')
        if d is None: a['nodata'] += 1; continue
        ok = d == canon[pol][x['rw']]
        if not ok and len(d.encode('utf-8', 'surrogateescape')) < x['len'] and canon[pol][x['rw']].startswith(d):
            a['truncated'] += 1; continue
        a['checked'] += 1
        if not ok:
            a['bad'] += 1; examples.setdefault(leg, (x['rw'], x['len'], d[:120]))
print('canonical lengths:', {p: {k: (len(v) if v else None) for k, v in c.items()} for p, c in canon.items()})
for leg in sorted(agg):
    a = agg[leg]; print(leg, dict(a), 'bad%%=%.4f' % (100 * a['bad'] / max(1, a['checked'])))
for leg, e in examples.items(): print('EXAMPLE', leg, e)
print('runs valid:', collections.Counter((l, v) for l, _, v, _ in runs))
