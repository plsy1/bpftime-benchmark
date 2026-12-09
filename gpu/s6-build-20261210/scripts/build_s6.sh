#!/bin/bash
# build_s6.sh (RULES-s6.md, 2026-12-10): the kept-path cell's probe (ppk): ../srec/pt_srec.bpf.c
# on RoPE-K, the record stream (1534), lane 0 of every warp, 32-B records, no check counters;
# the flags of ../srec/build_srec.sh part 1 without REC_CHK.
set -eu
cd "$(dirname "$0")"
W=/home/jetson/src/bpftime-gpu-work
LIBBPF_DIR=$W/step0/e7-llama/.libbpf
INC="-I$LIBBPF_DIR -I$W/third_party/libbpf/include/uapi -I$W/third_party/vmlinux/arm64 -I../srec"
FLAGS="-g -O2 -target bpf -D__TARGET_ARCH_arm64 $INC -idirafter /usr/lib/llvm-15/lib/clang/15.0.7/include -idirafter /usr/local/include -idirafter /usr/include/aarch64-linux-gnu -idirafter /usr/include"
mkdir -p bpf
clang-15 $FLAGS -DPT_SET_ROPEK -DREC_MODE=REC_REC -DREC_MAPTYPE=1534 -mcpu=v3 -DREC_SZ=32 -DREC_VS=32 -DREC_MAX=16 -DREC_RATE=REC_WARP -c ../srec/pt_srec.bpf.c -o bpf/k_p_w.bpf.o
llvm-objdump-15 -h bpf/k_p_w.bpf.o | grep -o 'k[a-z]*probe/[^ ]*' | sort -u | cut -c1-80
