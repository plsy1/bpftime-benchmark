#!/bin/bash
# passes_gd.sh PASS...  (G1/G2, 2026-12-07): each pass bounded and under the GPU lock.
G=/home/jetson/src/bpftime-gpu-work/proto/gdiag
LOCK=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
T="fsel:empty fsel:empty-aa fsel:mo1532 fsel:mo1532-hold"
for p in "$@"; do
  case $p in
    pre) PRE=1 timeout -k 30 1200 flock -o $LOCK bash $G/run_gd.sh pre $T ;;
    g1) REPS=2 timeout -k 30 1800 flock -o $LOCK bash $G/run_gd.sh g1 hot:mo1534+d hot:mo1534-pp+d hot:mo1531+d csg:mo1534+d csg:mo1534-pp+d csg:mo1531+d ;;
    g2) REPS=1 timeout -k 30 900 flock -o $LOCK bash $G/run_gd.sh g2 fsel:mo1532+d fsel:mo1532-hold+d ;;
    t1|t2) REPS=5 timeout -k 30 5400 flock -o $LOCK bash $G/run_gd.sh $p $T ;;
    *) echo "unknown pass $p"; continue ;;
  esac
  echo "pass $p exit $?"
done
