#!/bin/bash
# Kind-3 safety runs (PREDICTIONS-k3.md S1-S3). Legs: K (kernel uprobe, control), pvr (Dsigpc, switch off),
# sig (Dsigpc, BPFTIME_PROBE_READ_SIGNAL=1). Modes: ptrs, ownfault, hostlate. Output: out/<leg>-<mode>/{dump,rc,stderr}.
set -u
K=/home/y/src/c1-hidden-tax/kind3; B=/home/y/src/bpftime-x86-runs/paper-20261124/builds/dsigpc
T=/home/y/src/bpftime-x86-runs/paper-20261124/e5/harm/src/hrtool
mkdir -p $K/out
for leg in K pvr sig; do for mode in ptrs ownfault hostlate; do
  d=$K/out/$leg-$mode; rm -rf $d; mkdir -p $d; chmod 777 $d; shm=k3shm_$$_$leg$mode
  if [ $leg = K ]; then LENV=(); AENV=();
  else LENV=(LD_PRELOAD=$B/libbpftime-syscall-server.so BPFTIME_SHM_MEMORY_MB=64 BPFTIME_GLOBAL_SHM_NAME=$shm BPFTIME_LOG_OUTPUT=console)
       AENV=(LD_PRELOAD=$B/libbpftime-agent.so BPFTIME_GLOBAL_SHM_NAME=$shm SPDLOG_LEVEL=off)
       [ $leg = sig ] && { LENV+=(BPFTIME_PROBE_READ_SIGNAL=1); AENV+=(BPFTIME_PROBE_READ_SIGNAL=1); }; fi
  sudo -n env "${LENV[@]}" $T $K/sig_u.bpf.o $d/dump 0 probe_sig:$K/victim:target > $d/loader.log 2>&1 &
  LP=$!
  for i in $(seq 100); do grep -q '^attached' $d/loader.log && break; sleep 0.1; done
  sudo -n env "${AENV[@]}" $K/victim $mode > $d/stdout 2> $d/stderr; echo $? > $d/rc
  sudo -n pkill -INT -f "hrtool $K/sig_u.bpf.o $d/dump"; wait $LP 2>/dev/null
  [ $leg != K ] && sudo -n env BPFTIME_GLOBAL_SHM_NAME=$shm $B/bpftimetool remove > /dev/null 2>&1
  sudo -n rm -f /dev/shm/$shm; sudo -n chown -R y:y $d
  echo "$leg $mode rc=$(cat $d/rc) out=$(tr '\n' ' ' < $d/stdout) err=$(tr '\n' ' ' < $d/stderr | cut -c1-80) $(tail -1 $d/loader.log)"
done; done
