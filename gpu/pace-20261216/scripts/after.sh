#!/bin/bash
# after.sh (RULES-pace.md): after the checks: Neutrino drops (5 runs, trace off, the change), then two timed passes on bpftime.
cd "$(dirname "$0")"
for i in 1 2 3 4 5; do echo "== neut fix $i"; GMB=/home/jetson/src/bpftime-gpu-work/builds/pace-fix-wip NOTRACE=NT=1 TAG=d$i bash run_neut.sh tg mmvq 0 8947848 2>&1 | head -2 | cut -c1-200; done
for p in t1 t2; do timeout -k 60 7000 bash run_pt.sh $p 5 > out-$p.log 2>&1; echo "$p rc=$?"; done
