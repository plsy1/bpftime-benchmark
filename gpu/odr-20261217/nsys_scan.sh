#!/bin/bash
# nsys_scan.sh: RULES-odr.md measurement 1 (untimed): block_sched, every record, mul_mat_vec_q, tg128 -r 1, graphs off, gm2-wip, under nsys -t cuda
set -u
W=/home/jetson/src/bpftime-gpu-work; B=$W/builds/gm2-wip; G=$W/proto/odr; NSYS=/opt/nvidia/nsight-systems/2026.3.1/bin/nsys
LB=/home/jetson/src/workloads/llama.cpp/build-ptx87/bin/llama-bench
MODEL=/home/jetson/src/workloads/models/tinyllama-1.1b-chat-v1.0.Q4_K_M.gguf
N=odr-nsys-$(date +%Y%m%d-%H%M%S)
PL=; for l in ptxpass_kprobe_entry ptxpass_kretprobe ptxpass_kprobe_memcapture; do PL=$PL${PL:+:}$B/attach/nv_attach_impl/pass/$l/lib$l.so; done
TGT="$W/proto/optck3/nsys_target.sh $B/runtime/agent/libbpftime-agent.so BPFTIME_GLOBAL_SHM_NAME=bpftime_gpu_$N BPFTIME_LOG_OUTPUT=console BPFTIME_SM_ARCH=sm_87 SPDLOG_LEVEL=info BPFTIME_PTXPASS_LIBRARIES=$PL BPFTIME_CUDA_MODULE_CACHE_DIR=$W/proto/nb/cache BPFTIME_SHM_MEMORY_MB=1024 GGML_CUDA_DISABLE_GRAPHS=1 -- $LB -m $MODEL -r 1 -p 0 -n 128 -o json"
VCMD="$NSYS profile -t cuda -f true -o $G/scan $TGT"
GPU_BUILD=$B NO_AGENT=1 SPDLOG_LEVEL=info SRV_ENV="BPFTIME_SHM_MEMORY_MB=1024 PT_DRAIN_US=10000 PT_REC_SZ=16 BPFTIME_GPU_REC_MIN_ENTRIES=67108864 BPFTIME_GPU_REC_MAX_MB=1024" \
  timeout -k 10 1500 bash $W/run.sh $N $W/proto/srec "./pt_loader_srec $W/proto/fix/bpf/bs-mmvq.bpf.o $W/runs/$N" "$VCMD" 1400 1300 4 > $G/run.txt 2>&1
echo "rc=$? run $N"; grep -h "client_rc\|server_rc" $W/runs/$N/meta.txt
grep -o '"avg_ts": [0-9.]*' $W/runs/$N/client.log
$NSYS export --type sqlite -f true -o $G/scan.sqlite $G/scan.nsys-rep > $G/export.txt 2>&1; ls -la $G/scan.sqlite
tail -5 $W/runs/$N/server.log | cut -c1-200
ln -sfn $W/runs/$N $G/run
