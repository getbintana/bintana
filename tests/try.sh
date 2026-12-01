#!/usr/bin/env bash
# Runs a project without putting it on anybody's screen.
#
#   tests/try.sh <project-dir> [args...]
#
# `HEADLESS=1` is read by `tests/runner`, which wraps the suite in `xvfb-run` --
# **the binary does not read it at all**.  So `HEADLESS=1 ./build/bintana <dir>` is a
# window on the user's desktop, and it looks exactly like the safe thing right up
# until it opens.  That mistake has been made; this is the shape that cannot make
# it.
#
# It is for the ad-hoc probe -- "what does this property really do", "measure this
# allocation" -- which is a project of two files under a scratch directory and a
# `Console.WriteLine` of what it found.  The suite has `tests/run.sh`; this is for everything
# that is not the suite.
#
# `BINTANA=<path>` points at a build other than ./build/bintana.  `HEADLESS=` (empty) is
# the way back to a real screen, for the questions that need one -- an icon, a
# theme -- and it should be a question you can say out loud.
set -uo pipefail
cd "$(dirname "$0")/.."

[[ $# -ge 1 ]] || { sed -n '2,20p' "$0" | sed 's/^# \?//' >&2; exit 2; }

BINTANA=${BINTANA:-./build/bintana}
[[ -x $BINTANA ]] || { echo "try.sh: no build at $BINTANA -- cmake --build build" >&2; exit 1; }

# **And a private display is not a private session.** A file chooser, a print
# dialog, `OpenUri` and a notification go through the desktop portal, which is
# a service of the session bus: on the user's bus it is the user's portal, on
# their screen. So the program gets a bus of its own -- and the bus is started
# *inside* `xvfb-run`, because a portal the bus activates inherits the bus's
# environment: `dbus-run-session -- tests/try.sh` (the old advice) gave it the
# caller's DISPLAY, and the file chooser of examples/sheets opened on the real
# desktop while the document portal mounted itself over /run/user/<uid>/doc.
# Hence the runtime directory of its own, and no WAYLAND_DISPLAY: GTK prefers
# Wayland when it is set, which is the real screen again.
if [[ -n ${HEADLESS-1} ]]; then
    command -v dbus-run-session >/dev/null ||
        { echo "try.sh: dbus-run-session is missing (the dbus package)" >&2; exit 1; }
    runtime=$(mktemp -d "${TMPDIR:-/tmp}/try-runtime.XXXXXX")
    xvfb-run -a env -u WAYLAND_DISPLAY GDK_BACKEND=x11 \
        XDG_RUNTIME_DIR="$runtime" \
        dbus-run-session -- "$BINTANA" "$@"
    status=$?
    rm -rf --one-file-system "$runtime"
    exit $status
fi
exec "$BINTANA" "$@"
