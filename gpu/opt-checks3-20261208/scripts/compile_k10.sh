#!/bin/bash
# compile_k10.sh [JOBS] (RULES-k10.md, a copy of ../optck2/compile_ok2.sh): ptxas sm_87 -O3 -v (as
# bpftime's nvPTXCompiler) on this round's S2 dumps (dumpv/<obj>/*.ptx -> cubin/<obj>/asbuilt.cubin)
# and rungs (ovrv/<obj>/<variant>/*.ptx -> cubin/<obj>/<variant>.cubin), ptxas's report beside.
# Everything here is made from this round's dumps (no fallback to older directories).
set -u
cd "$(dirname "$0")"
J=${1:-4}
{ for f in dumpv/*/*.ptx; do [ -e "$f" ] && echo "$f $(basename $(dirname $f)) asbuilt"; done
  for f in ovrv/*/*/*.ptx; do echo "$f $(basename $(dirname $(dirname $f))) $(basename $(dirname $f))"; done; } |
  xargs -P $J -L 1 bash -c 'mkdir -p cubin/$1; [ -s cubin/$1/$2.cubin ] && { echo "$1/$2 exists"; exit 0; }; t0=$(date +%s); timeout 3600 /usr/local/cuda/bin/ptxas -arch=sm_87 -O3 -v "$0" -o cubin/$1/$2.cubin > cubin/$1/$2.ptxas.txt 2>&1; echo "$1/$2 rc=$? $(( $(date +%s) - t0 ))s"'
