#!/bin/bash
# run_tool.sh TOOL TAG MODE KERNEL N [tg|pp] [REPS]: llama.cpp (graphs off) under an NVBit tool
# (icx: ICX_MODE, mtx: MTX_MODE), instrumenting the exact mangled KERNEL; results in gm-out/TAG.*
cd "$(dirname "$0")"
LB=/home/jetson/src/workloads/llama.cpp/build-ptx87/bin/llama-bench
MODEL=/home/jetson/src/workloads/models/tinyllama-1.1b-chat-v1.0.Q4_K_M.gguf
T=$1; TAG=$2; MODE=$3; K=$4; N=$5
if [ "${6:-tg}" = pp ]; then A="-p $N -n 0"; else A="-p 0 -n $N"; fi
U=$(echo $T | tr a-z A-Z)
mkdir -p gm-out
t0=$(date +%s)
timeout -k 10 ${TMO:-1800} flock -o /tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock env PATH=/usr/local/cuda/bin:$PATH ${U}_MODE=$MODE ${U}_OUT=gm-out/$TAG.json ${U}_LOG=gm-out/$TAG.log GM_KERNEL="$K" LD_PRELOAD=$PWD/build-tools/$T/$T.so GGML_CUDA_DISABLE_GRAPHS=1 ${EXTRA:-} $LB -m $MODEL -r ${7:-1} $A -o json > gm-out/$TAG.stdout 2>&1
echo "$TAG rc=$? wall=$(( $(date +%s) - t0 ))s ts=$(grep -o '"avg_ts": [0-9.]*' gm-out/$TAG.stdout | cut -d' ' -f2) $(cat gm-out/$TAG.json 2>/dev/null)"
