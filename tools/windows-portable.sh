#!/usr/bin/env bash
#
# A portable Windows build: the tree somebody unzips and runs, DLLs and all.
#
#   tools/windows-portable.sh <build-dir> <destination> [liblanguage-prefix]
#
# Run from the repository root, inside an MSYS2 UCRT64 shell, after the build:
#
#   cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
#   cmake --build build -j
#   tools/windows-portable.sh build stage/bintana-0.4.2-windows-x86_64
#
# With a `<liblanguage-prefix>` (the prefix `tools/liblanguage.sh` makes), the
# tree also carries `liblanguage.dll`, the Spanish pack and their notices, so
# `Spell`, `SpellCheck` and `GrammarCheck` work out of the unzipped folder.
#
# The layout is the install prefix with GTK's runtime data under it, which is
# the layout GLib computes its own prefix from on Windows -- a DLL in
# `<prefix>/bin` means the prefix is `<prefix>` -- so schemas, icons, mime and
# GtkSourceView's language specs are found with no environment variable at all.
# `bin/bintana-ide.cmd` is the Windows spelling of the installed launcher.
#
# **Nothing here is verified on Windows by whoever edits it.** This repository
# develops on Linux, and the `windows` job in `.github/workflows/ci.yml` is the
# only Windows compiler it has: this script is that job's packaging step, and
# the zip it produces is what a person downloads to find out. Keep the steps
# small and the why next to them -- the log names a line, not a reason.
set -euo pipefail

build=${1:?usage: tools/windows-portable.sh <build-dir> <destination> [liblanguage-prefix]}
dest=${2:?usage: tools/windows-portable.sh <build-dir> <destination> [liblanguage-prefix]}
llprefix=
if [ $# -ge 3 ] && [ -n "${3:-}" ]; then
    llprefix=${3%/}
    [ -f "$llprefix/bin/liblanguage.dll" ] \
        || { echo "no $llprefix/bin/liblanguage.dll -- build it with tools/liblanguage.sh" >&2; exit 1; }
    [ -f "$llprefix/share/liblanguage/es.llpack" ] \
        || { echo "no $llprefix/share/liblanguage/es.llpack" >&2; exit 1; }
fi

# Where MSYS2 keeps the toolchain; the UCRT64 shell exports this, and every
# path the build links comes from under it.
ucrt=${MINGW_PREFIX:-/ucrt64}

command -v ldd >/dev/null \
    || { echo "no ldd: run this in an MSYS2 shell (the runtime ships it)" >&2; exit 1; }

rm -rf "$dest"
mkdir -p "$dest"
dest=$(cd "$dest" && pwd)

# --- 1. what the installer lays down -----------------------------------------
#
# The runtime, the IDE as the project directory it is, the shipped libraries,
# the examples and the reference.  --prefix instead of a configured one, so the
# tree is exactly what lands here.
cmake --install "$build" --prefix "$dest"

# liblanguage goes beside the hosts before the closure below is read, so ldd
# resolves the DLL the executables import from the same folder.
if [ -n "$llprefix" ]; then
    cp -f "$llprefix/bin/liblanguage.dll" "$dest/bin/"
fi

# The third-party DLLs below keep their own licences.  `cmake --install` lays
# down Bintana's and QuickJS's under share/licenses; this adds the MSYS2
# packages' texts beside them, because the zip and the setup are the artifacts
# that actually redistribute those binaries.
"$(dirname "$0")/windows-licenses.sh" "$dest"

# The Linux launcher is a shell script that resolves its own location; Windows
# gets a .cmd that does the same.
rm -f "$dest/bin/bintana-ide"

# `Exec` starts every child through this GUI-subsystem helper, which is what
# keeps a console tool from opening a window of its own.  A tree without it
# would still run, with the old flashing, so say it here instead.
[ -f "$dest/bin/bintana-exec.exe" ] \
    || { echo "no bin/bintana-exec.exe in the staged tree" >&2; exit 1; }

# --- 2. every DLL the executable links ---------------------------------------
#
# `ldd` is recursive, so one pass over the exe is its whole closure.  Only the
# ones that live under the MSYS2 prefix are copied: the system's own
# (kernel32, ntdll, ucrtbase) belong to Windows and shipping a copy of them is
# how a portable build breaks a machine.
copy_deps() {
    for file in "$@"; do
        [ -f "$file" ] || continue

        # A here-string and not a pipe: a `while` on the right of one runs in a
        # subshell, and a `cp` that failed in there would not stop anything --
        # an incomplete zip is the one failure this must not report as success.
        while read -r name arrow path rest; do
            [ "$arrow" = "=>" ] || continue
            case "$path" in
                "$ucrt"/*)
                    [ -e "$dest/bin/$(basename "$path")" ] || cp "$path" "$dest/bin/"
                    ;;
            esac
        done <<<"$(ldd "$file" 2>/dev/null || true)"
    done
}

copy_deps "$dest/bin/bintana.exe"
copy_deps "$dest/bin/bintana-gui.exe"
copy_deps "$dest/bin/bintana-drawing.dll"
# The media parts are what link GStreamer now -- neither host does -- so its
# DLLs arrive through them. A build without GStreamer has neither part.
for part in bintana-media.dll bintana-gui-media.dll; do
    [ -f "$dest/bin/$part" ] && copy_deps "$dest/bin/$part"
done
[ -f "$dest/bin/liblanguage.dll" ] && copy_deps "$dest/bin/liblanguage.dll"

# Vulkan, which `libgtk-4-1.dll` imports at load time -- GTK's Vulkan renderer
# is built in -- and Windows does not carry: the loader is the GPU driver's,
# the SDK's, or MSYS2's `vulkan-loader`, and a machine with none of the three
# never reaches `main` ("vulkan-1.dll was not found").  The closure above does
# not bring it: on a build machine that has one in `C:\Windows\System32` (the
# runners do) `ldd` resolves it there, and the copy keeps only what lives under
# the MSYS2 prefix.  So it is copied by name, and a tree without it is not built.
cp "$ucrt/bin/vulkan-1.dll" "$dest/bin/"

# GLib's spawn helpers, which no link names: on Windows a child with its output
# piped -- every `Exec` that reads what it printed, the IDE's Run among them --
# is started *through* `gspawn-win64-helper.exe` (from the GUI-subsystem host,
# `bintana-gui.exe`) or its `-console` twin (from `bintana.exe`). GLib
# looks for them beside its own DLL and then on the PATH, which is why an
# MSYS2 shell -- `/ucrt64/bin` on its PATH -- never misses them, and a machine
# that unzipped this tree answers `Exec failed: it could not be started`.
for helper in gspawn-win64-helper.exe gspawn-win64-helper-console.exe; do
    cp "$ucrt/bin/$helper" "$dest/bin/"
done

# --- 3. the data GTK opens at run time ---------------------------------------
#
# None of it is in the exe's link closure -- it is loaded by name, later, from
# paths GLib computes -- so ldd cannot see it and it is copied by hand.

# Schemas: GtkSettings is what the theme, the font and the decoration layout
# come from, and without a compiled schema set every read answers the default.
if [ -d "$ucrt/share/glib-2.0/schemas" ]; then
    mkdir -p "$dest/share/glib-2.0"
    cp -R "$ucrt/share/glib-2.0/schemas" "$dest/share/glib-2.0/"
    glib-compile-schemas "$dest/share/glib-2.0/schemas"
fi

# The gdk-pixbuf loaders, which are what draw an SVG icon or read a PNG.
#
# **The cache holds absolute paths**, and on the machine that downloads the zip
# the absolute path is nobody's.  So the loaders go into `bin` -- beside the
# executable, which is the first place Windows looks a bare DLL name -- and the
# cache is written with bare names to match.  `gdk-pixbuf` finds the *cache*
# itself through GLib's prefix rule, the same one the icons use.
for dir in "$ucrt"/lib/gdk-pixbuf-2.0/*/loaders; do
    [ -d "$dir" ] || continue
    ver=$(basename "$(dirname "$dir")")
    out="$dest/lib/gdk-pixbuf-2.0/$ver"

    mkdir -p "$out"
    cp -f "$dir"/*.dll "$dest/bin/" 2>/dev/null || true

    # And their own closure: a loader is opened by name, later, so `ldd` on the
    # exe never saw it -- the SVG one is where `librsvg-2-2.dll` comes from.
    copy_deps "$dir"/*.dll

    # Only the loaders, and only by their bare names: the query tool loads each
    # one to ask what it can read, and every other DLL in `bin` is not a loader.
    shopt -s nullglob
    set -- "$dest/bin"/libpixbufloader-*.dll
    shopt -u nullglob

    if [ $# -gt 0 ] && command -v gdk-pixbuf-query-loaders >/dev/null; then
        (cd "$dest/bin" && gdk-pixbuf-query-loaders "${@##*/}") > "$out/loaders.cache" \
            || true
        # Whatever the tool wrote, the file names it wrote are what the cache
        # may keep: a path is not portable, a name is.
        sed -i 's|"[^"]*[\\/]\([^"\\/]*\.dll\)"|"\1"|g' "$out/loaders.cache" \
            2>/dev/null || true
    fi
done

# GIO's modules: proxy resolution, TLS, the things a URI scheme reaches.
if [ -d "$ucrt/lib/gio/modules" ]; then
    mkdir -p "$dest/lib/gio/modules"
    cp -f "$ucrt"/lib/gio/modules/*.dll "$dest/lib/gio/modules/" 2>/dev/null || true
    cp -f "$ucrt/lib/gio/modules/giomodule.cache" "$dest/lib/gio/modules/" 2>/dev/null || true
    copy_deps "$ucrt"/lib/gio/modules/*.dll
fi

# GStreamer's plugins, and the scanner that reads them.
#
# The media parts link gstreamer-1.0, so `ldd` on them already brought it; the
# plugins are opened by name later, like the pixbuf loaders, and without them
# `Video` builds a pipeline that has no sink. `libgstgtk4.dll` is
# `gtk4paintablesink`, from gst-plugins-rs -- the difference between
# `Video.Available` being true and a video that only has sound.
if [ -d "$ucrt/lib/gstreamer-1.0" ]; then
    mkdir -p "$dest/lib/gstreamer-1.0"
    cp -f "$ucrt"/lib/gstreamer-1.0/*.dll "$dest/lib/gstreamer-1.0/" 2>/dev/null || true
    copy_deps "$ucrt"/lib/gstreamer-1.0/*.dll
fi

# The scanner is what turns a plugin DLL into a registry entry. It lives in
# `libexec` beside the plugins' prefix, and its own DLL closure is in `bin`
# with everything else -- the copy_deps call is what puts it there.
scanner="$ucrt/libexec/gstreamer-1.0/gst-plugin-scanner.exe"
if [ -f "$scanner" ]; then
    mkdir -p "$dest/libexec/gstreamer-1.0"
    cp "$scanner" "$dest/libexec/gstreamer-1.0/"
    copy_deps "$scanner"
fi

# GStreamer opens its data (presets, the encoding profiles) from the same
# prefix rule; a tree without it still plays, and says less when it fails.
if [ -d "$ucrt/share/gstreamer-1.0" ]; then
    cp -R "$ucrt/share/gstreamer-1.0" "$dest/share/"
fi

# Poppler's data: the CMaps, the name-to-Unicode tables and the substitution
# files. `libpoppler-glib` is in the executable's link closure and arrives
# through ldd; the data it opens by name does not, and a PDF that needs a
# CMap fails with no hint that the DLL is fine.
if [ -d "$ucrt/share/poppler" ]; then
    cp -R "$ucrt/share/poppler" "$dest/share/"
fi

# GTK's own input-method modules, where the package has them.
for dir in "$ucrt"/lib/gtk-4.0/*/immodules; do
    [ -d "$dir" ] || continue
    at="$dest/lib/gtk-4.0/$(basename "$(dirname "$dir")")/immodules"
    mkdir -p "$at"
    cp -f "$dir"/*.dll "$at/" 2>/dev/null || true
    copy_deps "$dir"/*.dll
done

# The icon themes.  Adwaita is what GTK falls back to and hicolor is the
# mandatory last resort -- the IDE's own drawings resolve through those two.
# **And AdwaitaLegacy**, which Adwaita's `index.theme` inherits first: the
# full-colour icons Adwaita moved out of itself (`document-new`,
# `document-save`, `media-playback-start`...) live there now, and a tree
# without it draws the IDE's toolbar as blank buttons. A Linux desktop has it
# from the distribution, which is why only Windows ever showed it missing.
for theme in Adwaita AdwaitaLegacy hicolor; do
    [ -d "$ucrt/share/icons/$theme" ] || continue
    mkdir -p "$dest/share/icons"
    cp -R "$ucrt/share/icons/$theme" "$dest/share/icons/"
    gtk-update-icon-cache -q -t -f "$dest/share/icons/$theme" 2>/dev/null || true
done

# GtkSourceView's language specs, styles and fonts: without them a SourceEditor
# is a plain text view that still edits, and every completion has no language.
for dir in "$ucrt/share/gtksourceview-5" "$ucrt/lib/gtksourceview-5"; do
    if [ -d "$dir" ]; then
        at="$dest/$(basename "$(dirname "$dir")")/$(basename "$dir")"
        mkdir -p "$(dirname "$at")"
        cp -R "$dir" "$at"
        copy_deps "$at"/*.dll
    fi
done

# The shared MIME database: content types for `File.Info` and the choosers.
if [ -d "$ucrt/share/mime" ]; then
    cp -R "$ucrt/share/mime" "$dest/share/"
fi

# The IANA time zone database, which `Zone` reads (bta_zone.c): Windows has no
# copy of its own -- GLib takes only the registry's names there, and the ICU in
# System32 carries tzdata 2022g, frozen. `<prefix>/share/zoneinfo` is where
# `Zone.Directory` looks on Windows. Without `posix/` and `right/` (copies of
# the same zones, and leap-second variants nothing here reads): 0.9 MB instead
# of 2.6. A tree without it still runs; every `Zone` member but `Local`,
# `Directory` and `Version` refuses, saying the database is missing.
if [ -d "$ucrt/share/zoneinfo" ]; then
    mkdir -p "$dest/share/zoneinfo"
    (cd "$ucrt/share/zoneinfo" && tar cf - --exclude=./posix --exclude=./right .) \
        | (cd "$dest/share/zoneinfo" && tar xf -)
else
    echo "warning: no $ucrt/share/zoneinfo -- install mingw-w64-ucrt-x86_64-tzdata; Zone will have no database" >&2
fi

# GLib's, GTK's and GtkSourceView's own words, every language: Windows has no
# glibc, so the weekdays and months `Locale.Date` writes come from glib20, and
# GTK's (an entry's menu, the calendar, the choosers) from gtk40 -- without
# them a Spanish desktop gets `Monday` and `Copy`. Only these three domains:
# `share/locale` in MSYS2 is every package's. About 21 MB, 7 MB compressed.
# lib/package/Nsis.js copies the same files.
if [ -d "$ucrt/share/locale" ]; then
    for mo in "$ucrt"/share/locale/*/LC_MESSAGES/glib20.mo \
              "$ucrt"/share/locale/*/LC_MESSAGES/gtk40.mo \
              "$ucrt"/share/locale/*/LC_MESSAGES/gtksourceview-5.mo; do
        [ -f "$mo" ] || continue
        rel=${mo#"$ucrt"/}
        mkdir -p "$dest/$(dirname "$rel")"
        cp "$mo" "$dest/$rel"
    done
else
    echo "warning: no $ucrt/share/locale -- GLib and GTK will speak English" >&2
fi

# The font GTK draws with on Windows, which has no Cantarell: the setting the
# GTK project's own Windows notes name.
mkdir -p "$dest/etc/gtk-4.0"
printf '[Settings]\ngtk-font-name=Segoe UI 9\n' > "$dest/etc/gtk-4.0/settings.ini"

# The Spanish pack and notices, when the build was linked with the liblanguage
# `tools/liblanguage.sh` produces. The runtime looks beside `bin/` for
# `share/liblanguage`.
if [ -n "$llprefix" ]; then
    mkdir -p "$dest/share/liblanguage" "$dest/share/licenses/bintana"
    cp -f "$llprefix/share/liblanguage/es.llpack" "$dest/share/liblanguage/"
    cp -R "$llprefix/share/licenses/bintana/liblanguage" "$dest/share/licenses/bintana/"
fi

# --- 4. the launcher ---------------------------------------------------------
#
# The Windows spelling of `bintana-ide`: the IDE is the project directory beside
# this binary, resolved from the script's own location so the tree can be
# unzipped anywhere.  Nothing here has to name the window -- the runtime takes
# the class from the project's own id -- so this only starts the right project
# and hands the arguments over.
#
# **`start ""`, so the launcher does not wait.**  A double-clicked `.cmd` is run
# by a `cmd.exe` that stays for as long as its child does, which is a console
# window behind the IDE -- the one the graphical host exists not to open.  The
# empty pair is its title, which a quoted program would otherwise be taken for.
cat > "$dest/bin/bintana-ide.cmd" <<'EOF'
@echo off
rem The IDE, from wherever this tree was unzipped to.
setlocal
set "HERE=%~dp0"
start "" "%HERE%bintana-gui.exe" "%HERE%..\share\bintana\ide" %*
EOF

# --- what it came to ---------------------------------------------------------
echo "windows-portable: $dest"
echo "  $(find "$dest" -type f | wc -l) files, $(du -sh "$dest" | cut -f1)"
