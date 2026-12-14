#!/bin/bash
# run_rsd.sh E [perf] (RULES-rsd.md): one port-mmvq tg128 -r 2 run at stream size E; "perf": perf record -a over 20 s
set -u
W=/home/jetson/src/bpftime-gpu-work; M=$W/proto/nb; D=$W/proto/rsd
E=$1; P=${2:-}
BUILD=${RSD_BUILD:-$W/builds/r2-4cdabd4c6}
PL=; for l in ptxpass_kprobe_entry ptxpass_kretprobe ptxpass_kprobe_memcapture; do PL=$PL${PL:+:}$BUILD/attach/nv_attach_impl/pass/$l/lib$l.so; done
LB=/home/jetson/src/workloads/llama.cpp/build-ptx87/bin/llama-bench
MODEL=/home/jetson/src/workloads/models/tinyllama-1.1b-chat-v1.0.Q4_K_M.gguf
MB=1024; MIN=$E; [ "$E" = cap ] && MIN=67108864
N=rsd-$(date +%H%M%S)-e$E${P:+-perf}
[ "$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_cur_freq)" = 1728000 ] || { echo clocks; exit 3; }
if [ -n "$P" ]; then
  ( sleep 25; /usr/lib/linux-tools/6.8.0-1020-nvidia-tegra/perf record -a -F 199 -g -o $D/$N.perf.data -- sleep 20 > $D/$N.perf.log 2>&1 ) &
fi
cd $W && GPU_BUILD=$BUILD VIC_ENV="BPFTIME_PTXPASS_LIBRARIES=$PL BPFTIME_CUDA_MODULE_CACHE_DIR=$M/cache BPFTIME_SHM_MEMORY_MB=1024 GGML_CUDA_DISABLE_GRAPHS=1" \
  SRV_ENV="BPFTIME_SHM_MEMORY_MB=1024 PT_DRAIN_US=10000 PT_REC_SZ=16 BPFTIME_GPU_REC_MIN_ENTRIES=$MIN BPFTIME_GPU_REC_MAX_MB=$MB" SPDLOG_LEVEL=info \
  timeout -k 10 900 bash $W/run.sh $N $W/proto/srec "./pt_loader_srec $M/bpf/bs-mmvq.bpf.o $W/runs/$N" "$LB -m $MODEL -r 2 -o json -p 0 -n 128" 800 700 4 > $D/$N.run.txt 2>&1
wait
python3 -I - $W/runs/$N <<'PY'
import json, re, sys
d = sys.argv[1]
r = json.load(open(d + "/rec.json")); s = r["status"]
t = open(d + "/client.log", errors="replace").read()
ts = re.search(r'"samples_ts":\s*\[([^\]]*)\]', t)
srv = open(d + "/server.log", errors="replace").read()
e = re.search(r"E=(\d+)", srv); q = re.search(r"queue (\d+) entries", srv)
print("%s E=%s queue=%s attempts=%d enqueued=%d drop_full=%d (%.1f%%) passes=%d held=%d polls=%s ts=%s" % (
    d.split("/")[-1], e.group(1) if e else "?", q.group(1) if q else "?", s["ATTEMPTS"], s["ENQUEUED"], s["DROP_FULL"],
    100.0 * s["DROP_FULL"] / max(1, s["ATTEMPTS"]), s["DELIVERIES"], s["HELD_PASSES"],
    {k: r["polls"][k] for k in ("all", "with_records", "max_records")}, ts.group(1).strip() if ts else None))
PY
