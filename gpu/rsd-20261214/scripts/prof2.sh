#!/bin/bash
# prof2.sh OUTPREFIX: whole-life per-thread CPU series (0.5 s) of llama-bench and the loader, user perf on llama-bench
O=$1; PERF=/usr/lib/linux-tools/6.8.0-1020-nvidia-tegra/perf
for i in $(seq 1 600); do LP=$(pgrep -x llama-bench | head -1); [ -n "$LP" ] && break; sleep 0.05; done
[ -z "$LP" ] && { echo "no llama-bench"; exit 1; }
SP=$(pgrep -f "pt_loader_srec /" | head -1)
$PERF record -e cpu-clock:u -F 499 -g -p $LP -o $O.llama.perf.data > $O.perf-llama.log 2>&1 &
python3 -I - $LP "$SP" > $O.series.csv <<'PY'
import os, sys, time
pids = [p for p in sys.argv[1:] if p]
t0 = time.time()
print("t,pid,tid,comm,ticks")
while os.path.exists("/proc/%s" % pids[0]):
    now = time.time() - t0
    for p in pids:
        try:
            for t in os.listdir("/proc/%s/task" % p):
                s = open("/proc/%s/task/%s/stat" % (p, t)).read()
                comm = s[s.index("(") + 1:s.rindex(")")].replace(",", "_")
                f = s[s.rindex(")") + 2:].split()
                print("%.2f,%s,%s,%s,%d" % (now, p, t, comm, int(f[11]) + int(f[12])))
        except (FileNotFoundError, ProcessLookupError):
            pass
    sys.stdout.flush()
    time.sleep(0.5)
PY
wait
