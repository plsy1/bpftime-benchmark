#!/usr/bin/env bash
# P4 chain (12-11): pause maintenance timers, run the P4 smoke then (if every smoke row is valid) the P4 session,
# restore timers on every exit path. No module, no sysctl change; never touches network, sshd, tailscale or
# tailscale-watchdog.timer. Start detached: setsid nohup .../chain-P4.sh > .../chain-P4.out 2>&1 &
set -u
export PATH=/usr/local/sbin:/usr/sbin:/sbin:/usr/local/bin:/usr/bin:/bin
R=/home/y/src/bpftime-x86-runs/paper-20261124; P=$R/plans/P4; T=$R/timers-paused-20261211p4
TIMERS=(apt-daily.timer apt-daily-upgrade.timer man-db.timer fwupd-refresh.timer anacron.timer dpkg-db-backup.timer
        logrotate.timer e2scrub_all.timer fstrim.timer smartdns-adlist-update.timer systemd-tmpfiles-clean.timer)
ev() { echo "$(date '+%F %T') $*" | tee -a $P/chain-events.txt; }
exec 8>>$R/.measure.lock; flock -n 8 || { echo "measure lock held"; exit 1; }
PAUSED=0
cleanup() { [ $PAUSED = 1 ] && { $T/RESTORE.sh > $P/timers-restore.txt 2>&1; ev "timers: $(cat $P/timers-restore.txt)"; }; }
trap cleanup EXIT
for d in $R/timers-paused-*; do [ -f $d/active-before.txt ] && [ ! -f $d/restored-at.txt ] && { ev "ABORT unrestored pause $d"; exit 2; }; done
(cd $P && sha256sum -c --quiet P4.sha256 2>/dev/null) || { head -3 $P/P4.sha256 | sha256sum -c --quiet || { ev "ABORT P4 hashes"; exit 2; }; }
mkdir -p $T; cp $R/timers-paused-20261204/RESTORE.sh $T/
: > $T/active-before.txt; for t in "${TIMERS[@]}"; do echo "$t $(systemctl is-active $t)" >> $T/active-before.txt; done
PAUSED=1; for t in "${TIMERS[@]}"; do sudo -n systemctl stop "$t"; done; date "+%F %T" > $T/paused-at.txt; ev "timers paused"
waitload() { local d=$((SECONDS + 1800)); until awk '{exit !($1 < 0.10)}' /proc/loadavg; do [ $SECONDS -lt $d ] || return 1; sleep 5; done; }
run() {  # $1 id $2 plan
  local s i
  for i in $(seq 10); do
    waitload || { ev "load never < 0.10 before $1"; return 9; }
    flock -u 8; setsid $R/harness/session.sh $1 $2 > $P/$1.out 2>&1; s=$?; flock -n 8 || { ev "ABORT lock taken"; exit 2; }
    [ $s -ne 3 ] && ! grep -q "load too high" $P/$1.out && break
    rm -rf $R/raw/$1; sleep 60
  done
  ev "$1 exit $s"; return $s
}
rm -rf $R/raw/P4smoke-20261211
run P4smoke-20261211 $R/plans/P4-smoke.txt || { ev "ABORT smoke failed"; exit 2; }
python3 - <<'PY' || { ev "ABORT smoke rows invalid"; exit 2; }
import json,sys
rows=[json.loads(l) for l in open('/home/y/src/bpftime-x86-runs/paper-20261124/raw/P4smoke-20261211/rows.jsonl')]
bad=[r for r in rows if not r.get('valid')]
print(len(rows),'rows', len(bad),'invalid'); sys.exit(1 if bad or len(rows) < 4 else 0)
PY
ev "smoke ok"
run P4-20261211 $P/P4.txt; ev "P4 done"
