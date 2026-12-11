#!/bin/bash
# passes_acc.sh pre|timed  (RULES-acc.md): the pre-check, or timed passes a1, a2 (chunk A, then chunk B = fsel).
set -u
G=/home/jetson/src/bpftime-gpu-work/proto/acc
L=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
VARS="empty empty-aa empty2 mo1530 mo1531 mo1532 mo1533 mo1534 mo1534-absent"
items() { local I=""; for c in "$@"; do for v in $VARS; do [ $c = srad1 ] && [ $v = mo1532 ] && continue
  for b in p0 s10; do I="$I $c:$v-$b"; done; done; done; echo $I; }
A=$(items hot srad1 fivf csg chg chc pp); B=$(items fsel)
case ${1:?mode} in
  pre) PRE=1 timeout -k 30 7200 flock -o $L bash $G/run_acc.sh pre $A $B > $G/out-pre.log 2>&1; echo "pre rc=$? $(date +%T)" ;;
  timed) for p in a1 a2; do
      timeout -k 30 14400 flock -o $L bash $G/run_acc.sh ${p}A $A >> $G/out-p.log 2>&1; echo "${p}A rc=$? $(date +%T)"
      timeout -k 30 10800 flock -o $L bash $G/run_acc.sh ${p}B $B >> $G/out-p.log 2>&1; echo "${p}B rc=$? $(date +%T)"
    done; echo "acc passes done $(date '+%F %T')" ;;
esac
