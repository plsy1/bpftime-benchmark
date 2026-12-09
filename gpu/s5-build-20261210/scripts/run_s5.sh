#!/bin/bash
# run_s5.sh PASS ITEM...  (RULES-s5.md, 2026-12-10; from ../s6/run_s6.sh):
# step S5, two frozen builds, no overrides. ITEM = CELL:VAR.
#   CELL ludi (Rodinia lud -s 2048, lud_internal; EAGER), tg (llama-bench tg128, mul_mat_vec_q),
#        fsel (dumps only)
#   VAR  e6 ea6 e5: the empty probe on S6 (twice) and S5;  m6 m5: mo1533 with PT_PREFILL=m:1
#        (key 0 live before the copy); u6 u5: mo1533 without prefill (every lookup misses)
#        xe6 xe5 xm6 xm5 xu6 xu5: untimed, the same probe's patched PTX into dumpv/<obj>-s6|s5/
# ludi: REPS processes per item (default 10; PRE=1: 1); tg: one process per item,
# llama-bench -r 5 (PRE=1 or a dump: -r 1); fsel: one process per dump.
# Usage: timeout -k 30 SECS flock -o LOCK bash run_s5.sh PASS ITEM...
set -u
W=/home/jetson/src/bpftime-gpu-work
G=$W/proto/s5
OK=$W/proto/optck
MB=$W/proto/mbench
SR=$W/proto/srec
R=$W/proto/rec
B6=$W/builds/s6-9fea623f1
B5=${S5_BUILD:?S5_BUILD: the frozen S5 build}
RB=/home/jetson/src/workloads/rodinia-bin
LB=/home/jetson/src/workloads/llama.cpp/build-ptx87/bin/llama-bench
MODEL=/home/jetson/src/workloads/models/tinyllama-1.1b-chat-v1.0.Q4_K_M.gguf
PASS=${1:?pass}; shift
STAMP=$(date +%Y%m%d-%H%M%S)
OUT=$G/out/s5-$PASS-$STAMP
mkdir -p $OUT
exec > >(tee -a "$OUT/driver.log") 2>&1
REPS=${REPS:-10}; TGR=5; [ -n "${PRE:-}" ] && { REPS=1; TGR=1; }
UNITS=(); for it in "$@"; do n=$REPS; case $it in tg:*|fsel:*|*:x*) n=1 ;; esac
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
echo "s5 pass $PASS $STAMP builds $B6 ($(md5 $B6/runtime/agent/libbpftime-agent.so | cut -c1-8)) $B5 ($(md5 $B5/runtime/agent/libbpftime-agent.so | cut -c1-8)) emc $EMC0 reps $REPS tg-r $TGR units ${#UNITS[@]} order: $ORDER"
clocks_ok || { echo "clocks not fixed: nothing run"; state; exit 3; }
for unit in $ORDER; do
  item=${unit%#*}; rep=${unit#*#}
  IFS=: read -r cell var <<< "$item"
  LOADING=; SHMMB=1024; VEX=; TR=$TGR; DRU=0; RSZ=8; PF=
  case $var in x*) TR=1 ;; esac
  # tg: the driver's default (lazy) loading, as K1/K4 (EAGER loads every llama module: OOM)
  case $cell in
    ludi) K=ludi; VCMD="$RB/lud -s 2048"; THR=4194304; LOADING=CUDA_MODULE_LOADING=EAGER; T1=1400; T2=1200 ;;
    tg)   K=tgk; VCMD="$LB -m $MODEL -r $TR -o json -p 0 -n 128"; THR=720896; T1=900; T2=800 ;;
    fsel) K=fsel; VCMD="$MB/faiss/mb_faiss flat 200000 1024 16 16"; THR=65536; SHMMB=256; LOADING=CUDA_MODULE_LOADING=LAZY; VEX="MB_TEMP_MB=1024"; T1=1400; T2=1200 ;;
    *) echo "unknown cell $unit"; continue ;;
  esac
  v=${var#x}
  case $v in
    *6) BB=$B6; BL=s6 ;;
    *5) BB=$B5; BL=s5 ;;
    *) echo "unknown item $unit"; continue ;;
  esac
  case $v in e6|ea6|e5) P=empty ;; m6|m5) P=m; PF=PT_PREFILL=m:1 ;; u6|u5) P=u ;; *) echo "unknown item $unit"; continue ;; esac
  LDR="./pt_loader"; EXD=$W/proto/tools
  case $K:$P in
    ludi:empty|tgk:empty) OBJ=empty_$K; OF=$OK/bpf/$OBJ.bpf.o ;;
    ludi:m|tgk:m|ludi:u|tgk:u) OBJ=mo1533_$K; OF=$OK/bpf/$OBJ.bpf.o ;;
    fsel:empty) OBJ=empty_fsel; OF=$MB/bpf/$OBJ.bpf.o ;;
    fsel:m|fsel:u) OBJ=mo1533_fsel; OF=$MB/bpf/$OBJ.bpf.o ;;
  esac
  DOBJ=$OBJ; [ $P = u ] && DOBJ=${OBJ}-np
  [ -f $OF ] || { echo "===== UNIT $unit: no object $OF"; continue; }
  N=s5-$PASS-$STAMP-$cell-$var-$rep
  VX=; DD=
  case $var in x*) DD=$G/dumpv/$DOBJ-$BL; mkdir -p $DD; VX="BPFTIME_CUDA_PTX_DUMP_DIR=$DD" ;; esac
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
  case $var in x*) VAL=untimed ;; *) [ "${NOV:-0}" = 0 ] && VAL=VALID || VAL=INVALID ;; esac
  echo "===== UNIT $unit rc=$rc wall=$(( $(date +%s) - t0 ))s $(grep -h client_rc $W/runs/$N/meta.txt 2>/dev/null) $(grep -h server_rc $W/runs/$N/meta.txt 2>/dev/null) overrides=$NOV $VAL dumps=$( [ -n "$DD" ] && ls $DD | wc -l)"
  ln -sfn $W/runs/$N $OUT/run-$cell-$var-$rep
  grep -h 'PTX override' $W/runs/$N/client.log 2>/dev/null | head -2 | cut -c1-200 | sed 's/^/  /'
  grep -hE '^(Region-ms|Time consumed\(ms\)|MB-METRIC)' $W/runs/$N/client.log 2>/dev/null | sed 's/^/  metric: /'
  grep -h '"samples_ts"' $W/runs/$N/client.log 2>/dev/null | sed 's/^/  /'
  grep -h 'Device hash maps in' $W/runs/$N/client.log 2>/dev/null | sed 's/.*Device hash maps in [^:]*: /  hashroute: /' | sort | uniq -c | cut -c1-260
  grep -h 'type 153[0-3]: sum' $W/runs/$N/server.log 2>/dev/null | sed 's/.*map /  maps: map /' 
  grep -h '\]\[error\]' $W/runs/$N/client.log 2>/dev/null | head -3 | cut -c1-200 | sed 's/^/  ERROR: /'
  state
  sleep 3
done
echo "s5 pass $PASS done $(date '+%F %T')"
