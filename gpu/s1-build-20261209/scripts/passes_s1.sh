#!/bin/bash
# passes_s1.sh PASS...  (RULES-s1.md): S1_BUILD must name the frozen S1 build.
#   dump  untimed: patched PTX of 1532's probe on both builds, fsel, tg and pp (for gate G2)
#   pre   untimed pre-check: one run of every timed item (validity only; counts are full-pass
#         counts, so pre's 1532 counts on tg/pp differ by design and are not read)
#   p*    a timed pass: fsel (5 processes per item), then tg and pp (one llama-bench process per
#         item, -r 5)
set -u
cd "$(dirname "$0")"
: "${S1_BUILD:?S1_BUILD}"
export S1_BUILD
LOCK=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
FI="fsel:e2 fsel:ea2 fsel:m2 fsel:e1 fsel:m1"
LI="tg:e2 tg:ea2 tg:m2 tg:e1 tg:m1 pp:e2 pp:ea2 pp:m2 pp:e1 pp:m1"
for p in "$@"; do
  case $p in
    dump) PRE=1 timeout -k 30 1800 flock -o $LOCK bash run_s1f.sh dump fsel:dump1 fsel:dump2
          PRE=1 timeout -k 30 1800 flock -o $LOCK bash run_s1l.sh dump tg:dump1 tg:dump2 pp:dump1 pp:dump2 ;;
    pre) PRE=1 timeout -k 30 1800 flock -o $LOCK bash run_s1f.sh pre $FI
         PRE=1 timeout -k 30 1800 flock -o $LOCK bash run_s1l.sh pre $LI ;;
    p*) REPS=5 timeout -k 30 7200 flock -o $LOCK bash run_s1f.sh $p $FI
        REPS=5 timeout -k 30 5400 flock -o $LOCK bash run_s1l.sh $p $LI ;;
  esac
  echo "pass $p exit $? $(date '+%F %T')"
done
