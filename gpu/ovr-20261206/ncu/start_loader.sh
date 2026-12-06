#!/bin/bash
# start_loader.sh NAME OBJ THR [PREFILL]  (cost breakdown, 2026-12-06): the loader under the
# syscall server on shared memory bpftime_gpu_NAME, in the background (bounded 1800 s), until
# it prints "ready". Writes runs/NAME/{server.log,loader.pid}. The victim is then started by
# hand under ncu (root) with the env printed in runs/NAME/victim.env.
set -u
W=/home/jetson/src/bpftime-gpu-work; B=/home/jetson/src/bpftime-proto-70f7/build-cuda
NAME=$1; OBJ=$2; THR=$3; PF=${4:-}
O=$W/runs/ncu-$NAME; S=bpftime_gpu_ncu_$NAME
[ -e "$O" ] && { echo "exists: $O"; exit 3; }; [ -e /dev/shm/$S ] && { echo "shm exists"; exit 4; }
mkdir -p "$O"; cd $W/proto/tools
BPFTIME_GLOBAL_SHM_NAME=$S BPFTIME_LOG_OUTPUT=console BPFTIME_MAP_GPU_THREAD_COUNT=$THR BPFTIME_SHM_MEMORY_MB=512 PT_DRAIN_US=0 \
  nohup timeout -k 5 -s INT 1800 env $PF LD_PRELOAD=$B/runtime/syscall-server/libbpftime-syscall-server.so ./pt_loader $W/proto/mbench/bpf/$OBJ.bpf.o $O > $O/server.log 2>&1 &
echo $! > $O/loader.pid
for i in $(seq 1 300); do grep -q '^ready$' $O/server.log && break; sleep 0.2; done
grep -q '^ready$' $O/server.log || { echo "not ready"; tail -3 $O/server.log; exit 5; }
echo "BPFTIME_GLOBAL_SHM_NAME=$S BPFTIME_LOG_OUTPUT=console BPFTIME_MAP_GPU_THREAD_COUNT=$THR BPFTIME_SHM_MEMORY_MB=512 BPFTIME_SM_ARCH=sm_87 CUDA_MODULE_LOADING=EAGER SPDLOG_LEVEL=info LD_PRELOAD=$B/runtime/agent/libbpftime-agent.so" > $O/victim.env
echo "ready $O"
