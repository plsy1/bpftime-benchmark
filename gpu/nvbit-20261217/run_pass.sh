#!/bin/bash
# run_pass.sh PASS [rev]: one timed pass of RULES-nvbit.md (14 runs; rev: reverse order)
cd "$(dirname "$0")"
P=$1
R=_Z9rope_normILb1ELb0Ef6__halfEvPKT1_PT2_iiiiiiiiiiiPKifff14rope_corr_dimsfPKfPKlib
LB=/home/jetson/src/workloads/llama.cpp/build-ptx87/bin/llama-bench
MODEL=/home/jetson/src/workloads/models/tinyllama-1.1b-chat-v1.0.Q4_K_M.gguf
echo "pass $P $(date '+%F %T') cpu5=$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_min_freq) gpu=$(cat /sys/devices/platform/bus@0/17000000.gpu/devfreq/17000000.gpu/min_freq 2>/dev/null)"
ITEMS=""
for wl in tg pp; do for it in base icx-empty icx-orig icx-gm mtx-empty mtx-orig mtx-gm; do ITEMS="$ITEMS $wl:$it"; done; done
[ "$2" = rev ] && ITEMS=$(echo $ITEMS | tr ' ' '\n' | tac | tr '\n' ' ')
for x in $ITEMS; do
  wl=${x%%:*}; it=${x#*:}; TAG=p$P-$wl-$it
  if [ $wl = pp ]; then N=512; else N=128; fi
  if [ $it = base ]; then
    if [ $wl = pp ]; then A="-p 512 -n 0"; else A="-p 0 -n 128"; fi
    timeout -k 10 1800 flock -o /tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock env GGML_CUDA_DISABLE_GRAPHS=1 $LB -m $MODEL -r 5 $A -o json > gm-out/$TAG.stdout 2>&1
    echo "$TAG rc=$? ts=$(grep -o '"avg_ts": [0-9.]*' gm-out/$TAG.stdout | cut -d' ' -f2)"
  else
    T=${it%%-*}; M=${it#*-}
    EXTRA="MTX_MIN_ENTRIES=262144 MTX_MAX_MB=1024" TMO=1800 ./run_tool.sh $T $TAG $M $R $N $wl 5
  fi
done
echo "pass $P done $(date '+%F %T')"
