#!/bin/sh
# Guest script (2026-12-10): correctness and stress test of endbr_emu.ko on Debian's stock 6.12.113 kernel.
set -u
D=/home/y/src/livepatch-endbr; T=$D/test/lpt; M=$D/kmod/endbr_emu.ko
addr() { awk -v s=$1 '$3==s{print "0x"$1}' /proc/kallsyms; }
pr() { # kind, lpt args: run lpt under bpftrace with a uprobe/uretprobe on target
  k=$1; shift
  taskset -c 2 bpftrace -q -e "$k:$T:target { @hits = count(); }" -c "taskset -c 0 $T $*" 2>&1 | tr '\n' ' '; echo
}
conv() { echo "analyzed=$(cat /sys/module/endbr_emu/parameters/analyzed 2>/dev/null) converted=$(cat /sys/module/endbr_emu/parameters/converted 2>/dev/null)"; }
echo "== kernel $(uname -r) tainted=$(cat /proc/sys/kernel/tainted)"
DEF=$(addr default_xol_ops); BR=$(addr branch_xol_ops); echo "default_xol_ops=$DEF branch_xol_ops=$BR"
echo "== A no probe"; taskset -c 0 $T check 2000000
echo "== B probes, module not loaded (single step)"
pr uprobe check 200000; pr uretprobe check 200000
echo "== C1 bad parameters must be refused"
insmod $M default_xol_ops=$BR branch_xol_ops=$DEF; echo "insmod swapped rc=$?"
insmod $M default_xol_ops=0x1 branch_xol_ops=$BR; echo "insmod bogus rc=$?"
echo "== C2 load"
insmod $M default_xol_ops=$DEF branch_xol_ops=$BR; echo "insmod rc=$?"; conv
pr uprobe check 200000; conv
pr uretprobe check 200000; conv
pr uprobe threads 8 100000
pr uprobe fork 20 20000
pr uretprobe threads 8 100000
echo "== D attach/detach x30 with module loaded"
f=0; for i in $(seq 30); do o=$(pr uprobe check 20000); case "$o" in *"ok 0 bad"*) ;; *) f=$((f+1)); echo "iter $i: $o";; esac; done; echo "attach loop failures=$f"; conv
echo "== E unload; probes single-step again"
rmmod endbr_emu; echo "rmmod rc=$?"
pr uprobe check 200000
echo "== F load/unload x30, then probe with module loaded and unloaded"
f=0; for i in $(seq 30); do insmod $M default_xol_ops=$DEF branch_xol_ops=$BR || f=$((f+1)); rmmod endbr_emu || f=$((f+1)); done; echo "load/unload failures=$f"
insmod $M default_xol_ops=$DEF branch_xol_ops=$BR; pr uprobe check 200000; conv; rmmod endbr_emu
pr uprobe check 200000
echo "== G kernel log"
dmesg | grep -E "endbr_emu|WARNING|BUG|Oops|Call Trace|general protection|control protection" | tail -40
echo "tainted=$(cat /proc/sys/kernel/tainted)"
echo "== done"
