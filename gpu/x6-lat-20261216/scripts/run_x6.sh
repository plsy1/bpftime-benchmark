#!/bin/bash
# run_x6.sh PASS REPS [CELL...]: shuffled items of RULES-x6 (cells ropek:tg ropek:pp mmvq:tg).
set -u
cd /home/jetson/src/bpftime-gpu-work/proto/x6
P=$1; R=$2; shift 2; CELLS=${*:-ropek:tg ropek:pp mmvq:tg}
IT=(); for c in $CELLS; do for v in base base-b bpf neut; do IT+=("$c:$v"); done; done
L=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
for it in $(printf '%s\n' "${IT[@]}" | shuf); do
  t=${it%%:*}; r=${it#*:}; wl=${r%%:*}; v=${r#*:}
  f=$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_cur_freq); g=$(cat /sys/devices/platform/bus@0/17000000.gpu/devfreq/17000000.gpu/cur_freq 2>/dev/null)
  [ "$f" = 1728000 ] || { echo "clocks changed ($f): stopping"; exit 4; }
  echo "===== $P $it cpu5=$f gpu=$g"
  case $v in
    base|base-b) flock -o $L bash run_lat_bpf.sh lat_$t $wl $R $P-$v 1 ;;
    bpf) flock -o $L bash run_lat_bpf.sh lat_$t $wl $R $P ;;
    neut) flock -o $L bash run_lat_neut.sh lat_$t $wl $R $P ;;
  esac
  sleep 5
done
echo "pass $P done"
