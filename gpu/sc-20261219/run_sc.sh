#!/bin/bash
# run_sc.sh PASS (RULES-sc.md): sb old/new at S 16, 32, 288 under nsys, then hotspot on bpftime
# (pw-wip / sc-wip) and Neutrino (gm-pre-sc / gm-dev), 3 runs each; order reversed on pass 2.
set -u
H=/home/jetson/src/bpftime-gpu-work/proto/sc; W=/home/jetson/src/bpftime-gpu-work; cd $H; mkdir -p out
L=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
[ "$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_cur_freq)" = 1728000 ] || { echo clocks; exit 3; }
V="old new"; [ "$1" = 2 ] && V="new old"
for c in 16:105000:152 32:105000:152 288:105000:38; do IFS=: read S R N <<< "$c"; for v in $V; do T=p$1-sb-s$S-$v
  SB_PAUSE_US=8000 timeout -k 10 300 flock -o $L /usr/local/bin/nsys profile -t cuda -s none --cpuctxsw=none -f true -o out/$T ./sb-$v $S $R $N none > out/$T.txt 2>&1
  sc=$(/usr/local/bin/nsys stats -q -r cuda_gpu_kern_sum -f csv out/$T.nsys-rep 2>/dev/null | grep rec_scan | awk -F, '{print $2, $3}')
  echo "$T $(grep '^SB' out/$T.txt | grep -o 'written [0-9]* delivered [0-9]* drops [0-9]*') scan_ns_instances $sc"
done; done
cd $W/proto/mw
for r in 1 2 3; do for v in $V; do
  case $v in old) GB=$W/builds/pw-wip; GM=$W/builds/gm-pre-sc ;; new) GB=$W/builds/sc-wip; GM=$W/builds/gm-dev ;; esac
  T=scp$1-bt-$v-$r
  echo "$(GPU_BUILD=$GB TMO=600 ./bpf_one.sh hot krs-port $T 2>&1 | tail -1 | grep -o '^[^ ]* rc=[0-9]* wall=[0-9.]*s region_ms=[0-9.]*') $(python3 -I -c 'import json,sys
s=json.load(open(sys.argv[1]))["status"]; print("records",s["CONSUMED"],"drops",s["DROP_FULL"])' out/$T.run/rec.json 2>&1)"
  T=scp$1-ne-$v-$r
  echo "$(GMB=$GM NO=$W/proto/neut-pw TMO=600 ./neu_one.sh hot block_sched port $T 2>&1 | tail -1 | grep -o '^[^ ]* rc=[0-9]* wall=[0-9.]*s region_ms=[0-9.]*') $(grep -o '"consumed": [0-9]*, "drops": [0-9]*' out/$T/gpumaps.json)"
done; done
