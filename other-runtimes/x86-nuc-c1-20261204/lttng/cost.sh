#!/bin/bash
# usage: cost.sh <reps>  -> prints ctx,ns per event, one line per run (rotated order)
R=${1:-5}; CPU=2
CTXS="none vtid vpid procname vuid all perf:thread:cycles"
for r in $(seq 1 $R); do
  for c in $(echo $CTXS | tr ' ' '\n' | shuf --random-source=<(yes $r)); do
    S=c1b-$c-$$; lttng create $S --snapshot >/dev/null 2>&1 || lttng create $S >/dev/null
    lttng enable-channel --userspace ch --subbuf-size=4M --num-subbuf=4 --overwrite >/dev/null
    lttng enable-event --userspace -c ch 'c1:*' >/dev/null
    case $c in none) ;; all) lttng add-context --userspace -c ch -t vtid -t vpid -t procname -t vuid -t vgid >/dev/null;;
      *) lttng add-context --userspace -c ch -t $c >/dev/null;; esac
    lttng start >/dev/null
    v=$(taskset -c $CPU ./bench 2000000 0)
    lttng stop >/dev/null; lttng destroy $S >/dev/null
    echo "$r,$c,$v"
  done
  echo "$r,getuid-syscall,$(taskset -c $CPU ./bench 2000000 1)"
  echo "$r,gettid-syscall,$(taskset -c $CPU ./bench 2000000 2)"
done
