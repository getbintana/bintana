#!/usr/bin/env bash
# Writes `examples/README.md`, the examples in the order they are read.
#
#   tools/examples.sh            rewrite it
#   tools/examples.sh --check    fail when an example is in no chapter or the page is stale
#
# The sources are `examples/tour.json` and each example's `project.btp`
# description; `tests/api.sh` runs the same check with the rest.
set -uo pipefail
cd "$(dirname "$0")/.."

BINTANA=${BINTANA:-./build/bintana}
if [[ ! -x $BINTANA ]]; then
    echo "no runtime at $BINTANA -- build first: cmake --build build" >&2
    exit 2
fi

exec "$BINTANA" tools/examples "$PWD" "$@"
