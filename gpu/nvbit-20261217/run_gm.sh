#!/bin/bash
# run_gm.sh TAG KERNEL N [MODE]: llama.cpp (-r 1, graphs off; MODE tg: -p 0 -n N, pp: -p N -n 0)
# under the gm_smoke NVBit tool, instrumenting kernels whose name contains KERNEL
cd "$(dirname "$0")"
LB=/home/jetson/src/workloads/llama.cpp/build-ptx87/bin/llama-bench
MODEL=/home/jetson/src/workloads/models/tinyllama-1.1b-chat-v1.0.Q4_K_M.gguf
if [ "${4:-tg}" = pp ]; then A="-p $3 -n 0"; else A="-p 0 -n $3"; fi
mkdir -p gm-out
t0=$(date +%s)
timeout -k 10 900 flock -o /tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock env PATH=/usr/local/cuda/bin:$PATH GM_OUT=gm-out/$1.json GM_LOG=gm-out/$1.log GM_KERNEL="$2" LD_PRELOAD=$PWD/build-tools/gm_smoke/gm_smoke.so GGML_CUDA_DISABLE_GRAPHS=1 ${EXTRA:-} $LB -m $MODEL -r 1 $A -o json > gm-out/$1.stdout 2>&1
echo "rc=$? wall=$(( $(date +%s) - t0 ))s"
