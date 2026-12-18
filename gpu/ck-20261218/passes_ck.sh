#!/bin/bash
# passes_ck.sh (RULES-ck.md): wf-wip (before) and ck-wip (constant-key sum lookups), two passes,
# build order reversed in the second; each item as built (no override).
L=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
W=/home/jetson/src/bpftime-gpu-work; cd $W/proto/wa
run() { # pass build
  WA_BUILD=$W/builds/$2-wip timeout -k 30 3600 flock -o $L bash run_wl.sh c$1$2 tg:base tg:lat pp:base pp:lat > $W/proto/ck/out-c$1$2-wl.log 2>&1; echo "c$1 $2 wl rc=$?"
  WA_BUILD=$W/builds/$2-wip timeout -k 30 3600 flock -o $L bash run_wa.sh c$1$2 ludi:empty ludi:mo1531 ludi:mo1531k tg:empty tg:mo1531 tg:mo1531k > $W/proto/ck/out-c$1$2-wa.log 2>&1; echo "c$1 $2 wa rc=$?"
}
run 1 wf; run 1 ck; run 2 ck; run 2 wf
echo "passes done $(date '+%F %T')"
