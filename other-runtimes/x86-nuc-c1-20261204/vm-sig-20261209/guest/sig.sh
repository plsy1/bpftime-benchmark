#!/bin/sh
# Guest signal-read session (12-09): 20 rotated rounds x 10 s; Tern safe reads via the fault report against the endbr64-emulating batched kernel.
python3 /home/y/src/vmkernel/guest/guest_run.py 20 10 /tmp/out/sig.csv Kb1,Dall,Dallpc,DallpcCS,DsigpcS,DsigpcCSS
