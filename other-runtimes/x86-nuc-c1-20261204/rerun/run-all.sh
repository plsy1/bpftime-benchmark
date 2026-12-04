#!/bin/bash
# Pin CPUs 2 and 4 at 3.5 GHz, run the rotated rounds under the measure lock, restore.
set -u
H=/home/y/src/bpftime-x86-runs/paper-20261124/harness
ST=$PWD/pin-state-$(date +%Y%m%d-%H%M%S).txt
$H/pin-cpus.sh pin $ST 2:3500000 4:3500000 || { echo PIN_FAILED; exit 1; }
trap '$H/pin-cpus.sh restore $ST; echo restored >&2' EXIT
./runner.sh "$@"
