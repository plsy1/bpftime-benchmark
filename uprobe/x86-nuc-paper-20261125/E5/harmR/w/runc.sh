#!/bin/sh
# E5-harm R (12-09): N container starts with runc (network namespace with loopback only, no veth), each in a cgroup
# nested under the item cgroup. Run as root inside the item cgroup, with the leg's environment (LD_PRELOAD on bpftime legs).
# The first start is split into create + start so that runc init's environment can be read while it waits.
# Usage: runc.sh N ITEMDIR ITEMCG
set -eu
N=$1; D=$2; CG=$3
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$D/runc-root
mkdir -p "$ROOT"
cgname=$(basename "$CG")
i=1
while [ "$i" -le "$N" ]; do
	B=$D/bundle-$i
	mkdir -p "$B"
	sed -e "s#ROOTFS#$HERE/rootfs#" -e "s#CGPATH#/$cgname/c$i#" "$HERE/config.tmpl.json" > "$B/config.json"
	id=e5r-$cgname-$i
	if [ "$i" -eq 1 ]; then
		runc --root "$ROOT" create --bundle "$B" "$id"
		ipid=$(runc --root "$ROOT" state "$id" | sed -n 's/.*"pid": *\([0-9]*\).*/\1/p')
		if tr '\0' '\n' < /proc/$ipid/environ | grep -q '^LD_PRELOAD='; then echo "init_env_has_ld_preload=1"; else echo "init_env_has_ld_preload=0"; fi
		tr '\0' '\n' < /proc/$ipid/environ | sed 's/=.*//' | tr '\n' ' ' | sed 's/^/init_env_names=/'; echo
		runc --root "$ROOT" start "$id"
		for t in 1 2 3 4 5 6 7 8 9 10; do
			st=$(runc --root "$ROOT" state "$id" | sed -n 's/.*"status": *"\([a-z]*\)".*/\1/p')
			[ "$st" = stopped ] && break; sleep 0.1
		done
		runc --root "$ROOT" delete "$id"
	else
		runc --root "$ROOT" run --bundle "$B" "$id"
	fi
	i=$((i + 1))
done
echo "runc_starts=$N"
