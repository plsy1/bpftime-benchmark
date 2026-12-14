#!/bin/bash
# Commands of the 12-14 Neutrino smoke test (as run; working copy in bpftime-gpu-work/proto/neut).
N=/home/jetson/src/bpftime-gpu-work/proto/neut
L=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
LB=/home/jetson/src/workloads/llama.cpp/build-ptx87/bin/llama-bench
MODEL=/home/jetson/src/workloads/models/tinyllama-1.1b-chat-v1.0.Q4_K_M.gguf
export PATH=/usr/local/cuda/bin:$PATH PYTHONPATH=$N/src
# set-up: rsync the clone to $N/src, apply patches/*.diff, python3 -m venv $N/venv, pip install toml,
#         mkdir $N/src/neutrino/build, $N/venv/bin/python $N/src/neutrino/build.py
mkdir -p $N/realdrv && ln -sf /opt/nvidia/l4t-gpu-libs/nvgpu/libcuda.so.1.1 $N/realdrv/libnvdrv-real.so
NEUT="$N/venv/bin/python -m neutrino.cli --python $N/venv/bin/python --driver $N/realdrv/libnvdrv-real.so --tracedir $N/trace"
cd $N/app
nvcc -fatbin -gencode arch=compute_87,code=sm_87 -gencode arch=compute_87,code=compute_87 -o kern.fatbin kern.cu
cc -O2 -I/usr/local/cuda/include drv.c -o drv -L/usr/local/cuda/lib64/stubs -lcuda
nvcc -O2 -gencode arch=compute_87,code=sm_87 -gencode arch=compute_87,code=compute_87 -o vadd vadd.cu
timeout 300 flock -o $L $NEUT -p gmem_bytes sh -c './drv; echo app_exit=$?'           # stock tool
timeout 300 flock -o $L $NEUT -p $N/gmem_fixed.toml sh -c './drv; echo app_exit=$?'   # init restored
timeout 300 flock -o $L $NEUT -p $N/gmem_fixed.toml sh -c './vadd; echo app_exit=$?'  # cudart
# self-redirect check: same without --driver (segfaults)
timeout 90 flock -o $L $N/venv/bin/python -m neutrino.cli -p $N/gmem_fixed.toml --python $N/venv/bin/python \
  --tracedir $N/trace-nodrv sh -c './drv; echo app_exit=$?'
# llama.cpp, graphs off, baseline then Neutrino on rope_norm
timeout 300 flock -o $L env GGML_CUDA_DISABLE_GRAPHS=1 $LB -m $MODEL -p 0 -n 16 -r 3 -o csv
timeout 900 flock -o $L $NEUT -p $N/gmem_fixed.toml -k rope_norm env GGML_CUDA_DISABLE_GRAPHS=1 \
  sh -c "$LB -m $MODEL -p 0 -n 16 -r 1 -o csv; echo app_exit=\$?"
