"""Records, llama.cpp cells (RULES-rec-current.md 3.3, Q3-Q8, Q11).
usage: python3 -I analyze_rec_llama.py 'out/l1-*' 'out/l2-*' [...]
Each argument is one pass (a glob of driver output dirs). Per item: validity,
t/s, s per run, cost per attempt over its zero point, completeness, consumer."""
import glob, json, os, re, statistics, struct, sys

TOK = {'p32': 32, 'pp': 512, 'tg': 128, 'ldr': 128}
RUNS = {'p32': 6, 'pp': 6, 'tg': 5 + 1 / 128, 'ldr': 5 + 1 / 128}   # per process, warm-up included
THREADS = {'p32': 16384, 'pp': 524288, 'tg': 720896, 'ldr': 1}
# attempts per process (census; S8 analysis-add3 for ldr)
ATT = {'p32': 4233216, 'pp': 69206016, 'tg': 15711207424, 'ldr': 78202}
WARP = {'p32': 4233216 // 32, 'pp': 69206016 // 32, 'tg': 15711207424 // 32}
# zero point of each item (addendum 1: none-gx for rec-gx; A/A pairs; addendum 2: ldr overrides)
ZERO = {
    'p32': {'decl': 'empty', 'decl-live': 'decl', 'none': 'decl', 'none-aa': 'none', 'rec': 'none', 'rec-live': 'none',
            'o-nosys': 'none', 'o-word': 'none', 'o-nolock': 'none', 'o-ret': 'none',
            'drop1': 'none', 'drop16': 'none', 'silent': 'none', 'rec-te': 'none-te', 'none-te': 'decl',
            'rec-w': 'none-w', 'none-w': 'decl', 'sz16v128': 'none', 'sz56': 'none', 'sz128': 'none',
            'krs-def': 'none', 'ex': 'none', 'ex-1ms': 'none', 'empty': 'base'},
    'pp': {'empty': 'base', 'decl': 'empty', 'none': 'decl', 'none-aa': 'none', 'rec-ex': 'none', 'none-w': 'decl',
           'rec-w': 'none-w', 'none-gx': 'none-w', 'rec-gx': 'none-gx', 'krs-def': 'none'},
    'tg': {'empty': 'base', 'decl': 'empty', 'none-w': 'decl', 'none-w-aa': 'none-w', 'rec-w': 'none-w',
           'none-t': 'decl', 'rec-t': 'none-t'},
    'ldr': {'ldrf': 'base', 'ldrf-aa': 'ldrf', 'ldr': 'ldrf', 'o-nosys': 'ldrf', 'o-ret': 'ldrf'},
}
# the A/A pair of each cell (addendum 1, term iv)
AA = {'p32': ('none', 'none-aa'), 'pp': ('none', 'none-aa'), 'tg': ('none-w', 'none-w-aa'), 'ldr': ('ldrf', 'ldrf-aa')}
# further differences reported (Q3 parts, Q5, Q6, Q11)
PAIRS = {
    'p32': [('rec', 'o-nosys', 'membar.sys'), ('rec', 'o-word', 'byte copy (vs 8-byte stores)'),
            ('rec', 'o-nolock', 'CAS + exchange'), ('o-ret', 'none', 'the call alone'), ('rec', 'o-ret', 'the body'),
            ('rec-live', 'rec', 'live consumer (10 ms)'), ('decl-live', 'decl', 'polling empty rings'),
            ('rec-te', 'rec', 'entry vs exit (raw)'), ('sz16v128', 'rec', 'stride 39,192 vs 6,936 B'),
            ('sz56', 'sz16v128', '+40 B of record'), ('sz128', 'sz16v128', '+112 B of record'),
            ('drop1', 'drop16', 'drop stride 48 vs 408 B'), ('ex-1ms', 'ex', '1 ms vs 10 ms polls')],
    'pp': [('none-gx', 'none-w', 'gx layout, 32-B build')],
    'ldr': [('ldr', 'o-nosys', 'membar.sys of a sparse record'), ('o-ret', 'ldrf', 'the call alone')],
}
RATE_W = {'rec-w', 'none-w', 'rec-gx', 'none-gx', 'none-w-aa'}
NO_RECORDS = {'base', 'empty', 'decl', 'decl-live', 'none', 'none-aa', 'none-te', 'none-w', 'none-w-aa', 'none-t',
              'none-gx', 'ldrf', 'ldrf-aa', 'o-ret'}


def p32_counts():
    """per-tid attempts of rms_norm p32 per process: 43 launches of 16,384 and
    2 of 512 per run, 6 runs (census rows; checked against p32 rec's per_tid.bin)"""
    return [270 if t < 512 else 258 for t in range(16384)]


def expected(cell, var, thr, entries, live):
    """(attempts, predicted silent, exact delivered or None, exact dropped or None)"""
    if cell == 'ldr':
        return ATT['ldr'], 0, ATT['ldr'], 0
    if var in RATE_W:
        att = WARP[cell]
        return att, 0, (None if live else att), (None if live else 0)
    att = ATT[cell]
    if thr is None:
        thr = 1024
    if cell == 'p32':
        cnt = p32_counts()
    elif cell == 'pp':
        cnt = [132] * 524288
    else:
        return att, 0, None, None   # tg: launch sizes vary; thread_count = the largest launch
    written = cnt[:thr]
    silent = att - sum(written)
    if live:
        return att, silent, None, None
    dl = sum(min(c, entries) for c in written)
    return att, silent, dl, sum(written) - dl


def read(p):
    try:
        return open(p, errors='replace').read()
    except OSError:
        return ''


def item(run):
    meta, cl, sv = read(os.path.join(run, 'meta.txt')), read(os.path.join(run, 'client.log')), read(os.path.join(run, 'server.log'))
    o = {}
    m = re.search(r'client_rc=(\d+) client_ms=(\d+)', meta)
    o['crc'] = int(m.group(1)) if m else None
    m = re.search(r'server_rc=(\d+)', meta)
    o['src'] = int(m.group(1)) if m else None
    m = re.search(r'memavail_min_kb=(\d+)', meta)
    o['memmin_mb'] = int(m.group(1)) // 1024 if m else None
    m = re.search(r"VIC_ENV='([^']*)'", meta)
    o['vic_env'] = m.group(1) if m else ''
    m = re.search(r'"samples_ts": \[([^\]]*)\]', cl)
    o['ts'] = [float(x) for x in m.group(1).split(',')] if m else []
    o['matched_exit'] = len(re.findall(r'\[ptxpass\] kretprobe: matched=[1-9]', cl))
    o['matched_entry'] = len(re.findall(r'\[ptxpass\] kprobe_entry: matched=[1-9]', cl))
    o['patched'] = len(re.findall(r'loaded the patched image of the fatbin', cl))
    o['override'] = cl.count('PTX override')
    m = re.search(r'Registered shared memory with CUDA: addr=\S+ size=(\d+)', cl)
    o['seg'] = int(m.group(1)) if m else None
    m = re.search(r'has space for thread count (\d+)', sv)
    o['thr_req'] = int(m.group(1)) if m else None
    o['clamped'] = 'Clamped GPU ringbuf' in sv
    o['unable'] = 'Unable to allocate map' in sv
    d = re.findall(r'GPU dropped \d+ records since the last poll \((\d+) in all\)', sv)
    o['dropped'] = int(d[-1]) if d else 0
    o['drop_line'] = bool(d)
    o['bad_warn'] = len(re.findall(r'records apart|record of \d+ bytes', sv))
    o['devhash'] = cl.count('Device hash maps in')
    rj = os.path.join(run, 'rec.json')
    o['rec'] = json.load(open(rj)) if os.path.exists(rj) else None
    return o


def load(pattern):
    out = {}
    for d in sorted(glob.glob(pattern)):
        for f in sorted(os.listdir(d)):
            if not f.startswith('run-'):
                continue
            cell, var = f[4:].split('-', 1)
            if cell not in TOK:
                continue
            out[(cell, var)] = item(os.path.realpath(os.path.join(d, f)))
    return out


def s_per_run(cell, ts):
    return TOK[cell] / statistics.median(ts) if ts else None


def validity(cell, var, it):
    bad = []
    if it['crc'] != 0 or it['src'] != 0:
        bad.append('rc %s/%s' % (it['crc'], it['src']))
    if len(it['ts']) != 5:
        bad.append('samples %d' % len(it['ts']))
    if var == 'base':
        return bad
    if not it['patched'] or not (it['matched_exit'] or it['matched_entry']):
        bad.append('no attach proof')
    if var in ('none-te', 'rec-te') and not it['matched_entry']:
        bad.append('no entry match')
    if it['seg'] != 1024 * 1048576:
        bad.append('segment %s' % it['seg'])
    if it['clamped'] or it['unable']:
        bad.append('thread count not as requested')
    if it['devhash']:
        bad.append('routing ran')
    if it['bad_warn']:
        bad.append('ring warnings %d' % it['bad_warn'])
    r = it['rec']
    if var not in ('empty',):
        if not r or not r.get('done'):
            bad.append('no rec.json')
        elif r['final']['last_return'] != 0 and r.get('map'):
            bad.append('final drain did not end at 0')
    if var.startswith('o-') and it['override'] < 1:
        bad.append('no PTX override')
    if r and var in NO_RECORDS and (r['records'] or it['drop_line']):
        bad.append('records in a zero point')
    if r and var not in NO_RECORDS and r['records'] == 0:
        bad.append('no records')
    return bad


def thr_of(it):
    m = re.search(r'BPFTIME_MAP_GPU_THREAD_COUNT=(\d+)', it['vic_env'])
    return int(m.group(1)) if m else None


def get(P, cell, var):
    if cell == 'ldr' and var == 'base':
        return P.get(('tg', 'base'))
    return P.get((cell, var))


def spr(cell, it):
    return TOK[cell] / statistics.median(it['ts']) if it and it['ts'] else None


def s35(cell, it):
    """within-process spread of timed samples 3-5, s per run (addendum 1, iii)"""
    if not it or len(it['ts']) < 5:
        return 0.0
    t = it['ts'][2:5]
    return TOK[cell] / min(t) - TOK[cell] / max(t)


def att_run(cell, var):
    return (WARP[cell] if var in RATE_W else ATT[cell]) / RUNS[cell]


def shift(cell, passes, var):
    v = [spr(cell, get(P, cell, var)) for P in passes]
    v = [x for x in v if x]
    return max(v) - min(v) if len(v) > 1 else 0.0


def resolution(cell, passes, x, z):
    """s per run (addendum 1): the largest of (i) base's shift between passes,
    (ii) x's and z's shifts, (iii) samples 3-5 of x, z, base, (iv) the A/A pair"""
    terms = {'base shift': shift(cell, passes, 'base'), 'x shift': shift(cell, passes, x), 'z shift': shift(cell, passes, z)}
    terms['samples 3-5'] = max([s35(cell, get(P, cell, v)) for P in passes for v in (x, z, 'base')] or [0])
    a, b = AA[cell]
    aa = [abs(spr(cell, get(P, cell, a)) - spr(cell, get(P, cell, b))) for P in passes
          if get(P, cell, a) and get(P, cell, b) and get(P, cell, a)['ts'] and get(P, cell, b)['ts']]
    terms['A/A'] = max(aa or [0])
    k = max(terms, key=terms.get)
    return terms[k], k


def diff(cell, passes, x, z):
    ds = []
    for P in passes:
        xi, zi = get(P, cell, x), get(P, cell, z)
        if xi and zi and xi['ts'] and zi['ts']:
            ds.append(spr(cell, xi) - spr(cell, zi))
    res, why = resolution(cell, passes, x, z)
    a = att_run(cell, x)
    within = ds and all(abs(d) < res for d in ds)
    return ds, res, why, a, within


def report(passes):
    names = sorted({k for p in passes for k in p})
    print('== validity')
    nbad = 0
    for pi, P in enumerate(passes):
        for k in sorted(P):
            b = validity(k[0], k[1], P[k])
            if b:
                nbad += 1
                print('  pass %d %s:%s INVALID: %s' % (pi + 1, k[0], k[1], '; '.join(b)))
    print('  %d invalid runs of %d' % (nbad, sum(len(p) for p in passes)))
    for cell in ('p32', 'pp', 'tg', 'ldr'):
        keys = [k for k in names if k[0] == cell]
        if not keys:
            continue
        print('\n== %s (attempts per process %s, per timed run %.0f per thread / %.0f per warp leader; s per run = %d tokens / median t/s)'
              % (cell, ATT[cell], ATT[cell] / RUNS[cell], WARP.get(cell, 0) / RUNS[cell], TOK[cell]))
        print('  %-10s %-19s %-19s %-11s %-44s %-22s %-44s %s' % (
            'item', 't/s per pass', 's per run', 's1,s2/med', 'over zero, ns per attempt [resolution, term]', 'per delivered rec, ns',
            'delivered / dropped / silent (unaccounted)', 'consumer'))
        for k in keys:
            var = k[1]
            its = [P.get(k) for P in passes]
            ts = ['%.2f' % statistics.median(i['ts']) if i and i['ts'] else '-' for i in its]
            sp = ['%.5f' % spr(cell, i) if i and i['ts'] else '-' for i in its]
            first = ['%.2f,%.2f' % (i['ts'][0] / statistics.median(i['ts']), i['ts'][1] / statistics.median(i['ts']))
                     for i in its if i and len(i['ts']) == 5]
            z = ZERO[cell].get(var)
            over, per_rec = '-', []
            if z:
                ds, res, why, a, within = diff(cell, passes, var, z)
                if ds:
                    over = '%s vs %s [%.2f, %s]%s' % (' / '.join('%.2f' % (d * 1e9 / a) for d in ds), z, res * 1e9 / a, why,
                                                    ' within' if within else '')
                for pi, P in enumerate(passes):
                    i, zi = get(P, cell, var), get(P, cell, z)
                    r = i['rec'] if i else None
                    if r and r.get('records') and not i['dropped'] and zi and zi['ts'] and i['ts']:
                        per_rec.append('%.2f' % ((spr(cell, i) - spr(cell, zi)) * 1e9 / (r['records'] / RUNS[cell])))
            i0 = next((i for i in its if i), None)
            live = bool(i0 and i0['rec'] and i0['rec'].get('drain_us'))
            thr = thr_of(i0) if i0 else None
            entries = i0['rec']['map']['max_entries'] if i0 and i0['rec'] and i0['rec'].get('map') else None
            cnts = []
            for i in its:
                if not i or not i['rec'] or not i['rec'].get('map') or var in NO_RECORDS:
                    continue
                at, sil, edl, edr = expected(cell, var, thr, entries, live)
                dl, dr = i['rec']['records'], i['dropped']
                un = at - dl - dr - sil
                ok = '' if (edl is None or (dl == edl and dr == edr)) else ' EXPECTED %s/%s' % (edl, edr)
                cnts.append('%d / %d / %d (%d)%s' % (dl, dr, sil, un, ok))
            cons = []
            for i in its:
                r = i['rec'] if i else None
                if r and r.get('drain_us'):
                    cons.append('polls %d cpu %.2fs/%.0fs p50 %.2fms p99 %.2fms maxrec %d' % (
                        r['run']['polls'], r['run']['cpu_s'], r['run']['wall_s'], r['run']['poll_ns_median'] / 1e6,
                        r['run']['poll_ns_p99'] / 1e6, r['polls']['max_records']))
                elif r and r.get('map') and r['final']['records']:
                    cons.append('final %d in %.1f ms' % (r['final']['records'], r['final']['ms']))
            print('  %-10s %-19s %-19s %-11s %-44s %-22s %-44s %s' % (
                var, ' / '.join(ts), ' / '.join(sp), ' '.join(first), over, ' / '.join(per_rec) or '-',
                ' | '.join(cnts) or '-', ' | '.join(cons)))
        for x, z, what in PAIRS.get(cell, []):
            ds, res, why, a, within = diff(cell, passes, x, z)
            if ds:
                print('  pair %-9s - %-9s %-32s %s ns per attempt [resolution %.2f, %s]%s' % (
                    x, z, what, ' / '.join('%.2f' % (d * 1e9 / a) for d in ds), res * 1e9 / a, why, ' within resolution' if within else ''))
        print('  memory: minimum MemAvailable (MiB) per item: ' + ', '.join(
            '%s %s' % (k[1], '/'.join(str(P[k]['memmin_mb']) for P in passes if k in P)) for k in keys))
        chk = []
        for k in keys:
            tot = {c: sum(P[k]['rec']['checks'][c] for P in passes if k in P and P[k]['rec'] and 'checks' in P[k]['rec'])
                   for c in ('bad_tid', 'bad_size', 'w1_zero', 'w1_order', 'w1_dup', 'poll_order')}
            tot = {c: v for c, v in tot.items() if v}
            if tot:
                chk.append('%s %s' % (k[1], tot))
        print('  content checks with failures (sum over passes): %s' % ('; '.join(chk) or 'none'))


if __name__ == '__main__':
    report([load(a) for a in sys.argv[1:]])
