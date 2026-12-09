#!/bin/bash
# nsys_target.sh AGENT VAR=VALUE ... -- CMD ARG...   (RULES-k11.md amendment A4, pass s1)
# A fork-free copy of ncu_target.sh (under ncu's injection, that wrapper's $(...) subshells left a
# defunct child and the wrapper hung): sets the victim's variables, appends the agent to the
# profiler's LD_PRELOAD for the victim only (through env), and execs the victim.
set -u
AGENT=$1; shift
vars=()
while [ $# -gt 0 ] && [ "$1" != "--" ]; do vars+=("$1"); shift; done
[ "${1:-}" = "--" ] || { echo "nsys_target: no -- before the command" >&2; exit 2; }
shift
PL="${LD_PRELOAD:+$LD_PRELOAD:}$AGENT"
echo "nsys_target: uid=$EUID cwd=$PWD LD_PRELOAD(victim)=$PL" >&2
exec /usr/bin/env "${vars[@]}" LD_PRELOAD="$PL" "$@"
