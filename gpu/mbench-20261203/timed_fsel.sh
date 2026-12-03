#!/bin/bash
# fsel again (RULES-mbench.md): pre-check pre5, then passes s1, s2 of fsel alone.
set -u
D=/home/jetson/src/bpftime-gpu-work/proto/mbench
L=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
PRE=1 timeout -k 30 3600 flock -o $L bash $D/run_mb.sh pre5  fsel:base fsel:empty fsel:empty2 fsel:mo1530 fsel:mo1531 fsel:mo1532 fsel:mo1533 fsel:mo1534 fsel:mo1534-absent > $D/out/pre5.txt 2>&1
echo "pre5 rc=$? $(date +%T)"
grep -qE "client_rc=[1-9]|ERROR:" $D/out/pre5.txt && { echo "pre5 has a failed run: no passes"; exit 3; }
I=""; for v in base empty empty-aa empty2 mo1530 mo1531 mo1532 mo1533 mo1534 mo1534-absent; do I="$I fsel:$v"; done
for p in s1 s2; do
  timeout -k 30 10800 flock -o $L bash $D/run_mb.sh $p $I > /dev/null 2>&1
  echo "pass $p rc=$? $(date +%T)"
done
