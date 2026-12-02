#!/bin/bash
# run_mo5.sh PASS ITEM...  (RULES-srec.md part 2, 2026-12-03): the five maps'
# minimal probes, as ../rcost/run_mo.sh, plus mo1534 (consumer pt_loader_srec
# polling during the run) and mo1534-absent (drained at exit only).
# Items CELL:VAR, VAR in base empty empty-aa empty2 mo1530 ... mo1534 mo1534-absent.
# Original header: RULES-rcost.md addendum 3 (2026-12-02): the four prototype maps' minimal probes.
# (derived from run_rc.sh) one pass over items CELL:VAR (shuffled by the pass label).
# Cells tg / pp (workload); VAR as the rules' table: base agent empty empty-aa
# none-t ret-t drop-t kept1-t kept8-t none-w ret-w drop-w kept1-w kept8-w, and dump-t / dump-w
# (untimed: dump the patched PTX of call-*). PRE=1: -r 1 (untimed pre-check).
# Usage: timeout -k 30 10800 flock -o LOCK bash run_rc.sh PASS ITEM...
set -u
W=/home/jetson/src/bpftime-gpu-work
D=$W/proto/srec
R=$W/proto/rec
B=/home/jetson/src/bpftime-proto-70f7/build-cuda
PASS=${1:?pass}; shift
STAMP=$(date +%Y%m%d-%H%M%S)
OUT=$D/out/mo5-$PASS-$STAMP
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
echo "srec-mo5 pass $PASS $STAMP build $B emc $EMC0 reps $REPS order: $ORDER"
clocks_ok || { echo "clocks not fixed: nothing run"; state; exit 3; }
for item in $ORDER; do
  IFS=: read -r cell var <<< "$item"
  case $cell in
    tg) ARGS="-p 0 -n 128"; K=mmvq; THR=720896 ;;
    pp) ARGS="-p 512 -n 0"; K=ropek; THR=524288 ;;
    *) echo "unknown cell $item"; continue ;;
  esac
  OBJ=; NOAG=; VX=; L4M=; L4P=; PF=; LDR="./pt_loader"; EXD=$W/proto/tools; DRU=0
  case $var in
    mo1534) OBJ=mo1534_$K; LDR="./pt_loader_srec"; EXD=$D; DRU=10000 ;;
    mo1534-absent) OBJ=mo1534_$K; LDR="./pt_loader_srec"; EXD=$D; DRU=0 ;;
    base) OBJ=empty_$K; NOAG=1 ;;
    empty|empty-aa) OBJ=empty_$K ;;
    empty2) OBJ=empty2_$K ;;
    mo153[0-3]) OBJ=${var}_$K; [ $var = mo1533 ] && PF=PT_PREFILL=m:1 ;;
    dump1532) OBJ=mo1532_$K; mkdir -p $D/dump/mo1532_$K; VX="BPFTIME_CUDA_PTX_DUMP_DIR=$D/dump/mo1532_$K" ;;
    o-*) OBJ=mo1532_$K; VX="BPFTIME_CUDA_PTX_OVERRIDE_DIR=$D/ovr/mo1532_$K/${var#o-}" ;;
    *) echo "unknown item $item"; continue ;;
  esac
  N=rcmo-$PASS-$STAMP-${item//:/-}
  PFX=
  [ -n "${L4M:-}" ] && PFX="env LD_PRELOAD=$B/runtime/agent/libbpftime-agent.so:$D/build/librc_reader.so RC_MODE=$L4M RC_PERIOD_US=$L4P RC_E=${RC_E:-32768} RC_KPTX=$D/build/rc_reader_k.ptx RC_LOG=$W/runs/$N/rc_reader.json"
  wait_apt
  clocks_ok || { echo "clocks changed: stopping"; state; exit 4; }
  [ $(( $(memavail_mb) - 1024 )) -lt 1024 ] && { echo "===== ITEM $item SKIPPED: MemAvailable $(memavail_mb) MiB"; continue; }
  echo "===== ITEM $item ($N) start: obj=$OBJ noagent=$NOAG vx='$VX'"
  state
  t0=$(date +%s)
  GPU_BUILD=$B NO_AGENT=$NOAG SPDLOG_LEVEL=info \
    SRV_ENV="BPFTIME_MAP_GPU_THREAD_COUNT=$THR BPFTIME_SHM_MEMORY_MB=1024 PT_DRAIN_US=$DRU PT_REC_SZ=8 $PF" \
    VIC_ENV="BPFTIME_MAP_GPU_THREAD_COUNT=$THR BPFTIME_SHM_MEMORY_MB=1024 $VX" \
    timeout -k 10 900 bash $R/run_rec1.sh $N $EXD "$LDR $D/bpf/$OBJ.bpf.o $W/runs/$N" "$PFX $LB -m $MODEL -r $REPS -o json $ARGS" 900 800 4 > $OUT/${item//:/-}.run.txt 2>&1
  rc=$?
  echo "===== ITEM $item rc=$rc wall=$(( $(date +%s) - t0 ))s $(grep -h client_rc $W/runs/$N/meta.txt 2>/dev/null) $(grep -h server_rc $W/runs/$N/meta.txt 2>/dev/null) overrides=$(grep -c 'PTX override' $W/runs/$N/client.log 2>/dev/null) dumps=$(grep -ci 'PTX dump' $W/runs/$N/client.log 2>/dev/null)"
  ln -sfn $W/runs/$N $OUT/run-${item//:/-}
  grep -h '"samples_ts"' $W/runs/$N/client.log 2>/dev/null | sed 's/^/  /'
  grep -h 'Record streams in' $W/runs/$N/client.log 2>/dev/null | sed 's/.*Record streams in/  routed:/' | sort | uniq -c
  [ -f $W/runs/$N/rec.json ] && python3 -I -c "import json,sys; d=json.load(open(sys.argv[1])); s=d.get('status') or {}; print('  stream: records', d['records'], ' '.join('%s=%s' % (k, s.get(k)) for k in ('ATTEMPTS','RESERVED','ENQUEUED','CONSUMED','DROP_FULL','HELD_PASSES','DELIVERIES','FAULTS','UNACCOUNTED_MAX','EXIT_DELIVERY','READER_STATE')))" $W/runs/$N/rec.json
  state
  sleep 3
done
echo "srec-mo5 pass $PASS done $(date '+%F %T')"
