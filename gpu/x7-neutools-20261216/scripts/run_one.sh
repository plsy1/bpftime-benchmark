#!/bin/bash
# run_one.sh TOOL VAR(stock|port|base) KERNEL(ropeh|mmq14) WL(tg|pp) REPS TAG [COUNT=1]: one llama-bench
# under Neutrino (stock copy or ours) with a tool of x7/t, or no tool (base). COUNT=1 reads the
# outputs into runs/NAME/counts.json; the stock trace and raw records are removed afterwards.
set -u
X=/home/jetson/src/bpftime-gpu-work/proto/x7
NS=/home/jetson/src/bpftime-gpu-work/proto/neut-stock; NO=/home/jetson/src/bpftime-gpu-work/proto/neut
B=/home/jetson/src/bpftime-gpu-work/builds/x5f-5442de08b/gpu_maps
LB=/home/jetson/src/workloads/llama.cpp/build-ptx87/bin/llama-bench
MODEL=/home/jetson/src/workloads/models/tinyllama-1.1b-chat-v1.0.Q4_K_M.gguf
TOOL=$1; VAR=$2; K=$3; WL=$4; REPS=$5; TAG=$6; COUNT=${7:-1}
case $K in
  ropeh) KN=_Z9rope_normILb1ELb0Ef6__halfEvPKT1_PT2_iiiiiiiiiiiPKifff14rope_corr_dimsfPKfPKlib ;;
  mmq14) KN=_Z9mul_mat_qIL9ggml_type14ELi128ELb0EL9ggml_prec30ELb0EEvPKcS3_PKiS5_PK25ggml_cuda_mm_id_tile_specPfS9_PKf11ggml_glu_opfSB_SB_5uint3iiiiiSD_SD_iiiSD_SD_iiiSD_ ;;
esac
case $WL in tg) ARGS="-p 0 -n 128" ;; pp) ARGS="-p 512 -n 0" ;; esac
N=$TAG-$TOOL-$VAR-$K-$WL; O=$X/runs/$N; TD=$X/trace/$N
rm -rf -- "/home/jetson/src/bpftime-gpu-work/proto/x7/runs/${N:?}" "/home/jetson/src/bpftime-gpu-work/proto/x7/trace/${N:?}"; mkdir -p $O $TD
case $VAR in
  base|base-b) timeout -k 10 1500 env GGML_CUDA_DISABLE_GRAPHS=1 $LB -m $MODEL -r $REPS -o json $ARGS > $O/client.log 2>&1
        echo "client_rc=$?" >> $O/client.log ;;
  stock) ( cd $O && PATH=/usr/local/cuda/bin:$PATH PYTHONPATH=$NS/src timeout -k 10 3600 \
        $NS/venv/bin/python -m neutrino.cli -p $X/t/${TOOL}_stock.toml -k "$KN" --python $NS/venv/bin/python \
        --driver $NS/realdrv/libnvdrv-real.so --tracedir $TD \
        env GGML_CUDA_DISABLE_GRAPHS=1 sh -c "$LB -m $MODEL -r $REPS -o json $ARGS; echo client_rc=\$? >&2" ) > $O/client.log 2>&1 ;;
  port) case $TOOL in
          tensorop) ENVX="NEUTRINO_GPUMAPS_PERTHREAD=16384" ;;
          gmem_bytes) ENVX="NEUTRINO_GPUMAPS_SUMK=2" ;;
          program_progress) ENVX="NEUTRINO_GPUMAPS_STREAM=16" ;;
          dmat) ENVX="NEUTRINO_GPUMAPS_STREAM=24" ;;
        esac
        case $TOOL in program_progress|dmat) ENVX="$ENVX NEUTRINO_GPUMAPS_MIN_ENTRIES=4194304 NEUTRINO_GPUMAPS_MAX_MB=1024 NEUTRINO_GPUMAPS_DRAIN_US=10000"
          [ $COUNT = 1 ] && ENVX="$ENVX NEUTRINO_GPUMAPS_RAW=$TD/raw.bin" ;; esac
        ( cd $O && env PATH=/usr/local/cuda/bin:$PATH PYTHONPATH=$NO/src $ENVX GPU_MAPS_STREAM_LIB=$B/libgpu_maps_stream_c.so \
        GPU_MAPS_EMIT_LIB=$B/libgpu_maps_emit_c.so timeout -k 10 3600 \
        $NO/venv/bin/python -m neutrino.cli -p $X/t/${TOOL}_port.toml -k "$KN" --python $NO/venv/bin/python \
        --driver $NO/realdrv/libnvdrv-real.so --tracedir $TD \
        env GGML_CUDA_DISABLE_GRAPHS=1 sh -c "$LB -m $MODEL -r $REPS -o json $ARGS; echo client_rc=\$? >&2" ) > $O/client.log 2>&1 ;;
esac
if [ $VAR != base ] && [ $VAR != base-b ]; then
  cat $TD/*/gpumaps.json > $O/gpumaps.json 2>/dev/null; cat $TD/*/sumk.txt > $O/sumk.txt 2>/dev/null
  grep -h "gpu_maps\]" $TD/*/event.log > $O/gpumaps-events.txt 2>/dev/null
  grep -h "\[probe\] python failed\|\[exec\]" $TD/*/event.log | grep -v backup | sed 's/ param.*//' | sort | uniq -c > $O/probe-events.txt 2>/dev/null
  for k in $TD/*/kernel/*/; do grep -q "$KN" $k/kernel.info 2>/dev/null && cp $k/probed.ptx $O/probed.ptx 2>/dev/null; done
  du -sh $TD 2>/dev/null | cut -f1 > $O/trace-size.txt
  [ $COUNT = 1 ] && python3 -I $X/read_out.py $TOOL $VAR $TD $O > $O/counts.json 2> $O/counts.err
fi
[ "${KEEP:-0}" = 1 ] || rm -rf -- "/home/jetson/src/bpftime-gpu-work/proto/x7/trace/${N:?}"
echo "$N $(grep -o 'client_rc=[0-9]*' $O/client.log | tail -1) $(grep -o '"samples_ts": \[[^]]*\]' $O/client.log) trace=$(cat $O/trace-size.txt 2>/dev/null) probed=$(grep -c '\[exec\]' $O/probe-events.txt 2>/dev/null) $(cat $O/counts.json 2>/dev/null | head -c 600)"
