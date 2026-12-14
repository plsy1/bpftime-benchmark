#!/bin/bash
# run_prof.sh E: run_rsd.sh E with prof.sh beside it
D=/home/jetson/src/bpftime-gpu-work/proto/rsd; E=$1; O=$D/prof-e$E
bash $D/prof.sh $O & PP=$!
bash $D/run_rsd.sh $E | tail -1
wait $PP
