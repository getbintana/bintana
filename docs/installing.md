# Installing Bintana

Everything here is the same on any Linux with GTK 4.10 or newer; Fedora and
Debian/Ubuntu are written out because those are the two the suite is run on.
Windows is distributed as the portable zip and the per-user setup described
under [A downloadable build](#a-downloadable-build). There is nothing to
download for macOS: CI builds the runtime there and runs its checks with no
window, and the rest is [plans/macos-plan.md](plans/macos-plan.md).

## What it needs

| | |
|---|---|
| **GTK 4.10+** | the toolkit, with headers. `GtkAlertDialog` (the error dialog) and `GtkFileDialog` (every chooser) are the floor — Debian 13 and Ubuntu 24.04 and newer; Debian 12 (4.8) and Ubuntu 22.04 (4.6) are too old |
| **GtkSourceView 5** | the source editor, with headers |
| **GLib, GIO, GModule** | come with GTK. GModule is the plugin loader, `gio-unix-2.0` is `Exec`'s third stream |
| **a C11 compiler** | gcc or clang |
| **CMake 3.16+** and **pkg-config** | the build |
| **QuickJS** | **not a dependency to install**: quickjs-ng v0.19.0, plus the patches of ours, is vendored in `vendor/quickjs` as a git submodule ([docs/agents/quickjs.md](agents/quickjs.md#the-patches-in-vendor)) |

The optional dependencies are listed below, and CMake prints what it found
either way. Without each the runtime builds and the thing itself says which
package is missing when it is called.

### Fedora

```sh
sudo dnf install gcc make cmake pkgconf-pkg-config gtk4-devel gtksourceview5-devel
```

### Debian / Ubuntu

```sh
sudo apt install build-essential cmake pkg-config libgtk-4-dev libgtksourceview-5-dev
```

## Build

QuickJS lives in a submodule, so the clone has to bring it along -- and a
checkout that did not says so at the configure step, naming the one command
that fixes it:

```sh
git clone --recurse-submodules https://github.com/getbintana/bintana.git
# or, in a clone that is already there:
git submodule update --init

# GitHub's "Download ZIP" does not carry vendor/quickjs: use a clone, or a
# source archive that includes the submodule.
cmake -S . -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build -j"$(nproc)"
```

**Name the type.** With none, `CMakeLists.txt` builds `Debug` -- `-O0`, which is
what a checkout being debugged wants, and about three times slower (measured
with `tests/bench.sh`). `RelWithDebInfo` is the one for a build to *run*.

That is the whole build. QuickJS is compiled from `vendor/`, `runtime/js/rad.js`
is embedded into the binary, and `.js`/`.form` files are read at run time — so
editing anything under `examples/`, `ide/`, `lib/` or `tests/` needs no rebuild.

```sh
./build/bintana examples/hello        # any project, straight from the tree
./build/bintana examples/i18n         # layout under translation
LANGUAGE=es ./build/bintana ide examples/hello   # the IDE in Spanish
```

`./build/bintana` finds the shipped libraries (`lib/charts`, `lib/check`,
`lib/dialog`, `lib/markdown`, `lib/media`, `lib/package`, `lib/qr`, `lib/report`,
`lib/xlsx`) one hop from its own binary, so nothing has to be installed to run
an example or the IDE from the source tree.

## Install

```sh
cmake -S . -B build -DCMAKE_INSTALL_PREFIX=/usr/local -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build -j
sudo cmake --install build          # or: sudo make -C build install
```

**Name the build type when the binary is for running and not for working on
the runtime.** With none, `CMakeLists.txt` builds `Debug` -- `-O0`, which is
what a checkout being debugged wants -- and the interpreter is then two to three
times slower: a tight integer loop measured 2520 ms there and 620 ms under
`RelWithDebInfo`, which keeps the symbols a Sysprof capture reads. The tarball,
the Windows zip and the Flatpak are all built optimised.

`/usr/local` on both distributions, for one reason: both pkg-configs search it,
so a plugin later runs `pkg-config --cflags bintana` with no special path.

**Fedora is the one worth knowing about, because the obvious way to ask lies.**
`pkg-config --variable pc_path pkg-config` answers `/usr/lib64/pkgconfig:
/usr/share/pkgconfig` and hides the truth: `/usr/bin/pkg-config` is a wrapper
that sets `PKG_CONFIG_LIBDIR` to `/usr/local/lib64/pkgconfig:/usr/local/share/
pkgconfig:/usr/lib64/pkgconfig:/usr/share/pkgconfig` before exec'ing pkgconf,
and a set `PKG_CONFIG_LIBDIR` replaces the compiled-in default rather than
adding to it. So the variable reports pkgconf's own default, and the question
that has a true answer is `pkg-config --cflags bintana` itself. Debian's
pkg-config searches `/usr/local` too, with no wrapper involved.

Any other prefix works as well; then `PKG_CONFIG_PATH` is what tells pkg-config
where the file went -- `<prefix>/lib*/pkgconfig` -- and for a user-level install
that is the whole cost of not using root:

```sh
cmake -S . -B build -DCMAKE_INSTALL_PREFIX=$HOME/.local
cmake --build build -j && cmake --install build
PKG_CONFIG_PATH=$HOME/.local/lib64/pkgconfig cmake -S some-plugin -B some-plugin/build
```

**And not installing is also an answer.** The build tree carries a
`bintana.pc` of its own, under `<build>/pkgconfig`, that describes *this source
tree* -- so a plugin can be built against a checkout with nothing installed:

```sh
PKG_CONFIG_PATH=<bintana>/build/pkgconfig cmake -S some-plugin -B some-plugin/build
```

| lands | what it is |
|---|---|
| `<prefix>/bin/bintana` | the core runtime: `--version`, `check`, a project's `main` and tests, and dispatch of `startup` |
| `<prefix>/bin/bintana-gui` | the graphical host: windows, widgets, `forms.js` |
| `<prefix>/bin/bintana-ide` | a one-line launcher for the IDE, under a name a menu entry can carry |
| `<prefix>/<libdir>/bintana/bintana-drawing.so` | the core's drawing part (cairo, Pango, GdkPixbuf), loaded the first time a `main` draws; `<libdir>` is `CMAKE_INSTALL_LIBDIR` (`lib64`, `lib/x86_64-linux-gnu`, ...), and both hosts look for their parts there and nowhere else, by the hop from `bin` CMake works out |
| `<prefix>/<libdir>/bintana/bintana-media.so` | the core's media part: GStreamer, for `Media` and `AudioPlayer` in a `main`, loaded on the first touch of either. Built only when CMake found GStreamer |
| `<prefix>/<libdir>/bintana/bintana-gui-media.so` | the graphical host's media part: the same with `Video`, loaded at start when it is there. **Neither host links GStreamer**: without the two parts `Video`, `AudioPlayer` and `Media` still exist, `Available` is false and playing says the part is not installed -- so a packager may put both in a package of their own, and an application that plays nothing can be shipped without them, GStreamer and its plugins |
| `<prefix>/share/bintana/ide/` | the IDE as the project directory it is |
| `<prefix>/share/bintana/examples/` | the examples, to open and copy |
| `<prefix>/share/bintana/lib/` | the shipped libraries, `check` among them |
| `<prefix>/share/bintana/tools/check/` | the console project behind `bintana check` |
| `<prefix>/share/bintana/check/` | what `bintana check` knows of classes it cannot build: `widgets.json` and `WidgetMeta.js`, and `api.json` for the globals' members |
| `<prefix>/share/bintana/tools/apps/` | the console project behind `bintana apps`, which lists and removes the user's own entries |
| `<prefix>/include/bintana/bta_plugin.h` | the only header a native plugin compiles against |
| `<prefix>/lib*/pkgconfig/bintana.pc` | what points a compiler at that header |
| `<prefix>/share/applications/` + `share/icons/` | the menu entry and its icon |
| `<prefix>/share/mime/packages/bintana.xml` | `application/x-bintana-project`, the type of a `project.btp` |
| `<prefix>/share/icons/hicolor/scalable/mimetypes/` | the type's icon, under the same drawing as the IDE |
| `<prefix>/share/doc/bintana/` | the README, the CHANGELOG and the notices: this tree's `LICENSE`, `LICENSE-QuickJS` for the embedded engine, `THIRD-PARTY-NOTICES.md`. Not `docs/`, which is for working on the runtime; the reference is the `bintana-docs` package |
| `<prefix>/share/licenses/bintana/` | the same notices in the place a package keeps them -- and, in the Windows tree, `msys2/` with the license of every bundled MSYS2 package and `THIRD-PARTY-NOTICES.md` saying what that means |

A packager who installs somewhere else stages it first, which needs no second
configure — the two paths that resolve from the binary are relative hops:

```sh
sudo env DESTDIR=/tmp/pkg cmake --install build
```

The installed examples are read-only like everything under a prefix; copy one
somewhere writable before opening it in the IDE to edit.

```sh
bintana-ide                              # the IDE, from the menu or a shell
bintana-ide ~/my-project                 # ...opening a project
bintana-ide ~/my-project/project.btp     # ...the way a double click hands it over
bintana /usr/local/share/bintana/examples/hello
bintana check ~/my-project                # what the IDE's Project -> Check finds
bintana check --strict ~/my-project       # ...with warnings failing the run too
bintana check --fix ~/my-project          # apply the unambiguous Label.For fixes
bintana --version                        # the runtime's own release
bintana --parts                          # which parts (drawing, media) are installed, or why not
```

A `project.btp` has its own type, declared by `share/mime/packages/bintana.xml`
and claimed by the IDE's menu entry. A package's post-install has to refresh
the databases (`update-mime-database` and `update-desktop-database`); the
default handler is still the desktop's choice, and this makes the IDE this
user's:

```sh
xdg-mime default bintana-ide.desktop application/x-bintana-project
```

**Two binaries, two roles.** `bintana` is the core and never loads GTK: it
answers `--version` and `check`, runs a `main`, and execs `bintana-gui` for a
project that declares `startup`. `bintana-gui` is the only one that opens a
window. `bintana-ide` starts the graphical host on the IDE project. **The
optional libraries a console program uses -- sqlite, unixODBC, libsoup, GnuTLS,
libsecret -- are linked by both binaries when CMake finds them**, so a `main`
that calls `Http` or `Database.Sqlite` answers the same under either; a missing
one is the same sentence in both, naming the package. GTK, GtkSourceView, VTE
and poppler stay the graphical host's. **GStreamer is neither binary's**: it is
linked by the media parts, `bintana-media` for the core and `bintana-gui-media`
for the graphical host, so a `main` decodes and converts as a window plays, and
an installation without the parts still runs.

`bintana check` is the same project pass the IDE runs, from a shell: it reads
the project and opens no window, so a CI job or a git hook can ask it. The exit
status is 1 for an error, or for a warning under `--strict`, and 0 otherwise;
`--json` gives one `{"Event":"Finding",…}` line per finding and a final
`{"Event":"Done",…}`. `--fix` applies the one repair that needs no prose -- a
caption immediately above a field, with no `For` -- and then reports what is
left. It finds `share/bintana/tools/check` and its library one hop from the
installed binary, so a staged or relocated prefix needs nothing.

`bintana --version` is the runtime's release, which is also `Runtime.Version`
in a program and the `Version` of `bintana.pc`; an *application's* version is
`Application.Version`, out of its own `project.btp`.

**Per-user is the other half**, and it is not this install at all: a project can
put *itself* in the user's menu from the IDE — *Project → Install as user
application…* — which writes one `.desktop` file under
`~/.local/share/applications` pointing at the runtime and the project. No root,
no prefix, and nothing here (`Desktop.Entries` is the runtime's own door to
those files, in [`llm/library.md`](https://github.com/getbintana/bintana-docs/blob/main/docs/llm/library.md#desktopentries); the IDE's
half is in [`ide.md`](https://github.com/getbintana/bintana-docs/blob/main/docs/ide.md#installing-it-in-the-menu)).

**And they are listed and removed from the same two places.** *Project →
Installed applications…* in the IDE, and `bintana apps` from a terminal, walk
the entries that say which project they point at: `bintana apps` lists them,
`bintana apps files <id>` says what one installed, and `bintana apps remove
<id>…` takes them out of the menu (the IDE asks first; a command is the
answer). Neither lists nor touches an entry a packager exported, the project's
files, or anything under the prefix.

`./tests/install.sh` does all of the above into a staging prefix under `/tmp`
and starts the *installed* IDE through the installed launcher on a display of
its own — so *would an install work* has an answer that installs nothing.

### A downloadable build

The `package` job in the CI produces exactly that tree as one file —
`bintana-<version>-linux-<arch>.tar.gz` — and every push keeps it as an
artifact of the run; a tag also attaches it to the release. A `.sha256` beside
each download is attached too (`sha256sum -c bintana-<version>-linux-<arch>.tar.gz.sha256`). The `windows-package` job
does the same for Windows, as a `.zip` with the GTK runtime data
(`tools/windows-portable.sh`), and that one **is verified on Windows 11**
(2026-11-11): the staged tree runs with only `System32` on `PATH`, and the setup
below was installed, launched and uninstalled from it. The same job builds
`bintana-<version>-windows-<arch>-setup.exe` -- the IDE as a per-user installer,
compiled by the staged tree out of its own metainfo (`tools/pack.sh --nsis`) --
which a tag attaches to the release beside the zip. The setup carries the same
optional data as the zip: GStreamer's plugins and scanner, poppler's CMaps and
the bundled NSIS. **Both Windows artifacts carry the licences of the binaries
they bundle** under `share/licenses/bintana`: see
[THIRD-PARTY-NOTICES.md](../THIRD-PARTY-NOTICES.md) before redistributing one.
A setup that never arrives is the installer step's warning in
the log, not a failed job: the zip is the established artifact, and the
toolchain around the installer (a download, the runner's own NSIS) is outside
this repository.

For developing Bintana itself on Windows, `getbintana/windows` publishes
`bintana-build-<version>-windows-x86_64.zip` beside the application setups: an
MSYS2 UCRT64 tree with GCC, the headers and the tools
([`windows/ci/`](../windows/ci/README.md#the-build-environment)).

It is the install prefix, so it is extracted anywhere and runs without
installing:

```sh
tar xzf bintana-0.4.2-linux-x86_64.tar.gz
./bin/bintana-ide                    # the IDE
./bin/bintana share/bintana/examples/hello
```

**The IDE is in there because the IDE is data.** The runtime, the `ide/`
project directory, the shipped libraries and the examples all resolve from the
binary by *relative* hops — and the
reference pages `F1` reads are a package of their own,
[`bintana-docs`](https://github.com/getbintana/bintana-docs), which is why
moving the tree after the fact changes nothing. On Windows the same is true and
the launcher is `bin\bintana-ide.cmd` — the IDE, from wherever the zip was
unzipped to. Beside `bintana.exe` is **`bintana-gui.exe`**, the graphical host,
built with the header that tells Windows not to open a console: an installer's
shortcuts start that one, and `bintana.exe` stays the console core for a
terminal, where what a program prints is wanted. **`bintana-exec.exe`** is the
helper `Exec` starts a child through; it is a GUI process that passes
`CREATE_NO_WINDOW`, so a console tool an application runs (`git`, a compiler)
has no window of its own. Both wear **the system's own
title bar**: GTK4 draws its
own on Windows unless `GTK_CSD` is `0`, so the runtime sets that when it is
unset (`GTK_CSD=1` still asks for GTK's). What Windows needs that Linux does not is GTK's runtime data
alongside: schemas, the icon themes, the gdk-pixbuf loaders and GtkSourceView's
language specs, which the packaging script copies and arranges the way GLib's
own prefix rule expects to find them.

Three things the **Linux tarball** deliberately does not do: it does not bundle
GTK (the machine needs GTK 4.10+ and GtkSourceView 5), it is built on
`ubuntu-24.04` and so wants a glibc at least as new (2.39 -- Fedora 40, Debian
13, Ubuntu 24.04), and it is built **without most of the optional dependencies**
(`sqlite3`, unixODBC, `libsoup`, GStreamer, VTE, `libxml2`, `libsecret`, GnuTLS,
PoDoFo, poppler) so that none of them becomes a shared library the downloader
has to have. **Spell is the exception**: the tarball carries liblanguage 0.6.0
with PCRE2 linked into it and the Spanish pack under `share/liblanguage`, so
`Spell`, `SpellCheck` and `GrammarCheck` work after unpacking. The Windows zip
makes the opposite trade: it carries those libraries and their licences, and
does not yet bundle liblanguage (its 0.6.0 release tag has no Windows port).

### The compiler inside the Windows build

The Windows zip carries its own NSIS under `share/bintana/tools/nsis` -- the
subset of the official distribution `makensis.exe` needs beside itself
(`Bin` with the real compiler, `Include`, `Contrib` with the Modern UI, the
stubs, `COPYING`) -- so *Project → Windows installer…* builds a setup without anything installed: the tree's
compiler first, a `makensis` on the PATH after it. The CI stages that directory
from the official `nsis-3.12.zip`; a hand-staged tree without it still builds,
against a separately installed NSIS.

NSIS is zlib/libpng licensed and redistributes freely, which is what makes
shipping it possible: the bundle keeps its `COPYING`, and a compiler that is
not there is a sentence naming both roads rather than a failure.
The features that need one say which package is missing, the same way a build
without them always does. A distribution package makes the opposite trade, and
that is the packager's to make.

## Flatpak

The other way to ship an application: a package that brings its runtime, with
the project inside it. `tools/pack.sh` turns a project into the files a package
is built from, and `flatpak-builder` builds them.

```sh
tools/pack.sh ~/my-project /tmp/my-app       # the metainfo, the .desktop,
                                             # the icon and <id>.json
flatpak-builder --user --install \
    --install-deps-from=flathub /tmp/my-app/build /tmp/my-app/<id>.json
flatpak run <id>
```

Three host-side tools nothing declares, and each failure lands after minutes
of compiling: `elfutils` is flatpak-builder's own stripper (`eu-strip`,
`eu-elfcompress`); `ostree` is what `tools/flatpak-build.sh` initializes the
repository with, because the target may be a checkout of the published branch
and flatpak-builder will not make one in a directory that already has anything
in it; and `librsvg2-common` is the host's gdk-pixbuf SVG loader, which
`appstreamcli compose` rasterizes a scalable icon through -- without it the
compose dies with `file-read-error`, naming no file. A Fedora desktop carries
all three, which is why a local build does not meet any of them.

It needs the shared BaseApp, which is where the runtime comes from -- the same
one every Bintana application is built on, so nothing here rebuilds GTK or the
interpreter:

```sh
flatpak install --user flathub org.gnome.Platform//50 org.gnome.Sdk//50
# ...and the BaseApp from the repository it is published in. **That repository
# is not signed yet**, so the command tells Flatpak not to verify its summary;
# when the project key exists, a `.flatpakrepo` file replaces this line.
flatpak remote-add --if-not-exists --no-gpg-verify bintana \
    https://getbintana.github.io/flatpak/
flatpak install --user bintana io.github.getbintana.BaseApp//0.4
```

The project must declare an `id`, have an `icons/` drawing and carry a
`<id>.metainfo.xml` -- *Project → Application info…* in the IDE writes one. What
each file has to say, and what the packaging step refuses, is
[`lib/package`](https://github.com/getbintana/bintana-docs/blob/main/docs/llm/package.md); the Flatpak manifest is JSON and the output
directory is a build context, so it can be copied to a build machine and built
there.

**The BaseApp is a build dependency and not a runtime one.** Its files are
copied into each application when it is built -- that is what makes one runtime
on disk serve every app -- so a change to the runtime means rebuilding and
republishing every application, in one run. `tools/flatpak-build.sh` is that
run: with no application named it builds the BaseApp and every application in
the registry, and naming some builds those. `tools/flatpak-plan` is what decides
which ones -- from the registry and from `builds.json`, and not from a list in
the CI, so adding an application is adding a directory:
[`flatpak/ci/`](../flatpak/ci/README.md) is the registry's format, the workflow
that runs both, and the repository it publishes to.

**Windows installers have the same registry's twin.**
[`windows/ci/`](../windows/ci/README.md) takes the same `app.json` and builds
each application's setup (`tools/pack.sh --nsis`) on a Windows runner, out of
the portable tree, installs it silently, runs it, and attaches it to a release
`<app>-<version>` of its own repository.

**Building locally wants a flatpak that works.** flatpak 1.18.0 to 1.18.2 have a
[regression](https://github.com/flatpak/flatpak/issues/6818) that makes
`build-init --base` fail with `lsetxattr(security.selinux): Operation not
supported`; it is fixed in 1.18.3, and it is not SELinux -- the call fails in
permissive mode too. The CI runs Ubuntu 24.04, whose flatpak is older than the
regression.

## Uninstall

```sh
sudo cmake --build build --target uninstall     # or: sudo make -C build uninstall
```

**CMake has no uninstall, so the manifest is what one is made of.**
`cmake --install` writes every path it installed to `build/install_manifest.txt`,
and the target removes exactly those — and then the directories among them that
are **empty**, so `/usr/share/bintana` goes once the last form is out of it,
while `/usr/bin`, `/usr/lib64/pkgconfig` and `/usr/share/applications` stay
whether or not they happen to be empty.

A `--prefix` used at install time is baked into the manifest; a `DESTDIR` is
not, and the target applies `$DESTDIR` the same way the install did:

```sh
sudo env DESTDIR=/tmp/pkg cmake --build build --target uninstall
```

Two things it deliberately does not do.  It does not `rm -rf` a prefix: that is
right for a private one (`/tmp/stage`, `~/.local`) and wrong for `/usr`, where
the prefix is shared — for a private prefix, deleting the tree is simply another
answer.  And it does not touch what a **program** wrote while it ran: the
settings and recovery files under `~/.config/<id>`, the data under `~/.local/share/<id>`, and any project
the IDE created. Those were never the install's, and they are the user's to
decide about.

A later `cmake --install` overwrites the manifest — it always describes the last
install, which is the one the target undoes. A native plugin installs a
directory of its own and is uninstalled by removing it; the reference CMake
project in [plugins.md](plugins.md#building-one) says where that is.

## The optional dependencies

| what it turns on | Fedora | Debian / Ubuntu | without it |
|---|---|---|---|
| `Database.Sqlite(path)` | `sqlite-devel` | `libsqlite3-dev` | the class is there and says which package is missing when called |
| `Database.Odbc(connection)` | `unixODBC-devel` | `unixodbc-dev` | the name is there and says which package is missing when called. The runtime links the driver **manager** only: the drivers (`sqliteodbc`, `postgresql-odbc`, `mariadb-connector-odbc`, Microsoft's `msodbcsql18` …) are the machine's, installed and configured with `odbcinst` like any other ODBC program's. On Windows the manager is `odbc32`, part of the system, so `Database.Odbc` is always built there. On macOS, Homebrew's `unixodbc` -- iODBC is not supported |
| `Spell`, `Editor.SpellCheck`, `Editor.GrammarCheck` (words, sentences and their wavy underlines) | [liblanguage](https://github.com/liblanguage/liblanguage) 0.6 or newer, built from source: no distribution packages it yet; plus the languages, below. **The downloadable Linux tarball already carries it with the Spanish pack** | the same | `Spell` exists, `Available` is `false`, nothing is wrong with any text, the editors underline nothing, and assigning `Language` says what is missing. It is in the console host and in a `Task` as well |
| `PdfDocument`, `Probe.Pdf`, `lib/pdfview` (reading a PDF) | `poppler-glib-devel` | `libpoppler-glib-dev` | `PdfDocument.Load` and `Probe.Pdf` exist and refuse with a sentence naming the package; a `PdfView` shows nothing and throws where a file is assigned. 22.02 or newer |
| `Logger.Target = "Journal"` | `systemd-devel` | `libsystemd-dev` | logging goes to the terminal |
| `Http`, `Http.Server`, `Http.Stream` | `libsoup3-devel` | `libsoup-3.0-dev` | `Http` exists and refuses by name |
| `Video`, `AudioPlayer` | `gstreamer1-devel gstreamer1-plugins-base-devel` | `libgstreamer1.0-dev libgstreamer-plugins-base1.0-dev` | both exist and say nothing can be played |
| ...and the picture, not just the sound | `gstreamer1-plugin-gtk4` | `gstreamer1.0-gtk4` | `Video`'s sink (`gtk4paintablesink`, from gst-plugins-rs) is missing and `AudioPlayer` still works |
| `Terminal` | `vte291-gtk4-devel` | `libvte-2.91-gtk4-dev` | the class still draws and still round-trips a `.form`; only `Run`, `Stop` and `Kill` refuse. Linux uses VTE; Windows uses ConPTY with `libvterm` |
| `Xml`, `File.LoadXml`/`SaveXml` | `libxml2-devel` | `libxml2-dev` | `Xml` exists, `Available` is `false`, and every verb refuses with a sentence. GTK4 itself already loads libxml2 at runtime on most desktops, so this is a **build** dependency and not a new runtime one |
| `Keyring` (a token in the system's vault) | `libsecret-devel` | `libsecret-1-dev` | on Linux without it `Keyring` uses the `File` provider (`0600` under `Application.ConfigDirectory/secrets/`), and `Keyring.Provider` says `"File"`. Windows uses the Credential Manager and macOS the Keychain, so neither needs libsecret; the library itself is on every GNOME desktop already |
| `Cipher` (AES-256-GCM) and `Key` (a private key from a smart card, a token or a file) | `gnutls-devel` | `libgnutls28-dev` | `Cipher` and `Key` exist, `Available` is `false`, and their verbs refuse with a sentence naming the package. GnuTLS is already the TLS library under libsoup on a Linux desktop, but the headers are a separate package |
| `--profile` and the runtime's marks in a Sysprof capture | `sysprof-capture-devel` | `libsysprof-capture-4-dev` | `--profile` refuses naming the package, and a capture carries no marks of ours — the samples and GTK's frame marks are Sysprof's and unaffected |
| `PdfDocument.AddFields` and `Encrypt` (fillable PDF forms, signature fields, encryption) | `podofo-devel` | `libpodofo-dev` | `PdfDocument.CanWrite` is `false`, and `AddFields`/`Encrypt` refuse with a sentence naming the package. PoDoFo is C++17 and needs OpenSSL; a report without `Input`/`Signature` needs none of it |

`Widget.Available(type)` is how a program asks what the build it is running on
can actually do — a palette filters on it, and so should anything that offers a
feature rather than using one. For the two globals that are not widgets the
question is spelled `Xml.Available` (a value, read off the build) and a refusing
call for `Database.Sqlite` and `Database.Odbc`.

`Spell` takes its languages from two places. A **pack**, one file such as
`es.llpack` from liblanguage's releases, has the words and the grammar; it goes
in `liblanguage/` under the user's data directory (`~/.local/share` on Linux,
`%LOCALAPPDATA%` on Windows) or the system's (`XDG_DATA_DIRS`), then in the
tree beside the binary (`share/liblanguage`; the downloadable Linux tarball
carries `es.llpack` there), and last the library looks where it was
built to. A **Hunspell dictionary** of the machine (`hunspell-es`,
`hunspell-nl`) gives the words of its region, or a language that has no pack,
without grammar; Windows has no Hunspell lookup, so it uses packs alone.
Adding either needs no rebuild. The Windows zip does not bundle liblanguage
yet; with a Windows build that has it, packs go in the same places.

On Windows the same switches come from MSYS2 UCRT64: `mingw-w64-ucrt-x86_64-poppler`,
`...-gstreamer` with `...-gst-plugins-base`, `...-gst-plugins-good`,
`...-gst-plugins-bad`, `...-gst-libav` and `...-gst-plugins-rs` (the GTK4 sink),
`...-sqlite3`, `...-libsoup3`, `...-libxml2`, `...-gnutls`
and `...-libvterm` (the Windows terminal: ConPTY plus libvterm, since VTE has
no Windows port). `Spell` finds only packs there, not Hunspell dictionaries.
ODBC needs no package there: `odbc32` is part of Windows and MinGW-w64 carries
its headers, so `Database.Odbc` is in every Windows build.
libsystemd, sysprof-capture and PoDoFo have no UCRT64 package; `Keyring` uses
the Windows Credential Manager, so libsecret is not needed there.

**`Zone` needs the IANA time zone database at run time, not at build time.**
Linux and macOS have it (`tzdata` on Fedora and Debian, in every Flatpak
runtime); a minimal container may not, and then `Zone.Directory` is `""` and
the members that read a zone refuse saying so. Windows has none, so the
portable tree and the setup carry MSYS2's in `share/zoneinfo`:
`mingw-w64-ucrt-x86_64-tzdata` must be installed where
`tools/windows-portable.sh` runs, which warns when it is not.

**GLib's and GTK's own words travel too.** Windows has no glibc, so the
weekdays and months `Locale.Date` writes are GLib's catalogue's (`glib20`),
and an entry's menu, the calendar and the choosers are GTK's (`gtk40`): the
portable tree and the setup carry those two and `gtksourceview-5` from
MSYS2's `share/locale`, every language and no other domain -- about 21 MB,
7 MB compressed. Without them a Spanish desktop reads `Monday` and `Copy`.
An application's own words are its `po/`, which the runtime reads itself.

## Profiling

Two ways in, neither of which needs the runtime built specially:

```sh
# Samples, GTK's frame marks and the runtime's own, in one capture:
sysprof-cli -- ./build/bintana-gui ide examples/hello
# ...or the Sysprof application's "Profile a new process".

# The runtime's marks alone, with no Sysprof installed, to open later:
./build/bintana --profile /tmp/ide.syscap ide examples/hello
```

`sysprof` (the application and `sysprof-cli`) is a separate install —
`sudo dnf install sysprof`, `sudo apt install sysprof`; what CMake looks for is
the capture library above, which another `-devel` package usually pulls in
already.

**The marks are what a sampled profile cannot see.** QuickJS interprets, so a
native stack says `JS_CallInternal` and never which function a `.js` file
declared. A capture carries `Startup`, one span per loaded script, `Form` per
form built, `Draw`/`DrawPage` per frame, `Task` per worker body, `Event` per
event whose handler ran, and whatever the application marks with
`Profile.Begin`/`Mark`/`End` and graphs with `Profile.Counter`. **An ordinary
run pays a branch per instrumented point**: with no `--profile` and not under
Sysprof, `Profile.Active` is `false`, its verbs are no-ops and nothing is
allocated or timed.

For callgraphs worth reading, build with debug symbols and frame pointers — the
default `Debug` build has both; a Release build wants
`-g -fno-omit-frame-pointer`. One project at a time is the way to profile the
suite by hand, since one capture file holds one run:

```sh
tests/try.sh --profile /tmp/widgets.syscap tests/widgets 12345
```

```sh
BINTANA_PROFILE=/tmp/caps ./tests/run.sh    # one /tmp/caps/<project>.syscap each
```

## Running the test suite

```sh
# Fedora
sudo dnf install xorg-x11-server-Xvfb dbus-daemon xdotool python3 openssl
# Debian / Ubuntu
sudo apt install xvfb dbus-daemon xdotool python3 openssl

# the media test generates its clips with gst-launch-1.0:
#   Fedora         gstreamer1
#   Debian/Ubuntu  gstreamer1.0-tools
# the Key test signs on a SoftHSM token of its own, made with p11tool:
#   Fedora         softhsm gnutls-utils
#   Debian/Ubuntu  softhsm2 gnutls-bin
# tests/odbc.sh connects through two ODBC drivers (and runs postgres:16 in
# Docker for the second, if the image is there):
#   Fedora         sqliteodbc postgresql-odbc
#   Debian/Ubuntu  libsqliteodbc odbc-postgresql
```

```sh
./tests/run.sh            # every project, on a virtual display
./tests/run.sh widgets    # one project
./tests/api.sh            # does the runtime still say what it publishes?
./tests/install.sh        # what `make install` produces
./tests/asan.sh           # the suite under AddressSanitizer
```

`run.sh` and `asan.sh` export `HEADLESS=1`, so the suite draws on `xvfb-run` and
never on your screen; `HEADLESS=` — empty, not `0` — is the way back to a real
one for the few questions that need a real icon theme. `tests/install.sh` needs
`Xvfb` and `xdotool` itself (it asks a display what the installed IDE drew), and
`tests/asan.sh` expects **clang** plus its sanitizer runtime — Fedora's
`compiler-rt` is enough, and `libasan` from gcc is not shipped there.

**The suite is written against Xvfb, and a substitute display is a false red
one.** Measured: under `weston --backend=headless` the windows map and are never
allocated, so `tests/widgets` reported 75 failures — `Bounds()` answering 0x0 and
`never became true` — every one of them a layout assertion in code nobody had
touched; with `Xvfb` the same tree passes. When `xvfb-run` is missing, install it
rather than borrowing whatever display is around.

The HTTP tests start local servers with `python3`, and one of them makes a
throwaway TLS certificate with `openssl`; where either tool is missing that step
is skipped rather than failed. The `Key` and PDF signing tests make their keys
with `openssl` too, and the token half of `testKey` needs `softhsm2-util` and
`p11tool`; it runs in a child whose p11-kit loads that SoftHSM alone, so the
desktop's keyring module is never reached.

## Writing a native plugin

A plugin is compiled **against the installed runtime and links neither `bintana`
nor QuickJS**. What it needs from the runtime is the one header and the
`pkg-config` file that points at it, both installed above; what it links is the
C library it wraps, and nothing else:

```sh
cc -shared -fPIC -O2 -o taglib.so taglib.c \
   $(pkg-config --cflags --libs taglib_c) $(pkg-config --cflags bintana)
```

There is no `Libs` in `bintana.pc`, because there is nothing to link from the
runtime. A CMake project asks for it the same way and gets the same flags --
`pkg_check_modules(BINTANA REQUIRED bintana)`, which is the reference pattern
[plugins.md](plugins.md#building-one) writes out. A library that ships native
code puts it at `lib/<name>/<name>.so` and names the directory in `uses`,
exactly as a library of `.js` files. [plugins.md](plugins.md) is the contract
and a TagLib wrapper worked through.

## When CMake says something is missing

| message | install |
|---|---|
| `Could NOT find PkgConfig` | `pkgconf-pkg-config` / `pkg-config` |
| `Package 'gtk4' not found` | `gtk4-devel` / `libgtk-4-dev` |
| `Package 'gtksourceview-5' not found` | `gtksourceview5-devel` / `libgtksourceview-5-dev` |
| compile errors about `gtk_alert_dialog` or `gtk_file_dialog` | the GTK is older than 4.10 — Debian 13 / Ubuntu 24.04 or newer |
| `no vte` / `no libvterm: Terminal exists and refuses to run one` | not an error: the optional table above |
| `no sqlite3`, `no unixODBC`, `no libsoup`, `no gstreamer`, `no libxml2`, `no libsecret`, `no gnutls`, `no poppler-glib`, `no liblanguage` | likewise — a build line, not a failure. Without liblanguage `Spell.Available` is false and the editors underline nothing |
| `no sysprof-capture: --profile says so when asked` | likewise; a Sysprof run still shows the samples and GTK's frames |
