#!/bin/bash
# usage: run2.sh <label> <env...>  (env applies to the traced program; libidc and liblttng-ust-fork preloaded)
L=$1; shift; OUT=$PWD/traces/$L; rm -rf "$OUT"; mkdir -p traces
S=c1x-$L-$$
lttng create $S --output="$OUT" >/dev/null
lttng enable-event --userspace 'c1:*' >/dev/null
lttng add-context --userspace -t vtid -t vpid -t procname -t vuid >/dev/null
lttng start >/dev/null
env IDC_HELPER=/tmp/claude-1000/-home-y-src/8ed65bbb-2405-45b6-a329-69008d14bf3d/scratchpad/helper-log.sh LD_PRELOAD="/home/y/src/c1-hidden-tax/seccomp/libidc.so:/home/y/src/c1-hidden-tax/lttng-e2e/install/lib/liblttng-ust-fork.so" "$@" timeout -s KILL 20 ./c1test
sleep 1; lttng stop >/dev/null; lttng destroy $S >/dev/null
babeltrace2 "$OUT" > traces/$L.txt 2>/dev/null
python3 - traces/$L.txt <<'PY'
import re,sys
bad=[]
for l in open(sys.argv[1]):
    m=re.search(r'vtid = (\d+), vpid = (\d+), procname = "([^"]*)", vuid = (\d+) \}, \{ scen = (\d+), ktid = (\d+), kpid = (\d+), kuid = (\d+), kcomm = "([^"]*)"',l)
    if not m: continue
    vt,vp,pn,vu,sc,kt,kp,ku,kc=m.groups(); w=[]
    if vt!=kt: w.append('tid')
    if vp!=kp: w.append('pid')
    if vu!=ku: w.append('uid')
    if pn!=kc: w.append('comm')
    if w: bad.append(sc+':'+'/'.join(w))
print('wrong:', ' '.join(bad) if bad else 'none')
PY
