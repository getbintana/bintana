#!/usr/bin/env bash
# win-who.sh <report> <what ran> -- what tests/win-freelog.c wrote, as
# annotations: 1 if there is a report, 0 if nothing faulted. Our own addresses
# in lines of the source first.
set -euo pipefail

report=${1:?usage: win-who.sh <report> <what ran>}
if [[ ! -s $report ]]; then
    echo "::notice title=$2::nothing faulted in this pass"
    exit 0
fi
cat "$report"; echo
image=$(objdump -p build/bintana-gui.exe | awk '/^ImageBase/ { print $2 }')
{
    echo "$2"
    tr -d '\r' < "$report" | grep -oE 'bintana-gui\.exe\+0x[0-9a-f]+' | awk '!seen[$0]++' | while IFS=+ read -r _ at; do
        printf '+%s ' "$at"
        addr2line -fpse build/bintana-gui.exe "$(printf '0x%x' $(( 16#$image + at )))"
    done || true
    tr -d '\r' < "$report" | grep -v 'in no block freed lately'
} > "$report.said"
"$(dirname "$0")"/win-crash.sh "$report.said"
