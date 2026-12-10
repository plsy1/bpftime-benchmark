#!/bin/bash
# passes_s10.sh PASS...  (S10 timed, 2026-12-10; S10_BUILD names builds/<dir>): each pass bounded and under the GPU lock.
G=/home/jetson/src/bpftime-gpu-work/proto/s10
LOCK=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
T="csg:m7 csg:ma7 csg:m10 hot:m7 hot:ma7 hot:m10 ludi:m7 ludi:ma7 ludi:m10 tg:m7 tg:ma7 tg:m10"
E="hot:e7 hot:ea7 hot:e10"
for p in "$@"; do
  case $p in
    g2) timeout -k 30 1800 flock -o $LOCK bash $G/run_s10.sh g2 csg:x7 csg:x10 hot:x7 hot:x10 ludi:x7 ludi:x10 tg:x7 tg:x10 ;;
    pre) PRE=1 timeout -k 30 1800 flock -o $LOCK bash $G/run_s10.sh pre $T $E ;;
    p1|p2) timeout -k 30 4800 flock -o $LOCK bash $G/run_s10.sh $p $T $E ;;
    *) echo "unknown pass $p"; continue ;;
  esac
  echo "pass $p exit $?"
done
