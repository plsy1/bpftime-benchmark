#!/bin/bash
# passes_s8.sh PASS...  (S8 D1, 2026-12-10): each pass bounded and under the GPU lock.
G=/home/jetson/src/bpftime-gpu-work/proto/s8
LOCK=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
for p in "$@"; do
  case $p in
    dump) DUMP=1 PRE=1 timeout -k 30 900 flock -o $LOCK bash $G/run_s8.sh dump csg:mo1534+w ;;
    d1w) REPS=1 timeout -k 30 1800 flock -o $LOCK bash $G/run_s8.sh d1w hot:mo1534+w csg:mo1534+w ;;
    d1g) REPS=2 timeout -k 30 2400 flock -o $LOCK bash $G/run_s8.sh d1g hot:mo1534+g csg:mo1534+g ;;
    d1g2) REPS=2 timeout -k 30 1200 flock -o $LOCK bash $G/run_s8.sh d1g2 hot:mo1534+g ;;
    d2) REPS=1 timeout -k 30 1800 flock -o $LOCK bash $G/run_s8.sh d2 tg:mo1534+w csg:mo1534+w ludi:mo1534+w ;;
    *) echo "unknown pass $p"; continue ;;
  esac
  echo "pass $p exit $?"
done
