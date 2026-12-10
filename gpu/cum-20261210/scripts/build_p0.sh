#!/bin/bash
# Freeze the plan-start build (9cbfc34e1, code = 08ff7993f) beside the step builds, then
# return the worktree and build-cuda to the branch head (S10 code) and check the md5s.
set -u
cd /home/jetson/src/bpftime-proto-70f7
BR=proto/map-model-70f7bc1f
FB=/home/jetson/src/bpftime-gpu-work/builds/p0-9cbfc34e1
T="bpftime-agent bpftime-syscall-server"
[ -z "$(git status --porcelain)" ] || { echo "worktree not clean"; exit 2; }
git checkout -q --detach 9cbfc34e1 || exit 2
trap 'git checkout -q $BR; echo "restored to $(git rev-parse --short HEAD)"' EXIT
echo "p0 build start $(date +%T) at $(git rev-parse --short HEAD)"
cmake --build build-cuda --target $T -j4 > /tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/cum/build-p0.log 2>&1 || { echo "p0 build FAILED"; exit 3; }
mkdir -p $FB/runtime/agent $FB/runtime/syscall-server
cp -p build-cuda/runtime/agent/libbpftime-agent.so $FB/runtime/agent/
cp -p build-cuda/runtime/syscall-server/libbpftime-syscall-server.so $FB/runtime/syscall-server/
echo "p0 frozen $(date +%T):"; md5sum $FB/runtime/agent/libbpftime-agent.so $FB/runtime/syscall-server/libbpftime-syscall-server.so
git checkout -q $BR; trap - EXIT
echo "head build start $(date +%T) at $(git rev-parse --short HEAD)"
cmake --build build-cuda --target $T -j4 > /tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/cum/build-head.log 2>&1 || { echo "head build FAILED"; exit 4; }
A=$(md5sum < build-cuda/runtime/agent/libbpftime-agent.so | cut -c1-32); S=$(md5sum < build-cuda/runtime/syscall-server/libbpftime-syscall-server.so | cut -c1-32)
echo "head build done $(date +%T): agent $A server $S"
[ $A = f9a68152e21e9993c63da2c0196c0ebd ] && [ $S = 2a02df2e5a1dd68e2469f79db34b273c ] && echo "build-cuda = frozen S10" || echo "build-cuda DIFFERS from frozen S10"
