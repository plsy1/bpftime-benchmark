#!/bin/bash
# nsys_k11.sh PASS ITEM...  (RULES-k11.md amendment A4, pass s1; untimed)
# One victim per item under `nsys profile -t cuda` (user jetson, no root); the server under
# run_rec1.sh as in the timed runs. Order shuffled by the pass label. After each unit the report
# is exported to SQLite into out/k11-PASS-*/<item>.sqlite.
# Usage: timeout -k 30 SECS flock -o LOCK bash nsys_k11.sh PASS ITEM...   (ITEM = fsel:VAR)
set -u
W=/home/jetson/src/bpftime-gpu-work
D=$W/proto/mbench
R=$W/proto/rec
B=/home/jetson/src/bpftime-proto-70f7/build-cuda
G=$W/proto/optck3
NSYS=/opt/nvidia/nsight-systems/2026.3.1/bin/nsys
PASS=${1:?pass}; shift
STAMP=$(date +%Y%m%d-%H%M%S)
OUT=$G/out/k11-$PASS-$STAMP
mkdir -p $OUT
exec > >(tee -a "$OUT/driver.log") 2>&1
ORDER=$(python3 -I -c "import random,sys; it=sorted(sys.argv[2:]); random.Random(sys.argv[1]).shuffle(it); print(' '.join(it))" "$PASS" "$@")
EMC0=$(cat /sys/class/devfreq/bwmgr/cur_freq)
clocks_ok() {
  [ "$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_cur_freq)" = 1728000 ] &&
  [ "$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_min_freq)" = 1728000 ] &&
  [ "$(cat /sys/class/devfreq/17000000.gpu/cur_freq)" = 1020000000 ] &&
  [ "$(cat /sys/class/devfreq/bwmgr/cur_freq)" = "$EMC0" ]
}
clocks() { echo "  clocks cpu5=$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_cur_freq) gpu=$(cat /sys/class/devfreq/17000000.gpu/cur_freq) emc=$(cat /sys/class/devfreq/bwmgr/cur_freq)"; }
echo "k11 nsys pass $PASS $STAMP build $B emc $EMC0 order: $ORDER"
clocks_ok || { echo "clocks not fixed: nothing run"; clocks; exit 3; }
for item in $ORDER; do
  IFS=: read -r cell var <<< "$item"
  [ "$cell" = fsel ] || { echo "only fsel: $item"; continue; }
  THR=65536; SHMMB=256
  case $var in
    empty|empty-aa) OBJ=empty_fsel; OV=; WANT=0 ;;
    mo1532) OBJ=mo1532_fsel; OV=; WANT=0 ;;
    o1532-*) OBJ=mo1532_fsel; OV=$G/ovrv/mo1532_fsel/${var#o1532-}; WANT=1
      [ -d $OV ] || { echo "===== UNIT $item: no override directory"; continue; } ;;
    *) echo "unknown item $item"; continue ;;
  esac
  N=k11-$PASS-$STAMP-$cell-$var-1
  VX=; [ -n "$OV" ] && VX="BPFTIME_CUDA_PTX_OVERRIDE_DIR=$OV"
  TGT="$G/nsys_target.sh $B/runtime/agent/libbpftime-agent.so BPFTIME_GLOBAL_SHM_NAME=bpftime_gpu_$N BPFTIME_LOG_OUTPUT=console BPFTIME_SM_ARCH=sm_87 SPDLOG_LEVEL=info BPFTIME_MAP_GPU_THREAD_COUNT=$THR BPFTIME_SHM_MEMORY_MB=$SHMMB CUDA_MODULE_LOADING=LAZY MB_TEMP_MB=1024 $VX -- $D/faiss/mb_faiss flat 200000 1024 16 16"
  VCMD="$NSYS profile -t cuda -f true -o $OUT/$var /bin/bash $TGT"
  clocks_ok || { echo "clocks changed: stopping"; clocks; exit 4; }
  echo "===== UNIT $item ($N) start $(date '+%F %T') obj=$OBJ vx='$VX'"
  clocks
  t0=$(date +%s)
  GPU_BUILD=$B NO_AGENT=1 SPDLOG_LEVEL=info \
    SRV_ENV="BPFTIME_MAP_GPU_THREAD_COUNT=$THR BPFTIME_SHM_MEMORY_MB=$SHMMB PT_DRAIN_US=0 PT_REC_SZ=8" \
    timeout -k 10 1500 bash $R/run_rec1.sh $N $W/proto/tools "./pt_loader $D/bpf/$OBJ.bpf.o $W/runs/$N" "$VCMD" 1400 1200 4 > $OUT/$cell-$var.run.txt 2>&1
  rc=$?
  NOV=$(grep -c 'PTX override' $W/runs/$N/client.log 2>/dev/null)
  [ -s $OUT/$var.nsys-rep ] && $NSYS export --type sqlite -f true -o $OUT/$var.sqlite $OUT/$var.nsys-rep > $OUT/$var.export.txt 2>&1
  [ "${NOV:-0}" = "$WANT" ] && OVOK=yes || OVOK=no
  echo "===== UNIT $item rc=$rc wall=$(( $(date +%s) - t0 ))s $(grep -h client_rc $W/runs/$N/meta.txt 2>/dev/null) $(grep -h server_rc $W/runs/$N/meta.txt 2>/dev/null) overrides=$NOV want=$WANT ok=$OVOK sqlite=$( [ -s $OUT/$var.sqlite ] && echo yes || echo no)"
  ln -sfn $W/runs/$N $OUT/run-$cell-$var
  grep -h 'nsys_target:' $W/runs/$N/client.log 2>/dev/null | cut -c1-300 | sed 's/^/  /'
  grep -h 'never ran\|\]\[error\]' $W/runs/$N/client.log 2>/dev/null | head -3 | cut -c1-200 | sed 's/^/  WARN: /'
  grep -h 'type 153[0-3]: sum' $W/runs/$N/server.log 2>/dev/null | sed 's/.*map /  maps: map /'
  clocks
  sleep 3
done
pgrep -a -x 'mb_faiss|pt_loader|nsys' || echo no-leftovers
echo "k11 nsys pass $PASS done $(date '+%F %T')"
