#!/bin/sh
# Guest smoke on the harness image root: every leg once (3 s).
python3 /home/y/src/vmkernel/guest/guest_run.py 1 3 /tmp/out/smoke.csv B,Kb0,Kb1,Dall,Dallpc,DallpcCS,DallpcX,Olpc
