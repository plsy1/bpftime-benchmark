#!/bin/bash
# make_ovr_s10.sh: the s10 CUTLASS overrides (30 MB, not committed; sha256 in out/ovr-s10-sha256.txt).
# 1. dump: DUMP=1 PRE=1 bash run_acc.sh dump <cell>:<var>-s10 ...  -> dump-s10/<obj>/<sha256 of the generated PTX>.ptx
# 2. this script: the same file under the same name, with `.version 8.1` -> `.version 9.2` (the
#    agent keys an override by the generated PTX's sha256). Each override differs by that one line
#    (out/ovr-s10-check.txt).
cd "$(dirname "$0")/.." 2>/dev/null || exit 1
for d in dump-s10/*/; do o=$(basename $d); f=$(ls $d/*.ptx); mkdir -p ovr-s10/$o
  sed '0,/^\.version 8\.1$/s//.version 9.2/' $f > ovr-s10/$o/$(basename $f); done
