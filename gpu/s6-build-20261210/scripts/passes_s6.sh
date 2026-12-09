#!/bin/bash
# passes_s6.sh PASS...  (RULES-s6.md): S6_BUILD must name the frozen S6 build.
#   dump  untimed: patched PTX of the empty and the 1534 probe on both builds (ludi, tg, ppk) and of
#         the 1534 probe on both builds (fsel), for gate G2
#   pre   untimed pre-check: one run of every timed item (validity, ppk's kept share)
#   p*    a timed pass: ludi (10 processes per item), then tg and ppk (one llama-bench process per
#         item, -r 5)
set -u
cd "$(dirname "$0")"
: "${S6_BUILD:?S6_BUILD}"
export S6_BUILD
LOCK=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
IT="e3 ea3 e6 m3 m6"
LI=$(for v in $IT; do printf 'ludi:%s ' $v; done)
TI=$(for v in $IT; do printf 'tg:%s ppk:%s ' $v $v; done)
XI="xe3 xe6 xm3 xm6"
for p in "$@"; do
  case $p in
    dump) PRE=1 timeout -k 30 3600 flock -o $LOCK bash run_s6.sh dump \
            $(for v in $XI; do printf 'ludi:%s tg:%s ppk:%s ' $v $v $v; done) fsel:xm3 fsel:xm6 ;;
    pre) PRE=1 timeout -k 30 3600 flock -o $LOCK bash run_s6.sh pre $LI $TI ;;
    p*) REPS=10 timeout -k 30 3600 flock -o $LOCK bash run_s6.sh $p $LI
        REPS=10 timeout -k 30 3600 flock -o $LOCK bash run_s6.sh $p $TI ;;
  esac
  echo "pass $p exit $? $(date '+%F %T')"
done
