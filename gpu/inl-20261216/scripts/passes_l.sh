#!/bin/bash
cd /home/jetson/src/bpftime-gpu-work/proto/wa
for p in l1 l2; do timeout -k 60 6000 bash run_wl.sh $p tg:base tg:base-aa tg:lat tg:lat~same tg:lat~inl pp:base pp:base-aa pp:lat pp:lat~same pp:lat~inl > ../fix/out-$p.log 2>&1; echo "$p rc=$?"; done
