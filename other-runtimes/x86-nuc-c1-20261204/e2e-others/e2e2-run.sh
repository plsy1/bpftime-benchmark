#!/bin/bash
# End-to-end tax in nginx for DynamoRIO, uftrace and gVisor (12-07). Usage: e2e2-run.sh <config> <secs>; prints "rps requests".
# B native; D0 drrun without client; Dn client wrapping SSL_read/SSL_write, no query; Dd + DR's cached thread ID;
# Ds + a raw gettid per call; U0 uftrace PLT tracing of SSL_read/SSL_write; U1 + string argument (cached maps check);
# G nginx and wrk both inside gVisor (runsc systrap, --network=none: no host networking is created; never use
# --network=host here, it left a netns/veth/NAT rule on 12-07); Bn the same arrangement natively.
set -u
C=$1; SECS=$2
NG=/home/y/src/c1-hidden-tax/lttng-e2e/nginx; N=/home/y/src/bpftime-x86-runs/paper-20261124/e5/real/pkg/root/usr/sbin/nginx
T=/home/y/src/c1-hidden-tax/tools; DR=$T/DynamoRIO-Linux-11.3.0-1/bin64/drrun; CL=/home/y/src/c1-hidden-tax/e2e-others/dr/build/libc1e2e.so
UD=/tmp/c1e2e-uftrace
NGX=($N -p $NG/ -c $NG/nginx.conf -e $NG/error.log)
case $C in
  B) PRE=() ;;
  D0) PRE=($DR --) ;;
  Dn) PRE=($DR -c $CL none --) ;;
  Dd) PRE=($DR -c $CL dr --) ;;
  Ds) PRE=($DR -c $CL sys --) ;;
  U0) rm -rf $UD; PRE=(uftrace record --force -d $UD -F SSL_read -F SSL_write) ;;
  U1) rm -rf $UD; PRE=(uftrace record --force -d $UD -F SSL_read -F SSL_write -A SSL_write@arg2/s) ;;
  G|Bn) PRE=() ;;
  *) echo bad; exit 2 ;;
esac
cd $NG; rm -f nginx.pid access.log
if [ $C = G ] || [ $C = Bn ]; then
  INNER="${NGX[*]} & sleep 2; wrk -t4 -c100 -d$SECS https://127.0.0.1:4043/index.html | awk '/Requests\\/sec/{print \$2}'; kill -QUIT \$!; sleep 1"
  if [ $C = G ]; then RPS=$(taskset -c 2,6,8-11 sudo -n $T/runsc --network=none --ignore-cgroups do /bin/sh -c "$INNER" 2>/dev/null | tail -1)
  else RPS=$(taskset -c 2,6,8-11 /bin/sh -c "$INNER" 2>/dev/null | tail -1); fi
  echo "$RPS -"; exit 0
fi
taskset -c 2,6 "${PRE[@]}" "${NGX[@]}" > /tmp/c1e2e-$C.log 2>&1 &
NP=$!
for i in $(seq 200); do curl -sk -o /dev/null https://127.0.0.1:4043/index.html 2>/dev/null && break; sleep 0.1; done
RPS=$(taskset -c 8-11 wrk -t4 -c100 -d$SECS https://127.0.0.1:4043/index.html 2>/dev/null | awk '/Requests\/sec/{print $2}')
REQ=$(wc -l < access.log 2>/dev/null || echo -)
[ -s nginx.pid ] && kill -QUIT $(cat nginx.pid) 2>/dev/null
for i in $(seq 100); do kill -0 $NP 2>/dev/null || break; sleep 0.1; done; kill -9 $NP 2>/dev/null; wait 2>/dev/null
echo "$RPS $REQ"
