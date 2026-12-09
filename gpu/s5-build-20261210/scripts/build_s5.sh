#!/bin/bash
# build_s5.sh (RULES-s5.md, 2026-12-10): commit 2's end-to-end probe (pt_ins.bpf.c) on llama.cpp
# mul_mat_vec_q (tg), the flags of ../optck/build_ok.sh.
set -eu
cd "$(dirname "$0")"
W=/home/jetson/src/bpftime-gpu-work
LIBBPF_DIR=$W/step0/e7-llama/.libbpf
INC="-I$LIBBPF_DIR -I$W/third_party/libbpf/include/uapi -I$W/third_party/vmlinux/arm64 -I."
FLAGS="-g -O2 -target bpf -D__TARGET_ARCH_arm64 $INC -idirafter /usr/lib/llvm-15/lib/clang/15.0.7/include -idirafter /usr/local/include -idirafter /usr/include/aarch64-linux-gnu -idirafter /usr/include"
KMMVQ='_Z13mul_mat_vec_qIL9ggml_type12ELi1ELb1ELb0ELb0EEvPKvS2_PKi31ggml_cuda_mm_fusion_args_devicePfj5uint3jjjS7_jjjS7_jjjj'
mkdir -p bpf
clang-15 $FLAGS "-DPT_KNAME=\"$KMMVQ\"" -c pt_ins.bpf.c -o bpf/ins1533_tgk.bpf.o
llvm-objdump-15 -h bpf/ins1533_tgk.bpf.o | grep -o 'k[a-z]*probe/[^ ]*' | sort -u | cut -c1-60
