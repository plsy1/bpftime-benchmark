#!/bin/bash
# run_supp.sh PASS REPS [rev] (RULES-fin.md addendum 2): NVBit block_sched gm vs gmw at the same size.
set -u
H=/home/jetson/src/bpftime-gpu-work/proto/fin; MW=/home/jetson/src/bpftime-gpu-work/proto/mw; P=$1; REPS=$2
clk() { [ "$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_cur_freq)" = 1728000 ] && [ "$(cat /sys/class/devfreq/17000000.gpu/cur_freq)" = 1020000000 ]; }
clk || { echo "clocks not fixed"; exit 3; }
X="BSX_MIN_ENTRIES=16777216 BSX_MAX_MB=1024"
U=""; for c in hot ludi fivf bp tgm; do for v in gm gmwL; do for r in $(seq 1 $REPS); do U="$U $c:$v#$r"; done; done; done
[ "${3:-}" = rev ] && U=$(echo $U | tr ' ' '\n' | tac | tr '\n' ' ')
echo "pass $P $(date '+%F %T') units $(echo $U | wc -w)"
for u in $U; do
  it=${u%#*}; r=${u#*#}; c=${it%:*}; v=${it#*:}; m=$v; [ $v = gmwL ] && m=gmw; TAG=f$P-nv-$c-bsx-$v-$r
  clk || { echo "clocks changed: stop"; exit 4; }
  cd $MW; line=$(EXTRA="$X" TMO=900 ./nv_one.sh $c bsx $m $TAG); kind=region; val=
  [ $c = tgm ] && { kind=ts; val=$(grep -o '"avg_ts": [0-9.]*' $MW/out/$TAG.stdout | cut -d' ' -f2); }
  [ $c = bp ] && { kind=wall; val=$(echo "$line" | grep -oE 'wall=[0-9.]+' | cut -d= -f2); }
  [ -z "$val" ] && val=$(echo "$line" | grep -oE 'region_ms=[0-9.]+' | cut -d= -f2)
  rc=$(echo "$line" | grep -oE ' rc=[0-9]+' | head -1 | cut -d= -f2)
  printf '%s\tnv\t%s\tbsx\t%s\t%s\t%s\t%s\t%s\n' "$P" "$c" "$v" "$r" "$rc" "$kind" "$val" >> $H/out/fin.tsv
  echo "$line" | cut -c1-400
done
echo "pass $P done $(date '+%F %T')"
