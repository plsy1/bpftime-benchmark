"""Records, k1 (RULES-rec-current.md 3.2, Q1, Q2, P3): pt_victim counts with
side counts and every record read back from the raw file.
usage: python3 -I analyze_rec_k1.py 'out/k1-*'"""
import glob, json, os, re, struct, sys
from collections import defaultdict

ATT = {'D16': 16 * 100096, 'G8': 16 * 14400, '2S': 512 * 384}
LEAD = {'D16': 16 * 3128, 'G8': 16 * 600}
CHECK_K = 0x5a5a5a5a5a5a5a5a


def expect(var, size):
    """(attempts, delivered, ret2+ret3, silent) [computed, 3.2]"""
    a = ATT[size]
    if var == 'k-w':
        return LEAD[size], LEAD[size], 0, 0
    if var in ('k-rec', 'k-live', 'k-te'):
        return a, a, 0, 0
    if var == 'k-drop1':
        tids = 100096 if size == 'D16' else 14400
        return a, tids, a - tids, 0
    if var == 'k-silent':
        return a, 32 * 16, 0, a - 32 * 16
    if var == 'k-over':
        return a, 0, a, 0
    if var.startswith('k-2s'):
        return a, None, None, 0
    raise KeyError(var)


def gaps(path, sz):
    """k-2s: gaps between consecutive records of one thread index (word 1)"""
    b = open(path, 'rb').read() if os.path.exists(path) else b''
    by = defaultdict(list)
    for i in range(len(b) // sz):
        w0, w1 = struct.unpack_from('<2Q', b, i * sz)
        by[w0 & 0xffffffff].append(w1)
    g = []
    for ts in by.values():
        ts.sort()
        g += [y - x for x, y in zip(ts, ts[1:])]
    g.sort()
    if not g:
        return 'no gaps'
    return 'same-tid gaps: min %d ns, median %d ns, %d of %d within 2 us' % (g[0], g[len(g) // 2], sum(1 for x in g if x <= 2000), len(g))


def raw_check(path, sz, entries_first):
    b = open(path, 'rb').read() if os.path.exists(path) else b''
    n = len(b) // sz
    seqs = defaultdict(set)
    dup = bad = zero_w1 = bad_first = seq_none = 0
    for i in range(n):
        w0, w1, w2, w3 = struct.unpack_from('<4Q', b, i * sz)
        tid = w0 & 0xffffffff
        if (w0 ^ w1 ^ w2 ^ CHECK_K) != w3:
            bad += 1
        if w1 == 0:
            zero_w1 += 1
        if w2 == 0xffffffffffffffff:
            seq_none += 1
            continue
        if w2 in seqs[tid]:
            dup += 1
        seqs[tid].add(w2)
        if entries_first and w2 >= entries_first:
            bad_first += 1
    return dict(records=n, tids=len(seqs), dup=dup, bad_check=bad, w1_zero=zero_w1, not_first=bad_first, seq_none=seq_none)


def main(pattern):
    bad_total = 0
    for d in sorted(glob.glob(pattern)):
        print('== %s' % d)
        for f in sorted(os.listdir(d)):
            if not f.startswith('run-k1-'):
                continue
            run = os.path.realpath(os.path.join(d, f))
            _, _, rest = f.split('-', 2)
            var, size = rest.rsplit('-', 1)
            meta = open(os.path.join(run, 'meta.txt')).read()
            sv = open(os.path.join(run, 'server.log'), errors='replace').read()
            cl = open(os.path.join(run, 'client.log'), errors='replace').read()
            rc = re.findall(r'(client|server)_rc=(\d+)', meta)
            rj = json.load(open(os.path.join(run, 'rec.json')))
            chk = open(os.path.join(run, 'chk.bin'), 'rb').read()
            w = struct.unpack('<%dQ' % (len(chk) // 8), chk)
            runs = sum(w[k * 8 + 0] for k in range(4))
            ret = [sum(w[k * 8 + 1 + r] for k in range(4)) for r in range(5)]
            d_ = re.findall(r'\((\d+) in all\)', sv)
            m_all = int(d_[-1]) if d_ else 0
            att, edl, edrop, esil = expect(var, size)
            sz = 40 if var == 'k-over' else 32
            raw = raw_check(run + '.raw', sz, 1 if var == 'k-drop1' else 0)
            ok = []
            ok.append(('rc 0', all(x == '0' for _, x in rc) and len(rc) == 2))
            ok.append(('ret0+..+ret3 = attempts', sum(ret[:4]) == att and ret[4] == 0))
            ok.append(('delivered = ret0', rj['records'] == ret[0]))
            ok.append(('(M in all) = ret2 + ret3', m_all == ret[2] + ret[3]))
            ok.append(('ret1 = predicted silent', ret[1] == esil))
            if edl is not None:
                ok.append(('delivered = expected', rj['records'] == edl))
                ok.append(('dropped = expected', ret[2] + ret[3] == edrop))
            ok.append(('raw = delivered', raw['records'] == rj['records']))
            ok.append(('no duplicate (tid, seq)', raw['dup'] == 0))
            ok.append(('check words', raw['bad_check'] == 0 and raw['w1_zero'] == 0))
            if var == 'k-drop1':
                ok.append(('drop-newest (seq 0 only)', raw['not_first'] == 0))
            c = rj['checks']
            ok.append(('per-poll tid order', c['poll_order'] == 0))
            if var == 'k-2s-nolock':
                ok = [(n_, v) for n_, v in ok if n_ in ('rc 0',)]
            if not var.startswith('k-2s'):
                ok.append(('per-tid order (timer, seq)', c['w1_order'] == 0 and c['seq_order'] == 0 and c['w1_dup'] == 0))
            fails = [n for n, v in ok if not v]
            bad_total += len(fails)
            extra = ''
            if var.startswith('k-2s'):
                if var == 'k-2s-nolock':
                    extra = ' POSITIVE CONTROL (no busy word): unaccounted %d of %d; chk ret0 %d vs delivered %d; raw anomalies %s;' % (
                        att - rj['records'] - ret[2] - ret[3], att, ret[0], rj['records'], {k: v for k, v in raw.items() if k != 'records'})
                extra += ' ' + gaps(run + '.raw', 32)
                m = re.search(r'"overlapping_pairs": (\d+), "overlap_ns": (\d+), "stream0_busy_ns": (\d+)', cl)
                extra += ' collisions(ret2)=%d of %d attempts (%.4f%%); overlap %s' % (
                    ret[2], att, 100.0 * ret[2] / att, ('%s pairs, %.1f of %.1f ms' % (m.group(1), int(m.group(2)) / 1e6, int(m.group(3)) / 1e6)) if m else '?')
            print('  %-9s %-4s attempts %8d (probe runs %8d) ret0-3 %s other %d | delivered %8d | M %8d | raw %s%s  %s' % (
                var, size, sum(ret[:4]), runs, ret[:4], ret[4], rj['records'], m_all,
                {k: v for k, v in raw.items() if k != 'records' and v}, extra,
                'ok' if not fails else 'FAIL: ' + '; '.join(fails)))
    print('failed checks: %d' % bad_total)


if __name__ == '__main__':
    main(sys.argv[1])
