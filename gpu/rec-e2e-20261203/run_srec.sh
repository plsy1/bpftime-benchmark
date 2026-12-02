#!/bin/bash
# run_srec.sh PASS ITEM...   (record streams, 2026-12-03, RULES-srec.md)
# As ../rec/run_rec.sh (its board checks and run_rec1.sh), with this round's
# items. Original header:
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
D=$W/proto/srec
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

echo "srec pass $PASS $STAMP build $B emc $EMC0 order: $ORDER"
clocks_ok || { echo "clocks not fixed: nothing run"; state; exit 3; }
for item in $ORDER; do
  IFS=: read -r cell var size <<< "$item"
  OBJ=; THR=; DR=10000; SZ=16; NOAG=; VX=; SX=; SEG=1024; VCMD=; ST=2300; VT=2200; DRS=4; OT=2400; EXD=$D
  case $cell in
    pp)  ARGS="-p 512 -n 0"; THR=524288 ;;
    tg)  ARGS="-p 0 -n 128"; THR=720896 ;;
  esac
  case $cell:$var in
    tg:chk-t) OBJ=s_g_chk_t; SZ=32 ;;
    tg:chk-w) OBJ=s_g_chk_w; SZ=32 ;;
    pp:chk-t) OBJ=s_p_chk_t; SZ=32 ;;
    pp:chk-w) OBJ=s_p_chk_w; SZ=32 ;;
    *) echo "unknown item $item"; continue ;;
  esac
  VCMD="$LB -m $MODEL -r 5 -o json $ARGS"
  N=srec-$PASS-$STAMP-${item//:/-}
  TENV="BPFTIME_MAP_GPU_THREAD_COUNT=$THR"
  wait_apt
  clocks_ok || { echo "clocks changed: stopping"; state; exit 4; }
  if [ $(( $(memavail_mb) - SEG )) -lt 1024 ]; then
    echo "===== ITEM $item SKIPPED: MemAvailable $(memavail_mb) MiB - segment $SEG MiB < 1024 MiB"; continue
  fi
  echo "===== ITEM $item ($N) start: obj=$OBJ threads=$THR drain_us=$DR sz=$SZ seg=$SEG noagent=$NOAG vx='$VX'"
  state
  t0=$(date +%s)
  GPU_BUILD=$B NO_AGENT=$NOAG SPDLOG_LEVEL=info \
    SRV_ENV="$TENV BPFTIME_SHM_MEMORY_MB=$SEG PT_DRAIN_US=$DR PT_REC_SZ=$SZ $SX" \
    VIC_ENV="$TENV BPFTIME_SHM_MEMORY_MB=$SEG $VX" \
    timeout -k 10 $OT bash $W/proto/rec/run_rec1.sh $N $EXD "./pt_loader_srec bpf/$OBJ.bpf.o $W/runs/$N" "$VCMD" $ST $VT $DRS > $OUT/${item//:/-}.run.txt 2>&1
  rc=$?
  echo "===== ITEM $item rc=$rc wall=$(( $(date +%s) - t0 ))s $(grep -h client_rc $W/runs/$N/meta.txt 2>/dev/null) $(grep -h server_rc $W/runs/$N/meta.txt 2>/dev/null)"
  ln -sfn $W/runs/$N $OUT/run-${item//:/-}
  grep -h '"samples_ts"' $W/runs/$N/client.log 2>/dev/null | sed 's/^/  /'
  grep -h 'Record streams in\|GPU record stream' $W/runs/$N/client.log 2>/dev/null | sort | uniq -c | cut -c1-220 | sed 's/^/  /'
  grep -h '^records ' $W/runs/$N/server.log 2>/dev/null | sed 's/^/  /'
  state
  sleep 3
done
echo "srec pass $PASS done $(date '+%F %T')"
