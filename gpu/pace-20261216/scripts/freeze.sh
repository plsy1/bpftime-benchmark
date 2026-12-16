#!/bin/bash
# freeze.sh NAME: copy build-cuda's runtime libraries, pass libraries and gpu_maps C libraries to builds/NAME.
set -eu
S=/home/jetson/src/bpftime-proto-70f7/build-cuda; D=/home/jetson/src/bpftime-gpu-work/builds/$1
[ -e $D ] && { echo "$D exists"; exit 1; }
mkdir -p $D/runtime/agent $D/runtime/syscall-server $D/gpu_maps
cp $S/runtime/agent/libbpftime-agent.so $D/runtime/agent/
cp $S/runtime/syscall-server/libbpftime-syscall-server.so $D/runtime/syscall-server/
for l in ptxpass_kprobe_entry ptxpass_kretprobe ptxpass_kprobe_memcapture; do mkdir -p $D/attach/nv_attach_impl/pass/$l; cp $S/attach/nv_attach_impl/pass/$l/lib$l.so $D/attach/nv_attach_impl/pass/$l/; done
cp $(find $S -name libgpu_maps_emit_c.so | head -1) $(find $S -name libgpu_maps_stream_c.so | head -1) $D/gpu_maps/
find $D -type f | wc -l
