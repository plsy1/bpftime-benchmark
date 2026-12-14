#!/bin/bash
# dumps.sh BUILD   (RULES-r1.md G2; untimed, one process per item)
# The patched PTX of every probe object of cum-20261210 (ludi, tg) and acc-20261211 (hot, srad1,
# fsel, fivf, pp; csg chg chc on l1 only: S10's CUTLASS dumps are acc's) for one build (s10|l1).
# Dumps land in dumpv/<obj>-<build>/ (cum cells) and dump-<build>/<obj>/ (acc cells).
set -u
B=${1:?build}
L=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
cd "$(dirname "$0")"
CUM=(); for c in ludi tg; do for v in empty empty2 mo1530 mo1530l mo1531 mo1532 mo1533 mo1534-absent; do CUM+=("$c:$v-$B"); done; done
ACC=(); CELLS="hot srad1 fsel fivf pp"; [ $B = l1 ] || [ $B = l2 ] || [ $B = l3 ] || [ $B = r1 ] || [ $B = r1b ] || [ $B = b2 ] || [ $B = b2r ] || [ $B = x1 ] && CELLS="$CELLS csg chg chc"
for c in $CELLS; do for v in empty empty2 mo1530 mo1531 mo1532 mo1533 mo1534-absent; do
  [ $c = srad1 ] && [ $v = mo1532 ] && continue; ACC+=("$c:$v-$B"); done; done
echo "dumps $B: ${#CUM[@]} cum items, ${#ACC[@]} acc items"
PRE=1 DUMP=1 timeout -k 30 3600 flock -o $L bash run_cum_r1.sh dump$B "${CUM[@]}"; echo "cum rc=$?"
PRE=1 DUMP=1 timeout -k 30 3600 flock -o $L bash run_r1.sh dump$B "${ACC[@]}"; echo "acc rc=$?"
