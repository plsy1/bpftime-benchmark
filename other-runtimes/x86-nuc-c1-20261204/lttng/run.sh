#!/bin/bash
# usage: run.sh <label> [preload-fork:0|1]
set -e
L=$1; PF=${2:-1}; OUT=$PWD/traces/$L; rm -rf "$OUT"; mkdir -p traces
S=c1-$L-$$
lttng create $S --output="$OUT" >/dev/null
lttng enable-event --userspace 'c1:*' >/dev/null
lttng add-context --userspace -t vtid -t vpid -t procname -t vuid -t pthread_id >/dev/null
lttng start >/dev/null
if [ "$PF" = 1 ]; then LD_PRELOAD=liblttng-ust-fork.so ./c1test; else ./c1test; fi
sleep 1
lttng stop >/dev/null; lttng destroy $S >/dev/null
babeltrace2 "$OUT" > traces/$L.txt
wc -l < traces/$L.txt
