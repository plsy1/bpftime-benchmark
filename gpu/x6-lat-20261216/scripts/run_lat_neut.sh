#!/bin/bash
# run_lat_neut.sh TOOL(lat_ropek|lat_mmvq) WL(tg|pp) REPS [TAG]: llama-bench under Neutrino with the
# latency histogram in the layer's keyed sum array (frozen layer libraries x5f-5442de08b).
set -u
N=/home/jetson/src/bpftime-gpu-work/proto/neut
B=/home/jetson/src/bpftime-gpu-work/builds/x5f-5442de08b/gpu_maps
LB=/home/jetson/src/workloads/llama.cpp/build-ptx87/bin/llama-bench
MODEL=/home/jetson/src/workloads/models/tinyllama-1.1b-chat-v1.0.Q4_K_M.gguf
case $1 in
  lat_ropek) KN=_Z9rope_normILb1ELb0Ef6__halfEvPKT1_PT2_iiiiiiiiiiiPKifff14rope_corr_dimsfPKfPKlib ;;
  lat_mmvq) KN=_Z13mul_mat_vec_qIL9ggml_type12ELi1ELb1ELb0ELb0EEvPKvS2_PKi31ggml_cuda_mm_fusion_args_devicePfj5uint3jjjS7_jjjS7_jjjj ;;
esac
case $2 in tg) ARGS="-p 0 -n 128" ;; pp) ARGS="-p 512 -n 0" ;; esac
TAG=${4:-x}; T=$PWD/td-$1-$2-$TAG; rm -rf $T; mkdir -p $T
timeout -k 10 1800 env PATH=/usr/local/cuda/bin:$PATH PYTHONPATH=$N/src NEUTRINO_GPUMAPS_SUMK=260 GPU_MAPS_STREAM_LIB=$B/libgpu_maps_stream_c.so GPU_MAPS_EMIT_LIB=$B/libgpu_maps_emit_c.so $N/venv/bin/python -m neutrino.cli -p $PWD/$1.toml -k "$KN" --python $N/venv/bin/python --driver $N/realdrv/libnvdrv-real.so --tracedir $T env GGML_CUDA_DISABLE_GRAPHS=1 sh -c "$LB -m $MODEL -r $3 -o json $ARGS; echo client_rc=\$? >&2" > $T.log 2>&1
echo "rc=$? $(grep -o 'client_rc=[0-9]*' $T.log) $(grep -o '"samples_ts": \[[^]]*\]' $T.log)"
f=$(ls $T/*/sumk.txt 2>/dev/null | head -1); [ -n "$f" ] && python3 -I -c "
import sys
L=open('$f').read().split('\n'); v=[int(x) for x in L[:260]]
nz={i:x for i,x in enumerate(v) if x}; print('sum',sum(v),'buckets',nz); print(L[260])"
echo "probed launches: $(grep -h '\[exec\]' $T/*/event.log | grep -vc backup)"
