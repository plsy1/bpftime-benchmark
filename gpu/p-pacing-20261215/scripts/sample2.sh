#!/bin/bash
# sample2.sh OUT: per-thread CPU ticks and context switches of llama-bench every 0.5 s.
OUT=$1; : > $OUT
for i in $(seq 1 120); do
  P=$(pgrep -x llama-bench | head -1)
  if [ -n "$P" ]; then
    for t in /proc/$P/task/*; do
      echo "$(date +%s.%N) $(basename $t) $(cat $t/comm 2>/dev/null | tr ' ' _) $(awk '{print $14, $15}' $t/stat 2>/dev/null) $(awk '/^voluntary_ctxt/{v=$2} /^nonvoluntary_ctxt/{n=$2} END{print v, n}' $t/status 2>/dev/null)" >> $OUT
    done
  fi
  sleep 0.5
done
