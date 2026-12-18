#!/bin/bash
# run_pwn.sh PASS (RULES-pwn.md): Neutrino block_sched on gpu-maps, before (neut) and after
# (neut-pw, the pre-wait wrappers), 3 runs of each per pass, interleaved; order flips on pass 2.
set -u
cd /home/jetson/src/bpftime-gpu-work/proto/mw
P=/home/jetson/src/bpftime-gpu-work/proto
[ "$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_cur_freq)" = 1728000 ] || { echo clocks; exit 3; }
V="before after"; [ "$1" = 2 ] && V="after before"
for c in hot bp fivf ludi tgm; do for r in 1 2 3; do for v in $V; do
  case $v in before) NOV=$P/neut ;; after) NOV=$P/neut-pw ;; esac
  T=pwn$1-$c-$v-$r
  line=$(NO=$NOV TMO=900 ./neu_one.sh $c block_sched port $T 2>&1 | tail -1)
  j=$(python3 -I -c 'import json,sys
try:
  d=json.load(open(sys.argv[1]))
  print("records",d["records"],"drops",d["drops"],"pw",d.get("prewait_stream","-"),d.get("prewait_context","-"),d.get("prewait_async","-"))
except Exception as e: print("nojson",e)' out/$T/gpumaps.json)
  ts=$(grep -o '"avg_ts": [0-9.]*' out/$T/client.log | tail -1)
  echo "$T $(echo $line | grep -o 'rc=[0-9]* wall=[0-9.]*s region_ms=[0-9.]*') $j $ts"
done; done; done
