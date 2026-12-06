#!/bin/bash
# Frequency survey battery (C1, 12-06): survey.bt system-wide; each workload in its own cgroup (cgroup id in each event).
# Usage: run-battery.sh <outdir> <N spawns per language> <background seconds>
set -u
OUT=$1; N=$2; BG=$3; F=/home/y/src/c1-hidden-tax/freq; W=$F/w; CG=/sys/fs/cgroup/c1freq
NGX=/home/y/src/bpftime-x86-runs/paper-20261124/e5/real/pkg/root/usr/sbin/nginx
IMG=bpftime-ssl-nginx:x86-20261026
mkdir -p $OUT; : > $OUT/workloads.txt
sudo -n mkdir -p $CG
sudo -n bpftrace $F/survey.bt > $OUT/events.txt 2> $OUT/bpftrace.err &
BT=$!; sleep 8
run() {  # run <name> <command...>: in its own cgroup
  local name=$1; shift; sudo -n mkdir -p $CG/$name
  local id=$(stat -c %i $CG/$name); echo "$name $id $(date +%T)" >> $OUT/workloads.txt
  sudo -n sh -c "echo \$\$ > $CG/$name/cgroup.procs; exec sudo -n -u y env HOME=/home/y PATH=/usr/bin:/bin \"\$@\"" sh "$@" > $OUT/$name.log 2>&1
  echo "  $name rc=$? $(date +%T)" >> $OUT/workloads.txt
}
runroot() {  # as root
  local name=$1; shift; sudo -n mkdir -p $CG/$name
  local id=$(stat -c %i $CG/$name); echo "$name $id $(date +%T)" >> $OUT/workloads.txt
  sudo -n sh -c "echo \$\$ > $CG/$name/cgroup.procs; exec \"\$@\"" sh "$@" > $OUT/$name.log 2>&1
  echo "  $name rc=$? $(date +%T)" >> $OUT/workloads.txt
}
run python python3 $W/spawn.py $N
run bash bash -c "for i in \$(seq $N); do x=\$(echo a | tr a b); ls / | wc -l > /dev/null; done"
rm -rf /tmp/c1freq-libbpf; mkdir -p /tmp/c1freq-libbpf; cp -a /home/y/src/bpftime-paper/official-4708f409/third_party/libbpf/src /home/y/src/bpftime-paper/official-4708f409/third_party/libbpf/include /tmp/c1freq-libbpf/
run make make -C /tmp/c1freq-libbpf/src -j4 BUILD_STATIC_ONLY=1 OBJDIR=/tmp/c1freq-libbpf/obj
rm -rf /tmp/c1freq-git
run git bash -c "git init -q /tmp/c1freq-git && cd /tmp/c1freq-git && for i in \$(seq 20); do echo \$i > f; git add f; git -c user.name=t -c user.email=t@t commit -qm \$i; done; git status >/dev/null; git log --oneline | wc -l; git gc -q"
run node node $W/spawn.js $N
run java java -cp $W Spawn $N
run rust $W/rs/target/release/spawnrs $N
run gostatic $W/go/spawngo $N
run gocgo $W/gocgo/spawngo-cgo $N
mkdir -p /tmp/c1freq-nginx
runroot nginx sh -c "$NGX -p $F/nginx/ -c $F/nginx/nginx.conf && sleep 1 && for i in 1 2 3; do $NGX -p $F/nginx/ -c $F/nginx/nginx.conf -s reload; sleep 1; done; $NGX -p $F/nginx/ -c $F/nginx/nginx.conf -s quit; sleep 1"
echo "docker-begin $(date +%T)" >> $OUT/workloads.txt
runroot docker sh -c "for i in 1 2 3; do docker run --rm --network=none $IMG true; done"
echo "docker-end $(date +%T)" >> $OUT/workloads.txt
echo "background-begin $(date +%T)" >> $OUT/workloads.txt
sleep $BG
echo "background-end $(date +%T)" >> $OUT/workloads.txt
sudo -n kill -INT $BT; wait $BT
echo done >> $OUT/workloads.txt
