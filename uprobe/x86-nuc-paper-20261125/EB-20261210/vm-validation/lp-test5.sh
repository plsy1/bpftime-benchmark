#!/bin/sh
# Guest script 5 (2026-12-10): t4 with lpt stopping cleanly on SIGTERM so its per-call verification is reported.
# attach/detach x30 while 6 threads keep hitting target (timed mode).
set -u
D=/home/y/src/livepatch-endbr; T=$D/test/lpt; M=$D/kmod/endbr_emu.ko; P=/sys/module/endbr_emu/parameters
addr() { awk -v s=$1 '$3==s{print "0x"$1}' /proc/kallsyms; }
cnt() { echo "analyzed=$(cat $P/analyzed) converted=$(cat $P/converted) missed=$(cat $P/missed)"; }
DEF=$(addr default_xol_ops); BR=$(addr branch_xol_ops)
DEF8=$(python3 -I -c "print(hex(int('$DEF',16)+8))"); BR8=$(python3 -I -c "print(hex(int('$BR',16)+8))")
echo "default=$DEF default+8=$DEF8"
insmod $M default_xol_ops=$DEF8 branch_xol_ops=$BR; echo "insmod default+8 rc=$?"
insmod $M default_xol_ops=$DEF branch_xol_ops=$BR8; echo "insmod branch+8 rc=$?"
dmesg | grep "endbr_emu:" | grep -v -E "taints|verification" | tail -3
insmod $M default_xol_ops=$DEF branch_xol_ops=$BR enable=1; echo "insmod rc=$? enable=$(cat $P/enable)"; cnt
echo "== attach/detach x30 while 6 threads hit target (enable=1)"
taskset -c 0-5 $T timed 6 600 > /tmp/lpt.out 2>&1 & L=$!
sleep 1; f=0; c0=$(cat $P/converted); a0=$(cat $P/analyzed)
for i in $(seq 30); do
  taskset -c 6 bpftrace -q -e "uprobe:$T:target { @h = count(); } interval:ms:500 { exit(); }" > /tmp/b1.out 2>&1 || f=$((f+1))
  grep -q "@h:" /tmp/b1.out || echo "iter $i: no hits: $(tr '\n' ' ' < /tmp/b1.out)"
done
echo "bpftrace failures=$f analyzed delta=$(( $(cat $P/analyzed) - a0 )) converted delta=$(( $(cat $P/converted) - c0 ))"
tail -c 300 /tmp/b1.out | tr '\n' ' '; echo
echo "== same with enable toggling every attach"
c0=$(cat $P/converted); a0=$(cat $P/analyzed)
for i in $(seq 20); do echo $((i % 2)) > $P/enable; taskset -c 6 bpftrace -q -e "uprobe:$T:target { @h = count(); } interval:ms:500 { exit(); }" > /tmp/b1.out 2>&1 || f=$((f+1)); done
echo "analyzed delta=$(( $(cat $P/analyzed) - a0 )) converted delta=$(( $(cat $P/converted) - c0 )) (expect 20 / 10)"
kill -TERM $L; wait $L; echo "lpt rc=$?"; cat /tmp/lpt.out
echo 0 > $P/enable; cnt; rmmod endbr_emu; echo "rmmod rc=$?"
dmesg | grep -E "WARNING|BUG|Oops|Call Trace|general protection|control protection" | tail -5
echo "tainted=$(cat /proc/sys/kernel/tainted)"
echo "== done"
