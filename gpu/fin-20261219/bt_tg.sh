#!/bin/bash
# bt_tg.sh TAG VAR: bpftime block_sched on llama.cpp tg 16 (mul_mat_vec_q, graphs off, -r 1), build
# sc-wip. VAR full (E 67,108,864) | drop (E 262,144) | wait (E 262,144, wait-when-full object).
set -u
W=/home/jetson/src/bpftime-gpu-work; B=$W/builds/sc-wip; P=$W/proto
LB=/home/jetson/src/workloads/llama.cpp/build-ptx87/bin/llama-bench
MODEL=/home/jetson/src/workloads/models/tinyllama-1.1b-chat-v1.0.Q4_K_M.gguf
TAG=$1; V=$2
case $V in full) OBJ=$P/fix/bpf/bs-mmvq.bpf.o; E=67108864 ;; drop) OBJ=$P/fix/bpf/bs-mmvq.bpf.o; E=262144 ;; wait) OBJ=$P/waitb/bpf/bs-mmvq-wait.bpf.o; E=262144 ;; esac
PL=; for l in ptxpass_kprobe_entry ptxpass_kretprobe ptxpass_kprobe_memcapture; do PL=$PL${PL:+:}$B/attach/nv_attach_impl/pass/$l/lib$l.so; done
RN=fin-$TAG-$(date +%H%M%S)
VENV="BPFTIME_PTXPASS_LIBRARIES=$PL BPFTIME_CUDA_MODULE_CACHE_DIR=$P/fin/cache BPFTIME_SHM_MEMORY_MB=1024 GGML_CUDA_DISABLE_GRAPHS=1"
SEXTRA="BPFTIME_SHM_MEMORY_MB=1024 PT_DRAIN_US=10000 PT_REC_SZ=16 BPFTIME_GPU_REC_MIN_ENTRIES=$E BPFTIME_GPU_REC_MAX_MB=1024"
mkdir -p out
GPU_BUILD=$B VIC_ENV="$VENV" SRV_ENV="$SEXTRA" SPDLOG_LEVEL=info \
  timeout -k 10 1500 flock -o /tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock \
  bash $W/run.sh $RN $P/srec "./pt_loader_srec $OBJ $W/runs/$RN" "$LB -m $MODEL -r 1 -p 0 -n 16 -o json" 1400 1300 4 > out/$TAG.run.txt 2>&1
rc=$?; ln -sfn $W/runs/$RN out/$TAG.run
echo "$TAG rc=$rc ts=$(grep -o '"avg_ts": [0-9.]*' $W/runs/$RN/client.log | cut -d' ' -f2) $(grep -h '^records' $W/runs/$RN/server.log | tail -1 | cut -c1-200) | $(grep -h 'GPU record stream.*passes\|overflow\|drop' $W/runs/$RN/client.log | tail -2 | cut -c1-200 | tr '\n' ' ')"
