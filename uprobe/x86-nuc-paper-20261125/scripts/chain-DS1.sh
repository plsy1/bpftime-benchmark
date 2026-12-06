#!/usr/bin/env bash
# DS1 smoke, then DS1 (n = 20), then restore the maintenance timers paused for it.
set -u
R=/home/y/src/bpftime-x86-runs/paper-20261124
trap '$R/timers-paused-20261204/RESTORE.sh > $R/logs/DS1-timers-restore.txt 2>&1' EXIT
waitload() { until awk '{exit !($1 < 0.10)}' /proc/loadavg; do sleep 5; done; }
rm -rf $R/raw/DS1smoke-20261204; waitload
$R/harness/session.sh DS1smoke-20261204 $R/plans/DS1smoke.txt > $R/logs/DS1smoke-20261204.out 2>&1; echo "smoke exit $?"
$R/scripts/run-DS1.sh
