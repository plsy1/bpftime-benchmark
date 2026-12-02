#!/bin/bash
cd /home/jetson/src/bpftime-proto-70f7
SP=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad
R=runtime/src/bpf_map/gpu/nv_gpu_record_stream_map.cpp
I=runtime/src/bpftime_shm_internal.cpp
RT=build-cuda/runtime/unit-test/bpftime_runtime_tests
restore() { cp $SP/b4-map.cpp.orig $R; cp $SP/b4-shm.cpp.orig $I; }
build() { timeout 2400 cmake --build build-cuda --target bpftime_runtime_tests -j4 > $SP/b4-build.log 2>&1; }
for name in ${MUTS:-lookup-no-zero-fill lookup-key-off-by-one state-no-probe claim-no-gauge-reset claim-seed-off release-no-owner-check producer-claim-store entry-no-zero batch-ignores-late batch-wraps cons-released-at-end consumed-not-added max-records-ignored consumer-no-dead-takeover consumer-ignores-holder shim-hands-header old-symbol-not-dispatched close-not-releasing poll-not-registered poll-no-recheck geometry-env-ignored}; do
  restore
  python3 $SP/b4-mutate.py $name || { echo "MUT $name: pattern not found"; continue; }
  if ! build; then echo "MUT $name: build failed (caught)"; continue; fi
  g=$(timeout 900 $RT "[gpu-recstream-cpu]" 2>&1 | tee $SP/b4-mut-$name.log | grep -E "^test cases|All tests passed" | tail -1)
  cases=$(grep -E '^Record stream' $SP/b4-mut-$name.log | sort -u | tr '\n' ';')
  echo "MUT $name: $g | $cases"
done
restore
build && timeout 900 $RT "[gpu-recstream-cpu]" 2>&1 | grep -E "^test cases|All tests passed"
cmp $SP/b4-map.cpp.orig $R && cmp $SP/b4-shm.cpp.orig $I && echo RESTORED
