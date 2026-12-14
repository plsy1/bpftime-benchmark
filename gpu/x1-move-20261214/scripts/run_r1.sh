#!/bin/bash
# run_acc.sh PASS ITEM...  (RULES-acc.md, 2026-12-11; from ../mbench/run_mb.sh and ../srec/run_mo5.sh):
# the plan's acceptance, pp and the seven other mbench cells, plan-start build (p0) against S10.
# ITEM = CELL:VAR-BUILD, CELL in hot srad1 fsel fivf csg chg chc pp, VAR in
#   empty empty-aa empty2 mo1530 mo1531 mo1532 mo1533 mo1534 (consumer) mo1534-absent, BUILD in p0 s10.
# mbench cells: REPS processes per item (default 5; PRE=1: 1); pp: one process, llama-bench -r 5 (PRE=1: -r 1).
# DUMP=1: untimed, the patched PTX into dump-<build>/<obj>/ (for the s10 CUTLASS overrides).
# run_l3.sh: run_l2.sh plus a build l3 (L3B). run_l2.sh: run_acc_l1.sh plus a build l2 (L2B), LOADOVR=EAGER|LAZY, and the minimum MemAvailable
# during each unit. From run_acc_l1.sh: run_acc.sh (acc-20261211) with a third build l1 (L1B=<frozen L1 build>); CUTLASS on
# l1 runs with no override (RULES-l1.md G3).
# Usage: timeout -k 30 SECS flock -o LOCK bash run_acc_l1.sh PASS ITEM...
set -u
W=/home/jetson/src/bpftime-gpu-work
D=$W/proto/mbench
G=$W/proto/x1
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
RD=/home/jetson/src/workloads/rodinia-data
LB=/home/jetson/src/workloads/llama.cpp/build-ptx87/bin/llama-bench
MODEL=/home/jetson/src/workloads/models/tinyllama-1.1b-chat-v1.0.Q4_K_M.gguf
PASS=${1:?pass}; shift
STAMP=$(date +%Y%m%d-%H%M%S)
OUT=$G/out/r1-$PASS-$STAMP
mkdir -p $OUT
exec > >(tee -a "$OUT/driver.log") 2>&1
REPS=${REPS:-5}; TGR=5; [ -n "${PRE:-}" ] && { REPS=1; TGR=1; }
UNITS=(); for it in "$@"; do n=$REPS; case $it in pp:*) n=1 ;; esac
  for r in $(seq 1 $n); do UNITS+=("$it#$r"); done; done
ORDER=$(python3 -I -c "import random,sys; it=sorted(sys.argv[2:]); random.Random(sys.argv[1]).shuffle(it); print(' '.join(it))" "$PASS" "${UNITS[@]}")
EMC0=$(cat /sys/class/devfreq/bwmgr/cur_freq)
state() {
  echo "  time $(date '+%F %T') cpu5=$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_cur_freq)/$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_min_freq) gpu=$(cat /sys/class/devfreq/17000000.gpu/cur_freq) emc=$(cat /sys/class/devfreq/bwmgr/cur_freq)"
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
echo "acc pass $PASS $STAMP builds p0 $(md5 $BP0/runtime/agent/libbpftime-agent.so | cut -c1-8) s10 $(md5 $BS10/runtime/agent/libbpftime-agent.so | cut -c1-8) emc $EMC0 reps $REPS pp-r $TGR units ${#UNITS[@]} order: $ORDER"
clocks_ok || { echo "clocks not fixed: nothing run"; state; exit 3; }
for unit in $ORDER; do
  item=${unit%#*}; rep=${unit#*#}
  IFS=: read -r cell var <<< "$item"
  bl=${var##*-}; v=${var%-*}
  case $bl in p0) BB=$BP0 ;; s10) BB=$BS10 ;; l1) BB=$BL1 ;; l2) BB=$BL2 ;; l3) BB=$BL3 ;; r1) BB=$BR1 ;; r1b) BB=$BR1B ;; b2) BB=$W/builds/b2-ab730e285 ;; b2r) BB=$W/builds/b2-ab730e285 ;; x1) BB=$W/builds/x1-88edf5788 ;; *) echo "unknown build $unit"; continue ;; esac
  PL=; for l in ptxpass_kprobe_entry ptxpass_kretprobe ptxpass_kprobe_memcapture; do PL=$PL${PL:+:}$BB/attach/nv_attach_impl/pass/$l/lib$l.so; [ -f $BB/attach/nv_attach_impl/pass/$l/lib$l.so ] || { echo "===== UNIT $unit: no pass library $l in $BB"; continue 2; }; done
  SHMMB=1024; LOADING=EAGER; VEX=; OD=$D/bpf; T1=1400; T2=1200; TO=1500
  case $cell in
    hot)   K=hot; VCMD="$RB/hotspot_t 1024 2 1000 $RD/temp_1024 $RD/power_1024 /dev/null"; THR=1893376 ;;
    srad1) K=srad1; VCMD="$RB/srad_t 2048 2048 0 127 0 127 0.5 100"; THR=4194304 ;;
    fsel)  K=fsel; VCMD="$D/faiss/mb_faiss flat 200000 1024 16 16"; THR=65536; SHMMB=256; LOADING=LAZY; VEX="MB_TEMP_MB=1024" ;;
    fivf)  K=fivf; VCMD="$D/faiss/mb_faiss ivf 200000 1024 16 25 1024 32"; THR=2097152; SHMMB=512; LOADING=LAZY ;;
    csg)   K=csg; VCMD="$D/cutlass/mb_cutlass sgemm 90"; THR=65536; SHMMB=256 ;;
    chg)   K=chg; VCMD="$D/cutlass/mb_cutlass hgemm 80"; THR=131072; SHMMB=256 ;;
    chc)   K=chc; VCMD="$D/cutlass/mb_cutlass hconv 900"; THR=50176; SHMMB=256 ;;
    pp)    K=ropek; VCMD="$LB -m $MODEL -r $TGR -o json -p 512 -n 0"; THR=524288; OD=$S/bpf; LOADING=; T1=900; T2=800; TO=1000 ;;
    *) echo "unknown cell $unit"; continue ;;
  esac
  [ -n "${LOADOVR:-}" ] && LOADING=$LOADOVR  # L2: loading mode override (EAGER|LAZY)
  OBJ=; PF=; LDR="./pt_loader"; EXD=$W/proto/tools; DRU=0
  case $v in
    mo1534) OBJ=mo1534_$K; LDR="./pt_loader_srec"; EXD=$S; DRU=10000 ;;
    mo1534-absent) OBJ=mo1534_$K; LDR="./pt_loader_srec"; EXD=$S; DRU=0 ;;
    empty|empty-aa) OBJ=empty_$K ;;
    empty2) OBJ=empty2_$K ;;
    mo153[0-3]) OBJ=${v}_$K; [ $v = mo1533 ] && PF=PT_PREFILL=m:1 ;;
    *) echo "unknown item $unit"; continue ;;
  esac
  OF=$OD/$OBJ.bpf.o; [ -f $OF ] || { echo "===== UNIT $unit: no object $OF"; continue; }
  VX=
  # DUMP (any cell; 12-11 after the timed passes: was CUTLASS only): dump, never override
  [ -n "${DUMP:-}" ] && { mkdir -p $G/dump-$bl/$OBJ; VX="BPFTIME_CUDA_PTX_DUMP_DIR=$G/dump-$bl/$OBJ"; }
  case $cell in csg|chg|chc)
    if [ -z "${DUMP:-}" ] && [ $bl != l1 ] && [ $bl != l2 ] && [ $bl != l3 ] && [ $bl != r1 ] && [ $bl != r1b ] && [ $bl != b2 ] && [ $bl != b2r ] && [ $bl != x1 ]; then OVD=$D/ovr/$OBJ; [ $bl = s10 ] && OVD=$W/proto/acc/ovr-s10/$OBJ
      [ -d $OVD ] || { echo "===== UNIT $unit: no override dir $OVD"; continue; }
      VX="BPFTIME_CUDA_PTX_OVERRIDE_DIR=$OVD"; fi ;;
  esac
  [ -n "${EXTRAVX:-}" ] && VX="$VX $EXTRAVX"
  [ -n "${CACHEBASE:-}" ] && VX="$VX BPFTIME_CUDA_MODULE_CACHE_DIR=$CACHEBASE-$bl"  # R1: one cache per build  # L2 addendum: extra victim variables (the refused-override check)
  N=acc-$PASS-$STAMP-$cell-$var-$rep
  wait_apt
  clocks_ok || { echo "clocks changed: stopping"; state; exit 4; }
  [ $(( $(memavail_mb) - 1024 )) -lt 1024 ] && { echo "===== UNIT $unit SKIPPED: MemAvailable $(memavail_mb) MiB"; continue; }
  echo "===== UNIT $unit ($N) start: build=$BB agent=$(md5 $BB/runtime/agent/libbpftime-agent.so) obj=$OF shm=$SHMMB loading=$LOADING prefill='$PF' vx='$VX'"
  state
  t0=$(date +%s)
  ( m=999999; while :; do a=$(awk '/^MemAvailable:/{print int($2/1024)}' /proc/meminfo); [ $a -lt $m ] && m=$a && echo $m > $OUT/$cell-$var-$rep.memmin; sleep 0.5; done ) & MS=$!
  GPU_BUILD=$BB SPDLOG_LEVEL=info \
    SRV_ENV="BPFTIME_MAP_GPU_THREAD_COUNT=$THR BPFTIME_SHM_MEMORY_MB=$SHMMB PT_DRAIN_US=$DRU PT_REC_SZ=8 $PF" \
    VIC_ENV="BPFTIME_MAP_GPU_THREAD_COUNT=$THR BPFTIME_SHM_MEMORY_MB=$SHMMB BPFTIME_PTXPASS_LIBRARIES=$PL ${LOADING:+CUDA_MODULE_LOADING=$LOADING} $VEX $VX" \
    timeout -k 10 $TO bash $R/run_rec1.sh $N $EXD "$LDR $OF $W/runs/$N" "$VCMD" $T1 $T2 4 > $OUT/$cell-$var-$rep.run.txt 2>&1
  rc=$?
  kill $MS 2>/dev/null; wait $MS 2>/dev/null
  echo "  memavail-min-MiB $(cat $OUT/$cell-$var-$rep.memmin 2>/dev/null) end-MiB $(memavail_mb)"
  NOV=$(grep -c 'PTX override' $W/runs/$N/client.log 2>/dev/null)
  NPF=$(grep -c 'could not be patched' $W/runs/$N/client.log 2>/dev/null)
  NPL=$(grep -c "$BB/attach/nv_attach_impl/pass" $W/runs/$N/client.log 2>/dev/null)
  NPI=$(grep -c 'loaded the patched image' $W/runs/$N/client.log 2>/dev/null)
  WANT=0; case $cell in csg|chg|chc) [ -z "${DUMP:-}" ] && [ $bl != l1 ] && [ $bl != l2 ] && [ $bl != l3 ] && [ $bl != r1 ] && [ $bl != r1b ] && [ $bl != b2 ] && [ $bl != b2r ] && [ $bl != x1 ] && WANT=1 ;; esac  # l1: no override (RULES-l1 G3)
  OVOK=0; { [ $WANT = 1 ] && [ "${NOV:-0}" -ge 1 ]; } && OVOK=1; { [ $WANT = 0 ] && [ "${NOV:-0}" = 0 ]; } && OVOK=1
  if [ -n "${DUMP:-}" ]; then VAL=untimed-dump
  elif [ $rc = 0 ] && [ $OVOK = 1 ] && [ "${NPF:-0}" = 0 ] && [ "${NPL:-0}" -gt 0 ] && [ "${NPI:-0}" -gt 0 ]; then VAL=VALID
  else VAL=INVALID; fi
  echo "===== UNIT $unit rc=$rc wall=$(( $(date +%s) - t0 ))s $(grep -h client_rc $W/runs/$N/meta.txt 2>/dev/null) $(grep -h server_rc $W/runs/$N/meta.txt 2>/dev/null) overrides=$NOV patchfail=$NPF passlines=$NPL patched=$NPI $VAL"
  ln -sfn $W/runs/$N $OUT/run-$cell-$var-$rep
  grep -h 'BPFTIME_PTXPASS_LIBRARIES' $W/runs/$N/client.log 2>/dev/null | head -1 | cut -c1-200 | sed 's/^/  passes: /'
  grep -hE '^(Region-ms|Time consumed\(ms\)|MB-METRIC)' $W/runs/$N/client.log 2>/dev/null | sed 's/^/  metric: /'
  grep -h '"samples_ts"' $W/runs/$N/client.log 2>/dev/null | sed 's/^/  /'
  grep -h 'Record streams in' $W/runs/$N/client.log 2>/dev/null | sed 's/.*Record streams in/  routed:/' | sort | uniq -c
  grep -hE 'type 153[0-9]: sum' $W/runs/$N/server.log 2>/dev/null | head -2 | sed 's/^/  sums: /'
  [ -f $W/runs/$N/rec.json ] && python3 -I -c "import json,sys; d=json.load(open(sys.argv[1])); s=d.get('status') or {}; print('  stream: records', d['records'], ' '.join('%s=%s' % (k, s.get(k)) for k in ('ATTEMPTS','RESERVED','ENQUEUED','CONSUMED','DROP_FULL','DELIVERIES')))" $W/runs/$N/rec.json 2>/dev/null
  grep -h '\]\[error\]' $W/runs/$N/client.log 2>/dev/null | head -3 | cut -c1-200 | sed 's/^/  ERROR: /'
  state
  sleep 3
done
echo "acc pass $PASS done $(date '+%F %T')"
