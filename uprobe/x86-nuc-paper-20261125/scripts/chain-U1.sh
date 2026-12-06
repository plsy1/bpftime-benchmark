#!/usr/bin/env bash
# U1 chain: pause maintenance timers (never tailscale-watchdog), E5 check of Dallpc (I9u), U1 smoke, U1 (n = 20),
# then restore the timers on any exit.
set -u
R=/home/y/src/bpftime-x86-runs/paper-20261124; T=$R/timers-paused-20261205
TIMERS=(apt-daily.timer apt-daily-upgrade.timer man-db.timer fwupd-refresh.timer anacron.timer dpkg-db-backup.timer
        logrotate.timer e2scrub_all.timer fstrim.timer smartdns-adlist-update.timer systemd-tmpfiles-clean.timer)
mkdir -p $T; cp $R/timers-paused-20261204/RESTORE.sh $T/
: > $T/active-before.txt; for t in "${TIMERS[@]}"; do echo "$t $(systemctl is-active $t)" >> $T/active-before.txt; done
trap '$T/RESTORE.sh > $R/logs/U1-timers-restore.txt 2>&1' EXIT
for t in "${TIMERS[@]}"; do sudo -n systemctl stop "$t"; done; date "+%F %T" > $T/paused-at.txt
waitload() { until awk '{exit !($1 < 0.10)}' /proc/loadavg; do sleep 5; done; }
# 1. exactness of the one Tern binary (predictions e5/PREDICTIONS-v7.md)
waitload
python3 $R/e5/run_e5.py --legs K,Dallpc+BPFTIME_CAREFUL=1+BPFTIME_SECCOMP_NOTIFY=1,Dallpc+BPFTIME_DIAG_EXACT=1 \
  --scenarios W1,W2,W3,W3c,W5,W6,W6t,W6tc,W7g,W7r,W8a,W8b,W8c,W8d,W12,W7t,W5r --iters 500 \
  --out $R/e5/results/I9u-20261205.jsonl > $R/e5/results/I9u-20261205.log 2>&1; echo "I9u exit $? $(date +%T)"
# 2. smoke
rm -rf $R/raw/U1smoke-20261205; waitload
$R/harness/session.sh U1smoke-20261205 $R/plans/U1smoke.txt > $R/logs/U1smoke-20261205.out 2>&1; s=$?; echo "smoke exit $s $(date +%T)"
[ $s -ne 0 ] && { echo "smoke failed, stopping"; exit 1; }
# 3. U1, with the load wait / retry of the other sessions
SID=U1-20261205-try1
for i in $(seq 10); do waitload; $R/harness/session.sh $SID $R/plans/U1.txt > $R/logs/$SID.out 2>&1; s=$?
  [ $s -ne 3 ] && ! grep -q "load too high" $R/logs/$SID.out && break; rm -rf $R/raw/$SID; sleep 60; done
echo "U1 exit $s $(date +%T)"
