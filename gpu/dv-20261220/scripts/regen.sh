#!/bin/bash
# regen.sh [DIR...]: regenerates the PTX headers from the working tree in a scratch copy, compares with the checked-in ones
S=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/dv/regen
rm -rf /tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/dv/regen; mkdir -p $S; cp -r /home/jetson/src/gpu-maps/layout $S/
for d in ${*:-devhash recstream recwait}; do timeout 900 make -B -C $S/layout/$d > $S/$d.log 2>&1 || { echo "$d make failed"; grep -m5 -A3 error $S/$d.log; }; done
for h in devhash_ptx.h devhash_test_ptx.h recstream_ptx.h recstream_test_ptx.h recwait_ptx.h; do cmp -s $S/layout/$h /home/jetson/src/gpu-maps/layout/$h && echo "same: $h" || { echo "DIFFERS: $h"; diff $S/layout/$h /home/jetson/src/gpu-maps/layout/$h | head -8; }; done
