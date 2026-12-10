#!/bin/bash
# Pinned, rotated LTTng ledger rounds (session L, 12-11): run-pinned2.sh <rounds> <secs> <out.csv>
# Holds the measure lock; CPUs 2,4,6 at 3.5 GHz (nginx on 2,6; sessiond/consumerd on 4); wrk on 8-11.
set -u
R=$1; SECS=$2; OUT=$3
H=/home/y/src/bpftime-x86-runs/paper-20261124/harness
LOCK=/home/y/src/bpftime-x86-runs/paper-20261124/.measure.lock
exec 9>$LOCK; flock -n 9 || { echo LOCK_BUSY; exit 1; }
ST=$PWD/pin-state-$(date +%Y%m%d-%H%M%S).txt
$H/pin-cpus.sh pin $ST 2:3500000 4:3500000 6:3500000 || { echo PIN_FAILED; exit 1; }
trap '$H/pin-cpus.sh restore $ST; echo restored >&2' EXIT
CFG=(B P0 Lown Lcache Lsys Lsec SEC Lgcpu Lclk Lpvr Lrt Lalla); NC=${#CFG[@]}
echo "round,config,rps,requests,events,discarded,idc_mode,load1" > $OUT
for r in $(seq 0 $((R-1))); do
  for k in $(seq 0 $((NC-1))); do
    c=${CFG[$(( (k + r) % NC ))]}
    L=$(cut -d' ' -f1 /proc/loadavg)
    set -- $(./e2e-run2.sh $c $SECS)
    echo "$r,$c,$1,$2,$3,$4,$5,$L" | tee -a $OUT
  done
done
