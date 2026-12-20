#!/bin/bash
# bpftime_sums.sh TAG: builds bpftime's targets with the current submodule and records the
# outputs' checksums (RULES-pk.md P5).
set -u
B=/home/jetson/src/bpftime-proto-70f7; O=/home/jetson/src/results/gpu/pk-20261221/out
cd $B && timeout -k 30 5400 cmake --build build-cuda -j4 --target bpftime-agent bpftime-syscall-server bpftime_runtime_tests bpftime_nv_attach_tests ptxpass_kprobe_entry ptxpass_kretprobe ptxpass_kprobe_memcapture gpu_maps_emit_c gpu_maps_stream_c > $O/build-$1.log 2>&1; echo "build $1 rc=$?"
cd $B/build-cuda && for f in runtime/agent/libbpftime-agent.so runtime/syscall-server/libbpftime-syscall-server.so \
  attach/nv_attach_impl/pass/ptxpass_kprobe_entry/libptxpass_kprobe_entry.so attach/nv_attach_impl/pass/ptxpass_kretprobe/libptxpass_kretprobe.so \
  attach/nv_attach_impl/pass/ptxpass_kprobe_memcapture/libptxpass_kprobe_memcapture.so runtime/unit-test/bpftime_runtime_tests \
  attach/nv_attach_impl/test/bpftime_nv_attach_tests; do echo "$(md5sum < $f | cut -c1-32) $f"; done > $O/sums-$1.txt
ls -la gpu_maps/*.so* | awk '{print $9, $10, $11}' >> $O/sums-$1.txt
for f in gpu_maps/libgpu_maps_emit_c.so gpu_maps/libgpu_maps_stream_c.so; do echo "$(md5sum < $f | cut -c1-32) $f"; done >> $O/sums-$1.txt
cat $O/sums-$1.txt
