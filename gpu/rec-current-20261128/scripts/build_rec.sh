#!/bin/bash
# Builds the record tools of RULES-rec-current.md (2026-11-28): bpf/<name>.bpf.o
# from pt_rec.bpf.c, with the Makefile's BPFFLAGS (as build_hs.sh), plus the
# probe floor empty1_<set> from ../tools/pt_empty.bpf.c (-DPT_EXIT_ONLY).
set -eu
cd "$(dirname "$0")"
W=/home/jetson/src/bpftime-gpu-work
FLAGS="-g -O2 -target bpf -D__TARGET_ARCH_arm64 -I$W/step0/e7-llama/.libbpf -I$W/third_party/libbpf/include/uapi -I$W/third_party/vmlinux/arm64 -I. -idirafter /usr/lib/llvm-15/lib/clang/15.0.7/include -idirafter /usr/local/include -idirafter /usr/include/aarch64-linux-gnu -idirafter /usr/include"
mkdir -p bpf
mk() { # name set mode [flags...]
	local n=$1 set=$2 mode=$3; shift 3
	clang-15 $FLAGS -DPT_SET_$set -DREC_MODE=REC_$mode "$@" -c pt_rec.bpf.c -o bpf/$n.bpf.o
	echo bpf/$n.bpf.o
}
fl() { # floor: name set
	clang-15 $FLAGS -DPT_SET_$2 -DPT_EXIT_ONLY -c ../tools/pt_empty.bpf.c -o bpf/$1.bpf.o
	echo bpf/$1.bpf.o
}
# k1: pt_victim, untimed; 32-B records with sequence and check words (fetch-add: -mcpu=v3)
K="-mcpu=v3 -DREC_CHK -DREC_SZ=32 -DREC_VS=32"
mk k_rec TEST REC $K -DREC_MAX=16
mk k_te TEST REC $K -DREC_MAX=16 -DREC_ENTRY
mk k_w TEST REC $K -DREC_MAX=16 -DREC_RATE=REC_WARP
mk k_drop1 TEST REC $K -DREC_MAX=1
mk k_over TEST REC -mcpu=v3 -DREC_CHK -DREC_SZ=40 -DREC_VS=32 -DREC_MAX=16
mk k_2s SPIN REC $K -DREC_MAX=512
# p32: rms_norm
mk r_decl_288 RMS DECL -DREC_MAX=288
mk r_none_288 RMS NONE -DREC_MAX=288
mk r_rec_288 RMS REC -DREC_MAX=288
mk r_drop1 RMS REC -DREC_MAX=1
mk r_drop16 RMS REC -DREC_MAX=16
mk r_none_te_288 RMS NONE -DREC_MAX=288 -DREC_ENTRY
mk r_rec_te_288 RMS REC -DREC_MAX=288 -DREC_ENTRY
mk r_none_w_288 RMS NONE -DREC_MAX=288 -DREC_RATE=REC_WARP
mk r_rec_w_288 RMS REC -DREC_MAX=288 -DREC_RATE=REC_WARP
mk r_sz16v128 RMS REC -DREC_MAX=288 -DREC_VS=128 -DREC_SZ=16
mk r_sz56v128 RMS REC -DREC_MAX=288 -DREC_VS=128 -DREC_SZ=56
mk r_sz128v128 RMS REC -DREC_MAX=288 -DREC_VS=128 -DREC_SZ=128
mk r_krs RMS REC -DREC_MAX=16 -DREC_VS=1024 -DREC_SZ=56
fl empty1_rms RMS
# pp: RoPE-K
mk p_decl_16 ROPEK DECL -DREC_MAX=16
mk p_none_16 ROPEK NONE -DREC_MAX=16
mk p_rec_16 ROPEK REC -DREC_MAX=16
mk p_none_w_16 ROPEK NONE -DREC_MAX=16 -DREC_RATE=REC_WARP
mk p_rec_w_16 ROPEK REC -DREC_MAX=16 -DREC_RATE=REC_WARP
mk p_gx ROPEK REC -DREC_MAX=44 -DREC_VS=32 -DREC_SZ=32 -DREC_RATE=REC_WARP
mk p_krs ROPEK REC -DREC_MAX=16 -DREC_VS=1024 -DREC_SZ=56
fl empty1_ropek ROPEK
# tg: mul_mat_vec_q
mk g_decl_16 MMVQ DECL -DREC_MAX=16
mk g_none_w_16 MMVQ NONE -DREC_MAX=16 -DREC_RATE=REC_WARP
mk g_rec_w_16 MMVQ REC -DREC_MAX=16 -DREC_RATE=REC_WARP
mk g_none_t_16 MMVQ NONE -DREC_MAX=16
mk g_rec_t_16 MMVQ REC -DREC_MAX=16
fl empty1_mmvq MMVQ
# ldr: four kernels, global thread 0
mk l_none_leader LLAMA4 NONE -DREC_MAX=131072 -DREC_RATE=REC_LEADER
mk l_rec_leader LLAMA4 REC -DREC_MAX=131072 -DREC_RATE=REC_LEADER
# part D: declared maps, no victim
mk d_decl_16 RMS DECL -DREC_MAX=16
mk d_decl_gx RMS DECL -DREC_MAX=44 -DREC_VS=32
# P2: a 64 MiB ARRAY, then a 1527 map
clang-15 $FLAGS -DPT_SET_RMS -c p2.bpf.c -o bpf/p2_array.bpf.o
echo bpf/p2_array.bpf.o
# addendum 1 (2026-11-28): the zero point of rec-gx (lane 0, 32-B record, the gx map)
mk p_none_gx ROPEK NONE -DREC_MAX=44 -DREC_VS=32 -DREC_SZ=32 -DREC_RATE=REC_WARP
