#!/bin/bash
# build_bpf.sh: block_sched with its record stream in wait-when-full mode (map flag 1 << 30)
set -eu
cd "$(dirname "$0")"
W=/home/jetson/src/bpftime-gpu-work
LIBBPF_DIR=$W/step0/e7-llama/.libbpf
INC="-I$LIBBPF_DIR -I$W/third_party/libbpf/include/uapi -I$W/third_party/vmlinux/arm64 -I$W/proto/tools -I../nb"
FLAGS="-g -O2 -target bpf -D__TARGET_ARCH_arm64 $INC -idirafter /usr/lib/llvm-15/lib/clang/15.0.7/include -idirafter /usr/local/include -idirafter /usr/include/aarch64-linux-gnu -idirafter /usr/include"
mkdir -p bpf
clang-15 $FLAGS -DPT_SET_MMVQ -DKN=K_MMVQ -c pt_bs_wait.bpf.c -o bpf/bs-mmvq-wait.bpf.o
clang-15 $FLAGS -DPT_SET_ROPEK -DKN=K_ROPEK -c pt_bs_wait.bpf.c -o bpf/bs-ropek-wait.bpf.o
ls -la bpf
