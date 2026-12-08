#!/bin/bash
# passes_ok2.sh (RULES-ok2.md): the pre-check, then l1, t1, f1, l2, t2, f2 as given.
set -u
cd "$(dirname "$0")"
LOCK=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
L="empty empty-aa mo1531 o1531-one mo1531k mo1531k-aa o1531k-one"
LI=$(for i in $L; do printf 'ludi:%s ' $i; done)
TI=$(for i in $L; do printf 'tg:%s ' $i; done)
FI="fsel:empty fsel:empty-aa fsel:mo1532 fsel:o1532-nolk"
for p in "$@"; do
  case $p in
    pre) PRE=1 timeout -k 30 3600 flock -o $LOCK bash run_ok2.sh pre $LI $TI
         echo "pass pre (ludi, tg) exit $?"
         PRE=1 timeout -k 30 3600 flock -o $LOCK bash run_k9.sh pre $FI ;;
    l*) timeout -k 30 3600 flock -o $LOCK bash run_ok2.sh $p $LI ;;
    t*) timeout -k 30 2400 flock -o $LOCK bash run_ok2.sh $p $TI ;;
    f*) REPS=5 timeout -k 30 4800 flock -o $LOCK bash run_k9.sh $p $FI ;;
  esac
  echo "pass $p exit $?"
done
