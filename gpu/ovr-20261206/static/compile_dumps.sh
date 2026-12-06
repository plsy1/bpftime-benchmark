#!/bin/bash
# compile_dumps.sh CELL...: compile each dumped patched PTX (../dump/<probe>_<cell>/*.ptx) with
# ptxas for sm_87 (as bpftime's nvPTXCompiler does, -O3), keeping the -v resource report and
# the cubin; outputs <probe>_<cell>.{cubin,ptxas.txt}.
set -u
cd "$(dirname "$0")"
for c in "$@"; do for v in empty empty2 mo1530 mo1531 mo1532 mo1533 mo1534; do
  f=$(ls ../dump/${v}_$c/*.ptx 2>/dev/null | head -1); [ -z "$f" ] && { echo "no dump ${v}_$c"; continue; }
  t0=$(date +%s)
  timeout 3600 /usr/local/cuda/bin/ptxas -arch=sm_87 -O3 -v "$f" -o ${v}_$c.cubin > ${v}_$c.ptxas.txt 2>&1
  echo "${v}_$c rc=$? $(( $(date +%s) - t0 ))s"
done; done
