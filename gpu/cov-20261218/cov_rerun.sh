#!/bin/bash
# cov_rerun.sh: the training cells again: NVBit block_sched on a short run (ftbs, about 10 steps),
# bpftime on the backward loss kernel (8,192 threads) with 512 MB of shared memory (7 GB board).
cd /home/jetson/src/bpftime-gpu-work/proto/mw
export GPU_BUILD=/home/jetson/src/bpftime-gpu-work/builds/ck-wip
for m in orig gmw; do TMO=900 bash nv_one.sh ftbs bsx $m cov-ftbs-bsx-$m; done
for it in base th-orig th-port; do SHMMB=512 TMO=900 bash bpf_one.sh ftb $it cov2-ftb-$it; done
for it in krs-orig krs-port; do E=2097152 SHMMB=512 TMO=900 bash bpf_one.sh ftb $it cov2-ftb-$it; done
echo "rerun done $(date '+%F %T')"
