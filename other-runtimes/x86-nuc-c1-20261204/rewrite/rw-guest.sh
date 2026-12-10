#!/bin/bash
# Guest script (12-08, rewrite-mode interposition). Runs as PID 1's child in the 6.12 VM with the host root read-only.
# Output: /tmp/out (host out/<tag>). Usage via vm-run.sh: c1script=/home/y/src/c1-hidden-tax/rewrite/rw-guest.sh
RW=/home/y/src/c1-hidden-tax/rewrite; ZP=/home/y/src/c1-hidden-tax/tools/src-zpoline/zpoline/libzpoline.so
R=/home/y/src/bpftime-x86-runs/paper-20261124; NGINX=$R/e5/real/pkg/root/usr/sbin/nginx; CONF=/home/y/src/vmkernel/guest/nginx.conf
O=/tmp/out; ROUNDS=${ROUNDS:-10}; NSECS=${NSECS:-10}
[ -e /dev/fd ] || ln -s /proc/self/fd /dev/fd
sysctl -w vm.mmap_min_addr=0 > $O/sysctl.txt 2>&1
env_for() {  # env_for <config>: prefix words for env(1)
  case $1 in
    none) echo "IDC_MODE=0" ;;
    m0|m1|m2|m3) echo "LD_PRELOAD=$RW/libidc4.so IDC_MODE=${1#m}" ;;
    m4) echo "LD_PRELOAD=$ZP:$RW/libidc4.so LIBZPHOOK=$RW/idc-zphook.so IDC_MODE=4" ;;
    zp) echo "LD_PRELOAD=$ZP:$RW/libidc4.so IDC_MODE=0" ;;
  esac
}
# ---- exactness: exact4 (Table 3 cases) and late, root and user, 3 repetitions
[ -n "${SKIP_EXACT:-}" ] || for rep in 1 2 3; do for who in root user; do for m in 0 1 2 3 4; do
  run=(env $(env_for m$m)); [ $who = user ] && run=(setpriv --reuid=1000 --regid=1000 --clear-groups "${run[@]}")
  cd $RW
  out=$(timeout 60 "${run[@]}" ./exact4 2>&1); rc=$?
  echo "== rep $rep $who mode $m exact4 rc=$rc"$'\n'"$out" >> $O/exact.txt
  if [ $rc -ne 0 ]; then out=$(SKIP_VFORK=1 timeout 60 "${run[@]}" ./exact4 2>&1); rc=$?
    echo "== rep $rep $who mode $m exact4 SKIP_VFORK rc=$rc"$'\n'"$out" >> $O/exact.txt; fi
  out=$(timeout 60 "${run[@]}" ./late ./liblate.so 2>&1); rc=$?
  echo "== rep $rep $who mode $m late rc=$rc"$'\n'"$out" >> $O/exact.txt
done; done; done
echo "exactness done $(date +%T)" >> $O/progress.txt
# ---- costs on vCPU 0 (host CPU 2), rotated rounds
echo "round,config,value" > $O/cost.csv
CFG="$(for m in m0 m1 m3 m4 zp; do for w in query:20000000 getppid:2000000 setname:200000 setresuid:200000 fork:3000; do echo op:$m:$w; done; done
       for m in none m0 m1 m3 m4; do echo start:$m:true; done)"
for r in $(seq 1 $ROUNDS); do
  for c in $(echo "$CFG" | shuf --random-source=<(yes "rw-$r")); do
    IFS=: read k m x n <<< "$c"
    case $k in
      op) v=$(taskset -c 0 env $(env_for $m) $RW/cost4 $x $n 2>/dev/null | tail -1) ;;
      start) t0=$(date +%s%N); for i in $(seq 20); do taskset -c 0 env $(env_for $m) /bin/true 2>/dev/null; done
             v=$(( ($(date +%s%N) - t0) / 20000 )) ;;   # us per start
    esac
    echo "$r,$k:$m:$x,$v" >> $O/cost.csv
  done
  echo "cost round $r $(date +%T)" >> $O/progress.txt
done
# ---- nginx, untraced: none / m0 / m1 / m4 (m3 did not serve nginx in the smoke run); rotated rounds
echo "round,config,rps,requests,worker_pd_kb,worker_rss_kb,page0,seccomp" > $O/nginx.csv
ngrun() {
  pkill -9 -x nginx; rm -rf /tmp/ng; mkdir -p /tmp/ng/body /tmp/ng/www; printf '0123456789abcde\n' > /tmp/ng/www/index.html
  taskset -c 0,1 env $(env_for $1) $NGINX -c $CONF -p /tmp/ng/ > /tmp/ng/stdout.txt 2>&1 &
  local P=$! w="" ok=0
  for i in $(seq 100); do curl -sk -o /dev/null https://127.0.0.1:4043/index.html 2>/dev/null && { ok=1; break; }; sleep 0.1; done
  local M=$(cat /tmp/ng/nginx.pid 2>/dev/null); [ -n "$M" ] && w=$(pgrep -P $M -x nginx | head -1)
  local pd="" rss="" p0="" sc=""
  if [ -n "$w" ]; then pd=$(awk '/^Private_Dirty/{print $2}' /proc/$w/smaps_rollup); rss=$(awk '/^Rss/{print $2}' /proc/$w/smaps_rollup)
    p0=$(grep -c '^00000000-' /proc/$w/maps); sc=$(awk '/^Seccomp:/{print $2}' /proc/$w/status); fi
  local v=""; [ $ok = 1 ] && v=$(taskset -c 3-6 wrk -t4 -c100 -d$NSECS https://127.0.0.1:4043/index.html 2>/dev/null | awk '/Requests\/sec/{print $2}')
  [ -n "$M" ] && kill -QUIT $M 2>/dev/null
  for i in $(seq 50); do kill -0 $P 2>/dev/null || break; sleep 0.1; done
  kill -9 $P 2>/dev/null; pkill -9 -x nginx; wait $P 2>/dev/null
  local n=$(wc -l < /tmp/ng/access.log 2>/dev/null)
  echo "$v,$n,$pd,$rss,$p0,$sc"
}
for r in $(seq 1 $ROUNDS); do
  for c in $(printf "none\nm0\nm1\nm4\n" | shuf --random-source=<(yes "rwng-$r")); do
    echo "$r,$c,$(ngrun $c)" >> $O/nginx.csv
  done
  echo "nginx round $r $(date +%T)" >> $O/progress.txt
done
echo "all done $(date +%T)" >> $O/progress.txt
