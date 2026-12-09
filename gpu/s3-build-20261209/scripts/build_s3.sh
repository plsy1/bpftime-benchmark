#!/bin/bash
# build_s3.sh (RULES-s3.md, 2026-12-09): mo1530l (1530, the exit uses the value) on FAISS's
# l2SelectMinK, for gate G2 (d); the source and flags of ../optck/build_ok.sh, the kernel name of
# ../mbench/bpf/mo1530_fsel.bpf.o. Untimed.
set -eu
cd "$(dirname "$0")"
W=/home/jetson/src/bpftime-gpu-work
LIBBPF_DIR=$W/step0/e7-llama/.libbpf
INC="-I$LIBBPF_DIR -I$W/third_party/libbpf/include/uapi -I$W/third_party/vmlinux/arm64 -I../optck"
FLAGS="-g -O2 -target bpf -D__TARGET_ARCH_arm64 $INC -idirafter /usr/lib/llvm-15/lib/clang/15.0.7/include -idirafter /usr/local/include -idirafter /usr/include/aarch64-linux-gnu -idirafter /usr/include"
K='_ZN5faiss3gpu12l2SelectMinKIifLi32ELi2ELi128EEEvNS0_6TensorIT0_Li2ELb1ElNS0_6traits16DefaultPtrTraitsEEENS2_IS3_Li1ELb1ElS5_EES6_NS2_IlLi2ELb1ElS5_EEiS3_'
mkdir -p bpf
clang-15 $FLAGS "-DPT_KNAME=\"$K\"" -DOK_PROBE=1 -c ../optck/pt_ok.bpf.c -o bpf/mo1530l_fsel.bpf.o
llvm-objdump-15 -h bpf/mo1530l_fsel.bpf.o | grep -o 'k[a-z]*probe/[^ ]*' | sort -u
