#!/bin/bash
# checks_sub.sh: bpftime with gpu_maps as the submodule plsy1/gpu-maps (ae5b627): 71 dumps against inl-wip, suites.
set -u
G=/home/jetson/src/bpftime-gpu-work/proto/x5; F=/home/jetson/src/bpftime-gpu-work/proto/fix
L=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
T=/home/jetson/src/bpftime-proto-70f7/build-cuda
cd $G; rm -rf $G/xdg-sub; mkdir -p $G/xdg-sub
XDG_CACHE_HOME=$G/xdg-sub timeout -k 30 3600 bash dumps.sh sub > $F/out-dumps-sub.log 2>&1; echo "dumps rc=$?"
python3 -I - <<'PY'
import glob,os,hashlib
X='/home/jetson/src/bpftime-gpu-work/proto/x5'
def h(d): return {os.path.relpath(f,d):hashlib.sha256(open(f,'rb').read()).hexdigest() for f in glob.glob(d+'/**/*.ptx',recursive=True)}
pairs=[(d,d.replace('-sub','-inl')) for d in glob.glob(X+'/dumpv/*-sub')]+[(X+'/dump-sub',X+'/dump-inl')]
tot=same=0
for a,b in pairs:
    ha,hb=h(a),h(b)
    for k in set(ha)|set(hb):
        tot+=1; same+=ha.get(k)==hb.get(k)
print('files',tot,'identical to inl-wip',same)
PY
cd $F; mkdir -p sub; cd sub; rm -rf xdg; mkdir -p xdg; export XDG_CACHE_HOME=$PWD/xdg
timeout -s KILL 900 flock -o $L $T/runtime/unit-test/bpftime_runtime_tests "[gpu-recstream-device],[gpu-recstream-cpu]" > g-recstream.log 2>&1; echo "recstream rc=$?"
timeout -s KILL 1800 flock -o $L $T/runtime/unit-test/bpftime_runtime_tests "[cuda-host-call],[cuda-ringbuf],[cuda-watcher-policy],[gpu-devhash-cpu],[gpu-devhash-device],[gpu-devhash-s5],[gpu-device-array],[gpu-map-host],[gpu-tl-byvalue]" > g-other.log 2>&1; echo "other rc=$?"
timeout -s KILL 600 flock -o $L $T/runtime/unit-test/bpftime_runtime_tests "[cuda-no-device]" > g-nodevice.log 2>&1; echo "nodevice rc=$?"
timeout -s KILL 1800 flock -o $L $T/attach/nv_attach_impl/test/bpftime_nv_attach_tests > g-nvattach.log 2>&1; echo "nvattach rc=$?"
for f in g-recstream g-other g-nodevice g-nvattach; do echo "$f: $(grep -E 'test case' $f.log | tail -1)"; done
grep -B2 FAILED g-nvattach.log | grep "\.cpp" | sort -u
