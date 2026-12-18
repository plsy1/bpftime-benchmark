#!/bin/bash
# run_ng.sh PASS REPS [rev] (RULES-ng.md): NVBit block_sched variants and delivery periods
set -u
H=/home/jetson/src/bpftime-gpu-work/proto/ng; MW=/home/jetson/src/bpftime-gpu-work/proto/mw; P=$1; REPS=$2
clk() { [ "$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_cur_freq)" = 1728000 ] && [ "$(cat /sys/class/devfreq/17000000.gpu/cur_freq)" = 1020000000 ]; }
clk || { echo "clocks not fixed"; exit 3; }
X="BSX_MIN_ENTRIES=16777216 BSX_MAX_MB=1024"
U=""; for c in hot ludi; do for v in gm gmr0; do for r in $(seq 1 $REPS); do U="$U $c:$v#$r"; done; done; done
[ "${3:-}" = rev ] && U=$(echo $U | tr ' ' '\n' | tac | tr '\n' ' ')
echo "pass $P $(date '+%F %T') units $(echo $U | wc -w)"
for u in $U; do
  it=${u%#*}; r=${u#*#}; c=${it%:*}; v=${it#*:}; TAG=h$P-nv-$c-bsx-$v-$r
  clk || { echo "clocks changed: stop"; exit 4; }
  case $v in gmr0) m=gm; E="$X BSX_EXIT_FN=bsx_exit_gmr0" ;; ns|orig) m=$v; E= ;; gmc) m=gm; E="$X BSX_EXIT_FN=bsx_exit_gmc" ;; gm) m=gm; E="$X" ;; gmP20) m=gm; E="$X BPFTIME_GPU_REC_PERIOD_MS=20" ;; gmP50) m=gm; E="$X BPFTIME_GPU_REC_PERIOD_MS=50" ;; esac
  cd $MW; line=$(EXTRA="$E" TMO=900 ./nv_one.sh $c bsx $m $TAG)
  val=$(echo "$line" | grep -oE 'region_ms=[0-9.]+' | cut -d= -f2); rc=$(echo "$line" | grep -oE ' rc=[0-9]+' | head -1 | cut -d= -f2)
  passes=$(grep -oE '[0-9]+ passes' $MW/out/$TAG.log 2>/dev/null | tail -1 | cut -d' ' -f1)
  printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\n' "$P" "$c" "$v" "$r" "$rc" "$val" "${passes:-}" >> $H/out/ng2.tsv
  echo "$line passes=${passes:-}" | cut -c1-400
done
echo "pass $P done $(date '+%F %T')"
