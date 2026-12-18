#!/bin/bash
# run.sh OUT MODE... : two runs of each mode, SUMMARY lines to OUT
out=$1; shift
for r in 1 2; do
  for m in "$@"; do
    s=$(timeout 30 ./pw "$m" 2>&1 | grep -E "^SUMMARY|->") || true
    echo "run$r $s" | tee -a "$out"
  done
done
