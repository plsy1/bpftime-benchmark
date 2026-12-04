#!/bin/bash
# Rotated price measurements for candidate 1. Usage: runner.sh <rounds> <out.csv>
# Run under the measure lock with CPUs 2 and 4 pinned (see run-all.sh).
set -u
R=$1; OUT=$2
RUNSC=/tmp/claude-1000/-home-y-src/8ed65bbb-2405-45b6-a329-69008d14bf3d/scratchpad/gvisor-dl/x/runsc
DRRUN=/tmp/claude-1000/-home-y-src/8ed65bbb-2405-45b6-a329-69008d14bf3d/scratchpad/dr-dl/x/DynamoRIO-Linux-11.3.0-1/bin64/drrun
n_of() { case $1 in getpid|gettid|getuid) echo 1000000;; pvr8) echo 1000000;; clock) echo 10000000;; getcpu|leaf) echo 50000000;; esac; }
CONFIGS="$(for m in getpid gettid getuid pvr8 clock getcpu leaf; do echo native:$m; done)
$(for m in getpid gettid getuid clock getcpu leaf; do echo gvisor:$m; done)
$(for m in getpid getuid clock getcpu leaf; do echo dr:$m; done)
$(for c in none vtid vpid procname vuid all; do echo lttng:$c; done)
uftrace:plain
uftrace:record
uftrace:record-arg"
run1() {
  local sys=${1%%:*} m=${1##*:} n
  case $sys in
  native) taskset -c 2 ./pricebench $m $(n_of $m);;
  gvisor) n=$(n_of $m); case $m in getpid|gettid|getuid|getcpu) n=200000;; esac
          sudo -n taskset -c 2,4 $RUNSC --network=none do ./pricebench-static $m $n 2>/dev/null | tail -1;;
  dr)     n=$(n_of $m); case $m in getcpu|leaf) n=5000000;; esac
          taskset -c 2 $DRRUN -- ./pricebench $m $n 2>/dev/null | tail -1;;
  lttng)  local S=c1r-$m-$$
          lttng create $S --snapshot >/dev/null
          lttng enable-channel -u ch --subbuf-size=4M --num-subbuf=4 --overwrite >/dev/null
          lttng enable-event -u -c ch 'c1:*' >/dev/null
          case $m in none) ;; all) lttng add-context -u -c ch -t vtid -t vpid -t procname -t vuid -t vgid >/dev/null;;
                     *) lttng add-context -u -c ch -t $m >/dev/null;; esac
          lttng start >/dev/null
          taskset -c 2 ./lt 2000000
          lttng stop >/dev/null; lttng destroy $S >/dev/null;;
  uftrace) local D=/tmp/c1uft.$$
          case $m in plain) taskset -c 2 ./uft 1000000;;
                     record) taskset -c 2 uftrace record -d $D --no-pager ./uft 1000000 2>/dev/null | tail -1;;
                     record-arg) taskset -c 2 uftrace record -d $D -A f@arg1/s ./uft 1000000 2>/dev/null | tail -1;; esac
          rm -rf $D;;
  esac
}
echo "round,config,ns" > $OUT
for r in $(seq 1 $R); do
  # frequency check: cycles on CPU 2 over a busy run
  f=$(sudo -n perf stat -x, -e cycles,cpu-clock -C 2 -- taskset -c 2 ./pricebench leaf 200000000 2>&1 >/dev/null | awk -F, '/cycles/{c=$1} /cpu-clock/{t=$1} END{printf "%.3f", c/(t*1e6)}')
  echo "$r,freq-ghz-cpu2,$f" >> $OUT
  for c in $(echo "$CONFIGS" | shuf --random-source=<(yes "seed$r")); do
    v=$(run1 $c); echo "$r,$c,$v" >> $OUT
  done
  echo "round $r done $(date +%T)" >&2
done
