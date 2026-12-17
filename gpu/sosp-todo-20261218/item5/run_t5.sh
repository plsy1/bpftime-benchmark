#!/bin/bash
# run_t5.sh PASS [rev] (SOSP to-do item 5, RULES-t5.md): NVBit's mem_trace on mul_mat_vec_q, tg 16
# tokens (about 278 M records of 288 bytes, 80 GB), llama-bench -r 3: NVBit's empty calls, NVBit's
# channel, the record stream in drop mode, the record stream in wait mode (gpu-maps fc23b78).
cd /home/jetson/src/bpftime-gpu-work/proto/nvbit
P=$1
K='_Z13mul_mat_vec_qIL9ggml_type12ELi1ELb1ELb0ELb0EEvPKvS2_PKi31ggml_cuda_mm_fusion_args_devicePfj5uint3jjjS7_jjjS7_jjjj'
[ "$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_cur_freq)" = 1728000 ] && [ "$(cat /sys/class/devfreq/17000000.gpu/cur_freq)" = 1020000000 ] || { echo "clocks not fixed"; exit 3; }
IT="empty orig gm gmw"; [ "$2" = rev ] && IT="gmw gm orig empty"
echo "t5 pass $P $(date '+%F %T')"
for m in $IT; do
  EXTRA="MTX_MIN_ENTRIES=${T5_E:-4194304} MTX_MAX_MB=${T5_MB:-256}" TMO=3600 ./run_tool.sh mtx t5-$P-$m $m "$K" 16 tg 3 | cut -c1-400
done
echo "t5 pass $P done $(date '+%F %T')"
