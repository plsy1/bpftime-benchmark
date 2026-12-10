#!/bin/bash
# passes_cum.sh pre|timed  (RULES-cum.md): the pre-check alone, or the timed passes p1 then p2.
set -u
G=/home/jetson/src/bpftime-gpu-work/proto/cum
LOCK=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
IT=(); for c in ludi tg; do for b in p0 s10; do for v in empty empty-aa empty2 mo1530 mo1531 mo1532 mo1533 mo1534-absent mo1530l; do IT+=("$c:$v-$b"); done; done; done
case ${1:?pre|timed} in
  pre) PRE=1 timeout -k 30 2400 flock -o $LOCK bash $G/run_cum.sh pre "${IT[@]}" > $G/out-pre.log 2>&1; echo "pre rc=$?" ;;
  timed) for p in p1 p2; do timeout -k 30 5400 flock -o $LOCK bash $G/run_cum.sh $p "${IT[@]}" >> $G/out-p.log 2>&1; echo "$p rc=$?"; done ;;
esac
