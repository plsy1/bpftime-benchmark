#!/bin/bash
# build_nb.sh (RULES-nb.md): our block_sched port for the two kernels
set -eu
cd "$(dirname "$0")"
W=/home/jetson/src/bpftime-gpu-work
LIBBPF_DIR=$W/step0/e7-llama/.libbpf
INC="-I$LIBBPF_DIR -I$W/third_party/libbpf/include/uapi -I$W/third_party/vmlinux/arm64 -I$W/proto/tools -I."
FLAGS="-g -O2 -target bpf -D__TARGET_ARCH_arm64 $INC -idirafter /usr/lib/llvm-15/lib/clang/15.0.7/include -idirafter /usr/local/include -idirafter /usr/include/aarch64-linux-gnu -idirafter /usr/include"
mkdir -p bpf
for k in ROPEK MMVQ; do
  clang-15 $FLAGS -DPT_SET_$k -DKN=K_$k -c pt_bs.bpf.c -o bpf/bs-$(echo $k | tr A-Z a-z).bpf.o; echo bpf/bs-$(echo $k | tr A-Z a-z).bpf.o
done
