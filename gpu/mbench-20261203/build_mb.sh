#!/bin/bash
# build_mb.sh CELL MANGLED_NAME  (more benchmarks, 2026-12-03): the floors and the
# five maps' minimal probes (../srec/pt_mo5.bpf.c, unchanged) on one kernel,
# into bpf/{empty,empty2,mo1530..mo1534}_CELL.bpf.o; same flags as ../srec/build_srec.sh.
set -eu
cd "$(dirname "$0")"
W=/home/jetson/src/bpftime-gpu-work
LIBBPF_DIR=$W/step0/e7-llama/.libbpf
INC="-I$LIBBPF_DIR -I$W/third_party/libbpf/include/uapi -I$W/third_party/vmlinux/arm64 -I."
FLAGS="-g -O2 -target bpf -D__TARGET_ARCH_arm64 $INC -idirafter /usr/lib/llvm-15/lib/clang/15.0.7/include -idirafter /usr/local/include -idirafter /usr/include/aarch64-linux-gnu -idirafter /usr/include"
C=$1; K=$2
mkdir -p bpf
KD="-DPT_KNAME=\"$K\""
clang-15 $FLAGS "$KD" -DPT_EXIT_ONLY -c ../tools/pt_empty.bpf.c -o bpf/empty_$C.bpf.o
clang-15 $FLAGS "$KD" -c ../tools/pt_empty.bpf.c -o bpf/empty2_$C.bpf.o
for m in 1530 1531 1532 1533 1534; do
	clang-15 $FLAGS "$KD" -DMO_MAP=$m -c ../srec/pt_mo5.bpf.c -o bpf/mo${m}_$C.bpf.o
done
ls bpf/*_$C.bpf.o | tr '\n' ' '; echo
