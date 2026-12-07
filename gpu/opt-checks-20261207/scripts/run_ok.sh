#!/bin/bash
# run_ok.sh PASS ITEM...  (RULES-ok.md, 2026-12-07; from ../mbench/run_ovr.sh of 12-06): the
# optimization checks K1-K7, by PTX overrides of the minimal probes' patched PTX. Cells: ludi and
# tg as on 12-06. ITEM = CELL:VAR, VAR in
#   base empty empty-aa empty2 mo1530 mo1530l mo1531 mo1531k mo1532 mo1533 mo1534-absent (as built)
#   dump-<probe>        untimed: the patched PTX into dumpv/<probe>_<K>/
#   o<probe>-<variant>  the override ovrv/mo<probe>_<K>/<variant>/ (probe 1530l 1531 1531k 1533 1534)
#   oe-<variant>        the override ovrv/empty_<K>/<variant>/
# An as-built item is valid only with no override applied; an o- item only with exactly one.
# ludi: REPS processes per item (default 10; PRE=1: 1), all (item, sample) units shuffled by
# the pass label. tg: one process per item, llama-bench -r 5 (PRE=1: -r 1).
# Usage: timeout -k 30 SECS flock -o LOCK bash run_ovr.sh PASS ITEM...
set -u
W=/home/jetson/src/bpftime-gpu-work
D=$W/proto/optck
S=$W/proto/srec
R=$W/proto/rec
B=/home/jetson/src/bpftime-proto-70f7/build-cuda
RB=/home/jetson/src/workloads/rodinia-bin
LB=/home/jetson/src/workloads/llama.cpp/build-ptx87/bin/llama-bench
MODEL=/home/jetson/src/workloads/models/tinyllama-1.1b-chat-v1.0.Q4_K_M.gguf
PASS=${1:?pass}; shift
STAMP=$(date +%Y%m%d-%H%M%S)
OUT=$D/out/ok-$PASS-$STAMP
mkdir -p $OUT
exec > >(tee -a "$OUT/driver.log") 2>&1
REPS=${REPS:-10}; TGR=5; [ -n "${PRE:-}" ] && { REPS=1; TGR=1; }
UNITS=(); for it in "$@"; do n=$REPS; case $it in tg:*|*:dump-*) n=1 ;; esac
  for r in $(seq 1 $n); do UNITS+=("$it#$r"); done; done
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
echo "ok pass $PASS $STAMP build $B emc $EMC0 reps $REPS tg-r $TGR units ${#UNITS[@]} order: $ORDER"
clocks_ok || { echo "clocks not fixed: nothing run"; state; exit 3; }
for unit in $ORDER; do
  item=${unit%#*}; rep=${unit#*#}
  IFS=: read -r cell var <<< "$item"
  LOADING=
  case $cell in
    ludi) K=ludi; VCMD="$RB/lud -s 2048"; VDIR=$RB; THR=4194304; LOADING="CUDA_MODULE_LOADING=EAGER"; T1=1400; T2=1200 ;;
    tg)   K=tgk; VCMD="$LB -m $MODEL -r $TGR -o json -p 0 -n 128"; VDIR=$RB; THR=720896; T1=900; T2=800 ;;
    *) echo "unknown cell $unit"; continue ;;
  esac
  OBJ=; NOAG=; PF=; LDR="./pt_loader"; EXD=$W/proto/tools; DRU=0; VX=; WANT=0
  case $var in
    base) OBJ=empty_$K; NOAG=1 ;;
    empty|empty-aa) OBJ=empty_$K ;;
    empty2) OBJ=empty2_$K ;;
    mo1530|mo1530l|mo1531|mo1531k|mo1532|mo1533) OBJ=${var}_$K ;;
    mo1534-absent) OBJ=mo1534_$K ;;
    dump-*) OBJ=${var#dump-}_$K; mkdir -p $D/dumpv/$OBJ; VX="BPFTIME_CUDA_PTX_DUMP_DIR=$D/dumpv/$OBJ" ;;
    o153[0-4]*-*|oe-*) v=${var%%-*}; case $v in oe) OBJ=empty_$K ;; *) OBJ=mo${v#o}_$K ;; esac
      VX="BPFTIME_CUDA_PTX_OVERRIDE_DIR=$D/ovrv/$OBJ/${var#*-}"; WANT=1
      [ -d $D/ovrv/$OBJ/${var#*-} ] || { echo "===== UNIT $unit: no override directory"; continue; } ;;
    *) echo "unknown item $unit"; continue ;;
  esac
  case $OBJ in mo1533_*) PF=PT_PREFILL=m:1 ;; mo1534_*) LDR="./pt_loader_srec"; EXD=$S ;; esac
  N=ok-$PASS-$STAMP-$cell-$var-$rep
  wait_apt
  clocks_ok || { echo "clocks changed: stopping"; state; exit 4; }
  [ $(( $(memavail_mb) - 1024 )) -lt 1024 ] && { echo "===== UNIT $unit SKIPPED: MemAvailable $(memavail_mb) MiB"; continue; }
  echo "===== UNIT $unit ($N) start: obj=$OBJ noagent=$NOAG vx='$VX'"
  state
  t0=$(date +%s)
  GPU_BUILD=$B NO_AGENT=$NOAG SPDLOG_LEVEL=info \
    SRV_ENV="BPFTIME_MAP_GPU_THREAD_COUNT=$THR BPFTIME_SHM_MEMORY_MB=1024 PT_DRAIN_US=$DRU PT_REC_SZ=8 $PF" \
    VIC_ENV="BPFTIME_MAP_GPU_THREAD_COUNT=$THR BPFTIME_SHM_MEMORY_MB=1024 $LOADING $VX" \
    timeout -k 10 $((T1 + 100)) bash $R/run_rec1.sh $N $EXD "$LDR $D/bpf/$OBJ.bpf.o $W/runs/$N" "$VCMD" $T1 $T2 4 > $OUT/$cell-$var-$rep.run.txt 2>&1
  rc=$?
  NOV=$(grep -c 'PTX override' $W/runs/$N/client.log 2>/dev/null)
  case $var in base|dump-*) VAL=untimed-or-base ;; *) [ "${NOV:-0}" = "$WANT" ] && VAL=VALID || VAL=INVALID ;; esac
  case $var in base) [ "${NOV:-0}" = 0 ] && VAL=VALID || VAL=INVALID ;; esac
  echo "===== UNIT $unit rc=$rc wall=$(( $(date +%s) - t0 ))s $(grep -h client_rc $W/runs/$N/meta.txt 2>/dev/null) $(grep -h server_rc $W/runs/$N/meta.txt 2>/dev/null) overrides=$NOV want=$WANT $VAL dumps=$(ls $D/dumpv/$OBJ 2>/dev/null | wc -l)"
  ln -sfn $W/runs/$N $OUT/run-$cell-$var-$rep
  grep -h 'PTX override' $W/runs/$N/client.log 2>/dev/null | head -2 | cut -c1-200 | sed 's/^/  /'
  grep -hE '^(Time consumed\(ms\))' $W/runs/$N/client.log 2>/dev/null | sed 's/^/  metric: /'
  grep -h '"samples_ts"' $W/runs/$N/client.log 2>/dev/null | sed 's/^/  /'
  [ -f $W/runs/$N/rec.json ] && python3 -I -c "import json,sys; d=json.load(open(sys.argv[1])); s=d.get('status') or {}; print('  stream: records', d['records'], ' '.join('%s=%s' % (k, s.get(k)) for k in ('ATTEMPTS','RESERVED','ENQUEUED','DROP_FULL','DELIVERIES','FAULTS')))" $W/runs/$N/rec.json
  grep -h 'type 153[0-3]: sum' $W/runs/$N/server.log 2>/dev/null | sed 's/^/  maps: /'
  grep -h 'probes switched off' $W/runs/$N/client.log 2>/dev/null | head -1 | cut -c1-160 | sed 's/^/  /'
  grep -h '\]\[error\]' $W/runs/$N/client.log 2>/dev/null | head -3 | cut -c1-200 | sed 's/^/  ERROR: /'
  state
  sleep 3
done
echo "ok pass $PASS done $(date '+%F %T')"
