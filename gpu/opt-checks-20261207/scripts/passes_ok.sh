#!/bin/bash
# passes_ok.sh (RULES-ok.md): the pre-check, then l1, t1, l2, t2.
set -u
cd "$(dirname "$0")"
LOCK=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
L="base empty empty-aa empty2 mo1530 mo1530l o1530l-reg mo1531 o1531-nogate o1531-cgate o1531-sm o1531-one mo1531k o1531k-sm mo1533 o1533-crow o1533-weak mo1534-absent o1534-weak o1534-inl o1534-inlsm"
LI=$(for i in $L; do printf 'ludi:%s ' $i; done)
TI="$(for i in $L; do printf 'tg:%s ' $i; done) tg:oe-jit"
for p in "$@"; do
  case $p in
    pre) PRE=1 timeout -k 30 3600 flock -o $LOCK bash run_ok.sh pre $LI $TI ;;
    l*) timeout -k 30 4800 flock -o $LOCK bash run_ok.sh $p $LI ;;
    t*) timeout -k 30 3600 flock -o $LOCK bash run_ok.sh $p $TI ;;
  esac
  echo "pass $p exit $?"
done
