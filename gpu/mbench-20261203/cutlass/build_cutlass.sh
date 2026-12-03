#!/bin/bash
# mb_cutlass: CUTLASS 0383f97 headers, SASS sm_87 + PTX compute_87 (bpftime patches the PTX)
set -eu
cd "$(dirname "$0")"
/usr/local/cuda/bin/nvcc -O3 -std=c++17 --expt-relaxed-constexpr -gencode 'arch=compute_87,code=[sm_87,compute_87]' -I/home/jetson/src/workloads/cutlass/include -I/home/jetson/src/workloads/cutlass/tools/util/include mb_cutlass.cu -o mb_cutlass
