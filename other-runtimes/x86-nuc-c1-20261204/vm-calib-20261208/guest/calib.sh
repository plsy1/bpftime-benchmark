#!/bin/sh
# Guest calibration session (12-08): 20 rotated rounds x 10 s, stock and batched kernels with and without endbr64 emulation.
python3 /home/y/src/vmkernel/guest/guest_run.py 20 10 /tmp/out/calib.csv B,Kb0,Kb1,K0,K1,Dall,Dallpc,Olpc
