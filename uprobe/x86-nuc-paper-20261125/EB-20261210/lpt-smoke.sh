#!/usr/bin/env bash
# Bare-metal lpt smoke for endbr_emu (12-10), run by chain-EB.sh with the module loaded. Exit 0 only if every check holds:
# per enable state, a pid-filtered run (threads) and a system-wide run (fork without exec): hits == calls, 0 bad,
# converted +1 with enable=Y and +0 with N, per-call time in the expected regime (single step >= 800 ns, emulated < 800 ns).
set -u
E=/home/y/src/livepatch-endbr; T=$E/test/lpt; P=/sys/module/endbr_emu/parameters; fail=0
chk() { echo "$*"; }
for en in N Y; do
  echo $en | sudo -n tee $P/enable >/dev/null; c0=$(cat $P/converted)
  out=$(sudo -n bpftrace -q -e "uprobe:$T:target { @hits = count(); }" -c "taskset -c 2,6 $T threads 2 200000" 2>&1 | tr '\n' ' ')
  chk "enable=$en threads: $out"
  [[ $out == *"ok 0 bad over 2 threads"* && $out == *"@hits: 400000"* ]] || { echo "FAIL threads $en"; fail=1; }
  sudo -n setsid bpftrace -q -e "uprobe:$T:target { @hits = count(); }" </dev/null > /tmp/lpt-wide.$$ 2>&1 & B=$!; sleep 5
  out2=$(taskset -c 2 $T forkonly 5 20000 2>&1 | tr '\n' ' '); out3=$(taskset -c 2 $T check 100000 2>&1)
  sudo -n pkill -INT -f "uprobe:$T:target"; wait $B 2>/dev/null; sleep 1; hits=$(grep -o '@hits: [0-9]*' /tmp/lpt-wide.$$ | awk '{print $2}')
  chk "enable=$en forkonly: $out2 | check: $out3 | wide hits $hits"
  [[ $out2 == *"ok 0/5"* && $out3 == "ok 0 bad"* && $hits == 200000 ]] || { echo "FAIL wide $en"; fail=1; }
  ns=$(echo "$out3" | sed -n 's/.*, \([0-9.]*\) ns\/call/\1/p'); d=$(( $(cat $P/converted) - c0 ))
  want=$([ $en = Y ] && echo 2 || echo 0)  # two attaches (threads, wide) per state
  chk "enable=$en converted delta $d (want $want), check ns/call $ns"
  [ "$d" = "$want" ] || { echo "FAIL converted $en"; fail=1; }
  if [ $en = Y ]; then awk -v n="$ns" 'BEGIN{exit !(n < 800)}' || { echo "FAIL emulated regime"; fail=1; }
  else awk -v n="$ns" 'BEGIN{exit !(n >= 800)}' || { echo "FAIL single-step regime"; fail=1; }; fi
done
echo N | sudo -n tee $P/enable >/dev/null; rm -f /tmp/lpt-wide.$$
[ "$(cat $P/missed)" = 0 ] || { echo "FAIL missed"; fail=1; }
echo "lpt smoke result: $([ $fail = 0 ] && echo PASS || echo FAIL)"; exit $fail
