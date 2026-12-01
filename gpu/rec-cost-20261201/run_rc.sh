#!/bin/bash
# RULES-rcost.md (2026-12-01): one pass over items CELL:VAR (shuffled by the pass label).
# Cells tg / pp (workload); VAR as the rules' table: base agent empty empty-aa
# none-t ret-t drop-t kept1-t kept8-t none-w ret-w drop-w kept1-w kept8-w, and dump-t / dump-w
# (untimed: dump the patched PTX of call-*). PRE=1: -r 1 (untimed pre-check).
# Usage: timeout -k 30 10800 flock -o LOCK bash run_rc.sh PASS ITEM...
set -u
W=/home/jetson/src/bpftime-gpu-work
D=$W/proto/rcost
R=$W/proto/rec
B=/home/jetson/src/bpftime-proto-70f7/build-cuda
PASS=${1:?pass}; shift
STAMP=$(date +%Y%m%d-%H%M%S)
OUT=$D/out/$PASS-$STAMP
mkdir -p $OUT
exec > >(tee -a "$OUT/driver.log") 2>&1
LB=/home/jetson/src/workloads/llama.cpp/build-ptx87/bin/llama-bench
MODEL=/home/jetson/src/workloads/models/tinyllama-1.1b-chat-v1.0.Q4_K_M.gguf
ORDER=$(python3 -I -c "import random,sys; it=sorted(sys.argv[2:]); random.Random(sys.argv[1]).shuffle(it); print(' '.join(it))" "$PASS" "$@")
EMC0=$(cat /sys/class/devfreq/bwmgr/cur_freq)
REPS=5; [ -n "${PRE:-}" ] && REPS=1
state() {
  echo "  time $(date '+%F %T') cpu5=$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_cur_freq)/$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_min_freq) gpu=$(cat /sys/class/devfreq/17000000.gpu/cur_freq) emc=$(cat /sys/class/devfreq/bwmgr/cur_freq) load=$(cut -d' ' -f1-3 /proc/loadavg)"
  echo "  mem $(free -m | awk '/^Mem:/{print "used="$3" avail="$7}')"
  echo "  busiest:"; ps -eo pid,pcpu,etime,args --sort=-pcpu | grep -v -e 'stream-json' -e 'ps -eo' | sed -n '2,4p' | cut -c1-150 | sed 's/^/    /'
}
clocks_ok() {
  [ "$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_cur_freq)" = 1728000 ] &&
  [ "$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_min_freq)" = 1728000 ] &&
  [ "$(cat /sys/class/devfreq/17000000.gpu/cur_freq)" = 1020000000 ] &&
  [ "$(cat /sys/class/devfreq/bwmgr/cur_freq)" = "$EMC0" ]
}
apt_busy() { systemctl is-active -q apt-daily.service || systemctl is-active -q apt-daily-upgrade.service || pgrep -x 'apt|apt-get|unattended-upgr|dpkg' > /dev/null; }
wait_apt() { local i=0; while apt_busy && [ $i -lt 240 ]; do [ $i -eq 0 ] && echo "  waiting for apt $(date +%T)"; sleep 10; i=$((i+1)); done; return 0; }
memavail_mb() { awk '/^MemAvailable:/{print int($2/1024)}' /proc/meminfo; }
echo "rcost pass $PASS $STAMP build $B emc $EMC0 reps $REPS order: $ORDER"
clocks_ok || { echo "clocks not fixed: nothing run"; state; exit 3; }
for item in $ORDER; do
  IFS=: read -r cell var <<< "$item"
  case $cell in
    tg) ARGS="-p 0 -n 128"; K=mmvq ;;
    pp) ARGS="-p 512 -n 0"; K=ropek ;;
    *) echo "unknown cell $item"; continue ;;
  esac
  OBJ=; NOAG=; VX=; L4M=; L4P=
  case $var in
    base) OBJ=empty_$K; NOAG=1 ;;
    agent) OBJ=empty_test ;;
    empty|empty-aa) OBJ=empty_$K ;;
    none-t|none-w) OBJ=none_${var#none-}_$K ;;
    dump-t|dump-w) OBJ=call_${var#dump-}_$K; mkdir -p $D/dump/$OBJ; VX="BPFTIME_CUDA_PTX_DUMP_DIR=$D/dump/$OBJ" ;;
    ret-*|drop-*|kept1-*|kept8-*|kept1a-*|kept1c-*|kept1n-*) r=${var##*-}; b=${var%-*}; OBJ=call_${r}_$K; VX="BPFTIME_CUDA_PTX_OVERRIDE_DIR=$D/ovr/$OBJ/$b" ;;
    l4-*) IFS=- read -r _ L4M L4P <<< "$var"; OBJ=empty_$K; NOAG=1 ;;
    *) echo "unknown item $item"; continue ;;
  esac
  N=rcost-$PASS-$STAMP-${item//:/-}
  PFX=
  [ -n "${L4M:-}" ] && PFX="env LD_PRELOAD=$B/runtime/agent/libbpftime-agent.so:$D/build/librc_reader.so RC_MODE=$L4M RC_PERIOD_US=$L4P RC_E=${RC_E:-32768} RC_KPTX=$D/build/rc_reader_k.ptx RC_LOG=$W/runs/$N/rc_reader.json"
  wait_apt
  clocks_ok || { echo "clocks changed: stopping"; state; exit 4; }
  [ $(( $(memavail_mb) - 1024 )) -lt 1024 ] && { echo "===== ITEM $item SKIPPED: MemAvailable $(memavail_mb) MiB"; continue; }
  echo "===== ITEM $item ($N) start: obj=$OBJ noagent=$NOAG vx='$VX'"
  state
  t0=$(date +%s)
  GPU_BUILD=$B NO_AGENT=$NOAG SPDLOG_LEVEL=info \
    SRV_ENV="BPFTIME_MAP_GPU_THREAD_COUNT=1 BPFTIME_SHM_MEMORY_MB=1024 PT_DRAIN_US=0 PT_REC_SZ=16" \
    VIC_ENV="BPFTIME_MAP_GPU_THREAD_COUNT=1 BPFTIME_SHM_MEMORY_MB=1024 $VX" \
    timeout -k 10 900 bash $R/run_rec1.sh $N $R "./pt_loader_rec $D/bpf/$OBJ.bpf.o $W/runs/$N" "$PFX $LB -m $MODEL -r $REPS -o json $ARGS" 900 800 4 > $OUT/${item//:/-}.run.txt 2>&1
  rc=$?
  echo "===== ITEM $item rc=$rc wall=$(( $(date +%s) - t0 ))s $(grep -h client_rc $W/runs/$N/meta.txt 2>/dev/null) $(grep -h server_rc $W/runs/$N/meta.txt 2>/dev/null) overrides=$(grep -c 'PTX override' $W/runs/$N/client.log 2>/dev/null) dumps=$(grep -ci 'PTX dump' $W/runs/$N/client.log 2>/dev/null)"
  ln -sfn $W/runs/$N $OUT/run-${item//:/-}
  grep -h '"samples_ts"' $W/runs/$N/client.log 2>/dev/null | sed 's/^/  /'
  [ -f $W/runs/$N/rc_reader.json ] && cut -c1-400 $W/runs/$N/rc_reader.json | sed 's/^/  reader: /'
  state
  sleep 3
done
echo "rcost pass $PASS done $(date '+%F %T')"
