#!/bin/bash
# run_sb.sh PASS (RULES-sb.md): 8 cells under nsys, the pass trace on; order reversed on pass 2
set -u
cd /home/jetson/src/bpftime-gpu-work/proto/sb; mkdir -p out
[ "$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_cur_freq)" = 1728000 ] || { echo clocks; exit 3; }
C="32:105000:152:none 16:158000:101:none 16:105000:152:none 32:158000:101:none 32:105000:152:full 16:158000:101:full 16:105000:152:full 32:158000:101:full"
[ "$1" = 2 ] && C=$(echo $C | tr ' ' '\n' | tac | tr '\n' ' ')
for c in $C; do IFS=: read S R L LD <<< "$c"; T=p$1-s$S-r$R-$LD
  SB_PAUSE_US=8000 BPFTIME_GPU_REC_TRACE=$PWD/out/$T.trace timeout -k 10 300 /usr/local/bin/nsys profile -t cuda -s none --cpuctxsw=none -f true -o out/$T ./sb $S $R $L $LD > out/$T.txt 2>&1
  echo "$T rc=$? $(grep '^SB' out/$T.txt | cut -c1-200)"
done
