#!/bin/bash
# neu_one.sh CELL TOOL VAR TAG: one run of a Neutrino tool on a cell. TOOL block_sched |
# program_progress | gmem_bytes; VAR stock (Neutrino's own storage) | port (gpu-maps) | base (no tool)
cd "$(dirname "$0")"; . ./cells.sh
C=$1; TOOL=$2; VAR=$3; TAG=$4; cell_setup $C || exit 2
NS=/home/jetson/src/bpftime-gpu-work/proto/neut-stock; NO=/home/jetson/src/bpftime-gpu-work/proto/neut
X7=/home/jetson/src/bpftime-gpu-work/proto/x7
B=${GMB:-/home/jetson/src/bpftime-gpu-work/builds/gm-dev}
O=$PWD/out/$TAG; TD=$PWD/ntrace/$TAG
rm -rf -- "/home/jetson/src/bpftime-gpu-work/proto/mw/out/${TAG:?}" "/home/jetson/src/bpftime-gpu-work/proto/mw/ntrace/${TAG:?}"; mkdir -p $O $TD
L=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
t0=$(date +%s.%N)
case $VAR in
  base) ( cd $VDIR && timeout -k 10 ${TMO:-900} flock -o $L $VCMD ) > $O/client.log 2>&1 ;;
  stock)
    case $TOOL in block_sched) P=block_sched ;; *) P=$X7/t/${TOOL}_stock.toml ;; esac
    ( cd $VDIR && timeout -k 10 ${TMO:-900} flock -o $L env PATH=/usr/local/cuda/bin:$PATH PYTHONPATH=$NS/src \
      $NS/venv/bin/python -m neutrino.cli -p $P -k "$KN" --python $NS/venv/bin/python \
      --driver $NS/realdrv/libnvdrv-real.so --tracedir $TD sh -c "$VCMD; echo client_rc=\$? >&2" ) > $O/client.log 2>&1 ;;
  port)
    case $TOOL in
      block_sched) P=block_sched_stream; ENVX="NEUTRINO_GPUMAPS_STREAM=16 NEUTRINO_GPUMAPS_MIN_ENTRIES=${E:-4194304} NEUTRINO_GPUMAPS_MAX_MB=1024 NEUTRINO_GPUMAPS_DRAIN_US=10000" ;;
      program_progress) P=$X7/t/${TOOL}_port.toml; ENVX="NEUTRINO_GPUMAPS_STREAM=16 NEUTRINO_GPUMAPS_MIN_ENTRIES=${E:-4194304} NEUTRINO_GPUMAPS_MAX_MB=1024 NEUTRINO_GPUMAPS_DRAIN_US=10000" ;;
      gmem_bytes) P=$X7/t/${TOOL}_port.toml; ENVX="NEUTRINO_GPUMAPS_SUMK=2" ;;
    esac
    ( cd $VDIR && timeout -k 10 ${TMO:-900} flock -o $L env PATH=/usr/local/cuda/bin:$PATH PYTHONPATH=$NO/src $ENVX \
      GPU_MAPS_STREAM_LIB=$B/libgpu_maps_stream_c.so GPU_MAPS_EMIT_LIB=$B/libgpu_maps_emit_c.so \
      $NO/venv/bin/python -m neutrino.cli -p $P -k "$KN" --python $NO/venv/bin/python \
      --driver $NO/realdrv/libnvdrv-real.so --tracedir $TD sh -c "$VCMD; echo client_rc=\$? >&2" ) > $O/client.log 2>&1 ;;
esac
rc=$?
W=$(python3 -c "print(round($(date +%s.%N)-$t0,1))")
if [ $VAR != base ]; then
  cat $TD/*/gpumaps.json > $O/gpumaps.json 2>/dev/null; cat $TD/*/sumk.txt > $O/sumk.txt 2>/dev/null
  grep -h "\[probe\] python failed\|\[exec\]" $TD/*/event.log 2>/dev/null | grep -v backup | sed 's/ param.*//' | sort | uniq -c > $O/probe-events.txt
  du -sh $TD 2>/dev/null | cut -f1 > $O/trace-size.txt
  # timed samples (tags m1-*, m2-*): no count reading (counts were checked in the untimed runs;
  # reading the stock files of hot takes over 10 minutes)
  case $TAG in m[12]-*) NOCOUNT=1 ;; esac
  if [ -n "${NOCOUNT:-}" ]; then :
  elif [ $TOOL = block_sched ] && [ $VAR = stock ]; then python3 -I /home/jetson/src/bpftime-gpu-work/proto/nb/count_neut.py $TD > $O/counts.json 2> $O/counts.err
  elif [ $TOOL != block_sched ]; then python3 -I $X7/read_out.py $TOOL $VAR $TD $O > $O/counts.json 2> $O/counts.err; fi
fi
[ "${KEEP:-0}" = 1 ] || rm -rf -- "/home/jetson/src/bpftime-gpu-work/proto/mw/ntrace/${TAG:?}"
echo "$TAG rc=$rc wall=${W}s region_ms=$(metric $O/client.log) $(grep -o 'client_rc=[0-9]*' $O/client.log | tail -1) exec=$(grep -c '\[exec\]' $O/probe-events.txt 2>/dev/null) trace=$(cat $O/trace-size.txt 2>/dev/null) $(head -c 300 $O/counts.json 2>/dev/null) $(head -c 300 $O/gpumaps.json 2>/dev/null)"
