#!/usr/bin/env bash
# LY chain (12-09): pause maintenance timers (never tailscale-watchdog), the LY layout-rebuild session, restore timers.
set -u
R=/home/y/src/bpftime-x86-runs/paper-20261124; T=$R/timers-paused-20261209ly
TIMERS=(apt-daily.timer apt-daily-upgrade.timer man-db.timer fwupd-refresh.timer anacron.timer dpkg-db-backup.timer
        logrotate.timer e2scrub_all.timer fstrim.timer smartdns-adlist-update.timer systemd-tmpfiles-clean.timer)
mkdir -p $T; cp $R/timers-paused-20261204/RESTORE.sh $T/
: > $T/active-before.txt; for t in "${TIMERS[@]}"; do echo "$t $(systemctl is-active $t)" >> $T/active-before.txt; done
trap '$T/RESTORE.sh > $R/logs/LY-timers-restore.txt 2>&1' EXIT
for t in "${TIMERS[@]}"; do sudo -n systemctl stop "$t"; done; date "+%F %T" > $T/paused-at.txt
waitload() { until awk '{exit !($1 < 0.10)}' /proc/loadavg; do sleep 5; done; }
for i in $(seq 10); do waitload; rm -rf $R/raw/LY-20261209; $R/harness/session.sh LY-20261209 $R/plans/LY.txt > $R/logs/LY-20261209.out 2>&1; s=$?
  [ $s -ne 3 ] && ! grep -q "load too high" $R/logs/LY-20261209.out && break; sleep 60; done
echo "LY exit $s $(date +%T)"
