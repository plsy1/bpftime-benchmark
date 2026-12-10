#!/bin/bash
# run_s10.sh PASS ITEM...  (RULES-s10.md, 2026-12-10; from ../s8/run_s8t.sh): step S10, frozen
# builds S7 and S10, the 1534 probe (mbench's mo1534_<cell>) with a consumer (PT_DRAIN_US=10000,
# as G1's cells). ITEM = CELL:VAR, CELL csg hot ludi tg; VAR m7 ma7 (S7, twice) m10 (S10);
# e7 ea7 e10: the empty probe (no 1534 map, plain loader, no consumer);
# x7 x10: untimed, the patched PTX into dumpv/<obj>-s7|s10/ (no override).
# csg compiles ../s8/ovr/mo1534_csg (S7's PTX, .version 9.2; one override per run, or invalid).
# REPS processes per item (default 10; hot 5; tg one process, -r 5; PRE=1 or x: 1, tg -r 1).
# Usage: timeout -k 30 SECS flock -o LOCK bash run_s10.sh PASS ITEM...
set -u
W=/home/jetson/src/bpftime-gpu-work
G=$W/proto/s10
OVR=$W/proto/s8/ovr
OK=$W/proto/optck
MB=$W/proto/mbench
SR=$W/proto/srec
R=$W/proto/rec
B7=$W/builds/s7-15199111a
B10=$W/builds/${S10_BUILD:?S10_BUILD}
RB=/home/jetson/src/workloads/rodinia-bin
LB=/home/jetson/src/workloads/llama.cpp/build-ptx87/bin/llama-bench
MODEL=/home/jetson/src/workloads/models/tinyllama-1.1b-chat-v1.0.Q4_K_M.gguf
PASS=${1:?pass}; shift
STAMP=$(date +%Y%m%d-%H%M%S)
OUT=$G/out/s10-$PASS-$STAMP
mkdir -p $OUT
exec > >(tee -a "$OUT/driver.log") 2>&1
REPS=${REPS:-10}; TGR=5; [ -n "${PRE:-}" ] && { REPS=1; TGR=1; }
UNITS=(); for it in "$@"; do n=$REPS; case $it in tg:*|*:x*) n=1 ;; hot:*) [ -z "${PRE:-}" ] && n=5 ;; esac
  for r in $(seq 1 $n); do UNITS+=("$it#$r"); done; done
ORDER=$(python3 -I -c "import random,sys; it=sorted(sys.argv[2:]); random.Random(sys.argv[1]).shuffle(it); print(' '.join(it))" "$PASS" "${UNITS[@]}")
EMC0=$(cat /sys/class/devfreq/bwmgr/cur_freq)
state() {
  echo "  time $(date '+%F %T') cpu5=$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_cur_freq)/$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_min_freq) gpu=$(cat /sys/class/devfreq/17000000.gpu/cur_freq) emc=$(cat /sys/class/devfreq/bwmgr/cur_freq) load=$(cut -d' ' -f1-3 /proc/loadavg)"
  echo "  mem $(free -m | awk '/^Mem:/{print "used="$3" avail="$7}')  shm: $(ls /dev/shm | grep -E '^bpftime' | tr '\n' ' ')"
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
md5() { md5sum < "$1" | cut -c1-32; }
echo "s10 pass $PASS $STAMP builds $B7 ($(md5 $B7/runtime/agent/libbpftime-agent.so | cut -c1-8)) $B10 ($(md5 $B10/runtime/agent/libbpftime-agent.so | cut -c1-8)) emc $EMC0 reps $REPS tg-r $TGR units ${#UNITS[@]} order: $ORDER"
clocks_ok || { echo "clocks not fixed: nothing run"; state; exit 3; }
for unit in $ORDER; do
  item=${unit%#*}; rep=${unit#*#}
  IFS=: read -r cell var <<< "$item"
  LOADING=; SHMMB=1024; VEX=; TR=$TGR; DRU=10000; RSZ=8; PF=
  case $var in x*) TR=1 ;; esac
  # tg: the driver's default (lazy) loading, as K1/K4 (EAGER loads every llama module: OOM)
  case $cell in
    ludi) K=ludi; VCMD="$RB/lud -s 2048"; THR=4194304; LOADING=CUDA_MODULE_LOADING=EAGER; T1=1400; T2=1200 ;;
    tg)   K=tgk; VCMD="$LB -m $MODEL -r $TR -o json -p 0 -n 128"; THR=720896; T1=900; T2=800 ;;
    hot)  K=hot; VCMD="$RB/hotspot_t 1024 2 1000 /home/jetson/src/workloads/rodinia-data/temp_1024 /home/jetson/src/workloads/rodinia-data/power_1024 /dev/null"; THR=1893376; LOADING=CUDA_MODULE_LOADING=EAGER; T1=1400; T2=1200 ;;
    csg)  K=csg; VCMD="$MB/cutlass/mb_cutlass sgemm 90"; THR=65536; SHMMB=256; LOADING=CUDA_MODULE_LOADING=EAGER; T1=1400; T2=1200 ;;
    *) echo "unknown cell $unit"; continue ;;
  esac
  v=${var#x}
  case $v in
    m7|ma7|e7|ea7) BB=$B7; BL=s7 ;;
    m10|e10) BB=$B10; BL=s10 ;;
    7) BB=$B7; BL=s7 ;;
    10) BB=$B10; BL=s10 ;;
    *) echo "unknown item $unit"; continue ;;
  esac
  LDR="./pt_loader_srec"; EXD=$SR
  OBJ=mo1534_$K; OF=$MB/bpf/$OBJ.bpf.o
  # A4: the empty probe (no 1534 map), the plain loader, no consumer
  case $v in e7|ea7|e10) LDR="./pt_loader"; EXD=$W/proto/tools; DRU=0; OBJ=empty_$K; OF=$MB/bpf/$OBJ.bpf.o ;; esac
  DOBJ=$OBJ
  [ -f $OF ] || { echo "===== UNIT $unit: no object $OF"; continue; }
  N=s10-$PASS-$STAMP-$cell-$var-$rep
  VX=; DD=
  case $var in x*) DD=$G/dumpv/$DOBJ-$BL; mkdir -p $DD; VX="BPFTIME_CUDA_PTX_DUMP_DIR=$DD" ;;
    *) [ $cell = csg ] && VX="BPFTIME_CUDA_PTX_OVERRIDE_DIR=$OVR/$OBJ" ;; esac
  wait_apt
  clocks_ok || { echo "clocks changed: stopping"; state; exit 4; }
  [ $(( $(memavail_mb) - 1024 )) -lt 1024 ] && { echo "===== UNIT $unit SKIPPED: MemAvailable $(memavail_mb) MiB"; continue; }
  echo "===== UNIT $unit ($N) start: build=$BB agent=$(md5 $BB/runtime/agent/libbpftime-agent.so) server=$(md5 $BB/runtime/syscall-server/libbpftime-syscall-server.so) obj=$OF prefill='$PF' loading=$LOADING vx='$VX'"
  state
  t0=$(date +%s)
  GPU_BUILD=$BB SPDLOG_LEVEL=info \
    SRV_ENV="BPFTIME_MAP_GPU_THREAD_COUNT=$THR BPFTIME_SHM_MEMORY_MB=$SHMMB PT_DRAIN_US=$DRU PT_REC_SZ=$RSZ $PF" \
    VIC_ENV="BPFTIME_MAP_GPU_THREAD_COUNT=$THR BPFTIME_SHM_MEMORY_MB=$SHMMB $LOADING $VEX $VX" \
    timeout -k 10 $((T1 + 100)) bash $R/run_rec1.sh $N $EXD "$LDR $OF $W/runs/$N" "$VCMD" $T1 $T2 4 > $OUT/$cell-$var-$rep.run.txt 2>&1
  rc=$?
  NOV=$(grep -c 'PTX override' $W/runs/$N/client.log 2>/dev/null)
  WANT=0; [ $cell = csg ] && WANT=1
  case $var in x*) VAL=untimed ;; *) [ "${NOV:-0}" = $WANT ] && [ $rc = 0 ] && VAL=VALID || VAL=INVALID ;; esac
  echo "===== UNIT $unit rc=$rc wall=$(( $(date +%s) - t0 ))s $(grep -h client_rc $W/runs/$N/meta.txt 2>/dev/null) $(grep -h server_rc $W/runs/$N/meta.txt 2>/dev/null) overrides=$NOV $VAL dumps=$( [ -n "$DD" ] && ls $DD | wc -l)"
  ln -sfn $W/runs/$N $OUT/run-$cell-$var-$rep
  grep -h 'PTX override' $W/runs/$N/client.log 2>/dev/null | head -2 | cut -c1-200 | sed 's/^/  /'
  grep -hE '^(Region-ms|Time consumed\(ms\)|MB-METRIC)' $W/runs/$N/client.log 2>/dev/null | sed 's/^/  metric: /'
  grep -h '"samples_ts"' $W/runs/$N/client.log 2>/dev/null | sed 's/^/  /'
  [ -f $W/runs/$N/rec.json ] && python3 -I -c "import json,sys; d=json.load(open(sys.argv[1])); s=d.get('status') or {}; print('  stream: records', d['records'], ' '.join('%s=%s' % (k, s.get(k)) for k in ('ATTEMPTS','RESERVED','ENQUEUED','CONSUMED','DROP_FULL','DROP_CLOSED','DROP_NO_ROOM','DELIVERIES','SYNCS_COVERED','HELD_PASSES','FAULTS','UNACCOUNTED_MAX','EXIT_DELIVERY')))" $W/runs/$N/rec.json
  grep -h 'GPU record stream: [0-9]' $W/runs/$N/client.log 2>/dev/null | sed 's/.*GPU record stream: /  exit: /' | cut -c1-200
  grep -h '\]\[error\]' $W/runs/$N/client.log 2>/dev/null | head -3 | cut -c1-200 | sed 's/^/  ERROR: /'
  state
  sleep 3
done
echo "s10 pass $PASS done $(date '+%F %T')"
