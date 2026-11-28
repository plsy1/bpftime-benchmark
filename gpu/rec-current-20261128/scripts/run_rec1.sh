#!/bin/bash
# run_rec1.sh NAME EXDIR 'SERVER_CMD' 'VICTIM_CMD' [SERVER_T=90] [VICTIM_T=60] [DRAIN_S=6]
#   (records, 2026-11-28: run.sh with three changes: the victim starts after the
#   loader printed "ready" (at most 120 s), not after 1 s of log quiet; MemAvailable
#   is sampled every second into memavail.txt (minimum in meta.txt); the EMC rate
#   is logged. Original header:)
# run.sh NAME EXDIR 'SERVER_CMD' 'VICTIM_CMD' [SERVER_T=90] [VICTIM_T=60] [DRAIN_S=6]
#   One loader under the syscall server and one victim under the agent, both from build-cuda,
#   on a shared memory segment of their own (bpftime_gpu_NAME, removed afterwards).
#   After the victim exits: wait until the server log stops growing (at least DRAIN_S s),
#   then SIGINT the loader (it polls once more and exits).
#   env: SRV_ENV / VIC_ENV = 'K=V ...' for the loader / victim; NO_AGENT=1 runs the victim plain;
#   NO_SMARCH=1 leaves BPFTIME_SM_ARCH unset (SM auto-detection).
#   GPU_BUILD=<dir> runs another CUDA build instead of the dev candidate's build-cuda.
set -u
R=/home/jetson/src/bpftime-daily-state/worktrees/4708f4092d1e/candidate
B=${GPU_BUILD:-$R/build-cuda}  # GPU_BUILD: another CUDA build (server and agent both from it)
W=/home/jetson/src/bpftime-gpu-work
NAME=$1; EXDIR=$2; SCMD=$3; VCMD=$4; ST=${5:-90}; VT=${6:-60}; DRAIN=${7:-6}
O=$W/runs/$NAME; S=bpftime_gpu_$NAME
[ -e "$O" ] && { echo "run dir exists: $O"; exit 3; }
[ -e /dev/shm/$S ] && { echo "shm exists: /dev/shm/$S"; exit 4; }
mkdir -p "$O"
export BPFTIME_GLOBAL_SHM_NAME=$S BPFTIME_LOG_OUTPUT=console
cd "$EXDIR" || exit 2
{ echo "name=$NAME exdir=$EXDIR"; echo "server: SRV_ENV='${SRV_ENV:-}' $SCMD"; echo "victim: VIC_ENV='${VIC_ENV:-}' NO_AGENT='${NO_AGENT:-}' $VCMD"; echo "start $(date '+%F %T.%N')"; } > "$O/meta.txt"
timeout -k 5 -s INT "$ST" env ${SRV_ENV:-} LD_PRELOAD=$B/runtime/syscall-server/libbpftime-syscall-server.so $SCMD > "$O/server.log" 2>&1 &
SP=$!
( while :; do awk '/^MemAvailable:/{print $2}' /proc/meminfo; sleep 1; done ) > "$O/memavail.txt" 2>/dev/null &
MP=$!
echo "emc $(cat /sys/class/devfreq/bwmgr/cur_freq) gpu $(cat /sys/class/devfreq/17000000.gpu/cur_freq) cpu5 $(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_cur_freq)" >> "$O/meta.txt"
# ready: the loader printed "ready" (it has loaded and attached), at most 120 s
for i in $(seq 1 600); do
  grep -q '^ready$' "$O/server.log" 2>/dev/null && break
  kill -0 $SP 2>/dev/null || break
  sleep 0.2
done
grep -q '^ready$' "$O/server.log" 2>/dev/null || { echo "server not ready"; kill -INT $SP 2>/dev/null; wait $SP; echo "server_rc=$?"; kill $MP 2>/dev/null; tail -5 "$O/server.log"; rm -f /dev/shm/$S; exit 5; }
echo "server ready $(date '+%T.%N')" >> "$O/meta.txt"
if [ -n "$VCMD" ]; then
  PRE="LD_PRELOAD=$B/runtime/agent/libbpftime-agent.so"; [ -n "${NO_AGENT:-}" ] && PRE=
  t0=$(date +%s%N)
  SMA="BPFTIME_SM_ARCH=sm_87"; [ -n "${NO_SMARCH:-}" ] && SMA=
  timeout -k 5 -s INT "$VT" env $SMA SPDLOG_LEVEL=${SPDLOG_LEVEL:-debug} ${VIC_ENV:-} $PRE $VCMD > "$O/client.log" 2>&1
  crc=$?; t1=$(date +%s%N)
  echo "client_rc=$crc client_ms=$(( (t1-t0)/1000000 ))" | tee -a "$O/meta.txt"
fi
# drain: at least DRAIN s, then until the server log stops growing for 2 s (max 10 s more)
sleep "$DRAIN"
for i in 1 2 3 4 5; do s1=$(stat -c %s "$O/server.log"); sleep 2; s2=$(stat -c %s "$O/server.log"); [ "$s1" = "$s2" ] && break; done
kill -INT $SP 2>/dev/null; wait $SP; src=$?
echo "server_rc=$src" | tee -a "$O/meta.txt"
kill $MP 2>/dev/null; wait $MP 2>/dev/null
echo "memavail_min_kb=$(sort -n "$O/memavail.txt" | head -1) memavail_samples=$(wc -l < "$O/memavail.txt")" >> "$O/meta.txt"
echo "emc_end $(cat /sys/class/devfreq/bwmgr/cur_freq)" >> "$O/meta.txt"
rm -f /dev/shm/$S
echo "end $(date '+%F %T.%N')" >> "$O/meta.txt"
pgrep -a -x 'vec_add|vec_add_legacy|vec_add_graph|vec_add_graph_l|cuda_probe|kernelretsnoop|host_map_test|kernel_trace|threadhist|threadscheduling|llama-bench|pt_victim|pt_victim2|pt_loader|pt_loader_rec' || echo no-leftovers
ls /dev/shm | grep "^bpftime_gpu_" || echo shm-clean
echo "logs: $O"
