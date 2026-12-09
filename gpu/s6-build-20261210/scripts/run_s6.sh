#!/bin/bash
# run_s6.sh PASS ITEM...  (RULES-s6.md, 2026-12-10; from ../s3/run_s3.sh and ../optck/run_ok.sh):
# step S6, two frozen builds, no overrides. ITEM = CELL:VAR.
#   CELL ludi (Rodinia lud -s 2048, lud_internal; EAGER), tg (llama-bench tg128, mul_mat_vec_q),
#        ppk (llama-bench pp512, RoPE-K, lane-0 1534 probe with a consumer), fsel (dumps only)
#   VAR  e3 ea3 e6: the empty probe on S3 (twice) and S6;  m3 m6: the cell's 1534 probe
#        xe3 xe6 xm3 xm6: untimed, the same probe's patched PTX into dumpv/<obj>-s3|s6/
# ludi: REPS processes per item (default 10; PRE=1: 1); tg, ppk: one process per item,
# llama-bench -r 5 (PRE=1 or a dump: -r 1); fsel: one process per dump.
# Usage: timeout -k 30 SECS flock -o LOCK bash run_s6.sh PASS ITEM...
set -u
W=/home/jetson/src/bpftime-gpu-work
G=$W/proto/s6
OK=$W/proto/optck
MB=$W/proto/mbench
SR=$W/proto/srec
R=$W/proto/rec
B3=$W/builds/s3-6fb19426b
B6=${S6_BUILD:?S6_BUILD: the frozen S6 build}
RB=/home/jetson/src/workloads/rodinia-bin
LB=/home/jetson/src/workloads/llama.cpp/build-ptx87/bin/llama-bench
MODEL=/home/jetson/src/workloads/models/tinyllama-1.1b-chat-v1.0.Q4_K_M.gguf
PASS=${1:?pass}; shift
STAMP=$(date +%Y%m%d-%H%M%S)
OUT=$G/out/s6-$PASS-$STAMP
mkdir -p $OUT
exec > >(tee -a "$OUT/driver.log") 2>&1
REPS=${REPS:-10}; TGR=5; [ -n "${PRE:-}" ] && { REPS=1; TGR=1; }
UNITS=(); for it in "$@"; do n=$REPS; case $it in tg:*|ppk:*|fsel:*|*:x*) n=1 ;; esac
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
echo "s6 pass $PASS $STAMP builds $B3 ($(md5 $B3/runtime/agent/libbpftime-agent.so | cut -c1-8)) $B6 ($(md5 $B6/runtime/agent/libbpftime-agent.so | cut -c1-8)) emc $EMC0 reps $REPS tg-r $TGR units ${#UNITS[@]} order: $ORDER"
clocks_ok || { echo "clocks not fixed: nothing run"; state; exit 3; }
for unit in $ORDER; do
  item=${unit%#*}; rep=${unit#*#}
  IFS=: read -r cell var <<< "$item"
  LOADING=; SHMMB=1024; VEX=; TR=$TGR; DRU=0; RSZ=8
  case $var in x*) TR=1 ;; esac
  # tg and ppk: the driver's default (lazy) loading, as K1/K6 (EAGER loads every llama module: OOM)
  case $cell in
    ludi) K=ludi; VCMD="$RB/lud -s 2048"; THR=4194304; LOADING=CUDA_MODULE_LOADING=EAGER; T1=1400; T2=1200 ;;
    tg)   K=tgk; VCMD="$LB -m $MODEL -r $TR -o json -p 0 -n 128"; THR=720896; T1=900; T2=800 ;;
    ppk)  K=ropek; VCMD="$LB -m $MODEL -r $TR -o json -p 512 -n 0"; THR=524288; T1=900; T2=800; DRU=10000; RSZ=32 ;;
    fsel) K=fsel; VCMD="$MB/faiss/mb_faiss flat 200000 1024 16 16"; THR=65536; SHMMB=256; LOADING=CUDA_MODULE_LOADING=LAZY; VEX="MB_TEMP_MB=1024"; T1=1400; T2=1200 ;;
    *) echo "unknown cell $unit"; continue ;;
  esac
  v=${var#x}
  case $v in
    *3) BB=$B3; BL=s3 ;;
    *6) BB=$B6; BL=s6 ;;
    *) echo "unknown item $unit"; continue ;;
  esac
  case $v in e3|ea3|e6) P=empty ;; m3|m6) P=m ;; *) echo "unknown item $unit"; continue ;; esac
  LDR="./pt_loader"; EXD=$W/proto/tools
  case $K:$P in
    ludi:empty|tgk:empty) OBJ=empty_$K; OF=$OK/bpf/$OBJ.bpf.o ;;
    ludi:m|tgk:m) OBJ=mo1534_$K; OF=$OK/bpf/$OBJ.bpf.o; LDR="./pt_loader_srec"; EXD=$SR ;;
    ropek:empty) OBJ=empty_ropek; OF=$SR/bpf/$OBJ.bpf.o ;;
    ropek:m) OBJ=k_p_w; OF=$G/bpf/$OBJ.bpf.o; LDR="./pt_loader_srec"; EXD=$SR ;;
    fsel:empty) OBJ=empty_fsel; OF=$MB/bpf/$OBJ.bpf.o ;;
    fsel:m) OBJ=mo1534_fsel; OF=$MB/bpf/$OBJ.bpf.o; LDR="./pt_loader_srec"; EXD=$SR ;;
  esac
  [ -f $OF ] || { echo "===== UNIT $unit: no object $OF"; continue; }
  N=s6-$PASS-$STAMP-$cell-$var-$rep
  VX=; DD=
  case $var in x*) DD=$G/dumpv/$OBJ-$BL; mkdir -p $DD; VX="BPFTIME_CUDA_PTX_DUMP_DIR=$DD" ;; esac
  wait_apt
  clocks_ok || { echo "clocks changed: stopping"; state; exit 4; }
  [ $(( $(memavail_mb) - 1024 )) -lt 1024 ] && { echo "===== UNIT $unit SKIPPED: MemAvailable $(memavail_mb) MiB"; continue; }
  echo "===== UNIT $unit ($N) start: build=$BB agent=$(md5 $BB/runtime/agent/libbpftime-agent.so) server=$(md5 $BB/runtime/syscall-server/libbpftime-syscall-server.so) obj=$OF loader=$LDR drain=$DRU rsz=$RSZ loading=$LOADING vx='$VX'"
  state
  t0=$(date +%s)
  GPU_BUILD=$BB SPDLOG_LEVEL=info \
    SRV_ENV="BPFTIME_MAP_GPU_THREAD_COUNT=$THR BPFTIME_SHM_MEMORY_MB=$SHMMB PT_DRAIN_US=$DRU PT_REC_SZ=$RSZ" \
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
  grep -h 'Record streams in' $W/runs/$N/client.log 2>/dev/null | sed 's/.*Record streams in [^:]*: /  recroute: /' | sort | uniq -c | cut -c1-200
  [ -f $W/runs/$N/rec.json ] && python3 -I -c "import json,sys; d=json.load(open(sys.argv[1])); s=d.get('status') or {}; print('  stream: records', d['records'], ' '.join('%s=%s' % (k, s.get(k)) for k in ('ATTEMPTS','RESERVED','ENQUEUED','CONSUMED','OPEN','PENDING','DROP_FULL','DROP_CLOSED','DELIVERIES','FAULTS','UNACCOUNTED_MAX')))" $W/runs/$N/rec.json
  grep -h '\]\[error\]' $W/runs/$N/client.log 2>/dev/null | head -3 | cut -c1-200 | sed 's/^/  ERROR: /'
  state
  sleep 3
done
echo "s6 pass $PASS done $(date '+%F %T')"
