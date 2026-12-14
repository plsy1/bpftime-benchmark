#!/bin/bash
# dump.sh BUILDDIR TAG OBJ: patched PTX of one block_sched object (RULES-b1.md check 3), cache off, tg -n 4 -r 1
set -u
W=/home/jetson/src/bpftime-gpu-work; BUILD=$1; TAG=$2; OBJ=$3; D=$W/proto/b1/dump/$TAG-$(basename $OBJ .bpf.o)
mkdir -p $D
PL=; for l in ptxpass_kprobe_entry ptxpass_kretprobe ptxpass_kprobe_memcapture; do PL=$PL${PL:+:}$BUILD/attach/nv_attach_impl/pass/$l/lib$l.so; done
LB=/home/jetson/src/workloads/llama.cpp/build-ptx87/bin/llama-bench
MODEL=/home/jetson/src/workloads/models/tinyllama-1.1b-chat-v1.0.Q4_K_M.gguf
N=b1-dump-$(date +%H%M%S)-$TAG-$(basename $OBJ .bpf.o)
cd $W && GPU_BUILD=$BUILD VIC_ENV="BPFTIME_PTXPASS_LIBRARIES=$PL BPFTIME_CUDA_MODULE_CACHE=0 BPFTIME_CUDA_PTX_DUMP_DIR=$D BPFTIME_SHM_MEMORY_MB=1024 GGML_CUDA_DISABLE_GRAPHS=1" \
  SRV_ENV="BPFTIME_SHM_MEMORY_MB=1024 PT_DRAIN_US=10000 PT_REC_SZ=16" SPDLOG_LEVEL=info \
  timeout -k 10 900 bash $W/run.sh $N $W/proto/srec "./pt_loader_srec $OBJ $W/runs/$N" "$LB -m $MODEL -r 1 -o json -p 0 -n 4" 800 700 4 > /dev/null 2>&1
echo "$TAG $(basename $OBJ) rc=$? files=$(ls $D | wc -l)"
