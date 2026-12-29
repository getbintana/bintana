#!/usr/bin/env bash
# The Phase 1 metadata host, held to the runtime it describes.
#
#   ./tests/headless.sh
#
# It asks the same questions of the same classes twice -- once through
# `bintana`, whose class prototypes are the real ones, and once through
# `bintana-meta`, which compiles the class rows with stubs and links no toolkit
# -- and diffs the answers. It also reads the metadata host's `ldd`: a GTK,
# GtkSourceView or VTE entry there is the failure this target exists to prevent.
#
# `BINTANA=<path>` names the graphical host (`bintana-gui`), `BINTANA_CORE`
# the core one (`bintana`), and `BINTANA_META` the metadata generator; the two
# hosts default to siblings of `BINTANA`. No display is opened: the metadata
# half and the parity fixture run `main` projects.
set -uo pipefail
cd "$(dirname "$0")/.."

BINTANA=${BINTANA:-./build/bintana-gui}
if [[ ! -x $BINTANA ]]; then
    echo "no runtime at $BINTANA -- build first: cmake --build build" >&2
    exit 2
fi

BINTANA_META=${BINTANA_META:-$(dirname "$BINTANA")/bintana-meta}
if [[ ! -x $BINTANA_META ]]; then
    echo "no metadata host at $BINTANA_META -- build it: cmake --build build --target bintana-meta" >&2
    exit 2
fi

BINTANA_CORE=${BINTANA_CORE:-$(dirname "$BINTANA")/bintana}
if [[ ! -x $BINTANA_CORE ]]; then
    echo "no core host at $BINTANA_CORE -- build it: cmake --build build --target bintana" >&2
    exit 2
fi

# The libraries under test are this tree's. A copy installed for the user
# (`~/.local/share/bintana/lib`) is searched before the one beside the binary,
# and an older one there answered for `markdown` -- without the `"display"`
# its manifest says now. `BINTANA_LIB_PATH` comes before both; a fixture that
# sets its own still replaces it.
export BINTANA_LIB_PATH="$PWD/lib${BINTANA_LIB_PATH:+:$BINTANA_LIB_PATH}"

tmp=$(mktemp -d "${TMPDIR:-/tmp}/bta-headless-XXXXXX")
trap 'rm -rf "$tmp"' EXIT

fail=0

if ! "$BINTANA_META" tests/headless/Main.js >"$tmp/meta.out" 2>"$tmp/meta.err"; then
    echo "the metadata host failed:" >&2
    cat "$tmp/meta.err" >&2
    exit 1
fi

if ! "$BINTANA" tests/headless >"$tmp/real.out" 2>"$tmp/real.err"; then
    echo "the runtime failed:" >&2
    cat "$tmp/real.err" >&2
    exit 1
fi

if diff -u "$tmp/real.out" "$tmp/meta.out" >"$tmp/diff"; then
    echo "the metadata host answers what the runtime answers"
else
    echo "the metadata host and the runtime disagree:" >&2
    cat "$tmp/diff" >&2
    fail=1
fi

# The whole point of the target: no toolkit in the closure. `ldd` is Linux's;
# a Windows or macOS build answers the same question with another tool, which
# this test does not pretend to have.
if command -v ldd >/dev/null; then
    if ldd "$BINTANA_META" | grep -Eiq 'libgtk|libgtksource|libvte'; then
        echo "the metadata host links a toolkit:" >&2
        ldd "$BINTANA_META" | grep -Ei 'libgtk|libgtksource|libvte' >&2
        fail=1
    else
        echo "the metadata host links no GTK, GtkSourceView or VTE"
    fi
else
    echo "no ldd: the toolkit-free closure was not checked"
fi

# The output is one line per question; these are the answers that would be
# silently empty if a class row stopped being read.
for wanted in '"Click"' '"Property"' '"Method"' '"Index"' 'true'; do
    if ! grep -qF -- "$wanted" "$tmp/meta.out"; then
        echo "the metadata host did not answer $wanted" >&2
        fail=1
    fi
done

# --- the core host --------------------------------------------------------
#
# `--version` is its own answer, and `check --json` is the same pass the
# graphical binary runs -- the same text, the same lines, the same exit status.
if "$BINTANA_CORE" --version | grep -q '^bintana '; then
    echo "the core host says its own version"
else
    echo "the core host did not answer --version" >&2
    fail=1
fi

if "$BINTANA_CORE" check examples/hello >"$tmp/cli-hello.out" 2>"$tmp/cli-hello.err"; then
    echo "the core host checks a clean project"
else
    echo "the core host failed a clean project:" >&2
    cat "$tmp/cli-hello.err" >&2
    fail=1
fi

if "$BINTANA_CORE" check --json tests/smoke >"$tmp/cli-smoke.out" 2>"$tmp/cli-smoke.err" &&
   "$BINTANA" check --json tests/smoke >"$tmp/gui-smoke.out" 2>"$tmp/gui-smoke.err"; then
    if diff -u "$tmp/gui-smoke.out" "$tmp/cli-smoke.out" >"$tmp/smoke.diff"; then
        echo "the console check answers what the runtime check answers"
    else
        echo "the console check and the runtime check disagree:" >&2
        cat "$tmp/smoke.diff" >&2
        fail=1
    fi
else
    echo "one of the two checks failed to run" >&2
    cat "$tmp/cli-smoke.err" "$tmp/gui-smoke.err" >&2
    fail=1
fi

# And every project `tests/check.sh` checks, not two: the console check and the
# graphical one must say the same thing, exit status included, about each.
# Comparing two projects let a difference live in `tests/widgets` -- a call to
# `mixIn`, which forms.js used to leave global, so the graphical check knew the
# name and the console one did not -- and it found the core running in the C
# locale, which listed `tests/headless`'s files in byte order. forms.js keeps
# its helpers to itself now, the core reads the locale, and both checks answer
# alike.
parity=0 parity_bad=0
for project in examples/* tests/*; do
    [[ -f "$project/project.btp" ]] || continue
    [[ $project == tests/ide && ! -L tests/ide/MainForm.form ]] && continue
    "$BINTANA_CORE" check "$project" >"$tmp/pc.out" 2>&1; core_rc=$?
    "$BINTANA" check "$project" >"$tmp/pg.out" 2>&1; gui_rc=$?
    parity=$((parity + 1))
    if [[ $core_rc -ne $gui_rc ]] || ! diff -q "$tmp/pg.out" "$tmp/pc.out" >/dev/null; then
        echo "the two checks disagree about $project (core $core_rc, gui $gui_rc):" >&2
        diff -u "$tmp/pg.out" "$tmp/pc.out" >&2
        parity_bad=$((parity_bad + 1))
        fail=1
    fi
done
[[ $parity_bad -eq 0 ]] && echo "the two checks agree about all $parity projects"

# --- the project runner ------------------------------------------------------
#
# A project that declares `main` runs here, and the answer is the graphical
# runtime's: the same library first, the same sources, the same words after the
# project in `Application.Arguments`. The console host has no window, so a
# project that declares `startup` is refused by naming the form.
if "$BINTANA_CORE" run tests/headless/projects/run one two \
        >"$tmp/headless-run.out" 2>"$tmp/headless-run.err"; then
    echo "the core host runs a project's main"
else
    echo "the core host failed a console project:" >&2
    cat "$tmp/headless-run.err" >&2
    fail=1
fi

if "$BINTANA" tests/headless/projects/run one two \
        >"$tmp/gui-run.out" 2>"$tmp/gui-run.err"; then
    if diff -u "$tmp/gui-run.out" "$tmp/headless-run.out" >"$tmp/run.diff"; then
        echo "the console run answers what the runtime run answers"
    else
        echo "the console run and the runtime run disagree:" >&2
        cat "$tmp/run.diff" >&2
        fail=1
    fi
else
    echo "the runtime failed the fixture project:" >&2
    cat "$tmp/gui-run.err" >&2
    fail=1
fi

# A `main` project's tests run in the core, with no toolkit: `bintana test`
# is `runTests` over the project's `tests/` directory, as in `bintana-gui`.
if "$BINTANA_CORE" test tests/headless/projects/tested \
        >"$tmp/tested.out" 2>"$tmp/tested.err" &&
   grep -q "tests: 1 passed, 0 failed" "$tmp/tested.out"; then
    echo "the core host runs a console project's tests"
else
    echo "the core host failed a console project's tests:" >&2
    cat "$tmp/tested.out" "$tmp/tested.err" >&2
    fail=1
fi

if "$BINTANA_CORE" test --json tests/headless/projects/tested \
        >"$tmp/tested.json" 2>"$tmp/tested-json.err" &&
   grep -q '"Event":"Done","Passed":1,"Failed":0' "$tmp/tested.json"; then
    echo "and answers --json"
else
    echo "the core host's test --json is not the line the IDE reads:" >&2
    cat "$tmp/tested.json" "$tmp/tested-json.err" >&2
    fail=1
fi

# `lib/report` and `lib/charts` split their document from their control: the
# widget classes are not defined in the core, and `ReportDocument` still lays
# out pages and writes the PDF. The last two lines say which host it is.
if BINTANA_LIB_PATH="$PWD/lib" "$BINTANA_CORE" tests/headless/projects/report \
        >"$tmp/report-core.out" 2>"$tmp/report-core.err" &&
   BINTANA_LIB_PATH="$PWD/lib" "$BINTANA" tests/headless/projects/report \
        >"$tmp/report-gui.out" 2>"$tmp/report-gui.err"; then
    head -3 "$tmp/report-core.out" >"$tmp/report-core-stable"
    head -3 "$tmp/report-gui.out"  >"$tmp/report-gui-stable"
    if diff -u "$tmp/report-gui-stable" "$tmp/report-core-stable" \
            >"$tmp/report.diff" &&
       grep -qx "singleton undefined" "$tmp/report-core.out" &&
       grep -qx "chart undefined" "$tmp/report-core.out" &&
       grep -qx "singleton function" "$tmp/report-gui.out" &&
       grep -qx "chart function" "$tmp/report-gui.out"; then
        echo "a ReportDocument writes the PDF without the Report control"
    else
        echo "the report document differs between hosts:" >&2
        cat "$tmp/report.diff" "$tmp/report-core.out" "$tmp/report-gui.out" >&2
        fail=1
    fi
else
    echo "one of the hosts failed the report document:" >&2
    cat "$tmp/report-core.err" "$tmp/report-gui.err" >&2
    fail=1
fi

# A native plugin in the core: `uses: ["testplug"]` finds the suite's reference
# shared object in a library directory and its `init` installs the global before
# `rad.js` runs. Copy it out of the build so the project has no `.so` of its own.
mkdir -p "$tmp/lib/testplug"
plugin_so=$(dirname "$BINTANA_CORE")/testlibs/testplug/testplug.so
if [[ ! -f $plugin_so ]]; then
    echo "no reference plugin at $plugin_so -- build the test plugins" >&2
    fail=1
elif cp "$plugin_so" "$tmp/lib/testplug/testplug.so" &&
     BINTANA_LIB_PATH="$tmp/lib" "$BINTANA_CORE" tests/headless/projects/plugin \
        >"$tmp/plugin.out" 2>"$tmp/plugin.err" &&
     grep -q "plugin:ok" "$tmp/plugin.out"; then
    echo "the core loads a native plugin a project's uses names"
else
    echo "the core did not run a native plugin:" >&2
    cat "$tmp/plugin.out" "$tmp/plugin.err" >&2
    fail=1
fi

# A library whose project.btp says `"plugin": "lazy"` is not mapped at boot:
# Runtime.LoadPlugin opens it on the main thread and installs its global, and a
# second call answers true without another open.
if [[ -f $plugin_so ]]; then
    mkdir -p "$tmp/lazylib/testplug"
    cp "$plugin_so" "$tmp/lazylib/testplug/testplug.so"
    cat >"$tmp/lazylib/testplug/project.btp" <<'JSON'
{ "name": "testplug", "plugin": "lazy" }
JSON
    if out=$(BINTANA_LIB_PATH="$tmp/lazylib" "$BINTANA_CORE" tests/headless/projects/lazyplugin 2>&1) &&
       printf '%s\n' "$out" | grep -qx 'before: absent' &&
       printf '%s\n' "$out" | grep -qx 'loaded: true' &&
       printf '%s\n' "$out" | grep -qx 'after: lazy' &&
       printf '%s\n' "$out" | grep -qx 'again: true'; then
        echo "a lazy plugin is absent at boot and loads on demand"
    else
        echo "a lazy plugin was not deferred or did not load:" >&2
        echo "$out" >&2
        fail=1
    fi
fi

# --- the drawing plugin spike ----------------------------------------------
#
# The same loop through a native plugin and through the linked `Drawing`. The
# plugin is built here, into a temporary library directory, and carries cairo
# itself; this is the measurement that says whether a `lib/drawing` plugin is
# worth extracting. The times are printed, not asserted.
drawlib="$tmp/lib/drawing"
mkdir -p "$drawlib"
if cc -shared -fPIC -O2 -I runtime/include -o "$drawlib/drawing.so" \
        tests/headless/drawing_plugin.c $(pkg-config --cflags --libs cairo) \
        >"$tmp/drawing-cc.out" 2>"$tmp/drawing-cc.err"; then
    if BINTANA_LIB_PATH="$tmp/lib" "$BINTANA_CORE" \
            tests/headless/projects/drawplugin >"$tmp/plugin-draw.out" \
            2>"$tmp/plugin-draw.err" &&
       grep -qx "plugin-ok" "$tmp/plugin-draw.out" &&
       grep -qx "pdf application/pdf" "$tmp/plugin-draw.out"; then
        plugin_ms=$(sed -n 's/^plugin-ms //p' "$tmp/plugin-draw.out")
        echo "a Drawing plugin draws a PDF (${plugin_ms} ms)"
    else
        echo "the drawing plugin did not draw a PDF:" >&2
        cat "$tmp/plugin-draw.out" "$tmp/plugin-draw.err" >&2
        fail=1
    fi
else
    echo "the drawing plugin did not compile:" >&2
    cat "$tmp/drawing-cc.err" >&2
    fail=1
fi

if "$BINTANA_CORE" tests/headless/projects/drawspeed \
        >"$tmp/native-draw.out" 2>"$tmp/native-draw.err" &&
   grep -qx "native-ok" "$tmp/native-draw.out"; then
    native_ms=$(sed -n 's/^native-ms //p' "$tmp/native-draw.out")
    echo "linked Drawing baseline: ${native_ms} ms"
else
    echo "the linked Drawing baseline failed:" >&2
    cat "$tmp/native-draw.out" "$tmp/native-draw.err" >&2
    fail=1
fi

# A UI library named by a `main` fails with a sentence that names the library
# and the display, not with `Component is not defined`.
if "$BINTANA_CORE" tests/headless/projects/uilibrary \
        >"$tmp/ui.out" 2>"$tmp/ui.err"; then
    echo "the core ran a main that needs a UI library" >&2
    fail=1
elif grep -q 'library "markdown" needs the graphical host' "$tmp/ui.err" &&
     grep -q 'no display' "$tmp/ui.err"; then
    echo "a UI library is refused by name and display"
else
    echo "a UI library failed without the sentence:" >&2
    cat "$tmp/ui.out" "$tmp/ui.err" >&2
    fail=1
fi

# ...and only a UI library: a console library with a typo whose name merely
# contains `Form` (`FormatRow`) gets the engine's ReferenceError. The name used
# to be matched anywhere in the message, and the real error was swallowed.
if "$BINTANA_CORE" tests/headless/projects/libtypo \
        >/dev/null 2>"$tmp/typo.err"; then
    echo "the core ran a library with an undeclared name" >&2
    fail=1
elif grep -q 'FormatRow is not defined' "$tmp/typo.err" &&
     ! grep -q 'needs the graphical host' "$tmp/typo.err"; then
    echo "a typo in a library is its own error, not a missing display"
else
    echo "a typo in a library was reported as something else:" >&2
    cat "$tmp/typo.err" >&2
    fail=1
fi

# Without `uses: ["drawing"]` a `main` draws all the same: the module loads on
# the first touch of what it brings, and not before -- cairo is not mapped at
# the start, and is after. A Task that loads a Bitmap before the main thread
# has drawn gets one, as in the graphical host. The names that stand in for the
# module before it loads must be `Text`'s as the graphical host has them.
if "$BINTANA_CORE" tests/headless/projects/lazydraw \
        >"$tmp/lazy.out" 2>"$tmp/lazy.err" &&
   grep -q '^cairo before: false$' "$tmp/lazy.out" &&
   grep -q '^a worker loaded a Bitmap: [0-9]*x[0-9]*$' "$tmp/lazy.out" &&
   grep -q '^Drawing.ToPng: true$' "$tmp/lazy.out" &&
   grep -q '^cairo after: true$' "$tmp/lazy.out"; then
    if "$BINTANA" tests/headless/projects/textnames >"$tmp/textnames.out" 2>&1 &&
       grep -qxF "$(head -1 "$tmp/textnames.out")" "$tmp/lazy.out"; then
        echo "a main draws without uses: the module loads on the first touch"
    else
        echo "the core's stand-ins for Text are not the graphical host's Text:" >&2
        cat "$tmp/textnames.out" >&2
        grep '^Text names' "$tmp/lazy.out" >&2
        fail=1
    fi
else
    echo "a main that draws without uses did not load the module as it should:" >&2
    cat "$tmp/lazy.out" "$tmp/lazy.err" >&2
    fail=1
fi

# The example that uses all of it: CSV in, chart, report and PDF out, with no
# display. It is the CLI the core exists for.
ledger="$tmp/ledger.pdf"
if BINTANA_LIB_PATH="$PWD/lib" "$BINTANA_CORE" examples/ledger "$ledger" \
        >"$tmp/ledger.out" 2>"$tmp/ledger.err" &&
   [[ -s $ledger ]] && [[ $(head -c 4 "$ledger") == "%PDF" ]]; then
    if command -v pdftotext >/dev/null &&
       pdftotext "$ledger" - 2>/dev/null | grep -q "Train to Rosario"; then
        echo "the ledger example writes a PDF with the rows in it"
    else
        echo "the ledger example wrote a PDF, but its text was not read"
    fi
else
    echo "the ledger example did not write a PDF:" >&2
    cat "$tmp/ledger.out" "$tmp/ledger.err" >&2
    fail=1
fi

# The same report from stdin (`-`), and a refusal said as a person reads it:
# stderr, the program's name in front, no log level, status 1.
piped="$tmp/ledger-stdin.pdf"
if BINTANA_LIB_PATH="$PWD/lib" "$BINTANA_CORE" examples/ledger - "$piped" \
        <examples/ledger/data/expenses.csv >"$tmp/ledger2.out" 2>"$tmp/ledger2.err" &&
   [[ $(head -c 4 "$piped") == "%PDF" ]] &&
   ! printf 'Date,Category,Detail,Amount\n2026-01-01,Food,x,abc\n' |
       BINTANA_LIB_PATH="$PWD/lib" "$BINTANA_CORE" examples/ledger - "$tmp/no.pdf" \
       >/dev/null 2>"$tmp/ledger3.err" &&
   [[ $(cat "$tmp/ledger3.err") == 'ledger: stdin:2: "abc" is not an amount' ]]; then
    echo "the ledger example reads its CSV from stdin, and says a bad row plainly"
else
    echo "the ledger example did not read stdin, or said a bad row otherwise:" >&2
    cat "$tmp/ledger2.out" "$tmp/ledger2.err" "$tmp/ledger3.err" >&2
    fail=1
fi

# `examples/dash`: a page, its API and a WebSocket on one `Http.Server`, the
# upgrade handed over by a `Request` that leaves it unanswered, driven by the
# example's own `--selftest` with no browser -- the page, `/api/state` and
# `/api/history`, the socket's hello, an update and an action, and a wrong
# token refused. It existed and nothing ran it. A build with no libsoup has no
# server, and says so; that is that build's answer, not this check's.
if timeout 60 "$BINTANA_CORE" examples/dash --selftest \
        >"$tmp/dash.out" 2>"$tmp/dash.err" &&
   grep -q "dash selftest: ok" "$tmp/dash.out"; then
    echo "the dash example serves its page, API and socket on one port"
elif grep -q "built without libsoup" "$tmp/dash.err"; then
    echo "the dash example needs libsoup, which this build does not have"
else
    echo "the dash example's self-test failed:" >&2
    cat "$tmp/dash.out" "$tmp/dash.err" >&2
    fail=1
fi

# `lib/mcp`: the transport an application names in `uses`, asked by a client in
# the same process -- initialize, tools/list, a tool, a refusal, a
# notification, a wrong token, the SSE fallback, and a page's Origin and a
# rebound Host refused before the token is read, held calls answered late, and
# the protocol version negotiated. A build with no libsoup has
# no Http.Server, and the fixture says so; that is not a failure.
if timeout 60 "$BINTANA_CORE" tests/headless/projects/mcp \
        >"$tmp/mcp.out" 2>"$tmp/mcp.err"; then
    if grep -q "this build has no Http.Server" "$tmp/mcp.out"; then
        echo "lib/mcp needs libsoup, which this build does not have"
    elif grep -q "^ok   Host: localhost is loopback too" "$tmp/mcp.out" &&
         ! grep -q "^FAIL" "$tmp/mcp.out"; then
        echo "lib/mcp speaks MCP over HTTP and stdio, with or without a token, Origin and Host refused, held calls, versions and the SSE fallback"
    else
        echo "lib/mcp's fixture said less than it should:" >&2
        cat "$tmp/mcp.out" >&2
        fail=1
    fi
else
    echo "lib/mcp failed:" >&2
    cat "$tmp/mcp.out" "$tmp/mcp.err" >&2
    fail=1
fi

# The media part in the core: `examples/convert`, the `ffmpeg -i in out` shape,
# turns the suite's WAV into Ogg Vorbis -- decodebin, a `pad-added` link,
# `no-more-pads`, an encoder and a muxer, and `eos` -- with no display. Ogg and
# not MP3 because vorbisenc is plugins-base, which every runner has. A build
# with no GStreamer has no part, and the core then says `Media.Available` is
# false, which is that build's answer and not this check's.
core_dir=$(dirname "$BINTANA_CORE")
if [[ -f $core_dir/bintana-media.so || -f $core_dir/bintana-media.dll ]]; then
    ogg="$tmp/win.ogg"
    if "$BINTANA_CORE" examples/convert examples/tictactoe/win.wav "$ogg" \
            >"$tmp/convert.out" 2>"$tmp/convert.err" &&
       [[ $(head -c 4 "$ogg") == "OggS" ]] &&
       ! "$BINTANA_CORE" examples/convert examples/tictactoe/win.wav "$ogg" \
            >/dev/null 2>&1; then
        echo "the core converts a WAV to Ogg through its media part, and keeps a file it was not told to overwrite"
    else
        echo "the convert example did not write an Ogg file:" >&2
        cat "$tmp/convert.out" "$tmp/convert.err" >&2
        fail=1
    fi
    # A thumbnail and a video, in the core. The thumbnail is a pipeline that
    # pauses, seeks and plays, and a `main` used to end at the pause -- a
    # paused graph owed nothing -- leaving an empty file: the frame must be a
    # PNG, and not the first one. The video is VP8 and Vorbis in WebM, which
    # plugins-good and -base have on every runner.
    thumb0="$tmp/frame0.png" thumb5="$tmp/frame5.png" clip="$tmp/clip.webm"
    if "$BINTANA_CORE" examples/convert tests/media/clip.webm "$thumb0" >/dev/null 2>&1 &&
       "$BINTANA_CORE" examples/convert tests/media/clip.webm "$thumb5" -ss 0.5 -w 80 \
            >/dev/null 2>"$tmp/thumb.err" &&
       [[ $(head -c 4 "$thumb5" | tail -c 3) == "PNG" ]] &&
       ! cmp -s "$thumb0" "$thumb5"; then
        echo "the core writes the frame at 0.5 s of a video as a PNG"
    else
        echo "the convert example did not write the frame at 0.5 s:" >&2
        cat "$tmp/thumb.err" >&2
        fail=1
    fi
    if "$BINTANA_CORE" examples/convert tests/media/clip.webm "$clip" -w 80 \
            >/dev/null 2>"$tmp/clip.err" &&
       [[ $(head -c 4 "$clip" | od -An -tx1 | tr -d ' \n') == "1a45dfa3" ]]; then
        echo "the core converts a video to WebM"
    else
        echo "the convert example did not write a WebM:" >&2
        cat "$tmp/clip.err" >&2
        fail=1
    fi
    # A file that is not media is refused by `Transcode.Start` itself, which
    # reads the input with `Probe.Media` first: an error naming it, and no
    # output created -- it used to be found by the graph, after the file was.
    junk="$tmp/notmedia.ogg"
    if ! "$BINTANA_CORE" examples/convert tests/media/project.btp "$junk" \
            >/dev/null 2>"$tmp/notmedia.err" &&
       grep -q "is not a media file" "$tmp/notmedia.err" && [[ ! -e $junk ]]; then
        echo "a file that is not media is refused before anything is written"
    else
        echo "the convert example did not refuse a file that is not media up front:" >&2
        cat "$tmp/notmedia.err" >&2
        fail=1
    fi
else
    echo "no media part beside $BINTANA_CORE: the convert example is not run"
fi

# `Probe.Media` as the first thing a `main` touches of the media part: in the
# core `Probe` is the check's stand-in, and its `Media` is what opens the part
# -- `tests/media` touches `Media` first, so it never takes this road.
probe="$tmp/probemedia"
mkdir -p "$probe"
printf '%s\n' '{"name":"probemedia","id":"io.github.getbintana.test.ProbeMedia","main":"Main"}' \
    > "$probe/project.btp"
printf '%s\n' 'function Main() {' \
    '    const r = Probe.Media(Application.Arguments[0]);' \
    '    Console.WriteLine(r ? `${r.Container} ${r.Audio[0].Codec}` : `Media.Available ${Media.Available}`);' \
    '}' > "$probe/Main.js"
answer=$("$BINTANA_CORE" "$probe" examples/tictactoe/win.wav 2>&1)
if [[ $answer == "WAV PCM" || $answer == "Media.Available false" ]]; then
    echo "Probe.Media opens the media part on its own touch: $answer"
else
    echo "Probe.Media as the first touch of the media part answered: $answer" >&2
    fail=1
fi

# `--parts` says which parts each host has, from the binary alone: in the build
# tree the core names drawing and media and the graphical host media, each
# with the file beside it (or the build's reason); copied where no part is,
# each says "not installed" and names the places it looked.
gui="$(dirname "$BINTANA_CORE")/bintana-gui"
lonely="$tmp/lonely/bin"
mkdir -p "$lonely"
cp "$BINTANA_CORE" "$gui" "$lonely/"
if "$BINTANA_CORE" --parts | grep -q '^drawing  /' &&
   "$BINTANA_CORE" --parts | grep -q '^media    ' &&
   "$gui" --parts | grep -q '^media    ' &&
   "$lonely/bintana" --parts | grep -q '^drawing  drawing is not installed: ' &&
   "$lonely/bintana-gui" --parts | grep -q '^media    \(media is not installed\|this runtime was built without\)'; then
    echo "--parts says where each part is, and why one is not"
else
    echo "--parts did not say which parts there are:" >&2
    "$BINTANA_CORE" --parts >&2
    "$lonely/bintana" --parts >&2
    "$lonely/bintana-gui" --parts >&2
    fail=1
fi

# `Drawing` is the document half of `DrawingArea`: a PNG and a PDF with no
# control and no display, through Painter, Metrics and Bitmap. Both hosts draw
# the same document; the fixture prints only what is stable across them.
if "$BINTANA_CORE" tests/headless/projects/draw \
        >"$tmp/draw-core.out" 2>"$tmp/draw-core.err" &&
   "$BINTANA" tests/headless/projects/draw \
        >"$tmp/draw-gui.out" 2>"$tmp/draw-gui.err"; then
    if diff -u "$tmp/draw-gui.out" "$tmp/draw-core.out" >"$tmp/draw.diff"; then
        echo "a Drawing document is the same with and without the toolkit"
    else
        echo "the core's Drawing and the graphical one disagree:" >&2
        cat "$tmp/draw.diff" >&2
        fail=1
    fi
else
    echo "one of the hosts failed the Drawing fixture:" >&2
    cat "$tmp/draw-core.err" "$tmp/draw-gui.err" >&2
    fail=1
fi

# What a console program is written with -- Http, Database, Task, Zip, Gzip,
# Random, Lock, Message -- is the real thing in the core, out of the files the
# graphical host links, and the language is the same one: the hatches are
# closed and a removed name says what replaces it. Both hosts run the fixture
# and their stdout must be the same; the run ends by itself once the server,
# the request and the task have nothing left to answer, so the core's loop is
# what is being asked. A GLib warning on the core's stderr is a failure too:
# the loop's own source used to be removed twice.
if "$BINTANA_CORE" tests/headless/projects/globals one two \
        >"$tmp/globals-core.out" 2>"$tmp/globals-core.err" &&
   "$BINTANA" tests/headless/projects/globals one two \
        >"$tmp/globals-gui.out" 2>"$tmp/globals-gui.err"; then
    if ! diff -u "$tmp/globals-gui.out" "$tmp/globals-core.out" >"$tmp/globals.diff"; then
        echo "the core's console globals and the graphical host's disagree:" >&2
        cat "$tmp/globals.diff" >&2
        fail=1
    elif ! grep -q '^Task: 144 \[one|two\]$' "$tmp/globals-core.out"; then
        echo "the core's run ended before its task answered:" >&2
        cat "$tmp/globals-core.out" >&2
        fail=1
    elif ! grep -qF 'Task globals: function object object object object object object object' \
            "$tmp/globals-core.out"; then
        echo "a Task does not see the same console globals:" >&2
        grep '^Task globals' "$tmp/globals-core.out" >&2
        fail=1
    elif ! grep -qF 'Task Keyring: Keyring.Lookup: a task cannot use the desktop vault -- report the secret and let the main thread store it' \
            "$tmp/globals-core.out"; then
        echo "a Task's Keyring does not refuse by name:" >&2
        grep '^Task Keyring' "$tmp/globals-core.out" >&2
        fail=1
    elif ! grep -qF 'Task Desktop: Desktop.OpenFile: a task cannot use the desktop -- report the path and let the main thread open it' \
            "$tmp/globals-core.out"; then
        echo "a Task's Desktop does not refuse by name:" >&2
        grep '^Task Desktop' "$tmp/globals-core.out" >&2
        fail=1
    elif ! grep -qF 'Task Network: Network.Reach: a task cannot watch the network -- report it and let the main thread ask' \
            "$tmp/globals-core.out"; then
        echo "a Task's Network does not refuse by name:" >&2
        grep '^Task Network' "$tmp/globals-core.out" >&2
        fail=1
    elif ! grep -qF 'Papers: {"A4":{"Width":595,"Height":842},"Letter":{"Width":612,"Height":792},"A5":{"Width":420,"Height":595}}' \
            "$tmp/globals-core.out"; then
        echo "Printer.Papers is not the sheets GTK answered:" >&2
        grep '^Papers' "$tmp/globals-core.out" >&2
        fail=1
    elif grep -Eq 'CRITICAL|WARNING' "$tmp/globals-core.err"; then
        echo "the core's run warned:" >&2
        cat "$tmp/globals-core.err" >&2
        fail=1
    else
        echo "Http, Database, Task, Zip and Random are the same in both hosts"
    fi
else
    echo "one of the hosts failed the console globals fixture:" >&2
    cat "$tmp/globals-core.err" "$tmp/globals-gui.err" >&2 2>/dev/null
    fail=1
fi

# A name is one library per program: a library's own `uses` is resolved from
# the project, so a project that carries its own `inner` and uses a shared
# `outer` that names `inner` loads one `inner`, its own. It used to be resolved
# from the library's directory, and both copies loaded: a redeclaration.
shadow_ok=1
for host in "$BINTANA_CORE" "$BINTANA"; do
    out=$(BINTANA_LIB_PATH="$PWD/tests/headless/libpath" \
          "$host" tests/headless/projects/libshadow 2>&1)
    if [[ $out != "outer sees the project's inner" ]]; then
        echo "$host loaded a library twice, or the wrong copy:" >&2
        echo "$out" >&2
        shadow_ok=0
        fail=1
    fi
done
[[ $shadow_ok == 1 ]] && echo "a library's uses finds the project's own copy"

# `bintana check` sees the libraries a run loads, through `Runtime.Uses`:
# a project that names only `report` and writes `ChartDocument` (from
# `charts`, which `report` names) runs, and its check must not say the name is
# undeclared. It read the project's own list and stopped at the first level.
transitive_ok=1
for host in "$BINTANA_CORE" "$BINTANA"; do
    if ! out=$("$host" check tests/headless/projects/transitive 2>&1) ||
       [[ -n $out ]]; then
        echo "$host's check disagrees with the run about a library's uses:" >&2
        echo "$out" >&2
        transitive_ok=0
        fail=1
    fi
done
if [[ $("$BINTANA_CORE" tests/headless/projects/transitive 2>&1) != "Bar drawing charts report" ]]; then
    echo "Runtime.Uses did not answer the run's libraries in order" >&2
    transitive_ok=0
    fail=1
fi
[[ $transitive_ok == 1 ]] && echo "check and Runtime.Uses follow a library's own uses"

# An optional library is a capability a project can do without: a name ending
# in `?` that is not installed is skipped, while one that is installed loads as
# usual.  `Runtime.Uses` answers the run's libraries, so the missing one is not
# there; `check` sees the same list.
optional_ok=1
if [[ $("$BINTANA_CORE" tests/headless/projects/optional 2>&1) != $'hello, optional\nlibraries: 1, nowhere: undefined' ]]; then
    echo "an optional library was not loaded or its missing one was not skipped:" >&2
    "$BINTANA_CORE" tests/headless/projects/optional >&2
    optional_ok=0
    fail=1
fi
if ! out=$("$BINTANA_CORE" check tests/headless/projects/optional 2>&1) ||
   [[ -n $out ]]; then
    echo "check disagrees with the run about an optional library:" >&2
    echo "$out" >&2
    optional_ok=0
    fail=1
fi
# An `import` of one is another matter: the file does not load without it, and
# the run says that and not that `uses` has no such name.
for host in "$BINTANA_CORE" "$BINTANA"; do
    out=$("$host" tests/headless/projects/optionalimport 2>&1)
    if [[ $? != 1 || $out != *"Main.js imports 'nowhere', which \"uses\" marks optional (\"nowhere?\") and is not installed"* ]]; then
        echo "$host does not say an imported library is optional and missing:" >&2
        echo "$out" >&2
        optional_ok=0
        fail=1
    fi
done
[[ $optional_ok == 1 ]] && echo "an optional library is loaded or skipped, and check agrees"

# `Painter.Color`'s syntax is the runtime's, the same in both hosts and on any# `Painter.Color`'s syntax is the runtime's, the same in both hosts and on any
# GTK: seventy-eight strings, each taken or refused and drawn, printed as which
# earlier sample drew the same pixels. `expected.txt` is GDK's answer on
# GTK 4.20, when both hosts still asked it; the core's own parser disagreed on
# eleven of them.
colors_ok=1
for host in "$BINTANA_CORE" "$BINTANA"; do
    if ! "$host" tests/headless/projects/colors >"$tmp/colors.out" 2>&1 ||
       ! diff -u tests/headless/projects/colors/expected.txt "$tmp/colors.out" \
            >"$tmp/colors.diff"; then
        echo "$host does not read Painter.Color as expected:" >&2
        cat "$tmp/colors.diff" >&2
        colors_ok=0
        fail=1
    fi
done
[[ $colors_ok == 1 ]] && echo "Painter.Color reads the same colours in both hosts"

# The desktop's locale reaches a `main` in both hosts. The core never called
# setlocale, so a Spanish desktop got `1234.50`, an English month and names
# sorted by byte from `bintana` and `1.234,50`, `agosto` and the language's
# order from `bintana-gui`. The hosts must agree under any locale; the comma
# is asserted only where this machine has es_AR to give it.
LANG=es_AR.UTF-8 LC_ALL= "$BINTANA_CORE" tests/headless/projects/locale \
    >"$tmp/locale-core.out" 2>&1
LANG=es_AR.UTF-8 LC_ALL= "$BINTANA" tests/headless/projects/locale \
    >"$tmp/locale-gui.out" 2>&1
if ! diff -u "$tmp/locale-gui.out" "$tmp/locale-core.out" >"$tmp/locale.diff"; then
    echo "the two hosts read the desktop's locale differently:" >&2
    cat "$tmp/locale.diff" >&2
    fail=1
elif locale -a 2>/dev/null | grep -qi '^es_AR\.utf-\?8$' &&
     ! grep -q '^Number: 1\.234,50$' "$tmp/locale-core.out"; then
    echo "the core did not read es_AR from the environment:" >&2
    cat "$tmp/locale-core.out" >&2
    fail=1
else
    echo "a main reads the desktop's locale in both hosts"
fi

# Money below zero: the minus where each locale puts it, none on a zero, and
# what is written is read back. A locale this machine lacks is not asked.
money_says() {      # locale, then the lines expected
    local where=$1 line; shift
    locale -a 2>/dev/null | grep -qi "^$where\.utf-\?8\$" || return 0
    LC_ALL="$where.UTF-8" "$BINTANA_CORE" tests/headless/projects/locale \
        >"$tmp/money.out" 2>&1
    for line in "$@"; do
        grep -qxF -- "$line" "$tmp/money.out" && continue
        echo "$where does not say: $line" >&2
        grep -E "^(Money|Own|Read)" "$tmp/money.out" >&2
        fail=1
        return 0
    done
    echo "$where writes money below zero its own way, and reads it"
}
money_says es_AR 'Money: -$ 1.234,50 | -1.234,50' 'Money: $ 0,00 | 0,00' \
    'Own: -$ 1.234,50 = -1234.50' 'Read: $ -1.234,50 = -1234.50' \
    'Read: $ 1.234,50- = -1234.50' 'Read: $ -1- = null'
money_says en_US 'Own: -$1,234.50 = -1234.50'
money_says de_DE 'Own: -1.234,50 € = -1234.50'
money_says nl_NL 'Own: € -1.234,50 = -1234.50'
money_says en_HK 'Own: (HK$1,234.50) = -1234.50'
money_says ar_EG 'Own: ج.م. 1,234.500- = -1234.500'

# `Application.OnError` takes an uncaught error over in both hosts: the same
# two strings reach the handler, the replacement hint with them, and the run
# still exits 1. The core used to accept the assignment and never call it.
"$BINTANA_CORE" tests/headless/projects/onerror \
    >"$tmp/onerror-core.out" 2>"$tmp/onerror-core.err"
core_rc=$?
"$BINTANA" tests/headless/projects/onerror \
    >"$tmp/onerror-gui.out" 2>"$tmp/onerror-gui.err"
gui_rc=$?
if [[ $core_rc -ne 1 || $gui_rc -ne 1 ]]; then
    echo "an uncaught error did not end the run with 1 (core $core_rc, gui $gui_rc)" >&2
    fail=1
elif ! diff -u "$tmp/onerror-gui.out" "$tmp/onerror-core.out" >"$tmp/onerror.diff"; then
    echo "Application.OnError answers differently in the two hosts:" >&2
    cat "$tmp/onerror.diff" >&2
    fail=1
elif ! grep -q '^handled: Error: from a timer | stack names the file: true$' \
        "$tmp/onerror-core.out" ||
     ! grep -q 'setTimeout is not defined: use Timer.After' "$tmp/onerror-core.out"; then
    echo "the core did not hand the error to Application.OnError:" >&2
    cat "$tmp/onerror-core.out" "$tmp/onerror-core.err" >&2
    fail=1
else
    echo "Application.OnError takes an uncaught error in both hosts"
fi

# A source that is a module and throws while it loads. The core used to leave
# the error pending and exit 1 with nothing on stderr; both hosts load a file
# through the same `bta_eval_file` now, and the error is the report.
if "$BINTANA_CORE" tests/headless/projects/modthrow \
        >/dev/null 2>"$tmp/modthrow.err"; then
    echo "the core ran a project whose module throws while it loads" >&2
    fail=1
elif grep -q "thrown while the module loads" "$tmp/modthrow.err"; then
    echo "a module that throws while it loads is reported"
else
    echo "a module that threw while it loaded said nothing:" >&2
    cat "$tmp/modthrow.err" >&2
    fail=1
fi

# The binary links no widget file, and the metadata document is loaded only for
# `check`: a `main` gets the language's own answer for `Widget`.
if out=$("$BINTANA_CORE" tests/headless/projects/bare 2>"$tmp/bare.err") &&
   [[ $out == undefined ]]; then
    echo "the bare host has no Widget for a main"
else
    echo "the bare host answered '$out' about Widget" >&2
    cat "$tmp/bare.err" >&2
    fail=1
fi

# A project that declares `startup` belongs to the graphical host: this process
# execs it, every word and descriptor unchanged, and its exit status is the
# host's. `BINTANA_GUI` is the seam that lets the test watch the exec without
# opening a window.
gui="$tmp/gui-host"
cat >"$gui" <<'GUI'
#!/bin/sh
: > "$BINTANA_TEST_GUI_ARGS"
for word in "$@"; do printf '%s\n' "$word" >> "$BINTANA_TEST_GUI_ARGS"; done
exit 7
GUI
chmod +x "$gui"

BINTANA_GUI="$gui" BINTANA_TEST_GUI_ARGS="$tmp/gui-args" \
    "$BINTANA_CORE" run --theme dark tests/headless/projects/window one two \
    >"$tmp/gui.out" 2>"$tmp/gui.err"
gui_status=$?
printf '%s\n' --theme dark tests/headless/projects/window one two \
    >"$tmp/gui-want"

if [[ $gui_status -eq 7 ]] && diff -u "$tmp/gui-want" "$tmp/gui-args" \
        >"$tmp/gui.diff"; then
    echo "a window project is exec'd as the graphical host"
else
    echo "the core host did not exec the graphical host: exit " \
         "$gui_status" >&2
    cat "$tmp/gui.diff" "$tmp/gui.err" >&2
    fail=1
fi

# The other half of the dispatch: a `main` must not load the toolkit.
BINTANA_GUI="$gui" BINTANA_TEST_GUI_ARGS="$tmp/gui-args-main" \
    "$BINTANA_CORE" tests/headless/projects/run \
    >/dev/null 2>"$tmp/gui-main.err"
if [[ ! -e "$tmp/gui-args-main" ]]; then
    echo "a main project does not dispatch"
else
    echo "the core host dispatched a main project to the toolkit" >&2
    fail=1
fi

# `test` takes the same road: a `startup` project's tests belong to the host
# that can build its widgets, and the words (including `test`) travel whole.
BINTANA_GUI="$gui" BINTANA_TEST_GUI_ARGS="$tmp/gui-test-args" \
    "$BINTANA_CORE" test --json tests/headless/projects/window \
    >/dev/null 2>"$tmp/gui-test.err"
test_status=$?
printf '%s\n' test --json tests/headless/projects/window \
    >"$tmp/gui-test-want"

if [[ $test_status -eq 7 ]] && diff -u "$tmp/gui-test-want" \
        "$tmp/gui-test-args" >"$tmp/gui-test.diff"; then
    echo "a window project's tests are exec'd as the graphical host"
else
    echo "the core did not dispatch a window project's tests: exit " \
         "$test_status" >&2
    cat "$tmp/gui-test.diff" "$tmp/gui-test.err" >&2
    fail=1
fi

if BINTANA_GUI="$gui" BINTANA_TEST_GUI_ARGS="$tmp/gui-test-main" \
        "$BINTANA_CORE" test tests/headless/projects/tested >/dev/null 2>&1 &&
   [[ ! -e "$tmp/gui-test-main" ]]; then
    echo "a console project's tests do not dispatch"
else
    echo "the core dispatched a console project's tests" >&2
    fail=1
fi

# A library has neither startup nor main, but one that declares a display half
# has tests that build controls: it takes the graphical host too. One with no
# display stays in the core (the `tested` case above).
BINTANA_GUI="$gui" BINTANA_TEST_GUI_ARGS="$tmp/gui-test-display" \
    "$BINTANA_CORE" test --json tests/headless/projects/displaylib \
    >/dev/null 2>"$tmp/gui-test-display.err"
display_status=$?
printf '%s\n' test --json tests/headless/projects/displaylib \
    >"$tmp/gui-test-display-want"

if [[ $display_status -eq 7 ]] && diff -u "$tmp/gui-test-display-want" \
        "$tmp/gui-test-display" >"$tmp/gui-test-display.diff"; then
    echo "a display library's tests are exec'd as the graphical host"
else
    echo "the core did not dispatch a display library's tests: exit " \
         "$display_status" >&2
    cat "$tmp/gui-test-display.diff" "$tmp/gui-test-display.err" >&2
    fail=1
fi

if BINTANA_GUI=/nonexistent/host "$BINTANA_CORE" \
        tests/headless/projects/window >/dev/null 2>"$tmp/gui-fail.err"; then
    echo "the core host claimed to run a missing graphical host" >&2
    fail=1
elif grep -q "cannot run the graphical host" "$tmp/gui-fail.err"; then
    echo "a missing graphical host is a sentence"
else
    echo "a missing graphical host said nothing useful:" >&2
    cat "$tmp/gui-fail.err" >&2
    fail=1
fi

# A "graphical host" that is the console host again must stop, not exec itself
# forever: a symbolic link to `bintana` (the paths are compared resolved) and a
# script that runs `bintana` (the dispatched process carries a mark, and only
# the real graphical host clears it). Both used to hang; `timeout` is what
# turns a hang into a red line here.
core_abs="$(cd "$(dirname "$BINTANA_CORE")" && pwd)/$(basename "$BINTANA_CORE")"
ln -s "$core_abs" "$tmp/gui-link"
printf '#!/bin/sh\nexec "%s" "$@"\n' "$core_abs" >"$tmp/gui-script"
chmod +x "$tmp/gui-script"
loop_ok=1
for host in gui-link gui-script; do
    BINTANA_GUI="$tmp/$host" timeout 10 "$BINTANA_CORE" \
        tests/headless/projects/window >/dev/null 2>"$tmp/$host.err"
    rc=$?
    if [[ $rc -ne 2 ]] || ! grep -q "console host" "$tmp/$host.err"; then
        echo "a graphical host that is the core again ($host) did not stop (exit $rc):" >&2
        cat "$tmp/$host.err" >&2
        loop_ok=0
        fail=1
    fi
done
[[ $loop_ok == 1 ]] && echo "the dispatch never runs the console host again"

# --- Privilege, in the core -------------------------------------------------
#
# A privileged helper is a `main`, so `Privilege` is a global of the core as of
# the graphical host, `"privileged"` is read by both, and a helper directory
# with its own project.btp is never one of the application's sources -- at the
# first level too, where the walk once loaded it. Both hosts answer the same,
# and an unelevated `--privileged` is refused by the core as by the GUI.
priv_ok=1
for host in "$BINTANA_CORE" "$BINTANA"; do
    if ! "$host" tests/headless/projects/privilege >"$tmp/priv.out" 2>"$tmp/priv.err" ||
       ! diff -u tests/headless/projects/privilege/expected.txt "$tmp/priv.out" \
            >"$tmp/priv.diff"; then
        echo "Privilege under $host does not answer as expected:" >&2
        cat "$tmp/priv.diff" "$tmp/priv.err" >&2
        priv_ok=0
        fail=1
    fi
done
if [[ $(id -u) -ne 0 ]]; then
    "$BINTANA_CORE" --privileged tests/headless/projects/privilege/helper \
        >"$tmp/priv-door.out" 2>"$tmp/priv-door.err"
    rc=$?
    if [[ $rc -ne 2 ]] || ! grep -q "must be run elevated" "$tmp/priv-door.err"; then
        echo "the core ran --privileged unelevated (exit $rc):" >&2
        cat "$tmp/priv-door.out" "$tmp/priv-door.err" >&2
        priv_ok=0
        fail=1
    fi
fi
[[ $priv_ok == 1 ]] && echo "Privilege is the same in both hosts, and a helper is not a source"

# --- Desktop.OpenUri under a main ---------------------------------------------
#
# The graphical host runs a `main` too, and never initialises GTK for one: an
# address must be refused there with the console host's sentence, not handed to
# a launcher with no display. A bad address is refused first, the same in both.
uri_ok=1
for host in "$BINTANA_CORE" "$BINTANA"; do
    if ! "$host" tests/headless/projects/openuri >"$tmp/uri.out" 2>"$tmp/uri.err" ||
       ! diff -u tests/headless/projects/openuri/expected.txt "$tmp/uri.out" \
            >"$tmp/uri.diff"; then
        echo "Desktop.OpenUri under $host does not refuse as expected:" >&2
        cat "$tmp/uri.diff" "$tmp/uri.err" >&2
        uri_ok=0
        fail=1
    fi
done
[[ $uri_ok == 1 ]] && echo "Desktop.OpenUri refuses a main's address the same way in both hosts"

# --- Application with no display -------------------------------------------
#
# The members that ask the desktop (Inhibit, HasIcon, Icons, Theme,
# DecorationLayout, IconFolders, OnSecondInstance) exist in a `main` in both
# hosts and answer what the documentation promises for no display. The core
# used to have none of them: `Application.Inhibit(…)` was a TypeError.
nd_ok=1
for host in "$BINTANA_CORE" "$BINTANA"; do
    if ! "$host" tests/headless/projects/nodisplay >"$tmp/nd.out" 2>"$tmp/nd.err" ||
       ! diff -u tests/headless/projects/nodisplay/expected.txt "$tmp/nd.out" >"$tmp/nd.diff"; then
        echo "Application with no display under $host is not what it should be:" >&2
        cat "$tmp/nd.diff" "$tmp/nd.err" >&2
        nd_ok=0
        fail=1
    fi
done
[[ $nd_ok == 1 ]] && echo "Application answers the same with no display in both hosts"

# The graphical globals a `main` still has -- Dialog, Screen, Clipboard,
# Printer, Tray, Notification, Popover -- are objects whose members refuse with
# what they need and the host that has it, not `TypeError: not a function`.
# The fixture runs only in the core: the graphical host would open the dialogs.
gn_ok=1
if ! "$BINTANA_CORE" tests/headless/projects/guinames >"$tmp/gn.out" 2>"$tmp/gn.err" ||
   ! diff -u tests/headless/projects/guinames/expected.txt "$tmp/gn.out" >"$tmp/gn.diff"; then
    echo "a main asking for a graphical global is not told what it needs:" >&2
    cat "$tmp/gn.diff" "$tmp/gn.err" >&2
    gn_ok=0
    fail=1
fi
[[ $gn_ok == 1 ]] && echo "a main that asks for a graphical global is told what it needs"

# --- What the language does not have, named by check ------------------------
#
# Every name in Runtime.Replacements is reported with its replacement --
# including a call through it (`console.log`), which check used to miss
# because it looked the whole dotted name up. The same lines from both hosts.
ret_ok=1
for host in "$BINTANA_CORE" "$BINTANA"; do
    "$host" check tests/headless/projects/retired >"$tmp/ret.out" 2>&1
    if ! diff -u tests/headless/projects/retired/expected.txt "$tmp/ret.out" >"$tmp/ret.diff"; then
        echo "check under $host does not name what the language lacks:" >&2
        cat "$tmp/ret.diff" >&2
        ret_ok=0
        fail=1
    fi
done
[[ $ret_ok == 1 ]] && echo "check names what the language lacks, and what to write instead"

# --- What JavaScript takes in silence, named by check -------------------------
#
# A member declared twice in one class (the later wins and the earlier is never
# reached) and a script's top-level name a library in `uses` exports (the run
# stops at load: `cannot define variable`). Both cost an afternoon in the
# MCP work; the same lines from both hosts, the library's exports read by the
# console check as the IDE reads them.
clash_ok=1
for host in "$BINTANA_CORE" "$BINTANA"; do
    "$host" check tests/headless/projects/clash >"$tmp/clash.out" 2>&1
    if ! diff -u tests/headless/projects/clash/expected.txt "$tmp/clash.out" >"$tmp/clash.diff"; then
        echo "check under $host does not name a member declared twice or a library's name:" >&2
        cat "$tmp/clash.diff" >&2
        clash_ok=0
        fail=1
    fi
done
[[ $clash_ok == 1 ]] && echo "check names a member declared twice, and a script's name a library exports"

# --- What stops a program before its first line, named by check ---------------
#
# An `import` of a file that is not there, a `startup` nothing declares and a
# library in `uses` that is not installed: check answered 0 for the three, which
# is all a person with no IDE asks. And an event the control does not raise. The
# same lines from both hosts, and exit 1.
gone_ok=1
for host in "$BINTANA_CORE" "$BINTANA"; do
    for project in gone nolib; do
        "$host" check "tests/headless/projects/$project" >"$tmp/gone.out" 2>&1
        rc=$?
        if [[ $rc -ne 1 ]] ||
           ! diff -u "tests/headless/projects/$project/expected.txt" "$tmp/gone.out" >"$tmp/gone.diff"; then
            echo "check under $host does not name what $project is missing (exit $rc):" >&2
            cat "$tmp/gone.diff" >&2
            gone_ok=0
            fail=1
        fi
    done
done
[[ $gone_ok == 1 ]] && echo "check names a missing import, startup or library, and an event nothing raises"

# --- A method read as if it were a property, named by check -------------------
#
# `Printer.Names.length`, `Screen.Monitors[0]`, `for (… of Runtime.Globals)`:
# the member is there, so nothing else said a word, and the line held the
# function. The call, the method handed on, its `call` and a property are not
# reported. The same lines from both hosts.
mr_ok=1
for host in "$BINTANA_CORE" "$BINTANA"; do
    "$host" check tests/headless/projects/methodread >"$tmp/mr.out" 2>&1
    if ! diff -u tests/headless/projects/methodread/expected.txt "$tmp/mr.out" >"$tmp/mr.diff"; then
        echo "check under $host does not name a method read as a property:" >&2
        cat "$tmp/mr.diff" >&2
        mr_ok=0
        fail=1
    fi
done
[[ $mr_ok == 1 ]] && echo "check names a global's method read as a property, and nothing else"

# --- An enumerated value the run would not take, named by check ---------------
#
# A `.form` value outside `Widget.PropertyOptions`: a word the setter refuses
# (the form does not load), a number, the form's own `Cursor`, a value
# `Label.Alignment` refuses (it once made `Left` of it silently), and another case,
# which the setter takes and a save does not write -- each an error naming the
# spelling to write. A right value is not reported.
# The same lines from both hosts.
fe_ok=1
for host in "$BINTANA_CORE" "$BINTANA"; do
    "$host" check tests/headless/projects/formenums >"$tmp/fe.out" 2>&1
    rc=$?
    if [[ $rc != 1 ]] ||
       ! diff -u tests/headless/projects/formenums/expected.txt "$tmp/fe.out" >"$tmp/fe.diff"; then
        echo "check under $host does not name an enumerated value the run would not take (exit $rc):" >&2
        cat "$tmp/fe.diff" >&2
        fe_ok=0
        fail=1
    fi
done
[[ $fe_ok == 1 ]] && echo "check names a .form value that is not one of its property's values, as an error"

# --- A value of the wrong type, named by check ---------------------------------
#
# A `.form` value against the type its property declares (`Width -> number`):
# a word and the text of a number where a number goes, `true` for a width,
# `"false"` and `1` for a boolean (the run takes either by its truth), a number
# and `null` for text, a word and a list of numbers for a list of texts, `true`
# for a Decimal -- each an error saying what to write. Every shape a property
# declares passes: `Padding: 12`, a list of `Shortcut`s, `Ratio: 1.5`, a
# Decimal as its text. The same lines from both hosts.
ft_ok=1
for host in "$BINTANA_CORE" "$BINTANA"; do
    "$host" check tests/headless/projects/formtypes >"$tmp/ft.out" 2>&1
    rc=$?
    if [[ $rc != 1 ]] ||
       ! diff -u tests/headless/projects/formtypes/expected.txt "$tmp/ft.out" >"$tmp/ft.diff"; then
        echo "check under $host does not name a value of the wrong type (exit $rc):" >&2
        cat "$tmp/ft.diff" >&2
        ft_ok=0
        fail=1
    fi
done
[[ $ft_ok == 1 ]] && echo "check names a .form value of the wrong type for its property, as an error"

# --- A class the form cannot make, named by check ------------------------------
#
# A type nothing declares, a part among the controls and a control among the
# parts, a class its module keeps, a part's property, value, name or shape the
# loader refuses -- each an error, since the form does not load, and check said
# nothing of any. A property a component or the form has not got is a warning,
# as a control's is, and one it inherits is held to the runtime's values. A
# property a component declares, or only reads, is not reported. And a library
# with a native half may bring any class, so nothing is said of a type then.
# The same lines from both hosts.
fc_ok=1
for host in "$BINTANA_CORE" "$BINTANA"; do
    "$host" check tests/headless/projects/formclasses >"$tmp/fc.out" 2>&1
    rc=$?
    if [[ $rc != 1 ]] ||
       ! diff -u tests/headless/projects/formclasses/expected.txt "$tmp/fc.out" >"$tmp/fc.diff"; then
        echo "check under $host does not name what a form cannot make (exit $rc):" >&2
        cat "$tmp/fc.diff" >&2
        fc_ok=0
        fail=1
    fi
done
rm -rf "$tmp/fcnative"
cp -r tests/headless/projects/formclasses "$tmp/fcnative"
mkdir -p "$tmp/fcnative/lib/half"
: > "$tmp/fcnative/lib/half/half.so"
echo '{ "name": "half" }' > "$tmp/fcnative/lib/half/project.btp"
sed -i 's/"startup"/"uses": ["half"], "startup"/' "$tmp/fcnative/project.btp"
if ! BINTANA_LIB_PATH="$tmp/fcnative/lib" "$BINTANA_CORE" check "$tmp/fcnative" >"$tmp/fcn.out" 2>&1 &&
   grep -q "TmrTypo" "$tmp/fcn.out" && ! grep -qE "Labl|library in uses" "$tmp/fcn.out"; then :; else
    echo "check guesses at a type a native half may bring:" >&2
    cat "$tmp/fcn.out" >&2
    fc_ok=0
    fail=1
fi
[[ $fc_ok == 1 ]] && echo "check names a type, a part and a property a form cannot make, and guesses at none"

# --- A file that is not UTF-8, named by check -----------------------------------
#
# The run stops at the byte and names no file, and check read the text, where the
# byte is already U+FFFD, and said nothing. An error where the program does not
# load -- each case is run to hold that true -- and a warning where it does: in a
# comment, and a file in UTF-16 with its mark. U+FFFD written on purpose is a
# character. The files are made here, so that no editor "repairs" a fixture.
u8_ok=1
u8() {   # what, exit of check, exit of the run (0 or 1), the line check must say
    local what=$1 want=$2 runs=$3 say=$4 rc=0
    "$BINTANA_CORE" "$tmp/u8" >"$tmp/u8.run" 2>&1 || rc=1
    [[ $rc == "$runs" ]] || { echo "u8, $what: the run answered $rc" >&2; cat "$tmp/u8.run" >&2; u8_ok=0; fail=1; }
    for host in "$BINTANA_CORE" "$BINTANA"; do
        rc=0
        "$host" check "$tmp/u8" >"$tmp/u8.out" 2>&1 || rc=$?
        if [[ $rc != "$want" ]] || { [[ -n $say ]] && ! grep -qF "$say" "$tmp/u8.out"; } ||
           { [[ -z $say ]] && [[ -s $tmp/u8.out ]]; }; then
            echo "check under $host, $what (exit $rc):" >&2
            cat "$tmp/u8.out" >&2
            u8_ok=0
            fail=1
        fi
    done
}
u8_project() {
    mkdir -p "$tmp/u8"
    printf '{ "id": "io.github.getbintana.test.U8", "name": "%b",\n  "main": "main", "sources": ["U.js"] }\n' "$1" >"$tmp/u8/project.btp"
    printf 'function main() { Console.WriteLine("ran"); }\n%b\n' "$2" >"$tmp/u8/U.js"
}
u8_project u8 '// \xc3\xb1 \xef\xbf\xbd';         u8 "UTF-8" 0 0 ""
u8_project u8 '// \xc3\xb1\n/* a\xf1o */';        u8 "a comment" 0 0 "U.js:3: warning: the byte 0xF1 is not UTF-8, in a comment"
u8_project u8 'const s = "// a\xf1o";';           u8 "a string" 1 1 "U.js:2: error: the byte 0xF1 is not UTF-8: the program will not load"
u8_project u8 '/* \xf1 */ const s = `a\xf1o`;';   u8 "a template after a comment" 1 1 "U.js:2: error: the byte 0xF1"
u8_project 'a\xf1o' '';                           u8 "the manifest" 1 1 "project.btp:1: error: the byte 0xF1"
u8_project u8 ''
printf '\xff\xfe' >"$tmp/u8/U.js"
printf 'function main() { }' | sed 's/./&\n/g' | tr '\n' '\0' >>"$tmp/u8/U.js"
u8 "UTF-16" 0 0 "U.js:0: warning: the file has a UTF-16 or UTF-32 mark"
u8_project u8 ''
printf '{ "class": "F",\n  "properties": { "Text": "a\xf1o" } }\n' >"$tmp/u8/F.form"
echo 'export class F extends Form { }' >"$tmp/u8/F.js"
sed -i 's/"U.js"/"U.js", "F.js"/' "$tmp/u8/project.btp"
"$BINTANA_CORE" check "$tmp/u8" >"$tmp/u8.out" 2>&1
grep -qF "F.form:2: error: the byte 0xF1" "$tmp/u8.out" || {
    echo "check does not name a .form that is not UTF-8:" >&2; cat "$tmp/u8.out" >&2; u8_ok=0; fail=1; }
[[ $u8_ok == 1 ]] && echo "check names a file that is not UTF-8, an error where the program does not load"

# --- A control with no name, named by check ------------------------------------
#
# The runtime builds a nameless control, and nothing can reach it: no handler,
# no `this.<name>`, no row the IDE's tree can key. A warning, at the node's
# place in the file since there is no name to say -- one at the top, two inside
# a panel -- and a menu that needs no name is not one. Exit 0, and 1 under
# `--strict`. The same lines from both hosts.
fn_ok=1
for host in "$BINTANA_CORE" "$BINTANA"; do
    "$host" check tests/headless/projects/formnames >"$tmp/fn.out" 2>&1
    rc=$?
    "$host" check --strict tests/headless/projects/formnames >/dev/null 2>&1
    strict=$?
    diff -u tests/headless/projects/formnames/expected.txt "$tmp/fn.out" >"$tmp/fn.diff"
    same=$?
    if [[ $rc != 0 || $strict != 1 || $same != 0 ]]; then
        echo "check under $host does not name a nameless control (exit $rc, --strict $strict):" >&2
        cat "$tmp/fn.diff" >&2
        fn_ok=0
        fail=1
    fi
done
[[ $fn_ok == 1 ]] && echo "check names a control with no name, as a warning"

# --- A member that was renamed, named at run time -----------------------------
#
# The engine says `Text has no function Escape`; the error report reads the
# row in Runtime.Replacements and adds the new spelling -- for a global's
# member, for one of Object's, by the member alone for a toast's, and for one
# every plain object used to inherit, whatever the bag is called. A member
# nobody renamed gets the engine's sentence and nothing else.
ren_ok=1
for host in "$BINTANA_CORE" "$BINTANA"; do
    for pair in "global|Text.Escape is not part of this language: use Text.EscapeMarkup(text)" \
                "object|Object.keys is not part of this language: use Dictionary.Keys(bag)" \
                "instance|toast.Error is not part of this language: use AsError(), on the toast: Toast.New(text).AsError() (if it is a Toast)" \
                "prototype|bag.hasOwnProperty is not part of this language: use Dictionary.Has(bag, key)" \
                "path|File.Join is not part of this language: use Path.Join(...parts)" \
                "call|Exec(...) is not part of this language: use Exec.Run(argv, [options], [onLine], [onExit])"; do
        which=${pair%%|*} want=${pair#*|}
        "$host" tests/headless/projects/renamed "$which" >"$tmp/ren.out" 2>"$tmp/ren.err"
        if ! grep -qF -- "$want" "$tmp/ren.err"; then
            echo "$host: a renamed member ($which) is not named at run time:" >&2
            cat "$tmp/ren.err" >&2
            ren_ok=0
            fail=1
        fi
    done
    "$host" tests/headless/projects/renamed unknown >"$tmp/ren.out" 2>"$tmp/ren.err"
    if ! grep -qF "Text has no function Nonsense" "$tmp/ren.err" ||
       grep -qF "not part of this language" "$tmp/ren.err"; then
        echo "$host: a member nobody renamed got a hint, or lost the engine's sentence:" >&2
        cat "$tmp/ren.err" >&2
        ren_ok=0
        fail=1
    fi
done
[[ $ren_ok == 1 ]] && echo "a renamed member is named at run time in both hosts, and an unknown one is not"

# --- Fixtures whose whole answer is written down ------------------------------
#
# `menuscope`: a menu item is a name of its form, so assigning over one is the
# compiler's error in the check too, and a heading's item has a handler.
# `dead`: a handler of a form, a part or a menu item for an event it does not
# raise, and none of the methods the program calls.
# `objectkeys`: a key the object a property takes does not have, in the `.form`
# and in the code, of a control and of a library's component.
# `optionalimport`: an import of a library `uses` marks optional, installed or
# not, and of one it does not name.
said_ok=1
for host in "$BINTANA_CORE" "$BINTANA"; do
    for project in menuscope dead objectkeys optionalimport; do
        "$host" check "tests/headless/projects/$project" >"$tmp/said.out" 2>&1
        diff -u "tests/headless/projects/$project/expected.txt" "$tmp/said.out" >"$tmp/said.diff" &&
            continue
        echo "check under $host does not say of $project what it should:" >&2
        cat "$tmp/said.diff" >&2
        said_ok=0
        fail=1
    done
done
[[ $said_ok == 1 ]] && echo "check says what it should of the fixtures written down"

# --- Console through pipes ----------------------------------------------------
#
# The same program in both hosts, its stdin piped in and its two streams kept
# apart: a line, the rest as it came, the end as null, Write and print in the
# order written, Error on stderr with no prefix -- and, nothing being a
# terminal, no status line and no colour anywhere. The terminal half is in
# tests/widgets' `Console`, on a Terminal's pty.
con_ok=1
for host in "$BINTANA_CORE" "$BINTANA"; do
    if ! printf 'uno\nd\303\263s\r\ntres' |
           "$host" tests/headless/projects/console >"$tmp/con.out" 2>"$tmp/con.err" ||
       ! diff -u tests/headless/projects/console/expected-out.txt "$tmp/con.out" >"$tmp/con.diff" ||
       ! diff -u tests/headless/projects/console/expected-err.txt "$tmp/con.err" >>"$tmp/con.diff"; then
        echo "Console through pipes under $host is not what it should be:" >&2
        cat "$tmp/con.diff" "$tmp/con.err" >&2
        con_ok=0
        fail=1
    fi
done
[[ $con_ok == 1 ]] && echo "Console reads a pipe and writes both streams the same way in both hosts"

if command -v ldd >/dev/null; then
    if ldd "$BINTANA_CORE" | grep -Eiq 'libgtk|libgtksource|libvte'; then
        echo "the core host links a toolkit:" >&2
        ldd "$BINTANA_CORE" | grep -Ei 'libgtk|libgtksource|libvte' >&2
        fail=1
    else
        echo "the core host links no GTK, GtkSourceView or VTE"
    fi
fi

exit "$fail"
