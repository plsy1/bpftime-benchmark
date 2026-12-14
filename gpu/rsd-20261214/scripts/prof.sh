#!/bin/bash
# prof.sh OUTPREFIX: waits for llama-bench, then samples per-thread CPU (0.5 s) and runs user-space perf on it and the loader
O=$1; PERF=/usr/lib/linux-tools/6.8.0-1020-nvidia-tegra/perf
for i in $(seq 1 600); do LP=$(pgrep -x llama-bench | head -1); [ -n "$LP" ] && break; sleep 0.1; done
[ -z "$LP" ] && { echo "no llama-bench"; exit 1; }
SP=$(pgrep -f "pt_loader_srec" | head -1)
sleep 3
$PERF record -e cpu-clock:u -F 499 -g -p $LP -o $O.llama.perf.data -- sleep 8 > $O.perf-llama.log 2>&1 &
[ -n "$SP" ] && $PERF record -e cpu-clock:u -F 499 -g -p $SP -o $O.loader.perf.data -- sleep 8 > $O.perf-loader.log 2>&1 &
python3 -I - $LP "$SP" > $O.threads.txt <<'PY'
import os, sys, time
pids = [p for p in sys.argv[1:] if p]
hz = os.sysconf("SC_CLK_TCK")
def snap():
    out = {}
    for p in pids:
        try:
            for t in os.listdir("/proc/%s/task" % p):
                s = open("/proc/%s/task/%s/stat" % (p, t)).read()
                comm = s[s.index("(") + 1:s.rindex(")")]
                f = s[s.rindex(")") + 2:].split()
                out[(p, t, comm)] = int(f[11]) + int(f[12])
        except FileNotFoundError:
            pass
    return out
a = snap(); t0 = time.time(); time.sleep(8); b = snap(); dt = time.time() - t0
rows = sorted(((b[k] - a.get(k, 0)) / hz / dt * 100, k) for k in b)
for pct, (p, t, comm) in reversed(rows[-15:]):
    print("%6.1f%% pid %s tid %s %s" % (pct, p, t, comm))
PY
wait
