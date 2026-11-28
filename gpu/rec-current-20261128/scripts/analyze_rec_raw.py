"""Records, Q9 (RULES-rec-current.md): demand per SM and per warp slot, from
every record of one p32 rec run (raw:p32: 16-B records, word 0 = tid | SM <<
32 | warp slot << 40 | lane << 48 | kernel << 56, word 1 = globaltimer).
usage: python3 -I analyze_rec_raw.py RUN.raw [per_tid.bin]"""
import sys
import numpy as np

raw = np.fromfile(sys.argv[1], dtype='<u8').reshape(-1, 2)
w0, t = raw[:, 0], raw[:, 1].astype(np.int64)
tid = (w0 & 0xffffffff).astype(np.int64)
sm = ((w0 >> 32) & 0xff).astype(np.int64)
slot = ((w0 >> 40) & 0xff).astype(np.int64)
lane = ((w0 >> 48) & 0xff).astype(np.int64)
n = len(t)
t0 = t.min()
span = (t.max() - t0) / 1e6
print('records %d, threads %d, GPU-time span %.1f ms (first to last record)' % (n, len(np.unique(tid)), span))
print('SMs seen %s; warp slots per SM: %s; lanes 0-%d' % (
    np.unique(sm).tolist(), [len(np.unique(slot[sm == s])) for s in np.unique(sm)], lane.max()))
per_tid = np.bincount(tid)
vals, cnts = np.unique(per_tid[per_tid > 0], return_counts=True)
print('records per thread index: %s' % dict(zip(vals.tolist(), cnts.tolist())))
if len(sys.argv) > 2:
    pt = np.fromfile(sys.argv[2], dtype='<u4')
    print('per_tid.bin agrees with the raw records: %s' % bool((pt[:len(per_tid)] == per_tid).all() and pt[len(per_tid):].sum() == 0))


def sliding_max(ts, w):
    """largest number of records inside any window of w ns (ts sorted)"""
    if len(ts) == 0:
        return 0
    j = np.searchsorted(ts, ts + w, side='left')
    return int((j - np.arange(len(ts))).max())


def windows(key, nkeys, label):
    order = np.lexsort((t, key))
    ks, ts = key[order], t[order]
    bounds = np.searchsorted(ks, np.arange(nkeys + 1))
    rows = []
    for w_ms in (0.1, 1, 10):
        w = int(w_ms * 1e6)
        peaks = []
        for k in range(nkeys):
            seg = ts[bounds[k]:bounds[k + 1]]
            if len(seg):
                peaks.append(sliding_max(seg, w))
        peaks = np.array(peaks)
        rows.append((w_ms, peaks.max(), np.median(peaks), len(peaks)))
    tot = np.bincount(key, minlength=nkeys)
    tot = tot[tot > 0]
    print('%s: %d in use; records each: min %d, median %d, max %d' % (label, len(tot), tot.min(), np.median(tot), tot.max()))
    for w_ms, mx, med, k in rows:
        print('  most records in any %.1f ms window: max over %ss %d, median %d -> a ring of %d 16-B records (%d B) keeps a %.1f ms drain lossless' % (
            w_ms, label, mx, med, mx, mx * 24 + 24, w_ms))


windows(sm, int(sm.max()) + 1, 'SM')
windows(sm * 64 + slot, int((sm * 64 + slot).max()) + 1, '(SM, warp slot)')
# whole GPU, for the drain rate
ts = np.sort(t)
for w_ms in (1, 10):
    mx = sliding_max(ts, int(w_ms * 1e6))
    print('whole GPU: most records in any %d ms window %d (%.1f M records/s at that peak)' % (w_ms, mx, mx / (w_ms / 1e3) / 1e6))
# launches: records come in bursts; a gap of more than 50 us in GPU time separates launches
gaps = np.diff(ts)
cuts = np.nonzero(gaps > 50000)[0]
sizes = np.diff(np.concatenate(([0], cuts + 1, [len(ts)])))
durs = [(ts[e - 1] - ts[s]) / 1e3 for s, e in zip(np.concatenate(([0], cuts + 1)), np.concatenate((cuts + 1, [len(ts)])))]
v, c = np.unique(sizes, return_counts=True)
print('bursts (gap > 50 us): %d; records per burst: %s; burst length median %.1f us, max %.1f us' % (
    len(sizes), dict(zip(v.tolist()[:8], c.tolist()[:8])), np.median(durs), max(durs)))
