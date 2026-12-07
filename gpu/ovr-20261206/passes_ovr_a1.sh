#!/bin/bash
# passes_ovr_a1.sh: RULES-ovr.md addendum 1 - pre-check of o1533-dirfix, then passes a1, b1, a2, b2.
L=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
cd /home/jetson/src/bpftime-gpu-work/proto/mbench
PRE=1 timeout -k 30 600 flock -o $L bash run_ovr.sh apre ludi:o1533-dirfix tg:o1533-dirfix
P=$(ls -d out/ovr-apre-* | tail -1)/driver.log
[ "$(grep -c ' VALID' $P)" = 2 ] && [ "$(grep -cE 'rc=0 ' $P)" = 2 ] || { echo "PRE-CHECK FAILED"; exit 1; }
echo "PRE-CHECK OK"
LU=(ludi:empty ludi:empty-aa ludi:o1531-nop ludi:o1533-dirfix ludi:o1533-dir ludi:mo1533)
TU=(tg:empty tg:empty-aa tg:o1531-nogate tg:mo1531 tg:o1533-dirfix tg:o1533-dir tg:mo1533)
for p in a1 b1 a2 b2; do
  case $p in a*) timeout -k 30 1800 flock -o $L bash run_ovr.sh $p "${LU[@]}" ;; b*) timeout -k 30 1500 flock -o $L bash run_ovr.sh $p "${TU[@]}" ;; esac
  echo "PASS $p exit $?"
done
echo "ALL PASSES DONE $(date '+%F %T')"
