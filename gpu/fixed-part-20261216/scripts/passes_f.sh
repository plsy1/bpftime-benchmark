#!/bin/bash
# passes_f.sh (RULES-fix.md): an untimed pre-check (-r 1), then timed passes f1, f2.
cd "$(dirname "$0")"
timeout -k 60 3000 bash run_f.sh fpre 1 > out-fpre.log 2>&1; echo "fpre rc=$?"
for p in f1 f2; do timeout -k 60 6000 bash run_f.sh $p 5 > out-$p.log 2>&1; echo "$p rc=$?"; done
