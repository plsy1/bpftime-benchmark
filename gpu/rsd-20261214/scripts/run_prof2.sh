#!/bin/bash
D=/home/jetson/src/bpftime-gpu-work/proto/rsd; E=$1; O=$D/prof2-e$E
bash $D/prof2.sh $O & PP=$!
bash $D/run_rsd.sh $E | tail -1
wait $PP
