"""Records, Q9 for pp and tg (RULES-rec-current.md, addendum 1 item 5): demand
per SM and per warp slot from the per-launch start and end times of the nsys
census (W/llama/census/<workload>-graph.sqlite, llama.cpp without the agent),
records spread evenly over the 8 SMs and 384 warp slots [assumption], each
launch's records placed at its end (exit probes). p32 is computed the same way
as a check against the measured raw run.
usage: python3 -I analyze_rec_demand.py"""
import sqlite3
import numpy as np

DB = '/home/jetson/src/bpftime-gpu-work/llama/census/%s-graph.sqlite'
K = {
    'p32 rms_norm': ('pp32', '_Z12rms_norm_f32ILi512ELi1ELb1ELb1ELb0ELb0EEvPKfPfiiilllfS1_lll5uint3S3_S3_S3_S1_lllS3_S3_S3_S3_f'),
    'pp RoPE-K': ('pp512', '_Z9rope_normILb1ELb0Ef6__halfEvPKT1_PT2_iiiiiiiiiiiPKifff14rope_corr_dimsfPKfPKlib'),
    'tg mul_mat_vec_q': ('tg128', '_Z13mul_mat_vec_qIL9ggml_type12ELi1ELb1ELb0ELb0EEvPKvS2_PKi31ggml_cuda_mm_fusion_args_devicePfj5uint3jjjS7_jjjS7_jjjj'),
}
SMS, SLOTS = 8, 384


def sliding_max(ts, w, weights):
    """largest sum of weights of events inside any window of w ns (ts sorted)"""
    j = np.searchsorted(ts, ts + w, side='left')
    c = np.concatenate(([0], np.cumsum(weights)))
    return float((c[j] - c[np.arange(len(ts))]).max())


for label, (wl, mangled) in K.items():
    c = sqlite3.connect('file:%s?mode=ro' % (DB % wl), uri=True)
    rows = c.execute('''select k.start, k.end, k.gridX*k.gridY*k.gridZ*k.blockX*k.blockY*k.blockZ
                        from CUPTI_ACTIVITY_KIND_KERNEL k join StringIds s on k.mangledName = s.id
                        where s.value = ? order by k.end''', (mangled,)).fetchall()
    a = np.array(rows, dtype=np.int64)
    start, end, thr = a[:, 0], a[:, 1], a[:, 2]
    dur = (end - start) / 1e3
    gaps = np.diff(start) / 1e3
    print('== %s (%s, no agent): %d launches, %d-%d threads, %d thread executions; launch %.1f-%.1f us (median %.1f); starts %.0f us apart (median)'
          % (label, wl, len(a), thr.min(), thr.max(), thr.sum(), dur.min(), dur.max(), np.median(dur), np.median(gaps)))
    for rate, div in (('per thread', 1), ('per warp leader', 32)):
        rec = thr / div
        per_launch_sm, per_launch_slot = rec.max() / SMS, rec.max() / SLOTS
        out = ['%s: largest launch %d records -> per SM %.0f, per warp slot %.1f' % (rate, rec.max(), per_launch_sm, per_launch_slot)]
        for w_ms in (1, 10):
            mx = sliding_max(end.astype(np.float64), w_ms * 1e6, rec)
            out.append('any %d ms: %d records (%.1f M/s), per SM %.0f, per slot %.0f' % (w_ms, mx, mx / (w_ms / 1e3) / 1e6, mx / SMS, mx / SLOTS))
        print('  ' + '; '.join(out))
