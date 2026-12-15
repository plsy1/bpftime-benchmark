#!/bin/bash
# run_all.sh: X5 on the fixed build: C2-C4 (run_x5f.sh), C5 (two timed passes), C6 (Neutrino).
set -u
G=/home/jetson/src/bpftime-gpu-work/proto/x5
L=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
cd $G
timeout -k 60 12000 bash run_x5f.sh > out-x5f.log 2>&1; echo "checks rc=$?"
IT=(); for c in ludi tg; do for b in x5f p1 p1b; do IT+=("$c:mo1533-$b"); done; done
for p in t1 t2; do XDG_CACHE_HOME=$G/xdg-t timeout -k 60 7200 flock -o $L bash run_cum_r1.sh $p "${IT[@]}" > out-$p.log 2>&1; echo "$p rc=$?"; done
(cd c6 && bash run_c6.sh count_hash > out-c6.log 2>&1; echo "c6 rc=$?")
