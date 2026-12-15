#!/bin/bash
# run_y.sh PASS [CELL...]: shuffled timed items of RULES-x7 (CELL = tool:kernel:wl).
set -u
cd /home/jetson/src/bpftime-gpu-work/proto/x7
P=$1; shift
CELLS=${*:-tensorop:mmq14:pp gmem_bytes:ropeh:tg gmem_bytes:mmq14:pp program_progress:ropeh:tg dmat:ropeh:tg}
IT=(base:x:tg:base base:x:tg:base-b base:x:pp:base base:x:pp:base-b)
for c in $CELLS; do IT+=("$c:stock" "$c:port"); done
L=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
for it in $(printf '%s\n' "${IT[@]}" | shuf); do
  IFS=: read t k wl v <<< "$it"
  f=$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_cur_freq)
  [ "$f" = 1728000 ] || { echo "clocks changed ($f): stopping"; exit 4; }
  echo "===== $P $it cpu5=$f"
  case $v in base|base-b) flock -o $L bash run_one.sh base $v x $wl 5 $P 0 ;;
    *) flock -o $L bash run_one.sh $t $v $k $wl 5 $P 0 ;; esac
  sleep 5
done
echo "pass $P done"
