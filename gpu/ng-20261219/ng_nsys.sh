#!/bin/bash
# ng_nsys.sh CELL MODE TAG (RULES-ng.md): one NVBit block_sched run under nsys -t cuda
cd /home/jetson/src/bpftime-gpu-work/proto/mw; . ./cells.sh
C=$1; M=$2; TAG=$3; cell_setup $C || exit 2
H=/home/jetson/src/bpftime-gpu-work/proto/ng; NV=/home/jetson/src/bpftime-gpu-work/proto/nvbit; mkdir -p $H/out
ENVS="BSX_MODE=$M,BSX_OUT=$H/out/$TAG.json,GM_KERNEL=$KN"
[ $M = gm ] && ENVS="$ENVS,BSX_MIN_ENTRIES=16777216,BSX_MAX_MB=1024"
( cd $VDIR && timeout -k 10 900 flock -o /tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock \
  env PATH=/usr/local/cuda/bin:$PATH /usr/local/bin/nsys profile -t cuda -s none --cpuctxsw=none -f true -o $H/out/$TAG -e "$ENVS" bash -c "LD_PRELOAD=$NV/build-tools/bsx/bsx.so:\$LD_PRELOAD exec $VCMD" ) > $H/out/$TAG.stdout 2>&1
echo "$TAG rc=$? $(grep -oE 'Region[^0-9]*[0-9.]+|Time consumed[^0-9]*[0-9.]+' $H/out/$TAG.stdout | tail -1) $(cat $H/out/$TAG.json 2>/dev/null | cut -c1-160)"
