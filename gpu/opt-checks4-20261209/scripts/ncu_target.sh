#!/bin/bash
# ncu_target.sh AGENT VAR=VALUE ... -- CMD ARG...   (RULES-k11.md, Nsight Compute pass n1)
# Started by `sudo -n /usr/local/cuda/bin/ncu ...`, which resets the environment (env_reset): this
# sets the victim's variables inside the profiled process and execs the victim. The agent is
# appended to ncu's LD_PRELOAD (not replacing it) and given to the victim only, through env, so
# the agent is not loaded into this shell or into env itself.
set -u
AGENT=$1; shift
vars=()
while [ $# -gt 0 ] && [ "$1" != "--" ]; do vars+=("$1"); shift; done
[ "${1:-}" = "--" ] || { echo "ncu_target: no -- before the command" >&2; exit 2; }
shift
PL="${LD_PRELOAD:+$LD_PRELOAD:}$AGENT"
echo "ncu_target: uid=$(id -u) cwd=$(pwd) LD_PRELOAD(victim)=$PL" >&2
exec /usr/bin/env "${vars[@]}" LD_PRELOAD="$PL" "$@"
