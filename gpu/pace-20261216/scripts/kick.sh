#!/bin/bash
# kick.sh: deterministic runaway check (RULES-pace.md): old pacing + hook vs the change, both hosts, kick 4 ms.
cd "$(dirname "$0")"
B=/home/jetson/src/bpftime-gpu-work/builds
for v in kick fix; do
  echo "== neut $v"; GMB=$B/pace-$v-wip KICK=30:4 TAG=k-$v bash run_neut.sh tg mmvq 0 8947848 2>&1 | head -2 | cut -c1-200; python3 -I summ.py tr/tg-mmvq-k-$v.trace
  echo "== bpf $v"; BUILD0=$B/pace-$v-wip EXTRA_VENV="BPFTIME_GPU_REC_TRACE=$PWD/tr/bpf-k-$v.trace BPFTIME_GPU_REC_TRACE_KICK=340:4" bash run_bpf.sh bpfk$v 1 tg:port-mmvq > /dev/null 2>&1
  python3 -I summ.py tr/bpf-k-$v.trace
done
