#!/bin/bash
# run_hd.sh (RULES-hd.md): hotspot delivery, bpftime vs Neutrino, with and without nsys, pass trace on.
set -u
H=/home/jetson/src/bpftime-gpu-work/proto/hd; cd /home/jetson/src/bpftime-gpu-work/proto/mw
W=/home/jetson/src/bpftime-gpu-work
[ "$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_cur_freq)" = 1728000 ] || { echo clocks; exit 3; }
for m in nsys plain; do
  T=hd-bt-$m
  NS=; [ $m = nsys ] && NS=$H/bt-nsys
  NSYS_OUT=$NS VXTRA="BPFTIME_GPU_REC_TRACE=$H/bt-$m.trace" GPU_BUILD=$W/builds/pw-wip TMO=900 ./bpf_one.sh hot krs-port $T 2>&1 | tail -1
  python3 -I -c 'import json,sys
s=json.load(open(sys.argv[1]))["status"]; print("bt",sys.argv[2],"records",s["CONSUMED"],"drops",s["DROP_FULL"])' out/$T.run/rec.json $m 2>&1
  T=hd-ne-$m
  WR=; [ $m = nsys ] && WR="/usr/local/bin/nsys profile -t cuda -s none --cpuctxsw=none -f true -o $H/ne-nsys"
  BPFTIME_GPU_REC_TRACE=$H/ne-$m.trace NO=$W/proto/neut-pw WRAP="$WR" KEEP=1 TMO=900 ./neu_one.sh hot block_sched port $T 2>&1 | tail -1
  cat out/$T/gpumaps.json 2>/dev/null | head -c 600; echo
done
