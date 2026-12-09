#!/bin/bash
# passes_s8t.sh PASS...  (S8 timed, 2026-12-10): each pass bounded and under the GPU lock.
G=/home/jetson/src/bpftime-gpu-work/proto/s8
LOCK=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
T="csg:m7 csg:ma7 csg:m8 hot:m7 hot:ma7 hot:m8 ludi:m7 ludi:ma7 ludi:m8 tg:m7 tg:ma7 tg:m8"
for p in "$@"; do
  case $p in
    g2) timeout -k 30 1800 flock -o $LOCK bash $G/run_s8t.sh g2 csg:x7 csg:x8 hot:x7 hot:x8 ludi:x7 ludi:x8 tg:x7 tg:x8 ;;
    pre) PRE=1 timeout -k 30 1800 flock -o $LOCK bash $G/run_s8t.sh pre $T ;;
    p1|p2) timeout -k 30 3600 flock -o $LOCK bash $G/run_s8t.sh $p $T ;;
    c1|c2) timeout -k 30 1200 flock -o $LOCK bash $G/run_s8t.sh $p hot:e7 hot:ea7 hot:e8 ;;
    *) echo "unknown pass $p"; continue ;;
  esac
  echo "pass $p exit $?"
done
