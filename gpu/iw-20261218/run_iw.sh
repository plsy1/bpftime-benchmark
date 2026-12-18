#!/bin/bash
# run_iw.sh PASS (RULES-iw.md); from run_dr.sh [ITEMS...] (RULES-dr.md): block_sched on bpftime, scan delivery against the overflow channel.
set -u
W=/home/jetson/src/bpftime-gpu-work; D=$W/proto/iw; BUILD=$W/builds/so-wip
L=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
PASS=${1:?pass}; shift
STAMP=$(date +%Y%m%d-%H%M%S); OUT=$D/out/$PASS-$STAMP; mkdir -p $OUT
exec > >(tee -a "$OUT/driver.log") 2>&1
LB=/home/jetson/src/workloads/llama.cpp/build-ptx87/bin/llama-bench
MODEL=/home/jetson/src/workloads/models/tinyllama-1.1b-chat-v1.0.Q4_K_M.gguf
RB=/home/jetson/src/workloads/rodinia-bin; RD=/home/jetson/src/workloads/rodinia-data
ALL="tg:base tg:scan-mmvq tg:iw-mmvq"
ITEMS="${*:-$ALL}"
ORDER=$(python3 -I -c "import random,sys; it=sys.argv[2:]; random.Random(sys.argv[1]).shuffle(it); print(' '.join(it))" "$PASS" $ITEMS)
clk() { [ "$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_cur_freq)" = 1728000 ] && [ "$(cat /sys/class/devfreq/17000000.gpu/cur_freq)" = 1020000000 ]; }
echo "dr pass $PASS $STAMP order: $ORDER"; clk || { echo "clocks not fixed"; exit 3; }
PL=; for l in ptxpass_kprobe_entry ptxpass_kretprobe ptxpass_kprobe_memcapture; do PL=$PL${PL:+:}$BUILD/attach/nv_attach_impl/pass/$l/lib$l.so; done
for item in $ORDER; do
  wl=${item%%:*}; var=${item##*:}
  case $wl in
    tg) VCMD="$LB -m $MODEL -r 5 -p 0 -n 128 -o json"; VDIR=$W/proto/srec ;;
    hot) VCMD="$RB/hotspot_t 1024 2 1000 $RD/temp_1024 $RD/power_1024 /dev/null"; VDIR=$RB ;;
  esac
  N=dr-$PASS-$STAMP-$wl-$var
  clk || { echo "clocks changed: stop"; exit 4; }
  RX=""; SHM=1024
  case $var in
    base) OBJ= ;;
    scan-mmvq) OBJ=$W/proto/nb/bpf/bs-mmvq.bpf.o; E=67108864 ;;
    iw-mmvq) OBJ=$W/proto/nb/bpf/bs-mmvq.bpf.o; E=67108864; RX="BPFTIME_CUDA_PTX_OVERRIDE_DIR=$D/ovr BPFTIME_CUDA_MODULE_CACHE=0" ;;
    ovf-mmvq) OBJ=$W/proto/waitb/bpf/bs-mmvq-wait.bpf.o; E=32768 ;;
    ovfbig-mmvq) OBJ=$W/proto/waitb/bpf/bs-mmvq-wait.bpf.o; E=32768; RX="BPFTIME_GPU_REC_WAIT_ROUND_MB=64" ;;
    scan-ropek) OBJ=$W/proto/nb/bpf/bs-ropek.bpf.o; E=4194304 ;;
    ovf-ropek) OBJ=$W/proto/waitb/bpf/bs-ropek-wait.bpf.o; E=32768 ;;
    scan) OBJ=$D/bpf/bs-hot.bpf.o; E=4194304 ;;
    scanall) OBJ=$D/bpf/bs-hot.bpf.o; E=33554432; SHM=2048 ;;
    ovf) OBJ=$D/bpf/bs-hot-wait.bpf.o; E=32768 ;;
  esac
  t0=$(date +%s)
  if [ -z "$OBJ" ]; then
    mkdir -p $W/runs/$N
    ( cd $VDIR && timeout -k 10 1500 flock -o $L env GGML_CUDA_DISABLE_GRAPHS=1 $VCMD ) > $W/runs/$N/client.log 2>&1; echo "client_rc=$?" >> $W/runs/$N/client.log
  else
    VENV="BPFTIME_PTXPASS_LIBRARIES=$PL BPFTIME_CUDA_MODULE_CACHE_DIR=$D/cache BPFTIME_SHM_MEMORY_MB=$SHM GGML_CUDA_DISABLE_GRAPHS=1 $RX"
    SX="BPFTIME_SHM_MEMORY_MB=$SHM PT_DRAIN_US=10000 PT_REC_SZ=16 BPFTIME_GPU_REC_MIN_ENTRIES=$E BPFTIME_GPU_REC_MAX_MB=1024 $RX"
    GPU_BUILD=$BUILD VIC_ENV="$VENV" SRV_ENV="BPFTIME_MAP_GPU_THREAD_COUNT=524288 $SX" SPDLOG_LEVEL=info \
      timeout -k 10 1500 flock -o $L bash $W/run.sh $N $W/proto/srec "./pt_loader_srec $OBJ $W/runs/$N" "$VCMD" 1400 1300 4 > $OUT/$wl-$var.run.txt 2>&1
  fi
  M=$(grep -o '"samples_ts": \[[^]]*\]' $W/runs/$N/client.log | head -1); [ -z "$M" ] && M=$(grep -oE 'Region-ms: [0-9.]+' $W/runs/$N/client.log | tail -1)
  REC=$(python3 -I -c 'import json,sys
try:
    d=json.load(open(sys.argv[1])); s=d.get("status") or {}; w=d.get("wait") or {}
    print("records", d.get("records"), "status", {k: s.get(k) for k in ("ATTEMPTS","DROPS_FULL","DELIVERIES") if k in s}, "wait", w if not isinstance(w, dict) else {k: w[k] for k in list(w)[:8]})
except Exception as e: print("no rec.json")' $W/runs/$N/rec.json 2>/dev/null)
  echo "== $item rc=$? wall=$(( $(date +%s) - t0 ))s $M $(grep -o 'client_rc=[0-9]*' $W/runs/$N/client.log $W/runs/$N/meta.txt 2>/dev/null | tail -1 | cut -d: -f2) $REC"
  ln -sfn $W/runs/$N $OUT/run-$wl-$var
done
echo "dr pass $PASS done $(date '+%F %T')"
