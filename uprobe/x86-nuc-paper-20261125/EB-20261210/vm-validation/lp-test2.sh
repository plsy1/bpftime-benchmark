#!/bin/sh
# Guest script 2 (2026-12-10): fork/exec children under a system-wide probe (bpftrace without -c, which would
# filter by pid), and a probe attached before the module is loaded (should stay single-stepped).
set -u
D=/home/y/src/livepatch-endbr; T=$D/test/lpt; M=$D/kmod/endbr_emu.ko
addr() { awk -v s=$1 '$3==s{print "0x"$1}' /proc/kallsyms; }
DEF=$(addr default_xol_ops); BR=$(addr branch_xol_ops)
wide() { # $1 kind, rest: lpt args; probe on all processes
  k=$1; shift
  taskset -c 2 bpftrace -q -e "$k:$T:target { @hits = count(); }" > /tmp/bt.out 2>&1 & B=$!
  sleep 4; taskset -c 0,1 $T "$@"; kill -INT $B; wait $B; tr '\n' ' ' < /tmp/bt.out; echo
}
echo "== kernel $(uname -r)"
echo "== fork/exec, module not loaded"; wide uprobe fork 10 20000
insmod $M default_xol_ops=$DEF branch_xol_ops=$BR; echo "insmod rc=$?"
echo "== fork/exec, module loaded"; wide uprobe fork 10 20000; wide uretprobe fork 10 20000
echo "converted=$(cat /sys/module/endbr_emu/parameters/converted)"
rmmod endbr_emu
echo "== probe attached before load stays single-stepped, new attach after load is emulated"
taskset -c 2 bpftrace -q -e "uprobe:$T:target { @hits = count(); }" > /tmp/bt.out 2>&1 & B=$!
sleep 4; taskset -c 0 $T check 100000
insmod $M default_xol_ops=$DEF branch_xol_ops=$BR; taskset -c 0 $T check 100000
kill -INT $B; wait $B; tr '\n' ' ' < /tmp/bt.out; echo
sleep 1; taskset -c 2 bpftrace -q -e "uprobe:$T:target { @hits = count(); }" -c "taskset -c 0 $T check 100000" 2>&1 | tr '\n' ' '; echo
echo "converted=$(cat /sys/module/endbr_emu/parameters/converted)"; rmmod endbr_emu
dmesg | grep -E "WARNING|BUG|Oops|Call Trace|general protection|control protection" | tail; echo "tainted=$(cat /proc/sys/kernel/tainted)"
echo "== done"
