# cells.sh: the workloads of the multi-workload round (sourced). cell -> command, cwd, kernel
RB=/home/jetson/src/workloads/rodinia-bin; RD=/home/jetson/src/workloads/rodinia-data
MB=/home/jetson/src/bpftime-gpu-work/proto/mbench
LT=/home/jetson/src/workloads/llama.cpp/build-ptx87/bin; TM=/home/jetson/src/workloads/models/train; TT=/home/jetson/src/workloads/models/train-text
cell_setup() {
  case $1 in
    hot)  VCMD="$RB/hotspot_t 1024 2 1000 $RD/temp_1024 $RD/power_1024 /dev/null"; VDIR=$RB; KN=_Z14calculate_tempiPfS_S_iiiiffffff ;;
    ludi) VCMD="$RB/lud -s 2048"; VDIR=$RB; KN=_Z12lud_internalPfii ;;
    csg)  VCMD="$MB/cutlass/mb_cutlass sgemm 90"; VDIR=$MB/cutlass; KN=$(cat /home/jetson/src/bpftime-gpu-work/proto/mw/k_csg.txt) ;;
    # small forms for the per-instruction NVBit tools (the full forms do not finish under them)
    hots) VCMD="$RB/hotspot_t 1024 2 20 $RD/temp_1024 $RD/power_1024 /dev/null"; VDIR=$RB; KN=_Z14calculate_tempiPfS_S_iiiiffffff ;;
    luds) VCMD="$RB/lud -s 512"; VDIR=$RB; KN=_Z12lud_internalPfii ;;
    csgs) VCMD="$MB/cutlass/mb_cutlass sgemm 1"; VDIR=$MB/cutlass; KN=$(cat /home/jetson/src/bpftime-gpu-work/proto/mw/k_csg.txt) ;;
    # coverage cells (12-18): irregular access, tensor cores, training
    fivf) VCMD="$MB/faiss/mb_faiss ivf 200000 1024 16 25 1024 32"; VDIR=$MB/faiss; KN=$(cat /home/jetson/src/bpftime-gpu-work/proto/mw/k_fivf.txt) ;;
    chg)  VCMD="$MB/cutlass/mb_cutlass hgemm 80"; VDIR=$MB/cutlass; KN=$(cat /home/jetson/src/bpftime-gpu-work/proto/mw/k_chg.txt) ;;
    bp)   VCMD="$RB/backprop 1048560"; VDIR=$RB; KN=_Z24bpnn_adjust_weights_cudaPfiS_iS_S_ ;;
    ft)   export GGML_CUDA_DISABLE_GRAPHS=1; VCMD="$LT/llama-finetune --file $TT/wiki-ft.raw -ngl 999 --model $TM/stories110M-f32.gguf -c 256 -b 256 -ub 256 -epochs 1 -fa off"; VDIR=$TM; KN=$(cat /home/jetson/src/bpftime-gpu-work/proto/mw/k_ft.txt 2>/dev/null) ;;
    # the finetune's backward loss kernel (8,192 threads, 121 launches): for the per-record tools
    ftb)  export GGML_CUDA_DISABLE_GRAPHS=1; VCMD="$LT/llama-finetune --file $TT/wiki-ft.raw -ngl 999 --model $TM/stories110M-f32.gguf -c 256 -b 256 -ub 256 -epochs 1 -fa off"; VDIR=$TM; KN=_Z27cross_entropy_loss_back_f32ILb1EEvPKfS1_S1_Pfi ;;
    # small forms (2 KB of text, one or two steps) for NVBit's per-instruction tools
    fts)  export GGML_CUDA_DISABLE_GRAPHS=1; VCMD="$LT/llama-finetune --file $TT/wiki-fts.raw -ngl 999 --model $TM/stories110M-f32.gguf -c 256 -b 256 -ub 256 -epochs 1 -fa off"; VDIR=$TM; KN=$(cat /home/jetson/src/bpftime-gpu-work/proto/mw/k_ft.txt) ;;
    ftbs_old) export GGML_CUDA_DISABLE_GRAPHS=1; VCMD="$LT/llama-finetune --file $TT/wiki-fts.raw -ngl 999 --model $TM/stories110M-f32.gguf -c 256 -b 256 -ub 256 -epochs 1 -fa off"; VDIR=$TM; KN=_Z27cross_entropy_loss_back_f32ILb1EEvPKfS1_S1_Pfi ;;
    fivfs) VCMD="$MB/faiss/mb_faiss ivf 200000 1024 16 1 1024 32"; VDIR=$MB/faiss; KN=$(cat /home/jetson/src/bpftime-gpu-work/proto/mw/k_fivf.txt) ;;
    chgs) VCMD="$MB/cutlass/mb_cutlass hgemm 1"; VDIR=$MB/cutlass; KN=$(cat /home/jetson/src/bpftime-gpu-work/proto/mw/k_chg.txt) ;;
    ftbs) export GGML_CUDA_DISABLE_GRAPHS=1; VCMD="$LT/llama-finetune --file $TT/wiki-fts2.raw -ngl 999 --model $TM/stories110M-f32.gguf -c 256 -b 256 -ub 256 -epochs 1 -fa off"; VDIR=$TM; KN=_Z27cross_entropy_loss_back_f32ILb1EEvPKfS1_S1_Pfi ;;
    # a cuBLAS tensor-core GEMM of the finetune (closed-source library kernel), one step
    ftg)  export GGML_CUDA_DISABLE_GRAPHS=1; VCMD="$LT/llama-finetune --file $TT/wiki-fts.raw -ngl 999 --model $TM/stories110M-f32.gguf -c 256 -b 256 -ub 256 -epochs 1 -fa off"; VDIR=$TM; KN=_ZN7cutlass7Kernel2I52cutlass_80_tensorop_s1688gemm_256x128_16x3_tn_align4EEvNT_6ParamsE ;;
    *) return 1 ;;
  esac
}
metric() { grep -oE '^(Region-ms|Time consumed\(ms\)): [0-9.]+|^MB-METRIC ms=[0-9.]+' "$1" | tail -1 | grep -oE '[0-9.]+$'; }
