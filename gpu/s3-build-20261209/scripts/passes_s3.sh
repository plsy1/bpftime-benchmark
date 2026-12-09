#!/bin/bash
# passes_s3.sh PASS...  (RULES-s3.md): S3_BUILD must name the frozen S3 build.
#   dump  untimed: patched PTX of empty2, mo1530l, mo1530 on both builds (ludi, tg) and of
#         mo1530l, mo1530 on both builds (fsel), for gate G2
#   pre   untimed pre-check: one run of every timed item (validity only)
#   p*    a timed pass: ludi (10 processes per item), then tg (one llama-bench process per item,
#         -r 5)
set -u
cd "$(dirname "$0")"
: "${S3_BUILD:?S3_BUILD}"
export S3_BUILD
LOCK=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
IT="e1 ea1 e3 l1 l3 d1 d3"
LI=$(for v in $IT; do printf 'ludi:%s ' $v; done)
TI=$(for v in $IT; do printf 'tg:%s ' $v; done)
XI="xe1 xe3 xl1 xl3 xd1 xd3"
for p in "$@"; do
  case $p in
    dump) PRE=1 timeout -k 30 3600 flock -o $LOCK bash run_s3.sh dump \
            $(for v in $XI; do printf 'ludi:%s tg:%s ' $v $v; done) fsel:xl1 fsel:xl3 fsel:xd1 fsel:xd3 ;;
    pre) PRE=1 timeout -k 30 3600 flock -o $LOCK bash run_s3.sh pre $LI $TI ;;
    p*) REPS=10 timeout -k 30 3600 flock -o $LOCK bash run_s3.sh $p $LI
        REPS=10 timeout -k 30 3600 flock -o $LOCK bash run_s3.sh $p $TI ;;
  esac
  echo "pass $p exit $? $(date '+%F %T')"
done
