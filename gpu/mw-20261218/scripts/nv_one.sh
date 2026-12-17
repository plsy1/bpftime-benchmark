#!/bin/bash
# nv_one.sh CELL TOOL MODE TAG: one run of an NVBit tool (icx, mtx, bsx; or TOOL=none) on a cell
cd "$(dirname "$0")"; . ./cells.sh
C=$1; T=$2; M=$3; TAG=$4; cell_setup $C || exit 2
NV=/home/jetson/src/bpftime-gpu-work/proto/nvbit
U=$(echo $T | tr a-z A-Z); mkdir -p out
if [ $T = none ]; then PRE=; else PRE="LD_PRELOAD=$NV/build-tools/$T/$T.so ${U}_MODE=$M ${U}_OUT=$PWD/out/$TAG.json ${U}_LOG=$PWD/out/$TAG.log GM_KERNEL=$KN"; fi
t0=$(date +%s.%N)
( cd $VDIR && timeout -k 10 ${TMO:-900} flock -o /tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock env PATH=/usr/local/cuda/bin:$PATH $PRE ${EXTRA:-} $VCMD ) > out/$TAG.stdout 2>&1
rc=$?
echo "$TAG rc=$rc wall=$(python3 -c "print(round($(date +%s.%N)-$t0,1))")s region_ms=$(metric out/$TAG.stdout) $(head -c 400 out/$TAG.json 2>/dev/null)"
