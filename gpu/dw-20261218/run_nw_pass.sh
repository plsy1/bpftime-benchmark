#!/bin/bash
# run_nw_pass.sh PASS [rev] (../nw/RULES-nw.md): mul_mat_vec_q tg 16, -r 3: base, ns, ch, gm, gmr, gmr0
cd "$(dirname "$0")"
P=$1
LB=/home/jetson/src/workloads/llama.cpp/build-ptx87/bin/llama-bench
MODEL=/home/jetson/src/workloads/models/tinyllama-1.1b-chat-v1.0.Q4_K_M.gguf
K='_Z13mul_mat_vec_qIL9ggml_type12ELi1ELb1ELb0ELb0EEvPKvS2_PKi31ggml_cuda_mm_fusion_args_devicePfj5uint3jjjS7_jjjS7_jjjj'
echo "pass $P $(date '+%F %T')"
[ "$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_cur_freq)" = 1728000 ] && [ "$(cat /sys/class/devfreq/17000000.gpu/cur_freq)" = 1020000000 ] || { echo "clocks not fixed"; exit 3; }
ITEMS="base ns ch gm gmp gmr"
[ "$2" = rev ] && ITEMS=$(echo $ITEMS | tr ' ' '\n' | tac | tr '\n' ' ')
for it in $ITEMS; do
  TAG=w$P-mmvq-$it
  case $it in
    base) timeout -k 10 1800 flock -o /tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock env GGML_CUDA_DISABLE_GRAPHS=1 $LB -m $MODEL -r ${R:-3} -p 0 -n 16 -o json > gm-out/$TAG.stdout 2>&1
          echo "$TAG rc=$? ts=$(grep -o '"avg_ts": [0-9.]*' gm-out/$TAG.stdout | cut -d' ' -f2)" ;;
    ns) TMO=1800 ./run_tool.sh bsx $TAG ns $K 16 tg ${R:-3} ;;
    ch) TMO=1800 ./run_tool.sh bsx $TAG orig $K 16 tg ${R:-3} ;;
    gm) EXTRA="BSX_MIN_ENTRIES=16777216 BSX_MAX_MB=1024" TMO=1800 ./run_tool.sh bsx $TAG gm $K 16 tg ${R:-3} ;;
    gmp|gmr|gmr0) EXTRA="BSX_MIN_ENTRIES=16777216 BSX_MAX_MB=1024 BSX_EXIT_FN=bsx_exit_$it" TMO=1800 ./run_tool.sh bsx $TAG gm $K 16 tg ${R:-3} ;;
  esac
done
echo "pass $P done $(date '+%F %T')"
