#!/bin/bash
# RULES-rcost.md addendum 3: bpf/mo<map>_<set>.bpf.o and the entry+exit floor bpf/empty2_<set>.bpf.o
set -eu
cd "$(dirname "$0")"
W=/home/jetson/src/bpftime-gpu-work
FLAGS="-g -O2 -target bpf -D__TARGET_ARCH_arm64 -I$W/step0/e7-llama/.libbpf -I$W/third_party/libbpf/include/uapi -I$W/third_party/vmlinux/arm64 -I. -idirafter /usr/lib/llvm-15/lib/clang/15.0.7/include -idirafter /usr/local/include -idirafter /usr/include/aarch64-linux-gnu -idirafter /usr/include"
mkdir -p bpf
for s in MMVQ ROPEK; do
  l=$(echo $s | tr A-Z a-z)
  clang-15 $FLAGS -DPT_SET_$s -c ../tools/pt_empty.bpf.c -o bpf/empty2_$l.bpf.o; echo bpf/empty2_$l.bpf.o
  for m in 1530 1531 1532 1533; do clang-15 $FLAGS -DPT_SET_$s -DMO_MAP=$m -c pt_mo.bpf.c -o bpf/mo${m}_$l.bpf.o; echo bpf/mo${m}_$l.bpf.o; done
done
