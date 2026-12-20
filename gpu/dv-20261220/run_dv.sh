#!/bin/bash
# run_dv.sh PASS REPS [rev] (RULES-dv.md D2 as amended): the NVBit tools whose machine code
# changed, built against gpu-maps 8c92dfc (B, builds/nvb-dv-before) and 8bd0ba3 (A,
# builds/nvb-dv-after): mtx (memtrace) in drop mode on hots and luds, bsx in pointer mode (gmp)
# on hot and ludi. Libraries: builds/gm-rf for both. PASS 0 = pre-check. Rows: out/dv.tsv.
set -u
O=/home/jetson/src/results/gpu/dv-20261220/out; MW=/home/jetson/src/bpftime-gpu-work/proto/mw; W=/home/jetson/src/bpftime-gpu-work
P=$1; REPS=$2; mkdir -p $O
clk() { [ "$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_cur_freq)" = 1728000 ] && [ "$(cat /sys/class/devfreq/17000000.gpu/cur_freq)" = 1020000000 ]; }
clk || { echo "clocks not fixed"; exit 3; }
I=""
for v in B A; do I="$I nv:hots:mtx:gm:$v nv:luds:mtx:gm:$v nv:hot:bsx:gmp:$v nv:ludi:bsx:gmp:$v"; done
U=""; for it in $I; do for r in $(seq 1 $REPS); do U="$U $it#$r"; done; done
[ "${3:-}" = rev ] && U=$(echo $U | tr ' ' '\n' | tac | tr '\n' ' ')
echo "pass $P $(date '+%F %T') units $(echo $U | wc -w)"
export PATH=/usr/local/cuda/bin:$PATH
for u in $U; do
  it=${u%#*}; r=${u#*#}; IFS=: read -r fw c t m v <<< "$it"; TAG=dv$P-$c-$t-$m-$v-$r
  clk || { echo "clocks changed: stop"; exit 4; }
  [ $v = B ] && D=$W/builds/nvb-dv-before || D=$W/builds/nvb-dv-after
  # bsx's pointer form: its gm mode with the diagnostic exit function bsx_exit_gmp
  case $t in mtx) X="MTX_MIN_ENTRIES=262144 MTX_MAX_MB=1024"; mm=$m ;;
             bsx) X="BSX_MIN_ENTRIES=16777216 BSX_MAX_MB=1024 BSX_EXIT_FN=bsx_exit_gmp"; mm=gm ;; esac
  cd $MW
  line=$(NVT=$D EXTRA="LD_LIBRARY_PATH=$W/builds/gm-rf $X" TMO=900 ./nv_one.sh $c $t $mm $TAG)
  line="$line $(head -c 260 $MW/out/$TAG.json 2>/dev/null | tr '\n' ' ')"
  val=$(echo "$line" | grep -oE 'region_ms=[0-9.]+' | cut -d= -f2)
  rc=$(echo "$line" | grep -oE ' rc=[0-9]+' | head -1 | cut -d= -f2)
  printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\tregion\t%s\n' "$P" "$c" "$t" "$m" "$v" "$r" "$rc" "$val" >> $O/dv.tsv
  echo "$TAG $(echo "$line" | cut -c1-330)"
done
echo "pass $P done $(date '+%F %T')"
