#!/bin/bash
# checks_inl.sh (RULES-inl.md addendum 2): dumps, suites, comparison, then two timed passes.
set -u
G=/home/jetson/src/bpftime-gpu-work/proto/x5; F=/home/jetson/src/bpftime-gpu-work/proto/fix; WA=/home/jetson/src/bpftime-gpu-work/proto/wa
L=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
T=/home/jetson/src/bpftime-proto-70f7/build-cuda
cd $G; rm -rf $G/xdg-inl; mkdir -p $G/xdg-inl
XDG_CACHE_HOME=$G/xdg-inl timeout -k 30 3600 bash dumps.sh inl > $F/out-dumps-inl.log 2>&1; echo "dumps rc=$?"
python3 -I $F/cmp_inl.py
cd $F; rm -rf $F/xdg-suites; mkdir -p $F/xdg-suites; export XDG_CACHE_HOME=$F/xdg-suites
timeout -s KILL 900 flock -o $L $T/runtime/unit-test/bpftime_runtime_tests "[gpu-recstream-device],[gpu-recstream-cpu]" > g-recstream.log 2>&1; echo "recstream rc=$?"
timeout -s KILL 1800 flock -o $L $T/runtime/unit-test/bpftime_runtime_tests "[cuda-host-call],[cuda-ringbuf],[cuda-watcher-policy],[gpu-devhash-cpu],[gpu-devhash-device],[gpu-devhash-s5],[gpu-device-array],[gpu-map-host],[gpu-tl-byvalue]" > g-other.log 2>&1; echo "other rc=$?"
timeout -s KILL 600 flock -o $L $T/runtime/unit-test/bpftime_runtime_tests "[cuda-no-device]" > g-nodevice.log 2>&1; echo "nodevice rc=$?"
timeout -s KILL 1800 flock -o $L $T/attach/nv_attach_impl/test/bpftime_nv_attach_tests > g-nvattach.log 2>&1; echo "nvattach rc=$?"
for f in g-recstream g-other g-nodevice g-nvattach; do echo "$f: $(grep -E 'test cases' $f.log | tail -1)"; done
unset XDG_CACHE_HOME
for p in b1 b2; do
  (cd $WA && timeout -k 60 6000 bash run_wl.sh $p tg:base tg:base-aa tg:lat tg:lat@inl pp:base pp:base-aa pp:lat pp:lat@inl > $F/out-wl-$p.log 2>&1); echo "wl $p rc=$?"
  timeout -k 60 6000 bash run_f.sh $p 5 tg:base tg:base-aa tg:port-mmvq tg:port-mmvq@inl tg:port-mmvq-lane tg:port-mmvq-lane@inl > out-bs-$p.log 2>&1; echo "bs $p rc=$?"
done
