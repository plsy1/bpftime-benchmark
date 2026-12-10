#!/usr/bin/env bash
# 12-09 VM trap calibration (bare-metal half first, same pinning): measure lock, host CPUs pinned as the harness (P 2/4/6 at 3.5 GHz, E 8-11 at 2.5 GHz),
# maintenance timers paused (never tailscale-watchdog), the VM session, then everything restored.
set -u
R=/home/y/src/bpftime-x86-runs/paper-20261124; H=$R/harness; V=/home/y/src/vmkernel; T=$R/timers-paused-20261209trap
exec 9>$R/.measure.lock; flock -n 9 || { echo LOCK_BUSY; exit 1; }
TIMERS=(apt-daily.timer apt-daily-upgrade.timer man-db.timer fwupd-refresh.timer anacron.timer dpkg-db-backup.timer
        logrotate.timer e2scrub_all.timer fstrim.timer smartdns-adlist-update.timer systemd-tmpfiles-clean.timer)
mkdir -p $T; cp $R/timers-paused-20261204/RESTORE.sh $T/
: > $T/active-before.txt; for t in "${TIMERS[@]}"; do echo "$t $(systemctl is-active $t)" >> $T/active-before.txt; done
ST=$V/pin-state-$(date +%Y%m%d-%H%M%S).txt
trap '$H/pin-cpus.sh restore $ST > $V/pin-restore.txt 2>&1; $T/RESTORE.sh > $V/timers-restore.txt 2>&1' EXIT
for t in "${TIMERS[@]}"; do sudo -n systemctl stop "$t"; done
$H/pin-cpus.sh pin $ST 2:3500000 4:3500000 6:3500000 8:2500000 9:2500000 10:2500000 11:2500000 || { echo PIN_FAILED; exit 1; }
until awk '{exit !($1 < 0.30)}' /proc/loadavg; do sleep 5; done
mkdir -p $V/out/trap-host && $V/host-trap.sh > $V/out/trap-host/host.csv 2>$V/out/trap-host/err.txt; cd $V && ROOT=/ ./vm-run.sh /home/y/src/vmkernel/guest/trap.sh trap
echo "trap exit $? $(date +%T)"
