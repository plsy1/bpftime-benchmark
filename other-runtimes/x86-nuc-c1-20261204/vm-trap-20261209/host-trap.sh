#!/bin/bash
# 12-09 bare-metal half of the trap calibration, same session: tb on CPU 2, bpftrace on CPU 4 (pinned by the chain).
T=/home/y/src/c1-hidden-tax/trap
echo "round,variant,ns"
for r in 1 2 3 4 5; do
  if [ $((r % 2)) -eq 1 ]; then L="none endbr push4 uret"; else L="uret push4 endbr none"; fi
  for v in $L; do
    case $v in
      none) x=$(taskset -c 2 $T/tb 2000000) ;;
      endbr) x=$(sudo -n taskset -c 4 bpftrace -e "uprobe:$T/tb:target { }" -c "taskset -c 2 $T/tb 2000000" 2>/dev/null | grep -E '^[0-9.]+$' | tail -1) ;;
      push4) x=$(sudo -n taskset -c 4 bpftrace -e "uprobe:$T/tb:0x1274 { }" -c "taskset -c 2 $T/tb 2000000 p" 2>/dev/null | grep -E '^[0-9.]+$' | tail -1) ;;
      uret) x=$(sudo -n taskset -c 4 bpftrace -e "uretprobe:$T/tb:target { }" -c "taskset -c 2 $T/tb 2000000" 2>/dev/null | grep -E '^[0-9.]+$' | tail -1) ;;
    esac
    echo "$r,$v,$x"
  done
done
