#!/bin/bash
# passes_i.sh (RULES-inl.md): pre-check (-r 1), timed passes i1, i2.
cd "$(dirname "$0")"
IT="tg:base tg:base-aa tg:port-mmvq-lane tg:port-mmvq-lane~inl tg:port-mmvq tg:port-mmvq~inl"
timeout -k 60 3000 bash run_f.sh ipre 1 $IT > out-ipre.log 2>&1; echo "ipre rc=$?"
for p in i1 i2; do timeout -k 60 6000 bash run_f.sh $p 5 $IT > out-$p.log 2>&1; echo "$p rc=$?"; done
for r in /home/jetson/src/bpftime-gpu-work/runs/fix-i[12p]*; do echo "$(basename $r): overrides $(grep -c 'PTX override' $r/client.log 2>/dev/null) cap $(grep -c 'register cap' $r/client.log 2>/dev/null)"; done
