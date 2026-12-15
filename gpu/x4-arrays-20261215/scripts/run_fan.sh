#!/bin/bash
# run_b2.sh PASS [REPS] [ITEMS...] (RULES-b2.md; from nb/run_nb.sh): Neutrino's block_sched vs our port on llama.cpp.
# Items WORKLOAD:VARIANT, order shuffled per pass (seed = label). From run_gx.sh.
# Usage: timeout -k 30 14400 bash run_nb.sh PASS_LABEL 5
set -u
W=/home/jetson/src/bpftime-gpu-work
M=$W/proto/nb; MB1=$W/proto/x4
NEU=$W/proto/neut
PASS=${1:?pass label}; REPS=${2:-5}; shift; shift || true
STAMP=$(date +%Y%m%d-%H%M%S)
OUT=$MB1/out/$PASS-$STAMP
mkdir -p $OUT
exec > >(tee -a "$OUT/driver.log") 2>&1
LB=/home/jetson/src/workloads/llama.cpp/build-ptx87/bin/llama-bench
MODEL=/home/jetson/src/workloads/models/tinyllama-1.1b-chat-v1.0.Q4_K_M.gguf
. /dev/stdin <<<"$(grep -E '^#define K_(ROPEK|MMVQ) ' $W/proto/tools/pt_common.h | sed -E 's/^#define (K_[A-Z]+) (.*)$/\1=\2/')"
ITEMS_ALL="pp:base pp:base-aa pp:port-ropek pp:port-ropek@b1 tg:base tg:base-aa tg:port-ropek tg:port-ropek@b1 tg:port-mmvq tg:port-mmvq@b1 tg:neut-mmvq"
ITEMS="${*:-$ITEMS_ALL}"
ORDER=$(python3 -I -c "import random,sys; it=sys.argv[2:]; random.Random(sys.argv[1]).shuffle(it); print(' '.join(it))" "$PASS" $ITEMS)
state() {
  echo "  time $(date '+%F %T') cpu5=$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_cur_freq)/$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_min_freq) gpu=$(cat /sys/devices/platform/bus@0/17000000.gpu/devfreq/17000000.gpu/cur_freq) load=$(cut -d' ' -f1-3 /proc/loadavg)"
  echo "  mem $(free -m | awk '/^Mem:/{print "used="$3" avail="$7}') disk_avail=$(df -BG --output=avail /home | tail -1)"
  echo "  busiest:"; ps -eo pid,pcpu,etime,args --sort=-pcpu | grep -v -e 'stream-json' -e 'ps -eo' | sed -n '2,4p' | cut -c1-150 | sed 's/^/    /'
}
clocks_ok() {
  [ "$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_cur_freq)" = 1728000 ] &&
  [ "$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_min_freq)" = 1728000 ] &&
  [ "$(cat /sys/devices/platform/bus@0/17000000.gpu/devfreq/17000000.gpu/cur_freq)" = 1020000000 ]
}
apt_busy() { systemctl is-active -q apt-daily.service || systemctl is-active -q apt-daily-upgrade.service || pgrep -x 'apt|apt-get|unattended-upgr|dpkg' > /dev/null; }
wait_apt() { local i=0; while apt_busy && [ $i -lt 240 ]; do sleep 10; i=$((i+1)); done; [ $i -gt 0 ] && echo "  apt wait $((i*10)) s"; return 0; }

echo "b2 pass $PASS $STAMP reps=$REPS, order: $ORDER"
clocks_ok || { echo "clocks not fixed (jetson_clocks): nothing run"; state; exit 3; }
BUILD0=$W/builds/x4-29a2705ab
for item in $ORDER; do
  wl=${item%%:*}; var=${item##*:}
  BUILD=$BUILD0; case $var in *@b1) BUILD=$W/builds/b1b-83daa3cf2 ;; esac
  PL=; for l in ptxpass_kprobe_entry ptxpass_kretprobe ptxpass_kprobe_memcapture; do PL=$PL${PL:+:}$BUILD/attach/nv_attach_impl/pass/$l/lib$l.so; done
  OV=${var%@b1}
  case $wl in pp) ARGS="-p 512 -n 0" ;; tg) ARGS="-p 0 -n 128" ;; esac
  case $OV in *ropek) KN=$K_ROPEK ;; *mmvq*) KN=$K_MMVQ ;; *) KN= ;; esac
  N=b2-$PASS-$STAMP-$wl-$var
  wait_apt
  clocks_ok || { echo "clocks changed: stopping"; state; exit 4; }
  echo "===== ITEM $item ($N) start"
  state
  t0=$(date +%s)
  case $OV in
    base|base-aa)
      mkdir -p $W/runs/$N
      timeout -k 10 1500 env GGML_CUDA_DISABLE_GRAPHS=1 $LB -m $MODEL -r $REPS -o json $ARGS > $W/runs/$N/client.log 2>&1
      rc=$?; echo "client_rc=$rc" > $W/runs/$N/meta.txt ;;
    neut-*)
      mkdir -p $W/runs/$N $M/ntrace; TD=$M/ntrace/$N
      ( cd $W/runs/$N && PATH=/usr/local/cuda/bin:$PATH PYTHONPATH=$NEU/src timeout -k 10 3000 \
        $NEU/venv/bin/python -m neutrino.cli -p block_sched -k "$KN" --python $NEU/venv/bin/python \
        --driver $NEU/realdrv/libnvdrv-real.so --tracedir $TD \
        env GGML_CUDA_DISABLE_GRAPHS=1 sh -c "$LB -m $MODEL -r $REPS -o json $ARGS; echo client_rc=\$? >&2" ) > $W/runs/$N/client.log 2>&1
      rc=$(grep -o 'client_rc=[0-9]*' $W/runs/$N/client.log | tail -1 | cut -d= -f2); echo "client_rc=${rc:-none}" > $W/runs/$N/meta.txt
      python3 -I $M/count_neut.py $TD > $W/runs/$N/neut.json 2> $W/runs/$N/neut.err
      cp $(grep -l "llama-bench" $TD/*/event.log | head -1) $W/runs/$N/event.log 2>/dev/null; gzip -f $W/runs/$N/event.log 2>/dev/null
      rm -rf $TD ;;
    port-*)
      VENV="BPFTIME_PTXPASS_LIBRARIES=$PL BPFTIME_CUDA_MODULE_CACHE_DIR=$M/cache BPFTIME_SHM_MEMORY_MB=1024 GGML_CUDA_DISABLE_GRAPHS=1 ${EXTRA_VENV:-}"
      E=4194304; [ $OV = port-mmvq ] && E=67108864; [ $OV = port-mmvq-s ] && E=262144  # nb A1, b1 A2
      SEXTRA="BPFTIME_SHM_MEMORY_MB=1024 PT_DRAIN_US=10000 PT_REC_SZ=16 BPFTIME_GPU_REC_MIN_ENTRIES=$E BPFTIME_GPU_REC_MAX_MB=1024"; case $OV in port-ropek) SEXTRA="$SEXTRA PT_REC_RAW=$OUT/raw-$wl-$OV.bin" ;; esac
      GPU_BUILD=$BUILD VIC_ENV="$VENV" SRV_ENV="$SEXTRA" SPDLOG_LEVEL=info \
        timeout -k 10 1500 bash $W/run.sh $N $W/proto/srec "./pt_loader_srec $([ $OV = port-fan ] && echo $MB1/fan/fan-ropek.bpf.o || echo $M/bpf/bs-$(echo ${OV#port-} | sed 's/-s$//').bpf.o) $W/runs/$N" "$LB -m $MODEL -r $REPS -o json $ARGS" 1400 1300 4 > $OUT/$wl-${var//@/_}.run.txt 2>&1
      rc=$? ;;
  esac
  echo "===== ITEM $item rc=$rc wall=$(( $(date +%s) - t0 ))s $(grep -h client_rc $W/runs/$N/meta.txt 2>/dev/null)"
  state
done
echo "b2 pass $PASS done $(date '+%F %T')"
