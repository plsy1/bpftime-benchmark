"""Record-ring design (proto/recdesign/BRIEF.md), reader "shardload": how records
would load each shard under five shard keys, from data that already exists.
No GPU run, nothing written; the tables go to stdout.

Inputs
  raw p32 record run (rec-current round, item raw:p32): 16-B records,
    word 0 = tid | SM << 32 | warp slot << 40 | lane << 48 | kernel << 56,
    word 1 = globaltimer (W/proto/rec/pt_rec.bpf.c:112-115); rms_norm, exit
    probe, every thread, llama-bench -p 32 -n 0 -r 5; delivered thread-major by
    one final drain, so the file is sorted by tid and by time within a tid.
  rec.json of the pp / tg / p32 record runs (per-SM totals, slots used, the
    busiest slot's total: W/proto/rec/pt_loader_rec.c on_record).
  nsys census of llama.cpp without the agent (W/llama/census/*-graph.sqlite).

usage: python3 -I analyze_shardload.py
"""
import json
import sqlite3
import numpy as np

W = '/home/jetson/src/bpftime-gpu-work'
RAW = W + '/runs/rec-pre2-20261128-220421-raw-p32.raw'
DB = W + '/llama/census/%s-graph.sqlite'
KERN = {
    'p32 rms_norm': ('pp32', '_Z12rms_norm_f32ILi512ELi1ELb1ELb1ELb0ELb0EEvPKfPfiiilllfS1_lll5uint3S3_S3_S3_S1_lllS3_S3_S3_S3_f'),
    'pp512 RoPE-K': ('pp512', '_Z9rope_normILb1ELb0Ef6__halfEvPKT1_PT2_iiiiiiiiiiiPKifff14rope_corr_dimsfPKfPKlib'),
    'tg128 mul_mat_vec_q': ('tg128', '_Z13mul_mat_vec_qIL9ggml_type12ELi1ELb1ELb0ELb0EEvPKvS2_PKi31ggml_cuda_mm_fusion_args_devicePfj5uint3jjjS7_jjjS7_jjjj'),
}
RECJSON = [
    ('p32 rms_norm, every thread (this raw run)', 'rec-pre2-20261128-220421-raw-p32'),
    ('p32 rms_norm, every thread', 'rec-l1-20261128-223330-p32-rec'),
    ('p32 rms_norm, every thread', 'rec-l2-20261128-230218-p32-rec'),
    ('p32 rms_norm, lane 0 probe', 'rec-l1-20261128-223330-p32-rec-w'),
    ('p32 rms_norm, lane 0 probe', 'rec-l2-20261128-230218-p32-rec-w'),
    ('pp512 RoPE-K, every thread', 'rec-l1-20261128-223330-pp-rec-ex'),
    ('pp512 RoPE-K, every thread', 'rec-l2-20261128-230218-pp-rec-ex'),
    ('pp512 RoPE-K, lane 0 probe', 'rec-l1-20261128-223330-pp-rec-w'),
    ('pp512 RoPE-K, lane 0 probe', 'rec-l2-20261128-230218-pp-rec-w'),
    ('tg128 mul_mat_vec_q, lane 0 probe (3.4-3.8% dropped)', 'rec-l1-20261128-223330-tg-rec-w'),
    ('tg128 mul_mat_vec_q, lane 0 probe (3.4-3.8% dropped)', 'rec-l2-20261128-230218-tg-rec-w'),
    ('tg128 mul_mat_vec_q, every thread', 'rec-t1-20261128-233229-tg-rec-t'),
    ('tg128 mul_mat_vec_q, every thread', 'rec-t2-20261128-234655-tg-rec-t'),
]
NSM, NSLOT, NLANE = 8, 48, 32
KEYS = ['SM', 'SM,lane', 'SM,warp slot', 'lane slot', 'global']
NDEF = {'SM': 8, 'SM,lane': 256, 'SM,warp slot': 384, 'lane slot': 12288, 'global': 1}
# shards a lane-0 record can reach
NLANE0 = {'SM': 8, 'SM,lane': 8, 'SM,warp slot': 384, 'lane slot': 384, 'global': 1}
# writers of one warp instruction that land in one shard (by construction of the key)
WRITERS = {'SM': 32, 'SM,lane': 1, 'SM,warp slot': 32, 'lane slot': 1, 'global': 32}


def f(x, d=0):
    if isinstance(x, (float, np.floating)) and d:
        return '{:,.{d}f}'.format(float(x), d=d)
    return '{:,}'.format(int(round(float(x))))


def table(head, rows):
    print('| ' + ' | '.join(head) + ' |')
    print('|' + '|'.join(['---'] + ['---:'] * (len(head) - 1)) + '|')
    for r in rows:
        print('| ' + ' | '.join(str(c) for c in r) + ' |')
    print()


def pow2(x):
    p = 1
    while p < x:
        p *= 2
    return p


# ---------------------------------------------------------------- raw records
raw = np.fromfile(RAW, dtype='<u8').reshape(-1, 2)
w0 = raw[:, 0]
t = raw[:, 1].astype(np.int64)
tid = (w0 & 0xffffffff).astype(np.int64)
sm = ((w0 >> 32) & 0xff).astype(np.int64)
slot = ((w0 >> 40) & 0xff).astype(np.int64)
lane = ((w0 >> 48) & 0xff).astype(np.int64)
kern = ((w0 >> 56) & 0xff).astype(np.int64)
n = len(t)
T0 = int(t.min())
t = t - T0
NT = int(tid.max()) + 1
print('## 0. Input and launch identification\n')
print('raw file: %s' % RAW)
print('records %s; thread indices %s (0..%d); kernel ids %s; SMs %s; warp slot %d..%d; lane %d..%d'
      % (f(n), f(len(np.unique(tid))), NT - 1, np.unique(kern).tolist(), np.unique(sm).tolist(),
         slot.min(), slot.max(), lane.min(), lane.max()))
assert (np.diff(tid) >= 0).all(), 'file not tid-major'
same = np.diff(tid) == 0
assert (np.diff(t)[same] > 0).all(), 'time not increasing within a tid'
print('file is sorted by thread index, time strictly increasing within a thread index: True')
print('lane == tid %% 32 in every record: %s' % bool((lane == tid % 32).all()))
ts_sorted = np.sort(t)
gaps = np.diff(ts_sorted)
print('globaltimer step: every value is a multiple of %d ns: %s; smallest non-zero difference %d ns'
      % (32, bool((raw[:, 1] % 32 == 0).all()), gaps[gaps > 0].min()))
print('GPU-time span first to last record: %.1f ms' % (ts_sorted[-1] / 1e6))

# launch = rank of the record within its thread index
first = np.searchsorted(tid, np.arange(NT + 1))
per_tid = np.diff(first)
rank = np.arange(n) - first[tid]
v, c = np.unique(per_tid, return_counts=True)
print('records per thread index: %s' % dict(zip(v.tolist(), c.tolist())))
LOW = 512
assert (per_tid[:LOW] == per_tid[0]).all() and (per_tid[LOW:] == per_tid[LOW]).all()
NL, NBIG = int(per_tid[0]), int(per_tid[LOW])
big = tid >= LOW
lo = np.full(NBIG, 1 << 62, dtype=np.int64)
hi = np.zeros(NBIG, dtype=np.int64)
np.minimum.at(lo, rank[big], t[big])
np.maximum.at(hi, rank[big], t[big])
assert (lo[1:] > hi[:-1]).all(), 'large launches overlap in time (tids >= 512)'
# for the low tids: which of their NL records fall inside a large launch (same rank order)?
tl = t[~big].reshape(LOW, NL)
# a low tid's record belongs to large launch j if it lies between the end of large
# launch j-1 and the start of large launch j+1 and closer to launch j than a gap
j = np.searchsorted(hi, tl)  # first large launch whose last record is >= this time
jj = np.minimum(j, NBIG - 1)
inside = (j < NBIG) & (tl >= lo[jj] - 400000)
# records later than every tid>=512 record of launch j (low tids may exit last): try the previous launch
prev = np.maximum(j - 1, 0)
near_prev = (j > 0) & (tl - hi[prev] < 400000) & ~inside
is_large = inside | near_prev
small_ranks = np.nonzero(~is_large[0])[0]
assert (is_large == is_large[0]).all(), 'low tids disagree on which launches are small'
assert len(small_ranks) == NL - NBIG
large_idx = np.nonzero(is_large[0])[0]
launch = np.where(big, large_idx[np.minimum(rank, NBIG - 1)], rank)
size = np.bincount(launch, minlength=NL)
is_big_launch = size == 16384
assert set(size.tolist()) <= {16384, 512}, size
l_lo = np.full(NL, 1 << 62, dtype=np.int64)
l_hi = np.zeros(NL, dtype=np.int64)
np.minimum.at(l_lo, launch, t)
np.maximum.at(l_hi, launch, t)
assert (l_lo[1:] > l_hi[:-1]).all(), 'launch intervals overlap'
# every (launch, tid) at most once
assert len(np.unique(launch * 65536 + tid)) == n
print('launches: %d (%d of 16,384 threads, %d of 512 threads); the 512-thread launches are launches %s'
      % (NL, is_big_launch.sum(), (~is_big_launch).sum(), small_ranks.tolist()))
print('checks passed: every low thread index (0..511) agrees on which launches are the 512-thread ones; '
      'every launch has 16,384 or 512 records, each thread index at most once; the launches\' time intervals '
      '(first to last record) are disjoint and in order')
RUNS = 6
PER_RUN = NL // RUNS
assert NL == RUNS * PER_RUN
seq = size.reshape(RUNS, PER_RUN)
assert (seq == seq[0]).all()
print('launches per llama-bench run: %d (warm-up + 5 timed runs = %d runs); sizes in order within a run: %s'
      % (PER_RUN, RUNS, ' then '.join('%d x %s' % (cnt, f(val)) for val, cnt in
                                      [(16384, int((seq[0] == 16384).sum())), (512, int((seq[0] == 512).sum()))])))
dur = (l_hi - l_lo) / 1e3
gap_es = (l_lo[1:] - l_hi[:-1]) / 1e3
ss = np.diff(l_lo) / 1e3
inrun = np.ones(NL - 1, dtype=bool)
inrun[np.arange(PER_RUN - 1, NL - 1, PER_RUN)] = False
print('16,384-thread launches, first to last record: min %.1f, median %.1f, max %.1f us'
      % (dur[is_big_launch].min(), np.median(dur[is_big_launch]), dur[is_big_launch].max()))
print('512-thread launches, first to last record: min %.2f, median %.2f, max %.2f us'
      % (dur[~is_big_launch].min(), np.median(dur[~is_big_launch]), dur[~is_big_launch].max()))
print('last record of a launch to first record of the next: min %.1f, median %.1f us; start to start: min %.1f, median %.1f us; '
      'gaps above 100 ms: %s ms' % (gap_es.min(), np.median(gap_es), ss.min(), np.median(ss),
                                    [round(float(x) / 1e3, 1) for x in gap_es[gap_es > 1e5]]))
# why time gaps do not identify launches
print('bursts found by time gaps alone (for comparison): %s'
      % ', '.join('gap > %d us: %d' % (thr, int((gaps > thr * 1000).sum()) + 1) for thr in (20, 50, 100, 200, 300, 500, 1000)))

# census p32 order check
def census(wl, mangled):
    c = sqlite3.connect('file:%s?mode=ro' % (DB % wl), uri=True)
    rows = c.execute('''select k.start, k.end, k.gridX*k.gridY*k.gridZ*k.blockX*k.blockY*k.blockZ,
                               k.gridX*k.gridY*k.gridZ, k.blockX*k.blockY*k.blockZ, k.registersPerThread
                        from CUPTI_ACTIVITY_KIND_KERNEL k join StringIds s on k.mangledName = s.id
                        where s.value = ? order by k.start''', (mangled,)).fetchall()
    c.close()
    return np.array(rows, dtype=np.int64)


cen_p32 = census(*KERN['p32 rms_norm'])
assert len(cen_p32) == PER_RUN and (cen_p32[:, 2] == seq[0]).all()
print('census pp32 (no agent): %d rms_norm launches with the same sizes in the same order: True' % len(cen_p32))
print()

# ------------------------------------------------- structure of a launch
print('## 0b. How a 16,384-thread launch fills the warp slots (measured)\n')
blk = tid // 512
wib = (tid // 32) % 16  # warp index inside the block
off = slot % 16 - wib
ov, oc = np.unique(off, return_counts=True)
print('(warp slot %% 16) - (warp index in block), value: records: %s' % dict(zip(ov.tolist(), oc.tolist())))
pos = sm * 3 + slot // 16  # one of 24 block positions (SM, slot group of 16)
# per (launch, block): position and exit-time interval; records sorted by (launch, tid)
order_lt = np.lexsort((tid, launch))
lt_launch, lt_tid, lt_t, lt_sm, lt_slot, lt_pos = (a[order_lt] for a in (launch, tid, t, sm, slot, pos))
W_t = lt_t.reshape(-1, 32)
W_sm = lt_sm.reshape(-1, 32)
W_slot = lt_slot.reshape(-1, 32)
W_launch = lt_launch.reshape(-1, 32)[:, 0]
W_warp = (lt_tid.reshape(-1, 32)[:, 0]) // 32
assert (lt_launch.reshape(-1, 32) == W_launch[:, None]).all() and (lt_tid.reshape(-1, 32) // 32 == W_warp[:, None]).all()
NW = len(W_t)
print('warps (launch, tid // 32): %s, each with all 32 lanes present' % f(NW))
same_pos = (W_sm == W_sm[:, :1]).all(axis=1) & (W_slot == W_slot[:, :1]).all(axis=1)
print('warps whose 32 lanes all report the same (SM, warp slot): %s of %s' % (f(same_pos.sum()), f(NW)))
spread = W_t.max(axis=1) - W_t.min(axis=1)
sv, sc = np.unique(spread, return_counts=True)
print('globaltimer spread over the 32 lanes of one warp (ns: warps): %s%s'
      % (dict(zip(sv.tolist()[:8], sc.tolist()[:8])), ' ...' if len(sv) > 8 else ''))
print('  warps whose 32 lanes carry one identical timestamp: %s (%.2f%%); largest spread %d ns'
      % (f((spread == 0).sum()), 100.0 * (spread == 0).sum() / NW, spread.max()))
W_tmin = W_t.min(axis=1)
W_smv, W_slotv = W_sm[:, 0], W_slot[:, 0]
# blocks: 16 warps
B_pos = lt_pos.reshape(-1, 512)
assert (B_pos == B_pos[:, :1]).all(), 'a block spans more than one (SM, 16-slot group)'
B_pos = B_pos[:, 0]
B_launch = lt_launch.reshape(-1, 512)[:, 0]
B_blk = lt_tid.reshape(-1, 512)[:, 0] // 512
B_t0 = lt_t.reshape(-1, 512).min(axis=1)
B_t1 = lt_t.reshape(-1, 512).max(axis=1)
B_slots = np.sort(lt_slot.reshape(-1, 512)[:, ::32] % 16, axis=1)
assert (B_slots == np.arange(16)).all(), 'a block does not fill its 16-slot group exactly'
print('every block (512 threads = 16 warps) sits on one SM and fills one 16-slot group (0-15, 16-31 or 32-47) exactly, '
      'one warp per slot: True')
bigB = is_big_launch[B_launch]
# per large launch: how many blocks per position
cnt_pos = np.zeros((NL, 24), dtype=np.int64)
np.add.at(cnt_pos, (B_launch, B_pos), 1)
cp = cnt_pos[is_big_launch]
vv, cc = np.unique(cp, return_counts=True)
print('blocks per (SM, 16-slot group) position within one 16,384-thread launch (count: positions over %d launches): %s'
      % (is_big_launch.sum(), dict(zip(vv.tolist(), cc.tolist()))))
print('  positions used twice per launch: min %d, median %d, max %d of 24 (32 blocks on 24 positions needs 8)'
      % ((cp == 2).sum(axis=1).min(), np.median((cp == 2).sum(axis=1)), (cp == 2).sum(axis=1).max()))
# order of the two occupants: second wave = the later block on a twice-used position
ordB = np.lexsort((B_t0, B_pos, B_launch))
ob_l, ob_p, ob_b, ob_t0, ob_t1 = B_launch[ordB], B_pos[ordB], B_blk[ordB], B_t0[ordB], B_t1[ordB]
sec = np.zeros(len(ordB), dtype=bool)
sec[1:] = (ob_l[1:] == ob_l[:-1]) & (ob_p[1:] == ob_p[:-1])
sec &= is_big_launch[ob_l]
print('second occupants of a position in the same launch: %s blocks; their block indices: min %d, max %d; '
      'first occupants: block index min %d, max %d'
      % (f(sec.sum()), ob_b[sec].min(), ob_b[sec].max(), ob_b[~sec & is_big_launch[ob_l]].min(), ob_b[~sec & is_big_launch[ob_l]].max()))
d2 = (ob_t0[sec] - ob_t1[np.nonzero(sec)[0] - 1]) / 1e3
print('  time from the first occupant\'s last timestamp to the second occupant\'s first timestamp on the same position: '
      'min %.1f, median %.1f, max %.1f us' % (d2.min(), np.median(d2), d2.max()))
grp = np.bincount((slot // 16)[is_big_launch[launch]], minlength=3)
print('records of the 16,384-thread launches by slot group 0-15 / 16-31 / 32-47: %s / %s / %s'
      % tuple(f(x) for x in grp))
secpos = np.bincount(ob_p[sec] % 3, minlength=3)
print('second occupants by slot group 0-15 / 16-31 / 32-47: %s / %s / %s' % tuple(f(x) for x in secpos))
# the first wave's exit times against the second wave's
firstwave = ~sec & is_big_launch[ob_l]
rel0 = (ob_t1[firstwave] - l_lo[ob_l[firstwave]]) / 1e3
rel1 = (ob_t0[sec] - l_lo[ob_l[sec]]) / 1e3
print('exit timestamps relative to the launch\'s first record: first occupants\' last record median %.1f us (max %.1f); '
      'second occupants\' first record median %.1f us (min %.1f)' % (np.median(rel0), rel0.max(), np.median(rel1), rel1.min()))
per_sm_launch = np.bincount(launch * 8 + sm, minlength=NL * 8).reshape(NL, 8)[is_big_launch]
pv, pc = np.unique(per_sm_launch, return_counts=True)
print('records per SM per 16,384-thread launch (records: SM-launches): %s; the busiest SM of a launch: %s'
      % (dict(zip(pv.tolist(), pc.tolist())), dict(zip(*[x.tolist() for x in np.unique(per_sm_launch.max(axis=1), return_counts=True)]))))
relb = (t - l_lo[launch])[is_big_launch[launch]] / 1e3
print('record timestamps relative to the launch\'s first record, all records of the 16,384-thread launches (us): '
      + ', '.join('p%d %.1f' % (q, np.percentile(relb, q)) for q in (10, 25, 50, 70, 75, 80, 90, 99, 100)))
for lim in (1, 10, 100):
    print('  share of a 16,384-thread launch\'s records stamped within %d us of its first record: median over launches %.1f%%'
          % (lim, 100 * np.median(np.bincount(launch[is_big_launch[launch]][relb < lim], minlength=NL)[is_big_launch] / 16384.0)))
print()

# ---------------------------------------------------------------- shard keys
shard = {
    'SM': sm,
    'SM,lane': sm * NLANE + lane,
    'SM,warp slot': sm * NSLOT + slot,
    'lane slot': (sm * NSLOT + slot) * NLANE + lane,
    'global': np.zeros(n, dtype=np.int64),
}
SUB = {'every thread': np.ones(n, dtype=bool), 'lane 0': lane == 0}
BIGK = np.int64(1) << 36


def window_peaks(sh, tt, nsh, w):
    """per shard: most records in any window [x, x + w) ns"""
    o = np.lexsort((tt, sh))
    key = sh[o] * BIGK + tt[o]
    jx = np.searchsorted(key, key + w, side='left')
    cnt = jx - np.arange(len(key))
    peak = np.zeros(nsh, dtype=np.int64)
    np.maximum.at(peak, sh[o], cnt)
    return peak


def window_counts(sh, tt, w):
    """per event: events of the same shard in [t, t + w) ns, itself included"""
    o = np.lexsort((tt, sh))
    key = sh[o] * BIGK + tt[o]
    jx = np.searchsorted(key, key + w, side='left')
    return jx - np.arange(len(key))


MEAS = {}  # (subset, key) -> dict of measured figures
print('## 1. Measured on p32 (rms_norm, exit probe, under today\'s 1527 write)\n')
for sname, smask in SUB.items():
    rows_a, rows_b, rows_c, rows_d = [], [], [], []
    for key in KEYS:
        nsh = NDEF[key]
        sh = shard[key][smask]
        la = launch[smask]
        tt = t[smask]
        tot = np.bincount(sh, minlength=nsh)
        used = tot > 0
        nused = int(used.sum())
        pl = np.bincount(la * nsh + sh, minlength=NL * nsh).reshape(NL, nsh)[:, used]
        plb, pls = pl[is_big_launch], pl[~is_big_launch]
        nz_b = plb[plb > 0]
        nz_s = pls[pls > 0]
        used_b = (plb > 0).sum(axis=1)
        used_s = (pls > 0).sum(axis=1)
        w1 = window_peaks(sh, tt, nsh, 1_000_000)[used]
        w10 = window_peaks(sh, tt, nsh, 10_000_000)[used]
        g1 = int(window_peaks(np.zeros(len(tt), dtype=np.int64), tt, 1, 1_000_000)[0])
        g10 = int(window_peaks(np.zeros(len(tt), dtype=np.int64), tt, 1, 10_000_000)[0])
        per_launch_total = 16384 if sname == 'every thread' else 512
        even_launch = per_launch_total / nused
        m = dict(nused=nused, burst=int(nz_b.max()), w1=int(w1.max()), w10=int(w10.max()),
                 f_launch=nz_b.max() / even_launch, f_w1=w1.max() / (g1 / nused), f_w10=w10.max() / (g10 / nused),
                 f_tot=tot[used].max() / tot[used].mean(), g1=g1, g10=g10)
        MEAS[(sname, key)] = m
        rows_a.append([key, f(nsh), f(nused),
                       '%s / %s / %s' % (f(used_b.min()), f(np.median(used_b)), f(used_b.max())),
                       '%s / %s / %s' % (f(nz_b.min()), f(np.median(nz_b)), f(nz_b.max())),
                       '%s / %s / %s' % (f(plb.min()), f(np.median(plb), 1) if np.median(plb) % 1 else f(np.median(plb)), f(plb.max())),
                       '%.2f' % (nz_b.max() / np.median(nz_b)), '%.2f' % m['f_launch']])
        rows_b.append([key,
                       '%s / %s / %s' % (f(used_s.min()), f(np.median(used_s)), f(used_s.max())),
                       '%s / %s / %s' % (f(nz_s.min()), f(np.median(nz_s)), f(nz_s.max()))])
        rows_c.append([key, '%s / %s / %s' % (f(tot[used].min()), f(np.median(tot[used])), f(tot[used].max())),
                       '%.2f' % (tot[used].max() / np.median(tot[used])), '%.2f' % m['f_tot'],
                       f(w1.max()), f(np.median(w1)), '%.2f' % (w1.max() / np.median(w1)), '%.2f' % m['f_w1'],
                       f(w10.max()), f(np.median(w10)), '%.2f' % (w10.max() / np.median(w10)), '%.2f' % m['f_w10']])
        c0, c1, c10 = m['burst'], max(m['burst'], m['w1']), max(m['burst'], m['w10'])
        rows_d.append([key, f(nused), f(c0), f(c0 * 16 * nused), f(c1), f(c1 * 16 * nused), f(c10), f(c10 * 16 * nused),
                       f(c10 * 16 * nsh)])
    print('### 1.%s %s records (%s records, %s per 16,384-thread launch, %s per 512-thread launch)\n'
          % ('a' if sname == 'every thread' else 'b', sname, f(smask.sum()),
             f(16384 if sname == 'every thread' else 512), f(512 if sname == 'every thread' else 16)))
    print('Per launch, the %d launches of 16,384 threads:\n' % is_big_launch.sum())
    table(['shard key', 'shards defined', 'shards used in the run', 'shards used per launch (min / median / max)',
           'records per used shard per launch (min / median / max; shards with none in that launch left out)',
           'the same with those shards counted as 0', 'busiest / median (used)', 'busiest / even spread over the used shards'], rows_a)
    print('Per launch, the %d launches of 512 threads (one block):\n' % (~is_big_launch).sum())
    table(['shard key', 'shards used per launch (min / median / max)', 'records per used shard (min / median / max)'], rows_b)
    print('Whole run and time windows (windows slide over the records\' own timestamps; whole GPU: most records in any '
          '1 ms %s, in any 10 ms %s):\n' % (f(MEAS[(sname, 'global')]['g1']), f(MEAS[(sname, 'global')]['g10'])))
    table(['shard key', 'records per shard in the run (min / median / max)', 'busiest / median', 'busiest / mean',
           'most in any 1 ms: busiest shard', 'median shard', 'busiest / median', 'busiest / (whole GPU peak / shards used)',
           'most in any 10 ms: busiest shard', 'median shard', 'busiest / median', 'busiest / (whole GPU peak / shards used)'], rows_c)
    print('Ring capacity per shard for zero drops in this run (records; payload bytes = capacity x 16 B x shards used; '
          'a timed drain cannot land inside a launch, so the timed figures are max(one launch\'s burst, window peak)):\n')
    table(['shard key', 'shards used', 'drain between launches: records per shard', 'payload B, all used shards',
           'drain every 1 ms: records per shard', 'payload B', 'drain every 10 ms: records per shard', 'payload B',
           '10 ms, every defined shard sized alike: payload B'], rows_d)

# lane-0 subset against the real lane-0 runs
print('### 1c. Whole-run totals kept by the consumer in the other record runs (rec.json; no per-launch data)\n')
rows = []
RJ = {}
for label, name in RECJSON:
    try:
        jx = json.load(open('%s/runs/%s/rec.json' % (W, name)))
    except OSError as e:
        rows.append([label, name, 'missing: %s' % e] + [''] * 8)
        continue
    ps = np.array(jx['per_sm'][:8], dtype=np.float64)
    rec = jx['records']
    su = jx['slots_used']
    RJ.setdefault(label, []).append(dict(sm=ps.max() / ps.mean(), slot_used=jx['max_per_slot'] / (rec / su), su=su))
    rows.append([label, name, f(rec), f(ps.min()), f(ps.mean()), f(ps.max()), '%.3f' % (ps.max() / ps.mean()),
                 f(su), f(rec / su, 1), f(jx['max_per_slot']), '%.3f' % (jx['max_per_slot'] / (rec / su)),
                 '%.3f' % (jx['max_per_slot'] / (rec / 384))])
table(['kernel and rate', 'run', 'records delivered', 'per SM: min', 'mean', 'max', 'max / mean', 'warp slots used',
       'mean per used slot', 'busiest slot', 'busiest / mean of used slots', 'busiest / mean over 384'], rows)
print('Lower bounds for one launch from these totals (if a shard received X records over N equal launches, it received at least '
      'ceil(X / N) in one of them):\n')
rows = []
for label, name, per_launch in (('pp512 RoPE-K, lane 0 probe', 'rec-l1-20261128-223330-pp-rec-w', 16384),
                                ('pp512 RoPE-K, lane 0 probe', 'rec-l2-20261128-230218-pp-rec-w', 16384),
                                ('pp512 RoPE-K, every thread', 'rec-l1-20261128-223330-pp-rec-ex', 524288),
                                ('pp512 RoPE-K, every thread', 'rec-l2-20261128-230218-pp-rec-ex', 524288)):
    jx = json.load(open('%s/runs/%s/rec.json' % (W, name)))
    nl = jx['records'] / per_launch
    assert nl == int(nl)
    rows.append([label, name, f(nl), f(per_launch / 8), f(-(-max(jx['per_sm']) // int(nl))), f(per_launch / 384, 1),
                 f(-(-jx['max_per_slot'] // int(nl)))])
table(['kernel and rate', 'run', 'launches (records / records per launch)', 'even spread per SM per launch',
       'busiest SM: at least, in some launch', 'even spread per warp slot per launch', 'busiest warp slot: at least, in some launch'], rows)
l0 = SUB['lane 0']
tot_slot0 = np.bincount(shard['SM,warp slot'][l0], minlength=384)
tot_sm0 = np.bincount(sm[l0], minlength=8)
print('lane-0 subset of the every-thread raw run, for comparison with the lane 0 probe rows: per SM min %s, mean %s, max %s '
      '(max / mean %.3f); busiest slot %s, mean %s (ratio %.3f)\n'
      % (f(tot_sm0.min()), f(tot_sm0.mean()), f(tot_sm0.max()), tot_sm0.max() / tot_sm0.mean(),
         f(tot_slot0.max()), f(tot_slot0.mean(), 1), tot_slot0.max() / tot_slot0.mean()))

# p32 at the census pace: measured per-launch placement, census end times
print('### 1d. p32 at llama.cpp\'s own pace [estimate]: the measured per-launch placement of each run, the launches '
      'placed at the census end times (no agent)\n')
cen_end = cen_p32[:, 1].astype(np.int64)
cdur = (cen_p32[:, 1] - cen_p32[:, 0]) / 1e3
cgap = (cen_p32[1:, 0] - cen_p32[:-1, 1]) / 1e3
print('census pp32 rms_norm: launch %.1f-%.1f us (median %.1f); end of one to start of the next: min %.1f, median %.1f us; '
      'starts median %.0f us apart\n' % (cdur.min(), cdur.max(), np.median(cdur), cgap.min(), np.median(cgap),
                                          np.median(np.diff(cen_p32[:, 0])) / 1e3))


def weighted_peaks(end, wts, w):
    """end: launch end times (sorted), wts: (launches, shards); most weight in any window [x, x + w)"""
    jx = np.searchsorted(end, end + w, side='left')
    csum = np.concatenate((np.zeros((1, wts.shape[1])), np.cumsum(wts, axis=0)))
    return (csum[jx] - csum[np.arange(len(end))]).max(axis=0)


rows = []
EST = {}
for sname, smask in SUB.items():
    for key in KEYS:
        nsh = NDEF[key]
        pl = np.bincount(launch[smask] * nsh + shard[key][smask], minlength=NL * nsh).reshape(RUNS, PER_RUN, nsh)
        p1 = max(weighted_peaks(cen_end, pl[r], 1_000_000).max() for r in range(RUNS))
        p10 = max(weighted_peaks(cen_end, pl[r], 10_000_000).max() for r in range(RUNS))
        gl = pl.sum(axis=2)
        gp1 = max(weighted_peaks(cen_end, gl[r][:, None], 1_000_000).max() for r in range(RUNS))
        gp10 = max(weighted_peaks(cen_end, gl[r][:, None], 10_000_000).max() for r in range(RUNS))
        nu = MEAS[(sname, key)]['nused']
        EST[(sname, key)] = dict(f_w1=p1 / (gp1 / nu), f_w10=p10 / (gp10 / nu))
        rows.append([sname, key, f(MEAS[(sname, key)]['burst']), f(p1), f(gp1 / nu, 1), '%.2f' % (p1 / (gp1 / nu)),
                     f(p10), f(gp10 / nu, 1), '%.2f' % (p10 / (gp10 / nu)), f(max(p10, MEAS[(sname, key)]['burst']) * 16 * nu)])
table(['records', 'shard key', 'one launch, busiest shard (measured)', 'any 1 ms: busiest shard', 'even spread', 'ratio',
       'any 10 ms: busiest shard', 'even spread', 'ratio', '10 ms capacity x 16 B x shards used'], rows)

# ---------------------------------------------------------------- contention
print('## 2. Writers per shard at once (measured timestamps, p32)\n')
print('A warp = (launch, thread index // 32): %s warps. Lanes of one warp with one identical timestamp: see section 0b.\n' % f(NW))
wsh = {'SM': W_smv, 'SM,warp slot': W_smv * NSLOT + W_slotv, 'global': np.zeros(NW, dtype=np.int64)}
rows = []
for key in KEYS:
    for sname in ('every thread', 'lane 0'):
        writers = WRITERS[key] if sname == 'every thread' else 1
        cells = [key, sname, writers]
        for w in (1, 1000, 10000, 100000):
            if key in wsh:
                cnt = window_counts(wsh[key], W_tmin, w)
            elif sname == 'every thread':
                cnt = window_counts(shard[key], t, w)
            else:
                cnt = window_counts(shard[key][l0], t[l0], w)
            cells += ['%s / %s / %s' % (f(np.median(cnt)), f(np.percentile(cnt, 99)), f(cnt.max()))]
            if w in (1000, 10000):
                cells += [f(cnt.max() * writers)]
        rows.append(cells)
table(['shard key', 'records', 'lanes of one warp that hit one shard in one instruction',
       'warps with the same timestamp in one shard (median / p99 / max, the warp itself counted)',
       'distinct warps in one shard within 1 us (median / p99 / max)', 'max writers within 1 us (warps x lanes)',
       'within 10 us (median / p99 / max)', 'max writers within 10 us', 'within 100 us (median / p99 / max)'], rows)
# two warps on one (SM, warp slot)
o = np.lexsort((W_tmin, wsh['SM,warp slot']))
ks, kt, kl = wsh['SM,warp slot'][o], W_tmin[o], W_launch[o]
samek = ks[1:] == ks[:-1]
dt = (kt[1:] - kt[:-1])[samek]
samel = (kl[1:] == kl[:-1])[samek]
print('Successive warps reporting the same (SM, warp slot): %s pairs; timestamp difference min %.1f us, 1st percentile %.1f us, '
      'median %.1f us. Pairs inside one launch: %s, difference min %.1f us, median %.1f us. Pairs closer than 1 us: %d, '
      'closer than 10 us: %d, closer than 100 us: %d'
      % (f(samek.sum()), dt.min() / 1e3, np.percentile(dt, 1) / 1e3, np.median(dt) / 1e3, f(samel.sum()),
         dt[samel].min() / 1e3, np.median(dt[samel]) / 1e3, (dt < 1000).sum(), (dt < 10000).sum(), (dt < 100000).sum()))
# warps per SM that report inside one launch's first wave
fw = np.zeros(NW, dtype=bool)
# first wave = the first warp on each (SM, slot) of each large launch
ol = np.lexsort((W_tmin, wsh['SM,warp slot'], W_launch))
firstocc = np.ones(NW, dtype=bool)
firstocc[1:] = ~((W_launch[ol][1:] == W_launch[ol][:-1]) & (wsh['SM,warp slot'][ol][1:] == wsh['SM,warp slot'][ol][:-1]))
fw[ol] = firstocc
fwb = fw & is_big_launch[W_launch]
per = np.bincount(W_launch[fwb] * 8 + W_smv[fwb], minlength=NL * 8).reshape(NL, 8)[is_big_launch]
print('First occupants per SM in a 16,384-thread launch: min %d, max %d warps (48 slots per SM); '
      'timestamps of these first occupants span, per launch: median %.1f us, max %.1f us'
      % (per.min(), per.max(),
         np.median([np.ptp(W_tmin[fwb & (W_launch == L)]) for L in np.nonzero(is_big_launch)[0]]) / 1e3,
         max(np.ptp(W_tmin[fwb & (W_launch == L)]) for L in np.nonzero(is_big_launch)[0]) / 1e3))
print()

# ---------------------------------------------------------------- repeat of slots
print('## 3. Does a thread index keep its shard from launch to launch? (measured, p32)\n')
rows = []
o = np.lexsort((launch, tid))
tt_tid, tt_launch = tid[o], launch[o]
samet = tt_tid[1:] == tt_tid[:-1]
for key in KEYS:
    sh = shard[key][o]
    nsh = NDEF[key]
    pairs = np.unique(tt_tid * 16384 + sh)
    dist = np.bincount(pairs // 16384, minlength=NT)
    changed = (sh[1:] != sh[:-1])[samet]
    rows.append([key, '%s / %s / %s' % (f(dist.min()), f(np.median(dist)), f(dist.max())),
                 f(changed.sum()), f(samet.sum()), '%.1f%%' % (100.0 * changed.sum() / samet.sum())])
table(['shard key', 'distinct shards one thread index used over its launches (min / median / max over thread indices)',
       'consecutive launches of the same thread index that changed shard', 'of pairs', 'share'], rows)
# block position repeat
bp = np.unique(B_blk[bigB] * 32 + B_pos[bigB])
dpos = np.bincount(bp // 32, minlength=32)
print('distinct (SM, 16-slot group) positions one block index used over the %d launches of 16,384 threads: '
      'min %d, median %d, max %d of 24' % (is_big_launch.sum(), dpos.min(), np.median(dpos), dpos.max()))
modal = []
for b in range(32):
    cb = np.bincount(B_pos[bigB & (B_blk == b)], minlength=24)
    modal.append(cb.max() / cb.sum())
print('share of launches in which a block index sat on its most frequent position: min %.1f%%, median %.1f%%, max %.1f%%'
      % (100 * min(modal), 100 * float(np.median(modal)), 100 * max(modal)))
print('  block indices 0-23 (first occupants): distinct positions min %d, median %d, max %d; block indices 24-31 (second '
      'occupants): min %d, median %d, max %d' % (dpos[:24].min(), np.median(dpos[:24]), dpos[:24].max(),
                                                 dpos[24:].min(), np.median(dpos[24:]), dpos[24:].max()))
wk = np.unique((tid // 32) * 64 + slot)
dsl = np.bincount(wk // 64, minlength=512)
print('distinct warp slot numbers (0-47) one warp index (thread index // 32) used over its launches: min %d, median %d, max %d; '
      'warp indices of blocks 0-23 only: min %d, median %d, max %d'
      % (dsl.min(), np.median(dsl), dsl.max(), dsl[:384].min(), np.median(dsl[:384]), dsl[:384].max()))
sm_b = np.unique(B_blk[bigB] * 8 + (B_pos[bigB] // 3))
print('distinct SMs per block index: min %d, max %d' % (np.bincount(sm_b // 8, minlength=32).min(), np.bincount(sm_b // 8, minlength=32).max()))
sp = B_pos[~bigB]
print('the 512-thread launches (block 0 alone, %d launches): positions used (SM, slot group): %s'
      % ((~bigB).sum(), sorted(set((int(p) // 3, int(p) % 3 * 16) for p in sp))))
print()

# ---------------------------------------------------------------- census
print('## 4. RoPE-K pp512 and mul_mat_vec_q tg128 from the census (llama.cpp without the agent)\n')


def wsum_peak(end, wts, w):
    jx = np.searchsorted(end, end + w, side='left')
    csum = np.concatenate(([0.0], np.cumsum(wts)))
    return float((csum[jx] - csum[np.arange(len(end))]).max())


CEN = {}
rows = []
for label, (wl, mangled) in KERN.items():
    a = census(wl, mangled)
    start, end, thr = a[:, 0], a[:, 1], a[:, 2]
    oe = np.argsort(end, kind='stable')
    d = (end - start) / 1e3
    gp = (start[1:] - end[:-1]) / 1e3
    shapes = sorted(set((int(g), int(b), int(r)) for g, b, r in a[:, 3:6]))
    CEN[label] = dict(end=end[oe].astype(np.int64), thr=thr[oe].astype(np.float64), maxthr=int(thr.max()))
    rows.append([label, f(len(a)), '; '.join('%s block(s) x %d threads (%d warps), %d registers' % (f(g), b, b // 32, r) for g, b, r in shapes),
                 f(thr.sum()), '%.1f / %.1f / %.1f' % (d.min(), np.median(d), d.max()),
                 '%.1f / %.1f' % (gp.min(), np.median(gp)), f(np.median(np.diff(start)) / 1e3)])
table(['kernel', 'launches', 'shapes (grid x block, registers per thread without the agent)', 'thread executions',
       'launch length us (min / median / max)', 'end to next start of the same kernel us (min / median)', 'starts apart us (median)'], rows)

print('Launches of the same kernel that follow each other too closely for a drain between them (a chain = consecutive '
      'launches whose end-to-start gaps are all below the limit):\n')
rows = []
for label, (wl, mangled) in KERN.items():
    a = census(wl, mangled)
    start, end, thr = a[:, 0], a[:, 1], a[:, 2]
    gp = start[1:] - end[:-1]
    for lim in (10, 100, 1000):
        brk = np.concatenate(([0], np.nonzero(gp >= lim * 1000)[0] + 1, [len(a)]))
        sums = np.add.reduceat(thr, brk[:-1])
        lens = np.diff(brk)
        durs = (end[brk[1:] - 1] - start[brk[:-1]]) / 1e3
        k = int(np.argmax(sums))
        rows.append([label, '%d us' % lim, f(len(lens)), f(lens.max()), f(np.median(lens)), f(sums.max()), f(sums.max() / 32),
                     '%.1f' % durs[k], '%.2f' % (sums.max() / thr.max())])
table(['kernel', 'gap limit', 'chains', 'launches in the longest chain', 'median chain', 'most records in one chain, every thread',
       'lane 0', 'that chain lasts us', 'over the largest single launch'], rows)

SLOTS_TG = 288  # warp slots seen in use in the mul_mat_vec_q record runs (rec.json, section 1c)
print('Records per shard per launch under an even spread [estimate], over all launches of the kernel '
      '(min / median / max; launch sizes: %s):\n'
      % '; '.join('%s: %s' % (lb, ', '.join('%s launches of %s threads' % (f(c_), f(v_)) for v_, c_ in
                                            zip(*np.unique(CEN[lb]['thr'], return_counts=True))))
                  for lb in ('pp512 RoPE-K', 'tg128 mul_mat_vec_q')))
rows = []
for label in ('pp512 RoPE-K', 'tg128 mul_mat_vec_q'):
    for rate, div in (('every thread', 1), ('lane 0', 32)):
        rec = CEN[label]['thr'] / div
        variants = [(k, NDEF[k] if div == 1 else NLANE0[k]) for k in KEYS]
        if label.startswith('tg'):
            variants.insert(3, ('SM,warp slot, 288 slots in use', SLOTS_TG))
            variants.insert(5, ('lane slot, 288 slots in use', SLOTS_TG * (32 if div == 1 else 1)))
        for shown, nsh in variants:
            rows.append([label, rate, shown, f(nsh), '%s / %s / %s' % (f(rec.min() / nsh, 1), f(np.median(rec) / nsh, 1), f(rec.max() / nsh, 1))])
table(['kernel', 'records', 'shard key', 'shards that receive records', 'records per shard per launch (min / median / max)'], rows)
for label in ('pp512 RoPE-K', 'tg128 mul_mat_vec_q'):
    cz = CEN[label]
    for rate, div, sub in (('every thread', 1, 'every thread'), ('lane 0', 32, 'lane 0')):
        rec = cz['thr'] / div
        burst = cz['maxthr'] / div
        g1 = wsum_peak(cz['end'], rec, 1_000_000)
        g10 = wsum_peak(cz['end'], rec, 10_000_000)
        print('### %s, %s: largest launch %s records; whole GPU, most in any 1 ms %s (%.1f M/s), in any 10 ms %s (%.1f M/s)\n'
              % (label, rate, f(burst), f(g1), g1 / 1e3, f(g10), g10 / 1e4))
        rows = []
        variants = [(k, k, NDEF[k] if div == 1 else NLANE0[k]) for k in KEYS]
        if label.startswith('tg'):
            variants.insert(3, ('SM,warp slot', 'SM,warp slot, 288 slots in use', SLOTS_TG))
            variants.insert(5, ('lane slot', 'lane slot, 288 slots in use', SLOTS_TG * (32 if div == 1 else 1)))
        for key, shown, nsh in variants:
            m = MEAS[(sub, key)]
            e = EST[(sub, key)]
            ev0, ev1, ev10 = burst / nsh, g1 / nsh, g10 / nsh
            s0, s1, s10 = ev0 * m['f_launch'], ev1 * m['f_w1'], ev10 * m['f_w10']
            rows.append([shown, f(nsh), f(ev0, 1), f(ev1, 1), f(ev10, 1),
                         '%.2f / %.2f / %.2f' % (m['f_launch'], m['f_w1'], m['f_w10']),
                         f(np.ceil(s0)), f(np.ceil(max(s0, s1))), f(np.ceil(max(s0, s10))),
                         '%.2f / %.2f' % (e['f_w1'], e['f_w10']),
                         f(np.ceil(max(s0, ev1 * e['f_w1']))), f(np.ceil(max(s0, ev10 * e['f_w10'])))])
        table(['shard key', 'shards that receive records', 'even spread [estimate]: one launch, per shard', 'any 1 ms, per shard',
               'any 10 ms, per shard', 'p32 ratios used (launch / 1 ms / 10 ms; busiest over even, section 1)',
               'scaled [estimate]: capacity, drain between launches', 'drain every 1 ms', 'drain every 10 ms',
               'p32 ratios at the census pace (1 ms / 10 ms; section 1d)', 'scaled with those: drain every 1 ms', 'drain every 10 ms'], rows)

# memory for A1
print('### 4m. Memory for zero drops on RoPE-K lane 0 (one launch\'s burst per shard; payload bytes only, no ring headers)\n')
burst = CEN['pp512 RoPE-K']['maxthr'] / 32
LB_SM = LB_SLOT = 0
for name in ('rec-l1-20261128-223330-pp-rec-w', 'rec-l2-20261128-230218-pp-rec-w'):
    jx = json.load(open('%s/runs/%s/rec.json' % (W, name)))
    nl = jx['records'] // 16384
    LB_SM = max(LB_SM, -(-max(jx['per_sm']) // nl))
    LB_SLOT = max(LB_SLOT, -(-jx['max_per_slot'] // nl))
rows = []
for key in KEYS:
    nl0, nd = NLANE0[key], NDEF[key]
    m = MEAS[('lane 0', key)]
    ev = int(np.ceil(burst / nl0))
    sc = int(np.ceil(burst / nl0 * m['f_launch']))
    for what, cap in (('even spread [estimate]', ev), ('x %.2f (p32 lane-0 subset, per launch) [estimate]' % m['f_launch'], sc),
                      ('the same, rounded up to a power of two [estimate]', pow2(sc))):
        r = [key, what, f(cap), f(nl0)]
        for rs in (16, 32):
            r += [f(cap * nl0 * rs / 1024, 1), f(2 * cap * nl0 * rs / 1024, 1)]
        r += [f(nd)]
        for rs in (16, 32):
            r += [f(cap * nd * rs / 1024, 1), f(2 * cap * nd * rs / 1024, 1)]
        rows.append(r)
    lb = {'SM': LB_SM, 'SM,lane': LB_SM, 'SM,warp slot': LB_SLOT, 'lane slot': LB_SLOT, 'global': int(burst)}[key]
    rows.append([key, 'floor from the lane 0 probe runs\' totals (section 1c): at least', f(lb), f(nl0),
                 f(lb * nl0 * 16 / 1024, 1), f(2 * lb * nl0 * 16 / 1024, 1), f(lb * nl0 * 32 / 1024, 1), f(2 * lb * nl0 * 32 / 1024, 1),
                 f(nd), f(lb * nd * 16 / 1024, 1), f(2 * lb * nd * 16 / 1024, 1), f(lb * nd * 32 / 1024, 1), f(2 * lb * nd * 32 / 1024, 1)])
table(['shard key', 'capacity basis', 'records per shard', 'shards a lane-0 record reaches', '16-B records: KiB', 'doubled (switched buffer): KiB',
       '32-B records: KiB', 'doubled: KiB', 'all shards the key defines', '16-B, every defined shard sized alike: KiB', 'doubled: KiB',
       '32-B: KiB', 'doubled: KiB'], rows)
burst_t = CEN['pp512 RoPE-K']['maxthr']
print('For scale, RoPE-K every thread: one launch is %s records = %s KiB at 16 B, %s KiB at 32 B (payload, any key, even spread; '
      'doubled %s / %s KiB).' % (f(burst_t), f(burst_t * 16 / 1024), f(burst_t * 32 / 1024), f(burst_t * 32 / 1024), f(burst_t * 64 / 1024)))
print('mul_mat_vec_q largest launch: %s records every thread = %s KiB at 16 B; lane 0 %s records = %s KiB at 16 B.'
      % (f(CEN['tg128 mul_mat_vec_q']['maxthr']), f(CEN['tg128 mul_mat_vec_q']['maxthr'] * 16 / 1024),
         f(CEN['tg128 mul_mat_vec_q']['maxthr'] / 32), f(CEN['tg128 mul_mat_vec_q']['maxthr'] / 32 * 16 / 1024)))
