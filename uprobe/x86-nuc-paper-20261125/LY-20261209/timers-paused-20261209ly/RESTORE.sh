#!/usr/bin/env bash
# Start again every timer that was active before the DS1 pause.
D=$(dirname "$0")
while read -r t s; do [ "$s" = active ] && sudo -n systemctl start "$t"; done < "$D/active-before.txt"
date "+%F %T" > "$D/restored-at.txt"
while read -r t s; do printf "%s=%s " "$t" "$(systemctl is-active "$t")"; done < "$D/active-before.txt"; echo
