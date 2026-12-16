#!/bin/bash
# checks.sh (RULES-pace.md): PTX dumps on the frozen change, suites on build-cuda (= the change). Untimed.
set -u
G=/home/jetson/src/bpftime-gpu-work/proto/x5; P=/home/jetson/src/bpftime-gpu-work/proto/pace
L=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
T=/home/jetson/src/bpftime-proto-70f7/build-cuda
cd $G
rm -rf $G/xdg-pace; mkdir -p $G/xdg-pace
XDG_CACHE_HOME=$G/xdg-pace timeout -k 30 3600 bash dumps.sh pace > $P/out-dumps.log 2>&1; echo "dumps rc=$?"
cd $P; rm -rf $P/xdg-suites; mkdir -p $P/xdg-suites; export XDG_CACHE_HOME=$P/xdg-suites
timeout -s KILL 900 flock -o $L $T/runtime/unit-test/bpftime_runtime_tests "[gpu-recstream-device],[gpu-recstream-cpu]" > g-recstream.log 2>&1; echo "recstream rc=$?"
timeout -s KILL 1800 flock -o $L $T/runtime/unit-test/bpftime_runtime_tests "[cuda-host-call],[cuda-ringbuf],[cuda-watcher-policy],[gpu-devhash-cpu],[gpu-devhash-device],[gpu-devhash-s5],[gpu-device-array],[gpu-map-host],[gpu-tl-byvalue]" > g-other.log 2>&1; echo "other rc=$?"
timeout -s KILL 600 flock -o $L $T/runtime/unit-test/bpftime_runtime_tests "[cuda-no-device]" > g-nodevice.log 2>&1; echo "nodevice rc=$?"
timeout -s KILL 1800 flock -o $L $T/attach/nv_attach_impl/test/bpftime_nv_attach_tests > g-nvattach.log 2>&1; echo "nvattach rc=$?"
for f in g-recstream g-other g-nodevice g-nvattach; do echo "$f: $(grep -E 'test cases' $f.log | tail -1)"; done
