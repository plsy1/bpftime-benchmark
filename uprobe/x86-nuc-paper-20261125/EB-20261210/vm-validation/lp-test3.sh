#!/bin/sh
# Guest script 3 (2026-12-10): endbr_emu v2 (resident, 'enable' switch) after the review: field/IP audit,
# negative controls, multi-CPU hits, fork without exec, attach/detach under load, rmmod while hit.
set -u
D=/home/y/src/livepatch-endbr; T=$D/test/lpt; M=$D/kmod/endbr_emu.ko; P=/sys/module/endbr_emu/parameters
addr() { awk -v s=$1 '$3==s{print "0x"$1}' /proc/kallsyms; }
cnt() { echo "analyzed=$(cat $P/analyzed) converted=$(cat $P/converted) missed=$(cat $P/missed)"; }
pr() { k=$1; shift; taskset -c 6 bpftrace -q -e "$k { @hits = count(); }" -c "$*" 2>&1 | tr '\n' ' '; echo; }
wide_start() { taskset -c 6 bpftrace -q -e "$1 { @hits = count(); }" > /tmp/bt.out 2>&1 & B=$!; sleep 4; }
wide_stop() { kill -INT $B; wait $B; tr '\n' ' ' < /tmp/bt.out; echo; }
echo "== kernel $(uname -r) tainted=$(cat /proc/sys/kernel/tainted)"
dmesg | grep -i -E "CET|IBT" | head -3
DEF=$(addr default_xol_ops); BR=$(addr branch_xol_ops)
echo "== bad parameter: address inside the table must be refused"
insmod $M default_xol_ops=$(printf '0x%x' $((DEF + 8))) branch_xol_ops=$BR; echo "insmod +8 rc=$?"
insmod $M default_xol_ops=$DEF branch_xol_ops=$BR; echo "insmod rc=$? enable=$(cat $P/enable)"; cnt
echo "== enable=0: resident but single-step"
pr uprobe:$T:target taskset -c 0 $T check 200000; cnt
echo 1 > $P/enable
echo "== enable=1: emulated"
pr uprobe:$T:target taskset -c 0 $T check 200000; cnt
echo "== audit: branch fields, IP delta, single-step path count (untimed)"
taskset -c 6 bpftrace -q -e "uprobe:$T:target { @hits = count(); }
 kprobe:branch_emulate_op { \$a = (struct arch_uprobe *)arg0; @f[\$a->branch.ilen, \$a->branch.opc1, \$a->branch.offs] = count();
   @ip0[tid] = ((struct pt_regs *)arg1)->ip; @r[tid] = arg1; }
 kretprobe:branch_emulate_op { @dip[((struct pt_regs *)@r[tid])->ip - @ip0[tid]] = count(); }
 kprobe:arch_uprobe_pre_xol { @prexol = count(); }" -c "taskset -c 0 $T check 50000" 2>&1 | tr '\n' ' '; echo
echo "== negative controls with enable=1 (converted must not change)"
cnt
LPT_FN=target32 pr uprobe:$T:target32 env LPT_FN=target32 taskset -c 0 $T check 100000; cnt
pr uprobe:$T:targetp env LPT_FN=targetp taskset -c 0 $T check 100000; cnt
BODY=$(nm $T | awk '$3=="body"{print "0x"$1}'); echo "body (target+4) at $BODY"
pr uprobe:$T:$BODY taskset -c 0 $T check 100000; cnt
echo "== same audit on the single-step path (enable=0): pre_xol should equal hits"
echo 0 > $P/enable
taskset -c 6 bpftrace -q -e "uprobe:$T:target { @hits = count(); } kprobe:branch_emulate_op { @emu = count(); } kprobe:arch_uprobe_pre_xol { @prexol = count(); }" -c "taskset -c 0 $T check 50000" 2>&1 | tr '\n' ' '; echo
echo 1 > $P/enable
echo "== multi-CPU threads (6 CPUs), enable=1 then 0"
pr uprobe:$T:target taskset -c 0-5 $T threads 6 200000; cnt
echo 0 > $P/enable; pr uprobe:$T:target taskset -c 0-5 $T threads 6 100000; echo 1 > $P/enable
echo "== fork without exec, system-wide probe, enable=1 (hits must be 10*20000)"
wide_start uprobe:$T:target; taskset -c 0-5 $T forkonly 10 20000; wide_stop; cnt
echo "== attach/detach x30 while 6 threads hit target, enable=1"
c0=$(cat $P/converted)
taskset -c 0-5 $T threads 6 4000000 > /tmp/lpt.out 2>&1 & L=$!
f=0; for i in $(seq 30); do taskset -c 6 bpftrace -q -e "uprobe:$T:target { @h = count(); } interval:ms:300 { exit(); }" > /tmp/b1.out 2>&1 || f=$((f+1)); done
wait $L; cat /tmp/lpt.out; echo "bpftrace failures=$f converted delta=$(( $(cat $P/converted) - c0 ))"; cnt
echo "== rmmod while converted probe is being hit"
wide_start uprobe:$T:target
taskset -c 0 $T check 3000000 > /tmp/lpt2.out 2>&1 & L=$!
sleep 1; echo 0 > $P/enable; echo "missed before rmmod=$(cat $P/missed)"; rmmod endbr_emu; echo "rmmod rc=$?"
wait $L; cat /tmp/lpt2.out; wide_stop
echo "== kernel log"
dmesg | grep -E "endbr_emu|WARNING|BUG|Oops|Call Trace|general protection|control protection" | grep -v "loaded (enable" | tail -10
echo "tainted=$(cat /proc/sys/kernel/tainted)"
echo "== done"
