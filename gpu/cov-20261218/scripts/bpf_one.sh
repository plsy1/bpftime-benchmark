#!/bin/bash
# bpf_one.sh CELL ITEM TAG: one bpftime run on a cell. ITEM base | empty | th-orig | th-port | krs-orig | krs-port
# (gpu_ext's threadhist / kernelretsnoop: bpftime's maps 1502 / 1527 against ours 1532 / 1534)
cd "$(dirname "$0")"; . ./cells.sh
C=$1; IT=$2; TAG=$3; cell_setup $C || exit 2
W=/home/jetson/src/bpftime-gpu-work; BUILD=${GPU_BUILD:-/home/jetson/src/bpftime-proto-70f7/build-cuda}
case $C in hot) THR=1893376 ;; ludi) THR=4194304 ;; csg) THR=65536 ;; fivf) THR=2097152 ;; chg) THR=131072 ;; bp) THR=16777216 ;; ft) THR=24576000 ;; ftb) THR=8192 ;; ftg) THR=65536 ;; fts) THR=24576000 ;; esac
PL=; for l in ptxpass_kprobe_entry ptxpass_kretprobe ptxpass_kprobe_memcapture; do PL=$PL${PL:+:}$BUILD/attach/nv_attach_impl/pass/$l/lib$l.so; done
VENV="BPFTIME_PTXPASS_LIBRARIES=$PL BPFTIME_CUDA_MODULE_CACHE_DIR=$PWD/cache BPFTIME_SHM_MEMORY_MB=${SHMMB:-1024} CUDA_MODULE_LOADING=EAGER"
SEXTRA="BPFTIME_SHM_MEMORY_MB=${SHMMB:-1024}"; NOAG=; EXD=$W/proto/tools; LDR=./pt_loader
case $IT in
  base) NOAG=1; OBJ=$W/proto/tools/bpf/noop_test.bpf.o; VENV= ; SEXTRA= ;;
  empty) OBJ=$W/proto/mbench/bpf/empty_$C.bpf.o ;;
  th-orig|th-port) OBJ=$PWD/bpf/threadhist-${IT#th-}-$C.bpf.o ;;
  krs-orig|krs-port) OBJ=$PWD/bpf/kernelretsnoop-${IT#krs-}-$C.bpf.o; EXD=$W/proto/srec; LDR=./pt_loader_srec
    SEXTRA="$SEXTRA PT_DRAIN_US=10000 PT_REC_SZ=32"
    [ $IT = krs-port ] && SEXTRA="$SEXTRA BPFTIME_GPU_REC_MIN_ENTRIES=${E:-16777216} BPFTIME_GPU_REC_MAX_MB=1024" ;;
esac
N=mw-$TAG-$(date +%H%M%S)
t0=$(date +%s.%N)
GPU_BUILD=$BUILD NO_AGENT=$NOAG VIC_ENV="$VENV" SRV_ENV="BPFTIME_MAP_GPU_THREAD_COUNT=$THR $SEXTRA" SPDLOG_LEVEL=info \
  timeout -k 10 ${TMO:-900} flock -o /tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock \
  bash $W/run.sh $N $EXD "$LDR $OBJ $W/runs/$N" "$VCMD" ${ST:-600} ${VT:-500} 4 > out/$TAG.run.txt 2>&1
rc=$?
mkdir -p out; ln -sfn $W/runs/$N out/$TAG.run
echo "$TAG rc=$rc wall=$(python3 -c "print(round($(date +%s.%N)-$t0,1))")s region_ms=$(metric $W/runs/$N/client.log) $(grep -h client_rc $W/runs/$N/meta.txt) errs=$(grep -c '\]\[error\]' $W/runs/$N/client.log)"
