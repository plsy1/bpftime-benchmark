#!/bin/bash
# run_pwn2.sh PASS (RULES-pwn.md addendum): NVBit bsx (gm) and bpftime kernelretsnoop port, before
# and after the pre-waits, 3 runs each per pass, interleaved; the order flips on pass 2.
set -u
cd /home/jetson/src/bpftime-gpu-work/proto/mw
W=/home/jetson/src/bpftime-gpu-work
[ "$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_cur_freq)" = 1728000 ] || { echo clocks; exit 3; }
V="before after"; [ "$1" = 2 ] && V="after before"
for c in hot bp fivf ludi; do for r in 1 2 3; do for v in $V; do
  T=pwq$1-nv-$c-$v-$r
  case $v in before) NVTV=$W/proto/pwn/nvbit-before ;; after) NVTV= ;; esac
  line=$(NVT=$NVTV EXTRA="BSX_MIN_ENTRIES=16777216 BSX_MAX_MB=1024" TMO=600 ./nv_one.sh $c bsx gm $T 2>&1 | tail -1)
  j=$(python3 -I -c 'import json,sys
try:
  d=json.load(open(sys.argv[1])); print("records",d["records"],"drops",d["drops"],"attempts",d["attempts"])
except Exception as e: print("nojson",e)' out/$T.json)
  echo "$T $(echo $line | grep -o 'rc=[0-9]* wall=[0-9.]*s region_ms=[0-9.]*') $j"
done; done; done
for c in hot bp fivf ludi; do for r in 1 2 3; do for v in $V; do
  T=pwq$1-bt-$c-$v-$r
  case $v in before) GB=$W/builds/so-wip ;; after) GB=$W/builds/pw-wip ;; esac
  line=$(GPU_BUILD=$GB TMO=600 ./bpf_one.sh $c krs-port $T 2>&1 | tail -1)
  j=$(python3 -I -c 'import json,sys
try:
  s=json.load(open(sys.argv[1]))["status"]; print("records",s["CONSUMED"],"drops",s["DROP_FULL"],"attempts",s["ATTEMPTS"])
except Exception as e: print("nojson",e)' out/$T.run/rec.json)
  echo "$T $(echo $line | grep -o 'rc=[0-9]* wall=[0-9.]*s region_ms=[0-9.]*') $j"
done; done; done
