#!/bin/bash
# build_check.sh (RULES-sc.md): bpftime with gpu_maps 60ee023 (warp-cooperative scan), build,
# freeze as sc-wip, 71 dumps against pw-wip, suites.
set -u
B=/home/jetson/src/bpftime-proto-70f7; W=/home/jetson/src/bpftime-gpu-work; O=$W/proto/sc
cd $B && timeout -k 30 5400 cmake --build build-cuda -j4 --target bpftime-agent bpftime-syscall-server bpftime_runtime_tests bpftime_nv_attach_tests ptxpass_kprobe_entry ptxpass_kretprobe ptxpass_kprobe_memcapture gpu_maps_emit_c gpu_maps_stream_c > $O/build.log 2>&1; echo "build rc=$?"
F=$W/builds/sc-wip; rm -rf /home/jetson/src/bpftime-gpu-work/builds/sc-wip; mkdir -p $F
(cd $W/builds/pw-wip && find . -type f) | while read f; do mkdir -p $F/$(dirname $f); cp $B/build-cuda/$f $F/$f || echo "missing $f"; done
find $F -type f | wc -l
G=$W/proto/x5; L=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
cd $G; rm -rf $G/xdg-sc; mkdir -p $G/xdg-sc
XDG_CACHE_HOME=$G/xdg-sc timeout -k 30 3600 bash dumps.sh sc > $O/out-dumps.log 2>&1; echo "dumps rc=$?"
python3 -I $O/compare_sc.py > $O/dump-compare.txt
tail -1 $O/dump-compare.txt
T=$B/build-cuda; cd $O; rm -rf xdg; mkdir -p xdg; export XDG_CACHE_HOME=$PWD/xdg
timeout -s KILL 900 flock -o $L $T/runtime/unit-test/bpftime_runtime_tests "[gpu-recstream-device],[gpu-recstream-cpu]" > g-recstream.log 2>&1; echo "recstream rc=$?"
timeout -s KILL 1800 flock -o $L $T/runtime/unit-test/bpftime_runtime_tests "[cuda-host-call],[cuda-ringbuf],[cuda-watcher-policy],[gpu-devhash-cpu],[gpu-devhash-device],[gpu-devhash-s5],[gpu-device-array],[gpu-map-host],[gpu-tl-byvalue]" > g-other.log 2>&1; echo "other rc=$?"
timeout -s KILL 600 flock -o $L $T/runtime/unit-test/bpftime_runtime_tests "[cuda-no-device]" > g-nodevice.log 2>&1; echo "nodevice rc=$?"
timeout -s KILL 1800 flock -o $L $T/attach/nv_attach_impl/test/bpftime_nv_attach_tests > g-nvattach.log 2>&1; echo "nvattach rc=$?"
for f in g-recstream g-other g-nodevice g-nvattach; do echo "$f: $(grep -E 'test case' $f.log | tail -1)"; done
grep -B2 FAILED g-nvattach.log | grep "\.cpp" | sort -u
ls /dev/shm | grep -c bpftime
