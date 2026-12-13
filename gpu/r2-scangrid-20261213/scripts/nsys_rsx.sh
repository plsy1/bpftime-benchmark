#!/bin/bash
# nsys_rsx.sh (RULES-rsx.md N1): llama-bench tg128 -r 1 under nsys -t cuda, kernelretsnoop-port
# with the stream at E = $1 entries; output nsys/e$1.{nsys-rep,sqlite}, the run in runs/rsx-n1-e$1-*.
set -u
E=${1:?entries}; BLD=${2:-r1b-c508f10d0}; TAG=${3:-}
W=/home/jetson/src/bpftime-gpu-work; G=$W/proto/rsx; B=$W/builds/$BLD
NSYS=/opt/nvidia/nsight-systems/2026.3.1/bin/nsys
PL=; for l in ptxpass_kprobe_entry ptxpass_kretprobe ptxpass_kprobe_memcapture; do PL=$PL${PL:+:}$B/attach/nv_attach_impl/pass/$l/lib$l.so; done
N=rsx-n1$TAG-e$E-$(date +%Y%m%d-%H%M%S); mkdir -p $G/nsys
TGT="$W/proto/fivf/nsys_target.sh $B/runtime/agent/libbpftime-agent.so BPFTIME_GLOBAL_SHM_NAME=bpftime_gpu_$N SPDLOG_LEVEL=info BPFTIME_PTXPASS_LIBRARIES=$PL BPFTIME_CUDA_MODULE_CACHE_DIR=$W/proto/gx/cache BPFTIME_SHM_MEMORY_MB=1024 -- /home/jetson/src/workloads/llama.cpp/build-ptx87/bin/llama-bench -m /home/jetson/src/workloads/models/tinyllama-1.1b-chat-v1.0.Q4_K_M.gguf -r 1 -o json -p 0 -n 128"
GPU_BUILD=$B NO_AGENT=1 SRV_ENV="BPFTIME_MAP_GPU_THREAD_COUNT=524288 BPFTIME_SHM_MEMORY_MB=1024 PT_DRAIN_US=10000 PT_REC_SZ=32 BPFTIME_GPU_REC_MIN_ENTRIES=$E BPFTIME_GPU_REC_MAX_MB=1024" SPDLOG_LEVEL=info \
  timeout -k 10 900 bash $W/run.sh $N $W/proto/srec "./pt_loader_srec $W/proto/gx/bpf/kernelretsnoop-port.bpf.o $W/runs/$N" "$NSYS profile -t cuda -f true -o $G/nsys/e$E$TAG /bin/bash $TGT" 800 700 4 > $G/nsys/e$E$TAG.run.txt 2>&1
echo "e$E$TAG rc=$? run $N"
$NSYS export --type sqlite -f true -o $G/nsys/e$E$TAG.sqlite $G/nsys/e$E$TAG.nsys-rep > /dev/null 2>&1
