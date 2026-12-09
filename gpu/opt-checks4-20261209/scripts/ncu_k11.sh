#!/bin/bash
# ncu_k11.sh PASS ITEM...  (RULES-k11.md, Nsight Compute pass; untimed, never read as timing)
# One victim per item under `sudo -n ncu` (only the victim runs as root; the server stays user jetson
# under run_rec1.sh, as in the timed runs). ncu profiles 3 launches of the exact probed kernel after
# 10 warm-up launches, --set full, --clock-control none (our fixed clocks stay). The report goes to
# the scratchpad (root-owned there); it is copied and exported as user jetson into out/k11-PASS-*/.
# Root-owned files are listed before the first unit and after it; a new one where the timed runs
# read or write stops the pass.
# Usage: timeout -k 30 SECS flock -o LOCK bash ncu_k11.sh PASS ITEM...   (ITEM = fsel:VAR)
set -u
W=/home/jetson/src/bpftime-gpu-work
D=$W/proto/mbench
R=$W/proto/rec
B=/home/jetson/src/bpftime-proto-70f7/build-cuda
G=$W/proto/optck3
SCR=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/ncu
NCU=/usr/local/cuda/bin/ncu
KRE='regex:^_ZN5faiss3gpu12l2SelectMinKIifLi32ELi2ELi128E'
PASS=${1:?pass}; shift
STAMP=$(date +%Y%m%d-%H%M%S)
OUT=$G/out/k11-$PASS-$STAMP
mkdir -p $OUT $SCR/home/cache
exec > >(tee -a "$OUT/driver.log") 2>&1
EMC0=$(cat /sys/class/devfreq/bwmgr/cur_freq)
clocks_ok() {
  [ "$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_cur_freq)" = 1728000 ] &&
  [ "$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_min_freq)" = 1728000 ] &&
  [ "$(cat /sys/class/devfreq/17000000.gpu/cur_freq)" = 1020000000 ] &&
  [ "$(cat /sys/class/devfreq/bwmgr/cur_freq)" = "$EMC0" ]
}
clocks() { echo "  clocks cpu5=$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_cur_freq) gpu=$(cat /sys/class/devfreq/17000000.gpu/cur_freq) emc=$(cat /sys/class/devfreq/bwmgr/cur_freq)"; }
rootfiles() { find /dev/shm /tmp /var/tmp /home/jetson/.nv /home/jetson/.cache $W/runs $G/ovrv $G/out -maxdepth 3 -user root 2>/dev/null | grep -v "^$SCR" | sort; }
echo "k11 ncu pass $PASS $STAMP build $B emc $EMC0 items: $*"
clocks_ok || { echo "clocks not fixed: nothing run"; clocks; exit 3; }
rootfiles > $OUT/root-before.txt
first=1
for item in "$@"; do
  IFS=: read -r cell var <<< "$item"
  [ "$cell" = fsel ] || { echo "only fsel: $item"; continue; }
  THR=65536; SHMMB=256
  case $var in
    empty) OBJ=empty_fsel; OV=; WANT=0 ;;
    mo1532) OBJ=mo1532_fsel; OV=; WANT=0 ;;
    o1532-*) OBJ=mo1532_fsel; OV=$G/ovrv/mo1532_fsel/${var#o1532-}; WANT=1
      [ -d $OV ] || { echo "===== UNIT $item: no override directory"; continue; } ;;
    *) echo "unknown item $item"; continue ;;
  esac
  N=k11-$PASS-$STAMP-$cell-$var-1
  VX=; [ -n "$OV" ] && VX="BPFTIME_CUDA_PTX_OVERRIDE_DIR=$OV"
  TGT="$G/ncu_target.sh $B/runtime/agent/libbpftime-agent.so BPFTIME_GLOBAL_SHM_NAME=bpftime_gpu_$N BPFTIME_LOG_OUTPUT=console BPFTIME_SM_ARCH=sm_87 SPDLOG_LEVEL=info BPFTIME_MAP_GPU_THREAD_COUNT=$THR BPFTIME_SHM_MEMORY_MB=$SHMMB CUDA_MODULE_LOADING=LAZY MB_TEMP_MB=1024 $VX HOME=$SCR/home CUDA_CACHE_PATH=$SCR/home/cache -- $D/faiss/mb_faiss flat 200000 1024 16 16"
  VCMD="sudo -n $NCU --clock-control none --target-processes all --kernel-name-base mangled --kernel-name $KRE --launch-skip 10 --launch-count 3 --set full -f -o $SCR/$N /bin/bash $TGT"
  clocks_ok || { echo "clocks changed: stopping"; clocks; exit 4; }
  echo "===== UNIT $item ($N) start $(date '+%F %T') obj=$OBJ vx='$VX'"
  clocks
  t0=$(date +%s)
  GPU_BUILD=$B NO_AGENT=1 SPDLOG_LEVEL=info \
    SRV_ENV="BPFTIME_MAP_GPU_THREAD_COUNT=$THR BPFTIME_SHM_MEMORY_MB=$SHMMB PT_DRAIN_US=0 PT_REC_SZ=8" \
    timeout -k 10 1500 bash $R/run_rec1.sh $N $W/proto/tools "./pt_loader $D/bpf/$OBJ.bpf.o $W/runs/$N" "$VCMD" 1400 1200 4 > $OUT/$cell-$var.run.txt 2>&1
  rc=$?
  NOV=$(grep -c 'PTX override' $W/runs/$N/client.log 2>/dev/null)
  REP=$SCR/$N.ncu-rep
  NRES=0
  if [ -s $REP ]; then
    cat $REP > $OUT/$var.ncu-rep
    $NCU -i $OUT/$var.ncu-rep --page raw --csv > $OUT/$var.raw.csv 2> $OUT/$var.export.err
    $NCU -i $OUT/$var.ncu-rep --page details --csv > $OUT/$var.details.csv 2>> $OUT/$var.export.err
    NRES=$(( $(wc -l < $OUT/$var.raw.csv) - 2 ))
  fi
  [ "${NOV:-0}" = "$WANT" ] && OVOK=yes || OVOK=no
  echo "===== UNIT $item rc=$rc wall=$(( $(date +%s) - t0 ))s $(grep -h client_rc $W/runs/$N/meta.txt 2>/dev/null) $(grep -h server_rc $W/runs/$N/meta.txt 2>/dev/null) overrides=$NOV want=$WANT ok=$OVOK report=$( [ -s $REP ] && echo yes || echo no) results=$NRES"
  ln -sfn $W/runs/$N $OUT/run-$cell-$var
  grep -h '==PROF==\|==ERROR==\|==WARNING==' $W/runs/$N/client.log 2>/dev/null | head -8 | cut -c1-200 | sed 's/^/  /'
  grep -h 'ncu_target:' $W/runs/$N/client.log 2>/dev/null | cut -c1-300 | sed 's/^/  /'
  grep -h 'PTX override' $W/runs/$N/client.log 2>/dev/null | head -1 | cut -c1-200 | sed 's/^/  /'
  grep -h 'type 153[0-3]: sum' $W/runs/$N/server.log 2>/dev/null | sed 's/.*map /  maps: map /'
  clocks
  if [ $first = 1 ]; then
    first=0
    rootfiles > $OUT/root-after1.txt
    NEW=$(comm -13 $OUT/root-before.txt $OUT/root-after1.txt)
    echo "  root-owned files new after the first unit (outside the scratchpad): ${NEW:-none}"
    if [ -n "$NEW" ]; then echo "  STOP: new root-owned files (RULES-k11.md)"; exit 5; fi
    echo "  scratchpad root-owned: $(find $SCR -user root | wc -l) files"
  fi
  sleep 3
done
rootfiles > $OUT/root-after.txt
echo "  root-owned files new after the pass: $(comm -13 $OUT/root-before.txt $OUT/root-after.txt | tr '\n' ' ')"
pgrep -a -x 'mb_faiss|pt_loader|ncu' || echo no-leftovers
echo "k11 ncu pass $PASS done $(date '+%F %T')"
