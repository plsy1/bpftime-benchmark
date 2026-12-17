#!/bin/bash
# passes_sh.sh (RULES-sh.md): timed passes s1, s2
L=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
cd /home/jetson/src/bpftime-gpu-work/proto/wa
for p in s1 s2; do
  timeout -k 30 3600 flock -o $L bash run_wl.sh $p tg:base tg:lat~same tg:lat~persm tg:lat~one pp:base pp:lat~same pp:lat~persm pp:lat~one > out-$p-sl.log 2>&1; echo "$p wl rc=$?"
  timeout -k 30 3600 flock -o $L bash run_wa.sh $p ludi:empty ludi:o1531-same ludi:o1531-persm ludi:o1531-one ludi:o1531k-same ludi:o1531k-persm ludi:o1531k-one tg:empty tg:o1531-same tg:o1531-persm tg:o1531-one tg:o1531k-same tg:o1531k-persm tg:o1531k-one > out-$p-sa.log 2>&1; echo "$p wa rc=$?"
done
