#!/bin/bash
# run_fin.sh PASS REPS [rev] (RULES-fin.md): one pass; PASS 0 = the pre-check (counts read).
# Raw lines: out/fin-PASS.log; one row per sample: out/fin.tsv (pass fw cell tool var rep rc kind value)
set -u
H=/home/jetson/src/bpftime-gpu-work/proto/fin; MW=/home/jetson/src/bpftime-gpu-work/proto/mw
W=/home/jetson/src/bpftime-gpu-work; P=$1; REPS=$2; mkdir -p $H/out
clk() { [ "$(cat /sys/devices/system/cpu/cpu5/cpufreq/scaling_cur_freq)" = 1728000 ] && [ "$(cat /sys/class/devfreq/17000000.gpu/cur_freq)" = 1020000000 ]; }
clk || { echo "clocks not fixed"; exit 3; }
I=""
for c in hot ludi fivf bp tgm; do for v in base empty orig gm gmw; do I="$I nv:$c:bsx:$v"; done; done
for c in hots luds; do for v in empty orig gm gmw; do I="$I nv:$c:mtx:$v"; done; done
for c in hot ludi fivf bp tgm ftb; do for v in base stock port; do I="$I ne:$c:block_sched:$v"; done; done
for c in csg ftb; do for v in base krs-orig krs-port; do I="$I bp:$c:krs:$v"; done; done
for c in hot ludi fivf bp; do for v in base krs-port; do I="$I bp:$c:krs:$v"; done; done
for v in full drop wait; do I="$I bt:tg:bs:$v"; done
for v in empty orig gm gmw; do I="$I t5:tg:mtx:$v"; done
U=""; for it in $I; do for r in $(seq 1 $REPS); do U="$U $it#$r"; done; done
[ "${3:-}" = rev ] && U=$(echo $U | tr ' ' '\n' | tac | tr '\n' ' ')
echo "pass $P $(date '+%F %T') units $(echo $U | wc -w)"
NOC=1; [ $P = 0 ] && NOC=
for u in $U; do
  it=${u%#*}; r=${u#*#}; IFS=: read -r fw c t v <<< "$it"; TAG=f$P-$fw-$c-$t-$v-$r
  clk || { echo "clocks changed: stop"; exit 4; }
  kind=region; val=
  case $fw in
    nv) case $t in bsx) case $v in gm) X="BSX_MIN_ENTRIES=16777216 BSX_MAX_MB=1024" ;; *) X= ;; esac ;; mtx) X="MTX_MIN_ENTRIES=262144 MTX_MAX_MB=1024" ;; esac
        cd $MW; if [ $v = base ]; then line=$(TMO=900 ./nv_one.sh $c none x $TAG); else line=$(EXTRA="$X" TMO=900 ./nv_one.sh $c $t $v $TAG); fi
        [ $c = tgm ] && { kind=ts; val=$(grep -o '"avg_ts": [0-9.]*' $MW/out/$TAG.stdout | cut -d' ' -f2); }
        [ $c = bp ] && { kind=wall; val=$(echo "$line" | grep -oE 'wall=[0-9.]+' | cut -d= -f2); } ;;
    ne) cd $MW; line=$(NOCOUNT=$NOC E=16777216 NO=$W/proto/neut-pw GMB=$W/builds/gm-dev TMO=900 ./neu_one.sh $c $t $v $TAG)
        line="$line $(grep -o '"consumed": [0-9]*, "drops": [0-9]*' $MW/out/$TAG/gpumaps.json 2>/dev/null)"
        [ $c = tgm ] && { kind=ts; val=$(grep -o '"avg_ts": [0-9.]*' $MW/out/$TAG/client.log | cut -d' ' -f2); }
        case $c in ftb|bp) kind=wall; val=$(echo "$line" | grep -oE 'wall=[0-9.]+' | cut -d= -f2) ;; esac ;;
    bp) cd $MW; EE=; [ $c = ftb ] && EE=1048576; line=$(GPU_BUILD=$W/builds/sc-wip SHMMB=1024 E=${EE:-16777216} TMO=900 ./bpf_one.sh $c $v $TAG)
        line="$line $(python3 -I -c 'import json,sys
try:
  s=json.load(open(sys.argv[1]))["status"]; print("records",s["CONSUMED"],"drops",s["DROP_FULL"])
except Exception: pass' $MW/out/$TAG.run/rec.json 2>/dev/null) $(grep -h '^records' $MW/out/$TAG.run/server.log 2>/dev/null | tail -1 | cut -c1-80)"
        case $c in ftb|bp) kind=client_ms; val=$(echo "$line" | grep -oE 'client_ms=[0-9]+' | cut -d= -f2) ;; esac ;;
    bt) cd $H; line=$(./bt_tg.sh $TAG $v); kind=ts; val=$(echo "$line" | grep -oE ' ts=[0-9.]+' | cut -d= -f2) ;;
    t5) cd $W/proto/nvbit; K='_Z13mul_mat_vec_qIL9ggml_type12ELi1ELb1ELb0ELb0EEvPKvS2_PKi31ggml_cuda_mm_fusion_args_devicePfj5uint3jjjS7_jjjS7_jjjj'
        line=$(EXTRA="MTX_MIN_ENTRIES=4194304 MTX_MAX_MB=256" TMO=3600 ./run_tool.sh mtx $TAG $v "$K" 16 tg 3 | cut -c1-500); kind=ts; val=$(echo "$line" | grep -oE ' ts=[0-9.]+' | cut -d= -f2) ;;
  esac
  [ -z "$val" ] && [ $kind = region ] && val=$(echo "$line" | grep -oE 'region_ms=[0-9.]+' | cut -d= -f2)
  rc=$(echo "$line" | grep -oE ' rc=[0-9]+' | head -1 | cut -d= -f2)
  printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n' "$P" "$fw" "$c" "$t" "$v" "$r" "$rc" "$kind" "$val" >> $H/out/fin.tsv
  echo "$line" | cut -c1-400
done
echo "pass $P done $(date '+%F %T')"
