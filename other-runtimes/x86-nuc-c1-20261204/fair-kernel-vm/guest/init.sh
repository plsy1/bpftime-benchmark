#!/bin/sh
# Guest PID 1 (C1 fair baseline, 12-07). Root = the host filesystem, read-only over 9p; no network device.
mount -t proc proc /proc; mount -t sysfs sys /sys; mount -t devtmpfs dev /dev 2>/dev/null
mkdir -p /dev/shm /dev/pts; mount -t tmpfs tmpfs /dev/shm; mount -t devpts devpts /dev/pts
for d in /tmp /run /var/tmp /var/log /root; do mount -t tmpfs tmpfs $d; done
mount -t bpf bpf /sys/fs/bpf 2>/dev/null; mount -t debugfs debugfs /sys/kernel/debug 2>/dev/null; mount -t tracefs tracefs /sys/kernel/tracing 2>/dev/null
mkdir -p /tmp/out; mount -t 9p -o trans=virtio,version=9p2000.L out /tmp/out
ip link set lo up
export HOME=/root PATH=/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin
echo "guest up $(uname -r) $(nproc) cpus" > /tmp/out/boot.txt
cat /proc/cmdline >> /tmp/out/boot.txt
SCRIPT=$(sed -n 's/.*c1script=\([^ ]*\).*/\1/p' /proc/cmdline)
[ -n "$SCRIPT" ] && sh -c "$SCRIPT" > /tmp/out/run.log 2>&1
sync; echo o > /proc/sysrq-trigger
while true; do sleep 1; done
