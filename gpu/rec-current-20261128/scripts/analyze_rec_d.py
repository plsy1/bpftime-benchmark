"""Records, part D (RULES-rec-current.md 3.4, Q6, Q8): the consumer alone.
usage: python3 -I analyze_rec_d.py 'out/pre2-*'"""
import glob, json, os, re, sys

rows = []
for d in sorted(glob.glob(sys.argv[1])):
    for f in os.listdir(d):
        if not f.startswith('run-d-'):
            continue
        _, _, lay, thr = f.split('-')
        run = os.path.realpath(os.path.join(d, f))
        r = json.load(open(os.path.join(run, 'rec.json')))
        sv = open(os.path.join(run, 'server.log'), errors='replace').read()
        m = r['map']
        per = (m['value_size'] + 8) * m['max_entries'] + 24
        thr = int(thr)
        bad = ('Clamped' in sv) or ('Unable to allocate' in sv)
        rows.append((lay, thr, per, thr * per, r['load_ms'], r['run']['polls'], r['run']['wall_s'], r['run']['cpu_s'],
                     r['run']['poll_ns_median'], r['run']['poll_ns_p99'], r['polls']['ns_max'], r.get('ready_rssshmem_kb'), bad))
print('layout threads  B/ring  reserved MiB  load ms  polls  wall s  cpu s  cpu/wall  poll p50 us  p99 us  max us  ns/ring (p50)  shmem at ready MiB')
for lay, thr, per, res, lms, polls, wall, cpu, p50, p99, mx, shm, bad in sorted(rows):
    print('%-6s %8d %6d %12.1f %8.1f %6d %7.1f %6.2f %8.3f %11.1f %7.1f %7.1f %13.2f %s%s' % (
        lay, thr, per, res / 1048576, lms, polls, wall, cpu, cpu / wall, p50 / 1e3, p99 / 1e3, mx / 1e3, p50 / thr,
        shm // 1024 if shm else '-', '  INVALID (clamped or not allocated)' if bad else ''))
