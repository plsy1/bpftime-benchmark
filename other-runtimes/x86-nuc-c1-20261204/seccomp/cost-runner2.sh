#!/bin/bash
# 12-06: rotated rounds on CPU 2: libidc ops for modes 0/1/2/3, the rate sweep (modes 0/1/3) and system-call-heavy
# programs (no preload / mode 0 / 1 / 3). Usage: cost-runner2.sh <rounds> <out.csv>
R=$1; OUT=$2; S=/home/y/src/c1-hidden-tax/seccomp; echo "round,config,value" > $OUT
export IDC_HELPER=$S/helper-dbg
GIT=/home/y/src/bpftime-paper/dsec-6b6b247e
CFG="$(for m in 0 1 2 3; do for w in query:20000000 getppid:2000000 setname:200000 setresuid:200000 fork:3000; do echo op:m$m:$w; done; done
      for m in 0 1 3; do for W in 0 25 100 400 1600 6400; do echo rate:m$m:$W; done; done
      for m in none 0 1 3; do for a in dd find git tar; do echo app:m$m:$a; done; done)"
app() {  # app <mode> <name>: wall seconds
  local m=$1 a=$2 pre=(); [ $m != none ] && pre=(env LD_PRELOAD=$S/libidc.so IDC_MODE=$m)
  local t0=$(date +%s.%N)
  case $a in
    dd) taskset -c 2 "${pre[@]}" dd if=/dev/zero of=/dev/null bs=1 count=1000000 2>/dev/null ;;
    find) taskset -c 2 "${pre[@]}" find /usr -name '*.h' > /dev/null ;;
    git) (cd $GIT && taskset -c 2 "${pre[@]}" git status --porcelain > /dev/null) ;;
    tar) taskset -c 2 "${pre[@]}" tar cf /dev/null /usr/include 2>/dev/null ;;
  esac
  local rc=$?; [ $rc -ne 0 ] && { echo FAIL$rc; return; }
  echo "$(date +%s.%N) - $t0" | bc
}
for r in $(seq 1 $R); do
  for c in $(echo "$CFG" | shuf --random-source=<(yes "cost2-$r")); do
    IFS=: read k m x n <<< "$c"; mm=${m#m}
    case $k in
      op) v=$(IDC_MODE=$mm taskset -c 2 $S/cost $x $n) ;;
      rate) v=$(IDC_MODE=$mm taskset -c 2 $S/rate $x 300000) ;;
      app) v=$(app $mm $x) ;;
    esac
    echo "$r,$k:$m:$x,$v" >> $OUT
  done
  echo "round $r $(date +%T)" >&2
done
