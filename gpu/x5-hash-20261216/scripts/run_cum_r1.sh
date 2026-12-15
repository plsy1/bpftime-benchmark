#!/bin/bash
# run_cum.sh PASS ITEM...  (RULES-cum.md, 2026-12-10; from ../../../results gpu/ovr-20261206/run_ovr.sh):
# the five maps' minimal probes on the plan-start build and on the current build, in one run.
# Builds: p0 = builds/p0-9cbfc34e1 (code of 08ff7993f, before step S2), s10 = builds/s10-92d68ce8c.
# Cells: ludi, tg (as run_ovr.sh). ITEM = CELL:VAR-BUILD, VAR in
#   empty empty-aa empty2 mo1530 mo1531 mo1532 mo1533 mo1534-absent   (as built, no override)
#   mo1530l: optck's 1530 probe whose exit reads the entry's value (addendum 1)
# ludi: REPS processes per item (default 10; PRE=1: 1), all (item, sample) units shuffled by
# the pass label. tg: one process per item, llama-bench -r 5 (PRE=1: -r 1).
# Usage: timeout -k 30 SECS flock -o LOCK bash run_cum.sh PASS ITEM...
set -u
W=/home/jetson/src/bpftime-gpu-work
D=$W/proto/mbench
G=$W/proto/x5
S=$W/proto/srec
R=$W/proto/rec
BP0=$W/builds/p0-9cbfc34e1
BS10=$W/builds/s10-92d68ce8c
BL1=${L1B:-$W/builds/l1-b6e9ded98}  # L1B: the frozen L1 build
BL2=${L2B:-$W/builds/l2-4651aa0b3}  # L2B: the frozen L2 build
BL3=${L3B:-$W/builds/l3-284a6c96b}  # L3B: the frozen L3 build
BR1=${R1B:-$W/builds/r1-e13d3a775}  # R1B: the frozen R1 build
BR1B=${R1BB:-$W/builds/r1b-c508f10d0}  # the frozen R1b build
RB=/home/jetson/src/workloads/rodinia-bin
LB=/home/jetson/src/workloads/llama.cpp/build-ptx87/bin/llama-bench
MODEL=/home/jetson/src/workloads/models/tinyllama-1.1b-chat-v1.0.Q4_K_M.gguf
PASS=${1:?pass}; shift
STAMP=$(date +%Y%m%d-%H%M%S)
OUT=$G/out/r1cum-$PASS-$STAMP
mkdir -p $OUT
exec > >(tee -a "$OUT/driver.log") 2>&1
REPS=${REPS:-10}; TGR=5; [ -n "${PRE:-}" ] && { REPS=1; TGR=1; }
UNITS=(); for it in "$@"; do n=$REPS; case $it in tg:*) n=1 ;; esac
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
md5() { md5sum < "$1" | cut -c1-32; }
echo "cum pass $PASS $STAMP builds p0 $(md5 $BP0/runtime/agent/libbpftime-agent.so | cut -c1-8) s10 $(md5 $BS10/runtime/agent/libbpftime-agent.so | cut -c1-8) emc $EMC0 reps $REPS tg-r $TGR units ${#UNITS[@]} order: $ORDER"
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
  bl=${var##*-}; v=${var%-*}
  case $bl in p0) BB=$BP0 ;; s10) BB=$BS10 ;; l1) BB=$BL1 ;; l2) BB=$BL2 ;; l3) BB=$BL3 ;; r1) BB=$BR1 ;; r1b) BB=$BR1B ;; b2) BB=$W/builds/b2-ab730e285 ;; b2r) BB=$W/builds/b2-ab730e285 ;; x1) BB=$W/builds/x1-88edf5788 ;; x2) BB=$W/builds/x2-b11e1ba0b ;; x2f) BB=/home/jetson/src/bpftime-gpu-work/builds/x2f-d437edfb1 ;; x4) BB=$W/builds/x4-29a2705ab ;; x5) BB=$W/builds/x5-852df4fa1 ;; x5f) BB=$W/builds/x5f-5442de08b ;; p1) BB=$W/builds/p1-28652443f ;; p1b) BB=$W/builds/p1-28652443f ;; *) echo "unknown build $unit"; continue ;; esac
  # addendum 2: the agent dlopens its PTX passes; each frozen build loads its own copies
  PL=; for l in ptxpass_kprobe_entry ptxpass_kretprobe ptxpass_kprobe_memcapture; do PL=$PL${PL:+:}$BB/attach/nv_attach_impl/pass/$l/lib$l.so; [ -f $BB/attach/nv_attach_impl/pass/$l/lib$l.so ] || { echo "===== UNIT $unit: no pass $l in $BB"; continue 2; }; done
  case $v in
    empty|empty-aa) OBJ=empty_$K ;;
    empty2) OBJ=empty2_$K ;;
    mo153[0-3]) OBJ=${v}_$K ;;
    mo1534-absent) OBJ=mo1534_$K ;;
    mo1530l) OBJ=mo1530l_$K ;;
    *) echo "unknown item $unit"; continue ;;
  esac
  OF=$D/bpf/$OBJ.bpf.o; [ $v = mo1530l ] && OF=$W/proto/optck/bpf/$OBJ.bpf.o
  [ -f $OF ] || { echo "===== UNIT $unit: no object $OF"; continue; }
  case $OBJ in mo1533_*) PF=PT_PREFILL=m:1 ;; mo1534_*) LDR="./pt_loader_srec"; EXD=$S ;; esac
  # addendum 3: DUMP=1 = untimed, the patched PTX into dumpv/<obj>-<build>/ (compared with mbench/dumpv)
  [ -n "${DUMP:-}" ] && { DD=$G/dumpv/$OBJ-$bl; mkdir -p $DD; VX="BPFTIME_CUDA_PTX_DUMP_DIR=$DD"; }
  N=cum-$PASS-$STAMP-$cell-$var-$rep
  wait_apt
  clocks_ok || { echo "clocks changed: stopping"; state; exit 4; }
  [ $(( $(memavail_mb) - 1024 )) -lt 1024 ] && { echo "===== UNIT $unit SKIPPED: MemAvailable $(memavail_mb) MiB"; continue; }
  echo "===== UNIT $unit ($N) start: build=$BB agent=$(md5 $BB/runtime/agent/libbpftime-agent.so) server=$(md5 $BB/runtime/syscall-server/libbpftime-syscall-server.so) obj=$OF prefill='$PF'"
  state
  t0=$(date +%s)
  GPU_BUILD=$BB SPDLOG_LEVEL=info \
    SRV_ENV="BPFTIME_MAP_GPU_THREAD_COUNT=$THR BPFTIME_SHM_MEMORY_MB=1024 PT_DRAIN_US=$DRU PT_REC_SZ=8 $PF" \
    VIC_ENV="BPFTIME_MAP_GPU_THREAD_COUNT=$THR BPFTIME_SHM_MEMORY_MB=1024 BPFTIME_PTXPASS_LIBRARIES=$PL $LOADING $VX" \
    timeout -k 10 $((T1 + 100)) bash $R/run_rec1.sh $N $EXD "$LDR $OF $W/runs/$N" "$VCMD" $T1 $T2 4 > $OUT/$cell-$var-$rep.run.txt 2>&1
  rc=$?
  NOV=$(grep -c 'PTX override' $W/runs/$N/client.log 2>/dev/null)
  NPF=$(grep -c 'could not be patched' $W/runs/$N/client.log 2>/dev/null)
  NPL=$(grep -c "$BB/attach/nv_attach_impl/pass" $W/runs/$N/client.log 2>/dev/null)
  [ "${NOV:-0}" = 0 ] && [ "${NPF:-0}" = 0 ] && [ "${NPL:-0}" -gt 0 ] && [ $rc = 0 ] && VAL=VALID || VAL=INVALID
  echo "===== UNIT $unit rc=$rc wall=$(( $(date +%s) - t0 ))s $(grep -h client_rc $W/runs/$N/meta.txt 2>/dev/null) $(grep -h server_rc $W/runs/$N/meta.txt 2>/dev/null) overrides=$NOV patchfail=$NPF passlines=$NPL $VAL"
  ln -sfn $W/runs/$N $OUT/run-$cell-$var-$rep
  grep -h 'PTX override' $W/runs/$N/client.log 2>/dev/null | head -2 | cut -c1-200 | sed 's/^/  /'
  grep -h 'BPFTIME_PTXPASS_LIBRARIES' $W/runs/$N/client.log 2>/dev/null | head -1 | cut -c1-220 | sed 's/^/  passes: /'
  grep -hE '^(Time consumed\(ms\))' $W/runs/$N/client.log 2>/dev/null | sed 's/^/  metric: /'
  grep -h '"samples_ts"' $W/runs/$N/client.log 2>/dev/null | sed 's/^/  /'
  [ -f $W/runs/$N/rec.json ] && python3 -I -c "import json,sys; d=json.load(open(sys.argv[1])); s=d.get('status') or {}; print('  stream: records', d['records'], ' '.join('%s=%s' % (k, s.get(k)) for k in ('ATTEMPTS','RESERVED','ENQUEUED','DROP_FULL','DELIVERIES','FAULTS')))" $W/runs/$N/rec.json
  grep -h '\]\[error\]' $W/runs/$N/client.log 2>/dev/null | head -3 | cut -c1-200 | sed 's/^/  ERROR: /'
  state
  sleep 3
done
echo "cum pass $PASS done $(date '+%F %T')"
