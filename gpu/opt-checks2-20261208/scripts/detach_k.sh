#!/bin/bash
# detach_k.sh NAME [EXTRA_VIC_ENV] (RULES-ok2.md: ../../detach-switch.sh with the build of DETACH_BUILD, default the measurement build)
#   kernel_trace (one ringbuf event per launch) with its looping victim (one launch a second,
#   legacy build, patched at load time). SIGUSR1 to the victim at 5 s detaches every probe; the
#   victim runs 5 s more. Events should stop at the detach (the substituted kernels keep their
#   probes, which the switch turns off), not reach about 10.
set -u
B=${DETACH_BUILD:-/home/jetson/src/bpftime-proto-70f7/build-cuda}
W=/home/jetson/src/bpftime-gpu-work
NAME=$1; EXTRA=${2:-}
O=$W/runs/$NAME; S=bpftime_gpu_$NAME
[ -e "$O" ] && { echo "run dir exists: $O"; exit 3; }
mkdir -p "$O"
export BPFTIME_GLOBAL_SHM_NAME=$S BPFTIME_LOG_OUTPUT=console
cd $W/example/gpu/kernel_trace || exit 2
timeout -k 5 -s INT 60 env BPFTIME_SHM_MEMORY_MB=256 BPFTIME_MAP_GPU_THREAD_COUNT=4096 \
  LD_PRELOAD=$B/runtime/syscall-server/libbpftime-syscall-server.so ./kernel_trace > "$O/server.log" 2>&1 &
SP=$!
for i in $(seq 1 100); do [ -e /dev/shm/$S ] && break; sleep 0.2; done; sleep 3
timeout -k 5 -s INT 30 sh -c "echo \$\$ > $O/victim.pid; exec env BPFTIME_SM_ARCH=sm_87 SPDLOG_LEVEL=info $EXTRA LD_PRELOAD=$B/runtime/agent/libbpftime-agent.so ./vec_add_legacy" > "$O/client.log" 2>&1 &
VP=$!
sleep 5.5
before=$(grep -o 'total events: [0-9]*' "$O/server.log" | tail -1 | awk '{print $3}')
kill -USR1 "$(cat $O/victim.pid)"
echo "detach sent at $(date +%T.%N), events then: $before" | tee "$O/meta.txt"
sleep 5.5
kill -INT "$(cat $O/victim.pid)" 2>/dev/null; wait $VP; echo "victim rc=$?" >> "$O/meta.txt"
sleep 3
kill -INT $SP 2>/dev/null; wait $SP; echo "server rc=$?" >> "$O/meta.txt"
rm -f /dev/shm/$S
after=$(grep -o 'total events: [0-9]*' "$O/server.log" | tail -1 | awk '{print $3}')
launches=$(grep -c 'Kernel\|launch' "$O/client.log")
verdict=FAIL; [ -n "$before" ] && [ -n "$after" ] && [ $((after - before)) -le 2 ] && verdict=PASS
echo "events at detach: $before, at the end: $after: $verdict (at most 2 more: the launch SIGUSR1 starts by cutting sleep(1) short)" | tee -a "$O/meta.txt"
grep -h 'switched off\|last entry detached\|Detach' "$O/client.log" | cut -c1-160 | tee -a "$O/meta.txt"
pgrep -a -x 'kernel_trace|vec_add_legacy' || echo no-leftovers
