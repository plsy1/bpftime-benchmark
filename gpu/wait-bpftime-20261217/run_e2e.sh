#!/bin/bash
# run_e2e.sh TAG OBJ E [N]: one untimed llama.cpp tg run (graphs off, -r 1) with block_sched on bpftime
# (build wb-wip), the record stream of E entries; the loader's record count and the map's status.
set -u
W=/home/jetson/src/bpftime-gpu-work; B=$W/builds/wb-wip
LB=/home/jetson/src/workloads/llama.cpp/build-ptx87/bin/llama-bench
MODEL=/home/jetson/src/workloads/models/tinyllama-1.1b-chat-v1.0.Q4_K_M.gguf
TAG=$1; OBJ=$2; E=$3; N=${4:-16}
PL=; for l in ptxpass_kprobe_entry ptxpass_kretprobe ptxpass_kprobe_memcapture; do PL=$PL${PL:+:}$B/attach/nv_attach_impl/pass/$l/lib$l.so; done
RN=waitb-$TAG-$(date +%H%M%S)
VENV="BPFTIME_PTXPASS_LIBRARIES=$PL BPFTIME_CUDA_MODULE_CACHE_DIR=$W/proto/nb/cache BPFTIME_SHM_MEMORY_MB=1024 GGML_CUDA_DISABLE_GRAPHS=1"
SEXTRA="BPFTIME_SHM_MEMORY_MB=1024 PT_DRAIN_US=10000 PT_REC_SZ=16 BPFTIME_GPU_REC_MIN_ENTRIES=$E BPFTIME_GPU_REC_MAX_MB=1024"
GPU_BUILD=$B VIC_ENV="$VENV" SRV_ENV="$SEXTRA" SPDLOG_LEVEL=info \
  timeout -k 10 1500 bash $W/run.sh $RN $W/proto/srec "./pt_loader_srec $OBJ $W/runs/$RN" "$LB -m $MODEL -r 1 -p 0 -n $N -o json" 1400 1300 4 > $TAG.run.txt 2>&1
echo "$TAG rc=$? ts=$(grep -o '"avg_ts": [0-9.]*' $W/runs/$RN/client.log | cut -d' ' -f2) $(grep -h 'client_rc\|server_rc' $W/runs/$RN/meta.txt | tr '\n' ' ')"
grep -h "^records\|wait-when-full\|overflow\|drop" $W/runs/$RN/server.log | tail -4
grep -h "wait-when-full\|overflow channel\|refused\|error" $W/runs/$RN/client.log | head -4 | cut -c1-200
ln -sfn $W/runs/$RN run-$TAG
