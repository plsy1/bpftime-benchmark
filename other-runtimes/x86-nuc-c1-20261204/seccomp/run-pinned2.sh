#!/bin/bash
# 12-06: measure lock, CPUs 2/4/6 at 3.5 GHz, cost-runner2.sh, restore. Usage: run-pinned2.sh <rounds>
set -u
H=/home/y/src/bpftime-x86-runs/paper-20261124/harness
exec 9>/home/y/src/bpftime-x86-runs/paper-20261124/.measure.lock; flock -n 9 || { echo LOCK_BUSY; exit 1; }
ST=$PWD/pin-state-$(date +%Y%m%d-%H%M%S).txt
$H/pin-cpus.sh pin $ST 2:3500000 4:3500000 6:3500000 || { echo PIN_FAILED; exit 1; }
trap '$H/pin-cpus.sh restore $ST; echo restored >&2' EXIT
./cost-runner2.sh $1 cost2-r$1.csv
