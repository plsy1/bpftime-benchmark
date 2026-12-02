#!/bin/bash
# Builds the record-stream tools of RULES-srec.md (2026-12-03): bpf/<name>.bpf.o
# from pt_srec.bpf.c (as ../rec/build_rec.sh), the floors, and pt_loader_srec.
set -eu
cd "$(dirname "$0")"
W=/home/jetson/src/bpftime-gpu-work
LIBBPF_DIR=$W/step0/e7-llama/.libbpf
INC="-I$LIBBPF_DIR -I$W/third_party/libbpf/include/uapi -I$W/third_party/vmlinux/arm64 -I."
FLAGS="-g -O2 -target bpf -D__TARGET_ARCH_arm64 $INC -idirafter /usr/lib/llvm-15/lib/clang/15.0.7/include -idirafter /usr/local/include -idirafter /usr/include/aarch64-linux-gnu -idirafter /usr/include"
mkdir -p bpf
mk() { # name set mode [flags...]
	local n=$1 set=$2 mode=$3; shift 3
	clang-15 $FLAGS -DPT_SET_$set -DREC_MODE=REC_$mode -DREC_MAPTYPE=1534 "$@" -c pt_srec.bpf.c -o bpf/$n.bpf.o
	echo bpf/$n.bpf.o
}
fl() { # floor: name set
	clang-15 $FLAGS -DPT_SET_$2 -DPT_EXIT_ONLY -c ../tools/pt_empty.bpf.c -o bpf/$1.bpf.o
	echo bpf/$1.bpf.o
}
# part 1: 32-B records with a check word; counts in a 1531 sum array
C="-mcpu=v3 -DREC_CHK -DREC_CHK_TYPE=MT_SUM -DREC_NOSEQ -DREC_SZ=32 -DREC_VS=32 -DREC_MAX=16"
mk s_g_chk_t MMVQ REC $C
mk s_g_chk_w MMVQ REC $C -DREC_RATE=REC_WARP
mk s_p_chk_t ROPEK REC $C
mk s_p_chk_w ROPEK REC $C -DREC_RATE=REC_WARP
fl empty1_mmvq MMVQ
fl empty1_ropek ROPEK
cc -g -O2 -Wall $INC pt_loader_srec.c $LIBBPF_DIR/libbpf.a -lelf -lz -o pt_loader_srec
echo pt_loader_srec
# part 2: the five maps' minimal probes, the exit-only and entry+exit floors
for s in MMVQ ROPEK; do
	l=$(echo $s | tr A-Z a-z)
	clang-15 $FLAGS -DPT_SET_$s -DPT_EXIT_ONLY -c ../tools/pt_empty.bpf.c -o bpf/empty_$l.bpf.o; echo bpf/empty_$l.bpf.o
	clang-15 $FLAGS -DPT_SET_$s -c ../tools/pt_empty.bpf.c -o bpf/empty2_$l.bpf.o; echo bpf/empty2_$l.bpf.o
	for m in 1530 1531 1532 1533 1534; do
		clang-15 $FLAGS -DPT_SET_$s -DMO_MAP=$m -c pt_mo5.bpf.c -o bpf/mo${m}_$l.bpf.o; echo bpf/mo${m}_$l.bpf.o
	done
done
