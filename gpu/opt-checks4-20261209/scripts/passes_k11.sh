#!/bin/bash
# passes_k11.sh (RULES-k11.md, amendment A1): the pre-check, then f1, f2 as given.
set -u
cd "$(dirname "$0")"
LOCK=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
FI="fsel:empty fsel:empty-aa fsel:mo1532 fsel:o1532-faithful fsel:o1532-r48 fsel:o1532-nowarn fsel:o1532-nohost fsel:o1532-bare"
# RULES-k11.md A4 guard: CPU ticks (utime+stime) of the three root processes left by n1
ticks() { for q in 2311724 2311730 2311734; do [ -r /proc/$q/stat ] && awk '{printf "%s:%d ", $1, $14+$15}' /proc/$q/stat; done; echo; }
for p in "$@"; do
  echo "pass $p root-orphan ticks before: $(ticks) $(date '+%F %T')"
  case $p in
    pre) PRE=1 timeout -k 30 1800 flock -o $LOCK bash run_k11.sh pre $FI ;;
    f*) REPS=5 timeout -k 30 7200 flock -o $LOCK bash run_k11.sh $p $FI ;;
  esac
  echo "pass $p exit $?"
  echo "pass $p root-orphan ticks after: $(ticks) $(date '+%F %T')"
done
