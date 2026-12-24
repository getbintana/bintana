#!/usr/bin/env bash
# Runs the suite under AddressSanitizer.
#
# Two questions it answers that the ordinary run cannot: whether anything reads
# memory it no longer owns -- the family of bug that bit `Notebook.Append` and
# the teardown sweep -- and whether we leak. GTK, fontconfig and the GL stack
# leak plenty of their own; tests/lsan.supp is what keeps those out of the way so
# what remains is ours.
#
#   tests/asan.sh              build if needed, run the test projects
#   BUILD=other tests/asan.sh  use another build directory
#
# Reports go to files rather than the terminal on purpose: the child project the
# IDE test runs writes to a pty the test then reads, and a leak summary in there
# looks exactly like the child misbehaving.
set -uo pipefail

cd "$(dirname "$0")/.."
BUILD=${BUILD:-build-asan}
META_BUILD=${META_BUILD:-build-meta}
LOG=/tmp/bta-asan.log

# Configure once, but build every time: a stale sanitizer binary reports on code
# that is no longer there, which reads as a failing test and is not one.
if [[ ! -f $BUILD/CMakeCache.txt ]]; then
    # clang and not gcc by default: Fedora ships compiler-rt but not libasan.
    cmake -S . -B "$BUILD" -DCMAKE_BUILD_TYPE=Debug -DCMAKE_C_COMPILER="${CC:-clang}" \
          -DCMAKE_C_FLAGS="-fsanitize=address -fno-omit-frame-pointer -g" \
          -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address" >/dev/null || exit 2
fi
echo "== building $BUILD"
# **Not `bintana-meta` in this build.** Its class rows are linked with
# `--gc-sections` so the toolkit vfuncs drop; under AddressSanitizer's
# instrumentation the linker keeps the GObject class structs even at -O0 and
# the no-GTK link fails. The sanitizer suite does not run `tests/headless.sh`,
# but `tests/smoke` still runs `bintana check`, which needs the metadata
# document: an ordinary `build-meta` makes it below. Everything the suite
# starts is built here: the core, the GUI it dispatches to, the runtime parts
# (drawing, and media when this machine has GStreamer), and the plugins.
parts=bintana-drawing
if cmake --build "$BUILD" --target help 2>/dev/null | grep -q "bintana-gui-media"; then
    parts="$parts bintana-media bintana-gui-media"
fi
cmake --build "$BUILD" -j"$(nproc)" \
      --target bintana bintana-gui $parts \
               testplug testplug-bare testplug-old testplug-abi1 >/dev/null || exit 2

# **`bintana check` still needs its metadata.** It is a document loaded by the
# console host, not a linked toolkit, and the generator is the `bintana-meta`
# target this script deliberately does not build: under ASan its no-GTK link
# keeps the GObject class structs and fails. A separate ordinary build makes
# only that generator and its `widgets.json`, and the three files are copied
# into the sanitized tree beside the binary. Without them `tests/smoke`'s two
# `bintana check` assertions fail with "the check metadata is not installed",
# which is a hole in the harness and not a sanitizer finding.
if [[ ! -f "$META_BUILD/CMakeCache.txt" ]]; then
    cmake -S . -B "$META_BUILD" -DCMAKE_BUILD_TYPE=Release >/dev/null || exit 2
fi
cmake --build "$META_BUILD" --target bintana-check-data -j"$(nproc)" \
      >/dev/null || exit 2
mkdir -p "$BUILD/check"
cp runtime/js/widget-meta.js "$BUILD/check/WidgetMeta.js"
cp api.json "$BUILD/check/api.json"
cp "$META_BUILD/check/widgets.json" "$BUILD/check/widgets.json"

rm -f "$LOG".*
export ASAN_OPTIONS="detect_leaks=1:log_path=$LOG:abort_on_error=0"
export LSAN_OPTIONS="suppressions=$PWD/tests/lsan.supp"

# **Virtual display, always**, which `run.sh` does too now -- this script got
# there first. A sanitizer run is dozens of windows over whatever the user is
# doing, taking the focus and a stray click with it, which is the other half of
# why it is wrong: an input meant for something else lands in a test that is
# measuring. Nobody watches this run, so there is nothing to lose by not showing
# it. `HEADLESS= tests/asan.sh` -- empty, not 0 -- is the way back to the real
# screen for the one case that needs a real icon theme: the runner tests the
# variable for being *non-empty*, so 0 forces the virtual display just as 1 does.
#
# `-` and not `:-`, which is a real fix and not a tidy-up: with `:-` an
# explicitly empty HEADLESS was replaced by 1 right here, so the way back this
# comment offers did not work.
export HEADLESS=${HEADLESS-1}

# A sanitized binary is about twice as slow, and run.sh's hang guard is set for an
# ordinary one: the guard fired and reported a hang that was not one -- which is
# exactly the false failure this whole script exists to avoid producing. The
# ordinary guard is 1200 now (tests/ide measures 6m50 to 10m24 unsanitized, and tripped
# guards of 300 and 600), and a sanitized run is twice that, so this one is 2400:
# the ordinary guard's own margin, doubled.
export TIMEOUT=${TIMEOUT:-2400}

# **And the waits inside a project scale too.** `TIMEOUT` is the guard for a
# project that hangs; the per-assertion waits (`until`, `waitsFor`), the settle
# floors and the one performance bound are the suite's own numbers, written for
# a normal build. Under the sanitizer a `Stop` that lands in milliseconds took
# 3051 ms against a 3000 ms bound, an editor's layout settling outlived a
# two-second wait, and a step of its convergence outlived the sixty readings
# that tell a step from the end: red lines that were the run being slow.
# `tests/widgets` reads this.
export BTA_TEST_SLOW=${BTA_TEST_SLOW:-3}

BINTANA="$BUILD/bintana" ./tests/run.sh
status=$?

echo "== sanitizer"
found=$(grep -hE "ERROR: (AddressSanitizer|LeakSanitizer)" "$LOG".* 2>/dev/null)
if [[ -n $found ]]; then
    echo "$found"
    # **The report itself where the machine goes away.** On CI the files above
    # are gone with it, and "SEGV on unknown address" alone names no code. Printed
    # and made an annotation, which is read with no login: the first lines of each
    # are the fault and its stack.
    if [[ ${GITHUB_ACTIONS:-} == true ]]; then
        for report in "$LOG".*; do
            grep -qE "ERROR: (AddressSanitizer|LeakSanitizer)" "$report" || continue
            cat "$report"
            text=$(grep -v "^=*$" "$report" | head -n 60)
            text=${text//%/%25}
            text=${text//$'\r'/%0D}
            echo "::error title=sanitizer::${text//$'\n'/%0A}"
        done
    fi
    echo "(full reports in $LOG.*)"
    status=1
else
    echo "no errors and no leaks of our own"
fi

exit $status
