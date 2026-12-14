#!/bin/bash
# run_ll.sh (RULES-ll.md): launchlate, gpu_ext's form and the port (pairing on the CPU), on R2.
# From run_gx.sh (RULES-gx.md).
# From run_rt.sh (RULES-rt.md): run_meas3.sh with the builds p0 and l3 as item suffixes. run_meas.sh: one serial pass of the prototype's
# llama.cpp measurement (proto/map-model). Items WORKLOAD:VARIANT, run in an
# order shuffled per pass (seed = the label). Board state before and after
# every item; timed items wait (at most 40 min) for apt's daily services.
# Usage: timeout -k 30 10800 bash run_meas.sh PASS_LABEL
set -u
W=/home/jetson/src/bpftime-gpu-work
M=$W/proto/ll
T=$W/proto/tools
PASS=${1:?pass label}; shift
STAMP=$(date +%Y%m%d-%H%M%S)
OUT=$M/out/$PASS-$STAMP
mkdir -p $OUT
exec > >(tee -a "$OUT/driver.log") 2>&1
LB=/home/jetson/src/workloads/llama.cpp/build-ptx87/bin/llama-bench
MODEL=/home/jetson/src/workloads/models/tinyllama-1.1b-chat-v1.0.Q4_K_M.gguf
THREADS=524288
ITEMS_ALL="pp:base pp:base-aa pp:up-only pp:ll-orig pp:ll-port tg:base tg:base-aa tg:up-only tg:ll-orig tg:ll-port"
ITEMS="${*:-$ITEMS_ALL}"
ORDER=$(python3 -I -c "import random,sys; it=sys.argv[2:]; random.Random(sys.argv[1]).shuffle(it); print(' '.join(it))" "$PASS" $ITEMS)

state() {
  echo "  time $(date '+%F %T') cpu5=$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_cur_freq)/$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_min_freq) gpu=$(cat /sys/devices/platform/bus@0/17000000.gpu/devfreq/17000000.gpu/cur_freq) load=$(cut -d' ' -f1-3 /proc/loadavg)"
  echo "  mem $(free -m | awk '/^Mem:/{print "used="$3" avail="$7}')  shm: $(ls /dev/shm | grep -E '^bpftime' | tr '\n' ' ')"
  echo "  apt: $(for u in apt-daily.service apt-daily-upgrade.service; do printf '%s=%s ' $u "$(systemctl is-active $u)"; done)"
  echo "  busiest:"; ps -eo pid,pcpu,etime,args --sort=-pcpu | grep -v -e 'stream-json' -e 'ps -eo' | sed -n '2,5p' | cut -c1-150 | sed 's/^/    /'
}
clocks_ok() {
  [ "$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_cur_freq)" = 1728000 ] &&
  [ "$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_min_freq)" = 1728000 ] &&
  [ "$(cat /sys/devices/platform/bus@0/17000000.gpu/devfreq/17000000.gpu/cur_freq)" = 1020000000 ]
}
apt_busy() { systemctl is-active -q apt-daily.service || systemctl is-active -q apt-daily-upgrade.service || pgrep -x 'apt|apt-get|unattended-upgr|dpkg' > /dev/null; }
wait_apt() {
  local i=0
  while apt_busy && [ $i -lt 240 ]; do [ $i -eq 0 ] && echo "  waiting for apt $(date +%T)"; sleep 10; i=$((i+1)); done
  [ $i -gt 0 ] && echo "  apt wait ended $(date +%T) after $((i*10)) s"
  return 0
}

echo "ll pass $PASS $STAMP, order: $ORDER"
clocks_ok || { echo "clocks not fixed (jetson_clocks): nothing run"; state; exit 3; }
BUILD=$W/builds/r2-4cdabd4c6
PL=; for l in ptxpass_kprobe_entry ptxpass_kretprobe ptxpass_kprobe_memcapture; do PL=$PL${PL:+:}$BUILD/attach/nv_attach_impl/pass/$l/lib$l.so; done
CUDALIB=/home/jetson/src/workloads/llama.cpp/build-ptx87/bin/libggml-cuda.so.1.0.0
CUDART=/usr/local/cuda-13.2/targets/sbsa-linux/lib/libcudart.so.13.2.86  # cudaLaunchKernel at 0x77ff8 (vaddr = file offset)
WLENV="GGML_CUDA_DISABLE_GRAPHS=1"  # A3: graphs off for every item of both workloads
for item in $ORDER; do
  wl=${item%%:*}; var=${item##*:}
  case $wl in
    pp) ARGS="-p 512 -n 0" ;;
    tg) ARGS="-p 0 -n 128" ;;
  esac
  NOAG=; EXD=$M; LDR=./pt_loader_ll
  WENV=$WLENV
  VENV="BPFTIME_PTXPASS_LIBRARIES=$PL BPFTIME_CUDA_MODULE_CACHE_DIR=$M/cache $WENV"
  C0=; C1=
  case $var in
    base|base-aa) NOAG=1; EXD=$T; LDR=./pt_loader; OBJ=$T/bpf/noop_test.bpf.o; VENV="$WENV" ;;
    up-only) OBJ=$M/bpf/uponly.bpf.o ;;
    ll-orig) OBJ=$M/bpf/launchlate.orig.bpf.o ;;
    ll-port) OBJ=$M/bpf/launchlate.port.bpf.o ;;
    *) echo "unknown item $item"; continue ;;
  esac
  if [ -z "$NOAG" ]; then C0=$($M/clk/gtcal r) || { echo "gtcal failed: nothing run"; exit 5; }; fi
  SEXTRA="PT_UPROBE_PATH=$CUDART PT_UPROBE_OFF=0x77ff8 PT_VICTIM_COMM=llama-bench PT_KERNEL_LIB=$CUDALIB PT_KERNEL_VADDR=0x3b80330 PT_LAUNCH_LIB=$CUDART PT_LAUNCH_VADDR=0x77ff8 PT_GT_RAW_OFFSET_NS=${C0%% *} PT_DRAIN_US=10000"
  vtag=$var
  N=ll-$PASS-$STAMP-$wl-$vtag
  wait_apt
  clocks_ok || { echo "clocks changed: stopping"; state; exit 4; }
  echo "===== ITEM $item ($N) start obj=$OBJ gtcal_before='$C0'"
  state
  t0=$(date +%s)
  GPU_BUILD=$BUILD NO_AGENT=$NOAG VIC_ENV="$VENV" SRV_ENV="BPFTIME_MAP_GPU_THREAD_COUNT=$THREADS $SEXTRA" SPDLOG_LEVEL=info \
    timeout -k 10 1500 bash $W/run.sh $N $EXD "$LDR $OBJ $W/runs/$N" "$LB -m $MODEL -r 5 -o json $ARGS" 1400 1300 4 > $OUT/$wl-$vtag.run.txt 2>&1
  echo "===== ITEM $item rc=$? wall=$(( $(date +%s) - t0 ))s $(grep -h client_rc $W/runs/$N/meta.txt) passlines=$(grep -c "$BUILD/attach/nv_attach_impl/pass" $W/runs/$N/client.log)"
  ln -sfn $W/runs/$N $OUT/run-$wl-$vtag
  if [ -z "$NOAG" ]; then C1=$($M/clk/gtcal r); echo "  gtcal_after='$C1'"; cat $W/runs/$N/ll.json 2>/dev/null | cut -c1-600 | sed 's/^/  /'; fi
  grep -h '"samples_ts"' $W/runs/$N/client.log | sed 's/^/  /'
  state
  sleep 5
done
echo "ll pass $PASS done $(date '+%F %T')"
