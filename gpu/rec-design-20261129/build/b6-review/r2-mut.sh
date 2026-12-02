#!/bin/bash
cd /home/jetson/src/bpftime-proto-70f7
SP=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad
A=runtime/src/bpf_map/gpu/nv_gpu_record_stream_agent.cpp
P=runtime/src/bpf_map/gpu/nv_gpu_record_stream_map.cpp
RT=build-cuda/runtime/unit-test/bpftime_runtime_tests
restore() { cp $SP/r2-agent.cpp.orig $A; cp $SP/r2-map.cpp.orig $P; }
build() { timeout 2400 cmake --build build-cuda --target bpftime_runtime_tests -j4 > $SP/r2-build.log 2>&1; }
for name in ${MUTS:-fail-writes-owner-words counters-only-publishes launch-after-failure sync-trigger-until-covered left-always-changed record-timer-without-room claim-before-checks other-ctx-unchecked consumers-unserialized noring-align-unrouted-swapped}; do
  restore
  python3 $SP/r2-mutate.py $name || { echo "MUT $name: pattern not found"; continue; }
  if ! build; then echo "MUT $name: build failed"; grep -m3 error $SP/r2-build.log; continue; fi
  c=$(timeout 900 $RT "[gpu-recstream-cpu]" 2>&1 | grep -E "^test cases|All tests passed" | tail -1)
  g=$(flock -o $SP/gpu.lock timeout 1500 $RT "Record stream delivery on the GPU*" 2>&1 | tee $SP/r2-mut-$name.log | grep -E "^test cases|All tests passed" | tail -1)
  cases=$(grep -E '^Record stream delivery' $SP/r2-mut-$name.log | sort -u | sed 's/Record stream delivery on the GPU: //' | tr '\n' ';')
  echo "MUT $name: cpu: $c | gpu: $g | $cases"
done
restore
build && timeout 900 $RT "[gpu-recstream-cpu]" 2>&1 | grep -E "^test cases|All tests passed" && flock -o $SP/gpu.lock timeout 1500 $RT "Record stream delivery on the GPU*" 2>&1 | grep -E "^test cases|All tests passed"
cmp $SP/r2-agent.cpp.orig $A && cmp $SP/r2-map.cpp.orig $P && echo RESTORED
