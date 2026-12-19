#!/bin/bash
# run_w2.sh PASS REPS [rev] (RULES-w2.md): the reserve as acquire, before vs after.
# NVBit block_sched: orig (NVBit's channel), gmB (gpu-maps drop mode, before), gmA (after) on hot ludi fivf tgm.
# Neutrino block_sched: stock, portB (gpu-maps before), portA (after) on hot ludi.
# PASS 0 = pre-check (Neutrino stock counts read too). Rows: out/w2.tsv (pass fw cell tool var rep rc kind value).
set -u
H=/home/jetson/src/bpftime-gpu-work/proto/w2; MW=/home/jetson/src/bpftime-gpu-work/proto/mw; W=/home/jetson/src/bpftime-gpu-work
P=$1; REPS=$2; mkdir -p $H/out
clk() { [ "$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_cur_freq)" = 1728000 ] && [ "$(cat /sys/class/devfreq/17000000.gpu/cur_freq)" = 1020000000 ]; }
clk || { echo "clocks not fixed"; exit 3; }
I=""
for c in hot ludi fivf tgm; do for v in orig gmB gmA; do I="$I nv:$c:$v"; done; done
for c in hot ludi; do for v in stock portB portA; do I="$I ne:$c:$v"; done; done
U=""; for it in $I; do for r in $(seq 1 $REPS); do U="$U $it#$r"; done; done
[ "${3:-}" = rev ] && U=$(echo $U | tr ' ' '\n' | tac | tr '\n' ' ')
echo "pass $P $(date '+%F %T') units $(echo $U | wc -w)"
NOC=1; [ $P = 0 ] && NOC=
for u in $U; do
  it=${u%#*}; r=${u#*#}; IFS=: read -r fw c v <<< "$it"; TAG=w2$P-$fw-$c-$v-$r
  clk || { echo "clocks changed: stop"; exit 4; }
  kind=region; val=; cd $MW
  case $fw in
    nv) case $v in orig) m=orig; D=$H/nv-after; X= ;; gmB) m=gm; D=$H/nv-before; X="BSX_MIN_ENTRIES=16777216 BSX_MAX_MB=1024" ;;
                   gmA) m=gm; D=$H/nv-after; X="BSX_MIN_ENTRIES=16777216 BSX_MAX_MB=1024" ;; esac
        line=$(NVT=$D EXTRA="$X" TMO=900 ./nv_one.sh $c bsx $m $TAG)
        [ $c = tgm ] && { kind=ts; val=$(grep -o '"avg_ts": [0-9.]*' $MW/out/$TAG.stdout | cut -d' ' -f2); } ;;
    ne) case $v in stock) m=stock; B=$W/builds/gm-dev ;; portB) m=port; B=$W/builds/gm-w2before ;; portA) m=port; B=$W/builds/gm-dev ;; esac
        line=$(NOCOUNT=$NOC E=16777216 NO=$W/proto/neut-pw GMB=$B TMO=900 ./neu_one.sh $c block_sched $m $TAG)
        line="$line $(grep -o '"consumed": [0-9]*, "drops": [0-9]*' $MW/out/$TAG/gpumaps.json 2>/dev/null)" ;;
  esac
  [ -z "$val" ] && val=$(echo "$line" | grep -oE 'region_ms=[0-9.]+' | cut -d= -f2)
  rc=$(echo "$line" | grep -oE ' rc=[0-9]+' | head -1 | cut -d= -f2)
  printf '%s\t%s\t%s\tbsx\t%s\t%s\t%s\t%s\t%s\n' "$P" "$fw" "$c" "$v" "$r" "$rc" "$kind" "$val" >> $H/out/w2.tsv
  echo "$TAG $(echo "$line" | cut -c1-380)"
done
echo "pass $P done $(date '+%F %T')"
