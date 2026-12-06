#!/bin/bash
# Trap calibration (12-06): kernel uprobe cost by probe site, pinned. Usage: trap-run.sh <rounds> <out.csv>
set -u
R=$1; OUT=$2; T=/home/y/src/c1-hidden-tax/trap; H=/home/y/src/bpftime-x86-runs/paper-20261124/harness
exec 9>/home/y/src/bpftime-x86-runs/paper-20261124/.measure.lock; flock -n 9 || { echo LOCK_BUSY; exit 1; }
ST=$T/pin-state-$(date +%Y%m%d-%H%M%S).txt
$H/pin-cpus.sh pin $ST 2:3500000 4:3500000 6:3500000 || { echo PIN_FAILED; exit 1; }
trap '$H/pin-cpus.sh restore $ST; echo restored >&2' EXIT
echo "round,variant,ns" > $OUT
# variant name : bpftrace probe ("-" = none) : tb extra arg
V="none:-:
entry_endbr:uprobe:$T/tb:target:
plus4_lea:uprobe:$T/tb:0x1264:
push_entry:uprobe:$T/tb:target_push:p
plus4_push:uprobe:$T/tb:0x1274:p
uretprobe:uretprobe:$T/tb:target:"
for r in $(seq 1 $R); do
  while IFS= read -r line; do
    name=${line%%:*}; rest=${line#*:}; arg=${rest##*:}; probe=${rest%:*}
    if [ "$probe" = "-" ]; then v=$(taskset -c 2 $T/tb 2000000 $arg)
    else v=$(sudo -n taskset -c 4 bpftrace -e "$probe { }" -c "taskset -c 2 $T/tb 2000000 $arg" 2>/dev/null | grep -E '^[0-9.]+$' | tail -1); fi
    echo "$r,$name,$v" >> $OUT
  done < <(echo "$V" | shuf --random-source=<(yes "trap$r"))
  echo "round $r $(date +%T)" >&2
done
