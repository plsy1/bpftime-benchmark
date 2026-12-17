#!/bin/bash
# rerun_d.sh: item 6 again after the harness fix (ntrace/ was missing, every Neutrino item exited at start).
P=/home/jetson/src/bpftime-gpu-work/proto/sosp
mkdir -p $P/ntrace
bash $P/run_d.sh d3 > $P/out-d3.log 2>&1; echo "d3 rc=$?"
bash $P/run_d.sh d4 > $P/out-d4.log 2>&1; echo "d4 rc=$?"
for i in $(seq -w 1 20); do REPS=1 bash $P/run_d.sh dk$i tg:ours-mmvq > $P/out-dk$i.log 2>&1; done; echo "drop check done"
echo "rerun done $(date '+%F %T')"
