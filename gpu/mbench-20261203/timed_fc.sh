#!/bin/bash
# Timed passes s1, s2 of the FAISS and CUTLASS cells (RULES-mbench.md, addendum).
set -u
D=/home/jetson/src/bpftime-gpu-work/proto/mbench
L=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
I=""; for c in fsel fivf csg chg chc; do for v in base empty empty-aa empty2 mo1530 mo1531 mo1532 mo1533 mo1534 mo1534-absent; do I="$I $c:$v"; done; done
for p in s1 s2; do
  timeout -k 30 14400 flock -o $L bash $D/run_mb.sh $p $I > /dev/null 2>&1
  echo "pass $p rc=$? $(date +%T)"
done
