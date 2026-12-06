#!/bin/bash
# One LTTng end-to-end run: e2e-run.sh <config> <secs> [trace-dir]; prints "rps requests events idc-mode" (events only with trace-dir).
# configs: B (nginx alone), P0 (probe preloaded, no session), Lown (LTTng's own caches), Lcache (libidc cache,
# fork/set*id wrappers), Lsys (libidc: a system call per query), Lsec (libidc: cache + seccomp notification),
# SEC (libidc seccomp filter only, no probe).
set -u
C=$1; SECS=$2; TD=${3:-}
D=/home/y/src/c1-hidden-tax/lttng-e2e; NG=$D/nginx; N=/home/y/src/bpftime-x86-runs/paper-20261124/e5/real/pkg/root/usr/sbin/nginx
I=$D/install; IDC=/home/y/src/c1-hidden-tax/seccomp/libidc.so; HLP=/home/y/src/c1-hidden-tax/seccomp/helper-dbg
PROBE="$D/probe/libsslprobe.so:$I/lib/liblttng-ust-fork.so"
case $C in
  B) E=();; P0) E=(LD_PRELOAD=$PROBE);; Lown) E=(LD_PRELOAD=$PROBE);;
  Lcache) E=(LD_PRELOAD=$IDC:$PROBE IDC_MODE=0 LTTNG_UST_C1_IDC=1);;
  Lsys) E=(LD_PRELOAD=$IDC:$PROBE IDC_MODE=2 LTTNG_UST_C1_IDC=1);;
  Lsec) E=(LD_PRELOAD=$IDC:$PROBE IDC_MODE=1 IDC_HELPER=$HLP LTTNG_UST_C1_IDC=1);;
  SEC) E=(LD_PRELOAD=$IDC IDC_MODE=1 IDC_HELPER=$HLP);;
  *) echo "bad config"; exit 2;;
esac
S=e2e-$C-$$
if [[ $C == L* ]]; then
  if [ -n "$TD" ]; then rm -rf "$TD"; lttng create $S --output="$TD" >/dev/null; lttng enable-channel -u ch --subbuf-size=1M --num-subbuf=16 >/dev/null
  else lttng create $S --snapshot >/dev/null; lttng enable-channel -u ch --subbuf-size=1M --num-subbuf=16 --overwrite >/dev/null; fi
  lttng enable-event -u -c ch 'sslp:*' >/dev/null
  lttng add-context -u -c ch -t vtid -t vpid -t procname -t vuid >/dev/null
  lttng start >/dev/null
fi
cd $NG; rm -f nginx.pid access.log
taskset -c 2,6 env "${E[@]}" $N -p $NG/ -c $NG/nginx.conf -e $NG/error.log &
NP=$!
for i in $(seq 100); do [ -s nginx.pid ] && curl -sk -o /dev/null https://127.0.0.1:4043/index.html 2>/dev/null && break; sleep 0.05; done
MODE=-; W=$(pgrep -P $(cat nginx.pid) | head -1)
[[ $C == Lcache || $C == Lsys || $C == Lsec || $C == SEC ]] && MODE=$(python3 -I $D/idc-state.py $W | awk '{print $NF}')
RPS=$(taskset -c 8-11 wrk -t4 -c100 -d$SECS https://127.0.0.1:4043/index.html 2>/dev/null | awk '/Requests\/sec/{print $2}')
REQ=$(wc -l < access.log)
[ -s nginx.pid ] && kill -QUIT $(cat nginx.pid) 2>/dev/null
for i in $(seq 100); do kill -0 $NP 2>/dev/null || break; sleep 0.05; done; kill -9 $NP 2>/dev/null; wait 2>/dev/null
EV=-
if [[ $C == L* ]]; then lttng stop >/dev/null; lttng destroy $S >/dev/null
  [ -n "$TD" ] && EV=$(babeltrace2 "$TD" 2>/dev/null | grep -c 'sslp:rw')
fi
echo "$RPS $REQ $EV $MODE"  # MODE: libidc mode in the worker (0 cache, 1 seccomp, 2 syscall; 1 expected for Lsec/SEC)
