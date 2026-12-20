#!/bin/bash
# build_check.sh: bpftime with gpu_maps at the refactor (gpu-maps 8bd0ba3): build, freeze as
# dv-wip, the 71 dumps against rf (gpu-maps 8c92dfc), the suites (RULES-dv.md D4); then
# gpu-maps' own tests (D3): recwait, device_forms, no_leak, emit_golden.
set -u
export PATH=/usr/local/cuda/bin:$PATH
B=/home/jetson/src/bpftime-proto-70f7; W=/home/jetson/src/bpftime-gpu-work; O=/home/jetson/src/results/gpu/dv-20261220/out
L=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
cd $B && timeout -k 30 5400 cmake --build build-cuda -j4 --target bpftime-agent bpftime-syscall-server bpftime_runtime_tests bpftime_nv_attach_tests ptxpass_kprobe_entry ptxpass_kretprobe ptxpass_kprobe_memcapture gpu_maps_emit_c gpu_maps_stream_c > $O/build.log 2>&1; echo "build rc=$?"
grep -E "warning|error" $O/build.log | grep -i gpu_maps | head -5
F=$W/builds/dv-wip; rm -rf /home/jetson/src/bpftime-gpu-work/builds/dv-wip; mkdir -p $F
(cd $W/builds/rf-wip && find . -type f) | while read f; do mkdir -p $F/$(dirname $f); cp $B/build-cuda/$f $F/$f || echo "missing $f"; done
find $F -type f | wc -l
G=$W/proto/x5
cd $G; rm -rf $G/xdg-rf-dv; mkdir -p $G/xdg-rf-dv
XDG_CACHE_HOME=$G/xdg-rf-dv timeout -k 30 3600 bash dumps.sh dv > $O/out-dumps.log 2>&1; echo "dumps rc=$?"
python3 -I - <<'PY'
import glob,os,hashlib
X='/home/jetson/src/bpftime-gpu-work/proto/x5'
def h(d): return {os.path.relpath(f,d):hashlib.sha256(open(f,'rb').read()).hexdigest() for f in glob.glob(d+'/**/*.ptx',recursive=True)}
pairs=[(d,d.replace('-dv','-rf')) for d in glob.glob(X+'/dumpv/*-dv')]+[(X+'/dump-dv',X+'/dump-rf')]
tot=same=0; other=[]
for a,b in pairs:
    ha,hb=h(a),h(b)
    for k in set(ha)|set(hb):
        tot+=1
        if ha.get(k)==hb.get(k): same+=1
        else: other.append((os.path.basename(a),k,'missing' if k not in ha or k not in hb else 'differs'))
print('D4 dumps: files',tot,'identical to rf',same,'other',len(other))
for o in other[:10]: print(o)
PY
T=$B/build-cuda; cd $O; rm -rf xdg; mkdir -p xdg; export XDG_CACHE_HOME=$PWD/xdg
timeout -s KILL 900 flock -o $L $T/runtime/unit-test/bpftime_runtime_tests "[gpu-recstream-device],[gpu-recstream-cpu]" > g-recstream.log 2>&1; echo "recstream rc=$?"
timeout -s KILL 1800 flock -o $L $T/runtime/unit-test/bpftime_runtime_tests "[cuda-host-call],[cuda-ringbuf],[cuda-watcher-policy],[gpu-devhash-cpu],[gpu-devhash-device],[gpu-devhash-s5],[gpu-device-array],[gpu-map-host],[gpu-tl-byvalue]" > g-other.log 2>&1; echo "other rc=$?"
timeout -s KILL 600 flock -o $L $T/runtime/unit-test/bpftime_runtime_tests "[cuda-no-device]" > g-nodevice.log 2>&1; echo "nodevice rc=$?"
timeout -s KILL 1800 flock -o $L $T/attach/nv_attach_impl/test/bpftime_nv_attach_tests > g-nvattach.log 2>&1; echo "nvattach rc=$?"
for f in g-recstream g-other g-nodevice g-nvattach; do echo "$f: $(grep -E 'test case' $f.log | tail -1)"; done
grep -B2 FAILED g-nvattach.log | grep "\.cpp" | sort -u
# C4: gpu-maps' own suites against the refactor's C libraries (bpftime's build of them)
GL=$T/gpu_maps
OUT=$O/recwait timeout -k 30 1800 flock -o $L bash /home/jetson/src/gpu-maps/test/recwait/build_run.sh $GL > $O/recwait.log 2>&1; echo "recwait rc=$?"
grep "^==" $O/recwait.log
timeout -k 30 900 flock -o $L python3 -I /home/jetson/src/gpu-maps/test/device_forms/check.py $GL/libgpu_maps_emit_c.so $O/device_forms > $O/device_forms.log 2>&1; echo "device_forms rc=$?"
tail -12 $O/device_forms.log
WORK=$O/no_leak bash -c 'mkdir -p $WORK; bash /home/jetson/src/gpu-maps/test/no_leak/run.sh'
WORK=$O/emit_golden bash -c 'mkdir -p $WORK; bash /home/jetson/src/gpu-maps/test/emit_golden/run.sh'
ls /dev/shm | grep -c bpftime; true
