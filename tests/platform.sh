#!/usr/bin/env bash
# Runs the platform-tag test: `tests/platform` has a `Main.<platform>.js` for
# each system, each comparing Environment.Platform with its hardcoded word.
# Linux, Windows and macOS CI all run this one command.
set -euo pipefail
cd "$(dirname "$0")/.."

BINTANA=${BINTANA:-./build/bintana}
if [[ ! -x $BINTANA && -x "$BINTANA.exe" ]]; then
    BINTANA="$BINTANA.exe"
fi
if [[ ! -x $BINTANA ]]; then
    echo "no runtime at $BINTANA -- build first: cmake --build build" >&2
    exit 2
fi

exec "$BINTANA" tests/platform
