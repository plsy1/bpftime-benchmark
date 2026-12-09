#!/bin/bash
# build_s7.sh (RULES-s7.md, 2026-12-10): pt_mo5's 1533 probe (lookup of key 0, add 1) on a map of
# 262,144 entries (the tools' default size), on llama.cpp mul_mat_vec_q; the flags of
# ../mbench/build_mb.sh. pt_big.bpf.c = ../srec/pt_mo5.bpf.c with the 1533 map's max_entries a
# parameter (MO_HASH_MAX).
set -eu
cd "$(dirname "$0")"
W=/home/jetson/src/bpftime-gpu-work
LIBBPF_DIR=$W/step0/e7-llama/.libbpf
INC="-I$LIBBPF_DIR -I$W/third_party/libbpf/include/uapi -I$W/third_party/vmlinux/arm64 -I../srec"
FLAGS="-g -O2 -target bpf -D__TARGET_ARCH_arm64 $INC -idirafter /usr/lib/llvm-15/lib/clang/15.0.7/include -idirafter /usr/local/include -idirafter /usr/include/aarch64-linux-gnu -idirafter /usr/include"
KMMVQ='_Z13mul_mat_vec_qIL9ggml_type12ELi1ELb1ELb0ELb0EEvPKvS2_PKi31ggml_cuda_mm_fusion_args_devicePfj5uint3jjjS7_jjjS7_jjjj'
mkdir -p bpf
clang-15 $FLAGS "-DPT_KNAME=\"$KMMVQ\"" -DMO_MAP=1533 -DMO_HASH_MAX=262144 -c pt_big.bpf.c -o bpf/big1533_tgk.bpf.o
llvm-objdump-15 -h bpf/big1533_tgk.bpf.o | grep -o 'k[a-z]*probe/[^ ]*' | sort -u | cut -c1-60
