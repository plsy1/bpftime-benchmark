#!/usr/bin/env bash
# R1 chain: pause maintenance timers (never tailscale-watchdog), R1 smoke, R1 (n = 20),
# then restore the timers on any exit.
set -u
R=/home/y/src/bpftime-x86-runs/paper-20261124; T=$R/timers-paused-20261206
TIMERS=(apt-daily.timer apt-daily-upgrade.timer man-db.timer fwupd-refresh.timer anacron.timer dpkg-db-backup.timer
        logrotate.timer e2scrub_all.timer fstrim.timer smartdns-adlist-update.timer systemd-tmpfiles-clean.timer)
mkdir -p $T; cp $R/timers-paused-20261204/RESTORE.sh $T/
: > $T/active-before.txt; for t in "${TIMERS[@]}"; do echo "$t $(systemctl is-active $t)" >> $T/active-before.txt; done
trap '$T/RESTORE.sh > $R/logs/R1-timers-restore.txt 2>&1' EXIT
for t in "${TIMERS[@]}"; do sudo -n systemctl stop "$t"; done; date "+%F %T" > $T/paused-at.txt
waitload() { until awk '{exit !($1 < 0.10)}' /proc/loadavg; do sleep 5; done; }
# 2. smoke
rm -rf $R/raw/R1smoke-20261206; waitload
$R/harness/session.sh R1smoke-20261206 $R/plans/R1smoke.txt > $R/logs/R1smoke-20261206.out 2>&1; s=$?; echo "smoke exit $s $(date +%T)"
[ $s -ne 0 ] && { echo "smoke failed, stopping"; exit 1; }
# 3. R1, with the load wait / retry of the other sessions
SID=R1-20261206-try1
for i in $(seq 10); do waitload; $R/harness/session.sh $SID $R/plans/R1.txt > $R/logs/$SID.out 2>&1; s=$?
  [ $s -ne 3 ] && ! grep -q "load too high" $R/logs/$SID.out && break; rm -rf $R/raw/$SID; sleep 60; done
echo "R1 exit $s $(date +%T)"
