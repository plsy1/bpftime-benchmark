#!/bin/bash
# build_bpf.sh: gpu_ext's threadhist and kernelretsnoop (orig maps and ported, ../gx/src) on each cell's kernel
set -eu
cd "$(dirname "$0")"; . ./cells.sh
R=_Z9rope_normILb1ELb0Ef6__halfEvPKT1_PT2_iiiiiiiiiiiPKifff14rope_corr_dimsfPKfPKlib
W=/home/jetson/src/bpftime-gpu-work; LIBBPF_DIR=$W/step0/e7-llama/.libbpf
INC="-I$LIBBPF_DIR -I$W/third_party/libbpf/include/uapi -I$W/third_party/vmlinux/arm64 -I$W/proto/gx/src"
FLAGS="-g -O2 -target bpf -D__TARGET_ARCH_arm64 $INC -idirafter /usr/lib/llvm-15/lib/clang/15.0.7/include -idirafter /usr/local/include -idirafter /usr/include/aarch64-linux-gnu -idirafter /usr/include"
mkdir -p bpfsrc bpf
for c in ${CELLS:-hot ludi csg}; do cell_setup $c; for t in threadhist kernelretsnoop; do for f in orig port; do
  grep -q "$R" $W/proto/gx/src/$t.$f.bpf.c
  sed "s|$R|$KN|g" $W/proto/gx/src/$t.$f.bpf.c > bpfsrc/$t.$f.$c.bpf.c
  clang-15 $FLAGS -c bpfsrc/$t.$f.$c.bpf.c -o bpf/$t-$f-$c.bpf.o
done; done; done
ls bpf
