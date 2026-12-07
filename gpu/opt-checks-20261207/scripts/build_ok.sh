#!/bin/bash
# build_ok.sh (RULES-ok.md, 2026-12-07): the probes of the optimization checks on lud_internal
# (ludi) and llama.cpp mul_mat_vec_q (tgk). The floors and five minimal probes are 12-03's
# objects, copied byte for byte from ../mbench/bpf (their patched PTX then has 12-06's shas);
# mo1530l and mo1531k are new (pt_ok.bpf.c), same flags as ../mbench/build_mb.sh.
set -eu
cd "$(dirname "$0")"
W=/home/jetson/src/bpftime-gpu-work
LIBBPF_DIR=$W/step0/e7-llama/.libbpf
INC="-I$LIBBPF_DIR -I$W/third_party/libbpf/include/uapi -I$W/third_party/vmlinux/arm64 -I."
FLAGS="-g -O2 -target bpf -D__TARGET_ARCH_arm64 $INC -idirafter /usr/lib/llvm-15/lib/clang/15.0.7/include -idirafter /usr/local/include -idirafter /usr/include/aarch64-linux-gnu -idirafter /usr/include"
KMMVQ='_Z13mul_mat_vec_qIL9ggml_type12ELi1ELb1ELb0ELb0EEvPKvS2_PKi31ggml_cuda_mm_fusion_args_devicePfj5uint3jjjS7_jjjS7_jjjj'
mkdir -p bpf
for C in ludi tgk; do
	for o in empty empty2 mo1530 mo1531 mo1532 mo1533 mo1534; do
		cp ../mbench/bpf/${o}_$C.bpf.o bpf/
	done
done
for C in ludi tgk; do
	case $C in ludi) K=_Z12lud_internalPfii ;; tgk) K=$KMMVQ ;; esac
	clang-15 $FLAGS "-DPT_KNAME=\"$K\"" -DOK_PROBE=1 -c pt_ok.bpf.c -o bpf/mo1530l_$C.bpf.o
	clang-15 $FLAGS "-DPT_KNAME=\"$K\"" -DOK_PROBE=2 -c pt_ok.bpf.c -o bpf/mo1531k_$C.bpf.o
done
ls bpf | tr '\n' ' '; echo
