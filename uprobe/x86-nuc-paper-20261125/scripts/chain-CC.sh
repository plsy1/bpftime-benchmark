#!/usr/bin/env bash
# CC chain (12-09): pause maintenance timers (never tailscale-watchdog), the CC content-check session, restore timers.
set -u
R=/home/y/src/bpftime-x86-runs/paper-20261124; T=$R/timers-paused-20261209cc
TIMERS=(apt-daily.timer apt-daily-upgrade.timer man-db.timer fwupd-refresh.timer anacron.timer dpkg-db-backup.timer
        logrotate.timer e2scrub_all.timer fstrim.timer smartdns-adlist-update.timer systemd-tmpfiles-clean.timer)
mkdir -p $T; cp $R/timers-paused-20261204/RESTORE.sh $T/
: > $T/active-before.txt; for t in "${TIMERS[@]}"; do echo "$t $(systemctl is-active $t)" >> $T/active-before.txt; done
trap '$T/RESTORE.sh > $R/logs/CC-timers-restore.txt 2>&1' EXIT
for t in "${TIMERS[@]}"; do sudo -n systemctl stop "$t"; done; date "+%F %T" > $T/paused-at.txt
waitload() { until awk '{exit !($1 < 0.10)}' /proc/loadavg; do sleep 5; done; }
export PAPER_IMAGE=bpftime-ssl-haproxy:x86-20261126
for i in $(seq 10); do waitload; rm -rf $R/raw/CC-20261209; $R/harness/session.sh CC-20261209 $R/plans/CC.txt > $R/logs/CC-20261209.out 2>&1; s=$?
  [ $s -ne 3 ] && ! grep -q "load too high" $R/logs/CC-20261209.out && break; sleep 60; done
echo "CC exit $s $(date +%T)"
