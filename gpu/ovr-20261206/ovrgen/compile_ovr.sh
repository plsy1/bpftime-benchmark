#!/bin/bash
# compile_ovr.sh K [JOBS]: ptxas sm_87 -O3 -v (as bpftime's nvPTXCompiler) on every override
# variant ../ovrv/*_K/<variant>/*.ptx -> cubin/<obj>/<variant>.{cubin,ptxas.txt}
set -u
cd "$(dirname "$0")"
K=$1; J=${2:-4}
for f in ../ovrv/*_$K/*/*.ptx; do o=$(basename $(dirname $(dirname $f))); v=$(basename $(dirname $f)); echo "$f $o $v"; done |
  xargs -P $J -L 1 bash -c 'mkdir -p cubin/$1; t0=$(date +%s); timeout 3600 /usr/local/cuda/bin/ptxas -arch=sm_87 -O3 -v "$0" -o cubin/$1/$2.cubin > cubin/$1/$2.ptxas.txt 2>&1; echo "$1/$2 rc=$? $(( $(date +%s) - t0 ))s"'
