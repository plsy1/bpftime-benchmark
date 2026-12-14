#!/bin/bash
# build_ll.sh (RULES-ll.md): launchlate orig and port, the uprobe alone, and pt_loader_ll
set -eu
cd "$(dirname "$0")"
W=/home/jetson/src/bpftime-gpu-work
LIBBPF_DIR=$W/step0/e7-llama/.libbpf
INC="-I$LIBBPF_DIR -I$W/third_party/libbpf/include/uapi -I$W/third_party/vmlinux/arm64 -I."
FLAGS="-g -O2 -target bpf -D__TARGET_ARCH_arm64 $INC -idirafter /usr/lib/llvm-15/lib/clang/15.0.7/include -idirafter /usr/local/include -idirafter /usr/include/aarch64-linux-gnu -idirafter /usr/include"
mkdir -p bpf
for f in launchlate.orig launchlate.port uponly; do
  clang-15 $FLAGS -c src/$f.bpf.c -o bpf/$f.bpf.o; echo bpf/$f.bpf.o
done
clang-15 $FLAGS -c dbg/funcip.bpf.c -o dbg/funcip.bpf.o
cc -g -O2 -Wall -I$LIBBPF_DIR pt_loader_ll.c $LIBBPF_DIR/libbpf.a -lelf -lz -ldl -o pt_loader_ll
echo pt_loader_ll
