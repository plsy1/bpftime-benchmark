#!/bin/bash
# build_gx.sh (RULES-gx.md): gpu_ext's threadhist and kernelretsnoop, original maps and ported
set -eu
cd "$(dirname "$0")"
W=/home/jetson/src/bpftime-gpu-work
LIBBPF_DIR=$W/step0/e7-llama/.libbpf
INC="-I$LIBBPF_DIR -I$W/third_party/libbpf/include/uapi -I$W/third_party/vmlinux/arm64 -I."
FLAGS="-g -O2 -target bpf -D__TARGET_ARCH_arm64 $INC -idirafter /usr/lib/llvm-15/lib/clang/15.0.7/include -idirafter /usr/local/include -idirafter /usr/include/aarch64-linux-gnu -idirafter /usr/include"
mkdir -p bpf
for t in threadhist kernelretsnoop; do for f in orig port; do
  clang-15 $FLAGS -c src/$t.$f.bpf.c -o bpf/$t-$f.bpf.o; echo bpf/$t-$f.bpf.o
done; done
