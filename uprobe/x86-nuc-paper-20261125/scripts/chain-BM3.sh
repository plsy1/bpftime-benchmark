#!/usr/bin/env bash
# BM3 chain (12-09): pause maintenance timers (never tailscale-watchdog), BM3 smoke, three BM3 sessions (n = 20 each), restore timers.
set -u
R=/home/y/src/bpftime-x86-runs/paper-20261124; T=$R/timers-paused-20261209bm3
TIMERS=(apt-daily.timer apt-daily-upgrade.timer man-db.timer fwupd-refresh.timer anacron.timer dpkg-db-backup.timer
        logrotate.timer e2scrub_all.timer fstrim.timer smartdns-adlist-update.timer systemd-tmpfiles-clean.timer)
mkdir -p $T; cp $R/timers-paused-20261204/RESTORE.sh $T/
: > $T/active-before.txt; for t in "${TIMERS[@]}"; do echo "$t $(systemctl is-active $t)" >> $T/active-before.txt; done
trap '$T/RESTORE.sh > $R/logs/BM3-timers-restore.txt 2>&1' EXIT
for t in "${TIMERS[@]}"; do sudo -n systemctl stop "$t"; done; date "+%F %T" > $T/paused-at.txt
waitload() { until awk '{exit !($1 < 0.10)}' /proc/loadavg; do sleep 5; done; }
rm -rf $R/raw/BM3smoke-20261209; waitload
$R/harness/session.sh BM3smoke-20261209 $R/plans/BM3smoke.txt > $R/logs/BM3smoke-20261209.out 2>&1; s=$?; echo "smoke exit $s $(date +%T)"
[ $s -ne 0 ] && { echo "smoke failed, stopping"; exit 1; }
for k in 1 2 3; do SID=BM3-20261209-s$k
  for i in $(seq 10); do waitload; $R/harness/session.sh $SID $R/plans/BM3.txt > $R/logs/$SID.out 2>&1; s=$?
    [ $s -ne 3 ] && ! grep -q "load too high" $R/logs/$SID.out && break; rm -rf $R/raw/$SID; sleep 60; done
  echo "$SID exit $s $(date +%T)"; sleep 120
done
