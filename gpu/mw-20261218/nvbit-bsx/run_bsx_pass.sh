#!/bin/bash
# run_bsx_pass.sh PASS [rev]: one timed pass of RULES-bsx.md
cd "$(dirname "$0")"
P=$1
LB=/home/jetson/src/workloads/llama.cpp/build-ptx87/bin/llama-bench
MODEL=/home/jetson/src/workloads/models/tinyllama-1.1b-chat-v1.0.Q4_K_M.gguf
KM='_Z13mul_mat_vec_qIL9ggml_type12ELi1ELb1ELb0ELb0EEvPKvS2_PKi31ggml_cuda_mm_fusion_args_devicePfj5uint3jjjS7_jjjS7_jjjj'
KR='_Z9rope_normILb1ELb0Ef6__halfEvPKT1_PT2_iiiiiiiiiiiPKifff14rope_corr_dimsfPKfPKlib'
echo "pass $P $(date '+%F %T') cpu5=$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_cur_freq) gpu=$(cat /sys/class/devfreq/17000000.gpu/cur_freq)"
[ "$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_cur_freq)" = 1728000 ] && [ "$(cat /sys/class/devfreq/17000000.gpu/cur_freq)" = 1020000000 ] || { echo "clocks not fixed"; exit 3; }
ITEMS=""
for c in mmvq rope; do for it in base empty ns orig gm gmw; do ITEMS="$ITEMS $c:$it"; done; done
[ "$2" = rev ] && ITEMS=$(echo $ITEMS | tr ' ' '\n' | tac | tr '\n' ' ')
for x in $ITEMS; do
  c=${x%%:*}; it=${x#*:}; TAG=b$P-$c-$it
  if [ $c = mmvq ]; then N=16; K=$KM; else N=128; K=$KR; fi
  if [ $it = base ]; then
    timeout -k 10 1800 flock -o /tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock env GGML_CUDA_DISABLE_GRAPHS=1 $LB -m $MODEL -r 5 -p 0 -n $N -o json > gm-out/$TAG.stdout 2>&1
    echo "$TAG rc=$? ts=$(grep -o '"avg_ts": [0-9.]*' gm-out/$TAG.stdout | cut -d' ' -f2)"
  elif [ $it = gm ]; then
    EXTRA="BSX_MIN_ENTRIES=16777216 BSX_MAX_MB=1024" TMO=1800 ./run_tool.sh bsx $TAG gm $K $N tg 5
  else
    TMO=1800 ./run_tool.sh bsx $TAG $it $K $N tg 5
  fi
done
echo "pass $P done $(date '+%F %T')"
