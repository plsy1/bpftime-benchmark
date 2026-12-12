#!/bin/bash
# run_rt.sh (RULES-rt.md): run_meas3.sh with the builds p0 and l3 as item suffixes. run_meas.sh: one serial pass of the prototype's
# llama.cpp measurement (proto/map-model). Items WORKLOAD:VARIANT, run in an
# order shuffled per pass (seed = the label). Board state before and after
# every item; timed items wait (at most 40 min) for apt's daily services.
# Usage: timeout -k 30 10800 bash run_meas.sh PASS_LABEL
set -u
W=/home/jetson/src/bpftime-gpu-work
M=$W/proto/rt
T=$W/proto/tools
PASS=${1:?pass label}; shift
STAMP=$(date +%Y%m%d-%H%M%S)
OUT=$M/out/$PASS-$STAMP
mkdir -p $OUT
exec > >(tee -a "$OUT/driver.log") 2>&1
LB=/home/jetson/src/workloads/llama.cpp/build-ptx87/bin/llama-bench
MODEL=/home/jetson/src/workloads/models/tinyllama-1.1b-chat-v1.0.Q4_K_M.gguf
THREADS=1048576
ITEMS_ALL="pp:base pp:base-aa tg:base tg:base-aa pp:lat-p0 pp:latmix-p0 pp:latold-p0 pp:hist-p0 pp:histold-p0 pp:lat-l3 pp:latmix-l3 pp:latold-l3 pp:hist-l3 pp:histold-l3 tg:lat-p0 tg:latmix-p0 tg:hist-p0 tg:histold-p0 tg:lat-l3 tg:latmix-l3 tg:hist-l3 tg:histold-l3"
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

echo "rt pass $PASS $STAMP, order: $ORDER"
clocks_ok || { echo "clocks not fixed (jetson_clocks): nothing run"; state; exit 3; }
for item in $ORDER; do
  wl=${item%%:*}; var=${item##*:}
  case $wl in
    pp) ARGS="-p 512 -n 0" ;;
    tg) ARGS="-p 0 -n 128" ;;
  esac
  VENV=
  case $var in
    base|base-aa) BUILD=$W/builds/l3-284a6c96b; tool=base; OBJ=noop_test; NOAG=1 ;;  # no agent: the build does not run
    *-p0) BUILD=$W/builds/p0-9cbfc34e1; tool=${var%-p0}; OBJ=${tool}_llama4; NOAG= ;;
    *-s10) BUILD=$W/builds/s10-92d68ce8c; tool=${var%-s10}; OBJ=${tool}_llama4; NOAG= ;;
    *-s2) BUILD=$W/builds/s2-c4982a786; tool=${var%-s2}; OBJ=${tool}_llama4; NOAG= ;;
    *-s1) BUILD=$W/builds/s1-efbc0cad3; tool=${var%-s1}; OBJ=${tool}_llama4; NOAG= ;;
    *-s3) BUILD=$W/builds/s3-6fb19426b; tool=${var%-s3}; OBJ=${tool}_llama4; NOAG= ;;
    *-s6) BUILD=$W/builds/s6-9fea623f1; tool=${var%-s6}; OBJ=${tool}_llama4; NOAG= ;;
    *-l1) BUILD=$W/builds/l1-b6e9ded98; tool=${var%-l1}; OBJ=${tool}_llama4; NOAG= ;;
    *-l2) BUILD=$W/builds/l2-4651aa0b3; tool=${var%-l2}; OBJ=${tool}_llama4; NOAG= ;;
    *-r1b) BUILD=$W/builds/r1b-c508f10d0; tool=${var%-r1b}; OBJ=${tool}_llama4; NOAG=
          VENV="BPFTIME_CUDA_MODULE_CACHE_DIR=${R1BCACHE:-$M/cache-r1b}" ;;
    *-r1) BUILD=$W/builds/r1-e13d3a775; tool=${var%-r1}; OBJ=${tool}_llama4; NOAG=
          VENV="BPFTIME_CUDA_MODULE_CACHE_DIR=${R1CACHE:-$M/cache-r1}" ;;
    *-l3) BUILD=$W/builds/l3-284a6c96b; tool=${var%-l3}; OBJ=${tool}_llama4; NOAG=
          VENV="BPFTIME_CUDA_MODULE_CACHE_DIR=$M/cache-l3" ;;
    *) echo "unknown item $item"; continue ;;
  esac
  # A2: tool~variant = the tool with its patched PTX replaced by ovr/<variant>/ (override)
  case $tool in *~*) VENV="$VENV BPFTIME_CUDA_PTX_OVERRIDE_DIR=$M/ovr/${tool#*~}"; tool=${tool%~*}; OBJ=${tool}_llama4 ;; esac
  # A1: step builds S1-S7 froze no pass libraries; only S2 changed the pass code between p0 and
  # S10, so they take S10's
  PB=$BUILD; [ -d $BUILD/attach/nv_attach_impl/pass ] || PB=$W/builds/s10-92d68ce8c
  PL=; for l in ptxpass_kprobe_entry ptxpass_kretprobe ptxpass_kprobe_memcapture; do PL=$PL${PL:+:}$PB/attach/nv_attach_impl/pass/$l/lib$l.so; done
  [ -z "$NOAG" ] && VENV="$VENV BPFTIME_PTXPASS_LIBRARIES=$PL"
  [ -n "${EXTRAVX:-}" ] && [ -z "$NOAG" ] && VENV="$VENV $(eval echo "$EXTRAVX")"  # A1: e.g. the dump directory
  N=rt-$PASS-$STAMP-$wl-$var
  wait_apt
  clocks_ok || { echo "clocks changed: stopping"; state; exit 4; }
  echo "===== ITEM $item ($N) start build=$BUILD obj=$OBJ"
  state
  t0=$(date +%s)
  GPU_BUILD=$BUILD NO_AGENT=$NOAG VIC_ENV="$VENV" SRV_ENV="BPFTIME_MAP_GPU_THREAD_COUNT=$THREADS" SPDLOG_LEVEL=info \
    timeout -k 10 1500 bash $W/run.sh $N $T "./pt_loader bpf/$OBJ.bpf.o $W/runs/$N" "$LB -m $MODEL -r 5 -o json $ARGS" 1400 1300 4 > $OUT/$wl-$var.run.txt 2>&1
  echo "===== ITEM $item rc=$? wall=$(( $(date +%s) - t0 ))s $(grep -h client_rc $W/runs/$N/meta.txt) passlines=$(grep -c "$PB/attach/nv_attach_impl/pass" $W/runs/$N/client.log) overrides=$(grep -c "PTX override" $W/runs/$N/client.log)"
  ln -sfn $W/runs/$N $OUT/run-$wl-$var
  grep -h '"samples_ts"' $W/runs/$N/client.log | sed 's/^/  /'
  state
  sleep 5
done
echo "rt pass $PASS done $(date '+%F %T')"
