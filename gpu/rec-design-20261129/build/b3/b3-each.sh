#!/bin/bash
# run each reader configuration directly, N times, print status + summary line
cd /home/jetson/src/bpftime-proto-70f7
SP=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad
RT=build-cuda/runtime/unit-test/bpftime_runtime_tests
N=${N:-1}
for w in ${CONFIGS:-r-base r-two r-wide r-absent r-absent-nohint r-exit-early r-exit-nohint r-stall r-never c-noquiet c-plain-seal c-plain-clamp}; do
  for k in $(seq $N); do
    out=$(flock -o $SP/gpu.lock env BPFTIME_RECSTREAM_GPU_CHILD=$w SPDLOG_LEVEL=off timeout 60 $RT "[.recstream-gpu-child]" -o /dev/null 2>&1)
    st=$?
    echo "== $w #$k status $st"
    echo "$out" | grep -v '^pass ' | tail -4
  done
done
