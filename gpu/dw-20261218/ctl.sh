#!/bin/bash
# ctl.sh: the wait-mode test binary with the inline write's W2 fault (control 1); must fail
O=/home/jetson/src/bpftime-gpu-work/proto/iw/recwait-ctl; mkdir -p $O
B=/home/jetson/src/bpftime-gpu-work/builds/gm-dev; R=/home/jetson/src/gpu-maps
F="-O2 -arch=sm_87 -std=c++17 --expt-relaxed-constexpr -I$R/device -I$R/layout -I$R/capi -I$R/host"
Lk="-L$B -lgpu_maps_stream_c -lgpu_maps_emit_c -Xlinker -rpath=$B -lcuda"
/usr/local/cuda/bin/nvcc $F -DBPFTIME_RECSTREAM_FAULT=1 $R/test/recwait/recwait_test.cu -o $O/recwait_test_w2fault $Lk 2> $O/build.log || { echo build failed; tail -3 $O/build.log; exit 2; }
L=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
for c in overflow drop words; do
  timeout -k 5 120 flock -o $L $O/recwait_test_w2fault $c > $O/$c.txt 2>&1; rc=$?
  echo "$c rc=$rc $(tail -1 $O/$c.txt)"; grep -h "dups\|missing" $O/$c.txt | head -2
done
