#!/bin/bash
# Boot the C1 guest (no network device), run one guest script, wait for power-off. Usage: vm-run.sh <guest-script> <tag>
# vCPU i is pinned to host CPU MAP[i]; the guest root (ROOT, default rootfs/ = the harness image + builds) is shared read-only, out/<tag>/ is writable.
set -u
S=$1; TAG=$2; V=/home/y/src/livepatch-endbr/vm; OUT=$V/out/$TAG; MAP=(2 6 4 8 9 10 11)
mkdir -p $OUT; rm -f $OUT/*; Q=$V/qmp-$TAG.sock; sudo -n rm -f $Q
sudo -n qemu-system-x86_64 -enable-kvm -cpu host -smp ${#MAP[@]} -m 8G -nic none -nographic -no-reboot \
  -kernel /boot/vmlinuz-6.12.113+deb13-amd64 -initrd $V/initramfs.img \
  -append "root=host9p rootfstype=9p rootflags=trans=virtio,version=9p2000.L,cache=loose ro console=ttyS0 init=$V/guest/init.sh c1script=$S mitigations=auto panic=1 quiet" \
  -fsdev local,id=r,path=${ROOT:-/},security_model=none,readonly=on -device virtio-9p-pci,fsdev=r,mount_tag=host9p \
  -fsdev local,id=o,path=$OUT,security_model=none -device virtio-9p-pci,fsdev=o,mount_tag=out \
  -qmp unix:$Q,server,nowait -serial file:$OUT/console.txt -monitor none > $OUT/qemu.txt 2>&1 &
QP=$!
for i in $(seq 50); do sudo -n test -S $Q && break; sleep 0.2; done
sudo -n python3 -I - $Q "${MAP[*]}" <<'PY' > $OUT/pin.txt 2>&1
import json, socket, subprocess, sys
s = socket.socket(socket.AF_UNIX); s.connect(sys.argv[1]); f = s.makefile('rw')
f.readline(); f.write(json.dumps({"execute": "qmp_capabilities"}) + "\n"); f.flush(); f.readline()
f.write(json.dumps({"execute": "query-cpus-fast"}) + "\n"); f.flush()
r = json.loads(f.readline())
m = sys.argv[2].split()
for c in r["return"]:
    i, tid = c["cpu-index"], c["thread-id"]
    subprocess.run(["taskset", "-pc", m[i], str(tid)], check=True)
    print(f"vcpu {i} thread {tid} -> host cpu {m[i]}")
PY
wait $QP; echo "qemu exit $?" >> $OUT/qemu.txt; sudo -n rm -f $Q; sudo -n chown -R y:y $OUT
