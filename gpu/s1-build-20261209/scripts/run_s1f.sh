#!/bin/bash
# run_s1f.sh PASS ITEM...  (RULES-s1.md, 2026-12-09; a copy of ../optck3/run_k11.sh for step S1:
# two frozen builds, no overrides).
# ITEM = CELL:VAR, VAR in e2 ea2 m2 (S2 build: empty, empty again, 1532's minimal probe) and
#   e1 m1 (S1 build); dump1 / dump2 untimed: the patched PTX of m1 / m2 into dumpv/<obj>-s1|s2/
# One sample = one victim process under a fresh loader (run_rec1.sh); REPS samples
# per item (PRE=1: 1), all (item, sample) units shuffled by the pass label.
# Usage: timeout -k 30 SECS flock -o LOCK bash run_k10.sh PASS ITEM...
set -u
W=/home/jetson/src/bpftime-gpu-work
D=$W/proto/mbench
S=$W/proto/srec
R=$W/proto/rec
B2=$W/builds/s2-c4982a786
B1=${S1_BUILD:?S1_BUILD: the frozen S1 build}
RB=/home/jetson/src/workloads/rodinia-bin
RD=/home/jetson/src/workloads/rodinia-data
G=$W/proto/s1
PASS=${1:?pass}; shift
STAMP=$(date +%Y%m%d-%H%M%S)
OUT=$G/out/s1f-$PASS-$STAMP
mkdir -p $OUT
exec > >(tee -a "$OUT/driver.log") 2>&1
REPS=${REPS:-5}; [ -n "${PRE:-}" ] && REPS=1
UNITS=(); for it in "$@"; do for r in $(seq 1 $REPS); do UNITS+=("$it#$r"); done; done
ORDER=$(python3 -I -c "import random,sys; it=sorted(sys.argv[2:]); random.Random(sys.argv[1]).shuffle(it); print(' '.join(it))" "$PASS" "${UNITS[@]}")
EMC0=$(cat /sys/class/devfreq/bwmgr/cur_freq)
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
echo "s1f pass $PASS $STAMP builds $B2 ($(md5sum < $B2/runtime/agent/libbpftime-agent.so | cut -c1-8)) $B1 ($(md5sum < $B1/runtime/agent/libbpftime-agent.so | cut -c1-8)) emc $EMC0 reps $REPS units ${#UNITS[@]} order: $ORDER"
clocks_ok || { echo "clocks not fixed: nothing run"; state; exit 3; }
for unit in $ORDER; do
  item=${unit%#*}; rep=${unit#*#}
  IFS=: read -r cell var <<< "$item"
  KC=; SHMMB=1024; LOADING=EAGER; VEX=
  # cell: victim command (absolute), its cwd, thread count of the probed kernel's largest launch
  case $cell in
    hot)   VCMD="$RB/hotspot_t 1024 2 1000 $RD/temp_1024 $RD/power_1024 /dev/null"; VDIR=$RB; THR=1893376 ;;
    srad1) VCMD="$RB/srad_t 2048 2048 0 127 0 127 0.5 100"; VDIR=$RB; THR=4194304 ;;
    ludi)  VCMD="$RB/lud -s 2048"; VDIR=$RB; THR=4194304 ;;
    # fsel: FAISS scratch 1 GiB (MB_TEMP_MB): with 256 MiB every flat search fell back to
    # cudaMalloc/cudaFree of its distance tile (the region was mostly that, drifting by hours)
    fsel)  VCMD="$D/faiss/mb_faiss flat 200000 1024 16 16"; VDIR=$D/faiss; THR=65536; SHMMB=256; LOADING=LAZY; VEX="MB_TEMP_MB=1024" ;;
    fivf)  VCMD="$D/faiss/mb_faiss ivf 200000 1024 16 25 1024 32"; VDIR=$D/faiss; THR=2097152; SHMMB=512; LOADING=LAZY ;;
    csg)   VCMD="$D/cutlass/mb_cutlass sgemm 90"; VDIR=$D/cutlass; THR=65536 ; SHMMB=256 ;;
    chg)   VCMD="$D/cutlass/mb_cutlass hgemm 80"; VDIR=$D/cutlass; THR=131072 ; SHMMB=256 ;;
    chc)   VCMD="$D/cutlass/mb_cutlass hconv 900"; VDIR=$D/cutlass; THR=50176 ; SHMMB=256 ;;
    # llama.cpp tg, mul_mat_vec_q (objects copied from ../srec/bpf/*_mmvq.bpf.o); for PTX dumps
    tgk)   VCMD="/home/jetson/src/workloads/llama.cpp/build-ptx87/bin/llama-bench -m /home/jetson/src/workloads/models/tinyllama-1.1b-chat-v1.0.Q4_K_M.gguf -r 1 -p 0 -n 8 -o json"; VDIR=$RB; THR=720896 ;;
    # diagnosis only (not a cell of the tables): srad with its neighbour reads clamped
    sradd) VCMD="$RB/srad_diag 2048 2048 0 127 0 127 0.5 100"; VDIR=$RB; THR=4194304; KC=srad1 ;;
    *) echo "unknown cell $unit"; continue ;;
  esac
  KC=${KC:-$cell}
  OBJ=; NOAG=; PF=; LDR="./pt_loader"; EXD=$W/proto/tools; DRU=0
  case $var in
    *1) BB=$B1 ;;
    *2) BB=$B2 ;;
    *) echo "unknown item $unit"; continue ;;
  esac
  case $var in
    e1|e2|ea2) OBJ=empty_$KC ;;
    m1|m2|dump1|dump2) OBJ=mo1532_$KC ;;
    *) echo "unknown item $unit"; continue ;;
  esac
  N=s1f-$PASS-$STAMP-$cell-$var-$rep
  VX=; WANT=0; DD=
  case $var in
    dump*) DD=$G/dumpv/$OBJ-s${var#dump}; mkdir -p $DD; VX="BPFTIME_CUDA_PTX_DUMP_DIR=$DD" ;;
  esac
  wait_apt
  clocks_ok || { echo "clocks changed: stopping"; state; exit 4; }
  [ $(( $(memavail_mb) - 1024 )) -lt 1024 ] && { echo "===== UNIT $unit SKIPPED: MemAvailable $(memavail_mb) MiB"; continue; }
  echo "===== UNIT $unit ($N) start: build=$BB agent=$(md5sum < $BB/runtime/agent/libbpftime-agent.so | cut -c1-32) server=$(md5sum < $BB/runtime/syscall-server/libbpftime-syscall-server.so | cut -c1-32) obj=$OBJ noagent=$NOAG shm=$SHMMB loading=$LOADING vx='$VX'"
  state
  t0=$(date +%s)
  GPU_BUILD=$BB NO_AGENT=$NOAG SPDLOG_LEVEL=info \
    SRV_ENV="BPFTIME_MAP_GPU_THREAD_COUNT=$THR BPFTIME_SHM_MEMORY_MB=$SHMMB PT_DRAIN_US=$DRU PT_REC_SZ=8 $PF" \
    VIC_ENV="BPFTIME_MAP_GPU_THREAD_COUNT=$THR BPFTIME_SHM_MEMORY_MB=$SHMMB CUDA_MODULE_LOADING=$LOADING $VEX $VX" \
    timeout -k 10 1500 bash $R/run_rec1.sh $N $EXD "$LDR $D/bpf/$OBJ.bpf.o $W/runs/$N" "$VCMD" 1400 1200 4 > $OUT/$cell-$var-$rep.run.txt 2>&1
  rc=$?
  NOV=$(grep -c 'PTX override' $W/runs/$N/client.log 2>/dev/null)
  case $var in dump*) VAL=untimed ;; *) [ "${NOV:-0}" = "$WANT" ] && VAL=VALID || VAL=INVALID ;; esac
  echo "===== UNIT $unit rc=$rc wall=$(( $(date +%s) - t0 ))s $(grep -h client_rc $W/runs/$N/meta.txt 2>/dev/null) $(grep -h server_rc $W/runs/$N/meta.txt 2>/dev/null) overrides=$NOV want=$WANT $VAL dumps=$( [ -n "$DD" ] && ls $DD | wc -l)"
  ln -sfn $W/runs/$N $OUT/run-$cell-$var-$rep
  grep -h 'PTX override' $W/runs/$N/client.log 2>/dev/null | head -2 | cut -c1-200 | sed 's/^/  /'
  grep -hE '^(Region-ms|Time consumed\(ms\)|MB-METRIC)' $W/runs/$N/client.log 2>/dev/null | sed 's/^/  metric: /'
  grep -h 'Device per-thread arrays in' $W/runs/$N/client.log 2>/dev/null | sed 's/.*Device per-thread arrays in/  routed:/' | sort | uniq -c
  grep -h 'more than GPU per-thread array map' $W/runs/$N/client.log 2>/dev/null | head -2 | cut -c1-200 | sed 's/^/  WARN: /'
  [ -f $W/runs/$N/rec.json ] && python3 -I -c "import json,sys; d=json.load(open(sys.argv[1])); s=d.get('status') or {}; print('  stream: records', d['records'], ' '.join('%s=%s' % (k, s.get(k)) for k in ('ATTEMPTS','RESERVED','ENQUEUED','CONSUMED','DROP_FULL','HELD_PASSES','DELIVERIES','SYNCS_COVERED','FAULTS','UNACCOUNTED_MAX','EXIT_DELIVERY','READER_STATE')))" $W/runs/$N/rec.json
  grep -h 'GPU map delivery: \(exit\|map\)\|GPU record stream: [0-9]' $W/runs/$N/client.log 2>/dev/null | sed 's/.*\]\[info\]\[[0-9]*\] /  /' | cut -c1-260
  grep -h 'type 153[0-3]: sum' $W/runs/$N/server.log 2>/dev/null | sed 's/.*map /  maps: map /'
  grep -h 'outside' $W/runs/$N/client.log 2>/dev/null | head -2 | sed 's/^/  WARN: /'
  grep -h '\]\[error\]' $W/runs/$N/client.log 2>/dev/null | head -3 | cut -c1-200 | sed 's/^/  ERROR: /'
  state
  sleep 3
done
echo "s1f pass $PASS done $(date '+%F %T')"
