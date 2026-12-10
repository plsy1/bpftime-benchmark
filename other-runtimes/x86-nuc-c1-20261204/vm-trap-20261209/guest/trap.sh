#!/bin/sh
# 12-09 VM trap calibration (reviewer B r14 W3): kernel uprobe cost per hit in the guest, same tb and variants as the
# bare-metal trap-run.sh; tb on vCPU 0 (host CPU 2, 3.5 GHz), bpftrace on vCPU 2 (host CPU 4); 5 rotated rounds, 2M calls.
E=/sys/module/uprobes/parameters/emulate_endbr; T=/home/y/src/c1-hidden-tax/trap
echo "round,variant,ns"
for r in 1 2 3 4 5; do
  for v in $( [ $((r % 2)) -eq 1 ] && echo "none endbr_Y endbr_N push4_Y uret_Y" || echo "uret_Y push4_Y endbr_N endbr_Y none" ); do
    case $v in
      none) echo N > $E; x=$(taskset -c 0 $T/tb 2000000) ;;
      endbr_Y) echo Y > $E; x=$(taskset -c 2 bpftrace -e "uprobe:$T/tb:target { }" -c "taskset -c 0 $T/tb 2000000" 2>/dev/null | grep -E '^[0-9.]+$' | tail -1) ;;
      endbr_N) echo N > $E; x=$(taskset -c 2 bpftrace -e "uprobe:$T/tb:target { }" -c "taskset -c 0 $T/tb 2000000" 2>/dev/null | grep -E '^[0-9.]+$' | tail -1) ;;
      push4_Y) echo Y > $E; x=$(taskset -c 2 bpftrace -e "uprobe:$T/tb:0x1274 { }" -c "taskset -c 0 $T/tb 2000000 p" 2>/dev/null | grep -E '^[0-9.]+$' | tail -1) ;;
      uret_Y) echo Y > $E; x=$(taskset -c 2 bpftrace -e "uretprobe:$T/tb:target { }" -c "taskset -c 0 $T/tb 2000000" 2>/dev/null | grep -E '^[0-9.]+$' | tail -1) ;;
    esac
    echo "$r,$v,$x"
  done
done
echo N > $E
