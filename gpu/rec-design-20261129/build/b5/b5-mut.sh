#!/bin/bash
cd /home/jetson/src/bpftime-proto-70f7
SP=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad
A=runtime/src/bpf_map/gpu/nv_gpu_record_stream_agent.cpp
RT=build-cuda/runtime/unit-test/bpftime_runtime_tests
restore() { cp $SP/b5-agent.cpp.orig $A; }
build() { timeout 2400 cmake --build build-cuda --target bpftime_runtime_tests -j4 > $SP/b5-build.log 2>&1; }
for name in ${MUTS:-late-flag-never no-late-ok grant-ignores-room reserve-ignores-takes full-without-over entries-not-published open-not-stored syncs-never-covered exit-without-row-x exit-delivery-not-set lost-not-counted claim-not-released noring-into-producer-words refusal-keeps-claim seed-not-written copied-not-counted held-not-counted}; do
  restore
  python3 $SP/b5-mutate.py $name || { echo "MUT $name: pattern not found"; continue; }
  if ! build; then echo "MUT $name: build failed (caught)"; continue; fi
  g=$(flock -o $SP/gpu.lock timeout 1200 $RT "Record stream delivery on the GPU*" 2>&1 | tee $SP/b5-mut-$name.log | grep -E "^test cases|All tests passed" | tail -1)
  cases=$(grep -E '^Record stream delivery|^  (a consumer|no consumer|a writer)' $SP/b5-mut-$name.log | sort -u | tr '\n' ';')
  echo "MUT $name: $g | $cases"
done
restore
build && flock -o $SP/gpu.lock timeout 1200 $RT "Record stream delivery on the GPU*" 2>&1 | grep -E "^test cases|All tests passed"
cmp $SP/b5-agent.cpp.orig $A && echo RESTORED
