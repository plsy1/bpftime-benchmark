#!/bin/bash
cd /home/jetson/src/bpftime-proto-70f7
SP=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad
RF=attach/nv_attach_impl/recstream/recstream_reader.cu
WF=attach/nv_attach_impl/recstream/recstream.cu
RT=build-cuda/runtime/unit-test/bpftime_runtime_tests
AT=build-cuda/attach/nv_attach_impl/test/bpftime_nv_attach_tests
restore() { cp $SP/b3-reader.cu.orig $RF; cp $SP/b3-recstream.cu.orig $WF; }
build() {
  make -C attach/nv_attach_impl/recstream > $SP/b3-make.log 2>&1 &&
  timeout 1800 cmake --build build-cuda --target bpftime_runtime_tests bpftime_nv_attach_tests -j4 > $SP/b3-build.log 2>&1
}
for name in ${MUTS:-done-reset-weak harvest-plain copy-before-acquire row-c-no-rescan row-c-same-buf left-after-clamp no-epoch-inc no-ep-store no-lap-inc no-stride full-mask-ballot reader-fp-off w4-before-w3}; do
  restore
  python3 $SP/b3r-mutate.py $name || { echo "MUT $name: pattern not found"; continue; }
  if ! build; then echo "MUT $name: build failed (caught)"; continue; fi
  t=$(timeout 300 $AT "[recstream-layout]" 2>&1 | grep -E "^test cases|All tests passed" | tail -1)
  g=$(flock -o $SP/gpu.lock timeout 1200 $RT "[gpu-recstream-device]" 2>&1 | tee $SP/b3r-mut-$name.log | grep -E "^test cases|All tests passed" | tail -1)
  fails=$(grep -oE "child [a-z0-9-]+ status [0-9-]+" $SP/b3r-mut-$name.log | grep -v 'status 0$' | sort -u | tr '\n' ' ')
  echo "MUT $name: text: $t | gpu: $g | $fails"
done
restore
build && timeout 300 $AT "[recstream-layout]" 2>&1 | tail -2 | head -1 && flock -o $SP/gpu.lock timeout 1200 $RT "[gpu-recstream-device]" 2>&1 | tail -2 | head -1
cmp $SP/b3-reader.cu.orig $RF && cmp $SP/b3-recstream.cu.orig $WF && echo RESTORED
