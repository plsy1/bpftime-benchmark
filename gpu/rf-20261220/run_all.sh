#!/bin/bash
# run_all.sh: the timed passes of RULES-rf.md C6, one after another.
set -u
R=/home/jetson/src/results/gpu/rf-20261220; X=/home/jetson/src/bpftime-gpu-work/proto/x5
L=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
export PATH=/usr/local/cuda/bin:$PATH
IT=""; for v in empty mo1531 mo1532 mo1533 mo1534-absent; do for b in w2 rf; do IT="$IT ludi:$v-$b"; done; done
cd $R && timeout -k 60 5400 bash run_rf.sh 1 3 > out/rf-1.log 2>&1; echo "rf pass 1 exit $?"
cd $X && REPS=5 timeout -k 60 5400 flock -o $L bash run_cum_r1.sh rfc1 $IT > $R/out/cum-1.log 2>&1; echo "cum pass 1 exit $?"
cd $R && timeout -k 60 5400 bash run_rf.sh 2 3 rev > out/rf-2.log 2>&1; echo "rf pass 2 exit $?"
cd $X && REPS=5 timeout -k 60 5400 flock -o $L bash run_cum_r1.sh rfc2 $IT > $R/out/cum-2.log 2>&1; echo "cum pass 2 exit $?"
ls /dev/shm | grep -c bpftime
