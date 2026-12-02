#!/bin/bash
cd /home/jetson/src/bpftime-proto-70f7
SP=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad
R=attach/nv_attach_impl/nv_thread_local_routing.cpp
N=attach/nv_attach_impl/nv_attach_impl.cpp
T=attach/nv_attach_impl/trampoline/default_trampoline.cu
TP=attach/nv_attach_impl/trampoline_ptx.h
RT=build-cuda/runtime/unit-test/bpftime_runtime_tests
AT=build-cuda/attach/nv_attach_impl/test/bpftime_nv_attach_tests
restore() { cp $SP/b6-routing.cpp.orig $R; cp $SP/b6-impl.cpp.orig $N; cp $SP/b6-tramp.cu.orig $T; cp $SP/b6-tramp-ptx.h.orig $TP; }
build() {
  make -C attach/nv_attach_impl/trampoline CLANG=clang++-16 ../trampoline_ptx.h > $SP/b6-make.log 2>&1 &&
  timeout 2400 cmake --build build-cuda --target bpftime_runtime_tests bpftime_nv_attach_tests -j4 > $SP/b6-build.log 2>&1
}
for name in ${MUTS:-size-multiple-unchecked size-above-s-allowed record-offset-unchecked depot-align-unchecked local-address-taken noring-ignored refused-not-thrown nonconst-refused-not-thrown plain-unchecked geom-words-of-s text-not-inserted helper25-not-routed size-from-param1 driver-without-recs driver-packed-zero tramp-no-count tramp-returns-1 tramp-wrong-row}; do
  restore
  python3 $SP/b6-mutate.py $name || { echo "MUT $name: pattern not found"; continue; }
  # a changed trampoline source is newer than its PTX: make regenerates it
  touch $T
  if ! build; then echo "MUT $name: build failed (caught?)"; continue; fi
  t=$(timeout 600 $AT "[recstream-routing],[devhash-layout]" 2>&1 | grep -E "^test cases|All tests passed" | tail -1)
  g=$(flock -o $SP/gpu.lock timeout 600 $RT "Record stream output calls routed*" 2>&1 | grep -E "^test cases|All tests passed" | tail -1)
  echo "MUT $name: text: $t | gpu: $g"
done
restore
touch $T
build && timeout 600 $AT "[recstream-routing],[devhash-layout]" 2>&1 | grep -E "^test cases|All tests passed" && flock -o $SP/gpu.lock timeout 600 $RT "Record stream output calls routed*" 2>&1 | grep -E "^test cases|All tests passed"
cmp $SP/b6-routing.cpp.orig $R && cmp $SP/b6-impl.cpp.orig $N && cmp $SP/b6-tramp.cu.orig $T && cmp $SP/b6-tramp-ptx.h.orig $TP && echo RESTORED
