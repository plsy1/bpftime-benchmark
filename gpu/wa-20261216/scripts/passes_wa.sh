#!/bin/bash
# passes_wa.sh (RULES-wa.md + addendum 1): timed passes w1, w2 of both cells
L=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
cd /home/jetson/src/bpftime-gpu-work/proto/wa
for p in w1 w2; do
  timeout -k 30 3600 flock -o $L bash run_wl.sh $p tg:base tg:base-aa tg:lat tg:lat~same tg:lat~grp tg:carryonly pp:base pp:base-aa pp:lat pp:lat~same pp:lat~grp pp:carryonly > out-$p-wl.log 2>&1; echo "$p wl rc=$?"
  timeout -k 30 3000 flock -o $L bash run_wa.sh $p ludi:empty ludi:empty-aa ludi:mo1531k ludi:o1531k-same ludi:o1531k-grp tg:empty tg:empty-aa tg:mo1531k tg:o1531k-same tg:o1531k-grp > out-$p-wa.log 2>&1; echo "$p wa rc=$?"
done
