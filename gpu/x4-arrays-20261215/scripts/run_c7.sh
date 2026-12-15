#!/bin/bash
# run_c7.sh TOOL (count_sum|count_perthread): one untimed llama-bench tg128 run (REPS 1) of the
# counter tool on rope_norm under Neutrino with the layer's arrays (RULES-x4 C7).
set -u
N=/home/jetson/src/bpftime-gpu-work/proto/neut
B=/home/jetson/src/bpftime-proto-70f7/build-cuda/gpu_maps
LB=/home/jetson/src/workloads/llama.cpp/build-ptx87/bin/llama-bench
MODEL=/home/jetson/src/workloads/models/tinyllama-1.1b-chat-v1.0.Q4_K_M.gguf
KN=_Z9rope_normILb1ELb0Ef6__halfEvPKT1_PT2_iiiiiiiiiiiPKifff14rope_corr_dimsfPKfPKlib
T=$PWD/td-$1; rm -rf $T; mkdir -p $T
EXTRA="NEUTRINO_GPUMAPS_SUM=1"; [ $1 = count_perthread ] && EXTRA="NEUTRINO_GPUMAPS_PERTHREAD=1048576"
timeout -k 10 900 flock -o /tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock env PATH=/usr/local/cuda/bin:$PATH PYTHONPATH=$N/src $EXTRA GPU_MAPS_STREAM_LIB=$B/libgpu_maps_stream_c.so GPU_MAPS_EMIT_LIB=$B/libgpu_maps_emit_c.so $N/venv/bin/python -m neutrino.cli -p $PWD/$1.toml -k "$KN" --python $N/venv/bin/python --driver $N/realdrv/libnvdrv-real.so --tracedir $T env GGML_CUDA_DISABLE_GRAPHS=1 sh -c "$LB -m $MODEL -r 1 -o json -p 0 -n 128; echo client_rc=\$? >&2" > run-$1.log 2>&1
echo "rc=$? $(grep -o 'client_rc=[0-9]*' run-$1.log) $(grep -o '"avg_ts": [0-9.]*' run-$1.log)"
cat $T/*/gpumaps.json 2>/dev/null
grep -h "gpu_maps\]" $T/*/event.log | grep -v "sync count" | head -6
echo "probed launches: $(grep -h '\[exec\]' $T/*/event.log | grep -vc backup)"
