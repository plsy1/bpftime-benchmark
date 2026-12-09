#!/usr/bin/env python3
"""RULES-k11.md amendment A4, pass s1: validity and the committed reading from each item's nsys
trace (<out>/<item>.sqlite, CUPTI_ACTIVITY_KIND_KERNEL) of the 68 launches of the probed kernel.
usage: nsys_read_k11.py OUT [TIMED_DISPATCH_MS_P1 TIMED_DISPATCH_MS_P2]"""
import os, re, sqlite3, sys

out = sys.argv[1]
timed = [float(x) for x in sys.argv[2:4]] if len(sys.argv) > 3 else None
K = '_ZN5faiss3gpu12l2SelectMinKIifLi32ELi2ELi128EEEvNS0_6TensorIT0_Li2ELb1ElNS0_6traits16DefaultPtrTraitsEEENS2_IS3_Li1ELb1ElS5_EES6_NS2_IlLi2ELb1ElS5_EEiS3_'
ITEMS = ['empty', 'empty-aa', 'mo1532', 'o1532-faithful', 'o1532-r48', 'o1532-nowarn', 'o1532-nohost', 'o1532-bare']
PTXAS = {'empty': 48, 'empty-aa': 48, 'mo1532': 49, 'o1532-faithful': 48, 'o1532-r48': 33,
         'o1532-nowarn': 47, 'o1532-nohost': 50, 'o1532-bare': 48}
BLOCKS = {'empty': 10, 'empty-aa': 10, 'mo1532': 9, 'o1532-faithful': 10, 'o1532-r48': 12,
          'o1532-nowarn': 10, 'o1532-nohost': 9, 'o1532-bare': 10}  # occ-k11.txt (driver calculator)
PRED = {b: ((512 / (8 * b)) / 6.4, -(-512 // (8 * b)) / 7) for b in (9, 10, 12)}  # (waves, rounds) ratios to faithful (10 blocks: 6.40 waves, 7 rounds)
EXEC, WORDS = 4456448, 65536


def text(p):
    try:
        return open(p, errors='replace').read()
    except OSError:
        return ''


def launches(item):
    p = os.path.join(out, '%s.sqlite' % item)
    if not os.path.exists(p):
        return None
    c = sqlite3.connect(p)
    q = ("select k.registersPerThread, k.end - k.start, s.value from CUPTI_ACTIVITY_KIND_KERNEL k "
         "join StringIds s on s.id = k.mangledName where s.value = ? order by k.start")
    return list(c.execute(q, (K,)))


def why_not(item, ls):
    rd = os.path.join(out, 'run-fsel-%s' % item)
    m = text(rd + '/meta.txt')
    why = []
    if 'client_rc=0' not in m or 'server_rc=0' not in m:
        why.append('rc')
    want = 1 if item.startswith('o1532-') else 0
    nov = text(rd + '/client.log').count('PTX override')
    if nov != want:
        why.append('overrides %d want %d' % (nov, want))
    if item not in ('empty', 'empty-aa'):
        s = re.search(r'type 1532: sum (\d+), nonzero words (\d+), failed lookups (\d+)', text(rd + '/server.log'))
        s = tuple(int(x) for x in s.groups()) if s else None
        if s != (EXEC, WORDS, 0):
            why.append('1532 %s' % (s,))
    if ls is None:
        why.append('no trace')
    else:
        if len(ls) != 68:
            why.append('%d launches' % len(ls))
        bad = [r for r in ls if r[0] != PTXAS[item]]
        if bad:
            why.append('registers %s on %d launches, ptxas %d' % (sorted(set(r[0] for r in bad)), len(bad), PTXAS[item]))
    return why


L = {}
print('K11 nsys pass (%s)' % os.path.basename(out.rstrip('/')))
for it in ITEMS:
    ls = launches(it)
    why = why_not(it, ls)
    print('  %-15s %s' % (it, 'VALID' if not why else 'INVALID (' + '; '.join(why) + ')'))
    if not why:
        L[it] = [r[1] / 1e6 for r in ls]  # ms
if 'empty' not in L or 'o1532-faithful' not in L:
    sys.exit('empty or faithful not valid: no reading')

E = L['empty']
cut = max(E) / 2
cls = ['long' if d >= cut else 'short' for d in E]
nl = cls.count('long')
print('\n  launch classes from empty: long = duration >= %.3f ms (half of empty\'s longest %.3f): %d long, %d short' % (cut, max(E), nl, 68 - nl))
print('  empty durations: long median %.3f ms, short median %.3f ms' % (
    sorted(d for d, c in zip(E, cls) if c == 'long')[nl // 2], sorted(d for d, c in zip(E, cls) if c == 'short')[(68 - nl) // 2]))


def sums(it):
    d = L[it]
    return sum(d), sum(x for x, c in zip(d, cls) if c == 'long'), sum(x for x, c in zip(d, cls) if c == 'short')


S = {it: sums(it) for it in L}
F = S['o1532-faithful']
aa = [abs(a - b) for a, b in zip(S['empty'], S.get('empty-aa', S['empty']))] if 'empty-aa' in S else None
print('\n  %-15s %10s %10s %10s   %8s %8s %8s   %-6s %s' % ('item', 'T ms', 'long ms', 'short ms', 'T/F', 'long/F', 'short/F', 'blocks', 'predicted /F (waves, rounds)'))
for it in L:
    s = S[it]
    print('  %-15s %10.3f %10.3f %10.3f   %8.4f %8.4f %8.4f   %-6d %.3f, %.3f' % (
        it, s[0], s[1], s[2], s[0] / F[0], s[1] / F[1], s[2] / F[2], BLOCKS[it], PRED[BLOCKS[it]][0], PRED[BLOCKS[it]][1]))
if aa:
    print('  resolution (|empty - empty-aa|): T %.3f ms, long %.3f ms, short %.3f ms' % tuple(aa))

print('\n  differences against faithful (ms per run): T / long / short; "beyond" = exceeds the A/A in that column')
for it in L:
    if it == 'o1532-faithful':
        continue
    d = [a - b for a, b in zip(S[it], F)]
    tag = ['beyond' if aa and abs(x) > r else 'within' for x, r in zip(d, aa)] if aa else ['?'] * 3
    lo, hi = sorted(PRED[BLOCKS[it]])
    cons = [lo - 0.02 <= S[it][k] / F[k] <= hi + 0.02 for k in (1, 2)]
    print('  %-15s %+8.3f (%s)  %+8.3f (%s)  %+8.3f (%s)   ratio in [waves, rounds]+-0.02: long %s, short %s' % (
        it, d[0], tag[0], d[1], tag[1], d[2], tag[2], 'yes' if cons[0] else 'no', 'yes' if cons[1] else 'no'))

if 'mo1532' in L:
    M, Fd = L['mo1532'], L['o1532-faithful']
    add = [m - f for m, f in zip(M, Fd)]
    out_cls = {}
    for c in ('long', 'short'):
        a = [x for x, k in zip(add, cls) if k == c]
        f = [x for x, k in zip(Fd, cls) if k == c]
        out_cls[c] = (sum(a) / len(a), sum(a) / sum(f))
        print('\n  mo1532 - faithful, %s launches: %.1f us per launch on average, %.2f%% of faithful\'s %s launch time' % (
            c, 1e3 * out_cls[c][0], 100 * out_cls[c][1], c), end='')
    print()
    fr = out_cls['long'][1], out_cls['short'][1]
    ab = out_cls['long'][0], out_cls['short'][0]
    within = lambda x, y: (max(abs(x), abs(y)) / max(min(abs(x), abs(y)), 1e-12)) <= 1.5 and x * y > 0
    if within(*fr):
        verdict = 'scales with launch length'
    elif within(*ab):
        verdict = 'fixed per launch'
    else:
        verdict = 'neither'
    print('  added time: %s (fractions long/short %.2f%% / %.2f%%; per launch %.1f / %.1f us)' % (
        verdict, 100 * fr[0], 100 * fr[1], 1e3 * ab[0], 1e3 * ab[1]))
    dt = S['mo1532'][0] - F[0]
    print('  T_mo1532 - T_faithful = %.3f ms per run (%.2f%% of faithful\'s kernel time)' % (dt, 100 * dt / F[0]))
    if timed:
        for k, t in enumerate(timed, 1):
            r = max(dt, t) / max(min(dt, t), 1e-12) if dt > 0 and t > 0 else float('inf')
            print('  timed dispatch part, pass %d: %.3f ms per run; nsys / timed %.2f -> %s' % (
                k, t, dt / t, 'within a factor of 1.5: the cost sits in the probed kernel\'s own time' if r <= 1.5 else 'not within a factor of 1.5'))
