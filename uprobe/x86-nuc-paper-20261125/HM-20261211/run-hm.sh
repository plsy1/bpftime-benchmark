#!/bin/bash
# HM run (12-11). Usage: run-hm.sh <rounds> <out.csv>
set -u
R=$1; OUT=$2; P=/home/y/src/c1-hidden-tax/hookmb; H=/home/y/src/bpftime-x86-runs/paper-20261124/harness
B=/home/y/src/bpftime-paper/official-4708f409/build-paper-official/runtime
exec 9>/home/y/src/bpftime-x86-runs/paper-20261124/.measure.lock; flock -n 9 || { echo LOCK_BUSY; exit 1; }
ST=$P/pin-state-$(date +%Y%m%d-%H%M%S).txt
$H/pin-cpus.sh pin $ST 2:3500000 4:3500000 6:3500000 || { echo PIN_FAILED; exit 1; }
trap '$H/pin-cpus.sh restore $ST; echo restored >&2' EXIT
echo "round,variant,ns" > $OUT
run_k() { sudo -n taskset -c 4 $P/ub $P/tb $1 $2 > $P/ub.log 2>&1 & for i in $(seq 50); do grep -q Successfully $P/ub.log 2>/dev/null && break; sleep 0.1; done
          if grep -q Successfully $P/ub.log; then v=$(taskset -c 2 $P/tb 2000000 $3); else v=NA; fi; sudo -n pkill -INT -x ub; wait; echo $v; }
run_u() { taskset -c 4 env LD_PRELOAD=$B/syscall-server/libbpftime-syscall-server.so $P/ub $P/tb $1 $2 > $P/ub.log 2>&1 & for i in $(seq 100); do grep -q Successfully $P/ub.log 2>/dev/null && break; sleep 0.1; done; sleep 1
          if grep -q Successfully $P/ub.log; then v=$(taskset -c 2 env LD_PRELOAD=$B/agent/libbpftime-agent.so $P/tb 2000000 $3 2>/dev/null | tail -1); else v=NA; fi; pkill -INT -x ub; wait; echo $v; }
for r in $(seq 1 $R); do
  for name in $(printf "none\nK0\nK0p\nK4p\nU0\nU0p\n" | shuf --random-source=<(yes "hm$r")); do
    case $name in
      none) v=$(taskset -c 2 $P/tb 2000000);;
      K0) v=$(run_k target 0 "");; K0p) v=$(run_k target_push 0 p);; K4p) v=$(run_k target_push 4 p);;
      U0) v=$(run_u target 0 "");; U0p) v=$(run_u target_push 0 p);;
    esac
    echo "$r,$name,$v" >> $OUT
  done
  echo "round $r $(date +%T)" >&2
done
