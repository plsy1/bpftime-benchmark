#!/usr/bin/env bash
# 12-07: pause maintenance timers (never tailscale-watchdog), pinned e2e2 rounds, restore the timers on any exit.
set -u
R=/home/y/src/bpftime-x86-runs/paper-20261124; T=$R/timers-paused-20261207; E=/home/y/src/c1-hidden-tax/e2e-others
TIMERS=(apt-daily.timer apt-daily-upgrade.timer man-db.timer fwupd-refresh.timer anacron.timer dpkg-db-backup.timer
        logrotate.timer e2scrub_all.timer fstrim.timer smartdns-adlist-update.timer systemd-tmpfiles-clean.timer)
mkdir -p $T; cp $R/timers-paused-20261204/RESTORE.sh $T/
: > $T/active-before.txt; for t in "${TIMERS[@]}"; do echo "$t $(systemctl is-active $t)" >> $T/active-before.txt; done
trap '$T/RESTORE.sh > $E/timers-restore.txt 2>&1' EXIT
for t in "${TIMERS[@]}"; do sudo -n systemctl stop "$t"; done; date "+%F %T" > $T/paused-at.txt
until awk '{exit !($1 < 0.30)}' /proc/loadavg; do sleep 5; done
cd $E && ./run-pinned.sh 10 10 r10.csv > run-pinned.log 2>&1
echo "e2e2 exit $? $(date +%T)"
