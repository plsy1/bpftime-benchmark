#!/bin/bash
# e2e_all.sh: the four end-to-end runs (untimed, one each)
cd "$(dirname "$0")"
L=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
O=/home/jetson/src/bpftime-gpu-work/proto/fix/bpf
flock -o $L ./run_e2e.sh ref-full $O/bs-mmvq.bpf.o 67108864 16
flock -o $L ./run_e2e.sh drop-small $O/bs-mmvq.bpf.o 262144 16
flock -o $L ./run_e2e.sh wait-small $PWD/bpf/bs-mmvq-wait.bpf.o 262144 16
flock -o $L ./run_e2e.sh wait-rope $PWD/bpf/bs-ropek-wait.bpf.o 32768 16
