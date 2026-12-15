#!/bin/bash
# run1.sh WL KERNEL RAW(0/1) [E]: one untimed llama-bench run of block_sched_stream under Neutrino (x3 try).
set -u
N=/home/jetson/src/bpftime-gpu-work/proto/neut
B=/home/jetson/src/bpftime-gpu-work/builds/p1-28652443f/gpu_maps
LB=/home/jetson/src/workloads/llama.cpp/build-ptx87/bin/llama-bench
MODEL=/home/jetson/src/workloads/models/tinyllama-1.1b-chat-v1.0.Q4_K_M.gguf
case $1 in pp) ARGS="-p 512 -n 0" ;; tg) ARGS="-p 0 -n 128" ;; esac
case $2 in rope) KN=_Z9rope_normILb1ELb0Ef6__halfEvPKT1_PT2_iiiiiiiiiiiPKifff14rope_corr_dimsfPKfPKlib ;; mmvq) KN=_Z13mul_mat_vec_qIL9ggml_type12ELi1ELb1ELb0ELb0EEvPKvS2_PKi31ggml_cuda_mm_fusion_args_devicePfj5uint3jjjS7_jjjS7_jjjj ;; esac
E=${4:-4194304}
T=$PWD/td-$1-$2-${TAG:-x}; rm -rf $T raw-$1-$2.bin; mkdir -p $T
RAW=; [ "$3" = 1 ] && RAW=$PWD/raw-$1-$2.bin
timeout -k 10 900 flock -o /tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock env PATH=/usr/local/cuda/bin:$PATH PYTHONPATH=$N/src NEUTRINO_GPUMAPS_STREAM=16 GPU_MAPS_STREAM_LIB=$B/libgpu_maps_stream_c.so GPU_MAPS_EMIT_LIB=$B/libgpu_maps_emit_c.so NEUTRINO_GPUMAPS_MIN_ENTRIES=$E NEUTRINO_GPUMAPS_MAX_MB=1024 NEUTRINO_GPUMAPS_DRAIN_US=${DRAIN:-10000} NEUTRINO_GPUMAPS_RAW=$RAW $N/venv/bin/python -m neutrino.cli -p block_sched_stream -k "$KN" --python $N/venv/bin/python --driver $N/realdrv/libnvdrv-real.so --tracedir $T env GGML_CUDA_DISABLE_GRAPHS=1 sh -c "$LB -m $MODEL -r 1 -o json $ARGS; echo client_rc=\$? >&2" > run-$1-$2-${TAG:-x}.log 2>&1
echo "rc=$? $(grep -o 'client_rc=[0-9]*' run-$1-$2-${TAG:-x}.log) $(grep -o '"avg_ts": [0-9.]*' run-$1-$2-${TAG:-x}.log)"
cat $T/*/gpumaps.json 2>/dev/null
grep -h "python failed\|stream open\|passes," $T/*/event.log | sort | uniq -c | head
