#!/bin/bash
# run_x4.sh: X4 checks C2 (dumps on the frozen X4 build), C3 (suites on build-cuda = X4), C4 (values:
# mo1531/1532/1533 on lud and tg, X4 and the P1 control), C5 (the fan-out object). Untimed.
set -u
G=/home/jetson/src/bpftime-gpu-work/proto/x5
L=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
T=/home/jetson/src/bpftime-proto-70f7/build-cuda
cd $G
rm -rf $G/xdg-x5f; mkdir -p $G/xdg-x5f
XDG_CACHE_HOME=$G/xdg-x5f timeout -k 30 3600 bash dumps.sh x5f > out-dumps-x5f.log 2>&1; echo "dumps x5f rc=$?"
rm -rf $G/xdg-suites; mkdir -p $G/xdg-suites
export XDG_CACHE_HOME=$G/xdg-suites
timeout -s KILL 900 flock -o $L $T/runtime/unit-test/bpftime_runtime_tests "[gpu-recstream-device],[gpu-recstream-cpu]" > gf-recstream.log 2>&1; echo "recstream rc=$?"
timeout -s KILL 1800 flock -o $L $T/runtime/unit-test/bpftime_runtime_tests "[cuda-host-call],[cuda-ringbuf],[cuda-watcher-policy],[gpu-devhash-cpu],[gpu-devhash-device],[gpu-devhash-s5],[gpu-device-array],[gpu-map-host],[gpu-tl-byvalue]" > gf-other.log 2>&1; echo "other rc=$?"
timeout -s KILL 600 flock -o $L $T/runtime/unit-test/bpftime_runtime_tests "[cuda-no-device]" > gf-nodevice.log 2>&1; echo "nodevice rc=$?"
timeout -s KILL 1800 flock -o $L $T/attach/nv_attach_impl/test/bpftime_nv_attach_tests > gf-nvattach.log 2>&1; echo "nvattach rc=$?"
for f in gf-recstream gf-other gf-nodevice gf-nvattach; do echo "$f: $(grep -E 'test cases' $f.log | tail -1)"; done
export XDG_CACHE_HOME=$G/xdg-vals
CUM=(); for b in x5f p1; do for c in ludi tg; do for v in mo1533; do CUM+=("$c:$v-$b"); done; done; done
PRE=1 timeout -k 30 3600 flock -o $L bash run_cum_r1.sh valsf "${CUM[@]}" > out-vals.log 2>&1; echo "vals rc=$?"
