#!/usr/bin/env bash
# Read-only. Start on USB or battery, then place and lift the left half once.
set -euo pipefail
reader="$(dirname "$0")/hatsu-voltage.sh"
seen_battery=0
seen_qi=0
while (( SECONDS < 1200 )); do
    status=$(timeout 5 "$reader" --control)
    pins=$(timeout 5 "$reader" --pins)
    phase=${status%% *}
    printf '%s %s %s\n' "$(date -u +%T.%3N)" "$pins" "$status"
    if [[ $phase == locked || $status != *' reason=ok '* ]]; then
        echo "Controller fault. Remove external power." >&2
        exit 1
    fi
    if [[ $status == *' VBUS=0 P0.05=0 Qi-source=0 '* && $phase == armed ]]; then
        if (( seen_qi )) && [[ $status == *' P1.09=1 '* && $status == *' Qi-awake=0 '* ]]; then
            exit 0
        fi
        seen_battery=1
    elif [[ $status == *' VBUS=0 P0.05=0 Qi-source=1 '* ]]; then
        if (( ! seen_battery )); then
            echo "Missing battery baseline before Qi" >&2
            exit 1
        fi
        seen_qi=1
    elif [[ $status == *' VBUS=1 '* ]]; then
        if (( seen_qi )); then
            echo "USB detected during Qi capture. Remove external power." >&2
            exit 1
        fi
        seen_battery=0
    fi
    sleep 0.2
done
echo "No complete Qi cycle captured" >&2
exit 1
