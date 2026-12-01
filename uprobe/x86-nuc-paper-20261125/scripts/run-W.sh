#!/usr/bin/env bash
# W (PREREG-W.md): waits for the lock, then runs with the usual load wait / retry.
# Usage: run-W.sh W
set -uo pipefail
R=/home/y/src/bpftime-x86-runs/paper-20261124; P=${1:?plan}; AT=${2:-}
if [ -n "$AT" ]; then t=$(date -d "$AT" +%s); while [ "$(date +%s)" -lt "$t" ]; do sleep 60; done; fi
SID=$P-$(date +%Y%m%d)-try${TRY:-1}
until flock -n "$R/.measure.lock" true; do sleep 30; done
waitload() { until awk '{exit !($1 < 0.10)}' /proc/loadavg; do sleep 5; done; }
for i in $(seq 20); do waitload; "$R/harness/session.sh" $SID "$R/plans/$P.txt" > "$R/logs/$SID.out" 2>&1; s=$?
  [ $s -ne 3 ] && ! grep -q "load too high" "$R/logs/$SID.out" && break; rm -rf "$R/raw/$SID"; sleep 60; done
echo "$P ($SID) exit $s $(date '+%F %T')"
