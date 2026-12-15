#!/bin/bash
# run_x2.sh: X2 checks C3 (dumps on the frozen X2 build), C4 (suites on build-cuda = X2), C5 (records).
set -u
G=/home/jetson/src/bpftime-gpu-work/proto/x2
L=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
T=/home/jetson/src/bpftime-proto-70f7/build-cuda
cd $G
rm -rf $G/xdg-x2; mkdir -p $G/xdg-x2
XDG_CACHE_HOME=$G/xdg-x2 timeout -k 30 3600 bash dumps.sh x2 > out-dumps-x2.log 2>&1; echo "dumps x2 rc=$?"
rm -rf $G/xdg-suites; mkdir -p $G/xdg-suites
export XDG_CACHE_HOME=$G/xdg-suites
timeout -s KILL 900 flock -o $L $T/runtime/unit-test/bpftime_runtime_tests "[gpu-recstream-device],[gpu-recstream-cpu]" > g-recstream.log 2>&1; echo "recstream rc=$?"
timeout -s KILL 1800 flock -o $L $T/runtime/unit-test/bpftime_runtime_tests "[cuda-host-call],[cuda-ringbuf],[cuda-watcher-policy],[gpu-devhash-cpu],[gpu-devhash-device],[gpu-devhash-s5],[gpu-device-array],[gpu-map-host],[gpu-tl-byvalue]" > g-other.log 2>&1; echo "other rc=$?"
timeout -s KILL 600 flock -o $L $T/runtime/unit-test/bpftime_runtime_tests "[cuda-no-device]" > g-nodevice.log 2>&1; echo "nodevice rc=$?"
timeout -s KILL 1800 flock -o $L $T/attach/nv_attach_impl/test/bpftime_nv_attach_tests > g-nvattach.log 2>&1; echo "nvattach rc=$?"
for f in g-recstream g-other g-nodevice g-nvattach; do echo "$f: $(grep -E 'test cases' $f.log | tail -1)"; done
grep "FAILED" -A2 g-nvattach.log | grep -o "\[[a-z-]*\]" | sort -u
XDG_CACHE_HOME=$G/xdg-rec timeout -k 30 2400 flock -o $L bash run_x2rec.sh x2rec 1 tg:port-ropek pp:port-ropek tg:port-mmvq > out-rec.log 2>&1; echo "rec rc=$?"
