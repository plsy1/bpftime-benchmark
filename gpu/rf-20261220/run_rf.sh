#!/bin/bash
# run_rf.sh PASS REPS [rev] (RULES-rf.md C5, C6): gpu-maps before (01402e2) vs after (the refactor).
# NVBit block_sched (drop mode, libraries by LD_LIBRARY_PATH), Neutrino block_sched (port, GMB),
# bpftime threadhist and kernelretsnoop ports (frozen w2-wip vs rf-wip), on hot and ludi.
# PASS 0 = pre-check (counts). Rows: out/rf.tsv (pass fw cell tool var rep rc kind value).
set -u
O=/home/jetson/src/results/gpu/rf-20261220/out; MW=/home/jetson/src/bpftime-gpu-work/proto/mw; W=/home/jetson/src/bpftime-gpu-work
P=$1; REPS=$2; mkdir -p $O
clk() { [ "$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_cur_freq)" = 1728000 ] && [ "$(cat /sys/class/devfreq/17000000.gpu/cur_freq)" = 1020000000 ]; }
clk || { echo "clocks not fixed"; exit 3; }
I=""
for c in hot ludi; do for v in B A; do I="$I nv:$c:bsx:$v ne:$c:bsx:$v bp:$c:th:$v bp:$c:krs:$v"; done; done
U=""; for it in $I; do for r in $(seq 1 $REPS); do U="$U $it#$r"; done; done
[ "${3:-}" = rev ] && U=$(echo $U | tr ' ' '\n' | tac | tr '\n' ' ')
echo "pass $P $(date '+%F %T') units $(echo $U | wc -w)"
NOC=1; [ $P = 0 ] && NOC=
for u in $U; do
  it=${u%#*}; r=${u#*#}; IFS=: read -r fw c t v <<< "$it"; TAG=rf$P-$fw-$c-$t-$v-$r
  clk || { echo "clocks changed: stop"; exit 4; }
  [ $v = B ] && { LIB=$W/builds/gm-w2libs; BB=$W/builds/w2-wip; } || { LIB=$W/builds/gm-rf; BB=$W/builds/rf-wip; }
  cd $MW; extra=
  case $fw in
    nv) line=$(NVT=$W/proto/w2/nv-after EXTRA="LD_LIBRARY_PATH=$LIB BSX_MIN_ENTRIES=16777216 BSX_MAX_MB=1024" TMO=900 ./nv_one.sh $c bsx gm $TAG)
        extra=$(head -c 300 $MW/out/$TAG.json 2>/dev/null | tr '\n' ' ') ;;
    ne) line=$(NOCOUNT=$NOC E=16777216 NO=$W/proto/neut-pw GMB=$LIB TMO=900 ./neu_one.sh $c block_sched port $TAG)
        extra=$(grep -o '"consumed": [0-9]*, "drops": [0-9]*' $MW/out/$TAG/gpumaps.json 2>/dev/null) ;;
    bp) line=$(GPU_BUILD=$BB TMO=900 ./bpf_one.sh $c $t-port $TAG) ;;
  esac
  val=$(echo "$line" | grep -oE 'region_ms=[0-9.]+' | cut -d= -f2)
  rc=$(echo "$line" | grep -oE ' rc=[0-9]+' | head -1 | cut -d= -f2)
  printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\tregion\t%s\n' "$P" "$fw" "$c" "$t" "$v" "$r" "$rc" "$val" >> $O/rf.tsv
  echo "$TAG $(echo "$line" | cut -c1-300) $extra"
done
echo "pass $P done $(date '+%F %T')"
