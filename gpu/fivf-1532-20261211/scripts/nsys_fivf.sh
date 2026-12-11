#!/bin/bash
# nsys_fivf.sh PASS ITEM...  (RULES-fivf.md step 3; untimed). ITEM = fivf:<empty|mo1532>-<p0|s10>
# One victim per item under `nsys profile -t cuda` (user jetson); the server under run_rec1.sh as in
# acc-20261211. Order shuffled by the pass label. Each report exported to SQLite.
# Usage: timeout -k 30 SECS flock -o LOCK bash nsys_fivf.sh PASS ITEM...
set -u
W=/home/jetson/src/bpftime-gpu-work
D=$W/proto/mbench
R=$W/proto/rec
G=$W/proto/fivf
NSYS=/opt/nvidia/nsight-systems/2026.3.1/bin/nsys
PASS=${1:?pass}; shift
STAMP=$(date +%Y%m%d-%H%M%S)
OUT=$G/out/nsys-$PASS-$STAMP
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
echo "fivf nsys pass $PASS $STAMP emc $EMC0 order: $ORDER"
clocks_ok || { echo "clocks not fixed: nothing run"; clocks; exit 3; }
THR=2097152; SHMMB=512
for item in $ORDER; do
  IFS=: read -r cell var <<< "$item"
  [ "$cell" = fivf ] || { echo "only fivf: $item"; continue; }
  bl=${var##*-}; v=${var%-*}
  case $bl in p0) B=$W/builds/p0-9cbfc34e1 ;; s10) B=$W/builds/s10-92d68ce8c ;; *) echo "unknown build $item"; continue ;; esac
  case $v in empty|mo1532) OBJ=${v}_fivf ;; *) echo "unknown item $item"; continue ;; esac
  PL=; for l in ptxpass_kprobe_entry ptxpass_kretprobe ptxpass_kprobe_memcapture; do PL=$PL${PL:+:}$B/attach/nv_attach_impl/pass/$l/lib$l.so; done
  N=fivfn-$PASS-$STAMP-$var
  TGT="$G/nsys_target.sh $B/runtime/agent/libbpftime-agent.so BPFTIME_GLOBAL_SHM_NAME=bpftime_gpu_$N BPFTIME_LOG_OUTPUT=console BPFTIME_SM_ARCH=sm_87 SPDLOG_LEVEL=info BPFTIME_MAP_GPU_THREAD_COUNT=$THR BPFTIME_SHM_MEMORY_MB=$SHMMB BPFTIME_PTXPASS_LIBRARIES=$PL CUDA_MODULE_LOADING=LAZY -- $D/faiss/mb_faiss ivf 200000 1024 16 25 1024 32"
  VCMD="$NSYS profile -t cuda -f true -o $OUT/$var /bin/bash $TGT"
  clocks_ok || { echo "clocks changed: stopping"; clocks; exit 4; }
  echo "===== UNIT $item ($N) start $(date '+%F %T') build=$B obj=$OBJ"
  clocks
  t0=$(date +%s)
  GPU_BUILD=$B NO_AGENT=1 SPDLOG_LEVEL=info \
    SRV_ENV="BPFTIME_MAP_GPU_THREAD_COUNT=$THR BPFTIME_SHM_MEMORY_MB=$SHMMB PT_DRAIN_US=0 PT_REC_SZ=8" \
    timeout -k 10 1500 bash $R/run_rec1.sh $N $W/proto/tools "./pt_loader $D/bpf/$OBJ.bpf.o $W/runs/$N" "$VCMD" 1400 1200 4 > $OUT/$var.run.txt 2>&1
  rc=$?
  [ -s $OUT/$var.nsys-rep ] && $NSYS export --type sqlite -f true -o $OUT/$var.sqlite $OUT/$var.nsys-rep > $OUT/$var.export.txt 2>&1
  NPF=$(grep -c 'could not be patched' $W/runs/$N/client.log 2>/dev/null)
  NPL=$(grep -c "$B/attach/nv_attach_impl/pass" $W/runs/$N/client.log 2>/dev/null)
  NOV=$(grep -c 'PTX override' $W/runs/$N/client.log 2>/dev/null)
  echo "===== UNIT $item rc=$rc wall=$(( $(date +%s) - t0 ))s $(grep -h client_rc $W/runs/$N/meta.txt 2>/dev/null) $(grep -h server_rc $W/runs/$N/meta.txt 2>/dev/null) patchfail=$NPF passlines=$NPL overrides=$NOV sqlite=$( [ -s $OUT/$var.sqlite ] && echo yes || echo no)"
  ln -sfn $W/runs/$N $OUT/run-$var
  grep -hE '^(Region-ms|MB-METRIC)' $W/runs/$N/client.log 2>/dev/null | sed 's/^/  metric: /'
  grep -h 'type 1532: sum' $W/runs/$N/server.log 2>/dev/null | sed 's/.*map /  maps: map /'
  grep -h '\]\[error\]' $W/runs/$N/client.log 2>/dev/null | head -3 | cut -c1-200 | sed 's/^/  ERROR: /'
  clocks
  sleep 3
done
pgrep -a -x 'mb_faiss|pt_loader|nsys' || echo no-leftovers
echo "fivf nsys pass $PASS done $(date '+%F %T')"
