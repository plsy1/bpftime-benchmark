#!/bin/bash
# run_mw.sh PASS REPS [rev]: one timed pass of RULES-mw.md. Items FW:CELL:TOOL:VAR, REPS samples
# each (one process per sample), all units in a fixed order (rev: reversed). Results: out/mw.tsv
cd "$(dirname "$0")"
P=$1; REPS=$2
clk() { [ "$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_cur_freq)" = 1728000 ] && [ "$(cat /sys/class/devfreq/17000000.gpu/cur_freq)" = 1020000000 ]; }
clk || { echo "clocks not fixed"; exit 3; }
ITEMS=""
for c in hots luds; do for v in base empty orig gm; do ITEMS="$ITEMS nv:$c:icx:$v"; done; for v in empty orig gmw; do ITEMS="$ITEMS nv:$c:mtx:$v"; done; done
for c in hot ludi csg; do
  for v in base empty ns orig gm gmw; do ITEMS="$ITEMS nv:$c:bsx:$v"; done
  for t in block_sched gmem_bytes; do for v in stock port; do ITEMS="$ITEMS ne:$c:$t:$v"; done; done
  for v in empty th-orig th-port; do ITEMS="$ITEMS bp:$c:x:$v"; done
  # kernelretsnoop: bpftime's ringbuf (1527) cannot be created for hot's and lud's thread counts on this board
  [ $c = csg ] && ITEMS="$ITEMS bp:$c:x:krs-orig bp:$c:x:krs-port"
  ITEMS="$ITEMS bp:$c:x:base"
done
UNITS=""; for it in $ITEMS; do for r in $(seq 1 $REPS); do UNITS="$UNITS $it#$r"; done; done
[ "$3" = rev ] && UNITS=$(echo $UNITS | tr ' ' '\n' | tac | tr '\n' ' ')
echo "pass $P $(date '+%F %T') units $(echo $UNITS | wc -w)"
for u in $UNITS; do
  it=${u%#*}; r=${u#*#}; IFS=: read -r fw c t v <<< "$it"; TAG=m$P-$fw-$c-$t-$v-$r
  clk || { echo "clocks changed: stop"; exit 4; }
  case $fw in
    nv) case $t in
          bsx) case $v in gm) X="BSX_MIN_ENTRIES=16777216 BSX_MAX_MB=1024" ;; *) X= ;; esac ;;
          mtx) X="MTX_MIN_ENTRIES=262144 MTX_MAX_MB=1024" ;;
          *) X= ;; esac
        [ $v = base ] && line=$(./nv_one.sh $c none x $TAG) || line=$(EXTRA="$X" TMO=600 ./nv_one.sh $c $t $v $TAG) ;;
    ne) line=$(E=16777216 TMO=600 ./neu_one.sh $c $t $v $TAG) ;;
    bp) line=$(TMO=600 ./bpf_one.sh $c $v $TAG) ;;
  esac
  rms=$(echo "$line" | grep -oE 'region_ms=[0-9.]*' | cut -d= -f2); rc=$(echo "$line" | grep -oE ' rc=[0-9]+' | head -1 | cut -d= -f2)
  printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n' "$P" "$fw" "$c" "$t" "$v" "$r" "$rc" "$rms" >> out/mw.tsv
  echo "$line" | cut -c1-300
done
echo "pass $P done $(date '+%F %T')"
