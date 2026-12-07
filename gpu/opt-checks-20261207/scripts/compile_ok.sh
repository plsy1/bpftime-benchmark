#!/bin/bash
# compile_ok.sh [JOBS] (RULES-ok.md): ptxas sm_87 -O3 -v (as bpftime's nvPTXCompiler) on every
# probe's as-built dump (dumpv/<obj>/*.ptx -> cubin/<obj>/asbuilt.cubin) and every variant
# (ovrv/<obj>/<variant>/*.ptx -> cubin/<obj>/<variant>.cubin), with ptxas's report beside.
set -u
cd "$(dirname "$0")"
J=${1:-4}
{ for f in dumpv/*/*.ptx; do echo "$f $(basename $(dirname $f)) asbuilt"; done
  for f in ovrv/*/*/*.ptx; do echo "$f $(basename $(dirname $(dirname $f))) $(basename $(dirname $f))"; done; } |
  xargs -P $J -L 1 bash -c 'mkdir -p cubin/$1; t0=$(date +%s); timeout 3600 /usr/local/cuda/bin/ptxas -arch=sm_87 -O3 -v "$0" -o cubin/$1/$2.cubin > cubin/$1/$2.ptxas.txt 2>&1; echo "$1/$2 rc=$? $(( $(date +%s) - t0 ))s"'
