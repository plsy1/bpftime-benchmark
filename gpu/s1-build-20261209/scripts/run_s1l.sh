#!/bin/bash
# run_s1l.sh PASS ITEM...  (RULES-s1.md, 2026-12-09; a copy of ../rcost/run_mo.sh for step S1: two
# frozen builds). Cells tg / pp (llama-bench, one process per item, -r REPS). Items CELL:VAR, VAR in
# e2 ea2 m2 (S2 build: empty, empty again, 1532's minimal probe) and e1 m1 (S1 build);
# dump1 / dump2 untimed: the patched PTX of m1 / m2 into dumpv/<obj>-s1|s2/.
# Usage: timeout -k 30 SECS flock -o LOCK bash run_s1l.sh PASS ITEM...
set -u
W=/home/jetson/src/bpftime-gpu-work
D=$W/proto/rcost
G=$W/proto/s1
R=$W/proto/rec
B2=$W/builds/s2-c4982a786
B1=${S1_BUILD:?S1_BUILD: the frozen S1 build}
PASS=${1:?pass}; shift
STAMP=$(date +%Y%m%d-%H%M%S)
OUT=$G/out/s1l-$PASS-$STAMP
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
echo "s1l pass $PASS $STAMP builds $B2 ($(md5sum < $B2/runtime/agent/libbpftime-agent.so | cut -c1-8)) $B1 ($(md5sum < $B1/runtime/agent/libbpftime-agent.so | cut -c1-8)) emc $EMC0 reps $REPS order: $ORDER"
clocks_ok || { echo "clocks not fixed: nothing run"; state; exit 3; }
for item in $ORDER; do
  IFS=: read -r cell var <<< "$item"
  case $cell in
    tg) ARGS="-p 0 -n 128"; K=mmvq; THR=720896 ;;
    pp) ARGS="-p 512 -n 0"; K=ropek; THR=524288 ;;
    *) echo "unknown cell $item"; continue ;;
  esac
  OBJ=; NOAG=; VX=; L4M=; L4P=; PF=
  case $var in
    *1) B=$B1 ;;
    *2) B=$B2 ;;
    *) echo "unknown item $item"; continue ;;
  esac
  case $var in
    e1|e2|ea2) OBJ=empty_$K ;;
    m1|m2) OBJ=mo1532_$K ;;
    dump1|dump2) OBJ=mo1532_$K; DD=$G/dumpv/mo1532_$K-s${var#dump}; mkdir -p $DD; VX="BPFTIME_CUDA_PTX_DUMP_DIR=$DD" ;;
    *) echo "unknown item $item"; continue ;;
  esac
  N=s1l-$PASS-$STAMP-${item//:/-}
  PFX=
  [ -n "${L4M:-}" ] && PFX="env LD_PRELOAD=$B/runtime/agent/libbpftime-agent.so:$D/build/librc_reader.so RC_MODE=$L4M RC_PERIOD_US=$L4P RC_E=${RC_E:-32768} RC_KPTX=$D/build/rc_reader_k.ptx RC_LOG=$W/runs/$N/rc_reader.json"
  wait_apt
  clocks_ok || { echo "clocks changed: stopping"; state; exit 4; }
  [ $(( $(memavail_mb) - 1024 )) -lt 1024 ] && { echo "===== ITEM $item SKIPPED: MemAvailable $(memavail_mb) MiB"; continue; }
  echo "===== ITEM $item ($N) start: build=$B agent=$(md5sum < $B/runtime/agent/libbpftime-agent.so | cut -c1-32) server=$(md5sum < $B/runtime/syscall-server/libbpftime-syscall-server.so | cut -c1-32) obj=$OBJ noagent=$NOAG vx='$VX'"
  state
  t0=$(date +%s)
  GPU_BUILD=$B NO_AGENT=$NOAG SPDLOG_LEVEL=info \
    SRV_ENV="BPFTIME_MAP_GPU_THREAD_COUNT=$THR BPFTIME_SHM_MEMORY_MB=1024 $PF" \
    VIC_ENV="BPFTIME_MAP_GPU_THREAD_COUNT=$THR BPFTIME_SHM_MEMORY_MB=1024 $VX" \
    timeout -k 10 900 bash $R/run_rec1.sh $N $W/proto/tools "./pt_loader $D/bpf/$OBJ.bpf.o $W/runs/$N" "$PFX $LB -m $MODEL -r $REPS -o json $ARGS" 900 800 4 > $OUT/${item//:/-}.run.txt 2>&1
  rc=$?
  echo "===== ITEM $item rc=$rc wall=$(( $(date +%s) - t0 ))s $(grep -h client_rc $W/runs/$N/meta.txt 2>/dev/null) $(grep -h server_rc $W/runs/$N/meta.txt 2>/dev/null) overrides=$(grep -c 'PTX override' $W/runs/$N/client.log 2>/dev/null) dumps=$(grep -ci 'PTX dump' $W/runs/$N/client.log 2>/dev/null)"
  ln -sfn $W/runs/$N $OUT/run-${item//:/-}
  grep -h '"samples_ts"' $W/runs/$N/client.log 2>/dev/null | sed 's/^/  /'
  grep -h 'type 153[0-3]: sum' $W/runs/$N/server.log 2>/dev/null | sed 's/.*map /  maps: map /'
  grep -h 'Device per-thread arrays in' $W/runs/$N/client.log 2>/dev/null | sed 's/.*Device per-thread arrays in/  routed:/' | sort | uniq -c
  grep -h 'more than GPU per-thread array map\|outside' $W/runs/$N/client.log 2>/dev/null | head -2 | cut -c1-200 | sed 's/^/  WARN: /'
  state
  sleep 3
done
echo "s1l pass $PASS done $(date '+%F %T')"
