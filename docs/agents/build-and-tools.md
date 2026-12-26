# Build, commands and CI

The traps and decisions of this area, each with what it cost and the rule it left. [`AGENTS.md`](../../AGENTS.md) states the rules that apply to every change; this file is the evidence behind them and the detail that only matters here.

## Commands

```sh
cmake -S . -B build && cmake --build build -j    # build (needed after any C change)
./tests/run.sh                                    # whole suite
./tests/run.sh widgets                            # one project
./tests/run.sh widgets record                     # one test of it
./tests/run.sh ide designer                       # one project, up to one phase
./tests/run.sh ide list                           # what a project can be asked for
BINTANA=/other/bintana ./tests/run.sh             # suite against another build
TIMEOUT=2400 ./tests/run.sh                       # a slower machine than this one
BINTANA_PROFILE=/tmp/caps ./tests/run.sh          # a Sysprof capture per project, under /tmp/caps
./tests/asan.sh                                   # suite under AddressSanitizer
tests/try.sh <project> [args...]                  # run any project, on a virtual display
./tests/api.sh                                    # does the runtime still say what it publishes, and is api.json current?
./tools/apijson.sh                                # rewrite api.json, the surface as data -- tests/api.sh fails while it is stale
./tools/llms.sh                                   # rewrite llms-full.txt from the documents llm.txt lists
./tests/icons.sh                                  # which declared icons the desktop has, and which draw
./tests/styles.sh                                 # which style classes its theme defines
./tests/install.sh                                # what `make install` produces, run out of a staging prefix
./tests/pack.sh                                   # what `lib/package` writes, read back file by file
./tests/bench.sh                                  # how fast the interpreter is: Gambas's eight programs, timed and checked
```

**Nothing here opens a window, and that is the scripts' doing rather than
yours.** `run.sh` and `asan.sh` both export `HEADLESS=${HEADLESS-1}`, so the
suite draws on a virtual display whatever the machine has; `HEADLESS=` — empty,
not `0` — is the way back to a real screen. It was a rule before it was a
default, written in three documents, and it was still walked into five times:
the runner falls back to `xvfb-run` only when there is **no** `DISPLAY`, which
is CI and never a desktop, so the bare form opened the suite over somebody's
work and took the keyboard for a minute. A rule that has to be remembered on
every invocation is a rule that will be forgotten on one of them. Anything else
that draws goes through `tests/try.sh`, which cannot make the mistake either.

These need a real screen and so need saying out loud before running one:

```sh
./build/bintana tests/widgets                         # one test project, by hand
./build/bintana ide examples/hello                    # the IDE
./build/bintana examples/hello                        # a project on its own
LANGUAGE=es ./build/bintana ide examples/hello        # the IDE in Spanish (ide/po/es.po)
./build/bintana examples/i18n                         # layout under translation, measured
```

**A new property, method, event or global is not finished until `tests/api.sh`
passes.** `docs/llm/` claims to be the *complete* public surface — the thing you
hand somebody who has to write an application and should never have to read
`runtime/src` — and that claim is only worth something because something fails
when it stops being true. The check reads the accessor tables and the `bta_emit`
calls against `controls.md`, and the globals against `library.md`, so adding
either without a row breaks it; so does documenting an event with the wrong
number of arguments. Both of those were real: `MouseWheel` was written
`(dx, dy, ctrl, shift)` in three documents and passes two, and
`Runtime.LibraryPath` had been public and called by the IDE with no row
anywhere.

**What a member is for is written once, beside it, and the documentation's
rows are written from there.** The comment above a member's C entry is its
signature on the first line and its description on the lines after:

```c
/* Load(path) -> string
 *   the whole file as a string. **Throws if it cannot be read**, and the
 *   message names the file
 */
```

`tools/extract_signatures.cmake` keeps the text beside the signature,
`Widget.Members` hands it out as `Doc` (and `Native`, which says a member is
written in C), `Widget.EventDoc` answers for an event, the IDE's popup shows the
first sentence under the list, and **`bintana-docs`' `tools/docs.sh` writes it
into every table row of `docs/llm` and `docs/reference` that names the member**
-- the whole text in a two-column table, the first sentence in an index row --
working from `api.json` rather than from the runtime, which is why
`./tools/apijson.sh` runs here first. The tables, their order and headings, and
all the prose around them stay written by hand; **a member row's text is not**,
and `bintana-docs`' check fails while a page is not what `tools/docs.sh` would
write, while `tests/api.sh` fails here on a native member with no description
at all. So: change the comment, run `./tools/apijson.sh`, and let the
documentation repository follow. Before this each member was described up to
three times -- the compact row, the reference's index row and its section row --
and nothing compared them. The migration took the texts that were there: the
longest in visible characters (a link's target does not count, or a link made a
shorter text win), plus the sentences after the first of the others that said
something it did not (a default, *read-only while …*) -- appending their *first*
sentences produced two descriptions of one thing glued together. The links in a
description are written from the root (`docs/llm/library.md#bytes`), since one
text lands in pages in different directories; `tools/docs` makes each one
relative to its page.

**A member written in JavaScript says it in a JSDoc comment** -- rad.js,
forms.js and every library under `lib/` -- and nothing else changes: the
parser reads the comment (the tenth fork patch), `Source.Symbols` hands it
out as `Doc` with the type after `@returns` as `Returns`, and `Widget.Members`
answers with it, so the manifest carries it, `tools/docs.sh` writes those rows
from the same field, and `tests/api.sh` fails on a public JavaScript member
with no comment the same way it fails on a native one.

```js
/** runs `tick` once after `delay` milliseconds, and answers the `Timer` */
static After(delay, tick) { … }
```

Four things are worth knowing before writing one. **The comment has to touch
the declaration** -- ending on the line above it or on the same line -- or it
documents nothing: a `/** … */` inside a body is not the next method's. **A
plain `/* … */` is never read**, so the implementation notes above a member
stay where they are and the JSDoc goes directly above the declaration, under
them. **The parser sees declarations and not calls**: a class member, a
top-level function, a function assigned at the top level (`File.LoadJson =
function`, `Widget.prototype.Dump = function`), and each function an object
literal holds when that literal is the right side of a top-level assignment
(`GLOBAL.Settings = { Get() {} }`). A `defineProperty` call is none of those,
which is why forms.js writes the accessors it adds to classes the C made
(`Caption`, `Controls`, `Menus`, `Actions`, `Item`) as small classes copied
across by `mixIn` -- **a class the prelude declares and never installs is read
as a mixin**, and what it declares documents that name wherever it went
(`prelude_mark` in `bta_widget.c`). And **the prelude is read once, lazily**:
rad.js and forms.js are baked into the binary, so the index `Widget.Members`
answers them from is built on the first question and kept -- which also means
editing one needs a rebuild before the new comment is seen, the rule that file
already has. The 169 JavaScript descriptions were migrated from the rows the
way the C ones were; the forty the documentation only had as prose or in a
three-column table (`Field.Text` and its kind, `Settings`, `Nsis`) were
written by hand. A `<control>_<event>` method is a handler the class wrote for
itself and is not asked about.

**There is no declaration file for outside editors, and that is a decision.**
A generator (`tools/typings`) wrote `bintana.d.ts` for VS Code, and `api.sh`
held it to the runtime; it was removed because nothing here consumed it and the
completion that matters is the IDE's own, which asks the runtime
(`Widget.Members`, `Source.Symbols`) and never read a declaration. A
generated file with no consumer is a check about itself. Do not bring one back
to fix a completion: fix the runtime verb the IDE asks.

**Every one of those but `asan.sh` is a Bintana project now** — `tests/runner`,
`tests/icons`, `tests/styles`, `tests/install`, `tests/bench`, each a console
project (`"main"`, no display) with a ten-line `.sh` in front of it that finds
the binary. There is no Python left in the repository, and adding a desk tool
means writing a project, not a script.

**`tests/bench.sh` is how a change to the interpreter is measured, and it
measures whichever binary runs it** -- `build/` is Debug, three times slower
than an optimised build, so point `BINTANA` at a `RelWithDebInfo` or `Release`
one before believing a number. The programs are Gambas's (`benchmark/` in its
tree), written again here because theirs are GPL-2, at their sizes so the
numbers sit beside Gambas's published table; each runs in a process of its own
and **checks its answer**, so a faster wrong result is a failure and never a
time. Not in `tests/run.sh`, since a timing is not an assertion. What it found
the first day is in `docs/testing.md`: QuickJS beats CPython 3.14 on floating
point (`mandelbrot`, `nbody`) and loses the other five Python finishes, and **appending to a long string grew
faster than its length** -- a fifth of `string2`'s appends was 90 ms and all of
them 1067 ms over five times the data -- which was the engine's rope rebalance
and is the eleventh patch now (`string2` 34.8 -> 3.9 s); the twelfth made
`string1` a `memchr` (10.3 -> 5.5 s), and the eight programs together went
65.7 -> 30.0 s. `-O3` against `-O2` moves `string1` 24 % one way and `nbody` 12 % the
other, and nothing else: the packages' `RelWithDebInfo` stays.

`tests/install.sh` is the only one that needs no `HEADLESS` of its own, and it is
not an exception to the rule above: it never uses the caller's display at all. It brings up an `Xvfb` of its own, because the check is a second command
asking that display what the first one drew — which is precisely what `xvfb-run`
cannot do, since it owns its display for the length of one command.

The suite needs a display but not yours: it runs under `xvfb-run` by default, and
falls back to it anyway when there is no `DISPLAY`/`WAYLAND_DISPLAY`, which is
what `.github/workflows/ci.yml` relies on. Anything you drive by hand still needs a real display. Build deps:
`gtk4` (**4.10 or newer** -- `GtkAlertDialog` and `GtkFileDialog`),
`gtksourceview-5` (with headers), pkg-config, and `gmodule-2.0`, which is the
plugin loader and comes with glib. QuickJS is vendored as a submodule, so
nothing to install for it -- and a fresh clone wants `--recurse-submodules`, or
`git submodule update --init` before the first configure. The optional ones are
reported by CMake either way: `sqlite3`, `libsystemd`, `libsoup-3.0`, `gstreamer-1.0`,
**`vte-2.91-gtk4`** on Linux -- the pty behind `Terminal`, and the one dependency
with no Windows port -- **`vterm`** (libvterm) on Windows, the screen behind
ConPTY, `libxml2`, which is what `Xml` parses with,
`libsecret-1`, the system's vault behind `Keyring` on Linux (Windows uses the
Credential Manager and macOS the Keychain, so neither needs it), `sysprof-capture-4` (Fedora `sysprof-capture-devel`), which is what
`--profile` and the runtime's marks in a Sysprof capture are built on, and
`libpodofo` (Fedora `podofo-devel`), which is `PdfDocument`'s writing half --
fields and encryption -- and needs C++17 and OpenSSL. `-DBTA_WITH_PODOFO=OFF`
builds the runtime without it, and `PdfDocument.CanWrite` then says so. The libxml2 one is
optional in the build only: on most desktops GTK4 already loads libxml2 at
runtime, so what the package buys is the headers. **Package names per distribution and what each
one turns on are in [`docs/installing.md`](../installing.md)**, which is also
where the `Xvfb`/`xdotool`/`python3`/`openssl` the suites want are listed. **Build both ways before touching anything under
an `#ifdef`**: a wrapper `pkg-config` that exits 1 for one module name and
delegates the rest is the whole of it
(`cmake -S . -B build-x -DPKG_CONFIG_EXECUTABLE=<wrapper>`) -- **in a new
directory**: `pkg_check_modules` caches what it found (`SYSTEMD_FOUND`,
`__pkg_config_checked_SYSTEMD`), so a wrapper that starts refusing one more
module over an existing build tree changes nothing, and the "without" build
quietly has it (measured 2026-11-13 with libsystemd) -- and
`BINTANA=<path> BINTANA_LIB_PATH=$PWD/lib ./tests/run.sh` runs the
suite against it -- the library path because `lib/` is found relative to the
*executable*, so a build in another directory fails twelve chart assertions for
a reason that has nothing to do with what was turned off.

`.js` and `.form` files are data read at runtime — **no rebuild needed** after
editing anything under `ide/`, `tests/`, or `examples/`.

**`runtime/js/rad.js` is the exception, and it does not look like one.** It is
baked into the binary (`bta_prelude.h`), so editing it and running the suite tests
the *previous* one — silently, and every assertion that should have failed passes.
`tests/run.sh` warns when a source is newer than the binary; invoking `./build/bintana`
by hand skips that warning, which is how it bites. The comparison is against the
**newest** of the two hosts and `bintana-drawing`, because they do not compile
the same files (`bta_runtime.c` is the graphical host's; the core answers those
symbols from `bta_headless.c`), and a per-binary comparison calls a touched
source stale in the host that never built it. `runtime/js/forms.js` and
`runtime/css/base.css` are baked the same way (`bta_forms.h`, `bta_base_css.h`),
so they need the same rebuild for the same silent reason.

**The hosts run the prelude's bytecode, not that text.** `compile_prelude`, a
program of the build that links the engine and nothing else, compiles both files
into `bta_prelude_code.h`; a syntax error in either now stops the build, with the
line, where it used to be a runtime that came up with no `rad.js`. Bytecode is
only good for the engine that wrote it, and the header depends on the program and
so on the engine. **The build runs it**: every build here is native, Windows
included, and a cross build would need one for the machine it builds on.
**The bytecode keeps each function's source**, 460 KB of it: `Widget.Members`
reads a signature out of the text and takes a function with none for a C one, so
without it `tests/api.sh`, `tests/headless.sh` and 187 checks of `tests/widgets`
failed.

**A push is the machine owner's, and a failure to push is a question for them.**
The remote is SSH (`git@github.com:getbintana/bintana.git`) and an agent's shell
has no key, so `git push` answers `Permission denied (publickey)`. That is not a
puzzle with a workaround — HTTPS, a token, another remote are all ways of not
asking. Commit locally, leave the tag made, and say the two commands.  It is the
same rule as the Xvfb one in the traps: **when a thing fails for a missing tool,
a permission or a package, ask the person at the machine; do not retry
alternatives.** Their one sentence costs less than your half hour, and an
improvised substitute is what turns a question into a false result.

**And a commit says who wrote it, by its own name.** The machine owner is the
author — `git commit` under their own `user.name`, which is the repository's
config and not an override — and the agent is the trailer:
`Co-Authored-By: opencode (<modelo>) <noreply@opencode.ai>`. The model in
parentheses is the one that actually wrote it, so an agent that does not know
its own name asks rather than copying the last trailer it saw. The
history had ninety-two commits signed `Co-Authored-By: Claude` while the agent
writing them was not Claude, because each one copied the trailer of the commit
before it; a false statement in the permanent record is precisely what a trailer
exists to prevent. **An agent that does not know its own name asks rather than
copying the last one it saw**, and the whole history was rewritten to take those
out — which is why a `git log` older than that rewrite and a checkout of it
disagree.

## Build, CI and portability

- **`git checkout <file>` throws away every uncommitted change in that file**,
  not the one line a probe just made. It was used to undo a one-word `sed`
  test on `bta_widget.c` and took a whole stage of work with it -- recovered
  only because every edit had been scripted in the conversation. Undo a probe
  with the inverse edit, or `git stash` first; never check a file out that
  holds work.
- **A CMake script that reads C with `file(STRINGS)` is reading a CMake list,
  and a list is not lines.** `[` ... `]` groups and `;` separates, so one
  unbalanced bracket (`*q == '['`) merged every following line of
  `bta_widget.c` into one item and **twenty** signature comments stopped being
  lines -- `Widget.Signature("Button", "Bounds")` answered `null`, the build was
  green, and only `testSignatures` noticed. It happened again, quietly, in
  `bta_runtime.c` and `bta_locale.c`: every `Application` and `Locale` verb was
  commented and none reached the table. `tools/extract_signatures.cmake` reads
  each file with `file(READ)`, swaps `[`, `]`, `;` and `\` for markers, splits on
  newlines and puts the markers back only in a kept argument list
  (`bta_read_lines`/`bta_unmark`) -- so the C no longer has to be balanced for
  the extractor. **Any new CMake script over C source wants the same macro.**
  Count `build/generated/bta_signatures.h` before and after a change to it.
- **A class a build leaves out is answered from the generated table, and it
  has to answer what the built one would** (2026-12-22). Without libsoup
  `Multipart` and `WebSocket` are names with no prototype, and `api.json`
  is held to what *any* build says -- CI's macOS job has no optional
  dependency at all. The table guessed the shape from the comment: `Params`
  counted the parameters before the first `[optional]`, where a built native
  answers its `JS_CFUNC_DEF` length (`File` 3 against 4), and every property
  was assignable (`Length` against `ReadOnly`). The extractor now carries the
  length and a `NULL` setter from the entry line (`arity`, `readonly`), and
  `take_catalog` answers with them -- which also changed 81 members of the
  types no global holds (`HttpRequest`, `XmlNode` ...) in the full build, to
  what an instance of them answers. A setter written on the line after the
  name is not seen and stays assignable. `http_missing_names`, the stub's own
  list of `Http`'s verbs, had drifted the same way (the `*Wait` verbs took a
  `[cancellable]`); `tests/api`'s `checkUnbuiltNames` holds it to
  `http_props`. To ask what such a build publishes, build one with a
  `pkg-config` that refuses every optional module and run `./tests/api.sh`
  with `BINTANA=` pointing at it.
- **Fedora's `pkg-config` does search `/usr/local`, and the way to ask whether
  it does answers wrongly.** `pkg-config --variable pc_path pkg-config` prints
  `/usr/lib64/pkgconfig:/usr/share/pkgconfig`, so `/usr/local/lib64/pkgconfig`
  reads as unsearchable -- and `pkg-config --cflags bintana` finds a `.pc` there
  anyway, because `/usr/bin/pkg-config` is a wrapper (`pkgconf-pkg-config`) that
  sets `PKG_CONFIG_LIBDIR=/usr/local/lib64/pkgconfig:/usr/local/share/pkgconfig:/usr/lib64/pkgconfig:/usr/share/pkgconfig`
  before exec'ing pkgconf, and a set `PKG_CONFIG_LIBDIR` **replaces** the
  compiled-in default rather than adding to it. This produced a wrong
  `docs/installing.md` once -- an "install to `/usr` on Fedora" that was never
  necessary. The question with a true answer is `pkg-config --cflags bintana`;
  the variable is a report about pkgconf and not about the
  `pkg-config` of the machine in front of you. (The pc under `<build>/pkgconfig` is a different case: it is for
  building against a checkout with nothing installed at all.)
- **The compiler in CI is older than a current distribution's.** The runner is GCC 13 and
  Fedora 44 is GCC 16, so a name the new one knows is a *syntax* error there:
  `#if defined(__SANITIZE_ADDRESS__) || (defined(__has_feature) && __has_feature(address_sanitizer))`
  reads as a guard and is not one -- `&&` does not short-circuit the token, and
  GCC 13 stops with `missing binary operator before token "("`. Clang's
  `__has_feature` question is nested inside the `#ifdef` that knows the name
  exists (`bta_runtime.c`), and any compiler-version conditional added here is
  the same shape of risk: the runner is the only GCC 13 this repository has.
- **And so is its GTK, which is the one that actually bit.** The runner is
  Ubuntu 24.04 with GTK **4.14** while Fedora 44 has **4.22**, so a name added
  since 4.15 compiles on Fedora and is an *undeclared identifier* there:
  `GDK_ACTION_NONE` is an enumerator only since **4.20**
  (`GDK_AVAILABLE_ENUMERATOR_IN_4_20` in `gdk/gdkenums.h`) and `bta_widget.c`
  returned it for a refused drag -- green on Fedora 44, `error: 'GDK_ACTION_NONE'
  undeclared` on the runner, and the floor this runtime declares is 4.10. `0` is
  the zero of the flags type and says it in every version. **A new GTK or GDK
  name is checked against the floor, not against the machine you build on**: grep the header
  for its `GDK_AVAILABLE_IN_*`, and when it is newer, spell the older thing.
- **And its libxml2, where a callback's signature changed *constness* --
  and it was Clang that said so.** libxml2 2.12 made
  `xmlStructuredErrorFunc` take a `const xmlError *`; Ubuntu 24.04 ships
  **2.9.14**, whose typedef is `void (*)(void *, xmlErrorPtr)`. The two schema
  callbacks in `bta_xml.c` were declared `const xmlError *`, so the assignment
  was an **incompatible function pointer type** there -- which Clang refuses by
  default and GCC 13 only warns about, so the whole ordinary job stayed green
  and `tests/asan.sh`, the one build that uses Clang, went red on a file
  nobody had touched. `xml_collect_problem`'s parameter follows
  `LIBXML_VERSION` now. **A callback typedef is written the way the header in
  front of you spells it**: a `const` that arrived in 2.12 is the modern
  header's opinion and not part of the ABI, and adding it to an older library
  buys a red sanitizer job and nothing else.
- **The `macos` job is the first macOS CI run** (Stage 0 of
  [`plans/macos-plan.md`](../plans/macos-plan.md)): Homebrew's `gtk4`,
  `gtksourceview5` and `glib` build only the console host, and the gate is
  `tests/platform.sh` — `tests/platform`'s `Main.macos.js` comparing
  `Environment.Platform` with `"macos"`. It does not run the windowed suite yet,
  and the CMake Apple guards it needs (`libm`/pthread in libSystem,
  `-Wl,-dead_strip` instead of `--gc-sections`, and both the Security and
  CoreFoundation frameworks for Keyring's Keychain provider) are noted beside
  those lines.
  **Darwin has no `sigtimedwait`**: the debugger's SIGPIPE drain checks
  `sigpending` and takes the blocked signal with `sigwait`, which is what
  compiles on both unions. Linux and Windows run the same `tests/platform.sh`;
  the Windows job runs its `smoke` and `widgets` suites after it, gates too.
- **A `macos` job `cancelled` after fifteen minutes with no step is GitHub
  having no arm64 machine** ("The job was not acquired by Runner of type
  hosted"), and it turns the whole run red. Four of five pushes on 2026-12-22
  ended so, and it was first read as `cancel-in-progress`; a job's reason is in
  `GET /repos/{owner}/{repo}/check-runs/{job id}/annotations`, which answers
  without a login. The remedy others use, `macos-15-intel`, has machines but no
  `gtk4`: Homebrew publishes no Intel bottle of it (4.24.2), so every run would
  build GTK. `timeout-minutes` does not count the queue. So the job also runs
  nightly, for a second chance, and a red push is run again by hand.
- **The three platforms share the per-commit baseline.** On every push to
  `main` and every pull request, Linux (`test`), Windows (`windows`) and macOS
  (`macos`) each run in parallel — no `needs` between them — and each passes
  `tests/platform.sh`, `tests/api.sh` and `tests/check.sh` after building.
  **Windows builds everything**: its widgets suite needs `bintana-exec.exe`,
  the parts and the test plugins (`testing.md`). Linux additionally runs the full suite, sanitizer, headless
  and install checks. The optional Linux dependency jobs (`no-vte`,
  `no-libxml`, `no-libsecret`, `no-poppler`, `no-gst`, `no-sysprof`,
  `no-unix-print`) are nightly (`schedule`), tag and manual runs only; the
  Linux and Windows packaging jobs build and upload only on `main`, tags and
  manual runs, and `windows-package` keeps the release gate through `needs`.
- **`Source.FormUses` is not in `bintana-meta`.** Windows appends
  `bta_form.c` to `BTA_META_SOURCES` for its class rows, and that function
  calls `bta_compile` and `bta_modules_checking` from `bta_module.c`, which
  the metadata host does not link — MinGW keeps every section, so it was an
  undefined symbol there while Linux's `--gc-sections` hid it. The function
  is compiled only outside `BTA_META_ONLY`; the metadata host never installs
  `Source.FormUses`.
- **The platform guards are the Windows port, and nothing here compiles them.**
  `#ifdef G_OS_WIN32` in `bta_sys.c` (`exec_signal_group`, `exec_control_fd`,
  `bta_exe_path`, `env_has_display`, `env_os`), `locale_group_double` in
  `bta_locale.c`, `SetConsoleOutputCP` in `main.c`, and the `GIOUNIX`/`pthread`
  guards in `CMakeLists.txt` -- plus `runtime/src/bta_desktop.c`, which compiles
  there and means nothing there, and `BTA_HAVE_UNIX_PRINT` in
  `runtime/src/bta_printer.c`, which is off there: printing itself works through
  GTK's Win32 backend, and `Printer.Names()`/`Default()` ask Win32's
  `EnumPrintersW`/`GetDefaultPrinterW`; the Unix module is the `GtkPrinter`
  enumeration road only. They compile on a Windows machine with the MSYS2
  UCRT64 tree [`tools/windows-build-tree.sh`](../../tools/windows-build-tree.sh)
  stages (its `bintana-build.cmd`, or `ninja -C build` with its `ucrt64/bin`
  first on `PATH`), and in the `windows` job of `.github/workflows/ci.yml`.
  The same job stages the downloadable zip through
  [`tools/windows-portable.sh`](../../tools/windows-portable.sh) -- DLLs by `ldd`,
  GTK's runtime data by hand, caches rewritten to bare names because an
  absolute path is nobody's on the machine that unzips it. The staged tree was
  run on Windows 11 with only `System32` on `PATH` (2026-11-11, see
  [`installing.md`](../installing.md#a-downloadable-build)). The job installs GStreamer with `gst-plugins-rs` and poppler too, so
  `Video` and `PdfDocument`'s reading half are compiled there; the portable tree
  carries the plugin directory, the scanner and poppler's data, and asks the
  staged **graphical** host (`bintana-gui.exe`) for both before the zip is
  published: a `main` under `bintana.exe` has no `Widget`, and a GUI executable
  writes the answer to a file because its `Console.WriteLine` is not the shell's. It also
  runs `tests/check.sh` as a gate and `tests/run.sh smoke` as a diagnostic -- the
  first windowed project there; the rest of the suite and the `tests/ide`
  symlinks still need a desktop and a checkout that could create links.
  Editing one blind and pushing is the loop, so keep each guard as small as it
  can be and put the *why* next to it -- the CI log names a line, not a reason.
  **`windows.h` is a macro minefield and it arrives through GTK**: on Windows
  `gdkwin32.h` includes it, so *every* file that includes `gtk.h` carries its
  macros. `wincrypt.h` defines `PP_NAME` as `4`, which made
  `enum { PP_NAME, PP_DIR, ... }` a syntax error three constants wide -- the
  runtime's own enumerators are `BTA_PATH_*` for that reason. `vfw.h`'s
  `SEARCH_KEY` is *not* reachable this way, so a name being in some Windows
  header is not by itself a collision. And three Unix things compile out:
  `poll.h` does not exist (`bta_debug.c`), `g_subprocess_launcher_set_child_setup`
  is GLib's Unix API (`setsid`, in `bta_sys.c`), and `Exec`'s `Control` stream
  is refused -- the same descriptor-inheritance that the debugger's channel
  needs.
- **A repository path is spelt with `/` on every platform, while
  `Directory.Files` joins with the platform's separator -- and the two are
  crossed in `tools/docs/Rows.js` -- `bintana-docs`' now, the check's and the
  writer's one copy.** A page key was `p.slice(root.length + 1)`, so on the Windows job every
  `docs/reference` key came back backslashed; `docRelative` splits a path on `/`
  and read the whole key as one component, so every row carrying a link was
  recomputed with the wrong `..` depth. The check reported **31 long
  pages** as rows that do not say what the code says -- all of them reference
  pages, because the `docs/llm` keys are literals written with `/` -- and
  `tools/docs.sh` would have written those wrong links into the pages. The
  normalisation belongs at the boundary (`new Regex(/\\/).Replace(…slice(root.length + 1),
  "/")`), which is where the platform's spelling enters, and `Path.Join` takes
  the `/` spelling back on either platform. It is green on Linux and red only on the
  Windows runner, so the evidence is by hand: a scratch copy of `Rows.js` given the
  backslashed keys the walk really returns reports the same 31 pages with the
  fix removed.
- **The Windows Event Log's message table is generated, not checked in.**
  `runtime/src/bintana-events.mc` is the source; CMake finds `windmc` and
  `windres`, writes `generated/events/MSG00001.bin`, and links the resource
  object into both hosts, `bintana.exe` and `bintana-gui.exe`: each one writes
  the log, and the message file is the executable that runs. Both tools come
  with mingw-w64 and both are optional: without them the build is green and
  events have no description. A `.mc` with `Severity=` gets the
  severity folded into the id's high bits (`0x40001000`) and the viewer cannot
  find the message, so the file has none -- see
  [`runtime.md`](runtime.md#the-platform-log). A clean configure and build is
  the way to check the custom commands; an incremental one can hide a missing
  dependency.
- **`add_executable` lists its sources by hand -- two lists now, `bintana`
  (core) and `${BTA_GUI_TARGET}` (`bintana-gui`, with `.exe` only on Windows)
  -- while the signature extractor globs `runtime/src/*.c`.** A new `.c` that is
  not in the right list builds green up to the link and then fails as
  *undefined reference to `bta_x_init`* -- and is already in
  `generated/bta_signatures.h`, so it looks half registered. A file that
  touches GTK belongs only in the GUI list; one both hosts need belongs in
  both, and `ldd` on the core is what catches a stray GTK reference.
  **Windows has one more target that is neither host**: `bintana-exec` is the
  source of `bintana-exec.exe`, the GUI-subsystem helper `Exec` starts its
  child through; a `.c` added there does not belong in either host list.
  A new global is up to seven places: the `.c`, its line in each `CMakeLists.txt`
  list it belongs in, its init in `bta.h`, and the three `install` roads,
  `bta_runtime.c`, `bta_headless.c` (`install_core`, for a global a `main` has)
  **and** `bta_task.c` (a global missing from the worker is *not a function* at
  call time, which `testTask`'s `entropy` step now asserts). `Privilege` came
  from a branch that predated the core and linked `bta_task.c` against a
  symbol only the graphical list had: the core failed at link.

**`tests/run.sh widgets <name>` selects by name, ignoring case, and takes every
test whose name contains it** (`hash` runs `Hash`), plus what `NEEDS` adds; a
second name is ignored and the line says `[only Hash]`.
- **An optional dependency is not the same question as an optional *widget*, and
  `Widget.Types()` is the wrong list to build a palette from.** `Terminal` on a
  build without a terminal backend is there, constructs, draws, loads out of a
  `.form` and answers every property: the class is not what is missing, the pty
  is. (Linux's backend is VTE; Windows' is ConPTY plus libvterm.) So the
  class table gained `available` (`BTA_CLASS_OPTIONAL` passes it; every other
  macro defaults it to true), `Widget.Available(type)` reads it for a caller that
  has a name and no control, and the instance publishes `Available` for one that
  has a control. **Offer from `Available`, load from `Types`** -- the IDE's
  palette filters on the first and `Widget.New` still builds the stub, because a
  `.form` that already holds one has to open.
- **...and a build-time flag is a different question from a machine's answer, so
  a class can now answer with a probe.** `Terminal`'s `available` is whether a
  backend was linked in (VTE on Linux, libvterm on Windows), which is a
  constant; `Video` needs GStreamer *and* the
  `gtk4paintablesink` element, and a runtime built with GStreamer on a machine
  whose registry lacks gst-plugins-rs is a real shape -- a CI runner.  So
  `BtaClass.probe` is a function the class declares and `bta_class_runnable`
  picks whichever of the two a class has (`Video` is the one row using
  `BTA_CLASS_ENUM_PROBE`, and `AudioPlayer` is deliberately outside it: sound
  needs no sink).  **The probe caches its own answer**, because the first
  question reads the GStreamer registry: 6 ms warm, **573 ms cold** measured,
  and that is why it is asked on the palette's first question rather than at
  start-up.  The palette test already checked both directions generically
  (available must be offered, unavailable must not), so `Video` dropping its
  button on this build was already covered -- what the widgets test adds is that
  `Video.Available` and `Widget.Available("Video")` cannot drift apart.  The
  issue that asked for it, `docs/issues/ISSUE-video-availability.md`, is deleted
  as answered.
- **An optional dependency that ships inside a required one cannot be left out,
  so its job hides it.** `no-vte` is the honest shape -- libvte is its own
  package, the job does not install it, CMake says so. `gtk4-unix-print` is not:
  its `.pc` is in `libgtk-4-dev`, the same package as `gtk4.pc`, and the
  platforms where it is really absent are Windows and macOS, where the suite
  does not run. So `no-unix-print` puts a pkg-config on `PATH` that answers "no"
  for that one name, and **reads CMake's own line back** to prove the wrapper
  worked -- without that guard a wrapper that stopped working would make the job
  a second copy of the first one, silently, which is the same guard `no-vte`
  carries for the same reason. Measured both ways: with the wrapper the branch
  compiles and `tests/widgets` is 3303, and with the real pkg-config the guard
  fails the job. **`no-libxml` is the third and it is the hidden kind too**:
  libxml2's headers can arrive as some other package's dependency, so the same
  wrapper hides `libxml-2.0` and the same read-back proves it -- measured,
  `tests/widgets` is **99 assertions fewer** in that build than with it
  (measured 3566 against 3665 when the suite was that size; it has grown since),
  and green both ways, because the XML tests fork on `Xml.Available` the way
  `testDatabase` does on sqlite.
- **An optional dependency shipping in the tarball is a promise about somebody
  else's machine.** The `package` job builds for the fewest shared libraries, and
  `libxml2-dev` can be pulled in by `libgtk-4-dev` without anybody asking -- so
  that job hides `libxml-2.0` with the same wrapper and fails if it is found,
  rather than silently making every download need a library the downloader may
  not have.
- **It is hidden in the `package` job and in its own CI job**, like libxml2:
  its headers can arrive as another package's dependency, so the tarball hides
  the module and reads CMake's own `no libsecret:` line back to prove it. The
  build's `Keyring` is then the `File` provider; `tests/run.sh widgets` does its
  round trip and `tests/keyring.sh` checks the `0600`/`0700` half a test in
  JavaScript cannot see. Windows never looks for libsecret -- CMake asks only
  on Linux -- and the Credential Manager half is what that build compiles,
  even on a machine where MSYS2 has the port installed.
- **Spell ships in the Linux tarball, as the one optional library bundled.**
  `tools/liblanguage.sh` builds PCRE2 10.50 static/PIC into liblanguage 0.6.0
  pack-only (no libxml2, no Hunspell) and downloads the pinned Spanish
  `es.llpack` with SHA-256 checks. The tarball sets the hosts' `INSTALL_RPATH`
  to `$ORIGIN/../<libdir>/bintana`, copies `liblanguage.so*` there and
  `es.llpack` under `share/liblanguage`; `engine_new` looks one hop from the
  binary after the user and system data dirs. The `package` job probes the
  staged tree with an empty user data dir and no `LD_LIBRARY_PATH` for Spanish
  words and grammar before archiving. **The Windows zip and setup do not carry
  it**: liblanguage 0.6.0's release tag has no Windows port (upstream's
  `windows` branch is based on 0.4.0 and unmerged), so its build stopped at
  `threads.h`; the Windows artifact still provides Spell's surface only. The
  full library, loose language data and Hunspell spelling remain the `spell`
  job's.

## Cutting a release

**The version is one number in `CMakeLists.txt`.** `BTA_VERSION_STRING` is
compiled from it (`bta_runtime.c`), so `bintana --version`, `api.json` and a
program's `Runtime.Version` all move together -- but only after a rebuild. Bumping
the file and running `tools/apijson.sh` against the previous binary writes the
old version into `api.json` and `tests/api.sh` then fails; the order is
**`cmake --build`, then the generators**.

- **`CMakeLists.txt`** -- `project(bintana VERSION x.y.z)`.
- **`ide/project.btp`** -- the IDE's own version, which `AboutBox` shows. It is
  not `Runtime.Version`.
- **`ide/io.github.getbintana.Ide.metainfo.xml`** -- its `<release version>` is
  what `flatpak info` and *Installed apps* show for the packaged IDE, and
  nothing derives it from `project.btp`: it said `0.1.0` until 0.4.0.
- **`flatpak/io.github.getbintana.BaseApp.yml`** -- `branch` is the major.minor
  of the runtime's version, and the comment above it names the tag. `Package.defaults`
  derives `base-version` from the same two numbers, so a runtime bump without
  this makes every packaged application ask for a base that does not exist.
- **`flatpak/io.github.getbintana.Hello.yml`** and **`...Ide.yml`** --
  `base-version` follows that branch.
- **`docs/installing.md`** -- `BaseApp//x.y` and the downloadable tarball's name.
- **`tools/windows-portable.sh`** and **`tools/windows-build-tree.sh`** -- the
  version in their examples, so a reader does not copy the previous release.
  (`windows/ci/README.md` names `myapp-1.2.3rc1` and not this release's tag: it
  is about an application's version, which is the project's own.)

**`tests/pack.sh` is the guard for all of the Flatpak half**: it reads the
BaseApp branch, every other `flatpak/*.yml`'s `base-version` and
`docs/installing.md`'s `BaseApp//` and requires them to equal
the runtime version's major.minor. The generated files are `api.json`
(`tools/apijson.sh`) and `llms-full.txt` (`tools/llms.sh`); neither is edited
by hand, and `tests/api.sh` fails while either is stale.

**`tools/release.sh <version>` does all of it**, and the list above is its
contract: it refuses a tree that is not clean, a branch that is not `main`, a
tag that exists, an empty `## Unreleased` (the notes are the one part a person
writes) and a file whose line it cannot find. It then runs, in this order:

```sh
cmake --build build -j
./tools/apijson.sh
./tools/llms.sh
./tests/api.sh
./tests/pack.sh
./tests/check.sh
./tests/check-strict.sh
./tests/install.sh
./tests/run.sh
```

and commits `Bintana x.y.z` and tags `vx.y.z`. `--dry-run` says what it would
change and writes nothing; `--quick` skips the last three. **It stops before
`git push`**, which is the owner's, and it is a Linux-side command: the rebuild
replaces the binary that is running it.
**The push and the tag's push are the owner's**, and a published tag is never
moved. **A version never carries a `v`; a public tag is `v` and the
version**, and only what *names the tag* writes the `v` -- the CHANGELOG's
compare links and the BaseApp manifest's `tag:`, which is what the Flatpak
workflow fetches. `CMakeLists.txt`, `--version`, `project.btp`, the metainfo,
the Flatpak branch, the CHANGELOG headings and the asset names all say
`0.4.0`. A tag is `vX.Y.Z` (a release) or `vX.Y.Z-rcN` (a **pre-release** of
it, whose binary still says `X.Y.Z`, since CMake cannot carry the suffix) --
the two shapes `tools/release` makes. `tools/release-tag.sh TAG` is the one
place that says which, or refuses: the package and windows jobs run it before
they build, so a tag without the `v`, or one pushed without the CMake bump,
publishes nothing, and again to decide `--prerelease`, so the repository's
*latest* -- what somebody who downloads without looking gets -- stays on the
last final release. **The rule used to be "a letter anywhere in the tag"**,
and the `v` of `v0.4.0` is a letter: the final release would have been
published as a pre-release and *latest* would have stayed on 0.3.0 (found
2026-11-17, before 0.4.0 was tagged). A failed `gh release create` is a
failure unless the release is there after it -- the other job may have made
it first, which `|| true` used to excuse along with every real failure. The
`package` job runs on every push and, on a tag, creates the release
with generated notes and attaches the Linux tarball, its `.sha256` and
`api.json`; `windows-package` does the same for the portable zip, its
`.sha256`, and the setup with its own `.sha256` when its toolchain can build
it. `package` waits for `spell`, `test`, `sanitizer` and `pin`;
`windows-package` also waits for `windows`, so a tag that fails any of them
publishes nothing. The Flatpak repository is a separate workflow with a manual or
scheduled trigger -- tag first, then dispatch it, so its planner sees the new
tag and rebuilds the BaseApp and every application. The notes a changelog
earns are in `CHANGELOG.md`; the generated release notes are the fallback.

## The metadata target

**`bintana-meta` is the metadata host
([`notes/headless-runtime.md`](../notes/headless-runtime.md)), and its
proof is a link line, not an answer.** It compiles fourteen widget files with
`BTA_META_ONLY`, links `quickjs` and GLib/GIO, and nothing graphical.
`tests/headless.sh` diffs its `Widget.*` answers against the running runtime and
reads `ldd` for GTK, GtkSourceView and VTE.

- **`bta.h` includes `<gtk/gtk.h>`, so the compile is not the boundary; the
  link is.** The macro overrides under `BTA_META_ONLY` make every property entry
  a `static inline` stub and drop `build`/`probe` from each class row. The
  stubs keep the name, flags, magic, arity and **whether a getter or a setter
  is NULL** -- that is what keeps `Widget.Member` saying `ReadOnly` rather than
  `Property`.
- **`-ffunction-sections -fdata-sections` and `-Wl,--gc-sections` are the other
  half.** A function nothing references is dropped, and with it the GTK call
  that made it live. Without the GC flags the link pulls GTK and the target
  proves nothing.
- **`(uintptr_t)func` in the stub macros, not `func ? ... : NULL`.** GCC warns
  that a function address is always true for the latter; the cast is what keeps
  a build of the target from being a wall of `-Waddress` warnings.
- **`bta_widgets_init` skips `JS_NewClassID`/`JS_NewClass` and uses a stub
  constructor; `bta_widgets_cleanup` still runs.** The table holds `JSValue`
  prototypes and constructors, and `JS_FreeRuntime` aborts on anything left.
- **`bta_meta.c` is a test host, not a console host.** It links
  `bta_language.c` for `bta_lookup_global` (its own copy skipped the identifier
  check and passed the name to `JS_Eval`), answers `bta_module_runtime_owns` false, and prints an
  exception with `bta_dump_error`. It evaluates `forms.js` with ten captures of
  `rad.js` and a stub `FormPart`, and its `bta_symbols` is the shared pass
  compiled as a script (`bta_symbols_script`, bta_source.c) so the prelude's
  JSDoc reaches `Members`; that is what gives
  it `DataField`, `Serialize`, `Doc` and the rest of the prelude's members.
  Phase 2 owns the real boot and globals.
- **`PropertyNames` now uses the real walk in `forms.js`.** The C walk in
  `bta_widget.c` is the fallback for a host whose prelude did not load, and it
  is the one without `DataField`. `Members` matches in full, `Doc` included:
  `bta_meta.c` runs the shared pass (`bta_symbols_script`) over both generated
  prelude sources; it used to carry a third copy of the pass. `SourceEditor.Language` and
  `.Theme` are GtkSourceView's lists and answer `NULL` here;
  `Video.Available` uses the row's `available`, not the machine's probe.
- **`tests/api.sh` does not see the stubs.** They are `static inline` in the
  header and not exported names, which is why they are not in `api.json`.

## The console core

**`bintana` is the core host: `--version`, `check`, a project's `main` and
tests, and the dispatch of `startup` to `bintana-gui`, with no toolkit in the
link.** It links 42 libraries (17 before the console globals; libsoup, GnuTLS
and libsecret are most of the rest), and `bintana check ide` answers byte for
byte what `bintana-gui check ide` answers with less memory (38.4 MB against
56.8 MB on `RelWithDebInfo`, 2026-11-13). `tests/headless.sh` runs
both, and diffs the core run of a fixture project against the graphical one.
Both binaries are installed; `bintana-meta` is the generator and is not.

- **The core links no widget file.** `bintana-meta --dump` writes
  `check/widgets.json` from the real rows, property tables, both preludes and
  the generated signatures; `runtime/js/widget-meta.js` answers `Widget.*` over
  it. The data is 1.7 MB and loads only for `check`. **Beside it, `api.json`**
  (1 MB, copied from the source tree and installed with it) answers
  `Widget.Members` for the globals -- read on the first such question, not at
  load; see `ide.md`, *A member a runtime global does not have*. The binary is 3.3 MB in
  Debug and 7.7 MB with `RelWithDebInfo`'s symbols, which a packager strips.
  A `main` that never asks for a widget never sees `Widget` at all.
- **`bta_paint.c` is compiled twice: into `bintana-gui` and into
  `bintana-drawing.so`.** The module is built with `BTA_HEADLESS`; the core
  itself does not link it. `Painter`, `Text`'s measurements, `Drawing` and the PNG/PDF
  writers use cairo, Pango and GdkPixbuf; `DrawingArea` (the `Control`),
  `Painter.Render` and the `GtkSettings`/widget font lookups are inside
  `#ifndef BTA_HEADLESS`. A GTK call outside that guard is a module link
  failure. Where the two differ inside the shared half: the GUI uses
  `GdkTexture` and `gdk_rgba_parse`, the module GdkPixbuf and its own
  CSS-colour parser; `Bitmap.Rotate` likewise converts the cairo surface itself
  instead of calling `gdk_pixbuf_get_from_surface`.
- **The drawing module is loaded when a project's resolved `uses` names
  `drawing`, not for `--version` or `check`.** `run_project` opens
  `bintana-drawing.so` (beside the binary in the build tree, under
  `lib*/bintana` installed) through `bta_part_open` and calls the `init` of its
  `BtaPart` table; the ABI, the version and the host are checked and a
  mismatch is a sentence. `lib/drawing` is the library
  directory that makes the name resolvable, and `lib/report`/`lib/charts`
  declare it so a project that uses `report` gets it without knowing. The module resolves the runtime's symbols from the executable, so
  the core link keeps `--export-dynamic`; it is not the public `bta_plugin.h`
  contract, which cannot carry `Painter`'s class and properties without a second
  implementation.
- **A library with a document half and a control is two modules, and its
  manifest says which file needs a display.** `lib/charts` is
  `ChartDocument.js` and `Chart.js`, `lib/report` `ReportDocument.js` and
  `Report.js`, each with `"display": ["Chart.js"]` (or `Report.js`): the core
  loads the document and skips the control, and `"display": true` is the form
  for a library that is controls only. They were one script each, the control
  declared behind `if (typeof Component !== "undefined")` with a `let`, and
  their private constants shared the program's global scope -- which is why
  they had been renamed `CHART_PALETTE` and `PAPER_SIZES`. As modules they
  are private; what the control needs of the document it reads from it
  (`ChartDocument.Options`). `tests/api.sh` counted 43 top-level names in
  `lib/` before and 27 after. `"worker": []` because a document needs
  `Painter`, which a worker does not have.
- **Native plugins work in the core, and `bta_form.c` is guarded like
  `bta_paint.c`.** `bta_plugin.c` is in the core, `uses` loads
  `<name>/<name>.<suffix>` before `rad.js`, and the loader reaches the context
  through `bta_current_app()`: `run_project` hands it a zeroed `BtaApp` with
  `ctx`, `dir`, `name`, `version` and `libs` for the length of the boot.
  `bta_report_fatal` and `bta_log_debug` answer on stderr there. The `.form`
  builder (`shape_of` through `bta_form_build`) is `#ifndef BTA_HEADLESS`; the
  `ClassFile` index and `bta_record_init` are shared, because `Record` needs
  them. A plugin that will not load is a sentence and exit 2, not a silent
  library without its native half. A library may say
  `"plugin": "lazy"` in its own manifest: the loader records the path and
  `Runtime.LoadPlugin(name)` maps it on the main thread, with that call's
  Error instead of the fatal sentence; a `Task` takes the plugins loaded when
  it starts, so a lazy one is refused there.
- **A library's `project.btp` may name `uses`, and the resolver walks it.** The
  order is dependencies before the library that names them; a directory reached
  twice loads once; a cycle is a sentence and exit 2. `lib/report` uses
  `charts` and `drawing`, so a project that uses `report` does not have to know.
  **A name ending in `?` is optional**: a missing one is skipped (the `?` is
  not part of the name and `Runtime.Uses` omits it), while one that is present
  loads and a failure inside it still stops the program. It is how an
  application names a native capability it can do without -- the math paper
  names `giac?`, so a checkout with no step engine still starts.
  **Names in a library are global**, and a dependency adds its top-level names
  to the same scope: `lib/charts`'s `PALETTE` collided with the IDE's own
  exported `PALETTE` when `report` started pulling it in, and became
  `CHART_PALETTE`. Check a new library's top-level constants against the IDE's
  before adding it as a dependency.
- **`bta_project.c` is the boot both hosts share, and it must stay toolkit-free.**
  It holds `project.btp`, `uses`, the six-place library search and the source
  order; `bta_runtime.c` and `bta_headless.c` both link it. A GTK call added
  there breaks the console link, and a second copy of the search would let the
  two hosts resolve a library differently. `bta_project_libs` exits 2 on a name
  that is nowhere, so both hosts stop with the same sentence.
- **A `startup` project is exec'd, not refused: `execv` gives the graphical
  host the words, the descriptors and the exit status.** `$BINTANA_GUI` names
  it; otherwise `bintana-gui` beside this binary. The candidate that would be
  this process is skipped -- an exec of itself is an infinite loop --
  and `tests/headless.sh` uses a fake `BINTANA_GUI` script to watch the exec
  without a window. The type is decided from the manifest's top-level object
  (`bta_project_has_main`), with no QuickJS context: a window project must not
  start the language before the toolkit. `bintana test` takes the same road:
  a `main` project's `tests/*Test.js` run in the core, a `startup` project's
  are exec'd as `bintana-gui test`, with `--json` and the filter intact. The
  arguments after the project become `Application.Arguments`, exactly as in the
  graphical host. **Windows has no `execv`**, so the core starts
  `bintana-gui.exe` through `g_spawn_sync` and waits for its status, with the
  child inheriting the core's stdout and stderr. Inheriting and not capturing
  is deliberate: a capture buffers the run until the host exits, and waits for
  EOF on the pipes, which a grandchild that inherited them keeps open -- a test
  project's own child left the core reading a pipe after the host was gone.
  The name is `bintana-gui.exe` there, and `BINTANA_GUI` keeps its meaning.
- **`BTA_META_ONLY` belongs to `bintana-meta` now, and it is built `-O1`.**
  At `-O2` GCC merges the GObject class structs `G_DEFINE_TYPE` builds into a
  `.data.rel.ro` section the linker cannot split; the vfuncs that point at
  GtkSourceCompletion are then kept even though their `get_type` is dropped,
  and a no-GTK link fails on `gtk_source_completion_*`. `-O1` keeps them
  sectioned; nothing in the generator is hot. The core host does not compile
  those files at all. **On Windows the generator links GTK**, because MinGW's
  linker keeps the class structs and the vfuncs they name even with
  `--gc-sections`; it is a build tool, never installed, and the shipped hosts
  are unaffected.
- **`BTA_HEADLESS` is on the core files.** It leaves `Screen`, `Dialog`,
  `Clipboard` out of `bta_sys_init`, the launcher out of `Desktop.OpenFile`
  and the icon lookup out of `File.Info`; the GUI tables are unreferenced and the linker drops them.
  Without it the link pulls GDK through `File.Info`.
- **The core tables are never metadata-only.** `Locale`, `Hash`, `Xml`,
  `Network` and `File` use `JS_CGETSET_DEF`/`JS_CFUNC_DEF`; stubbing them makes
  `Locale.Text` answer `undefined`, and a check then says `undefined` for every
  sentence. The metadata stubs belong to `bintana-meta`, not to the core.
  `Text.LineOf` is implemented in the host over `bta_line_of_utf16`; the
  measuring half of `Text` needs Pango and is not here.
- **The console globals are the graphical host's files, linked into the
  core.** `install_core` installs `File`/`Exec` (`bta_sys_init`), `Http`,
  `Socket`, `SerialPort`, `Database`/`Sqlite`/`Odbc`, `Task`, `Lock`,
  `Cancellable`, `Random`, `Gzip`, `Zip`, `Cipher`, `Key`, `Keyring`,
  `Desktop`, `Profile` and `Message` (bta_message.c, stderr here) in the
  graphical host's order. Their optional libraries are linked by one CMake
  function, `bta_link_console_libraries`, that both hosts call -- so sqlite,
  libsoup, GnuTLS, libsecret and unixODBC are the same yes-or-no in both. **Only
  what needs a display, GStreamer or poppler is an empty object
  (`GUI_GLOBALS`)**: `Dialog`, `Screen`, `Clipboard`, `Printer`, `Tray`,
  `Notification`, `Popover`, `Probe`, `Media`, `AudioPlayer`, `Video`, and the
  drawing names until the module loads. They keep `Runtime.Globals()`
  honest for `Names.unresolved`; a call to one is a `TypeError` until Phase 3
  gives it a sentence. `Widget` and the class names are not here;
  `widget-meta.js` installs them for `check`.
- **The first slice left `Http`, `Database`, `Task`, `Zip` and `Random` as
  empty objects too, and nothing failed.** The suite ran green because every
  `main` that used them had been moved to `bintana-gui` (`pack.sh`, `odbc.sh`,
  `keyring.sh`, `tools/pack.sh`), so `bintana examples/http` answered
  `TypeError: not a function` and no test said so. None of those files names
  GTK: `nm -u` on their objects against the core's definitions found one
  missing symbol for `Http` (`bta_log_debug_plain`) and, for `Task`, only the
  worker's context and the graphical host's `Bitmap`/`Probe`/`PdfDocument`/
  `Tray` inits -- now a host hook, `bta_task_worker_host`. That check is the
  question to ask before deciding a global "needs the graphical host".
  `tests/headless/projects/globals` holds it now.
- **The core made its own context and never closed the hatches.** A `main`
  under `bintana` had `Object.keys`, `eval` and `globalThis`, evaluated rad.js
  without strict mode, and its `Runtime.Replacements()` was empty. The
  context, the closing and the replacement table are `bta_language.c` now,
  linked by both hosts and used by a `Task` worker in either; the core closes
  after rad.js for a run and after `widget-meta.js` for `check`, as the
  graphical host does after `forms.js`.
- **`bta_gerror_text` had a second, shorter copy in the core** that answered
  `g-io-error-quark (1)` where the graphical host says `no such file or
  directory`. It is in `bta_util.c` once; the `GDK_TEXTURE_ERROR` branch is
  compiled only where GDK is linked.
- **`Application.Quit` ends a core run by its own road.** It used to
  `exit()` on the spot -- no worker joined, no context freed -- and read
  `Quit("fail")` as 0. It keeps the code and stops the loop, as the graphical
  host's `run_console` does; the status is `Quit`'s when one was said, else 1
  for an uncaught error (`core_status`). `check` and `bintana test` end through
  it too. `Text.LineOf` was a copy in the core with the same bare
  `JS_ToInt32` as the graphical one; it is `bta_text_line_of` in `bta_util.c`
  for both, through `bta_to_int`.
- **The drawing module is found where this build installed it, and only
  there**: beside the binary (the build tree) and `BTA_BIN_TO_MODULES`, the hop
  from bindir to `${CMAKE_INSTALL_LIBDIR}/bintana` that CMake computes with
  `file(RELATIVE_PATH)`, as the launcher's hop to the IDE is. The loader
  guessed `lib`, `lib64` and `/usr/lib`; Debian and Ubuntu install to
  `lib/x86_64-linux-gnu`, and every `main` that drew stopped with "not
  installed" -- reproduced with `-DCMAKE_INSTALL_LIBDIR=lib/x86_64-linux-gnu`
  and an install to a scratch prefix. `tests/install` now runs the installed
  core on the installed ledger. The ABI version is one constant in `bta.h`
  (`BTA_PART_ABI`); the loader had a literal `1`.
- **The graphical host exports its symbols too, for its own parts**
  (`ENABLE_EXPORTS`; on Windows `--export-all-symbols` and
  `libbintana-gui.dll.a`, the core's arrangement). On Linux it already did,
  by accident: `gmodule-2.0`'s pkg-config adds `-Wl,--export-dynamic`, and
  `nm -D --defined-only bintana-gui` listed 356 `bta_` symbols before anything
  asked for them. A part is checked with `nm -D --undefined-only` against the
  host's `--defined-only`: every `bta_` and `JS_` it needs must be there, and
  the core's part must need nothing of GTK. **Not `add_dependencies` from the
  host to its part on Windows**: the part links the host's import library, so
  the dependency already runs the other way and the reverse is a cycle.
- **The core calls `setlocale(LC_ALL, "")` first, as `main.c` does.** It did
  not, so every `main` ran in the C locale -- `Locale.Number` without the
  desktop's separators, English month names, `Locale.Compare` by byte -- and
  `bintana check` listed a project's files in another order than the
  graphical check. Found by comparing the two checks over every project.
- **The core's loop source must not remove itself.** `project_idle` answered
  `G_SOURCE_REMOVE` and the caller removed the same id after the loop: a
  `GLib-CRITICAL` on every run that waited, unseen while nothing but `Network`
  could make it wait. It answers CONTINUE now, like `console_idle`.
- **`FormPart.Serialize` and `Apply` are rad.js's**, in the class, with
  `savableValue` beside `plainData`. They were assigned in forms.js, so a
  `main` in the core made a `Connection` part and could not write it;
  `tests/odbc.sh` asserts both and runs on the core again.
- **`bta_modules_scope` goes after `rad.js` and the metadata document.** It
  photographs the runtime's names for `Source.FreeNames`; taken before the
  prelude, every `Regex` in a project was reported as undeclared, and taken
  before `widget-meta.js`, every `Button` was.
- **Both hosts load a file with `bta_eval_file` (bta_module.c).** The core had
  a shorter copy that never reported a module's error -- a `Main.js` with
  `export` that threw while loading exited 1 with nothing on stderr -- and
  skipped `bta_module_done`, the debugger's view of the compiled file and the
  profiler span. `bta_eval_file_keep` leaves the error pending for a host that
  has something to add: the core's UI-library sentence.
  `tests/headless/projects/modthrow` holds it. (`bta_module_run` takes the
  compiled module, as `JS_EvalFunction` does; freeing it again aborts in
  QuickJS.)
- **The core supplies `bta_lookup_global`, `bta_read_file`, `bta_drain_jobs`, `bta_current_app`, `bta_message_show`, `bta_task_worker_host`, `bta_host_error_uncaught` and
  `bta_host_show_error` in `bta_headless.c`; the graphical host's live in
  `bta_runtime.c`.** The library listing and the project boot are shared, in
  `bta_project.c`, and so are `Runtime.LibraryPath` and `Libraries` (the
  core's own ignored the running project and listed nothing); the language
  in `bta_language.c`; so are `bta_lookup_global`, `classOfName` and
  `Runtime.Globals`; `HasCommand` in `bta_sys.c`; `bta_read_file`,
  `bta_drain_jobs` and `bta_is_identifier` in `bta_util.c`; `Logger` in `bta_log.c`
  (the core's own printed every level and had no `Level`, `Target` or
  `Handler`); the error text in `bta_util.c`; the report of an uncaught error in `bta_error.c`, which the
  core used to print bare, without the replacement hint and without calling
  `Application.OnError` (`tests/headless/projects/onerror`).
  The symbol pass and `Source.Symbols`, `FreeNames` and `Source.Check` are
  `bta_source.c`, for all three hosts: the core's `Source.Check` had not
  guarded `Error.prepareStackTrace` and answered `0:0` for a program that set
  one. The division is the link, not the file: the core must
  not name a GTK symbol.

- **`check` in the core reads the globals' members from `build/check/api.json`,
  a copy CMake makes when it configures** -- not from the C. A member added and
  written into `api.json` with `./tools/apijson.sh` is unknown to
  `bintana check` until the next `cmake --build` refreshes the copy: when
  `print` became `Console.WriteLine`, a check-strict run in between reported
  *Console has no WriteLine* on 26 projects and `tests/headless.sh` saw the core
  and graphical checks disagree, both gone after a build (2026-12-01). Build
  after `apijson.sh`, before reading what `check` says.

## A rewrite across the tree

- **Walk `git ls-files`, not the filesystem.** The checkout holds trees that
  are not the repository's and must not be edited: `.flatpak-builder/cache` is
  an OSTree repository whose objects are named by their checksum, and the first
  pass of `print(` → `Console.WriteLine(` (an `os.walk` skipping only `.git`,
  `build*` and `vendor`) rewrote 24 of its `.file` objects. They were put back
  by the inverse rewrite -- exact, since none could have held
  `Console.WriteLine` -- and `ostree fsck --repo=.flatpak-builder/cache`
  verified all 1136 objects; that is the check to run if it happens again.
- **A call's name is not a language's.** The same pass rewrote `print(` inside
  the Python the suite runs (`python3 -c` servers and probes in
  `tests/widgets`, a `json` one-liner in `flatpak/ci/build.yml`); eleven
  assertions went red with `NameError: name 'Console' is not defined`. Look at
  what a match is *in* -- a `python3` argument list, a shell heredoc -- before
  rewriting it.

## To review later

- **Three files hold a quarter of the runtime's C**: `bta_widget.c` (10785
  lines), `bta_controls.c` (9163) and `bta_table.c` (8638), 28.6k of 114.5k,
  counted on 2026-11-16. The class table already registers a class by rows from each module
  (`bta_register_classes`), so a split by widget family needs no change of
  design -- only the includes and the `add_executable` line. Nothing is wrong
  with them yet; the question is whether finding a widget's code has become
  slow, and whether the split is worth the churn in `git blame`. Decide it
  after the next feature that touches one of them, not before.
