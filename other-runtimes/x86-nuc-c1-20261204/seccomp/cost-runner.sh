#!/bin/bash
# Rotated cost rounds on CPU 2 for the three libidc modes. Usage: cost-runner.sh <rounds> <out.csv>
R=$1; OUT=$2; echo "round,config,ns" > $OUT
CFG="$(for m in 0 1 2; do for w in query:20000000 getppid:2000000 setname:200000 setresuid:200000 fork:3000; do echo m$m:$w; done; done)"
for r in $(seq 1 $R); do
  for c in $(echo "$CFG" | shuf --random-source=<(yes "cost$r")); do
    m=${c%%:*}; rest=${c#*:}; w=${rest%%:*}; n=${rest##*:}
    v=$(IDC_MODE=${m#m} taskset -c 2 ./cost $w $n); echo "$r,$m:$w,$v" >> $OUT
  done
  echo "cost round $r $(date +%T)" >&2
done
