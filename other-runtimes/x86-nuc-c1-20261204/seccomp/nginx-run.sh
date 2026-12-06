#!/bin/bash
# Inside the nginx container (--pid=host --network=host): nginx throughput with no preload, with libidc
# preloaded without a filter (mode 0), and with the seccomp invalidation filter (mode 1). Rotated rounds.
R=${1:-10}; OUT=/c1/nginx-r$R.csv; cd /c1/nginx
echo "round,config,rps" > $OUT
run() {
  rm -f nginx.pid access.log
  case $1 in
    none)    taskset -c 2,6 nginx -c /c1/nginx/nginx.conf -p /c1/nginx/ & ;;
    mode0)   taskset -c 2,6 env LD_PRELOAD=/c1/libidc.so IDC_MODE=0 nginx -c /c1/nginx/nginx.conf -p /c1/nginx/ & ;;
    seccomp) taskset -c 2,6 env LD_PRELOAD=/c1/libidc.so IDC_MODE=1 nginx -c /c1/nginx/nginx.conf -p /c1/nginx/ & ;;
  esac
  for i in $(seq 50); do [ -s nginx.pid ] && curl -sk -o /dev/null https://127.0.0.1:4043/index.html 2>/dev/null && break; sleep 0.1; done
  echo "$1 master: $(grep -E "^Seccomp(_filters)?:" /proc/$(cat nginx.pid)/status | tr "\n\t" "  ")" >&2
  v=$(taskset -c 8-11 wrk -t4 -c100 -d10 https://127.0.0.1:4043/index.html 2>/dev/null | awk '/Requests\/sec/{print $2}')
  P=$!; [ -s nginx.pid ] && kill -QUIT $(cat nginx.pid) 2>/dev/null
  for i in $(seq 50); do kill -0 $P 2>/dev/null || break; sleep 0.1; done
  kill -9 $P 2>/dev/null; pkill -9 -x nginx 2>/dev/null; wait 2>/dev/null
  echo "$v"
}
for r in $(seq 1 $R); do
  for c in $(printf "none\nmode0\nseccomp\n" | shuf --random-source=<(yes "nginx$r")); do
    echo "$r,$c,$(run $c)" >> $OUT
  done
  echo "round $r $(date +%T)" >&2
done
