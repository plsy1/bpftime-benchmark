#!/bin/bash
# passes_s7.sh PASS...  (RULES-s7.md): S7_BUILD must name the frozen S7 build.
#   dump  untimed: patched PTX of every timed probe on both builds (G2: byte-identical)
#   pre   untimed pre-check: one run of every timed item (validity)
#   p*    a timed pass: tg, one llama-bench process per item, -r 5
set -u
cd "$(dirname "$0")"
: "${S7_BUILD:?S7_BUILD}"
export S7_BUILD
LOCK=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
TI=$(for v in e5 ea5 e7 b5 b7 s5 s7; do printf 'tg:%s ' $v; done)
XI=$(for v in xe5 xe7 xb5 xb7 xs5 xs7; do printf 'tg:%s ' $v; done)
for p in "$@"; do
  case $p in
    dump) PRE=1 timeout -k 30 3600 flock -o $LOCK bash run_s7.sh dump $XI ;;
    pre) PRE=1 timeout -k 30 3600 flock -o $LOCK bash run_s7.sh pre $TI ;;
    p*) timeout -k 30 3600 flock -o $LOCK bash run_s7.sh $p $TI ;;
  esac
  echo "pass $p exit $? $(date '+%F %T')"
done
