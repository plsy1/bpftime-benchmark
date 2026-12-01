#!/bin/bash
# Builds the probes of RULES-rcost.md (2026-12-01) into bpf/, with the flags of ../rec/build_rec.sh.
set -eu
cd "$(dirname "$0")"
W=/home/jetson/src/bpftime-gpu-work
FLAGS="-g -O2 -target bpf -D__TARGET_ARCH_arm64 -I$W/step0/e7-llama/.libbpf -I$W/third_party/libbpf/include/uapi -I$W/third_party/vmlinux/arm64 -I. -idirafter /usr/lib/llvm-15/lib/clang/15.0.7/include -idirafter /usr/local/include -idirafter /usr/include/aarch64-linux-gnu -idirafter /usr/include"
mkdir -p bpf
mk() { local n=$1 set=$2 mode=$3 rate=$4; clang-15 $FLAGS -DPT_SET_$set -DRC_MODE=RC_$mode -DRC_RATE=RC_$rate -c pt_rc.bpf.c -o bpf/$n.bpf.o; echo bpf/$n.bpf.o; }
fl() { clang-15 $FLAGS -DPT_SET_$2 -DPT_EXIT_ONLY -c ../tools/pt_empty.bpf.c -o bpf/$1.bpf.o; echo bpf/$1.bpf.o; }
for s in MMVQ ROPEK; do
  l=$(echo $s | tr A-Z a-z)
  fl empty_$l $s
  mk none_t_$l $s NONE THREAD
  mk call_t_$l $s CALL THREAD
  mk none_w_$l $s NONE WARP
  mk call_w_$l $s CALL WARP
done
fl empty_test TEST
