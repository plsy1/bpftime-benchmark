#!/bin/bash
# run_lat_bpf.sh TOOL(lat_ropek|lat_mmvq) WL(tg|pp) REPS [TAG] [NOAG]: llama-bench with bpftime's
# latency histogram (thread-local map + sum array) on the x5f build, CUDA graphs off as under
# Neutrino. NOAG=1: the same command with no agent (base).
set -u
W=/home/jetson/src/bpftime-gpu-work
B=$W/builds/x5f-5442de08b
LB=/home/jetson/src/workloads/llama.cpp/build-ptx87/bin/llama-bench
MODEL=/home/jetson/src/workloads/models/tinyllama-1.1b-chat-v1.0.Q4_K_M.gguf
case $2 in tg) ARGS="-p 0 -n 128" ;; pp) ARGS="-p 512 -n 0" ;; esac
PL=; for l in ptxpass_kprobe_entry ptxpass_kretprobe ptxpass_kprobe_memcapture; do PL=$PL${PL:+:}$B/attach/nv_attach_impl/pass/$l/lib$l.so; done
N=x6-$(date +%Y%m%d-%H%M%S)-$1-$2-${4:-x}
GPU_BUILD=$B NO_AGENT=${5:-} VIC_ENV="BPFTIME_PTXPASS_LIBRARIES=$PL BPFTIME_CUDA_MODULE_CACHE_DIR=$PWD/cache GGML_CUDA_DISABLE_GRAPHS=1" \
  SRV_ENV="BPFTIME_MAP_GPU_THREAD_COUNT=1048576" SPDLOG_LEVEL=info \
  timeout -k 10 1500 bash $W/run.sh $N $W/proto/tools "./pt_loader bpf/$1.bpf.o $W/runs/$N" "env GGML_CUDA_DISABLE_GRAPHS=1 $LB -m $MODEL -r $3 -o json $ARGS" 1400 1300 4 > $PWD/$N.log 2>&1
echo "rc=$? $N $(grep -h client_rc $W/runs/$N/meta.txt) $(grep -ho '"samples_ts": \[[^]]*\]' $W/runs/$N/client.log)"
[ -f $W/runs/$N/hist.bin ] && python3 -I -c "
import struct
r=open('$W/runs/$N/hist.bin','rb').read(); v=struct.unpack('<%dQ'%(len(r)//8),r)
print('sum',sum(v),'buckets',{i:x for i,x in enumerate(v) if x})"
