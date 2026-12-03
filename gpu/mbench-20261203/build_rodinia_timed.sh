#!/bin/bash
# hotspot and srad_v2 with a region timer only (rodinia-timer.patch: gettimeofday at
# the start of the compute region and a print after its existing sync; no sync added).
set -u
M=/home/jetson/src/bpftime-gpu-work/proto/mbench/rodinia-timed
O=/home/jetson/src/workloads/rodinia-bin
N=/usr/local/cuda/bin/nvcc
G="-O3 -gencode arch=compute_87,code=[sm_87,compute_87] -DcudaThreadSynchronize=cudaDeviceSynchronize"
b() { local name=$1 dir=$2; shift 2; ( cd $M/$dir && $N $G "$@" -o $O/$name ) > $O/$name.build.log 2>&1 && echo "built $name" || { echo "FAILED $name"; tail -5 $O/$name.build.log; }; }
b hotspot_t hotspot hotspot.cu
b srad_t srad srad.cu
