#!/bin/bash
# build_fix.sh: ladder probes for the fixed part (empty pair, lane check only); nowrite and full are copied.
set -eu
cd "$(dirname "$0")"
W=/home/jetson/src/bpftime-gpu-work
LIBBPF_DIR=$W/step0/e7-llama/.libbpf
INC="-I$LIBBPF_DIR -I$W/third_party/libbpf/include/uapi -I$W/third_party/vmlinux/arm64 -I$W/proto/tools -I../nb"
FLAGS="-g -O2 -target bpf -D__TARGET_ARCH_arm64 $INC -idirafter /usr/lib/llvm-15/lib/clang/15.0.7/include -idirafter /usr/local/include -idirafter /usr/include/aarch64-linux-gnu -idirafter /usr/include"
mkdir -p bpf
for v in empty lane; do clang-15 $FLAGS -DPT_SET_MMVQ -DKN=K_MMVQ -c pt_bs_$v.bpf.c -o bpf/bs-mmvq-$v.bpf.o; done
cp ../gate/bpf/bs-mmvq-nowrite.bpf.o ../nb/bpf/bs-mmvq.bpf.o bpf/
ls bpf
