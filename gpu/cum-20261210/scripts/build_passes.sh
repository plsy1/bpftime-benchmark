#!/bin/bash
# The agent dlopens the PTX pass libraries from build-cuda by absolute path, so a frozen build
# needs its own copies. Build and freeze p0's (9cbfc34e1) and the head's (S10 code) passes.
set -u
cd /home/jetson/src/bpftime-proto-70f7
BR=proto/map-model-70f7bc1f
W=/home/jetson/src/bpftime-gpu-work/builds
LOG=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/cum
T="bpftime-agent bpftime-syscall-server ptxpass_kprobe_entry ptxpass_kretprobe ptxpass_kprobe_memcapture"
P=attach/nv_attach_impl/pass
LIBS="$P/ptxpass_kprobe_entry/libptxpass_kprobe_entry.so $P/ptxpass_kretprobe/libptxpass_kretprobe.so $P/ptxpass_kprobe_memcapture/libptxpass_kprobe_memcapture.so"
freeze() { for l in $LIBS; do mkdir -p $1/$(dirname $l); cp -p build-cuda/$l $1/$l; done; md5sum build-cuda/runtime/agent/libbpftime-agent.so build-cuda/runtime/syscall-server/libbpftime-syscall-server.so $(for l in $LIBS; do echo $1/$l; done); }
[ -z "$(git status --porcelain)" ] || { echo "worktree not clean"; exit 2; }
git checkout -q --detach 9cbfc34e1 || exit 2
trap 'git checkout -q $BR; echo "restored to $(git rev-parse --short HEAD)"' EXIT
echo "p0 passes start $(date +%T) at $(git rev-parse --short HEAD)"
cmake --build build-cuda --target $T -j4 > $LOG/build-p0-passes.log 2>&1 || { echo "p0 build FAILED"; exit 3; }
freeze $W/p0-9cbfc34e1
git checkout -q $BR; trap - EXIT
echo "head passes start $(date +%T) at $(git rev-parse --short HEAD)"
cmake --build build-cuda --target $T -j4 > $LOG/build-head-passes.log 2>&1 || { echo "head build FAILED"; exit 4; }
freeze $W/s10-92d68ce8c
echo "done $(date +%T); expect agents p0 d1e0aefc/c747c3f8, head f9a68152/2a02df2e"
