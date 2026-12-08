#!/bin/bash
# passes_k10.sh (RULES-k10.md): the pre-check, then f1, f2 as given.
set -u
cd "$(dirname "$0")"
LOCK=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
FI="fsel:empty fsel:empty-aa fsel:mo1532 fsel:o1532-faithful fsel:o1532-inl fsel:o1532-nolk"
for p in "$@"; do
  case $p in
    pre) PRE=1 timeout -k 30 1200 flock -o $LOCK bash run_k10.sh pre $FI ;;
    f*) REPS=5 timeout -k 30 5400 flock -o $LOCK bash run_k10.sh $p $FI ;;
  esac
  echo "pass $p exit $?"
done
