#!/usr/bin/env bash
# EB chain (12-10, revised after review; NOT run yet). Bare-metal endbr64 single step vs emulation on the stock kernel.
# Start detached:  setsid nohup /home/y/src/livepatch-endbr/session/chain-EB.sh > /home/y/src/livepatch-endbr/session/chain-EB.out 2>&1 &
# Steps: preflight (lock, harness patched, no unrestored timer pause, libssl hash) -> pause timers -> temporary panic
# sysctls -> insmod with fresh kallsyms addresses -> IBT/kernel-log gate -> bare-metal lpt smoke -> audit pair ->
# EB smoke (gated on its rows) -> EB session -> audit pair again -> enable=0, rmmod -> restore.
# Every exit path runs cleanup. Never touches network, sshd, tailscale or tailscale-watchdog.timer.
set -u
export PATH=/usr/local/sbin:/usr/sbin:/sbin:/usr/local/bin:/usr/bin:/bin  # v2: sysctl lives in /usr/sbin (v1 failed under nohup)
R=/home/y/src/bpftime-x86-runs/paper-20261124; E=/home/y/src/livepatch-endbr; S=$E/session
D=$(date +%Y%m%d-%H%M); LOG=$S/logs/$D; mkdir -p $LOG; T=$R/timers-paused-${D}eb
M=$E/kmod/endbr_emu.ko; P=/sys/module/endbr_emu/parameters; LIBSSL_SHA=a40e7b67489bbd257e432c700ff8f6a1ad796425b5eccecdc2930127fdd86624
TIMERS=(apt-daily.timer apt-daily-upgrade.timer man-db.timer fwupd-refresh.timer anacron.timer dpkg-db-backup.timer
        logrotate.timer e2scrub_all.timer fstrim.timer smartdns-adlist-update.timer systemd-tmpfiles-clean.timer)
SYSCTLS=(kernel.panic_on_oops kernel.softlockup_panic kernel.hardlockup_panic)
ev() { echo "$(date '+%F %T') $*" | tee -a $LOG/chain-events.txt; }

# --- measure lock: held by the chain except while session.sh (which takes it itself) runs
exec 8>>$R/.measure.lock; flock -n 8 || { echo "measure lock held"; exit 1; }
relock() { flock -n 8 || { ev "ABORT: lock taken by someone else between steps"; exit 2; }; }

CHILD=; PAUSED=0; SYSSET=0; INSMODDED=0; RC=0
cleanup() {
  set +e
  sudo -n pkill -INT -x bpftrace 2>/dev/null
  if [ -d $P ]; then echo N | sudo -n tee $P/enable >/dev/null
    ev "module final analyzed=$(cat $P/analyzed) converted=$(cat $P/converted) missed=$(cat $P/missed)"
    sudo -n rmmod endbr_emu && ev "rmmod ok" || ev "WARNING: rmmod failed"; fi
  [ -d $P ] && ev "WARNING: endbr_emu still loaded"
  klog > $LOG/klog-new.txt 2>/dev/null
  if [ $SYSSET = 1 ]; then while read -r s v; do [[ $v =~ ^[0-9]+$ ]] || v=0; sudo -n sysctl -q -w $s=$v || ev "WARNING: sysctl $s restore"; done < $LOG/sysctl-orig.txt; fi
  for s in kernel.panic "${SYSCTLS[@]}"; do echo "$s $(sysctl -n $s)"; done > $LOG/sysctl-after.txt
  [ $PAUSED = 1 ] && { $T/RESTORE.sh > $LOG/timers-restore.txt 2>&1; ev "timers: $(cat $LOG/timers-restore.txt)"; }
  echo "tainted $(cat /proc/sys/kernel/tainted)" >> $LOG/chain-events.txt
  ip -br addr > $LOG/net-after.txt; ip route >> $LOG/net-after.txt
  diff $LOG/net-before.txt $LOG/net-after.txt > $LOG/net-diff.txt && ev "network unchanged" || ev "WARNING: network differs"
}
trap 'cleanup; exit $RC' EXIT
on_sig() { ev "signal $1"; [ -n "$CHILD" ] && { sudo -n kill -TERM -- -$CHILD 2>/dev/null; wait $CHILD; }; RC=$2; exit $2; }
trap 'on_sig TERM 143' TERM; trap 'on_sig HUP 129' HUP; trap 'on_sig INT 130' INT
die() { ev "ABORT: $*"; RC=2; exit 2; }

# v2: the ring buffer is full after weeks of uptime, so "new lines" come from the journal since START, not dmesg line counts
START=$(date +%s); klog() { sudo -n journalctl -k --since "@$START" -o short-monotonic --no-pager; }
klog > /dev/null || { echo "sudo journalctl failed"; exit 1; }
sudo -n dmesg > $LOG/dmesg-before.txt; T0=$(cat /proc/sys/kernel/tainted)
ip -br addr > $LOG/net-before.txt; ip route >> $LOG/net-before.txt
abort_if_bad() {  # gates between steps: new kernel-log lines, taint bits beyond O|E, module counters
  klog | grep -E "WARNING:|BUG:|Oops|control protection|general protection" && die "kernel log at $1"
  t=$(cat /proc/sys/kernel/tainted); [ $(( t & ~(T0 | 12288) )) -eq 0 ] || die "taint $t at $1"
  [ -d $P ] && [ "$(cat $P/missed)" = 0 ] || die "module missing or missed>0 at $1"
}
waitload() { local d=$((SECONDS + 1800)); until awk '{exit !($1 < 0.10)}' /proc/loadavg; do [ $SECONDS -lt $d ] || return 1; sleep 5; done; }
run_session() {  # $1 id $2 plan; retries on exit 3 / load too high like chain-BM3.sh; releases the lock while it runs
  local id=$1 plan=$2 s=1 i
  for i in $(seq 10); do
    waitload || { ev "load never < 0.10 before $id"; return 9; }
    flock -u 8
    setsid $R/harness/session.sh $id $plan > $LOG/$id.out 2>&1 & CHILD=$!; wait $CHILD; s=$?; CHILD=
    relock
    [ $s -ne 3 ] && ! grep -q "load too high" $LOG/$id.out && break
    rm -rf $R/raw/$id; sleep 60
  done
  ev "$id exit $s"; return $s
}

# --- preflight
grep -q 'def endbr_emu_set' $R/harness/run_paper.py || die "harness not patched (run_paper.diff)"
sha256sum $R/harness/run_paper.py $M $E/test/lpt $S/EB*.txt $S/EB-PREDICTIONS.md $S/analyze_eb.py > $LOG/hashes.txt
for d in $R/timers-paused-*; do [ -f $d/active-before.txt ] && [ ! -f $d/restored-at.txt ] && die "unrestored timer pause $d"; done
[ -d $P ] && die "endbr_emu already loaded"
h=$(sudo -n docker run --rm --network=none --entrypoint sh bpftime-ssl-nginx:x86-20261026 -c 'sha256sum $(readlink -f /lib/x86_64-linux-gnu/libssl.so.3)' | awk '{print $1}')
[ "$h" = $LIBSSL_SHA ] || die "image libssl sha256 $h"

# --- pause timers, temporary panic sysctls
mkdir -p $T; cp $R/timers-paused-20261204/RESTORE.sh $T/
: > $T/active-before.txt; for t in "${TIMERS[@]}"; do echo "$t $(systemctl is-active $t)" >> $T/active-before.txt; done
PAUSED=1; for t in "${TIMERS[@]}"; do sudo -n systemctl stop "$t"; done; date "+%F %T" > $T/paused-at.txt
for s in "${SYSCTLS[@]}"; do echo "$s $(sysctl -n $s)"; done > $LOG/sysctl-orig.txt
awk 'NF != 2 || $2 !~ /^[0-9]+$/ {exit 1}' $LOG/sysctl-orig.txt || die "could not read sysctl originals"; SYSSET=1
for s in "${SYSCTLS[@]}"; do sudo -n sysctl -q -w $s=1 || die "sysctl $s"; done
for s in kernel.panic "${SYSCTLS[@]}"; do echo "$s $(sysctl -n $s)"; done > $LOG/sysctl-during.txt

# --- load the module with fresh addresses; IBT and kernel-log gate
DEF=$(sudo -n awk '$3=="default_xol_ops"{print "0x"$1}' /proc/kallsyms); BR=$(sudo -n awk '$3=="branch_xol_ops"{print "0x"$1}' /proc/kallsyms)
[[ $DEF =~ ^0x[0-9a-f]{16}$ && $BR =~ ^0x[0-9a-f]{16}$ && $DEF != 0x0000000000000000 ]] || die "kallsyms '$DEF' '$BR'"
sudo -n journalctl -k -b -o cat --no-pager | grep -q 'CET detected: Indirect Branch Tracking enabled' || die "IBT boot line not found"
ev "insmod default=$DEF branch=$BR"
sudo -n insmod $M default_xol_ops=$DEF branch_xol_ops=$BR || die "insmod"
sleep 1; klog | grep -q "endbr_emu: loaded (enable=0)" || die "no load line"
abort_if_bad insmod

# --- bare-metal lpt smoke (strict), audit pair, EB smoke gated on its rows
$S/lpt-smoke.sh > $LOG/lpt-smoke.txt 2>&1 || die "lpt smoke (see lpt-smoke.txt)"; abort_if_bad lpt-smoke
for m in 0 1; do run_session EBaudit$m-$D $S/EBaudit$m.txt || die "audit $m"; done
python3 -I $S/analyze_eb.py --audit $R/raw/EBaudit0-$D $R/raw/EBaudit1-$D > $LOG/audit-pre.txt 2>&1 || die "audit criteria (audit-pre.txt)"
abort_if_bad audit
run_session EBsmoke-$D $S/EBsmoke.txt || die "smoke"
python3 -I $S/analyze_eb.py --smoke $R/raw/EBsmoke-$D > $LOG/smoke-gate.txt 2>&1 || die "smoke gate (smoke-gate.txt)"
abort_if_bad smoke

# --- main session, then the audit pair again
run_session EB-$D $S/EB.txt; RC=$?; abort_if_bad session
for m in 0 1; do run_session EBaudit${m}post-$D $S/EBaudit$m.txt || ev "post audit $m failed"; done
python3 -I $S/analyze_eb.py --audit $R/raw/EBaudit0post-$D $R/raw/EBaudit1post-$D > $LOG/audit-post.txt 2>&1 || ev "post audit criteria failed"
ev "done RC=$RC"
