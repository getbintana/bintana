#!/usr/bin/env bash
# win-crash.sh <report> -- what tests/win-crash.gdb wrote, as annotations of a
# GitHub run: 1 if there is a report, 0 if nothing crashed.
#
# An annotation keeps 4 KB and a step ten of them, so it goes in parts, and the
# questions about the control, which the report has last, go first.
set -euo pipefail

report=${1:?usage: win-crash.sh <report>}
[[ -s $report ]] || { echo "nothing crashed"; exit 0; }
# A report may end in the middle of a line, and a command is one of its own.
cat "$report"; echo

tr -d '\r' < "$report" | LC_ALL=C awk '
    /^\[Thread .* exited/ || /^error return / || /^$/ { next }
    /^-- the control being drawn/ { last = 1 }
    {
        gsub(/[A-Z]:\/[^ ]*\//, "")         # a library by its name alone
        gsub(/0x0000000000000000/, "0")
        line = substr($0, 1, 200)
        if (last) tail = tail line "\n"; else head = head line "\n"
    }
    function put() {
        if (part == "" || ++n > 9) return
        gsub(/%/, "%25", part); gsub(/\n/, "%0A", part)
        printf "::error title=crash %d::%s\n", n, part
        part = ""
    }
    END {
        count = split(tail head, lines, "\n")
        for (i = 1; i <= count; i++) {
            if (length(part) + length(lines[i]) > 3400) put()
            part = part lines[i] "\n"
        }
        put()
    }'
exit 1
