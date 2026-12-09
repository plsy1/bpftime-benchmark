#!/bin/bash
# passes_s5.sh PASS...  (RULES-s5.md): S5_BUILD must name the frozen S5 build.
#   dump  untimed: patched PTX of the empty, the prefilled and the unprefilled 1533 probe on both
#         builds (ludi, tg) and of the prefilled 1533 probe on both builds (fsel), for gate G2
#   pre   untimed pre-check: one run of every timed item (validity)
#   p*    a timed pass: ludi (10 processes per item), then tg (one llama-bench process per item, -r 5)
set -u
cd "$(dirname "$0")"
: "${S5_BUILD:?S5_BUILD}"
export S5_BUILD
LOCK=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
IT="e6 ea6 e5 m6 m5 u6 u5"
LI=$(for v in $IT; do printf 'ludi:%s ' $v; done)
TI=$(for v in $IT; do printf 'tg:%s ' $v; done)
XI="xe6 xe5 xm6 xm5 xu6 xu5"
for p in "$@"; do
  case $p in
    dump) PRE=1 timeout -k 30 3600 flock -o $LOCK bash run_s5.sh dump \
            $(for v in $XI; do printf 'ludi:%s tg:%s ' $v $v; done) fsel:xm6 fsel:xm5 ;;
    pre) PRE=1 timeout -k 30 3600 flock -o $LOCK bash run_s5.sh pre $LI $TI ;;
    p*) REPS=10 timeout -k 30 3600 flock -o $LOCK bash run_s5.sh $p $LI
        REPS=10 timeout -k 30 3600 flock -o $LOCK bash run_s5.sh $p $TI ;;
  esac
  echo "pass $p exit $? $(date '+%F %T')"
done
