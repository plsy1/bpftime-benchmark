#!/bin/sh
# Guest main session: 20 rotated rounds x 10 s.
python3 /home/y/src/vmkernel/guest/guest_run.py 20 10 /tmp/out/main.csv B,Kb0,Kb1,Dall,Dallpc,DallpcCS,DallpcX,Olpc
