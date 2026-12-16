#!/bin/bash
# passes_g.sh (RULES-graph.md): one traced untimed run of tg:port-mmvq+g, then timed passes g1, g2.
cd "$(dirname "$0")"; mkdir -p tr
EXTRA_VENV="BPFTIME_GPU_REC_TRACE=$PWD/tr/mmvq-g.trace" timeout -k 60 1800 bash run_g.sh gtr 5 tg:port-mmvq+g > out-gtr.log 2>&1; echo "gtr rc=$?"
for p in g1 g2; do timeout -k 60 9000 bash run_g.sh $p 5 > out-$p.log 2>&1; echo "$p rc=$?"; done
