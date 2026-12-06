#!/bin/bash
# passes_ovr.sh: the four timed passes of RULES-ovr.md (l1, t1, l2, t2), each under the GPU lock.
L=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
cd /home/jetson/src/bpftime-gpu-work/proto/mbench
LI="empty empty-aa empty2 mo1530 o1530-nogate o1531-nop o1531-nogate o1531-ldst mo1531 o1531-one o1531-wide o1533-dir mo1533 mo1534-absent o1534-nocall o1534-retnp o1534-nored mo1532 o1532-null o1532-lane o1532-tidmask o1532-faithful o1532-warpmajor"
TI="empty empty-aa empty2 mo1530 o1530-nogate o1531-nogate o1531-ldst mo1531 o1531-one o1531-wide o1533-dir mo1533 mo1534-absent o1534-nocall o1534-retnp o1534-nored"
LU=(); for v in $LI; do LU+=("ludi:$v"); done
TU=(); for v in $TI; do TU+=("tg:$v"); done
for p in l1 t1 l2 t2; do
  case $p in l*) timeout -k 30 4200 flock -o $L bash run_ovr.sh $p "${LU[@]}" ;; t*) timeout -k 30 3000 flock -o $L bash run_ovr.sh $p "${TU[@]}" ;; esac
  echo "PASS $p exit $?"
done
echo "ALL PASSES DONE $(date '+%F %T')"
