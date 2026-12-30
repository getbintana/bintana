# The runtime

The traps and decisions of this area, each with what it cost and the rule it left. [`AGENTS.md`](../../AGENTS.md) states the rules that apply to every change; this file is the evidence behind them and the detail that only matters here.

## Runtime architecture

**All widget classes share one `JSClassID`.** What makes a `Button` a `Button`
is its prototype, not its native class. The hierarchy lives entirely in the
prototype chain, assembled in one loop in `bta_widgets_init` from a table that
each module contributes rows to via `bta_register_classes`. Registration order
is load-bearing: a parent must be registered before its children.

Adding a widget is: a `build` function that fills `w->gtk` / `w->inner` /
`w->slot`, an array of `JS_CGETSET_DEF` properties, and one row in that
module's registrar. Nothing else.

Each JS object carries a `BtaWidget` in its opaque slot. `w->gtk` is what the
parent lays out, `w->inner` the control proper (they differ when something is
wrapped in a scroller), `w->slot` is where a container's children go.

**Events dispatch by name.** `bta_emit(w, "Click", ...)` looks up
`<w->name>_Click` on `w->form` and calls it. A form's own events use the
literal name `Form` (`Form_Open`), whatever the class is called. Returning
`true` from a `KeyPress` handler consumes the key.

**The `.form` format knows no control.** The loader applies each property as an
ordinary JS assignment, so it goes through the widget's real setter. The
serializer (`rad.js`) is the exact inverse: it discovers what to save by
walking the prototype chain for accessors that have **both** a getter and a
setter, and omits anything equal to a freshly constructed control's value.
`Widget.PropertyNames()` exposes the same discovery to the designer's property
grid.

This is the invariant worth protecting: **add a property to a widget in C and
it becomes designable, serializable, and editable with no other change.** A
read-only accessor is automatically excluded, because the loader could never
assign it back.

A property that only accepts certain values says so in its class row
(`BTA_CLASS_ENUM` plus a one-line `options` function), and
`Widget.PropertyOptions()` hands the list to whoever is editing it — that is
what makes the designer's grid offer a drop-down for `Alignment` without ever
having heard of `Alignment`. The list can be computed (`SourceEditor` asks
GtkSourceView which languages it has), so it cannot drift from what the setter
accepts.

**`bintana check` holds a `.form`'s value to that list, as an error**
(`Check.notAnOption`): the setter is the authority, but it answers only when
the form runs. What the setters do with a value outside it, measured over the
162 enumerated properties of every class (2026-12-22):

- **Every one refuses** a word not in the list, and a number, so the form
  does not load. **`Label.Alignment` did not**, until 2026-12-22: anything but
  `Center` or `Right` became `Left`, with no word, and `bintana-md` had
  `"Start"` and `"End"` (the `HAlign` words) on three labels -- the
  setter had read the count's `"End"` as `Left`, and only its natural width
  hid it. It refuses now, as `HAlign` does, and takes another case as `HAlign`
  does (`testLabelAlignment`). `TextBox.Alignment`,
  the same three words, refuses.
- **Case is one rule since 2026-12-22**: a setter takes any case of a word
  and answers the list's spelling. It was not -- 143 took it and six setters
  (`Orientation`, `Scrollbars`, `TextBox.Alignment`, `TextEditor.Alignment`,
  `Purpose`, `ValuePosition`, compared with `strcmp`) refused it, so
  `"vertical"` loaded on a `Panel` and stopped the form on a `Slider`.
  `testEnumCase` asks every list that round-trips (152). The exception is
  `SourceEditor.Theme` and `Language`: GtkSourceView's own ids, spelled as
  it spells them. Check still asks for the exact spelling, as an error: it is
  what the serialiser writes back, and the ids take no other.
- **A value of another type is as bad** (`Check.notOfType`, against the type
  each designable property declares after its arrow). Measured over the 245
  the same day: every boolean setter takes any value by its truth, so
  `"false"` is `true` and nothing says so; a number setter refuses a word, a
  list or an object, takes `true` as `1`, and 88 of its 663 uses refuse even
  `"120"`; about half the text setters refuse a number. So every mismatch is
  an error. The declarations were seeded from a fresh control's getter, and a
  fresh value is not the whole of a type: `Shortcut` answers `""` and holds a
  list, `Padding` answers text and takes one size as a number -- found because
  `examples/` write both, and assigning every kind of value to every property
  found no third.
- A computed list is the machine's: in the metadata host, which links no
  GtkSourceView, `SourceEditor.Language` and `Theme` answer no list, and check
  says nothing about them; the IDE's in-process check asks the machine's.

A property that holds **text a person reads** says so the same way
(`BTA_CLASS_TEXT` plus a comma-separated list), and `Widget.TextProperties()`
publishes it — accumulated along the class chain, unlike `options`, since a
Button's are its own `Text` plus `Widget`'s `Tooltip`. One declaration, three
consumers: the `.form` loader looks the string up in `po/<lang>.po`, the property
grid offers a design value for it, and the IDE's extractor collects it. Declared
per class and never deduced from the name, because `SourceEditor.Text` is source
code while a plain `TextEditor`'s is prose. See [`docs/resources.md`](https://github.com/getbintana/bintana-docs/blob/main/docs/resources.md).

**A component written in JS declares the same three in the class**, since those
three walk the class *table* and a class of the project is not in it — so a
`Stepper` used to answer with Widget's mouse events, no drop-down and nothing for
the extractor, however much it emitted:

```js
class Stepper extends Component {
    static Events         = ["Change"];
    static Options        = { Step: ["1", "5", "10"] };
    static TextProperties = ["Caption"];
}
```

Named after the methods that publish them, and answered **declared first, then
inherited**, so `[0]` is still the event a double click writes.

Read in **two** places, because the two sides know the class differently.
`w_property_options` and `class_list_of` in `bta_widget.c` read the static off
the prototype's own `constructor` at each step of the walk they already do —
inside it, and never as a second pass in `rad.js`, which would get the order
wrong and lose the middle of a `class Chip extends Stepper` chain. Own
properties throughout: a constructor inherits its parent's statics, and reading
through would report the parent's at the child's step and again at the parent's.
The IDE never loads the project's code, so `Classes` parses the same
declarations out of the source and the designer, the grid, the completion and
the extractor ask it.

A class that declares none must keep answering *nothing* — which is not an empty
list, and the difference is load-bearing on the IDE side: see [`docs/ide-internals.md`](../ide-internals.md).

**A class answers about itself with no control built, and every caller that
needed it was holding a name.** `Widget.PropertyNames/Methods/EventNames/
TextProperties/PropertyOptions/Member(type, …)` resolve the type the way
`Widget.New` does — the class table first, then `bta_lookup_global` for the
project's own and its libraries' — and run the same walks the instance methods
run, started at the class prototype. Three consequences worth knowing before
touching them:
- **Abstract classes answer**, which is the one thing no probe could ask:
  `Widget.PropertyNames("Widget")` works where `Widget.New("Widget")` refuses.
  `PropertyGrid.baseProperties` used `try { Widget.New } catch` to skip exactly
  those, and now includes them — harmless, because an ancestor's names are
  already in the intersection.
- **`PropertyNames` is still `rad.js`'s walk.** The static hands it an empty
  object whose prototype is the class, so the function a control answers is the
  one a class answers and neither was reimplemented. Do not add a second
  accessor walk in C.
- **`Member` is `in` with a kind**, and it walks into `Object.prototype` because
  `in` did; `Methods` and `PropertyNames` stop before it. A method is a
  function-valued data property — nothing declares one — and the class's own
  `constructor`, which `JS_SetConstructor` leaves on every prototype, is
  filtered out. `ReadOnly` is the kind the loader refuses a `.form` over.
- **Nothing here may touch GTK**, and `tests/api` (a console project) asks one
  of these to keep that true: the whole point is that `Widget.New` was the only
  way to ask, and it needs a display.
- **The parameters are declared beside the member**, because a function knows
  its count and not its names: one line directly above the C entry —
  `/* Bounds([container]) */` — or, for an event, above the class row that
  already lists it, and for a global's verb or a class static above the
  `JS_SetPropertyStr` that installs it (`/* Load(path) */`, owned by whatever
  global the variable is installed as). `tools/extract_signatures.cmake` turns those comments into
  `generated/bta_signatures.h` and the runtime answers with it, so there is no
  second declaration to drift. A JS class states its own as
  `static Signatures`. **`Signature` is the method's and `EventSignature` the
  event's**, because a name can be both — `ListBox.Select` is a method that
  selects a row and the event that says the selection moved — and the walk stops
  at the first class that declares the member, so an override
  (`Form.Serialize`) answers its own. `tests/api` fails on a method or event
  that declares none, and `api.json` carries the answers to `bintana-docs`,
  whose `check.sh` holds its pages to them.
- **And the table parser in `tests/api` was `[^}]*`**, which
  a signature comment with an options object broke: `/* Search(text,
  [{CaseSensitive, …}]) */` stopped the body at its first `}` and every member
  of that table was silently lost — a completeness check that stops checking
  without failing. The body is lazy to the `};` that ends a table now
  (`[\s\S]*?`), which is what a parser over C that can contain braces in
  comments has to be.

**An options object is held to the same `@options` list three times:** the
completion offers it, `bintana check` names a misspelt key, and the verb refuses
it when it runs. The C half is one table (`bta_option_keys.h`, generated by the
signature extractor); the JavaScript half is learned as each file loads, because
a JSDoc is data in the source and not in the binary (`bta_options_learn`, from
the same parser `Source.Symbols` uses). Both live behind `bta_options_refuse`,
so the sentence cannot drift from check's nearest-key rule — and that rule
counts a transposition as one edit, which is why `Widht` still says `Width`.
The learned table is on the context's global object (`__bta_options`, written by
C and read by `bta_options_refuse`; `__bta_refuse` is the JavaScript door to
it), and `Runtime.Globals` leaves every `__bta_` name out: it is the runtime's
door, not a language name. A worker has its own, and the preludes' rows are
parsed once for the process and copied in.

**A property that holds objects is held to its list the same way** (2026-12-28).
`TableView.Columns` read the keys it knew and never looked at the rest, so
`{ text: "Name" }` was a column with no heading and `Align: "Right"` one on the
left, without a word -- and seven of our own tests had `Title` for `Text`,
passing over tables whose headings were blank. The setter asks
`bta_options_refuse` of each object before anything is torn down. What a
setter hands on is asked too: `DataGrid` takes its own `Total` and `Decimals`
off before a column reaches a table, and the IDE's column dialog does the same
before it asks its scratch table. `check` knows a component's keys from its
source (`Names.declaredKeys`), since its class is not in that process; it reads
the objects written at the assignment, and says nothing of a list built
elsewhere or of an object with a spread.

**A menu's items and a form's commands are held to theirs in `bta_menu.c`**
(`specs_ok`), the whole tree before anything is built, so the menu a
control had survives the refusal. Their keys are lower case and the object's
members are not: `Enabled: false` beside a `name` read like `MnuX.Enabled` and
left the item enabled. The commands' keys are `Form.Actions`' `@options`, which
the runtime learns under the mixin's name, `FormMembers.Actions`: asking for
`Form.Actions` finds no list, and no list refuses nothing. The same walk parses
each `shortcut`, with the reader a control's `Shortcut` has (`bta_accels_read`):
`gtk_application_set_accels_for_action` ignores one it cannot parse, so `Ctrl+S`
was a line on stderr and a key that did nothing. `bintana check` cannot say it --
the parser is GDK's, and the core has none -- so the IDE's two dialogs ask a
scratch `Button`.

`Environment` is the context a program was started in** — `Get`/`Set`,
`Variables`, `CurrentDirectory`, `HasDisplay`, `ProcessId`, `ProcessorCount`,
`UserName`, `HostName`, `OS`, and `Platform`. One object, because they are asked
together and were four different shell builtins. `HasDisplay` answers about the
*environment* (`DISPLAY` / `WAYLAND_DISPLAY`) and not about this process, which
is the version a runner needs. `Environment.Set` is `export`; one child's
environment is `Exec`'s `Environment`.

**`Environment.Platform` is the build's tag, not the machine's word**:
`"linux"`, `"windows"`, `"macos"`, or `""` on a system none of them names;
`Environment.OS` is `uname`/GLib (`"Darwin"` on macOS). The same tag is the
source-file suffix: `Foo.windows.js`, `Foo.linux.js` and `Foo.macos.js` are
alternatives for `Foo.js`, chosen in `bta_project.c` when a project or library
loads and never read if they are for another platform. A plain file is the
fallback and is skipped when its host variant exists beside it; a `sources` or
`worker` list may name the logical file or the variants and resolves to the
host's file once. **An `import` of a path takes the same file**
(`bta_host_source`): it took the one written, so `./Foo.js` was the common file
to whoever imported it and the host's to `sources`, two copies of one class in a
program, and a task had the wrong one. Another platform's file, and a variant
importing the plain file it stands for, are refused by name. `bintana check` and the IDE (`ProjectFiles.isActive` and
`Classes.isActiveSource`) read only the host's variant, so an inactive one may
name globals that do not exist here — which is also why a whole-project check
across platforms is not something this check can do.

**`Exec.Open` is the third spelling, and it answers in place.** `Run` keeps a
child but answers on the main loop, which a `Task` does not have; `Wait`
answers in place but starts a child per call (some 2-4 ms for a C++ program,
measured with a computer-algebra server asked 279 times per paper). A
session holds a `GMainContext` of its own, pushed as the thread default
around the spawn and each call -- GIO attaches the child watch and the
async reads to the thread-default context when they start -- and `Ask`
iterates it with `exec_wait_until` until its line, its deadline or its
token. **A call that fails to finish kills the child** rather than leaving the
session usable: the protocol is a line asked and a line answered, and a late
answer would be read as the next question's. **It kills before it waits for
the operation** (`session_await`): on Windows a read under way on a pipe cannot
be cancelled, so cancelling, waiting and then killing waited for the child --
an `Ask` with a `Timeout` of 300 ms took the child's 30 s, and a `Stop` the
same (measured under Wine with 0.5.0; 306 ms since). stderr is
`G_SUBPROCESS_FLAGS_STDERR_SILENCE`, set on the launcher `exec_launcher` made
(which pipes or merges it): a stream nobody reads fills and blocks the
child. The session is a class (`Session`, `exec_session_class_id`, its
prototype set per context, so a task's runtime has its own) whose finalizer
kills a child still running. `task_exec_wait_only` keeps `Open` beside
`Wait` in a worker. Measured on Linux: 200 questions to giac-flow-server in
97 ms in the window; 50 in a task in 9.7 ms.

**`Exec`'s handle takes two verbs and no flag**: `Stop()` asks (SIGTERM), `Kill()`
makes (SIGKILL), and both reach the child's whole **process group** — a child is
usually a wrapper, and signalling only the wrapper is what left an X server
orphaned to init once per timeout. `Terminal` takes the same two verbs meaning the
same two things (`Kill` alone used to be SIGTERM there). The handle also carries
`Running` and `ExitCode`, written onto it before the exit callback runs, because
the ordinary place to read an exit code is after the child is gone.
`{ Stderr: "separate" }` keeps the two streams apart and tags each line `"out"` or
`"err"`; merged is the default because merging is what keeps the order — and note
`xvfb-run` merges them itself (`"$@" 2>&1`), so under it there is nothing to split.
**The group is named by a pid the child writes back before `exec`**, not by
`GSubprocess`'s identifier: GLib forgets that as soon as its worker reaps a
leader, and a grandchild holding the output is exactly the case that outlives it
(see [`lifetimes.md`](lifetimes.md)).

**A project declares `startup` or it declares `main`**, and the difference is
whether it draws. `"main": "Main"` names a function, calls it once the sources are
loaded, and **never initialises GTK**: the program has no display, and ends when
nothing is owed an answer — no child running, no timer armed, no file watched
(`bta_sys_pending`). `Application.Quit(code)` is the only way to end it with a
status. It exists for the work *around* an application, which was shell scripts:
a test runner, a build step, a tool that reads the icon themes off the disk. It is
**not** a way to write a test — a test that does not go through GTK proves nothing
about a GTK binding, which is the whole point of `tests/`. See
[`docs/formats.md`](https://github.com/getbintana/bintana-docs/blob/main/docs/formats.md#main-a-project-with-no-window).

**A project's `id` is its window's class, and making it one takes two calls in
two places because GTK reads it from two.** `gtk_application_new(id, …)` is what
Wayland reads — `gdktoplevel-wayland.c` takes the xdg-toplevel app id from
`application.application_id` — and `g_set_prgname(id)` is what X11 reads:
`gdksurface-x11.c` builds `WM_CLASS` out of the program name and **never looks
at the application id**. One id, two calls, because `StartupWMClass` is one
string and it has to match on both — and a window classed by something else is
one no dock recognises, in silence. The rule is the platform's
(`g_application_id_is_valid`: reverse DNS, at least one dot, no element starting
with a digit) and it is refused **at load**, naming the key, rather than
ignored -- and so is an `id` that is not a string, which `json_str`'s fallback
used to read as no id at all. **And no id at all is refused too** (2026-11-23): the
id names `ConfigDirectory` and `DataDirectory` as well, so an application -- a
project with `startup` or `main` -- declares one (`bta_project_id_ok`, shared by
both hosts). A library has neither and none; both hosts say it is a library
instead of asking for an id, and `bintana test` runs one under the test host's
id, `io.github.getbintana.Test` -- in the console host when it has no display
half, and in the graphical host when it declares one (`bta_project_has_display`,
because those tests may build controls). **The console host builds its
own `BtaApp` on the stack and fills it by hand** (`bta_headless.c`), so a field
the graphical host sets is not there unless it is copied: a `Task` started from
a `main` read `app->id` as NULL and `JS_NewString(NULL)` crashed the worker --
`tests/headless.sh`'s `globals` fixture is the one that runs a task there. A new
`BtaApp` field a worker reads is set in both hosts. `GtkApplication` also takes the id as the default window
icon when the theme has one by that name (`gtkapplication.c`).

### `bintana test`, and an application with no window

- **A `GtkApplication` that has built no window ends as soon as `activate`
  returns.** `bintana test` builds no startup form, so `on_activate` takes
  `g_application_hold` before `run_tests`, and `runTests` (rad.js) ends the run
  with `Application.Quit` after the last test. Without the hold a project with
  a startup form exited 0 having run nothing that waited.
- **`tests/` is skipped by `collect_js` at the project root and at a library's
  root**, so a project with no `sources` list does not load its tests on a
  normal run -- `tests/smoke`'s `testTests` plants a `Console.WriteLine` in a test file and
  goes red with the skip taken away. The IDE's Check skips the folder for the
  same reason (`Tests.isTest`).
- **A test file's class is found by the file's name** (`bta_lookup_global` of
  `InvoiceTest` for `InvoiceTest.js`), which is what lets the runner need no
  registry; a file that declares something else is handed to `runTests` as a
  failure with the reason, never dropped.

### The platform log

- **One pair of functions, one file per system.** `bta_runtime.c` calls
  `bta_platform_log_name/available/why/send`; `bta_journal.c` answers systemd's
  journal and `bta_eventlog.c` answers the Windows Event Log. The name is what
  `Logger.Target` accepts, and the other platform's word is refused instead of
  becoming a file called `EventLog` (which it did before the pair existed).
- **Writing to the Windows Event Log needs no administrator; its description
  does.** `RegisterEventSourceW` succeeds for a source that is not in the
  registry -- measured on Windows 11: an event with the provider name, the
  level and the data, and no registry key created. Without an
  `EventMessageFile` the viewer cannot look the event id up and says the
  description cannot be found. `bintana --register-event-source` is the one
  elevated step: HKLM, under
  `SYSTEM\CurrentControlSet\Services\EventLog\Application\Bintana`, with this
  executable as the message file.
- **The message table lives in the executable**, generated from
  `runtime/src/bintana-events.mc` by `windmc` and wrapped by `windres`; the ids
  match `BTA_EVENT_*_ID` in `bta_eventlog.c`. **No `Severity=` line in the
  `.mc`**: windmc folds the severity and the Application facility into the high
  bits (`0x40001000`), and the viewer looks the event id up exactly, so
  `FormatMessage` answered `ERROR_MR_MID_NOT_FOUND` until the line went. The
  `.rc` is neutral so every locale falls back to the one table.

### The terminal: `Console`

`bta_console.c`, installed by both hosts beside `Logger`. What was measured and
what to keep:

- **One stdio for everything.** `Logger`'s terminal output and `Console` all write to the C library's
  `stdout`/`stderr` and flush at once. A `write(1, …)` beside a `printf` would
  let a later `WriteLine` overtake an earlier `Write` in a pipe.
- **The status line needs every writer's cooperation**, which is why
  `bta_console_before()`/`bta_console_after(whole_line)` are in `bta.h`:
  `log_write` calls them as `Console`'s own writes do, and a new path that writes a line to the
  terminal must too, or it is written after the status text on the same line
  (`second status` + `printed…` on one row). `tests/widgets`' `Console` asserts
  the printed line stands alone; with the hook taken out of the line writer it
  went red, measured.
- **Erased with spaces, not `\x1b[K`**, so a Windows console without
  virtual-terminal mode erases it too; **cut to `Width - 1` columns**, because a
  wrapped status cannot be rewritten with `\r` and erasing it leaves the first
  row behind -- the same test fails with the cut taken out.
- **`Colors` wants both stdout and stderr to be terminals.** A per-stream answer
  was the alternative, and then a styled string built for one stream and
  printed to the other lands its escapes in a file.
- **There is no `print`**, and it is a row of `Runtime.Replacements`
  (`bta_language.c`), which is what makes the `ReferenceError` and `check` say
  `Console.WriteLine`. Five places installed it -- both hosts, the check host,
  a `Task`'s worker and `bintana-meta` -- and each now installs `Console` (the
  meta host only `WriteLine`, since it links no `bta_console.c`).
- **A `Task` worker gets the writing half** (`bta_console_init_worker`):
  `WriteLine`, `Write`, `Error`, `Style` and the facts. No `Read*`, since two
  threads reading stdin split a line between them, and no `Status`, which is
  the one progress line and belongs to whoever waits on the work. The status
  line's state is under `status_lock` because a worker's `WriteLine` runs the
  same `bta_console_before`/`after` hooks.
- **A terminal resized while a status line is up re-wraps it**, and the erase
  (one row of spaces) leaves the rest behind. VTE reflows on resize, as most
  terminals do; it is the same for every tool with a progress line. It showed
  in the suite as a row of x's in a full run and never alone: the child had
  measured `Width` before the `Terminal` control was allocated and its pty
  resized. The test starts the child once the control has its size.
- **A pty for the suite is a `Terminal` control.** `tests/widgets`' `Console`
  runs the child with `Terminal.Run` and reads the screen with `Text` -- no
  `script`, no `expect`, nothing outside the runtime. What it cannot do is type:
  `ReadSecret`'s echo was checked by hand on a pty (Python's `pty` module from a
  shell, 2026-11-30): the prompt on stderr, `hunter2` typed and not echoed, the
  Enter written for it. The Windows half (`ReadConsoleW`, `SetConsoleMode`) is
  compiled by the Windows CI and has not been run by hand yet.
- **Windows' stdin is in text mode until it is told otherwise.** A pipe read
  through `stdin` lost its CRs and **ended at a 0x1A byte**, so `ReadAll` was
  not what it promises; both readers set `_O_BINARY` when stdin is no console.
  Output keeps text mode: a `WriteLine` ends in CR LF there, as a Windows
  program's does, and a test compares through `outputLines` (2026-12-24).
- **A `main` project on a Windows pty needs `bintana.exe`.**
  `Application.Executable` in a window program is `bintana-gui.exe`, a GUI
  program with no console: every stream answered "not a terminal" and the
  screen was empty. `consoleHost()` in `tests/widgets` picks the core.

### Surface the documentation promised (the 2026-12-01 audit)

- **A field set in a constructor is not surface.** `Widget.Members` reads the
  prototype, so `Timer.Delay`/`Tick` and `FormPart.Name` -- written by `.form`s
  and documented by hand -- were absent from `api.json` and completion.
  `tests/widgets`' `PartSurface` holds every `FormPart.Properties(type)` to an
  accessor with a description; with `Delay` made a field again it went red.
- **A member that holds a callback is an accessor**, never an own property
  created by the first assignment: `Logger.Handler` is a static `JSValue` with
  its context, dup'd across the call and freed in `bta_logger_cleanup` before
  the runtime goes (`JS_FreeRuntime` aborts otherwise). `Application.
  OnSecondInstance` is a plain property in C and an accessor laid over it by
  `rad.js`, which the C's `JS_GetPropertyStr` reads through.
- **The no-display `Application` members are in `rad.js`**, installed only
  where the host did not: JavaScript with fixed answers, so no C; checked by
  `tests/headless/projects/nodisplay` against one expected output in both
  hosts -- which is what showed the graphical host taking `HasIcon(3)`.
- **`check` looks a dotted call up twice**: the whole name (`Object.keys` is
  a row of its own) and then its first part, or `console.log(…)` slipped past
  a table that has `console` (`tests/headless/projects/retired`).
- **A renamed member is a row in `bta_renamed_members`**, published with the
  rest by `Runtime.Replacements` (so `check` warns on `Text.Escape(…)`
  with no other change) and read by `reference_hint` in `bta_error.c` for an
  uncaught `TypeError`. The engine's sentence for a missing member is a patch
  of ours -- `"<receiver> has no function <member>"` with the receiver as
  written (`Text`, `Desktop.Shortcut`, `t`), or plain `not a function` for a
  receiver that is a call (`Toast.New(x).Error()`). So a rename of an instance
  member is matched on the member alone and hinted "if it is a Toast", and a
  hint inside a *caught* error would need a second engine hook; it was not
  worth a patch while `check` names it before any run.
- **A row for a common word reports the program's own variables** unless
  `check` asks about scope: `document` became a row and bintana-draw's
  `const document = new Document(); document.names.push(…)` was reported.
  `curated` now reports a bare retired name only on a line where
  `Source.FreeNames` says it is free (a dotted row's head is a global the
  runtime has, never free, so those skip the question); `unresolved` reports
  one that is read and not called. The fixture has both shapes.
- **A property turned into a method fails late and far away**: `db.Tables.some`
  is `db.Tables has no function some`, and no row can catch it, since the
  member is still there. `ConnectionPart.Tables()` called the getter as a
  function and had always thrown (`docs/plans/odbc-plan.md`); the rule now is
  in `docs/extending.md`.
- **`Widget.Member` answers `""`, not `null`, for a member a class does not
  have.** `Widget.Member("Button", "Nope")` is falsy and
  `Widget.Member("Button", "Width")` is `"Property"`; a `=== null` test called
  every typo "read-only". Found by the IDE's MCP control port, whose property
  check had exactly that test (2026-12-04).

### A privileged task is a helper, not a window

- **Polkit and UAC elevate a process, never a callback.** `Privilege.Run`
  launches a `main` project through `pkexec` (Linux) or the runtime's
  `--elevate` mode (Windows, `ShellExecuteEx("runas")`), and answers the `Exec`
  job. The window stays unelevated; the helper is headless, which `main` already
  means.
- **The manifest is a typo guard, the OS prompt is the boundary.** `Run`
  accepts only a project in `project.btp`'s `"privileged"` list, inside the
  application, and reads its `project.btp` for `main` before launching. A
  `startup` helper is refused there; the helper's `--privileged` mode checks the
  elevation too, so a direct unelevated run says `must be run elevated`.
- **Both hosts install `Privilege`, and on Linux the helper runs in the core.**
  A helper is a `main`, so `bta_privilege.c` is in the core's list too, the
  core reads `"privileged"` through the same `bta_project_privileged` the
  graphical host does, and it takes `--privileged` with the same elevation
  check. `pkexec` is pointed at the `bintana` beside `bintana-gui` when there
  is one, so a process running as root never maps GTK; without the core the
  graphical host still runs the helper.
- **A nested project is not one of the parent's sources.** `bta_collect_js` and
  `lib/check`'s `ProjectFiles` skip a directory with its own `project.btp`; the
  `privileged` helper is one, so its `Main.js` is not loaded by the application
  and is not reported as an unlisted source. The helper is checked as its own
  project (`bintana check tools/install`), and `ProjectFile` knows the
  `"privileged"` key so the manifest check does not call it a key nothing
  reads.
- **Windows has no console in `bintana-gui.exe`.** The launcher is the sibling
  core `bintana.exe`; it creates a temp file, starts `bintana-gui.exe
  --privileged --out <file>` with UAC, waits, copies the file to its stdout and
  exits with the helper's code. The parent's `Exec` therefore hears the helper's output
  when it exits, not while it runs. `--elevate` is Windows-only; on Linux
  `pkexec` forwards stdout as it goes.
- **`pkexec` runs the helper as root with `HOME=/root`.** `Privilege.Invoker`
  reads `PKEXEC_UID` (or `SUDO_UID`) and looks the account up, so a helper that
  writes into the person's home has the right path and still has to restore the
  owner. `CanElevate` is false in a Flatpak, where the portal is the road.
- **No Task asks.** A worker has no display for the OS dialog and no main loop
  for its answer; `Privilege.Run`/`Wait` there throw. The facts (`Elevated`,
  `Invoker`) are still installed.
- **The positive path cannot be in the suite.** UAC and polkit need a person;
  `tests/widgets` proves the refusals and the child's guard, and the consent
  dialog is a by-hand check.

## Plugins

- **A plugin is a table and not a link, and every corner of that decision was
  arrived at by getting it wrong first.** The contract is
  `runtime/include/bta_plugin.h` -- the *only* header a plugin compiles against,
  installed with the runtime -- and a plugin links neither `bintana` nor
  QuickJS. What follows, each of which was assumed the other way at least once:
  - **`JS_NewCClosure` pads `argv` up to the declared arity but reports the
    actual `argc`.** So a C function declared with two arguments and called with
    none receives `argc == 0` and a pointer it may index to two entries. The
    first trampoline passed that short `argc` on and the plugin's `argv[1]` read
    NULL -- the fix is to carry the declared arity as the closure's `magic` and
    hand the plugin `max(argc, magic)`, which is what makes the header's promise
    true rather than aspirational.
  - **`JSValue` is a 16-byte struct in this build, not a `uint64_t`.** The
    public `BtaValue` is an opaque two-word struct and the host `memcpy`s in and
    out, so the header does not change when the engine's boxing does; a
    `G_STATIC_ASSERT(sizeof(JSValue) <= sizeof(BtaValue))` is what turns a
    future engine that grows past it into a build failure.
  - **Ownership is the API.** Everything a host verb returns is the plugin's;
    everything passed into `set`, `push` or a return is handed over. The first
    test plugin released a value it had already given to `set` and QuickJS
    aborted in `gc_decref_child`. `argv` and `text()` are borrowed until the
    callback returns -- and `text()`'s borrow is implemented here as a list of
    `JS_ToCString` conversions freed when the outermost call ends, because
    returning the engine's pointer would dangle and never freeing it would leak.
  - **`bta.h` and `quickjs.h` are deliberately not installed.** The day a plugin
    needs them the contract has become the runtime's internals, which is the
    thing this design exists to avoid: `BtaHost` is append-only, `BTA_PLUGIN_ABI`
    moves only for a real break, and a capability not in the table is a line to
    add on purpose rather than a symbol that happens to resolve.  **`call` was
    the first append** (a plugin handed a JavaScript function has to be able to
    invoke it), and it needed no bump: the golden `testplug-abi1` keeps working
    because a version-1 plugin never reads past `log`.  An appended capability
    also gets a `BTA_PLUGIN_HAS_<NAME>` macro, which is what lets one source be
    compiled against either header -- `testplug.c` guards `Apply` with it.
  - **Do not add `-rdynamic`.** Nothing needs it: the plugin has no undefined
    symbols, so there is nothing for the host to export and no collision to
    have. `g_module_open(path, G_MODULE_BIND_LOCAL)` in a library directory
    named `<name>/<name>.<G_MODULE_SUFFIX>` is the whole loader.
- **`cleanup` runs after the JavaScript context is gone, so it must not call the
  host.** The table's verbs all build values in a context that no longer exists,
  and a plugin that stored the `BtaHost *` and used it there would build values
  into freed memory. The contract says C resources only; the loader calls it
  after `JS_FreeRuntime`, in reverse `uses` order, and then closes the shared
  object.
- **A plugin's `init` runs before `rad.js`.** The runtime's own globals are there
  (`Application`, `Logger`), so `host->get(global, "Application")` answers -- but
  `Dictionary`, `Record` and every prototype convenience are not, because the
  prelude has not run. Anything that needs them belongs in the library's `.js`,
  which loads after `init` returns; the suite asserts that order (a library's
  `.js` sees the global the `.so` installed).
- **The test plugins are built by CMake and are not installed.** They land in
  `<build>/testlibs/<name>/<name>.so`, and `tests/widgets` copies one from beside
  the running binary -- `Path.Parent(Application.Executable)` -- into a scratch
  library directory, which is what makes the test follow `BINTANA=<other-build>`.
  A shared object that is *there* and cannot be used stops the program, while a
  directory with no `.so` at all is an ordinary JavaScript library and says
  nothing; that asymmetry is the loader's, and both halves are asserted (`Plugin`).
  **One of them is the golden `testplug-abi1`**, compiled against the frozen
  version-1 header in `tests/plugins/abi1/`: reorder a field in `BtaHost` without
  bumping `BTA_PLUGIN_ABI` and the suite goes red -- measured by swapping
  `object`/`array` and watching `Fields()` come back `[]` -- which no plugin
  rebuilt from the current source can catch. A real bump deletes that directory,
  and its note says so.

## Events and dispatch

- **The `.form` load raises no handler by name** (since 2026-11-08). The loader
  assigns through the real setters and GTK answers some with its own signal --
  a `ComboBox` given `Items` and `Index` raised `Select` twice, a `TextBox` given
  `Text` raised `Change`, a `Switcher` or `Notebook` raised `Switch` as its first
  page arrived -- inside `Form`'s constructor, so before `super()` returned: the
  subclass's field initialisers had not run and the controls declared later were
  not on the form. **Measured before closing it**: over the whole suite and every
  example, 19 handlers in the IDE, the libraries and the examples heard such an
  event and every one was a guard against it (`if (!this.CmbZoom) return`,
  `GitForm.ready`, `quote`'s two guards); none wanted it. So `form_build` counts
  `BtaWidget.loading` on the form while its `.form` is applied and `emit_on`
  returns before the by-name lookup while it is nonzero -- what VB6 and Qt's
  `connectSlotsByName` do by connecting afterwards. **Only the named road**: a
  handler put on with `On` is wiring, typically a component listening to the
  controls inside it, and its setter applied by the host's `.form` still needs
  it; a component's own `.form` counts on the component, so its inner controls
  are quiet while it loads and its host's are quiet while the host does. After
  the load an assignment from code raises the event exactly as before (VB6, Qt
  and WinForms all do; Delphi's `ItemIndex` does not, and that is a different
  question). `tests/widgets`' `LoadQuiet` holds both halves.
- **A component added from code keeps itself as its event target, and
  `On(event, fn)` is what makes that harmless.** Only the `.form` loader rebinds
  one to its host (`bta_widget_bind` in `build_one`); `Container.Add` adopts it
  through `bta_widget_adopt`, which only binds what has no form yet -- and a
  component's root already answers to itself. So `<name>_<event>` on the host
  never fires for a card built with `new TaskCard()`. Measured both ways with a
  probe: a `.form` component answers on the host, a code-added one answers on
  itself.
  **The binding is unchanged and the reach is what moved.** `emit_on` reads the
  control's own handlers before the named road, and `Emit` is one of its
  callers, so `card.On("Changed", fn)` on the *host* hears a
  `this.Emit("Changed", v)` inside the card -- with nothing rebound, no name
  invented and no change to what `Add` means. **An `Add` that rebinds a
  component was the other half of the issue this answered and is not coming**: it
  would change what an already-built component answers to, for a case the
  dispatch now covers. The closures onto the card (`card[card.Name +
  "_MouseDown"] = …`) are what `On` replaces.
- **A widget event dispatched with `bta_emit_on` skips `On`, silently, and the
  signature will not stop you.** There are two entry points and they are not
  interchangeable. The static `emit_on` takes the `BtaWidget *` and reads its
  handlers note *before* the `<name>_<event>` road; the published
  `bta_emit_on(ctx, form, name, …)` takes no widget and is **the menus' road** --
  a `BtaMenuItem` and a `BtaAction` are not widgets, have no note, and are the
  only two callers left (`bta_menu.c`). Ten sites in five files used to call it
  with `w->form, w->name` because they needed the handler's answer back, and
  every one of them is `bta_emit_answer(w, …, NULL)` now, which is the same
  return value through the widget road. **A new event raised the old way would
  be an event `On` cannot hear**, with nothing failing: the named handler still
  works, so it looks wired. Raise one with `bta_emit`, `bta_emit_ok` or
  `bta_emit_answer`, all of which take the widget.
  Two smaller things settled here. **The note's bag has a null prototype**
  (`JS_NewObjectProto(ctx, JS_NULL)`) -- `JS_GetPropertyStr` walks the chain, and
  this repository has already been bitten by an ordinary bag inheriting
  `Object.prototype`; no event is spelt `constructor` and the bag costs nothing
  to make unable to answer for one. And **a control never has two handlers for
  one event**: the pair is refused where the second one is written, since of two
  answers only one could ever be used -- eight events here are asked a question
  -- and picking one would silence the other in silence.
- **The two-handler refusal has three doors, and the third one is not where you
  would look for it.** The question is the same at all three -- does this control
  carry a handler of its own for an event that a `<name>_<event>` on its form
  would answer too -- and it is asked in `On`, in the **`Name` setter**, and in
  **`bta_widget_adopt_refused`**, which every verb that brings an *unbound*
  control into a container asks before it touches GTK -- through
  **`bta_widget_bring_in`**, which asks the other two questions a child arriving
  has to answer (see *`Add` moves* below).
- **The form a handler runs in is ambient for the length of the call.**
  `emit_on` sets `current_form` from `w` (a control's form, a component's host,
  a form itself) around `JS_Call` and restores it after; `Application.CurrentForm()`
  and `Message`'s transient parent read it, and `Toast.Show()` uses it.
  **`Form_Open` counts** because it is an emit, and the active window would
  still be the previous one there. It is a raw `BtaWidget *`, not a `JSValue`:
  the handler call is synchronous and the form is held by `holder`; nothing
  dereferences the pointer after the call, and a handler that closes the form
  makes the getters answer `null` (`closed`). `ActiveForm()` is the fallback,
  mapped from the active window through `held_forms` -- a `Message` or another
  program's window answers no form.
  **The framing that hid the third one was *refused where the second handler is
  written*.** That reads as a symmetry and is not one: `BtnOk_Click` is a method
  in a class body, so it is never handed to the runtime at all and can never be
  the trigger -- the check can only ever fire on the other side. The framing
  that finds all three is **every act that completes the pair**, and there are
  exactly three, because the first two both ask about `w->form` and a control
  built in code has not got one until it is adopted. Measured, before the third
  existed: `Add` then `On` was refused, `On` then `Name` was refused, and
  **`Name` + `On` then `Add` was not** -- the pair was made in silence and `On`
  won. Narrow (`On` exists so a code-built control needs no name at all) and
  real.
  **It could not go in `bta_widget_bind` and could not go in
  `bta_widget_adopt` either**, which is the part that costs something. Adopt is
  the choke point every container goes through -- *"every path that adds a child
  has to call it"*, above -- but it runs **after** the child is in GTK: after
  `bta_container_attach`, after `gtk_notebook_append_page`, after
  `gtk_stack_add_child`. Refusing there leaves a half-attached control, which is
  the `AddNode` trap. So it is a *question asked first* by five verbs --
  `Container.Add`, `Notebook.Append` (twice: the page and its tab),
  `Notebook.SetAction`, `Notebook.SetTabLabel`, `Switcher.Append` -- and **a
  sixth verb that forgets to ask reopens the hole**, with nothing failing. That
  is the price of adopt not being able to carry it, and it is the thing to check
  when adding a way to put a control in a container. The `.form` loader is
  deliberately not among them: it binds *before* it attaches, and a control it
  has just built carries no handlers.
  **`Add` moves, and a container cannot go inside itself -- and both are the
  same door.** `bta_widget_bring_in` is what the six verbs ask now, and it asks
  three things in the order where a refusal moves nothing: not into itself
  (`a.Add(inner); inner.Add(a)` **hung the process** -- GTK walked the cycle),
  the handler pair, and then -- only then -- out of wherever the control was.
  That last one used to be nobody's: `Add` on a control already in `p1` gave a
  `Gtk-CRITICAL` from `gtk_widget_set_parent`, the control stayed in `p1`, and
  `bta_widget_adopt` still put it in the new container's `__children`, two
  parents holding one control. `Remove()` then `Add()` was the only correct
  spelling and nothing refused the other. A verb that brings **two** controls in
  (`Notebook.Append`) asks both with `move` false and only then moves both, or a
  refused tab would leave the page already taken out. `SetTabLabel` and
  `SetAction` with the control they already hold are no-ops, since asking would
  try to take it out of the very strip -- and `SetTabLabel` now releases the old
  label *after* the swap, as `SetAction` always said. `testAddMoves` hangs on
  the old code.
  **And the check can never be total**, which is a different statement now that
  the omission is gone: a form is an ordinary JavaScript object, so
  `this.Btn_Click = fn` assigned onto it afterwards is invisible -- there is no
  act to hook. That much is inherent. Do not file the adoption under it, which
  is what the documentation did for one commit.
- **A test that called a handler off the form had to start raising the event.**
  `tests/ide/Driver.js` drove the grid with `ide[`Prop_${key}_Activate`]()` and
  `ide.Prop_Icon_IconClick()`; those properties do not exist any more, and the
  replacement is `editor(ide, key).Emit("Activate")` -- which is *better* rather
  than equivalent, because `Emit` goes through the runtime's own dispatch instead
  of reaching for the one name the test happened to know. When a handler moves
  onto its control, the test that drove it by name moves with it.
- **Property order in a `.form` is the file's order, which is alphabetical**, so
  a property that configures what another property *creates* will usually be
  applied first. Apply it where the thing is made -- `table_build_columns` sets
  the sorter on every column it builds -- and keep the setter's loop for the
  other order. Both orders happen, so neither may be the one that breaks.
  **A property that cannot be applied until the children exist is declared,
  not remembered by its setter**: the class row's `deferred` list names it
  (`ListBox.Index`, `ComboBox.Index`, `RowList.Index`, and `Tabs` and
  `Current` of `Notebook` and `Switcher`), and both loaders --
  `bta_form.c` and `forms.js`'s `AddNode` -- apply it after `build_children`.
  It is the same answer `Widget.DeferredProperties(type)` publishes. The first
  version of the list fix was a pending index in each setter, which would have
  been the fourth copy of the bargain `Current` made then; the class row is the
  place a class says what it is. **`Current` followed later: an index is resolved
  against what the control holds when it is assigned, and nothing is kept for
  what comes after.** A row that is not there leaves a list with none selected; a
  page that is not there moves nothing, since something is always shown
  (`IndexNotThere` asks the six classes). `Tabs` kept its names on the same terms, and a page added after
  another was deleted took the deleted one's place in the list: two tabs of one
  name. **Whoever builds a node's children
  itself applies what the class defers after them** -- the designer's
  `buildNode` did not, and saving a form it had opened dropped `RowList.Index`. **A class of the project has no row, so both
  loaders walk its prototypes** to the nearest row that defers something:
  `forms.js` did and `bta_form.c` asked only `bta_class_find(type)`, so
  `MyList extends ListBox` built by `AddNode` selected row 2 and the same node
  read from a `.form` opened at -1 (a `ComboBox` subclass, at row 0).
- **An event emitted while a `.form` is being applied reaches the host's handler
  before the host's other controls exist.** Measured: a `Report` with
  `"Paper": "Letter"` in the form emitted `Prepared` from the setter, the form's
  `Report_Prepared` ran, and `this.Lbl` -- a `Label` two lines further down the
  same file -- was `undefined`. It is not a load-order rule about one component:
  **a property setter must not raise an event**, which is the shape `Chart`
  already has (its `Refresh()` only redraws, and every `Emit` is in a handler).
  Where a component genuinely has to report a computed result, raise it from the
  members a `.form` cannot write -- `Report` emits `Prepared` from `Data`,
  `Sections` and `Refresh()`, and stays silent when the paper or the margins
  change.
- **A setter that "only clamps" can still raise events through what it calls.**
  `Report`'s `Page` setter emitted `Page`, and so did `remeasure()`, which the
  `Paper`/`Orientation`/`Margins` setters call -- so a `.form` declaring `Paper`
  raised `Page` during load while the docs said those re-measure silently. The
  event lives in `Refresh()` alone now. `Markdown.Scroll` is split the same
  way: `place()` is silent, `moveTo()` is the reader's gesture and emits.
  Before calling a setter silent, read everything it calls.
- **A window has no `size-allocate`, and the obvious substitute reports the size
  it had a moment ago.** `notify::default-width` fires when GTK updates the size
  the window would *remember*, before it has been laid out at the new one -- so
  `Resize` carried the previous size on every drag and dropped the first one
  entirely, the allocation being 0x0 while the window is coming up. Nothing said
  so: the event arrived, with plausible numbers, one size behind. `Resize` rides
  `GdkSurface::layout` now -- what `GtkWindow` itself allocates on -- connected
  from the form's `realize` so ours runs after GTK's and the allocation is done
  by the time the event is raised. The pair is still packed into `(w<<16)|h` and
  repeats dropped, since `layout` is emitted for relayouts that are not resizes;
  any future geometry event needs the same coalescing.
- **Per widget there is no signal either, and every obvious hook fires too
  early.** `Allocated(box)` -- the first real rectangle, once -- rides the same
  `GdkSurface::layout`, because the alternatives were measured and are all
  either too early or too expensive: `GtkWidget` has **no `width`/`height`
  property** (`g_object_class_find_property(class, "width")` is NULL and
  `notify::width` never fires -- GTK4's allocation is read with
  `gtk_widget_get_width`, and there is no `size-allocate` to hook); `realize`
  and `map` both arrive with the allocation still 0x0, which is the too-early
  moment `Form_Open` already has; and a tick callback works but is a poll that
  **keeps the frame clock running** -- 33 frames in 700 ms measured, which a
  hidden page can hold forever. The event fires **once per widget**, and a
  control already on screen has missed it, so the shape is check `Bounds()`
  first and listen otherwise; a control on a hidden page hears it when the page
  is shown. The hook is armed at `bta_widget_bind` (the named handler, asked of
  the form) and in `w_on` (the `On` half), and it holds no `JSValue` and no
  job -- disconnecting its own handler and dropping the watch is the whole
  cleanup, so it is not a tenth async job shape.
  **And the hook is two handlers on one surface, told apart by function *and*
  data, which cost three rounds of red tests to get right.** A form's `Resize`
  rides the same `GdkSurface::layout` with the same `BtaWidget` as its
  `Allocated`; and every control of a window shares that surface. So:
  connecting guarded by *data* found the form's own `Resize` and never connected
  `Allocated` at all; guarded by *function alone* found the next widget's
  handler and only the first control to realize ever heard one; and the cleanup
  that goes by data (`bta_widget_forget`, right when a whole surface is being
  replaced) unhooked the form's `Resize` along with it, so a window reported its
  first rectangle and went deaf to its own size. `tests/widgets`'s `Allocated`
  and `WindowState` hold all three: a form hears `Allocated` **and** still hears
  `Resize` after it, and two controls on one window both hear theirs.

## Non-visual parts

- **A `FormPart` is not a `Widget`.** It has no GTK control, no `Children` and
  no `Bounds`; the form owns it by name (`this.Clock`) and the `.form` carries
  it in `components`, a list beside `actions` and `menus`. `Timer`, `Connection`,
  `Model` and `HttpClient` are the built-ins; a part declares `static Properties` and
  `static Events`, and `Emit` dispatches to its own `On` handler first and then
  to the form's `<Name>_<Event>` method -- the controls' rule without GTK.
- **`FormPart.New(type)` names a part, not a class.** `Connection` and
  `HttpClient` are internal wrappers around `Database.Sqlite` and `Http.Client`;
  the C classes have those names too (`Connection` is a type), which is why the
  registry carries the `.form` spelling and `FormPart.TypeName(part)` is what
  the serialiser and the tree write. `Timer` is the only part that is also its
  class. A `Connection` is one database file; a `Model` names it, a record and a
  table, is the `Table` for that record, and `Ensure` writes the `CREATE TABLE`
  from `Record.Shape`. Several models share one connection -- see
  [`data.md`](data.md#a-connection-and-a-model).
- **The loader calls JavaScript for this half.** `bta_form.c` builds the
  controls, then calls `Form.BuildParts(root)`, because the classes live in
  `rad.js` and nothing about them is C. `FormPart.New(type)` resolves the
  runtime's own registry; a project's part would be registered by the loader
  that knows its class. `Form.BuildParts` refuses a bad node, a name that is
  not an identifier, a name the form already has, and a property the class does
  not declare -- before it adds anything.
- **`Form.AddPart` assigns the form's property first, then attaches the part
  and appends it to `__components`.** The other order leaves a part the form
  can reach but that is not in the list, which the serialiser would then drop.
  `RemovePart` is the inverse and `__detach` stops the part.
- **A closed form stops its parts.** `on_close_request` calls `Form.StopParts`
  on the allowed-close path, including `HideOnClose`: a `Timer`'s source and a
  `Connection`'s database are not owned by the window, so without this they
  would keep firing into, or holding open, a form nobody has. `HideOnClose` can
  be shown again and the program can start its timer again; the runtime does
  not restart it.
- **The designer draws a part but does not run it.** `part.__setDesigning(true)`
  makes `Timer.Enabled` answer the declared value while no source is armed, and
  `Emit` returns before reaching the IDE's handlers. The tray, the tree and the
  save are in [agents/ide.md](ide.md).

## `Save` follows a link, a copy does not go inside itself

- `File.Save` and `SaveBytes` write a temporary and rename it over the target,
  and over a symbolic link that replaces the *link*: the file it pointed at kept
  the old text. `file_write` follows the name first. **It is not in
  `bta_graceful_fs_write`**, which the zip reader writes with: an archive must
  not write through a link it finds.
- `Directory.Copy(a, a/b)` met its own copy on the way and copied that, 815
  folders deep. Refused by comparing real places, the nearest ancestor that
  exists resolved -- the target is not there yet, and may be named through a link.

## A wait's frame, and a pipe somebody else holds

- `Exec.Wait` past its `Timeout` kills the group, and a grandchild that left it
  (`setsid`) still holds the pipe: 500 ms took 8 s. The read gets `EXEC_DRAIN`
  and is cancelled; the output is lost with it, since GIO hands none back.
- **An asynchronous call given `&local` ends before the frame does**:
  `session_wait_exit` returned at its deadline with `g_subprocess_wait_async`
  still holding a stack variable. Cancel, and iterate until it answers.

## A child's lines are bytes

`g_data_input_stream_read_line_finish_utf8` answers `NULL` for a line that is
not UTF-8, and `NULL` is also the end of the stream: `Exec.Run` took one Latin-1
file name for the end, lost the rest and left the child blocked on a full pipe.
The line is read as bytes and `JS_NewStringLen` puts U+FFFD where it is not
text, which is what `Exec.Wait` answers.

## Graceful operations (`bta_graceful.c`)

**A refusal the platform makes for a moment, under ordinary conditions, is
waited out there and not failed on** -- npm's `graceful-fs` idea and name. One
prefix per area; files are `bta_graceful_fs_rename`, `bta_graceful_fs_remove`
and `bta_graceful_fs_write`, and the runtime's own writes, renames and deletes
of a file it has just made go through them (`File.Save` and `File.SaveBytes`,
`Locale.Write`, `Zip`'s extraction, the `File` keyring provider,
`Desktop.Entries`, `File.Rename`, `File.Delete`, `Directory.DeleteTree`,
`Http`'s `SaveTo` `.part`, `ZipWriter.Finish`, `Gzip`, and `PdfDocument`'s
form fields and encryption). A write needs its own function because the
rename `g_file_set_contents` performs happens inside it, invisible to the
caller.

- **Why files.** On Windows a file open elsewhere without `FILE_SHARE_DELETE`
  cannot be renamed or deleted, and Defender, the indexer and OneDrive open a
  file as it is closed. Measured 2026-11-24 with Defender's real-time
  protection on: 0 refusals in 14 400 write-and-renames from six processes, and
  refusals in two of three whole runs of `tests/widgets` (`SaveTo`'s rename,
  a cancelled download's `.part` left behind, `ZipWriter.Finish` in a `Task`).
  The next two whole runs had none. `testRenameHeld`, `testRemoveHeld`,
  `testSaveHeld` and `testDeleteTreeHeld` hold a file from a PowerShell child
  for 400 ms; all failed at once before, and pass now.
- **A download waits on a thread of its own, and for longer** (`http_save_finish`):
  closing the file, renaming it and, on a failure, deleting its `.part` are one
  step off the program's thread, ten seconds for the rename and a minute more, with
  nobody waiting, for a `.part` that is still held. The second ran on the program's
  thread before: measured under Wine with a program holding the `.part`, the
  window stopped 640 ms for a hold of half a second past the end and 2 s for one
  of four, and past a second the whole download was lost (CI, 2026-12-30). Since,
  58 ms at most and the file saved. `Timeout` is disarmed there: it is the line's
  silence, and the download is all in. `Http.GetWait` and the other verbs that answer in place keep a second.
- **What was ruled out first**: handle inheritance into a child spawned while
  a temporary was open (an `Exec` between `Zip.Create` and `Finish` did not
  reproduce it -- GLib 2.90 limits what its children inherit), and a
  `.part` closed with a write still pending (every failure path runs from a
  completed callback).
- **Only an access refusal that a neighbour can end waits** (`EACCES`, `EPERM`,
  `EBUSY`), a second at most, 5 ms doubling; anything else is the answer at
  once. **A read-only path is not a hold**: Windows answers it access denied
  too, but no waiting changes it, so `File.Save`, `File.Delete` and
  `Directory.Delete(path, true)` fail at once; `Directory.DeleteTree` clears
  the bit first and does not come through here.
  **A directory carrying it is refused too** -- measured 2026-11-25 on
  Windows 11 26H2, Microsoft's "not honored on directories" notwithstanding:
  an empty directory was refused until the bit was cleared, and the end of a
  `DeleteTree` walk did not clear it, which hung `RemoveHeld`. The walk now
  deletes its directories through `delete_entry`, so the force verb clears
  them. On POSIX the
  file's mode does not stop `unlink` or `rename` -- the folder's permission
  decides -- so `File.Delete` takes a read-only file in a writable folder, and
  `File.Save` replaces it, as the platform does. Linux and macOS rename and
  delete an open file, so there each is one call.
- **The recursive delete asks with `G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS`.**
  `g_file_enumerate_children` with `QUERY_INFO_NONE` enumerates *through* a
  link to a folder, so `DeleteTree` emptied whatever a link in the tree
  pointed at, and a link to the tree's own parent recursed until the path was
  too long. Found 2026-11-30 when `tests/widgets`, whose `links/loop` points
  back at its scratch, could not remove it; with the walk following links
  again, `testDir`'s file outside the tree is gone. On POSIX the link goes
  through `g_remove`, which unlinks it. Windows directory links and junctions
  have not been run against this walk.
  `Directory.Copy` had the same walk, and with `loop -> .` it did not fail:
  it copied the tree inside itself forty levels deep (the kernel's limit on a
  chain of links) and answered success. It now copies a link as a link
  (`G_FILE_COPY_NOFOLLOW_SYMLINKS`) and follows only the `from` it was given;
  where GIO answers `NOT_SUPPORTED` for making a link, a file link is copied
  as the file and a folder link left out. That fallback has not been run.
  `{ FollowLinks: true }` is the old walk with the loop cut: each folder's
  `id::file` (device and inode on POSIX) is kept while the walk is under it,
  and meeting one again is refused with the path that led there. A
  diamond -- two links to one folder, neither inside it -- is not a loop and
  is copied twice, as `cp -RL` does. `lib/package` passes it in
  `copyProject` and `Nsis.copyTree`: a package or an installer cannot carry
  a link to a folder it does not ship.
- **`g_remove` on Windows keeps the `rmdir` half's errno, not the `remove`
  half's.** GLib tries `_wremove` and then `_wrmdir` on every path; for a file
  another process holds open, the first says EACCES and the second overwrites
  it with EINVAL ("invalid argument", the sentence `delete_tree` documents).
  So `bta_graceful_fs_remove` tries `g_unlink` when `g_remove` answers EINVAL
  or ENOTDIR, which asks the file alone and keeps the EACCES the retry needs.
  `File.Delete` uses it with `missing_ok` false -- a path that is not there is
  still a refusal -- while the `.part` cleanup passes true, because gone is
  what it asked.
- **A new area** (a socket bind refused while the port is in `TIME_WAIT`, say)
  goes in the same file under its own prefix, with what it measured.

## Conversions and refusals

- **A refusal longer than 255 bytes is cut, without a word.** `JS_MakeError`
  in QuickJS formats into `char buf[256]`, so every `JS_Throw*Error` loses the
  end of a long message. Found by `testKey`: refusing a token URI that names
  two keys listed the first key's `pkcs11:` URI (about 140 bytes) and half of
  the second, and the assertion looking for the second passed or failed with
  the length of the scratch directory's name. `bta_throw_text` builds the
  `Error` with `JS_NewError` and sets `message` from a `g_strdup_vprintf`; use
  it wherever the text can grow -- a path, a URI, a list of names. **It lives
  in `bta_util.c`, the file every target links.** `bta_sys.c` was its first
  home, and the Windows `bintana-meta` takes `bta_form.c` (MinGW keeps the
  widget bodies the metadata rows name) without linking `bta_sys.c`: an
  undefined reference the Linux build could not see, since there `bta_form.c`
  is not in that target at all. **2026-11-16: 45 `JS_ThrowPlainError` that
  quoted a path or a zip entry's name were still cut** (`File.Load`/`Save`,
  `Directory`, `Zip`, `Desktop`, `Database.Sqlite`, `PdfDocument.Load`, the
  painter's `Save*`) and go through it now. Found with
  `grep -nE 'JS_ThrowPlainError\(ctx, "[^"]*%s[^"]*", *(.*\b(path|dir|dest|…)\b)'`
  plus a look at every `'%s'`. What is left are `TypeError`/`RangeError`
  refusals that quote a path (`Picture.File`'s "cannot show", the painter's
  "cannot read"): `bta_throw_text` makes a plain `Error`, and changing the
  class of a refusal is an API change, so they wait for a typed variant.
- **A path through `JS_ToCString` is still found by reading.** Four setters and
  verbs took one that way after `bta_file_path` existed: `Video.Save(undefined)`
  wrote `./undefined`, `Painter.Image(42)` looked for a file called `42`,
  `Environment.CurrentDirectory = 42` entered `./42`, and `Picture.File = null`
  looked for `null` -- which now clears the picture, like `""`. The test is
  `refusal(...)` equal to `"<Who> expects a path, as a string"`; a local
  variable called `refusal` (as in `testMedia`) shadows the helper.
- **A geometry is the display's range, not `int32`'s.** `bta_to_int` accepts
  anything an integer holds, and two failures were a long way from the
  assignment: `Width = 2147483000` grew the window past what X can allocate and
  the process died of `BadAlloc`, and `X = 2147483600` with `HAlign: "End"`
  overflowed `offset + size` in `bta_fixed.c` -- undefined in C, measured as a
  `Bounds().X` of `-2147483648`. `geom_in_range` refuses outside ±32767 for a
  coordinate and `-1..32767` for a size (`-1` is *not asked*, what a control
  starts with and what `Resize(w)` carries for the height). The range check is
  in the setters rather than the layout because a clamp there would make a
  property read back something the program did not write.
- **Every setter that holds a text goes through `bta_to_text`, and must.**
  `JS_ToCString` converts anything: `TxtPhone.Text = row.phone` with a NULL in the
  database showed the word `null`, read back as four letters and was saved as
  them, and a misspelt field showed `undefined` with no error. Sixty places did
  it: captions, tooltips, icons, names, fonts, media addresses, a list's `Items`,
  a tab strip's `Tabs`, a table's cells, a node's text, an XML element's `Text`.
  `null` is `""`; `undefined`, a list, a function and an object with no
  `toString` of its own are refused (an `Error`, a `Decimal` and a program's class
  that writes one are their text). A setter that takes `undefined` to mean "none"
  and says so (`SpellLanguage`, `Picture.File`, `DataField`, `BaseUrl`) still
  does. `tests/widgets`' `TextValues` asks the classes for their text
  properties, so a new one is held to it without being listed.
- **Every numeric setter goes through `bta_to_number` / `bta_to_int`, and must.**
  `JS_ToInt32` cannot fail: ToNumber of a string that is not a number is NaN and
  ToInt32(NaN) is 0, so a setter that converts its own value silently accepts
  anything. `Margin = "0 0 0 12"` — `Padding`'s spelling — was a zero in a
  delivered application, with no throw and no gap to see. **And a range check is
  not a type check**: NaN fails every comparison, so `FontScale` and `Opacity`
  validated their range and still let a word through. Twenty-eight setters, one
  helper; `""` and `null` stay `0`, and `Radius`/`Padding`/`Shadow`/`Border` go
  through `sizes_parse` and are untouched. A new numeric property that calls
  `JS_ToInt32` directly is the regression to watch for. The two live in
  `runtime/src/bta_util.c`, not in `bta_widget.c`: `bta_network.c` and
  `bta_xml.c` use them too, and the core host links those and no widget
  file.
  **And it was never only setters.** An audit found forty-five *method*
  arguments still converting with a bare `JS_ToInt32` -- every list's
  `RemoveRow`/`Select`/`Activate`/`Reveal`, `RemovePage`, the table's
  `Cell`/`SetCell`/`SortBy`, the editors' line verbs, `Move`/`Resize` -- so
  `lb.RemoveRow(undefined)`, or a key passed where an index goes, quietly took
  out **the first row**. The rule was written as a rule about setters and read
  as one; the danger is a conversion, wherever it is. They are `bta_to_int`
  with the method's name now, and `testArgumentRefusals` holds a sample of each
  family. The same sweep found the timer: `setTimer` read its delay with
  `JS_ToInt32`, so `Timer.Every("abc", fn)` ran on every turn of the loop and
  `3e9` wrapped negative into `0`. It is `bta_to_number`, clamped to a `guint`
  (Infinity is forty-nine days), and `Timer.After`/`Every` refuse a tick that is
  not a function -- `fire` skipped one in silence, so `Timer.After(fn, 300)`,
  the arguments swapped, ran nothing ever. Found by making exactly that mistake
  in a probe during the same audit.
- **`JS_ToCString` throws, and a `NULL` you turned into `"?"` is an exception you
  left on the context.** `Console.WriteLine({ toString: null })` and `Logger.Info` of the
  same value both wrote `"?"` and walked away, so the failure surfaced later as
  whoever asked next appearing to have thrown. Handling a conversion failure
  means consuming it: `if (!s) JS_FreeValue(ctx, JS_GetException(ctx));`.
  `render` in `bta_debug.c` is the other shape, for when there is a pending
  exception to *preserve* across the work rather than discard.
- **A refusal a C function returns and nothing reads is a feature that quietly
  is not there.** Two of these, both fixed and both worth recognising by shape:
  `JS_DeleteProperty`'s boolean was dropped in `bta_close_hatches`, so an engine
  that made one of those names non-configurable would leave the hatch open with
  nothing said; and `exec_control_fd` returned `-1` for a `pipe()` that failed,
  which is the same `-1` that means *no Control was asked for*, so descriptor
  exhaustion lost the debugger's channel in silence while Windows answered the
  same situation with a real exception. **When a helper's sentinel already means
  "nothing to do", a failure needs a different one.**
- **A verb that takes a path takes a string, and the conversion was the bug.**
  `JS_ToCString` converts anything, so `File.Save(undefined, t)` wrote
  `./undefined`, `File.Delete(undefined)` deleted it, and `File.Save(p, rec)`
  without the `Serialize()` replaced the file with `[object Object]` -- all
  atomically and all silent. `bta_file_path` in `bta_sys.c` is the one door the
  file verbs go through now, and `Save`'s text is checked as text. **"The file
  verbs" was half of them until an audit counted**: the fix went through the
  verbs that write a file and left the rest on `JS_ToCString`, so
  `Directory.Make(cfg.Dir)` with the key missing made a folder called
  `undefined`, `Directory.DeleteTree({})` would remove `./[object Object]`,
  and `Database.Sqlite`, `DrawingArea.Save`/`SavePdf` and `Printer.ToFile`
  created files by that name. Every one of them is on the door now (it is
  exported for the three outside `bta_sys.c`). `Exists`/`IsDir` are the one
  deliberate difference: a question about something that is not a path answers
  `false`, which is what it always answered a missing file. The path-part verbs
  (`Path.Name`, `Extension`, `Directory`) still convert -- they never touch the
  disk. The other
  half is the loops: `Exec`'s `Environment`, the client's and `Answer`'s
  `Headers` and the `Query` builder each skipped an entry whose conversion
  failed and left the exception pending, so the child started without the
  variable, the header was not sent, and the error landed on whatever called
  into JS next. **A conversion failure is a refusal from the verb**, not a
  skipped entry; a `Query` value of `undefined`/`null` is not sent; and
  `first` moves only when an entry really went in. The same sweep reached
  `Locale.Text`'s arguments, a list's `Items`, `Add` **with no argument at all**
  (QuickJS pads `argv` to the declared arity, so it appended the text
  "undefined"), a dynamic menu's labels and a switcher's tabs -- and each
  converts everything **before** it touches what it is filling, so a refusal
  leaves the list, the menu or the tab strip exactly as it was. That is the
  `AddNode` rule applied to a conversion: *a value the runtime refuses throws
  with the subtree already half built* is a worse refusal than none.
- **An option's getter that throws is the verb's error too**, and a getter
  is not only a conversion: `exec_apply_options` read `Directory`, found it
  was not a string and dropped it, the getter's exception still pending, so
  the child started in this process's folder with `ExitCode` 0 (reported
  2026-11-14). It now returns false on `JS_IsException` for `Directory`,
  `Environment` and each entry, and `exec_launcher` refuses when anything is
  still pending from the options read before it. **Both verbs read every
  option before the launcher**: `Exec.Wait` its `Input`, `Stderr`, `Timeout`
  and `KillAfter`, and `Exec` its `Stderr`, `KillAfter`, `Timeout` and
  `Control` -- the last three used to be read after the spawn, so a throwing
  getter let the child run on the defaults and waited for the next call.
  `Control` is read once (`exec_control_callback`) and handed to the job, not
  asked again. `Exec.Wait` takes no `Control` and never reads one. A
  lookahead that reads the same option first (`exec_custom_path`,
  `exec_option_directory`) consumes its own throw. **The pending check runs
  before `exec_apply_options`**: with two getters that throw, the first one
  read is the error, not the later `Directory` the launcher applied with the
  first still pending (a `Timeout` was replaced by `Directory`, 2026-11-14).
- **Reading an option runs the program, so what was checked before it is checked again after.** A getter
  on `Store` that called `Abort()` or `Finish()` left `ZipWriter.Add` writing to a closed `FILE`
  (exit 139), and one on `MaxSize` that closed the archive had `ExtractAll` answer 0 files with no
  error. The verb asks its handle's `_this` once more when the options are read, before anything else is
  taken from the handle -- `ZipOptionsRunCode`. It is the options' form of *what C holds across a
  `bta_emit` may be gone after it*.
- **`JS_SetPropertyStr` over a getter with no setter fails, and leaves the
  exception pending** ("no setter for property"). `bta_privilege_init` did
  that to `CanElevate` in every `Task` worker since `Privilege` arrived: the
  getter stayed and answered the system's capability (true on Windows, true
  on Linux with pkexec) where the description promises false in a task, and
  the pending exception went unseen until `Exec.Wait` learnt to refuse one --
  then the first `Exec.Wait` in any task threw it, with an empty stack, the
  sign of a throw from C with no JS frame. (A `testTask` step that fails and
  does not call `next()` ends the sequence: a later step "passing" against a
  broken binary may simply not have run.) **Replace a function-list accessor with `JS_DefinePropertyValueStr`**
  (the entry is configurable), and when a worker misbehaves, print
  `JS_HasException` along `task_build_worker` to find the step.
- **An empty `JS_EXCEPTION` is not a refusal, and in some builds it is a
  crash.** Fifteen methods -- the list and table `Select`/`Deselect`, `Remove`,
  `PickAt`/`ContainerAt`/`LocalPoint`, the editor's `OffsetAt`/`LineOf`/
  `GotoLine`/`Select`/`Mark`/`Unmark`, and `Painter.TextWidth`/`TextHeight` --
  wrote `if (argc < N || JS_ToInt32(...)) return JS_EXCEPTION;`, and the
  short-circuit meant no exception was ever set for a missing argument:
  `lb.Remove()` threw an object with `typeof e === "unknown"` and `e.message
  === undefined`, and a bare C probe against the vendored engine segfaults on
  the uninitialized value. The argc test and the conversion are separate now,
  and the first throws a `TypeError` naming the signature. **QuickJS pads
  `argv` to the declared arity**, so a function that reads `argv[0]` without an
  `argc` check is reading `undefined` -- `TextWidth()` measured the string
  `"undefined"`, which is the `db.Query()` trap one layer down.
- **`bta_to_int` had no range check, and `(int32_t)1e12` is undefined in C.**
  It answered INT32_MIN with GCC on x86-64, which is a number nobody typed. The
  helper refuses past the range now -- `Columns.Width` was read with a bare
  `JS_ToInt32` and took `"wide"` for `0`, and the two are one rule.
- **`Container.Spacing` accepted a negative and GTK read it as four billion.**
  The setter cast its `int32_t` to `guint` unchecked while the sibling setters
  (`Flow`'s `RowSpacing`, `Grid`'s spacings) refused negatives with
  `RangeError` -- three implementations of one gap, one without the check.
  `Spacing = -1` is refused now, with `tests/widgets`' `testSpacing` asserting
  the refusal and that nothing stuck. A new numeric setter that ends in an
  unsigned GTK call wants the same line.
- **`bta_surface_is_box` answers for a *slot*, not for "any box".** The name
  reads as a test anyone can make, and it accepts only a `BtaFixed` with a box
  layout: a plain `GtkBox` a control keeps its own parts in -- a `Switcher`'s
  strip and stack -- is "not a box" to it, so code reaching for one has to test
  `GTK_IS_BOX` itself.
- **`Exec`'s `Timeout`/`KillAfter` cast a double to `unsigned` unchecked, which
  is undefined past what an unsigned holds -- and 0 means two different
  nothings.** `Timeout: 0` arms no guard while `KillAfter: 0` forces at once
  (no graceful wait), so `Infinity` could not become 0 for both: it is clamped
  to `G_MAXUINT` instead, "effectively forever" for either key, and negatives
  stay 0 as before. The `JS_ToFloat64` beside it is infallible -- its input is
  guarded by `JS_IsNumber` -- and says so where it stands.
- **A blocking call waits half a minute when nobody said, because a default
  that never ends is a hang the program did not choose.** `Exec.Wait` and the
  seven `Http.*Wait` verbs freeze the window while they wait, and an absent
  `Timeout` meant forever (R6 of the October audit) -- a child that never ends
  sat there with nothing said and nothing on screen to close. Both now fall
  back to `BTA_WAIT_DEFAULT` (bta.h, 30000 ms) and **`Timeout: 0` is the
  explicit *wait forever***; the callback spellings are untouched, since
  nothing there is frozen. A client's own `Timeout` still speaks when it is not
  zero, and a per-call `{ Timeout: 0 }` outranks it. `tests/widgets` holds the
  opt-out -- the half minute itself is the constant, and waiting it out in the
  suite would cost more than it says.
- **Windows has no process group, and both `Exec` spellings felt it.** A child
  that exits while a grandchild holds the pipe kept the job -- or the blocking
  wait -- alive forever: `sh -c "sleep 30"` with `Timeout: 150` took the whole
  thirty seconds, and `{ KillAfter: 5000 }` waited that long too because a
  timeout `GSource` attached after the private context had been iterated once
  was not woken by its deadline. `Exec.Wait` now assigns the child to a **job
  object** and terminates the job at the deadline, and drives the wait with a
  non-blocking context loop that owns the deadline. **The asynchronous `Exec`
  has one too now** (`ExecJob.win_job`), and waits for the output like POSIX:
  `Timeout`, `Stop()` and `Kill()` terminate the job, grandchild included.
- **On Windows every `Exec` child starts through `bintana-exec.exe`.** GLib's
  GSubprocess has no `CREATE_NO_WINDOW`, and a console program started by a
  GUI program gets a console window of its own: `git` while the IDE opened a
  project flashed one, and so would any console tool a GTK application ran.
  The helper is a GUI-subsystem program installed beside both hosts; it starts
  the real command with the pipes GSubprocess made and `CREATE_NO_WINDOW`, and
  returns its status. Its job keeps `Stop`, `Kill` and `Timeout` reaching what
  the child started, and it waits for that group, not just the leader, so a
  grandchild holding the pipe is still the caller's to end. A bare name is
  resolved on the child's `PATH`, in order: `CreateProcessW` alone searches
  `System32` first and would run the Windows `sort` instead of the MSYS2 one.
  It tries `.com`, `.exe`, `.bat`, `.cmd` like `_wspawnvp`: with only the first
  two, `npm` or any `.cmd` that `g_find_program_in_path` had found answered
  127. A batch file goes at the head of the line by its full path, with no
  application name, so `CreateProcessW` runs it through `cmd.exe /c` itself.
  The child starts suspended and is resumed only once it is in the helper's
  job, so a grandchild cannot start outside it.
  **A bare name is resolved in the parent before the spawn** (`exec_use_helper`,
  `exec_win_search`), on the `PATH` the child will have: the call's own
  `Environment` one -- `PATH`, `Path` or `path`, since Windows' names ignore
  case -- or this process's, **and nowhere else**: not `g_find_program_in_path`,
  which searches the executable's folder, the current one and System32 before
  PATH (`CreateProcessW`'s order), so a `sort` absent from PATH would still be
  System32's. A relative entry (`.`, `bin`) is read from the call's
  `Directory`, as `execvp` reads it after the child's `chdir`, and the answer
  is canonicalised so the helper -- which starts in `Directory` -- runs that
  file. An empty entry is skipped, so `PATH: ""` finds nothing where Linux
  would search the current folder: "current folder" is POSIX's reading of an
  empty entry, not Windows'. An unset PATH (`null`) searches
  `%SystemRoot%\System32` and `%SystemRoot%` -- the system's folders, as GLib's
  default on Linux is `/bin:/usr/bin:.`, **but without that trailing `.`**:
  a tool in the current folder runs with `PATH: null` on Linux and is not
  found on Windows, the same choice as for an empty entry. Not found is `Exec failed: no such file or directory` --
  Linux's sentence, thrown before anything starts. Found travels to the helper
  as an argument of its own, `=C:\...\ls.exe`, ahead of the `+` ones, and the
  name stays at the head of the command line: **the child's `argv[0]` is
  the name**, as on Linux; handing the path over as the command made it
  `C:\WINDOWS\system32\cmd.exe`. `cmd /c echo %CMDCMDLINE%` shows the line as
  it arrived and is the test; MSYS2's tools trim argv[0] themselves, so `ls`
  says `ls:` either way and proves nothing. A batch file is the exception it
  always was: `cmd.exe` is given its full path. The helper's own search is
  only for a caller that did not resolve, and **not found there is 127 and
  never a `CreateProcessW` search**: that search ran System32's `sort` for a
  call whose PATH had none, with `ExitCode` 0 (measured 2026-11-14). A command
  the helper is handed and Windows still refuses to start is the remaining
  127, with `bintana-exec: cannot start the child` on stderr. The lookahead
  reads the `Environment` and `Directory` getters once more than the launcher
  does; a getter with side effects sees two reads. A `Directory` that does not
  exist is left to the spawn, whose refusal names the working directory.
  **The `=` argument is a private protocol between the hosts and the helper
  of the same build**: a new `bintana-gui.exe` beside an old
  `bintana-exec.exe` answers every bare-name `Exec` with exit 2 and `every
  argument must start with '+'`. The installers and the portable tree replace
  `bin\` whole; a hand-copied host must bring its helper.
  **Linux follows the same rule**: `exec_launcher` sets
  `G_SUBPROCESS_FLAGS_SEARCH_PATH_FROM_ENVP`, so GLib looks a bare name up on
  the PATH of the child's environment -- the call's own when it has one --
  after the child's `chdir`, and `argv[0]` is untouched. Without it GSubprocess
  searched the parent's PATH: a tool only the call's PATH named was "no such
  file or directory", and of two of one name the parent's ran (reported
  2026-11-14 from a Linux run). The handle's
  `ProcessId` on Windows names the helper -- the group leader -- not the
  program it started; `Stop`, `Kill` and the exit status still mean the group.
- **GLib's Windows spawn drops an empty argument**, measured on 2.90 with and
  without the helper: `Exec.Wait(["cmd", "/c", "echo", "x", "", "y"])` printed
  `x y`. So every argument handed to `bintana-exec.exe` carries a `+` in front
  (`exec_use_helper`), which the helper takes off and refuses to do without.
  The helper's own quoting writes `""` for an empty argument and doubles the
  backslashes before a closing quote (`"C:\a b\"` read back as `C:\a b"`);
  The quoter is `runtime/src/bta_win_quote.h`, the one copy `bintana-exec`
  and `tests/win-desktop.c` both include: they had been two, and were fixed
  apart once.
  This is the Windows spelling of what POSIX already did -- a child with pipes
  and no terminal -- and it is not the IDE's business: a pure GTK application
  that runs `git` gets the same answer.
- **It used to give up on a clock instead, and that cut living output.** Once
  the leader was reaped with a pipe open, the job was reported 250 ms later.
  Reads are main-loop time and, on Windows, GIO thread-pool time: a line
  callback taking 5 ms got 64 of a child's 200 lines and one taking 20 ms got
  17, with nothing said; inside `tests/widgets` an owed EOF late by 250-750 ms
  made `testPlugin` and `testLibrary` read `undefined` twenty-six times, while
  they passed alone (measured 2026-11-12). A drain that waited for silence
  instead of time fixed the first and not the second; the job object fixed
  both (65 failures to 39, no new ones). **Never ask the pipe from the main
  thread** to tell a grandchild from a late EOF: GLib's Windows pipe handles
  are synchronous, Windows serialises I/O on such a handle, and
  `PeekNamedPipe` waited 29.6 s behind the `ReadFile` a GIO worker had in
  flight, and the debugger's tests fell over with the frozen loop.
- **An option's default was decided by a second reading of the same key, and
  the two readings disagreed about `null`.** `Print`'s reader took `undefined`
  and `null` alike for "not given"; the line that makes `To` default to the
  last page asked again, and asked only about `undefined` -- so
  `{ Pages: 5, To: null }` printed page 1 and said nothing. The reader answers
  whether the key was given now, and the default is decided once, beside the
  others. **A default that depends on another option is the one to look at**:
  it is the only kind that cannot live in the variable's initialiser, and so
  the only kind tempted into a second look.
- **Never quote a GLib message in an error.** `err->message` is translated into
  the desktop's language: on a Spanish desktop a corrupt stream said *Datos
  comprimidos no válidos*, and an error that reads differently per machine cannot
  be matched by a program or pasted into a report -- the `http_kind_for` lesson
  again. The sentence is ours and names the byte where the member starts.
  **And it was never only Gzip** (D5 of the October audit): `File.Load` of a
  missing file answered "No such file or directory" on one desktop and "No
  existe el fichero o el directorio" on another, and the same for `Exec`,
  `Http`, `Picture`, `Printer`, every media failure -- **GStreamer translates
  its messages too, measured**: "Resource not found." against "Recurso no
  encontrado." -- and the `g_strerror` spellings. `bta_gerror_text` builds the
  sentence out of the domain and the code, from the pairs the runtime's verbs
  meet; a pair it does not know is still named by its domain and code, and
  `bta_errno_text` is the same table for `errno`. Two messages deliberately
  stay as they are: the editor's search error and the `Terminal`'s `LinkPattern`
  are pcre2's own text -- English on every desktop, measured -- and libxml2's
  carry the line and the column of the document, which no table can replace.
- **`g_object_ref(NULL)` is a critical and carries on, which is how a wrong
  branch stays invisible.** `Split.Reorder` ref'd both halves before unparenting
  them, and a split with **one** half is ordinary -- it is what one looks like
  after the first child is dropped, and reordering the remaining half is
  documented API. The reorder itself came out right, so nothing looked broken;
  the price was two `GLib-GObject-CRITICAL`s that the runner prints and does not
  count (`tests/runner/Main.js`'s `NOISE` filters warnings only, and no script
  sets `G_DEBUG=fatal-criticals`), and an abort for anyone who does set it.
  **A green run is not a quiet one — read the output when you touch ref counts.**

## Classes, names and loading

- **And it happens to methods too, which is worse: the base one stops being
  callable.** `Split.Resize` lasted one test run -- `Widget.Resize(w, h)` is a
  method every control has, so an accessor of that name on a subclass shadowed
  it on the prototype and the designer went down with `cannot read property
  'Children' of null`, four hundred lines from the cause. It is `Grows` now.
  The check is mechanical and worth running before naming anything:

  ```sh
  # every subclass property that shadows a base one, and whether the kinds differ
  grep -n 'JS_C\(GETSET\|FUNC\)' runtime/src/bta_widget.c   # the base table
  ```
- **A subclass property that shadows a base one breaks silently, and only
  sometimes.** `TreeView.Expand(key)` shadowed `Widget.Expand`, the layout
  boolean, on the prototype -- and worked, until a `.form` assigned `Expand:
  true`, which put an own boolean on the instance and made the method vanish.
  Check a new name against `bta_widget_base_props` before using it; the tree's
  is `ExpandNode` for this reason.
- **A new method on `Widget` goes against every subclass's property names, not just
  `bta_widget_base_props`.** `Fill()` is called `Fill` and not `Format` because
  `Format` is already a `DatePicker` property -- and a method that shadows a
  property works until a `.form` assigns it, which puts an own value on the instance
  and makes the method vanish. That is the `TreeView.Expand`/`ExpandNode` trap, and
  it costs nothing to check first.
- **Assigning over a method throws now.** `bta_seal_methods` makes every
  public method (a capital) on each class's prototype not writable, after
  forms.js's `mixIn`s. `class` still defines its own; only an assignment --
  a `.form` property, a control's name bound on its form, `x.Fill = true` --
  is refused, with `TypeError: 'Fill' is read-only`. The suite had two that
  had passed for months: a test assigning `split.Fill = true` (laying out
  nothing) and a label named `On` (its form lost `On()`).
- **A name collision is asked of the `.form`'s own class, not of `Form`.**
  `Component` extends `Container` and has no `Rows`, so a component's `Rows`
  panel binds -- and `lib/check` reported `lib/propertygrid` as
  `error: Rows is also a method of Form: the form will not load` for a library
  that loads and runs, while the loader (which refuses a *form* with such a
  name, with a `TypeError`) accepted it. `Check.formBase` walks the project's
  `class X extends Y` declarations (`Names.classTree`) to the first class the
  runtime answers for, and the row is about that class. `tests/check.sh` walks
  `lib/` and `ide/` now, which is what would have caught it.
- **A subclass method that shadows a base one is a verb the base loses, and
  `api.sh` cannot see it.** Six controls -- `ListBox`, `RowList`, `TreeView`,
  `TableView`, `Notebook`, `Switcher` -- answered `Remove(index)`/`Remove(key)`
  while every control's own `Remove()` detaches it from its parent, so a
  `ListBox` could not be taken out of its container by the documented verb, and
  `Remove(key)` and `Remove()` read as one thing. It is the `Expand`/`ExpandNode`
  trap again, and the check was blind for the same reason: the `Remove` row under
  `Widget` in `controls.md` "covered" the six, because `api.sh` asks whether a
  name is documented *somewhere* and not under its own class. The item verbs are
  `RemoveRow`/`RemovePage`/`RemoveNode` now -- one word per meaning, each naming
  its address -- and `Remove()` detaches on all six, which `Removal` asserts.
  **When a subclass needs a member the base already has, the subclass member is
  the one that gets a new name**; check the base table before naming it
  (`grep -n 'JS_C\(GETSET\|FUNC\)' runtime/src/bta_widget.c`). `tests/api`
  checks it now, and is deliberately no wider than the mechanical half: a
  property answered by a method (or the reverse), or two methods declaring a
  different number of parameters, fail the check. A property over a property is
  legitimate -- `Split.Arrangement` narrows its `Fixed` slot on purpose -- and so
  is an override with the same signature (`Form.Show` over `Widget.Show`), which
  is what the five pairs it found are.
- **A base property arrives on every subclass, and where it means nothing it
  lies.** `Container.Homogeneous` carries out the value on the box, grid or flow
  the container is arranged as; on a `Switcher`, `Notebook`, `Overlay` or
  `RowList` no branch matches, so the setter returns success and does nothing —
  and the getter answers `false`, which for a `Switcher` is a lie: a `GtkStack`
  is homogeneous until told otherwise, and that is where *swapping a page does
  not resize anything around it* comes from. Measured: `switcher.Homogeneous`
  read `false` while a `Position` of 30 clamped to the far page's minimum (200).
  `Widget.PropertyNames` lists it for those classes, so the property grid offers
  the dead checkbox. The fix, when something needs it, is the property where it
  means something (`Switcher.Homogeneous` over the stack is the one the IDE
  wants, a stack that follows the page on screen) -- never an exemption in
  `PropertyNames`.
- **A console project could make a widget and dump core.** A project declaring
  `main` never calls `gtk_init`, so `new Panel()` reached
  `gtk_css_static_style_get_default()` with nothing initialised and the process
  died with no message at all -- found while testing something unrelated, and
  costing a `gdb` backtrace to identify because there was nothing to read. It is
  a refusal now (`bta_ctor`): *a project with a `main` has no display, so it
  cannot make widgets*. The core `bintana` goes further and does not install the
  class at all for a `main`: the metadata document is loaded only for `check`,
  so the answer there is the language's `ReferenceError` and not a stub.
- **A `startup` project reaches the graphical host by `exec`, and the decision
  must stay cheap.** `bta_project_has_main` reads the top-level object of
  `project.btp` for a string `"main"`; a QuickJS context must not exist yet, or
  a window project pays to start the language before GTK. `$BINTANA_GUI`, then
  `bintana-gui` beside the binary; never this process itself, which would exec
  forever. `execv` carries every word, descriptor and
  the exit status, which is what a runner reads.
- **A library is a directory, and the runtime finds it one hop from its own
  binary.** `"uses": ["charts"]` in project.btp resolves over the project's
  `lib/`, `$BINTANA_LIB_PATH`, `~/.local/share/bintana/lib`, `<bin>/../lib` (the
  source tree), `<bin>/../share/bintana/lib` (installed) and `/usr/share`. The
  two binary-relative ones are the same hop because `bin/` and `share/bintana/`
  move together under `--prefix` and `DESTDIR` -- the argument `tools/bintana-ide.in`
  already made for the launcher, now inside the runtime. **A library's forms are
  indexed with the project's** (`form_path` in `bta_form.c`), which is the part
  that makes `"type": "Chart"` work in a `.form`; forgetting it would have looked
  like the class loading and the form silently not. The search is published in
  **both directions** and neither belongs anywhere else: `Runtime.LibraryPath`
  resolves one name, `Runtime.Libraries` says which names there are, and both
  walk `bta_library_candidates` in `runtime/src/bta_project.c`. **That file is
  also the core's**, so the project manifest, `uses` and the load order
  have one definition in `bintana` and `bintana-gui`; do not add a GTK call
  there, and do not grow a second search in either host. The IDE ticks libraries
  in its project dialog off the second; a copy of that path in JavaScript would
  be the copy that goes stale, because the C one is what every program runs.
- **In a console project, an asynchronous `Exec` says nothing while you poll
  with `Exec.Wait`.** Line and exit callbacks arrive on the default main
  context, and `Exec.Wait` iterates a private one — so a `for` loop that waits
  by blocking never gives the loop a turn, and the handle's `Running` stays
  `true` and its output stays empty however badly the child failed.
  `tests/install` was written that way first: two of its assertions could not
  fail, and an IDE that exited instantly was reported as running and silent. The
  shape that works is `tests/runner`'s — start the child, return, and let a
  `Timer` (or the exit callback) carry the rest.
- `.js` load order matters when one project class extends another. `sources` in
  `project.btp` fixes it; creating a form from the IDE registers it there,
  and without that entry the class silently never loads.
- Callers legitimately pass `w->name` back into `bta_widget_bind`; copy before
  freeing.
- **`Exec.Wait` used to stop at the first NUL, and nothing said so.** It was
  built on `g_subprocess_communicate_utf8`, which hands back a C string: a child
  whose answer contains a NUL had everything past it silently thrown away. That
  is exactly the tools this call exists for -- `git status -z`, `find -print0`,
  `xargs -0` all separate records with the one byte a file name cannot hold, so
  one file name with a space in it read fine and a *list* of them read as one
  entry. It captures `GBytes` now and builds the string with `JS_NewStringLen`.
  Two things that came with it: the bytes spelling of `communicate` **asserts**
  on a NULL stdin buffer where the utf8 one accepted it, so an empty `GBytes` is
  passed (every child has had a stdin pipe since `Write`); and a child whose
  output is not valid UTF-8 no longer fails the call, which is a widening and
  not a loss.
- **A `"Deleted"` from `File.Watch` does not mean the file is gone.** It means
  something happened to that path, and plenty of programs rewrite a file by
  taking the old one away and putting a new one there -- `git restore` among
  them, which is how discarding a change came to report *ClientsForm.js is no
  longer on disk* about a file that was sitting right there, restored. The
  runtime now holds a deletion for `WATCH_SETTLE_MS` (200 ms): if the path is
  back by then, the pair is one `Changed`, which is what an atomic save on
  Windows (`DELETED` then `CHANGED`, or a bare `CREATED`) deserves. A
  `"Deleted"` that survives the settle still means *at that moment*, not
  necessarily forever; the disk is the answer, and asking is one
  `File.Exists`. The same shape as every other trap in this list: a flag
  believed instead of a fact looked at.

`bta_lookup_global` -- what `startup`, a `.form`'s `type`, `Task.Start`,
`Widget.New` and the class questions all go through -- read the **global object
first** and fell back to `JS_Eval` only when it had nothing by that name. A
top-level `class` is a lexical binding and not a property of `globalThis`, so
every global the runtime installs beat the project's own declaration, and the
program did not start. Found by adding the global `Probe`, which two
`tests/widgets` fixtures were already called (they are `Showcase` and `Slab`).

**And a qualified name it cannot walk is `undefined`, not a throw**: `Nope`
throws a `ReferenceError`, `Nope.Thing` (or `Desktop.Nope`) answers
`undefined`. `Widget.Members` took that `undefined` for a class with no
members and answered `[]` -- and `Check.formBase` in `lib/check` asks
`if (Widget.Members(at))`, which an empty array passes. So in the graphical
host, where the check never runs `Gadgets/Stepper.js`, a `.form` of class
`Gadgets.Stepper` got that class as its base, `Widget.Member` refused it, and
`bintana-gui check tests/widgets` exited 1 while the console check said 0:
`tests/headless.sh` was red on 0.4.0-rc2. `Members` now treats a resolved
`undefined` or `null` as not defined (the catalogue still answers a type no
global holds). A caller of `bta_lookup_global` with a dotted name checks for
`undefined` itself.

**It failed two different ways, and the second one points nowhere near the
cause.** A global written in C (`File`, `Probe`, `Field`) gave `startup class
'File' not found`, for a class that was there, loaded and evaluated. A global
the prelude makes (`Timer`, `Record`) gave `TypeError: not a function` from
inside `Form`, in an error dialog that kept the process waiting -- the lookup
found the runtime's object, and building a form out of it is what failed.

A bare name is now `JS_Eval`'d, which is JavaScript's own order: the lexical
declaration, then the global property, and a `ReferenceError` for a name that is
neither -- the same error the fallback always threw. A qualified name
(`Designer`) is still a walk down properties. **Nothing got slower**: every
caller asks the class table first, so `Button` and `Label` never arrive here,
and the names that do are a project's or a library's, which always went through
`JS_Eval` before. `tests/widgets`' `ClassNamedLikeAGlobal` runs three children
-- a startup class called `Timer`, one called `File`, a `.form` control whose
type is a class called `Probe` -- and is four reds out of five on the old lookup.

**The lesson for adding a global still stands, smaller**: the project's class
wins now, but a name the runtime publishes is a name a program cannot reach
while it declares its own, so `grep` the whole tree -- `examples/`, `tests/`,
`lib/`, not only `runtime/` -- before installing one.

**A C helper that promises `undefined` for anything must not ask for a property
first.** `own_property` in `bta_widget.c` is documented as *an absent property
and an object that will not answer are the same answer*, yet it called
`JS_GetOwnProperty` on whatever it was handed. That function throws
`TypeError: not an object` for a non-object and leaves the exception **pending**
while `own_property` returns `undefined`. `signature_at` asks for the
`Signatures` static of a class that has none -- `Timer`, like most classes -- so
`Widget.Members("Timer")` poisoned the context for the next call. It usually
looked fine because the walk's next property read consumed the exception; in
the IDE, after Run, the live pass's `Widget.Members("Timer")` threw at `Members`
with the JavaScript `catch` skipped (`finally` still ran), and the editor
stopped. `own_property` now returns `undefined` for a non-object before asking.
`tests/widgets`' `ClassIntrospection` asks `Timer` with the `Sources` option an
editor passes, which is the same `signature_at` fallback; the rerun that proves
it is the IDE's Run on the form-scope probe, not the console.

**A second run of a `singleInstance` project is a `GApplication` remote on
Linux/macOS, and three details were measured rather than assumed.** The id is
the bus name, so `"singleInstance": true` without an `"id"` is refused at load
(as is a value that is not `true` or `false`: `"yes"` read as false is two
windows where one was asked for). The second process cannot call into the
first, so the first exports an action, `bta-second-instance` with parameter
`(sas)` -- the second's working directory and its `Arguments` -- and the second
activates it:
*(1)* the action has to be added **before** `g_application_register`, which is
when the bus learns what the application has; *(2)* after sending it, the
second goes on into `g_application_run` like any application -- on a remote
that activates the first (so its window comes forward) and returns, and it is
the call that unregisters from the bus: unreffing the application by hand
instead is what GLib answers with *did not unregister from D-Bus before
destruction*; *(3)* that remote activation reaches the first's `activate`
signal, which would have built a second startup form, so `on_activate` is
guarded by `app->activated`.

**Windows has no session bus, so there it is a local mutex and a named pipe.**
The first run creates `Local\BintanaSingle-<id>` and serves
`\\.\pipe\bintana-single-<id>` on a thread; a second run sees
`ERROR_ALREADY_EXISTS`, writes one length-prefixed `GVariant` `(sas)`, waits for
the byte that says it was taken and exits `0`. The server hands it to the main
loop, which calls the same
`Application.OnSecondInstance`, so the program sees one API. It is a form
application's property, as it is on Linux: a `main` project has no window to
raise and keeps every run separate. `tests/widgets`' `SingleInstance` runs two
real processes under `dbus-run-session` on Linux and a real first/second pair
on Windows; it is skipped only where neither exists. The window is raised
**after** `Application.OnSecondInstance` returns, always: a handler that opens
a file wants the window, and the one that does not is not hurt by it.
Three moments lost a second run there, or shut it out (2026-12-30), and
`SingleInstanceMoments` holds each open:
*(1)* **the first still starting.** The pipe's thread delivered with
`g_main_context_invoke`, which runs the callback *on the calling thread* while
nobody owns the main context -- before `g_application_run` -- so the program was
reached from another thread, with no form to hear it, and the second left `0`: 8
of 16 pairs started within 375 ms of each other under Wine, none since. The
thread only queues a source now, and a run that comes before `Form_Open` is over
waits for it, on both platforms. *(2)* **A client that connects and says
nothing** held the only pipe for ever: it has two seconds. *(3)* **The first
leaving.** With no byte the second starts again from the mutex, finds it gone and
is the first; it left `0` with nobody listening. A program too busy to take it
for two seconds is answered for: the run stays in line.
**`Path.Join(dir, "/abs")` is `dir/abs`**, not `/abs`, which is what the
documentation's example first got wrong.

**`Desktop.Shortcut` is the Windows user-application install, and the record is
not beside the shortcut.** `Write` puts a `.lnk` in
`%APPDATA%\Microsoft\Windows\Start Menu\Programs\Bintana`, with the project's
id as its `System.AppUserModel.ID` and the target as `bintana-gui.exe` when
that sits beside `bintana.exe`; the Start Menu folder is a menu, so the sidecar that
`Installed`/`Read` use is `%APPDATA%\Bintana\apps\<id>.shortcut` instead of
another file in it. `Notification` now leaves an existing `.lnk` alone rather
than replacing an installed application's chosen name and icon with its own
generic one. `Apps.install` turns a project PNG into an `.ico` under
`Application.ConfigDirectory/shortcuts` (a `.svg` or a theme name leaves the
target's own icon); `Apps.uninstall` removes that generated `.ico`, and only
that one. `tests/widgets`' `DesktopShortcut` and `tests/ide`'s `apps` phase
hold the two halves.

## The prototype every object inherits is closed at boot

`bta_close_hatches` ends with `JS_PreventExtensions` on `Object.prototype`, in
every host and every worker: **not `freeze`**, so an existing member can still
be replaced, and **irreversible**. It runs after the prelude (which replaces
`toLocaleString` there first) and before any project or library, so the one
thing it refuses is a program or a library adding a name -- the polyfill whose
key every `for...in` in the program would then recite. Project code is strict,
so the assignment throws where it is written.

**It used to be a verb, `Application.ProtectPrototype()`, and nothing called
it.** The reasoning was that an irreversible step belonged to a host about to
load code it did not write; but the language already has no way for a program
to lock or reopen the prototype, and no code in the tree wrote to it, so the
only caller the verb could have was every program. The verb went with a row
(2026-12-01).

**A test that writes a probe onto `Object.prototype` cannot exist any more**,
which is the point. `testCuratedLanguage` asserts the write throws, and
`testClosedPrototype` asserts it in this process and in a console child, the
way the ApplicationId and module tests run theirs.

## The prelude is one scope

`rad.js` and `forms.js` are scripts evaluated into one global scope, so a
second top-level `function` of a name **replaces** the first in both files,
before any line runs -- no error, no warning. A `sameValue` added for
`Table.Update` replaced the serialiser's and `.form` files began writing every
default; the failures surfaced in `report` and `widgets`, far from the change.
`tests/api.sh` now counts the prelude's top-level names and refuses one
declared twice. Name a helper for what it compares, not for comparing.

**Ask who answers an event with `bta_has_handler`, never by spelling the name.** An
event has two roads, the control's `On` and `<name>_<event>` on its form. The
editor's completion looked on the form alone before asking, so
`On("Complete")` was accepted and never called. `tests/api.sh` refuses a C file
that spells one, and `OnEveryEvent` in `tests/widgets` holds every event of every
class to its `On`.

**forms.js is one block now** (2026-11-13), so its helpers are its own: a
`function` in a strict block is the block's, and thirty-one names --
`mixIn`, `applyNode`, `showError` and the rest -- stopped being globals a
program could call, replace or be offered by completion. `rad.js` is still one
scope with the program. What forms.js publishes it publishes by assignment;
the three functions C calls (`showError`, `showPrintPreview`,
`rememberWindow`) reach C through `formsHooks`, a hatch `bta_close_hatches`
deletes, and C asks `bta_forms_hook(ctx, name)`. **A new helper C must call
goes in that object**, not on the global object. The symbol pass still reads
the block's classes and prototype assignments, so `Widget.Members` keeps
their `Doc`; it no longer reports the block's plain functions, which are
not members.
- **`bta_to_int` takes `null`, `""` and `true` for 0, 0 and 1**, and cuts a fraction,
  because a property has always been assigned that way. An argument somebody computed
  goes through `bta_to_whole`, or `bta_to_amount` where a fraction means something:
  `Day.Add(date, undefined)` was the same date and `Decimal.Round("abc")` rounded to
  units.
