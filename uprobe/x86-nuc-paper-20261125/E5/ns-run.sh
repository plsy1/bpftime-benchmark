#!/bin/bash
# Namespace test (12-06, PREDICTIONS-v8 part B): E5 targets in their own PID / user namespace; then compare_ns.py.
set -u
E=/home/y/src/bpftime-x86-runs/paper-20261124/e5; TAG=NS-20261206
SC=W1,W2,W3,W5,W6,W8a,W8b
LEGS="K,Ol,Ol+BPFTIME_HOST_PROCFS=/proc,Dall,Dall+BPFTIME_HOST_PROCFS=/proc,Dall+BPFTIME_CAREFUL=1+BPFTIME_SECCOMP_NOTIFY=1,Dall+BPFTIME_DIAG_EXACT=1"
declare -A WRAP=( [P1]="unshare --pid --fork --mount-proc" [P2]="unshare --pid --fork" [U1]="/home/y/src/bpftime-x86-runs/paper-20261124/e5/ns-u1-wrap.sh" )
for S in ${SETTINGS:-P1 P2 U1}; do
  E5_TARGET_WRAP="${WRAP[$S]}" python3 $E/run_e5.py --legs "$LEGS" --scenarios $SC --iters 200 \
    --outdir $E/runs/$TAG-$S --out $E/results/$TAG-$S.jsonl > $E/results/$TAG-$S.log 2>&1
  echo "$S exit $? $(date +%T)"
  for kd in $(find $E/runs/$TAG-$S -name k.dump); do
    d=$(dirname $kd); leg=${d#$E/runs/$TAG-$S/}
    T=(); for t in $d/truth-*.txt; do T+=(--truth $t); done
    U=(); [ -f $d/u.dump ] && U=(--user $d/u.dump)
    python3 $E/compare_ns.py "${T[@]}" --kernel $d/k.dump "${U[@]}" --leg $leg --setting $S >> $E/results/$TAG.cmp.jsonl
  done
done
