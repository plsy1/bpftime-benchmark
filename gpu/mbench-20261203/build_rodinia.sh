#!/bin/bash
# Rodinia (yuhc/gpu-rodinia 9c10d3e) CUDA programs for the Orin: SASS sm_87 and
# PTX compute_87 (bpftime patches the PTX), their own kernel timers on.
set -u
R=/home/jetson/src/workloads/gpu-rodinia/cuda
O=/home/jetson/src/workloads/rodinia-bin
N=/usr/local/cuda/bin/nvcc
# cudaThreadSynchronize was removed in CUDA 13: the same call by its new name
G="-O3 -gencode arch=compute_87,code=[sm_87,compute_87] -DcudaThreadSynchronize=cudaDeviceSynchronize"
mkdir -p $O
b() { local name=$1 dir=$2; shift 2; ( cd $R/$dir && $N $G "$@" -o $O/$name ) > $O/$name.build.log 2>&1 && echo "built $name" || { echo "FAILED $name"; tail -5 $O/$name.build.log; }; }
b hotspot hotspot hotspot.cu
b pathfinder pathfinder -DTIMING pathfinder.cu -I../util
b needle nw -DTIMING -I../util needle.cu
b gaussian gaussian gaussian.cu
b srad_v2 srad/srad_v2 srad.cu
b lud lud/cuda -DGPU_TIMER -I../common lud.cu lud_kernel.cu ../common/common.c
b backprop backprop backprop_cuda.cu backprop.c facetrain.c imagenet.c -DGPU_TIMER
