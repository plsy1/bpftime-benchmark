#!/bin/bash
# run_nl.sh PASS (RULES-so.md): lud -s 2048 with block_sched under Neutrino: stock, gpu-maps before
# (libs gm-pre-so, patcher before), gpu-maps after (libs gm-dev 72c7774, patcher with gpumaps.py);
# libs: the new libraries with the old patcher; 3 runs of each item per pass, interleaved.
set -u
P=/home/jetson/src/bpftime-gpu-work/proto; O=$P/nl/out-$1; mkdir -p $O
L=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
KN=_Z12lud_internalPfii; RB=/home/jetson/src/workloads/rodinia-bin
NS=$P/neut-stock; NO=$P/neut; B=/home/jetson/src/bpftime-gpu-work/builds
[ "$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_cur_freq)" = 1728000 ] || { echo "clocks"; exit 3; }
ITEMS="stock before libs after"; [ "${2:-}" = rev ] && ITEMS="after libs before stock"
for r in 1 2 3; do for v in $ITEMS; do
  TD=$O/ntrace-$v-$r; mkdir -p $TD
  case $v in
    stock) SRC=$NS/src; PY=$NS; P1=block_sched; X="" ;;
    before) SRC=$P/neut-pre-so/src; PY=$NO; P1=block_sched_stream; GL=$B/gm-pre-so ;;
    libs) SRC=$P/neut-pre-so/src; PY=$NO; P1=block_sched_stream; GL=$B/gm-dev ;;
    after) SRC=$NO/src; PY=$NO; P1=block_sched_stream; GL=$B/gm-dev ;;
  esac
  [ $v != stock ] && X="NEUTRINO_GPUMAPS_STREAM=16 NEUTRINO_GPUMAPS_MIN_ENTRIES=${E:-4194304} NEUTRINO_GPUMAPS_MAX_MB=1024 NEUTRINO_GPUMAPS_DRAIN_US=10000 GPU_MAPS_STREAM_LIB=$GL/libgpu_maps_stream_c.so GPU_MAPS_EMIT_LIB=$GL/libgpu_maps_emit_c.so"
  ( cd $RB && timeout -k 10 600 flock -o $L env PATH=/usr/local/cuda/bin:$PATH PYTHONPATH=$SRC $X $PY/venv/bin/python -m neutrino.cli -p $P1 -k "$KN" --python $PY/venv/bin/python --driver $PY/realdrv/libnvdrv-real.so --tracedir $TD $RB/lud -s 2048 ) > $O/$v-$r.log 2>&1
  rc=$?
  rec=$(cat $TD/*/gpumaps.json 2>/dev/null | python3 -I -c 'import sys,json
for l in sys.stdin:
    if l.strip(): d=json.loads(l); print("records", d["records"], "drops", d["drops"])' 2>/dev/null)
  [ $v = stock ] && rec="files $(find $TD -path '*result*' -type f | wc -l)"
  echo "$v run$r rc=$rc $(grep -o 'Time consumed(ms): [0-9.]*' $O/$v-$r.log | tail -1) $rec"
done; done
