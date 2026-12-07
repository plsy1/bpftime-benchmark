#!/bin/sh
# Guest smoke: the switch must change the trap cost of a probe on endbr64; then every leg once (3 s).
E=/sys/module/uprobes/parameters/emulate_endbr; T=/home/y/src/c1-hidden-tax/trap/tb
for e in N Y; do echo $e > $E; echo "emulate_endbr=$e: $(bpftrace -e "uprobe:$T:target { }" -c "taskset -c 3 $T 1000000" 2>/dev/null | grep -E '^[0-9.]+$') ns per call"; done
echo N > $E; echo "no probe: $(taskset -c 3 $T 1000000)"
python3 /home/y/src/vmkernel/guest/guest_run.py 1 3 /tmp/out/smoke.csv B,Kb0,Kb1,Dall,Dallpc,DallpcCS,DallpcX,Olpc
