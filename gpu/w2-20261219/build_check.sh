#!/bin/bash
# build_check.sh: bpftime with gpu_maps at gpu-maps 01402e2 (reserve acquire): build, freeze as w2-wip,
# 71 dumps against sc-wip (d87de86e5, gpu-maps 1793a26), suites.
set -u
B=/home/jetson/src/bpftime-proto-70f7; W=/home/jetson/src/bpftime-gpu-work; O=$W/proto/w2
cd $B && timeout -k 30 5400 cmake --build build-cuda -j4 --target bpftime-agent bpftime-syscall-server bpftime_runtime_tests bpftime_nv_attach_tests ptxpass_kprobe_entry ptxpass_kretprobe ptxpass_kprobe_memcapture gpu_maps_emit_c gpu_maps_stream_c > $O/build.log 2>&1; echo "build rc=$?"
F=$W/builds/w2-wip; rm -rf /home/jetson/src/bpftime-gpu-work/builds/w2-wip; mkdir -p $F
(cd $W/builds/sc-wip && find . -type f) | while read f; do mkdir -p $F/$(dirname $f); cp $B/build-cuda/$f $F/$f || echo "missing $f"; done
find $F -type f | wc -l
G=$W/proto/x5; L=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
cd $G; rm -rf $G/xdg-w2; mkdir -p $G/xdg-w2
XDG_CACHE_HOME=$G/xdg-w2 timeout -k 30 3600 bash dumps.sh w2 > $O/out-dumps.log 2>&1; echo "dumps rc=$?"
python3 -I - <<'PY'
import glob,os,hashlib
X='/home/jetson/src/bpftime-gpu-work/proto/x5'
def h(d): return {os.path.relpath(f,d):hashlib.sha256(open(f,'rb').read()).hexdigest() for f in glob.glob(d+'/**/*.ptx',recursive=True)}
import difflib
pairs=[(d,d.replace('-w2','-sc')) for d in glob.glob(X+'/dumpv/*-w2')]+[(X+'/dump-w2',X+'/dump-sc')]
tot=same=0; other=[]; onel=0
for a,b in pairs:
    ha,hb=h(a),h(b)
    for k in set(ha)|set(hb):
        tot+=1
        if ha.get(k)==hb.get(k): same+=1; continue
        if k not in ha or k not in hb: other.append((a,k,'missing')); continue
        la=open(os.path.join(a,k)).read().splitlines(); lb=open(os.path.join(b,k)).read().splitlines()
        d=[l for l in difflib.unified_diff(lb,la,lineterm='',n=0) if l[:1] in '+-' and not l.startswith(('+++','---'))]
        if d==['-\tatom.acq_rel.gpu.global.add.u64 %rd39, [%rd26], %rd41;','+\tatom.acquire.gpu.global.add.u64 %rd39, [%rd26], %rd41;'] or (len(d)==2 and d[0].replace('acq_rel','acquire')=='-'+d[1][1:]): onel+=1
        else: other.append((a,k,d[:6]))
print('files',tot,'identical to sc-wip',same,'one-line reserve change',onel,'other',len(other))
for o in other[:10]: print(o)
PY
T=$B/build-cuda; cd $O; rm -rf xdg; mkdir -p xdg; export XDG_CACHE_HOME=$PWD/xdg
timeout -s KILL 900 flock -o $L $T/runtime/unit-test/bpftime_runtime_tests "[gpu-recstream-device],[gpu-recstream-cpu]" > g-recstream.log 2>&1; echo "recstream rc=$?"
timeout -s KILL 1800 flock -o $L $T/runtime/unit-test/bpftime_runtime_tests "[cuda-host-call],[cuda-ringbuf],[cuda-watcher-policy],[gpu-devhash-cpu],[gpu-devhash-device],[gpu-devhash-s5],[gpu-device-array],[gpu-map-host],[gpu-tl-byvalue]" > g-other.log 2>&1; echo "other rc=$?"
timeout -s KILL 600 flock -o $L $T/runtime/unit-test/bpftime_runtime_tests "[cuda-no-device]" > g-nodevice.log 2>&1; echo "nodevice rc=$?"
timeout -s KILL 1800 flock -o $L $T/attach/nv_attach_impl/test/bpftime_nv_attach_tests > g-nvattach.log 2>&1; echo "nvattach rc=$?"
for f in g-recstream g-other g-nodevice g-nvattach; do echo "$f: $(grep -E 'test case' $f.log | tail -1)"; done
grep -B2 FAILED g-nvattach.log | grep "\.cpp" | sort -u
ls /dev/shm | grep -c bpftime
