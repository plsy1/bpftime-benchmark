#!/bin/bash
# Pin CPUs 2, 4, 6 at 3.5 GHz, run the cost rounds and the nginx rounds, restore. Usage: run-pinned.sh <cost-rounds> <nginx-rounds>
set -u
H=/home/y/src/bpftime-x86-runs/paper-20261124/harness
ST=$PWD/pin-state-$(date +%Y%m%d-%H%M%S).txt
$H/pin-cpus.sh pin $ST 2:3500000 4:3500000 6:3500000 || { echo PIN_FAILED; exit 1; }
trap '$H/pin-cpus.sh restore $ST; echo restored >&2' EXIT
[ "$1" -gt 0 ] && ./cost-runner.sh $1 cost-r$1.csv
[ "$2" -gt 0 ] && sudo -n docker run --rm --privileged --pid=host --network=host -v $PWD:/c1 bpftime-ssl-nginx:x86-20261026 bash /c1/nginx-run.sh $2
