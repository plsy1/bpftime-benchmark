#!/bin/bash
# run_rec.sh PASS ITEM...   (records, 2026-11-28, RULES-rec-current.md)
# One driver for every item of the round, run in an order shuffled per pass
# (seed = PASS), each through run_rec1.sh with the worktree build. Items:
#   p32:<item> pp:<item> tg:<item> ldr:<item>   llama.cpp cells (3.3)
#   k1:<item>:<D16|G8|2S>                        pt_victim counts (3.2)
#   d:<16|gx>:<threads>                          the consumer alone (3.4)
#   p1:<none|rec>                                PTX dumps (P1)
#   p2:<a|b|c>                                   sizing (P2)
#   raw:p32                                      every record of p32 rec (Q9)
# Board state before and after every item; clocks (cpu5, GPU, EMC as at the
# pass start) checked before every item; apt's daily services waited for.
# Usage: timeout -k 30 10800 flock -o <gpu.lock> bash run_rec.sh PASS ITEM...
set -u
W=/home/jetson/src/bpftime-gpu-work
D=$W/proto/rec
B=${REC_BUILD:-/home/jetson/src/bpftime-proto-70f7/build-cuda}
PASS=${1:?pass}; shift
STAMP=$(date +%Y%m%d-%H%M%S)
OUT=$D/out/$PASS-$STAMP
mkdir -p $OUT
exec > >(tee -a "$OUT/driver.log") 2>&1
LB=/home/jetson/src/workloads/llama.cpp/build-ptx87/bin/llama-bench
MODEL=/home/jetson/src/workloads/models/tinyllama-1.1b-chat-v1.0.Q4_K_M.gguf
OVR=$D/ovr
DUMP=$D/dump
ORDER=$(python3 -I -c "import random,sys; it=sorted(sys.argv[2:]); random.Random(sys.argv[1]).shuffle(it); print(' '.join(it))" "$PASS" "$@")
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
wait_apt() {
  local i=0
  while apt_busy && [ $i -lt 240 ]; do [ $i -eq 0 ] && echo "  waiting for apt $(date +%T)"; sleep 10; i=$((i+1)); done
  [ $i -gt 0 ] && echo "  apt wait ended $(date +%T) after $((i*10)) s"
  return 0
}
memavail_mb() { awk '/^MemAvailable:/{print int($2/1024)}' /proc/meminfo; }

echo "rec pass $PASS $STAMP build $B emc $EMC0 order: $ORDER"
clocks_ok || { echo "clocks not fixed: nothing run"; state; exit 3; }
for item in $ORDER; do
  IFS=: read -r cell var size <<< "$item"
  OBJ=; THR=; DR=0; SZ=16; NOAG=; VX=; SX=; SEG=1024; VCMD=; ST=2300; VT=2200; DRS=4; OT=2400; EXD=$D
  case $cell in
    p32) ARGS="-p 32 -n 0"; THR=16384 ;;
    pp)  ARGS="-p 512 -n 0"; THR=524288 ;;
    tg)  ARGS="-p 0 -n 128"; THR=720896 ;;
    ldr) ARGS="-p 0 -n 128"; THR=1 ;;
  esac
  case $cell:$var in
    p32:base) OBJ=empty1_rms; NOAG=1 ;;
    p32:empty) OBJ=empty1_rms ;;
    p32:decl) OBJ=r_decl_288 ;;
    p32:decl-live) OBJ=r_decl_288; DR=10000 ;;
    p32:none|p32:none-aa) OBJ=r_none_288 ;;
    p32:rec) OBJ=r_rec_288 ;;
    p32:rec-live) OBJ=r_rec_288; DR=10000 ;;
    p32:o-nosys|p32:o-word|p32:o-nolock|p32:o-ret) OBJ=r_rec_288; VX="BPFTIME_CUDA_PTX_OVERRIDE_DIR=$OVR/${var#o-}" ;;
    p32:drop1) OBJ=r_drop1 ;;
    p32:drop16) OBJ=r_drop16 ;;
    p32:silent) OBJ=r_rec_288; THR=32 ;;
    p32:none-te) OBJ=r_none_te_288 ;;
    p32:rec-te) OBJ=r_rec_te_288 ;;
    p32:none-w) OBJ=r_none_w_288 ;;
    p32:rec-w) OBJ=r_rec_w_288 ;;
    p32:sz16v128) OBJ=r_sz16v128 ;;
    p32:sz56) OBJ=r_sz56v128; SZ=56 ;;
    p32:sz128) OBJ=r_sz128v128; SZ=128 ;;
    p32:krs-def) OBJ=r_krs; THR=def; DR=10000; SZ=56 ;;
    p32:ex) OBJ=r_drop16; DR=10000 ;;
    p32:ex-1ms) OBJ=r_drop16; DR=1000 ;;
    pp:base) OBJ=empty1_ropek; NOAG=1 ;;
    pp:empty) OBJ=empty1_ropek ;;
    pp:decl) OBJ=p_decl_16; DR=10000 ;;
    pp:none|pp:none-aa) OBJ=p_none_16; DR=10000 ;;
    pp:none-gx) OBJ=p_none_gx; DR=10000; SZ=32 ;;
    pp:rec-ex) OBJ=p_rec_16; DR=10000 ;;
    pp:none-w) OBJ=p_none_w_16; DR=10000 ;;
    pp:rec-w) OBJ=p_rec_w_16; DR=10000 ;;
    pp:rec-gx) OBJ=p_gx; DR=10000; SZ=32 ;;
    pp:krs-def) OBJ=p_krs; THR=def; DR=10000; SZ=56 ;;
    tg:base) OBJ=empty1_mmvq; NOAG=1 ;;
    tg:empty) OBJ=empty1_mmvq ;;
    tg:decl) OBJ=g_decl_16; DR=10000 ;;
    tg:none-w|tg:none-w-aa) OBJ=g_none_w_16; DR=10000 ;;
    tg:rec-w) OBJ=g_rec_w_16; DR=10000 ;;
    tg:none-t) OBJ=g_none_t_16; DR=10000 ;;
    tg:rec-t) OBJ=g_rec_t_16; DR=10000 ;;
    ldr:ldrf|ldr:ldrf-aa) OBJ=l_none_leader ;;
    ldr:ldr) OBJ=l_rec_leader ;;
    ldr:ldr-go) OBJ=l_rec_leader; VX="GGML_CUDA_GRAPH_OPT=1" ;;
    ldr:ldr-dump) OBJ=l_rec_leader; VX="BPFTIME_CUDA_PTX_DUMP_DIR=$DUMP/ldr"; mkdir -p $DUMP/ldr ;;
    ldr:o-nosys|ldr:o-ret) OBJ=l_rec_leader; VX="BPFTIME_CUDA_PTX_OVERRIDE_DIR=$OVR/ldr/${var#o-}" ;;
    k1:*)
      SEG=512; THR=131072; SZ=32; SX="PT_REC_SEQ=1"; ST=400; VT=300; DRS=3; OT=420
      case $size in D16) VCMD="../tools/pt_victim 16 0" ;; G8) VCMD="../tools/pt_victim 0 8" ;; 2S) VCMD="./pt_victim2 2s 256" ;; esac
      case $var in
        k-rec) OBJ=k_rec ;;
        k-live) OBJ=k_rec; DR=1000 ;;
        k-te) OBJ=k_te ;;
        k-w) OBJ=k_w ;;
        k-drop1) OBJ=k_drop1; SX="$SX PT_REC_FIRST=1" ;;
        k-silent) OBJ=k_rec; THR=32 ;;
        k-over) OBJ=k_over; SZ=40 ;;
        k-2s) OBJ=k_2s; THR=512 ;;
        k-2s-dump) OBJ=k_2s; THR=512; VX="BPFTIME_CUDA_PTX_DUMP_DIR=$DUMP/k2s"; mkdir -p $DUMP/k2s ;;
        k-2s-nolock) OBJ=k_2s; THR=512; VX="BPFTIME_CUDA_PTX_OVERRIDE_DIR=$OVR/k2s/nolock" ;;
      esac ;;
    d:*)
      THR=$size; DR=10000; VCMD=; ST=200; DRS=20; OT=180
      case $var in 16) OBJ=d_decl_16 ;; gx) OBJ=d_decl_gx; SZ=32 ;; esac ;;
    p1:*)
      THR=16384; ARGS="-p 32 -n 0"; VX="BPFTIME_CUDA_PTX_DUMP_DIR=$DUMP/$var"; mkdir -p $DUMP/$var
      case $var in none) OBJ=r_none_288 ;; rec) OBJ=r_rec_288 ;; esac ;;
    p2:*)
      SEG=128; VCMD=; ST=60; DRS=2; OT=90
      case $var in a) OBJ=d_decl_16; THR=16384 ;; b) OBJ=p2_array; THR=205600 ;; c) OBJ=d_decl_16; THR=400000 ;; esac ;;
    raw:p32)
      THR=16384; ARGS="-p 32 -n 0"; OBJ=r_rec_288 ;;
    *) echo "unknown item $item"; continue ;;
  esac
  case $cell in p32|pp|tg|ldr|p1|raw) VCMD="$LB -m $MODEL -r 5 -o json $ARGS" ;; esac
  N=rec-$PASS-$STAMP-${item//:/-}
  [ "$cell" = raw ] && SX="$SX PT_REC_RAW=$W/runs/$N.raw"
  [ "$cell" = k1 ] && SX="$SX PT_REC_RAW=$W/runs/$N.raw"
  TENV=; [ "$THR" != def ] && TENV="BPFTIME_MAP_GPU_THREAD_COUNT=$THR"
  wait_apt
  clocks_ok || { echo "clocks changed: stopping"; state; exit 4; }
  if [ -n "$VCMD" ] && [ $(( $(memavail_mb) - SEG )) -lt 1024 ]; then
    echo "===== ITEM $item SKIPPED: MemAvailable $(memavail_mb) MiB - segment $SEG MiB < 1024 MiB"; continue
  fi
  echo "===== ITEM $item ($N) start: obj=$OBJ threads=$THR drain_us=$DR sz=$SZ seg=$SEG noagent=$NOAG vx='$VX' sx='$SX'"
  state
  t0=$(date +%s)
  GPU_BUILD=$B NO_AGENT=$NOAG SPDLOG_LEVEL=info \
    SRV_ENV="$TENV BPFTIME_SHM_MEMORY_MB=$SEG PT_DRAIN_US=$DR PT_REC_SZ=$SZ $SX" \
    VIC_ENV="$TENV BPFTIME_SHM_MEMORY_MB=$SEG $VX" \
    timeout -k 10 $OT bash $D/run_rec1.sh $N $EXD "./pt_loader_rec bpf/$OBJ.bpf.o $W/runs/$N" "$VCMD" $ST $VT $DRS > $OUT/${item//:/-}.run.txt 2>&1
  rc=$?
  echo "===== ITEM $item rc=$rc wall=$(( $(date +%s) - t0 ))s $(grep -h client_rc $W/runs/$N/meta.txt 2>/dev/null) $(grep -h server_rc $W/runs/$N/meta.txt 2>/dev/null) overrides=$(grep -c 'PTX override' $W/runs/$N/client.log 2>/dev/null) clamped=$(grep -c 'Clamped GPU ringbuf' $W/runs/$N/server.log 2>/dev/null)"
  ln -sfn $W/runs/$N $OUT/run-${item//:/-}
  grep -h '"samples_ts"' $W/runs/$N/client.log 2>/dev/null | sed 's/^/  /'
  grep -h '^records ' $W/runs/$N/server.log 2>/dev/null | sed 's/^/  /'
  grep -h 'GPU dropped' $W/runs/$N/server.log 2>/dev/null | tail -1 | cut -c1-220 | sed 's/^/  /'
  state
  sleep 3
done
echo "rec pass $PASS done $(date '+%F %T')"
