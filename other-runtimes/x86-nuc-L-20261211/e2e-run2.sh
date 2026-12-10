#!/bin/bash
# LTTng-UST ledger run (12-11): e2e-run2.sh <config> <secs>; prints "rps requests events discarded idc-mode".
# Session: discard mode, consumer drains to tmpfs (/dev/shm), default timers; contexts vtid vpid procname vuid.
# configs: B, P0, SEC as in e2e-run.sh; Lown (LTTng as shipped); kind 1: Lcache, Lsys (a), Lsec (c);
# kind 2: Lgcpu (a) getcpu syscall plugin; kind 3: Lpvr (a) probe read by process_vm_readv; kind 4: Lrt consumer
# polls with a read timer instead of being woken; kind 5: Lclk (a) clock_gettime syscall plugin;
# Lalla: Lsys + Lgcpu + Lpvr + Lclk together (closure check).
set -u
C=$1; SECS=$2
D=/home/y/src/c1-hidden-tax/lttng-e2e; NG=$D/nginx; N=/home/y/src/bpftime-x86-runs/paper-20261124/e5/real/pkg/root/usr/sbin/nginx
I=$D/install; IDC=/home/y/src/c1-hidden-tax/seccomp/libidc.so; HLP=/home/y/src/c1-hidden-tax/seccomp/helper-dbg
PROBE="$D/probe/libsslprobe.so:$I/lib/liblttng-ust-fork.so"
GCPU=LTTNG_UST_GETCPU_PLUGIN=$D/plugins/libgetcpu-syscall.so; CLK=LTTNG_UST_CLOCK_PLUGIN=$D/plugins/libclock-syscall.so
RT=0
case $C in
  B) E=();; P0) E=(LD_PRELOAD=$PROBE);; Lown) E=(LD_PRELOAD=$PROBE);;
  Lcache) E=(LD_PRELOAD=$IDC:$PROBE IDC_MODE=0 LTTNG_UST_C1_IDC=1);;
  Lsys) E=(LD_PRELOAD=$IDC:$PROBE IDC_MODE=2 LTTNG_UST_C1_IDC=1);;
  Lsec) E=(LD_PRELOAD=$IDC:$PROBE IDC_MODE=1 IDC_HELPER=$HLP LTTNG_UST_C1_IDC=1);;
  SEC) E=(LD_PRELOAD=$IDC IDC_MODE=1 IDC_HELPER=$HLP);;
  Lgcpu) E=(LD_PRELOAD=$PROBE $GCPU);;
  Lclk) E=(LD_PRELOAD=$PROBE $CLK);;
  Lpvr) E=(LD_PRELOAD=$PROBE SSLP_READ=pvr);;
  Lrt) E=(LD_PRELOAD=$PROBE); RT=1;;
  Lalla) E=(LD_PRELOAD=$IDC:$PROBE IDC_MODE=2 LTTNG_UST_C1_IDC=1 $GCPU $CLK SSLP_READ=pvr);;
  *) echo "bad config"; exit 2;;
esac
S=r2-$C-$$; TD=/dev/shm/lttng-r2-$C-$$
if [[ $C == L* ]]; then
  rm -rf "$TD"; lttng create $S --output="$TD" >/dev/null
  if [ $RT = 1 ]; then lttng enable-channel -u ch --subbuf-size=1M --num-subbuf=16 --read-timer=100000 >/dev/null
  else lttng enable-channel -u ch --subbuf-size=1M --num-subbuf=16 >/dev/null; fi
  lttng enable-event -u -c ch 'sslp:*' >/dev/null
  lttng add-context -u -c ch -t vtid -t vpid -t procname -t vuid >/dev/null
  lttng start >/dev/null
fi
cd $NG; rm -f nginx.pid access.log
taskset -c 2,6 env "${E[@]}" $N -p $NG/ -c $NG/nginx.conf -e $NG/error.log &
NP=$!
for i in $(seq 100); do [ -s nginx.pid ] && curl -sk -o /dev/null https://127.0.0.1:4043/index.html 2>/dev/null && break; sleep 0.05; done
MODE=-; W=$(pgrep -P $(cat nginx.pid) | head -1)
[[ $C == Lcache || $C == Lsys || $C == Lsec || $C == SEC || $C == Lalla ]] && MODE=$(python3 -I $D/idc-state2.py $W | awk '{print $NF}')
[ -n "${PERFSC:-}" ] && { (sleep 3; sudo -n perf stat -x, -e syscalls:sys_enter_getcpu,syscalls:sys_enter_clock_gettime,syscalls:sys_enter_process_vm_readv,syscalls:sys_enter_gettid,syscalls:sys_enter_write,syscalls:sys_enter_futex -p $W -- sleep 2 2> "$PERFSC") & }
RPS=$(taskset -c 8-11 wrk -t4 -c100 -d$SECS https://127.0.0.1:4043/index.html 2>/dev/null | awk '/Requests\/sec/{print $2}')
REQ=$(wc -l < access.log)
[ -s nginx.pid ] && kill -QUIT $(cat nginx.pid) 2>/dev/null
for i in $(seq 100); do kill -0 $NP 2>/dev/null || break; sleep 0.05; done; kill -9 $NP 2>/dev/null; wait 2>/dev/null
EV=-; DISC=-
if [[ $C == L* ]]; then
  OUTS=$(lttng stop $S 2>&1); lttng destroy $S >/dev/null 2>&1
  DISC=$(echo "$OUTS" | grep -o '[0-9]* events\? were discarded' | awk '{print $1}'); DISC=${DISC:-0}
  EV=$(babeltrace2 "$TD" 2>/dev/null | grep -c 'sslp:rw'); rm -rf "$TD"
fi
echo "$RPS $REQ $EV $DISC $MODE"
