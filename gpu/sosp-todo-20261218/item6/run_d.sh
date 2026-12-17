#!/bin/bash
# run_d.sh PASS [ITEMS...] (SOSP to-do item 6, RULES-d.md): kernelretsnoop (bpftime's 1527 against
# our 1534) and block_sched (Neutrino's own storage, ours on bpftime, ours on Neutrino) in one round
# on one build: bpftime builds/wf-wip, gpu-maps fc23b78 (builds/gm-dev). llama.cpp, graphs off,
# llama-bench -r 5. Items WL:VAR, order shuffled per pass (seed = the label).
set -u
W=/home/jetson/src/bpftime-gpu-work; D=$W/proto/sosp
BUILD=$W/builds/wf-wip; GML=$W/builds/gm-dev
NEU=$W/proto/neut-stock; NEUO=$W/proto/neut
L=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
PASS=${1:?pass}; shift
STAMP=$(date +%Y%m%d-%H%M%S); OUT=$D/out-d/$PASS-$STAMP; mkdir -p $OUT
exec > >(tee -a "$OUT/driver.log") 2>&1
LB=/home/jetson/src/workloads/llama.cpp/build-ptx87/bin/llama-bench
MODEL=/home/jetson/src/workloads/models/tinyllama-1.1b-chat-v1.0.Q4_K_M.gguf
K_ROPEK=_Z9rope_normILb1ELb0Ef6__halfEvPKT1_PT2_iiiiiiiiiiiPKifff14rope_corr_dimsfPKfPKlib
K_MMVQ=_Z13mul_mat_vec_qIL9ggml_type12ELi1ELb1ELb0ELb0EEvPKvS2_PKi31ggml_cuda_mm_fusion_args_devicePfj5uint3jjjS7_jjjS7_jjjj
ALL="pp:base pp:krs-orig pp:krs-port pp:neut-ropek pp:port-ropek pp:ours-ropek tg:base tg:krs-orig tg:krs-port tg:neut-ropek tg:port-ropek tg:ours-ropek tg:neut-mmvq tg:port-mmvq tg:ours-mmvq"
ITEMS="${*:-$ALL}"
ORDER=$(python3 -I -c "import random,sys; it=sys.argv[2:]; random.Random(sys.argv[1]).shuffle(it); print(' '.join(it))" "$PASS" $ITEMS)
clk() { [ "$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_cur_freq)" = 1728000 ] && [ "$(cat /sys/class/devfreq/17000000.gpu/cur_freq)" = 1020000000 ]; }
echo "d pass $PASS $STAMP order: $ORDER"; clk || { echo "clocks not fixed"; exit 3; }
PL=; for l in ptxpass_kprobe_entry ptxpass_kretprobe ptxpass_kprobe_memcapture; do PL=$PL${PL:+:}$BUILD/attach/nv_attach_impl/pass/$l/lib$l.so; done
for item in $ORDER; do
  wl=${item%%:*}; var=${item##*:}
  case $wl in pp) ARGS="-p 512 -n 0" ;; tg) ARGS="-p 0 -n 128" ;; esac
  case $var in *ropek) KN=$K_ROPEK ;; *mmvq) KN=$K_MMVQ ;; *) KN= ;; esac
  N=d-$PASS-$STAMP-$wl-$var; R=$W/runs/$N; mkdir -p $R
  clk || { echo "clocks changed: stop"; exit 4; }
  t0=$(date +%s)
  case $var in
    base) timeout -k 10 1500 flock -o $L env GGML_CUDA_DISABLE_GRAPHS=1 $LB -m $MODEL -r ${REPS:-5} -o json $ARGS > $R/client.log 2>&1 ;;
    neut-*) TD=$D/ntrace/$N
      ( cd $R && timeout -k 10 3000 flock -o $L env PATH=/usr/local/cuda/bin:$PATH PYTHONPATH=$NEU/src \
        $NEU/venv/bin/python -m neutrino.cli -p block_sched -k "$KN" --python $NEU/venv/bin/python \
        --driver $NEU/realdrv/libnvdrv-real.so --tracedir $TD \
        env GGML_CUDA_DISABLE_GRAPHS=1 sh -c "$LB -m $MODEL -r ${REPS:-5} -o json $ARGS; echo client_rc=\$? >&2" ) > $R/client.log 2>&1
      python3 -I $W/proto/nb/count_neut.py $TD > $R/neut.json 2> $R/neut.err; rm -rf -- "/home/jetson/src/bpftime-gpu-work/proto/sosp/ntrace/${N:?}" ;;
    ours-*) TD=$D/ntrace/$N; E=4194304; [ $var = ours-mmvq ] && E=67108864
      ( cd $R && timeout -k 10 3000 flock -o $L env PATH=/usr/local/cuda/bin:$PATH PYTHONPATH=$NEUO/src NEUTRINO_GPUMAPS_STREAM=16 \
        GPU_MAPS_STREAM_LIB=$GML/libgpu_maps_stream_c.so GPU_MAPS_EMIT_LIB=$GML/libgpu_maps_emit_c.so \
        NEUTRINO_GPUMAPS_MIN_ENTRIES=$E NEUTRINO_GPUMAPS_MAX_MB=1024 NEUTRINO_GPUMAPS_DRAIN_US=10000 \
        $NEUO/venv/bin/python -m neutrino.cli -p block_sched_stream -k "$KN" --python $NEUO/venv/bin/python \
        --driver $NEUO/realdrv/libnvdrv-real.so --tracedir $TD \
        env GGML_CUDA_DISABLE_GRAPHS=1 sh -c "$LB -m $MODEL -r ${REPS:-5} -o json $ARGS; echo client_rc=\$? >&2" ) > $R/client.log 2>&1
      cat $TD/*/gpumaps.json > $R/gpumaps.json 2>/dev/null; rm -rf -- "/home/jetson/src/bpftime-gpu-work/proto/sosp/ntrace/${N:?}" ;;
    port-*|krs-*) rmdir $R
      VENV="BPFTIME_PTXPASS_LIBRARIES=$PL BPFTIME_CUDA_MODULE_CACHE_DIR=$D/cache BPFTIME_SHM_MEMORY_MB=1024 GGML_CUDA_DISABLE_GRAPHS=1"
      case $var in
        port-*) E=4194304; [ $var = port-mmvq ] && E=67108864; OBJ=$W/proto/nb/bpf/bs-${var#port-}.bpf.o
          SX="BPFTIME_SHM_MEMORY_MB=1024 PT_DRAIN_US=10000 PT_REC_SZ=16 BPFTIME_GPU_REC_MIN_ENTRIES=$E BPFTIME_GPU_REC_MAX_MB=1024" ;;
        krs-orig) OBJ=$W/proto/gx/bpf/kernelretsnoop-orig.bpf.o; SX="BPFTIME_SHM_MEMORY_MB=1024 PT_DRAIN_US=10000 PT_REC_SZ=32" ;;
        krs-port) OBJ=$W/proto/gx/bpf/kernelretsnoop-port.bpf.o  # the stream sized to hold a whole pp run (gx addendum 2)
          SX="BPFTIME_SHM_MEMORY_MB=1024 PT_DRAIN_US=10000 PT_REC_SZ=32 BPFTIME_GPU_REC_MIN_ENTRIES=2162688 BPFTIME_GPU_REC_MAX_MB=1024" ;;
      esac
      GPU_BUILD=$BUILD VIC_ENV="$VENV" SRV_ENV="BPFTIME_MAP_GPU_THREAD_COUNT=524288 $SX" SPDLOG_LEVEL=info \
        timeout -k 10 1500 flock -o $L bash $W/run.sh $N $W/proto/srec "./pt_loader_srec $OBJ $W/runs/$N" "$LB -m $MODEL -r ${REPS:-5} -o json $ARGS" 1400 1300 4 > $OUT/$wl-$var.run.txt 2>&1 ;;
  esac
  echo "== $item rc=$? wall=$(( $(date +%s) - t0 ))s $(grep -o '"samples_ts": \[[^]]*\]' $R/client.log | head -1) $(grep -o 'client_rc=[0-9]*' $R/client.log | tail -1)"
  ln -sfn $R $OUT/run-$wl-$var
done
echo "d pass $PASS done $(date '+%F %T')"
