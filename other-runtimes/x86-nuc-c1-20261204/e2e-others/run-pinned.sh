#!/bin/bash
# Pinned, rotated end-to-end rounds for DynamoRIO, uftrace, gVisor (12-07): run-pinned.sh <rounds> <secs> <out.csv>
# Holds the measure lock; CPUs 2,4,6 at 3.5 GHz (nginx on 2,6; sessiond/consumerd on 4); wrk on 8-11.
set -u
R=$1; SECS=$2; OUT=$3
H=/home/y/src/bpftime-x86-runs/paper-20261124/harness
LOCK=/home/y/src/bpftime-x86-runs/paper-20261124/.measure.lock
exec 9>$LOCK; flock -n 9 || { echo LOCK_BUSY; exit 1; }
ST=$PWD/pin-state-$(date +%Y%m%d-%H%M%S).txt
$H/pin-cpus.sh pin $ST 2:3500000 4:3500000 6:3500000 || { echo PIN_FAILED; exit 1; }
trap '$H/pin-cpus.sh restore $ST; echo restored >&2' EXIT
CFG=(B D0 Dn Dd Ds U0 U1 Bn G)
echo "round,config,rps,requests,load1" > $OUT
for r in $(seq 0 $((R-1))); do
  for k in $(seq 0 8); do
    c=${CFG[$(( (k + r) % 9 ))]}
    L=$(cut -d' ' -f1 /proc/loadavg)
    set -- $(./e2e2-run.sh $c $SECS)
    echo "$r,$c,$1,$2,$L" | tee -a $OUT
  done
done
