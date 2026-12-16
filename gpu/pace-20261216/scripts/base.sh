#!/bin/bash
# base.sh: baseline drops, layer build p1 vs x5f, both hosts (untimed, one repetition each).
cd "$(dirname "$0")"
P1=/home/jetson/src/bpftime-gpu-work/builds/p1-28652443f
for i in 1 2; do echo "== neut p1 $i"; GMB=$P1 TAG=p1n$i bash run_neut.sh tg mmvq 0 8947848 2>&1 | head -2; python3 -I summ.py tr/tg-mmvq-p1n$i.trace; done
echo "== neut x5f 2"; TAG=x5n2 bash run_neut.sh tg mmvq 0 8947848 2>&1 | head -2; python3 -I summ.py tr/tg-mmvq-x5n2.trace
for b in x5f p1; do
  case $b in p1) B=$P1 ;; x5f) B=/home/jetson/src/bpftime-gpu-work/builds/x5f-5442de08b ;; esac
  echo "== bpf $b"; BUILD0=$B EXTRA_VENV="BPFTIME_GPU_REC_TRACE=$PWD/tr/bpf-$b.trace" bash run_bpf.sh bpf$b 1 tg:port-mmvq > /dev/null 2>&1
  python3 -I summ.py tr/bpf-$b.trace
  grep -ho "drop[a-z_ ]*[=:] *[0-9]*\|DROP[A-Z_]* [0-9]*" /home/jetson/src/bpftime-gpu-work/runs/b2-bpf$b-*/*.log 2>/dev/null | sort | uniq -c | head -5
done
