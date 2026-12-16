#!/bin/bash
# run_wl.sh (RULES-wa.md, 2026-12-16; from ../rt/run_rt.sh): the latency histogram on the current build
# (builds/x5f-5442de08b): lat as built, carryonly (no histogram add), lat~NAME (override ovr/NAME).
# Items pp:VAR / tg:VAR, VAR in base base-aa lat carryonly lat~NAME. From run_rt.sh: run_meas.sh: one serial pass of the prototype's
# llama.cpp measurement (proto/map-model). Items WORKLOAD:VARIANT, run in an
# order shuffled per pass (seed = the label). Board state before and after
# every item; timed items wait (at most 40 min) for apt's daily services.
# Usage: timeout -k 30 10800 bash run_meas.sh PASS_LABEL
set -u
W=/home/jetson/src/bpftime-gpu-work
M=$W/proto/wa
BB=$W/builds/x5f-5442de08b
T=$W/proto/tools
PASS=${1:?pass label}; shift
STAMP=$(date +%Y%m%d-%H%M%S)
OUT=$M/out/$PASS-$STAMP
mkdir -p $OUT
exec > >(tee -a "$OUT/driver.log") 2>&1
LB=/home/jetson/src/workloads/llama.cpp/build-ptx87/bin/llama-bench
MODEL=/home/jetson/src/workloads/models/tinyllama-1.1b-chat-v1.0.Q4_K_M.gguf
THREADS=1048576
ITEMS_ALL_RT="pp:base pp:base-aa tg:base tg:base-aa pp:lat-p0 pp:latmix-p0 pp:latold-p0 pp:hist-p0 pp:histold-p0 pp:lat-l3 pp:latmix-l3 pp:latold-l3 pp:hist-l3 pp:histold-l3 tg:lat-p0 tg:latmix-p0 tg:hist-p0 tg:histold-p0 tg:lat-l3 tg:latmix-l3 tg:hist-l3 tg:histold-l3"
ITEMS="${*:?items}"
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

echo "wl pass $PASS $STAMP build $(md5sum < $BB/runtime/agent/libbpftime-agent.so | cut -c1-8), order: $ORDER"
clocks_ok || { echo "clocks not fixed (jetson_clocks): nothing run"; state; exit 3; }
for item in $ORDER; do
  wl=${item%%:*}; var=${item##*:}
  case $wl in
    pp) ARGS="-p 512 -n 0" ;;
    tg) ARGS="-p 0 -n 128" ;;
  esac
  VENV=
  case $var in
    base|base-aa) BUILD=$BB; tool=base; OBJ=noop_test; NOAG=1 ;;  # no agent: the build does not run
    *@inl) BUILD=$W/builds/inl-wip; tool=${var%@inl}; NOAG=; VENV="BPFTIME_CUDA_MODULE_CACHE=0" ;;
    *) BUILD=$BB; tool=$var; NOAG=; VENV="BPFTIME_CUDA_MODULE_CACHE=0" ;;
  esac
  # A2: tool~variant = the tool with its patched PTX replaced by ovr/<variant>/ (override)
  case $tool in *~*) OVD=$M/ovr/${tool%~*}-${tool#*~}; [ -d $OVD ] || { echo "no override $OVD"; continue; }; VENV="$VENV BPFTIME_CUDA_PTX_OVERRIDE_DIR=$OVD"; tool=${tool%~*}; OBJ=${tool}_llama4 ;; *) [ -z "$NOAG" ] && OBJ=${tool}_llama4 ;; esac
  # A1: step builds S1-S7 froze no pass libraries; only S2 changed the pass code between p0 and
  # S10, so they take S10's
  PB=$BUILD
  PL=; for l in ptxpass_kprobe_entry ptxpass_kretprobe ptxpass_kprobe_memcapture; do PL=$PL${PL:+:}$PB/attach/nv_attach_impl/pass/$l/lib$l.so; done
  [ -z "$NOAG" ] && VENV="$VENV BPFTIME_PTXPASS_LIBRARIES=$PL"
  [ -n "${EXTRAVX:-}" ] && [ -z "$NOAG" ] && VENV="$VENV $(eval echo "$EXTRAVX")"  # A1: e.g. the dump directory
  N=wl-$PASS-$STAMP-$wl-${var//\~/_}
  wait_apt
  clocks_ok || { echo "clocks changed: stopping"; state; exit 4; }
  echo "===== ITEM $item ($N) start build=$BUILD obj=$OBJ"
  state
  t0=$(date +%s)
  GPU_BUILD=$BUILD NO_AGENT=$NOAG VIC_ENV="$VENV" SRV_ENV="BPFTIME_MAP_GPU_THREAD_COUNT=$THREADS" SPDLOG_LEVEL=info \
    timeout -k 10 1500 bash $W/run.sh $N $T "./pt_loader bpf/$OBJ.bpf.o $W/runs/$N" "$LB -m $MODEL -r ${RR:-5} -o json $ARGS" 1400 1300 4 > $OUT/$wl-${var//\~/_}.run.txt 2>&1
  echo "===== ITEM $item rc=$? wall=$(( $(date +%s) - t0 ))s $(grep -h client_rc $W/runs/$N/meta.txt) passlines=$(grep -c "$PB/attach/nv_attach_impl/pass" $W/runs/$N/client.log) overrides=$(grep -c "PTX override" $W/runs/$N/client.log) regcap=$(grep -c "register cap:" $W/runs/$N/client.log)"
  grep -h "register cap:" $W/runs/$N/client.log | cut -c1-260 | sed "s/^/  /"
  ln -sfn $W/runs/$N $OUT/run-$wl-${var//\~/_}
  grep -h '"samples_ts"' $W/runs/$N/client.log | sed 's/^/  /'
  state
  sleep 5
done
echo "wl pass $PASS done $(date '+%F %T')"
