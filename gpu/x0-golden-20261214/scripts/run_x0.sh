#!/bin/bash
# run_x0.sh: X0 golden capture (RULES-x0.md), sequential, each part under the GPU lock.
set -u
G=/home/jetson/src/bpftime-gpu-work/proto/x0
L=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
cd $G
for B in b2 b2r; do
  rm -rf $G/xdg-$B; mkdir -p $G/xdg-$B
  XDG_CACHE_HOME=$G/xdg-$B timeout -k 30 3600 bash dumps.sh $B > out-dumps-$B.log 2>&1; echo "dumps $B rc=$?"
done
XDG_CACHE_HOME=$G/xdg-rec timeout -k 30 2400 flock -o $L bash run_x0rec.sh x0rec 1 tg:port-ropek pp:port-ropek tg:port-mmvq > out-rec.log 2>&1; echo "rec rc=$?"
