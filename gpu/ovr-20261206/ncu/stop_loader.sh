#!/bin/bash
# stop_loader.sh NAME: SIGINT the loader of start_loader.sh, wait, remove its shared memory.
W=/home/jetson/src/bpftime-gpu-work; O=$W/runs/ncu-$1; S=bpftime_gpu_ncu_$1
sleep 3; p=$(cat $O/loader.pid 2>/dev/null); [ -n "$p" ] && kill -INT $p 2>/dev/null
for i in $(seq 1 50); do kill -0 $p 2>/dev/null || break; sleep 0.2; done
rm -f /dev/shm/$S 2>/dev/null; ls -la /dev/shm/$S 2>/dev/null && echo "shm left (root-owned?)"; echo "stopped $1"
