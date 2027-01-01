# Testing

```sh
./tests/run.sh                          # all seven projects, 15331 assertions
./tests/run.sh widgets                  # one project
./tests/run.sh widgets record           # one test of it
./tests/run.sh ide designer             # one project, stopping after a phase of it
./tests/run.sh ide list                 # what it can be asked for
./tests/check.sh                        # every project's `bintana check`, no window
./tests/check-strict.sh                 # ...and the IDE and examples with warnings failing too
./tests/platform.sh                     # Environment.Platform against the host's hardcoded tag (Linux, Windows, macOS)
./tests/keyring.sh                      # the File provider: 0600 under 0700, no temporary
./tests/spell.sh                        # Spell on dictionaries and a personal word list of its own; needs liblanguage
./tests/windowing.sh                    # with a window manager (xfwm4 on Xvfb): popovers go with the window's turn, `Focused` and `ActiveForm()` behind another application
./tests/odbc.sh                         # Database.Odbc through real drivers: 190 checks, and examples/invoices on both engines
./tests/pack.sh                         # lib/package, the packaging step's output: 196 assertions
./tests/headless.sh                     # the metadata host: no toolkit in the link, the same Widget.* answers
BINTANA=/other/bintana ./tests/run.sh
TIMEOUT=2400 ./tests/run.sh             # a slower machine than the one this was written on
BTA_TEST_SLOW=3 ./tests/run.sh          # ...and the waits inside a project scaled too
BINTANA_PROFILE=/tmp/caps ./tests/run.sh
                                        # a Sysprof capture per project, under /tmp/caps
HEADLESS= ./tests/run.sh                # ...on your own screen; see below
```

**The suite runs on a virtual display by default**, and `HEADLESS=` — empty, not
`0` — is the way back to a real screen for the questions that need one. It used to
be the other way round, and the prefix was written first in every example here:
the runner falls back to `xvfb-run` only when there is **no** `DISPLAY`, which is
the CI case and never the desktop case, so the bare command on a machine somebody
is using opened the suite over their work and took the keyboard for a minute.
That happened five times, every one of them by somebody who knew the rule — which
is the argument for a default rather than a rule. `tests/asan.sh` had reached the
same conclusion first, and both now export `HEADLESS=${HEADLESS-1}`: with `-`
rather than `:-`, so that an explicitly empty one survives and the way back
works.

**And each project gets a session bus of its own**, started inside `xvfb-run`
from a configuration with no service directories (`privateBus` in
`tests/runner/Main.js`). A virtual display is not a private session: the
portals, the launcher behind `Desktop.OpenFile` and the notification daemon
are all reached over the session bus, and on the developer's bus they draw on
the developer's screen. On 2026-12-01 the journal showed `tests/widgets`
D-Bus-activating GNOME Builder at every run and a print-portal dialog on the
real desktop, from two tests that had been told to isolate themselves and had
not. Now nothing on the bus can be activated: a call to the portal fails at
once and GTK draws its own dialog on the virtual display, which is what CI,
with no desktop at all, always did. What a project *owns* on the bus still
works (`singleInstance`). The runner refuses to start without
`dbus-run-session` rather than fall back to the developer's bus. GTK's own
settings live in memory for the run (`GSETTINGS_BACKEND=memory`): the file
chooser and the colour chooser used to write the developer's dconf, through
a service the private bus does not have.

**Windows has no `xvfb-run`.** There `run.sh` honours `HEADLESS=1` with a
private `CreateDesktop` desktop instead (see
[Windows](#windows-where-the-suite-gets-a-desktop) below), and falls back to the real
screen, with a sentence, only when it cannot build that helper. The same
checkout may have `tests/ide`'s `.form` symlinks written as text files when Git
could not create links (Developer Mode off); `tests/check.sh` says so and skips
that one project rather than reporting twenty JSON errors. `tests/check.sh` is
also the project pass the Windows CI runs, because it opens no window.

**The suite runs with `LANGUAGE=C`**, because its assertions are English and a
shipped library may carry a catalogue — `lib/check` does, for the accessibility
findings. A test that is about translation sets the language itself, in the
child it starts or in the project it writes; the suite must not inherit the
machine's answer.

The second argument goes through to the project as its own second argument — the
first is always the runner's pid, which the projects use to name their scratch
directories. What a project makes of it is its business: `tests/ide` reads it as a
phase to stop after and `tests/widgets` as the tests to run, which is why the two
answer `list` differently.

The tests are **Bintana applications, not a harness**. Each one prints
`N passed, M failed` and quits with a non-zero status on failure; the runner runs
them under a per-project timeout and reports. A test project is a directory under
`tests/` whose `project.btp` does not declare `main` — there is no list to add a
new one to.

**And the runner is one too.** `tests/runner` is a console project -- `"main"` in
its manifest, so it opens no window and needs no display, which is what lets it be
the thing that decides whether the suite needs a virtual one. `tests/run.sh` is
the ten lines of shell that cannot be: finding the binary and saying so when there
is none is the one job that has to work when the runtime does not, and a runner
written in Bintana cannot be what tells you that Bintana will not build. Past
that it hands over, and the binary it chose is the binary the runner reports as
its own -- there is no path passed down and nothing that can disagree about which
build ran.

**What the runner filters, it filters from the start of the line**, and that is
worth a sentence because the coarse version cost two full runs. GTK's portal
chatter and Mesa's complaint about a display with no GPU say nothing about the
runtime, so the runner drops them; matching those words *anywhere* in a line also
drops a test's own failure report, because `tests/ide` says what a check saw by
quoting the log view and the log view had `libEGL warning` in it. The summary
read `2 failed` with nothing above it naming them, and running the project
directly -- outside the runner -- is what showed the two lines existing all
along. A filter aimed at the toolkit must not be able to swallow what a project
says *about* the toolkit.

**And what the runner cannot fail on is a GLib critical.** The filter drops
warnings; a `GLib-GObject-CRITICAL` is *printed* and then counted by nothing,
because pass or fail is the child's exit status and a critical does not change
it. No script sets `G_DEBUG=fatal-criticals` either. That blindness is not
theoretical: `Split.Reorder` called `g_object_ref(NULL)` twice on a split with
one half, the reorder came out right, and two criticals went past on every green
run for as long as nobody read the output. **So read what a run printed, not
only what it counted** — and if you are touching reference counts, run it once
with `G_DEBUG=fatal-criticals` by hand.

**A sanitized build is not just slower, it is shallower.** The stack budget
`JS_SetMaxStackSize` sets is a number of bytes, and AddressSanitizer's frames are
about ten times fatter -- so the same budget that walks a hundred levels of widget
tree ordinarily walked ten under the sanitizer, which is the exact depth of the
IDE's own window. `tests/ide` was red there and green everywhere else for that
reason alone. The budget follows the build now, and `tests/widgets`'
`DeepSerialize` is the assertion that says so in whichever one is running.

The hang guard is `Timer.After` and `Kill`, which is where the shell's `timeout`
went. It sends SIGTERM and then SIGKILL five seconds later, to the child's whole
**process group**: killing `xvfb-run` alone left its X server orphaned to init
once per timeout, and the survivor held the output pipe open so the last of the
project's output was never read. See [`runtime-api.md`](https://github.com/getbintana/bintana-docs/blob/main/docs/runtime-api.md#exec). That timeout is a guard against a
hang -- an uncaught throw in `Form_Open` aborts before `Application.Quit` and the
project would sit there forever -- so it has to stay well clear of how long a
project legitimately takes: `tests/ide` drives the whole IDE and takes **between
6m50 and 10m24 here**, twice that under a sanitizer -- which is 95% of the whole suite's wall
clock, against 8.8 seconds for `widgets` and about 3 each for the other three, so
running the projects in parallel would buy nothing. The guard is 1200 because it
was 300 and then 600 and a passing run tripped each. `TIMEOUT=<seconds>` overrides it, and
`tests/asan.sh` raises it on its own. A guard set just above the real time makes a
slow machine look like a broken one. **And the runner prints what each project
cost with its result** — `== widgets passed in 9.0s` — so the next time that
guard needs measuring, the number is read off a run instead of remembered. There is no framework to learn: `check`,
`eq`, `neq` and `throws` are ten lines at the top of each project.

**Not the same ten lines, and it is worth reading them before writing a test.**
Each project has the helpers it needed and no others: `tests/ide` has `check`,
`eq` and `neq`; `tests/widgets` and `tests/markdown` have `check`, `eq` and
`throws`. Reaching for one a project does not have is not a red line, it is a
`ReferenceError` in the middle of a phase -- which reads as a hang, since the
phases after it never run and the window never closes. `check` and a `try` is
what a project without `throws` writes instead.

Everything needs a display, and that is deliberate: a test that does not go
through GTK proves nothing about a GTK binding. It does not need *your* display,
though — with no `DISPLAY` or `WAYLAND_DISPLAY` (`Environment.HasDisplay`, which
is a question about the environment and not about the runner, since the runner
never has one), it falls back to
`xvfb-run` (with the cairo renderer, since a virtual display is the least likely
place to have a GL context), which is what makes the suite runnable over ssh and
in CI: `.github/workflows/ci.yml` installs the dependencies plus `xvfb` and runs
`./tests/run.sh` unchanged. A step before it runs `./build/bintana check
--strict ide` and every project under `examples/`, with no display at all — the
checker is a console project, so that step is also the answer to how an
application's CI uses it.

**`tests/ide` on Windows is a workflow of its own, started by hand**
(`.github/workflows/windows-ide.yml`): the `windows` job of `ci.yml` runs `smoke`
and `widgets` only. It stops when the project's `.form` symlinks came out as text or
there is no `git`, since the suite skips both without a red line, and
`BTA_TEST_TRACE=1` prints each phase as it starts, so a hang says where. A crash
says where too: `G_DEBUGGER` has GLib call gdb when a program faults, and
`tests/win-crash.gdb` writes its stacks, which `tests/win-crash.sh` publishes as
annotations of the run.

`liblanguage` is optional at build time, so the jobs that build the runtime keep
its no-library branch. A **`spell`** job builds PCRE2 10.50 and the pinned
liblanguage 0.6.0 with its language data, installs them, verifies that CMake
found liblanguage, and runs `tests/spell.sh` plus the `Spell` and `Grammar`
widget tests against that build. The **`package`** job builds the shipped copy
with `tools/liblanguage.sh` — PCRE2 10.50 static inside a pack-only liblanguage
0.6.0, plus the Spanish pack — and probes the staged tree's Spanish words and
grammar before creating the archive. The Windows package does not carry it:
liblanguage 0.6.0's release tag has no Windows port yet.

## The seven projects

| Project | What it covers |
|---|---|
| `tests/smoke` | The `.form` loader, event dispatch, the basic controls, nesting, the shipped libraries loaded together, a console program's exit status (an uncaught error ends 1, `Application.Quit` outranks it), and `bintana check` end to end (a broken project exits 1 and says why, the same findings as JSON, warnings pass unless `--strict`, `--fix` adds the caption's `For` and leaves a clean pass, `--components` answering for the components it names and not for a type called `constructor`, which once made the file's check one false error, and a clean project prints nothing), **platform source variants** (`testPlatformSources`: `Foo.<platform>.js` overrides the plain file, the other platforms' variants are never parsed, library sources resolve the same way, `Environment.Platform` is the same tag, and `bintana check` ignores foreign variants and accepts a logical `sources` entry satisfied by a variant), and **a program quitting with tasks blocked in `Exec.Wait`** -- handed their token or not -- ending at once and leaving no child (`testTaskTeardown`: 4.5 s and two live `sleep`s when teardown raised neither signal) |
| `tests/widgets` | Containers, `Arrangement`, `HAlign`/`VAlign`, boxes and splits, **text files with the encodings Windows editors write** (`TextEncodings`: a UTF-8 BOM in `project.btp`, UTF-16LE in `project.btp` and `.form`, UTF-16LE and UTF-16BE in `.js` and `File.LoadJson`, UTF-32LE/BE in `File.Load`, while `LoadBytes` keeps its bytes), **a save reported once and a real delete after the settle** (`FileWatch`, now on Windows too), **two real Windows processes handing a run over** (`SingleInstance`: a local mutex and a named pipe, the second's arguments and directory at the first's `OnSecondInstance`), **a Windows Start Menu shortcut** (`DesktopShortcut`: writes, reads and removes a `.lnk` with its AUMID under a scratch `APPDATA`), **an address handed to the desktop** (`DesktopOpenUri`: the refusals, and a child with no session bus, `GDK_DEBUG=no-portals` and XDG directories of its own whose only handler for a made-up scheme writes down the address it was given, `&`, `%20` and `#` included -- never a real `https:`, which would reach the person's own desktop), **the Windows Event Log** (`Logger.Target = "EventLog"` takes where the platform has it or is refused rather than becoming a file named `EventLog`), **a privileged helper** (`Privilege`: the facts, the refusals for an undeclared or outside helper, and the `--privileged` guard; the OS dialog is by hand), **text typed into a drawing through the input method** (`DrawingInputMethod`: a child with `InputMethod` on hears `a`, Space and a dead acute plus `e` as three `TextInput`s, `é` among them, and Ctrl+B, BackSpace and Return as keys; with it off, every press is a key), **where a caret is drawn** (`Metrics`: `Text.Caret` at the start, the end, an empty last line and a wrap, and through markup), a `Message` that is **a window titled with the application's name, closed by a real Escape, whose `done` runs then** (`MessageWindow`: a child shows one and quits from `done`, a second quits with one still open and ends with its own code instead of aborting over a held callback, and the console host prints it and runs `done` at once), a `Scroller` that **leaves the view where it is when told not to follow the focus** (`FollowFocus`: a focused panel wider than the view sends one that follows to its far edge, and one with `FollowFocus = false` stays at 0 -- the designer canvas's jump), a `Scroller` that **fills the room it is given and scrolls when it cannot** (`FillScroll`: the default `Fixed` slot leaving its content at its own size, and the same declarations arranged handing it the view's width and height, and then scrolling once the content asks for more than there is — which is the pair a missing container was reported for, and three of its assertions go red with the `Arrangement` taken away), **the declared size as the anchor origin on every surface** (`testAnchors`/`testBoxAlign` and the `Tile` component: a `Panel` a box stretched anchors its children against the size it was declared at — a `Fill` child drawn as big as it takes the whole cell, a `Center` child moves half the slack — while a surface that declared nothing still falls back to its first allocation; `ISSUE-fixed-fill-child` was a component that kept its drawn 180 inside a 640 cell), `Notebook`, `RowList`, `TreeView`, both editors and the source one's search (including the offset/index crossing: `Offset`/`OffsetAt` in characters against `LineOf`, which converts a search's UTF-16 index exactly with the separator model GTK draws, and the same pair on `Text`), **the reindenter** (`Format`: a brace in a string, comment, template or regex is not a brace, `case` bodies and nested switches, a call's arguments and an object's properties, the selection and not the file when there is one, one undo and one `Change`, and a read-only editor refusing), the source editor's **underlines** (`Diagnostics`, read back from the buffer's own tag: a length past the end of the line stops there, a column past it and a parser's *unexpected end of input* one past the last character underline the last character, an empty line the last one above -- they ran on through the lines below, landed on another line, or were dropped), radio grouping, the value controls (`Slider`, `ProgressBar`, `DatePicker`, `Calendar` and its marks, `ToggleButton`, `Switch`), multiple selection, menu items that hold a state, **a window of only its contents** (`testFrameless`: `Decorated` and `DragToMove` reading back and saved only when asked, and then a child dragged through the X server with `xdotool` — a click on the form moves nothing and is still a `MouseDown`, a drag on it moves the window, a click on a `Button` presses it once, a drag that starts on the button moves the window as a header bar does and is no click, and a drag in a `TextBox` selects and moves nothing; with no window manager GDK moves the window itself), drag and drop (the surface, since there is no synthetic pointer — the five feedback events installing, dispatching with the point, and a handler answering `false` as what a refusal looks like — plus the one thing *placing* a drop rests on, which is that a hidden child measures 0x0 at the origin rather than keeping its last rectangle), icons, `PropertyOptions`, a handler installed on the control itself (`On`: it runs, it replaces rather than accumulating, `null` removes it, the answer comes back, `this` is undefined, an event the class does not raise is refused, a second handler for one event refused at both doors that can make the pair -- `On` over a name and a `Name` over an `On` -- and a component built with `new` reporting to whoever holds it, which is the half the naming convention cannot reach), removing a child from every container and refilling it, **including that `Remove()` detaches on the six controls that used to answer to their own `Remove(index)`** — `RemoveRow`/`RemovePage`/`RemoveNode` now (`Removal`), a row's own application key (`Key`/`KeyAt`, `Add(text, key)`, and the four doors that keep a `ComboBox`'s keys in step with its model), renaming one in place (`SetText`), the double click from code (`Activate`) and bringing a row into view (`Reveal`, measured on a `RowList`, whose rows are widgets a `Bounds()` can be asked of; **a cell's editors are driven through `EditCell` and `EndEdit`** (`TableEditors`: each `Editor` kind declared and its misspellings refused by name, a `Number` answering in its own `Decimals` with a point and rounding a half away from zero (12.25 is `12.3`, 1.005 is `1.01`, where printf said `12.2` and `1.00`), a `Check` turned and its turn vetoed, `SetEditable` and `Data`'s `Editable: false` keeping a cell shut before anything is typed, `CellEditor`'s `false` and its object changing this edit's kind, a string from `CellEdit` being what is kept, and the same tick on a **tree** — the row a key, `CellEdit` carrying it, and a locked cell not turning — which is what the IDE's Changes page is built on), **several rows of a tree** (`TableTreeMulti`: `MultiSelect` taken before and after the nodes, `SelectedKeys` in the order shown and refused before anything changes, `Key` with several selected being the current cell's row, an assignment raising no `Select` where `Key` and GTK's verbs do, and the set kept across `SetCell` and `SortBy` but not a fold; and `TableMultiKeys`, a child driven through `xdotool` -- Shift+Up/Down growing and shrinking the range, a plain arrow going back to one row, Ctrl+click, Shift+click extending from a row a claimed press on an editable cell selected, F2 with several selected, and Shift+Down after a `CurrentCell` from code) -- while picking a day or an item (and the calendar's arrows moving the day, which in GTK 4 they did not), a press on another row with an edit open, an edit committed by scrolling its row away, and **F2 opening the focused row's cell** -- down from the focus it ended on the expander's arrow, and after a commit on the row's rebuilt wrapper -- are on the by-hand list, measured with a real pointer on an `Xvfb` with `xfwm4` -- and `TableView`'s test holds the declaration and `CellEdit`'s veto — and a `Link` column's the same way: the declaration, `Editable` and `Link` together refused, `SetUri` text-or-`null` and refused on an on-demand table, and `CellLink`'s veto, with the click on the by-hand list too -- and the third thing that hangs on a cell: `SetStyle`'s name taken and refused as not-text, on a missing row, on a column that is not one and on an on-demand table, with what the class *looks like* on the by-hand list (it is painter state, like the dim of a locked cell) — and `TableHeaderMenu` holds the heading's the same way: `HeaderMenu` as declared, its items bound, and `HeaderClick(column, button, ctrl, shift)` arriving with all of it, while the heading's own click is a pointer one) -- and `TableColumnVisible` holds a column that is not shown (`Columns[i].Visible`): the declaration round-tripped, the refusal by name, and the place the column keeps, since `Cell` and `SetCell` speak of the column the program declared and not of the second one on the screen; **the click under the pointer is on the by-hand list**, with the measurement in `docs/agents/tables.md`), **the column that carries a tree's expander** (`TableTreeColumn`: `Tree: true` taken by a flat table and used when it becomes a tree, two marked columns a `TypeError` that leaves the columns as they were, and the rows, the folds and the selection kept when the columns are declared again; and `TableTreeColumnClick`, a child driven through `xdotool` that clicks where an arrow would be in each column -- the marked one folds the node, the others do not, and the expander follows the declaration to another column, to the first with no `Tree`, and to the first shown when the marked one is hidden), **a column moved to another place** (`TableReorder`: `ColumnOrder` and `MoveColumn`, the refusals, `Cell` and `Sort` still speaking of the declared index, the declared order back when the columns are declared again, and a `.form` that carries `Reorderable` and never the order; and `TableReorderDrag`, a child driven through `xdotool` that drags headings -- the drag moves and does not sort, a click after it is still a `HeaderClick` and a sort, a drag that lands where it began does nothing, and a press on a moved heading answers for that heading -- each of the three going red with its fix taken out), **many rows in one change to the list** (`TableBatch`: 40 000 rows in one `splice`, where the loop of `Add` calls the audit timed at 17.4 s), **the three numbers a table drawn beside something else has to say** (`TableGeometry`: `RowHeight` and `HeaderHeight` read out of what GTK publishes, held to the arithmetic that says they are the real ones -- the rows' extent is the count of them times the height of one, to the pixel -- plus a tree whose `Count` is every node at every level and whose row is still that same row with a branch folded away, `ScrollY` set from code and clamped at both ends, one move being one event with both axes, a table with no rows keeping its heading -- which is the assertion that had to be given a column, because a `ColumnView` with no columns has no heading row at all -- and a `HeaderMinHeight` floor reaching the heading it asks for while the rows stay the theme's), `Add` on a control that is already somewhere moving it rather than attaching it twice, and a container put inside what it contains refused rather than hanging (`AddMoves`), a container that keeps a proportion (`Aspect`: the ratio written four ways and refused three, one child and a second refused, and the two numbers that make it usable -- its minimum is its child's, and the child is the biggest rectangle of that shape that fits, centred, reshaped when the ratio changes while it runs), a control floated over another by a verb (`Popover.Show`/`Close`/`IsOpen`: the open/close round trip with `Closed` told once, a second `Show` moving it, the refusals -- a misspelt option, a side that is not one, an anchor in no window, a form as content -- and nothing added to the form's tree; a control taken out of its container and free to go back into one; a `SourceEditor` and a `RowList` as anchors, which hung the process when the popover was parented to the anchor; `Closed` arriving when the window closes under it and when the anchor is deleted; and one left open at the end for teardown to find, plus that a closed popover is not where the Tab walk stops -- `FocusNext()` answered `false` on a panel full of controls while GTK went on naming it), moving a child in every container that has an order and what an index means in each (`Reorder`: the same four moves asserted on a box, a `Grid`, a `Flow`, a `RowList` and an `Overlay`; `Placement` per class; a stack's base layer, which is `Children[0]` and the one that fills, through `Reorder`, `Raise`/`Lower` and the base being deleted; and a `RowList` row reordered **with the selection on it**, which has to survive the round trip through GTK's own remove and raise no event), what every numeric setter refuses (`NumericSetters`: a value past an integer, a `Columns.Width` that is a word, and the two named properties), a missing argument refusing with a sentence rather than an empty exception (`MissingArgs`: the fifteen members that returned `JS_EXCEPTION` with nothing set, and the painter's non-finite coordinates, which are refused by name), a path or `Save` text that is not a string refused instead of converted (`StrictArgs`, which also covers an `Exec` environment value and an HTTP header whose conversion fails), **a refusal said in words of ours on every desktop** (the exact sentence pinned in `File`, `Dir`, `Picture`, `Exec` and `HttpWait`, where GLib's own message would be translated — D5 of the October audit), the serialiser round trip, a command several places point at (`Action`: the shared `Enabled`, and the four things a bound control refuses), `Record`/`Field` and records inside records (`Nested`: a list of them, a shape that contains itself, and a cycle refused rather than hung on), a record over a sqlite table (`Database`: the driver, `Table`, the three ways a shape can fail to fit a table, and a column spelled in another case reading and saving — **127 assertions with sqlite and one without**, since it is an optional build dependency and the claim there is that it says which package is missing), moving pictures and sound (`Media`: a `Video` played to its end and replayed, seekable once known, its frame measured and saved as a PNG, `Pause` holding a position, a node with declared properties round-tripping back to the same file, `Loop` still going past one length, `Buffering` reading `100` on a local clip that never waits for data (below 100 needs a server throttled under the bitrate, which is a measurement by hand and not a test), a missing file and an unreachable RTSP camera answering `Error` with a message that names the clip and a `kind` a form can branch on, an `AudioPlayer` cue played and looped — **and the properties still answering without GStreamer, where only the verbs refuse**, since the designer and the serialiser read every value of a control and must not depend on an optional build dependency. **The clips are generated with `gst-launch-1.0` into a temporary directory rather than committed**, the TLS certificate's bargain; where there is no `gst-launch` the parts that need a file are skipped, and where GStreamer has its base plugins but not the GTK4 sink — a CI runner, say — the video half skips and the audio half runs), `TextProperties`/`Locale`/`Fill` and design values (`LocaleRead`: a catalogue read as data -- the header as entry zero, a fuzzy entry kept flag and all, an untranslated one, a plural with its second msgid and every form, a context that is its own entry, comments as written, the `#~` tail as raw lines with a null msgid -- **and written back by `Locale.Write`**: *nothing lost* and *writing twice changes nothing*, the two properties the pair promises, plus the refusals a writer owes -- a path, an entry, a `msgid` or a form that is not text, and the whole text built before the file is touched so a refusal leaves the catalogue alone), the first real rectangle (`Allocated`: the `On` half and the named half, once each, the box against `Bounds()`, and a control on a hidden page hearing it when the page is shown), a renamed property refused under its old name and never listed, designed or saved (`RenamedProperties`), the curated language (`CuratedLanguage`: `==` answering as `===` across types, `__proto__` and `using` refused at the word's column, `Object.prototype` closed and without `hasOwnProperty`, the coercing number readers gone with their rows, the removed names absent, `RegExp` among them and `RegExp.prototype.constructor` with it -- so a literal cannot hand the constructor back -- and `Regex`'s `Unicode` flag doing what `\p{L}` and an emoji need; `Source.Check`'s line and column, which no `Error` setting can move; and **`Source.Symbols`**, the classes, methods and top-level functions with their lines -- a nested function not reported, a comment and a string producing nothing, a getter and a setter as two, a static accessor as `StaticGetter`/`StaticSetter`, **every member's parameter list its own whatever its body holds** -- an arrow in the body, a function in a getter, an arrow in a default value, two top-level functions in a row, which is the shared buffer that reported `QrCode.Encode(value, n)` --, a class expression assigned to a member named by its own name and an anonymous one by the assignment, and source that does not compile answering what the parser reached), **`Source.FreeNames`** (`FreeNames`: a local, a parameter and a runtime global bound; one row per use at its line; an assignment to nothing a use and `typeof` not; the prelude's `hasOwn` the runtime's and a taken-away `setTimeout` not; a script's own top level free and a module's and an import bound; and **the asking program's own class and global function not the runtime's** -- the photograph and not this process's scope -- with a broken text answering nothing and a missing one refused), `Locale.Compare` and `Locale.Contains`, `Day`, **time zones read from a database the test writes byte by byte** (`Zone`: a TZif file with a stored change, one at the same offset and a POSIX footer, under `TZDIR` -- offsets, the next change past the one that moves no clock, `Instant` across the skipped and the doubled hour, `Local` from `TZ`, and ids that would leave the database refused), `Stopwatch`, **the profiler** (`Profile` installed in every run and inert with nobody listening -- `Begin`/`End`/`Mark`/`Counter` do nothing and `End` does not even mind a name that is not open, so an instrumented application runs unchanged without a capture, while a counter value that is not a finite number is refused anyway -- and `--profile <file>` writing a Sysprof capture whose marks and counter the parent reads back: the startup span, each loaded script by name, the application's own `Work`/`Half` and its `Rows`), `Exec` and its `Stop` (including a `Control` line that arrives two seconds after the child has ended -- dropped, where it used to complete into a freed job and crash CI, and two seconds because at a third of a second the assertion was a bet on how long `Form_Open` still had to run under a sanitizer; stdin written to a filter and closed, which is what makes `sort` answer -- `Exec.Wait`'s `Input` and the handle's `CloseInput`; **a program kept and asked in place** (`ExecOpen`: `Ask`, `Write`/`ReadLine`, a hundred questions to one `sh`, `Close`'s exit code, a call past its `Timeout` ending the program at once, a raised token, a program that ends without answering, and the same `Ask` in a `Task`); 300 KB written into a `cat` that echoes it, which used to hang the program; `Timeout` and `Stop()` reaching a grandchild that holds the output after its leader exited; a child that quits with `Printer.Send`'s dialog still open and ends with 0 rather than an abort -- and that **a NUL does not end its output** -- `Exec.Wait` was built on a call that hands back a C string, so `git status -z` read one record and lost the rest), **a program run under the debugger** (`testDebugger`: `bintana --debug` through `Exec`'s `Control` and `Write` -- a breakpoint armed, the program stopped on that line, the stack naming the frame and its caller, an argument read by name out of `vardefs`, `this` among them because the vendor patch gave the frame a slot for it, and a `let` before its declaration correctly absent. It is also what guards that patch: without the hook in the interpreter nothing ever stops and the build is fine), **and what a stopped program can be asked** (`testDebuggerAsks`: a conditional breakpoint that stops on the one turn its test holds, a `const` of the stopped frame and a `let` of the caller's read by name -- which a direct eval cannot reach and is why the runtime compiles the expression as a function of the frame's own names -- an expression that throws answering its message instead of failing, a value written back reaching the program's own arithmetic, and a stop on the line that threw with the frame that built the failure still alive), **and the two verbs that came after** (`testDebuggerRunTo`: a one-shot breakpoint stopped once in a loop that runs three times, and a second one that replaces the first; `testDebuggerLog`: a `log` expression recorded without a stop, gated by its condition, with a broken one answering its message rather than stopping on every pass; `testDebuggerHits`: `== 3`, `>= 9`, `% 4` on a logpoint and a count behind a condition each stopping on the pass it names and saying which, a count that is not one refused with a sentence, and `hits` reading every pass back; `testDebuggerThis`: `this` once in a derived class's method; `testDebuggerThisEval`: an expression naming `this` answered in a derived class's method and in an arrow inside it, as the arrow's own `this`; `testDebuggerTask`: a breakpoint inside a `Task` stopping on the worker's thread with its own locals, an expression and a step answered there, a main-thread breakpoint reached meanwhile said after the worker carries on, and the window's timer running throughout; `testDebuggerTaskWatch`: a task's field watched, each change stopping the worker inside the assignment, and the watch left armed as the task ends put back without the runtime aborting; `testDebuggerTaskUnwatch`: a task's watch taken off from the window's stop, after which the worker's change stops nothing; `testExampleSales`: `examples/sales` run as a child with `--selftest` -- its generated rows and exact totals, an edit refused and one kept with the amount worked out again, the filter, Copy and a sort; `testDataGrid` (`lib/datagrid`): frozen columns in one table and the rest in another, by declared index; totals exact and drawn under their columns at the widths really drawn; scrolled down the frozen half follows, across the totals follow; a row chosen in one half chosen in the other and said once; an edit said by declared column and kept, a refused one refused; `Copy` as tab-separated rows, and a rectangle marked from code and by a press-and-drag copied as its cells instead, Ctrl+click still choosing a row and letting the rectangle go, and an arrow moving the cell with Shift extending it; `Paste` from the current cell, each cell said as an edit; a heading sorting both halves, numbers as numbers; the row under the pointer lit in both halves, and the row of totals lit and chosen in both; `testTableTab`: real keys -- Shift+Tab from a table of 400 into the one beside it choosing nothing there and Tab back finding the row as it was, and a `DataGrid`'s cells walked with Tab and Shift+Tab across both halves and rows, leaving the grid past its first cell, and a press on an editing cell whose `CellEditor` refuses still taking the focus to its table; `testPdf`: a PDF made by `Drawing.SavePdf` read back -- `Probe.Pdf`'s pages and size and its two `null`s, `PdfDocument`'s pages, sizes, text with its accents, metadata and dates, its five refusals, `Draw` on a live painter and refused on a spent one, `Close` -- and `PdfView` opening it, walking it with `PageChange`, clamping `Page`, its zoom options, a non-PDF refused where it is assigned, and `Printer.Preview` over its canvas seeing three pages; then the writing half -- `Encrypt` making the encrypted PDF the reading half is tested with (probed as encrypted, refused without and with a wrong password, read with the user's and the owner's, encrypted over its own file and still read), and `AddFields` into an encrypted document, a duplicate refusing the list; without poppler, `Load` still opening and the reading members naming the package; `testPdfSign`: `Sign` with an openssl key behind `Signer` -- called once with a 32-byte SHA-256 digest, nothing called on a refusal, the source left unsigned -- and poppler reading it back `Valid`, signer and issuer named, `UntrustedIssuer` (self-signed), signed now, the pages unchanged; a second signature in a field of its own and a third with no `Field` taking `Signature2`, all three still `Valid`, and a signed field refused rather than signed over; one byte of the `Reason` changed reading `Altered`; the certificate read again after another signer's document answering as it did the first time (poppler freeing a certificate NSS still caches -- `Error`, and a use-after-free under ASan, without the document kept); an empty field `Missing` with `Time` null, signed by name in place; a `Signer` that throws being what `Sign` throws with the copy removed, one answering text refused; without poppler, signing still and `Signatures` naming the package, without PoDoFo `Sign` naming it; `testKey`: `Key.Load` from PEM, DER, PKCS#12 and encrypted PKCS#8, each signature over a SHA-256 digest **byte for byte openssl's**, the certificate beside a PEM key and inside a PKCS#12, an ECDSA key, the password asked for, refused when wrong, and the five other refusals (no file, not a key, a digest of the wrong length, an unknown digest, a closed key); `PdfDocument.Sign` with `{ Key }` verifying `Valid` and a key with no certificate asking for one; then a **SoftHSM token of the test's own, in a child** whose p11-kit loads it alone: `Key.Tokens()` listing it and its signer with no PIN, the PIN asked for and a wrong one refused, the token's signature equal to openssl's with the same key, a URI naming only the token taking its one key -- and, with a second key written to it, refused listing both URIs (the refusal that was cut at 256 bytes); without GnuTLS, `Load` naming the package; `testErrorWindow`: an uncaught throw shown in the runtime's own window, which `form.Center = true` had made fail; `testPrintPreview`: `Painter.Render` drawing another control's `DrawPage` and `Draw` at the size asked, its four refusals and its `Dump` line; `Printer.Preview` answering its window, the pages `Paginate` answers, page 1 drawn on A4's printable 559x784, Next and its end, and nothing printed by looking -- *Print…* is never pressed, since it opens the portal's dialog on the user's screen; `testCheckShadowing`: `bintana check` saying a project member that hides a control's with another shape -- a method over a property, a property over a method once for its getter and setter, another arity through a class in another file -- and leaving an override of the same shape, a rest parameter and a lower-case helper alone; `nameTakenByForm`'s method half: a control named `Close` refused by the loader as a getter's name is, since a control's methods are not writable; `testDatabaseCursor`: `Each` row by row (stopping on `false`, a throw the caller's, `Close` refused while it reads, a write allowed), `COLLATE LOCALE` and `locale_key` in `Locale.Compare`'s order and the key refused as an index, `Cursor` counted, windowed, with parameters, kept until `Refresh`, `Table.Cursor`'s records, and `Update` writing only what changed -- two records of one row both kept, nothing changed no statement; `testClassIntrospection`'s mixin copied into a class answering for it when another class shares the member's name; `testTableBatch`'s tree half: `AddRows(rows, nodes)` under a parent from the same batch and one already there, and every refusal -- no key, a key taken or given twice, a parent nowhere -- adding none of the batch; `testTableNodeToggle`: a node's arrow clicked raising `NodeToggle` with its key and state, not for the children a closing parent hides, and no folding verb raising it; then real keys -- `-` and `+`, Right to the first child, Left to the parent and closing, `*` -- each fold said; `testDataGridGroups`: `GroupBy` -- groups in value order with their counts and their own totals, rows still by index, folds mirrored and kept across a rebuild, a group's row refusing an editor, an edit moving a row's group, sorting within groups and by the group column, the filter asked as the trees are built, and a rectangle over a grouped grid's data rows; `testTableHover`: a real pointer over a row raising `Hover` with its position once a row, `-1` on the headings and outside, `HoverRow` kept, cleared below 0 and refused when not a number, and a table beside it following; `testTableColumnResize`: `ColumnWidths` measured on the headings (a self-sized column included), a heading's edge dragged with a real pointer raising `ColumnResize`, `ScrollX` clamped to `ScrollMaxX`, and a table with `Headers` off; `testDebuggerReplace`: edit and continue's runtime half -- a method with `super`, a static, a getter whose setter stays and a method taken off replaced while the program runs, and a module's private name, a private field, an unexported class and a text that does not compile each refused with its reason; `testDebuggerTaskPause`: Pause pressed while the window is idle and a task spins, read by the main loop's watch on stdin and taken by the worker, whose loop a changed value ends), a `File.Watch` that stops itself, a form shown narrower than it was drawn, **a shown form the runtime holds** (`FormKeepalive`: one closed and one left open with nothing in JavaScript pointing at either — the two roads the drop and the teardown sweep take, since the collection itself is not forceable from here), the `Grid`, what this build can run and what it merely *has* (`Available`: an ordinary control, an abstract class, a component of the project, a name that is no class at all — and `Terminal` either way, **with a branch for each**: with VTE the pty, the pattern and the scrollback; without it the state still answering, a `.form`'s `LinkPattern` still round-tripping, and `Run`/`Stop`/`Kill` refusing by name, since a build with no pty must still be able to draw and save a form that has a `Terminal` in it — and `Video`, whose answer is **asked of the machine** (GStreamer's registry, and the GTK4 sink in it): the class and the instance are asserted to agree, and the palette phase in `tests/ide` is what holds the two directions of `Available` against the buttons), **and which names the completed one offers** (`completion`: a bare name after a space, after an `=` and inside a call's arguments -- **four ways, because one of them is the test's own invention and the suite was green on the broken one** -- plus `Timer.`, `Printer.`, `File.`, `Confirm.`, a control's members from its `.form`, a method being written, and **a library class offered only when the project declares that library in `uses` -- and never out of the IDE's own scope, `Markdown.` and `AskForm.` empty for a project with neither, **and the members of one it does** -- an accessor, a static and a name narrowed by the word being typed, all read out of the parser because the IDE never runs that library, with a lower-case member asserted *absent* because the runtime verb hides it and the two must not disagree -- four assertions that fail on a runtime-only answer**: the one it does names is offered and four from the five it does not are not, which is the assertion that fails on a walk of every library installed) -- **and which names the completed one offers** (`completion`: a bare name after a space, after an `=` and inside a call's arguments -- **four ways, because one of them was the test's own invention and the suite was green on the broken one** -- plus `Timer.`, `Printer.`, `File.`, `Confirm.`, a control's members from its `.form`, a method being written, **what the popup says after the name -- the names where a signature was declared and `(...)` where none ever was, with no member of either list annotated with an invented name** -- and **a library class offered only when the project declares that library in `uses`**: the one it does name is offered and four from the five it does not are not, which is the assertion that fails on a walk of every library installed) -- **how a class is asked what it has without building a control** (`ClassIntrospection`: **a class the process never loaded** (`ClassIntrospection`: `Widget.Members` with `Sources` -- a chain declared entirely among the sources, a base the sources do not declare ending the walk in the class table, a class shadowing a runtime global, **a name the sources do not declare answered from the runtime alone, never from the program asking** (`WidgetsForm` and the `Confirm` its library loaded refused beside `Sources`, `Timer`, `Button`, `File`, `XmlNode` and `MenuItem` still answering, an event verb under the same rule), an `extends` that is a call, a **cycle in the chain that terminates instead of hanging**, a source entry that is not a string, **a form's children -- for a class only declared and for one this process has loaded, which is the same bug on two roads** -- a lower-case child asserted absent, **the source walk answering in the loaded walk's words** (a getter alone `ReadOnly`, as `Widget.Member` says of a loaded class, a getter and a setter one `Property` with no signature, a static accessor a `Static`, and a signature's count by `Function.length`'s rule), a `.form` of another class ignored, a broken one not a refusal, and five refusals naming what was refused) --  -- `Widget.Members` over `Timer`, a class in rad.js the three widget verbs say *not a widget class* about, both of its statics and an instance method, and over `File` as a global object through the same call, with the two refusals named -- **and the popup agreeing with the runtime** — `completion` asks the popup for the same members the runtime describes, over every widget class and the test project's own library, so a name that exists and is not offered is red --  (a `static`, a getter, a setter and a plain method told apart -- one of which was an assertion that *recorded* the limitation as the expected answer -- and the parameter list with the names, the brackets and the rest) -- **the parser reporting a class's base class** (`Super` on a symbol: a class that extends one, a chain, one that extends nothing, an `extends` that is a call reporting *none* rather than the callee's name, a method carrying none, and a class that breaks in its own body still carrying the supertype it read before the break) -- **and `Runtime.Globals()`**, the runtime's own, the builtins, each once, and none of the hatches the language closed -- then every other class query against the same answer its instance gives — properties, methods, events, prose and options, and a runtime note a control can read asserted absent from both the list and the serialised properties — with **`MenuItem` and `Action` answering by name with no window** (a menu item's `Name` is `ReadOnly`, a command's `Enabled` is `Property`, and the event each raises is its class's), an abstract class answering, a project's `Counter` resolved by its name and answering differently from its `Stepper`, `Member` telling a property from a method from a read-only name, and a name that is no class refused) and **the parameters a member declares beside itself** (`Signatures`: a method's comment, an event's, an override answering its own where the ancestor answers another, a project class's `static Signatures` inherited by its subclass, and `null` for a name that declares nothing), **the three dialogs of `lib/dialog`** (`Dialog`: a yes/no, a one-field prompt and the about box -- its name and version out of `project.btp`, every line it was not given hidden, the runtime binary only on `Executable`, `Close` the button Escape presses -- **which is the one test here that shows windows of its own and closes every one** -- a callback that runs on accepting and on nothing else, an empty field that answers nothing and leaves the window up, the checkbox's state as the callback's second argument, the window growing by exactly the 34 pixels the checkbox takes, and the **split that is the design**: nothing in the yes/no is `Default` and its cancel button holds the focus so Enter cannot destroy anything, while the prompt's OK is `Default` and its field is `ActivatesDefault` -- put `Default` on the destructive button and the test goes red), the CSS node of every control, a library's native half (`Plugin`: a real shared object built by CMake from `tests/plugins/testplug.c` and loaded through `uses`, every verb of the callback table driven through it -- a global installed, text, numbers, objects, arrays and an error JavaScript catches, **a JavaScript function the plugin calls back** -- with its error reaching the caller and a non-function refused -- the declared arity padding a missing argument with `undefined`, the library's `.js` running after the `.so`, `cleanup` at teardown, and the loader's two refusals: a plugin claiming another ABI and a shared object with no entry point, each stopping the program and naming the file -- plus `testplug-abi1`, the same source compiled against the **frozen version-1 header** in `tests/plugins/abi1/`, which is what catches a field reordered in the host table without the number moving -- and **a plugin in a `Task`**: two tasks and the window call the worker-safe `testplug` at once, twenty thousand borrowed strings each, with `call`, `fail` and `log` in the task's context, `Runtime.Worker` on both sides and `cleanup` still once, while `testplug-abi1`, which made no promise, is absent from a task), the clipboard both ways round, in both currencies (`Clipboard`: a copy comes back; an image goes on as `Bytes` and reads back as a 120x80 `Picture`; text where there is an image is `""` and an image where there is text is `null`; and what it refuses — a string, no bytes, bytes that are not an image, and a paste with no callback), a `DrawingArea` rendered without a screen (`Save` into a PNG, and `Dump` asserted call by call; `Print` to a PDF with no dialog, the range and the copies answered back, the refusals, and no half-written file when a page throws — the dialog itself cannot be clicked by a test and is checked by hand), XML documents (`XmlFiles`: `Available` first, since libxml2 is optional; parsing, entities, attributes — **and the namespaced ones**, which is how `xml:lang` is spelled: `SetAttrNS`/`AttrNS`/`RemoveAttrNS` round-tripping through the writer, `Attr("lang")` answering `null` for `xml:lang` because an unprefixed name means no namespace, `AttributeNames` still listing the local name, and an undeclared namespace refused by URI —, the namespace resolved, `Find`/`FindAll`/`Children` in file order, building and the copy-in-another-tree rule, a removed node refusing to answer rather than reading freed memory, the orphan list kept by the node and not by the wrapper (a node removed through two wrappers, a child added back after a `Text` assignment, a detached root moved under its own orphan — each a double free at teardown that only `tests/asan.sh` reports), `SetNamespace` twice and a clashing declaration refused in words, the canonical shape with its declaration and its kept comment and its escaped ampersand, the error naming line and file, **a surplus argument refused by `Remove` and `Add`** — `parent.Remove(child)` took the parent out and `Add(name, text)` dropped the value; both name the call that was meant and leave the document intact — **and an element holding only a comment that is not an empty one** (`IsEmpty` counts every kind of child, an attribute does not make it non-empty, `Comments` is the text `Text` cannot carry and is direct children only, and a comment survives the writer — and a worker parsing one, asserted in `testTask`)), and a record over it (`XmlRecord`: `Field.DateTime` with a zone kept as written, and a range refused beside one rather than ordered wrongly; `static Xml`, `attribute`, `in`/`element` and the three verbs — `ToXml(true)` writes every field where `ToXml()` leaves the defaults out; `LoadXml` reads a field by its `as`/`Naming` spelling and not by its property name, is lenient, and says what it did not model with the path in each sentence — an unknown element or attribute, and also child markup, an attribute or a repetition inside a scalar, which are three things it is not taking — checks the root and the namespace **list**, and leaves a value the setter refuses at its start; `SaveXml` in place — a comment, an unknown element, an unknown attribute and an unknown child all untouched while the record's own edits land, a list reconciled by `key` with one item removed and one added, **a key at its default matched and kept** (`UID 0` beside an unmodelled child: the element is not replaced, the key is written, and a non-key default of the same element is still removed, while `ToXml()` writes a default key too), a new item of a list with no `in` placed after the last one of its name, or where the declaration puts it, rather than at the end of the record's element, and an emptied list taking its wrapper with it — plus a round trip through `File.SaveXml`/`File.LoadXml`, **and a 2000-task save under a seconds-wide bound** — the square this used to be: `ISSUE-xml-list-cost` was a 151-second save at 8000 tasks and the old code took 6.5 s at 2000, while the assertion also holds that an unchanged document comes out as it was, which is the half that was growing the tree's orphan list), **a `TreeView` whose keys are numbers** (`TreeKeys`), **that no call to a `Painter` blanks what is drawn after it** (`PainterStaysAlive`), **a zip verb whose options finish or close the archive it works on** (`ZipOptionsRunCode`: the crash took the whole suite), **that with several rows allowed an `Index` or a `Key` assigned chooses that row alone, with one `Select`, in the three lists that take several, and that `Activate` names in `Index` the row it is about** (`ListOnly`, and `ActivateByHand` with a real pointer and keyboard), **that a list emptied, refilled or left without the reader's row keeps the focus and no list beside it hears anything** (`ListKeepsFocus`), **that Tab goes through a list choosing nothing, by the controls its rows hold or as one stop** (`ListTab`), **that a form's menu items and actions are bare names in its methods** (`FormScope`), **that every event a class publishes reaches its `On` and leaves with `null`** (`OnEveryEvent`, controls and parts; the editor's `Complete`, asked by GTK, in `Completion`), **that a `Model` follows its `Connection` through a `Close` and another `Path`** (`ModelReopens`), **that a `DataGrid`'s rectangle holds the rows on screen and not the ones between its ends in the data** (`DataGridRange`), **that `Form.Bind` writes back beside the program's own handler and a refused value keeps its mark** (`BindListens`: `On` before and after, one named on the form, a control deleted in its handler), **that a `Switcher` whose showing page leaves shows another, as a `Notebook` does** (`SwitcherHeir`: removed, deleted, moved, hidden neighbours, `Clear`, and a handler that removes the next or the switcher itself), **that an element says in the text what it says in the tree** (`XmlNamespaces`: moved, copied, removed and brought back, or with a namespace set over it, each case compared with what is read back, written as a document and as an element), **the sequence of a type the shape models only partly** (`XmlOrder`: `static Xml.Order` declared — the same document with it comes out with the new element before an unmodelled sibling and validates, while without it the element is appended and the same `xsd:sequence` refuses it — a scalar and a wrapped list placed the same way, `ToXml` writing in the declared order, a child inheriting the sequence, and every refusal: a modelled element the option does not name, an empty list, a name that is not text, a duplicate), **a document checked before it is read** (`XmlSchema`: an XSD compiled once from its text, a document or an element in one, and validating as many documents as arrive — a valid one answers an empty array, a bad value names the line and the element with `Column` always `0` because libxml2 reports no column for a schema error, a missing required element names what it expected, and a root in another namespace is one problem; **a schema's default attribute is asserted *not* to appear in the tree**, since libxml2 can write defaults into the instance and the next `SaveXml` would then write them to the file; a schema compiles from a document and from an element in one, and a document and an element in one both validate; and the refusals: what is not an `<xs:schema>`, a detached element as the source or as the thing to check, and a schema that includes or imports another document, because compiling it would fetch one — while an import with no location compiles. A worker compiles and validates one in `testTask`), **a task stopped, timed out and cancelled** (`Task`: a shared `Cancellable` stops every task holding it while one task's `Timeout` or `Stop` ends that task alone and leaves the token unraised; the token is the **last argument** of `Start`, `Exec.Wait`, `Http.*Wait`, the file and directory verbs, `File.Hash`, `Gzip`'s four and `ZipArchive.ExtractAll`, refused as an option, before the options or by a getter, and a raised one stops each verb before it has done anything -- the tree left as it was, no compressed file, nothing extracted; a stopped `Run` winds down with `File.Load`, `File.Info`, `Directory.List` and `Exec.Wait` it handed no token while the call handed `this.Cancellable` refuses (all four threw when `Stop` cancelled every call); a `Timeout` and `KillAfter` end a call handed **no** token at the deadline; `File.Hash` and `Gzip.CompressFile` on `/dev/zero` stopped part-way, leaving no temporary; a task started on a raised token never calls `Run`, and a thousand `Exec.Wait(["touch", f], raised)` make no file -- the spawn used to race the kill, 25 to 35 in 1000; and `Task.Limit` refusing `NaN`, `Infinity`, fractions, text and counts past 2³¹ with the ceiling kept -- 4294967297 used to wrap to a limit of one, and a message's `Date` crossing as its instant -- an invalid one refused), **a keyed digest, entropy and gzip** (`Hash`/`Random`/`Gzip`: `Hmac` held to RFC 4231 cases 1, 2 and 6 -- the last a key longer than the block -- and RFC 2202, never to itself; `Verify` accepting hex in either case and `Bytes`, and answering `false` rather than throwing for a forgery; `Random.Int` asserted by bounds and never by distribution; `Gzip` checked against bytes the system's `gzip` made and the system's `gzip -dc` reading what `CompressFile` wrote, with **concatenated members read to the end, a truncated stream and trailing bytes refused, and the output ceiling** -- the first of those goes red with the 6-of-12-bytes answer GIO gives by default -- and no destination or temporary left behind by any refused file verb; the worker step in `testTask` asserts a `Task` has all three), **a zip read, and refused** (`Zip`: archives from the real tools -- `zip` deflated, stored and written to a pipe so every entry has a **data descriptor**, which a third of a real desktop's documents do -- and an `.xlsx` from `soffice`; and the hostile ones built by hand with the CRC and the deflate taken from `Gzip.Compress`, so the reader is not checked against a writer that shares its mistakes and `unzip -t` accepts what the builder makes. Every name that leaves its folder refuses **the whole archive before a byte is written**, a wrong checksum is never answered, a stream that inflates past the directory's size is stopped, and a refusal leaves the other entries readable. Three defects were put back and each went red -- no CRC check, no name check, no cap on the inflater -- and with the name check out the hostile files *were* written outside the destination, which is why the test aims at a scratch directory. A worker opens and reads one in `testTask`), **what `Xml` writes it can read** (`XmlWrite`: a NUL, a control character, U+FFFE and half a surrogate pair refused by `Text`, `SetAttr`, `SetAttrNS` and a namespace URI, naming the character and where it is, with the text that was there kept; everything XML can carry written and read back as it was; `DeclareNamespace` binding `r:` once, where it was asked, with `r:id` read back in its namespace and a rebinding refused; a child added under a default namespace in it, down a subtree built apart, while one with its own keeps it; and no declaration repeated on the children of a detached tree. Each of the three fixes was put back and went red), **a zip written, and held to tools that are not ours** (`ZipWrite`: `unzip -t` checks every CRC and Python's `zipfile` reads it as a second implementation of the format, while this runtime's reader gives it back byte for byte -- streamed entries with their data descriptors, stored and deflated, a folder, an empty entry, an accented name flagged UTF-8, a `Modified` date; nothing at the path until `Finish()`, an existing file untouched until then, an abort leaving nothing beside it; the names `ExtractAll` refuses refused by `Add` too; and 65,534 entries written and read back, the one after refused. Three defects put back went red: names unchecked, a streamed entry not flagged as having a descriptor, an abort leaving its temporary), **`lib/xlsx` held to a spreadsheet program** (`ExampleExcel`: `soffice` reads `&`, `<`, a postal code that stays text, quotes, kept spaces, a dropped control character, a newline in a cell, leap days and money; the money *format* is asserted in its HTML export, since its CSV writes the number as it is; and the date serials are read out of the sheet's XML, because a date written as text passes every reader that only shows values -- which is how that defect went unseen until it was put back), **`examples/clients` exporting its own database** (`ExampleClientsExport`: the example run as a child with a configuration directory of its own, exporting and quitting with its window hidden, and its workbook compared through `soffice` with the database it read), **a file with `export` being a module, and `import`** (`Modules` and `Imports`, each rule as a child project: what an export reaches and what stays private, two owners of a name and the import that chooses between them, two components, records and tasks of one name each with the file beside its own, a class with no `.form` built from its parent's with the names in scope (through aliases, a grandparent, a component and `startup`) and one of its own replacing it, a library imported by its name, a file only imported evaluated once, a task's imports in its worker, the refusals with what each says, and the debugger stopping in a module and in a file only an import brought in), **a record's shape as a file** (`Records`: a child project per rule — the file's defaults and naming, the round trip through `Record.Shape` into another process, every refusal (both shapes at once, a wrong format or class, a bad kind or option, an `of` that is not a Record, an ambiguous pair of files), a shape that contains itself, a `.record` nothing asks for never read, and a `Task` worker reading its own index)), **a form bound to a record** (`DataBinding`: `Form.Record` and `Control.DataField` as ordinary properties, so the serialiser carries both; `Bind()` filling the controls with a record and taking the values back when the person is done with them -- on the event the class declares and on losing the focus; a field that refuses the value marked on the control with the sentence it refused with, the record keeping what it had; and a field the record does not have refused by name), **`examples/sheets`' reader against a workbook built to be hard** (`ExampleSheets`: its helpers arrive by the reader's import; sheets whose order does not match their file names, found through the relationships, absolute target and all; a 1904 epoch; a format that mentions `d` inside quotes, which is not a date; rows and cells that are simply absent; rich text with a phonetic reading beside it; and what it says for a zip that is no spreadsheet), **`examples/webhook` run as a child** (`ExampleWebhook`: a console project that listens on an ephemeral loopback port and sends itself six deliveries, exiting 0 only if each was answered as a receiver must -- take `Hash.Verify` out of its receiver and two come back 200 and the status is 1, which is what makes an example worth running; `examples/backup` is a window that never ends by itself and is a by-hand check, done on `xfwm4` with a second window activated mid-run), **the examples that drive themselves** (`ExampleHttp`, `ExampleEditor`, `ExampleVault`, `ExamplePdf`, `ExampleChat`, `ExampleLauncher`, `ExampleWizard`, `ExampleExtend`, `ExampleCatch`, `ExampleClock`, `ExampleViewer`, `ExampleGpx`, `ExampleUsage`, `ExampleFactory`, `ExampleTally`: each runs its example with `--selftest` as a child and wants its `ok` line -- the example's own handlers driven the way a person would, nothing that reaches the network, the person's keyring, their menu or their LAN; `ExampleExtend` runs it twice, with and without the native half CMake builds as `fuzzy`, `ExampleUsage` under `--profile`, reading the spans back from the capture, and `ExampleTally` -- a filter with no `--selftest` -- by piping text in, naming files, and on a `Terminal`'s pty with nothing piped; each was turned red once by breaking the example), **a desktop notification, watched on a bus of its own** (`Notification`: the refusals asserted in the process, and the sending in a child under `dbus-run-session` with a configuration that names **no service directory** -- the first version used the default one and activated the system's real portal, `xfconfd` and `xfce4-notifyd` on the private bus -- observed with `dbus-monitor`, which sees the `Notify` call whether or not anyone answers it: six calls, the summary, the body, the `desktop-entry` of the project's id, an icon, the urgency byte, and the two button labels with their action names; the refusals for `Buttons` and `OnActivate` are in the process, and the click itself is a by-hand check on a real desktop; skipped where `dbus-run-session` is missing. **Nothing here may be sent from the suite's own process**, which inherits the real session bus), `File`/`Directory`/`Exec` (including a line appended without reading the file back, `Logger.Target` set to a path, and a folder that cannot be read refused by `List`, `Files` and `Folders` with the same sentence -- the walks answered `[]` -- while a recursive walk skips a locked subfolder), **the application's own identity** (`ApplicationId`: a child project with an `id` answers it through `Application.Id`, one without answers `""`, and one whose id is not an application id **stops the program** naming it — which is the half a window's class depends on, and the reason the rule is not left to the desktop to discover), **the user's own menu entries** (`Desktop`: an entry installed into a scratch `XDG_DATA_HOME`, read back and removed — **and `Write`, the same entry at a path the caller names, making the directory**, which is the half a packaging step uses, since the entry a package installs is not one this user's menu has; every refusal the runtime makes — an id that could be a path, a group that is not a `[Desktop Entry]`, an application with no `Exec`, a value that is not text; and then the one thing a file comparison cannot say, which is that the desktop's own reader understands it — `gio launch` runs the entry against a script that dumps its arguments, and a space, a percent, a double quote, a dollar, a backslash and an accent all come back exactly as they went in), an HTTP client against servers of its own on 127.0.0.1 (`HttpWait`: the blocking spelling, the verbs, a built upload, the stub without libsoup, a raised `Cancellable` last, and refused as an option -- also where a body would go; `Http`: the callbacks, every verb echoed, a multipart framed and reposted, Basic auth, `Accept-Language`, no proxy, a jar that sends back, a proxy proved by transit, tuned pools, redirect, cancel and guard, `Http1` on a client and on a call (the option's road; the timing it buys over HTTP/2 is measured in `docs/agents/network.md`, since these servers speak 1.1), and two requests in flight with one of them stopped — each callback handed its own handle, which is what lets a form drop the answer to a request it replaced), an answer read **as it arrives** (`HttpStream`, against a server that dribbles a line every fifth of a second: the first line asserted under half a second **and** the last one more than half a second after it, since without the second half a server that answered all at once would pass; the blank line that separates two SSE events arriving as `""`; a CRLF feed with no carriage return left on it; an error page that comes back whole with the line callback never called; a stream stopped from **inside** its own line callback; a guard that cuts one with what already arrived kept; and a streamed `POST`, which is how a completions endpoint talks), **a download written to a file as it arrives** (`HttpSave`: the file hashed against the server's own SHA-256, `Progress` ending on the whole and `-1` with no length, a 404 that makes no file, a stall cut by a `Timeout` that a steady four-second download under a 2000 ms `Timeout` outlives, a stop from inside `Progress` leaving neither file nor `.part`, the blocking spelling, a `Task` reporting its progress to the window, and **what an answer may hold in memory**: `MaxSize` refusing a declared length before the body, a small gzip that inflates past it caught as it is decoded, `0` as no ceiling, `SaveTo` not counted, a `Stream` line with no end past 1 MiB ended as `TooLarge`, and `\r`, `\r\n` and `\n` each ending a line with a `\r\n` split across two blocks counted once) a handler that replaces itself mid-request and reads a captured variable afterwards, which was a use-after-free under ASan (`HttpServerSwap`), and a handler that answers and then stops its own server, which used to cut the answer (`HttpServerStop`), **a `Stop` that waits for its own server's traffic and nobody else's** (`HttpServerStopOther`: stopped from another server's handler, and beside another server's late answer, it is done when `Stop` returns; its own late answer still defers it), **a request answered after its handler** (`HttpServerHold`: `Hold` then a timer's `Answer`, a deadline's `503` and the `false` a late `Answer` gets after it, a handler that holds and throws answered `500` at once, a held request let go of answered `500`, the refusals, a late `/shutdown` whose `Stop` waits for the answer, and a server stopped under a held request ending it for the client -- each asserted from the client's side), and serving over the same transport (`HttpServer`, dogfooded through the client: ephemeral port, echo, `404`, silence is `500`, `Stop` true then false; `Allow`, `Auth`, uploads parsed back, and `Tls` probed over real HTTPS — **the three HTTP tests need `python3` for the servers the client is aimed at, and the TLS step also needs `openssl`, which makes its own throwaway certificate into a temporary directory rather than keeping one in the tree; each is skipped, not failed, where the tool is missing**. **A client's own `Tls` is asserted over the wire**: the round trip and the four refusals of the assignment, then a handshake per case against the step's own https server — a bare client refused, `Ca` and `Cert` accepted, a `Ca` and a `Cert` that are not the server's refused — and against a `python3` https child that issues session tickets, which ours does not, a bare client refused **after** another client accepted the server: the one that says the trust is a second opinion and not a switch, red with resumption left on; **the server's second half**: CIDR blocks in `Allow` (`HttpServerAllow`), an upgrade the `Request` handler leaves unanswered handed to `WebSocket` with the handshake's `Headers`, `Query`, `Origin` and subprotocol while an answer still refuses it -- reaching the client as `Kind: "Handshake"` with the `401` in `Status` -- and a plain request is still `500` (`HttpServerWebSocket`), text a header cannot carry refused on every road to one (`HttpHeaderText`), a server nobody names going on -- its next request (`HttpServerDropped`), an upgrade (`HttpServerWebSocketDropped`), and, in a child that collects, one of each thing that runs (`RunningObjects`) -- and a request already on the wire while a stopped one waits to disconnect (`HttpServerDroppedQueued`, for `tests/asan.sh`), a required client certificate accepted from the right CA and refused when missing or from another, a `ClientCert` with no key refused where it is assigned (`HttpServerMtls`, with `openssl`), and a `SocketPath` listener spoken to by a `Socket` and by an `Http.Client` with the same `SocketPath` (the URL's host in `Host:`), a socket a crash left behind cleared at `Start` (with `python3`, which leaves one) while a live one, a file that is not a socket and a path too long to name are refused, and its file removed on `Stop` (`HttpServerUnix`); and **pages** -- `Current` declared before its page exists and applied when it arrives by every road (`CurrentPending`), `Index` likewise on both loaders and through the serialiser, for a project's subclass of `ListBox` and `ComboBox` as for the controls themselves, and a `RowList`'s, whose rows are its children (`IndexPending`), `PageAt` swept over a notebook's strip on every side and a switcher's buttons, a hidden page's button absent rather than hidden (`PageAt`), and a container that is `Designing` keeping the named handlers of everything inside it quiet while `On` still answers (`Designing`). And **`Application.Theme` makes the round trip a desktop never could in a test** (`ThemeForced`): the assignment writes GTK's settings, the form raises `ThemeChange` once per change, `Dark` read in the handler is already the other ground, `""` puts the desktop's back, and a word that is not a variant is refused -- the assertion that went red while the event was raised from GTK's notification. And **a `.form`'s own values raise no handler by name** (`LoadQuiet`): a combo's `Index`, a text box's `Text` and a component's `Value` declared in the file reach none of `Select`, `Change` or the component's `Change` while it loads -- the combo's handler used to arrive twice, with the text box declared after it still `undefined` -- the component's setter still runs, and the same assignments from code afterwards raise all three. **And `--strict` reaches a `Record`**: a field the shape declares writes, a misspelt one throws (`no 'Agee' to assign`), beside the control, menu and component cases. **And `testSockets` holds the transport**: a TCP line split across two writes and reassembled by `Line`, a binary frame with a NUL and 0xFF, a Unix socket whose file `Stop` removes -- and at `Listen` a socket a crash left behind cleared (made with `python3`), while a live `ServerSocket`'s socket, a file that is not a socket and a path too long to name (by `Socket` too) are refused -- a refused port, the part round trip, and the connect guard a minute long because the suite runs every synchronous test before the loop comes back. **And `testUdp`**: two bound sockets on loopback, a ping and its pong through a `from` record, two sends staying two datagrams, broadcast as an option, the `UdpSocket` part round trip, and `Send` refusing a host name because resolving one on the loop is the freeze the file avoids. **And `testSocketTls`**: openssl makes a self-signed certificate, a `ServerSocket` is wrapped with it, one client trusts the CA file and another pins the certificate, and a third CA is refused with `Kind` `"Tls"`. **And `testWebSocket`**: an `Http.Server` with no `Request`, its upgrade handler echoing a text and a binary frame, the `WebSocket` part round trip, and `Stop` closing a connection that is still live. **And `testSmtp`**: a fake SMTP server in Bintana, plain and implicit TLS, EHLO/MAIL/RCPT/DATA/QUIT, dot-stuffing, a base64 attachment and a subject encoded in two RFC 2047 words, and the `SmtpClient` part whose credentials are not serialised.; **the face and the room** (`ClientBounds`: a padded, bordered panel and a button in it, `Bounds` and `OriginIn` at the corner X/Y put it and the size asked for, `ClientBounds` inside the border and padding), and **a line revealed on an editor made in the same turn** (`EditorReveal`: `GotoLine` on a `SourceEditor` and `Select` on a `TextEditor`, both asked before the first frame), **a fresh `DecimalBox` still at zero once shown** (`DecimalBoxShown`), and `Format` keeping a continued statement's own indent (`Format`); `Expand: true` saved without the halves it already says (`Serializer`), and a picture's `Fit` kept through a `Zoom` and not saved as the `Fill` the zoom used (`Picture`); a `ComboBox` saved with its `Items` and not the `Index`/`Text` they choose (`Serializer`), **floating point at the bits asked for** (`BigFloat`: digits a double loses, `Down` and `Up` holding the exact value, `x + 1` refused, and in `Task` a worker with its own libbf context). **A context menu whole whatever it is set on** (`MenuWhole`): assigned in the `MouseDown` that opens it, on a control with no layout manager and inside a `Popover.Show`, measured through the X server |
| `tests/report` | `lib/report`: pagination, the group ladder, the totals, the masthead, the bands that grow, the PDF, printing it with no dialog, `Page` and a paper change pulling the page back both raising no `Page` (a setter must not raise an event), a band taller than the page warned about once through `Logger`, and the five regressions the library shipped once, and a margin side that is not a finite number refused; `Min`/`Max` over numeric text, mixed kinds and names, and a `Decimal` group key (`testExtremes`). **It also holds `lib/charts`' own regressions** (`testCharts`, which is why the project `uses` both): gaps in a line and an area drawn as gaps rather than throwing, `YMin`/`YMax` refusing a non-number, a range wider than a double, a stacked `Line` turned `Bar`, a pie with a zero keeping its indices, a decimated stack's second band on the first, a wheel over the whole series not consumed, a lone slot centred, and the hover on a stacked `Area` finding the band under the pointer and marking the top of it — each seen red against the library before the fix. **And both libraries without their control** (`testDocument`): a `ReportDocument` paginates as the control does, its `Paint` and a `ChartDocument`'s draw call for call what the controls export, and a real `main` project — no GTK, no display — writes a report with a logo and a chart, which `pdfinfo` and `pdftotext` read back for its page count, its paper and its words. **And the form layer** (`testForm`): a `Report` with `Input`/`Signature` is one page with no rows, the fields' rectangles, `PdfDocument.AddFields` and the AcroForm, the empty signature field and the text field's value, the control's `SavePdf`, and the no-PoDoFo refusal; the report header above the page header on page 1 (`Bands`) |
| `tests/markdown` | `lib/markdown`: what the parser makes of each block, the markup a paragraph is drawn as, the pictures (including the one that is not there), scrolling and `ScrollTo` (an assignment to `Scroll` raising no event and a key raising one), anchors in any script and deduplicated (`setup`, `setup-1`), a delimiter row with the wrong cell count not making a table, an intraword `_` closing nothing, a tab indenting a nested item, the export at the width it was asked for, and a pagination that cuts between blocks and never through one. **The selection and the links are asserted on the words and on the frame**: what a drag covers, what a double click takes, that the highlight is painted behind the text and that an export carries none, that a selection survives the column changing under it — which is what it is a pair of offsets for — and, for a link, that a click follows it, that a click past the words follows nothing, that a drag is not a click, and that an anchor nobody claimed scrolls. It also loads `examples/markdown/Guide.md`, so the library's shop window is read by something Margins that leave no room on the sheet are refused by `SavePdf` rather than hanging it, and a side that is not a finite number by the setter. |
| `tests/qr` | `lib/qr`: the encoder against numbers from outside this code — the Reed-Solomon codewords of the standard's annex I example (`01234567` at 1-M) and of the "HELLO WORLD" 1-Q every tutorial walks through, the fifteen-bit format strings and the eighteen-bit version strings of its tables, the data capacities of table 7, and the famous 40-L limits (2953 bytes, 7089 digits, 4296 alphanumerics) at the boundary and one past it — plus the function patterns where the standard puts them, `Bytes` encoding to the same symbol as the text, the refusals, and the SVG and block-character outputs. **The masks the penalty rules choose for six inputs are pinned**, each checked against Project Nayuki's reference, because the zigzag and the wrong cells still make a well-formed symbol that does not scan: a rewrite of section 7.8.3 goes red instead of changing every code in silence. The view is asserted off `Canvas.Dump()` after a synchronous `Save()`: whole pixels a module, centred, black on white because the theme did not get a say, and one fill for all the dark modules |
| `tests/xlsx` | `lib/xlsx`: a workbook written with one sheet of every kind of cell -- text (a postal code that stays text, kept spaces, an escaped `&`/`<`, a control character dropped), number, money (a `Decimal` by its digits), date (the serial plus the style that names the date format, which is the only thing that tells a date from text that shows the same), bool and an empty value that is no cell at all -- read back out of the parts with `Zip` and `Xml`, plus the refusals (a sheet's name, a value that is not its kind, a row wider than its columns) and that a refused write leaves no file. **The reader** is held to a workbook built by hand (`zipBuild`, shared strings, rich runs with a phonetic reading, a sheet whose file name is not its position, an absolute relationship target, absent rows and cells, cells with no `r`, the 1904 epoch, built-in and custom date formats, a hidden row and column, a merge and a formula) and to the round trip of what the writer wrote, with **the cell's own type**: a number is a number, a boolean is `true`, a date is text; `Merges`/`HiddenRows`/`HiddenColumns`/`Formulas`, `FillMerges`, `MaxRows`/`MaxColumns` and `Truncated`, a `Cancellable` that stops the read (and one that does not), `Sheets`, by-name and by-position `ReadSheet`, and the refusals (a sheet not there, an option it does not know, a zip that is not a workbook, a file that is not a zip, an OLE container named as one). A workbook **`soffice` produced** is read back when the machine has it -- shared strings and deflate that are not this repository's. The build without libxml2 is the other branch, where every verb refuses naming the package. `unzip -t` is the second opinion when the machine has it; the program that really opens a workbook is `ExampleExcel`'s `soffice` |
| `tests/ide` | The IDE itself, driven the way a user drives it — including **Arrange in boxes** (`arrange`: a `Fixed` dialog read back as a grid of labels and fields, the editor that takes the height and a *Help … OK Cancel* row split at its gap, with nothing moved sideways, the names and handlers kept and one undo; a region wrapped where it was; overlapping controls refused; and `Arrange.plan` asked directly), **Preview** (`preview`: the dialog names the form, the chosen look reaches the child as `--form`/`--text-scale`/`--theme`/`--rtl` with `LANGUAGE=C` for *as written*, a preview is a child of its own and does not take over Run, Stop takes it away, and the look is remembered), **a project's own tests** (`tests`: New test writes `tests/<Name>Test.js` without doubling `Test`, Run tests fills the page one row per test with failures first, a failed row goes to its file and line, and Check does not ask for `tests/` to be in `sources`), **F1, the reference window and the tooltip** (`help`): which topic each of the three answers picks, that the runtime builds the page when the package is not installed, that the window lands on the member, that a link between two pages is followed, that Back goes back, and that a pointer resting on `File.Load` describes it and goes away — and **installing the project as a user application** (`apps`): the menu item, the dialog, the id a name slugs to, a `.desktop` entry or a Windows `.lnk` with the project's id, a rename that moves it instead of leaving two, and an uninstall that leaves nothing. The runner points `XDG_DATA_HOME` — and `APPDATA` on Windows — at a scratch directory, so the entry is not one anybody's menu will offer Three phases hold what the IDE writes back: `foreign` opens a Latin-1 `.js` and `.form` and drives every road that writes a tab -- save, save all, a source rewrite, a recovery snapshot and its restore, a reload -- asserting the bytes did not move (and that a UTF-8 file holding U+FFFD is an ordinary tab); `prefixes` renames `Btn` beside a `Btn_Ok` and back, so a handler is only ever its control's name plus one of its events; `background` renames a form and a class a form places while that tab is behind another, and saves it. The `git` phase also discards `data[1].json` beside `data1.json` (a path, not a glob) and an untracked folder, reads an `RM` record on both sides of the Changes window, and pushes a new branch with two remotes only after asking which. **The Changes page is driven through its own road**: the tree's two branches and one row per path, the tick of a file row staging and unstaging through `Git` (a file staged and edited again is one row whose letters say `MM`, a new file stays *unversioned* while it is ticked -- the branch changes at the commit and not at the tick -- an **untracked directory arrives as the files inside it** rather than as itself, and the **header's tick takes the whole branch in or out** with one click), *Add to .gitignore* writing the project's own file anchored and escaped so the ignored file leaves the list while its glob-ish neighbour stays, **and the reader's place kept by a refresh** -- the tree is updated in place, so the row a tick was made on is still selected, and the column widths and the scroll are the ones they were -- with the list and the commit box **a pane** whose divider moves the box (`ChangesSplit`, whose height the session remembers); and the same tick on a repository with **no commit yet**, where `git restore --staged` has no HEAD and unticking has to come back out with `git rm --cached`; `recovery` holds an offer nobody answered through a tick and a door out; `forms` deletes on a filesystem with no trash (faked) only after a second question, and says rather than throws when that delete fails. **And three later additions run through the phases they belong to**: `debug` drives the breakpoint dialog (the condition and the message read back out of the arm command, and run-to-cursor refused with nothing running), `goto` opens `Ctrl+T` over the project's symbols and chooses one, and `search` replaces -- the selected occurrence and then all of them -- while leaving a `.form` and a file that is not UTF-8 alone. **And the canvas wears the form's own design properties** (`projects`): `Spacing` as the gap, margin plus border plus padding as the one inset the grid, the outlines and the grips agree on -- a border left out of it puts the far grips two widths off -- a colour the form does not declare coming back off on undo, and a margin past the 1000 a `Padding` carries clamped instead of throwing the form out of the designer; and **a control bound to a command of the drawn form** (`nested`, `Mandos.form`): drawn as itself and not as a stand-in, wearing the command's label and icon by the loader's rule, bound to none of the IDE's commands, and saved with its `Action` and nothing it was lent; the property grid offering the drawn form's commands for `Action` and showing a lent label as a placeholder whose tooltip names the command; and **the command editor** (`ActionForm`, driven from *Form > Edit commands...*): refusing to delete a command in use or to take a name the form already has, a rename carried to the controls and into the code, and undo bringing back the commands with the labels they lend; and a component stand-in hidden by `Visible: false` (`forms`), from the grid and from the file, reopened from a closed tab.; and **the pages of a page container** (`pages`): picking a control on a hidden page shows it, two levels deep and in a switcher with no strip; the design bar's previous and next (off where there is no page to go to), `Ctrl+Page Up/Down` and a click on a real tab or a switcher's button show and select a page, a press on a tab that moves drags the container on the page it was on, and nothing is drawn over the canvas for any of it; none of it is an edit, `properties.Current` stays the page the form opens on while `design.Current` keeps the page looked at, the initial page follows its page through a reorder, the grid's `Current` is the pages by name and choosing one is an undoable edit, and the drawn containers are named `Tabs` and `SideTabs` so a drawing running the IDE's own handlers would show; a page's *Tab* row renames its tab and the tree names it by it, and *Add page* is offered inside a page container and not outside one -- while `projects` holds a new page container arriving with two pages and the palette filling the page on screen, and a new `Split` arriving with two halves drawn on either side of a divider in the middle. `columns` drives the column dialog through the property grid's own button: the cell kinds are the runtime's (`Columns.Editor`), a rename leaves an old `Editable: true` alone, a kind with no option is written as its name and one with options as an object, a link turned into a `Combo` stops being a link, and what the runtime refuses -- a `Min` above the `Max` -- keeps the dialog open with the runtime's own sentence. `records` drives the record editor the same way: a `.record` written into the project appears under its own category, selecting it opens no tab and says in the bar what the double click does, the dialog opens on the class, its naming and its fields in order, a row picks and edits through the controls (a `max` typed reaches the row; a kind change shuts and drops what the new kind does not take), **an option the dialog does not show (`attribute`) survives OK**, what it writes is the file (`Field.Spec`'s sentence keeps a duplicated name and the runtime's refusals out), and Cancel writes nothing. **And `session` holds the window's own furniture**: the size, the dividers, the fold, and the View menu -- the three toggles, the two panels' own choices (views and pages), the editor's line numbers, wrap and syntax theme, and the three *Focus* commands -- with what is away written into `session.window` and read back, and a window resized while the bottom panel is away asserted not to spend that room on it. **`debug` holds the debugger's IDE half** -- the breakpoint dialog's condition, message and hit count (a count that is not one keeps the dialog open), the value of a name under the pointer while stopped (asked of the program, never logged, dropped when the pointer moved), the Breakpoints page (a real cell edit switching one off, hollow in the gutter and cleared on the running program, Enable all, the passes arriving, Remove all), the session keeping breakpoints and watches, a twin project with a file of the same path opening with none of this project's breakpoints, and **a real debugged test run** -- *Debug tests* with the caret in a test method runs that test alone under `--debug`, stops on its breakpoint, carries on, and fills the Tests page; stopped there, `HotSwap.Plan`'s cases and a save taken by the running program (the method it is stopped in told it finishes with its old code) and a field refused on its line, in Problems and in the tab. **`modules` holds the unresolved names** (`Names.unresolved`): a misspelt export with the one name it was close to, a module's private name naming the file that keeps it, a script's top-level name, a runtime name and a use behind `typeof` left alone, the word under the caret not reported, and the live pass's row in Problems and underline at each word's column, a member declared twice in a class and a script's name a library exports. **`data` drives the connection dialog** (`ConnectionForm`) through *Edit connection...* and *File > New connection...*: what the path leads to, a missing database left uncreated by looking, Cancel, a key the dialog does not show kept on OK, and a new name refused for a dot, for being taken and for being empty; and **`settings` the project dialog's accessibility box** -- an untouched box writes no word, *nothing* writes `off`, and the default takes the word out.; a handler written into a long, closed `.js` opens with the new method on screen (`handlers`), a control added to a keypad grid takes its cell like its neighbours and the palette and the control tree scroll the canvas to what they select (`forms`), and Update translations answers with a Toast or, with something to do, a Message (`strings`), and with no folder chosen new projects and example copies go in `~/Bintana`, made the first time (`welcome`); the palette finds the room beside a narrow control (`forms`), and no message in an example is two literals joined (`strings`); a form with two library components opens and a click selects the component (`forms`), opening a project empties the Tests page (`tests`), and every library with prose carries its own Spanish catalogue (`strings`); a Button from the palette on a full form hides no other (`forms`), undoing back to the save leaves the form clean and offers no recovery (`palette`, and `menus` asserts it where it used to save), a save takes the recovery snapshot at once (`recovery`), a component stand-in in a box is saved with no size nobody gave it and the grid offers no `Designing` (`projects`), and Update translations counts what each catalogue has left while every example with `po/es.po` translates all its prose (`strings`); a list of strings edited one item per line through the field's button, as one undo entry, and a `Shortcut` that is still text given the button by its declared type and taking one key typed back over a list (`columns`), a broken `project.btp` warned about once (`settings`), and the last tree's selected catalogue forgotten when a project opens (`tests`); **who may drive the IDE from outside** (`control`: a `ControlPort` on a port the system picks, asked over HTTP -- no token is `401`, a page's `Origin` is `403` even with the token, the token kept in `control-token` is read back by a second start and reaches `ide_state`, which names the project this IDE has open and answers as `structuredContent`, the tools published with their read-only and destructive hints, and a call missing `type` refused by the schema, and the `--control` argument told from the project path it might look like), **and the editing tools over that port** (`controledit`: a form of its own made with `ide_new_form`, a control added on the live canvas while the `.form` keeps its bytes, a refused value, an unknown property, values of the wrong type or outside a property's list (`"false"` and `0` for a boolean, `"120"` for a width, `Middle`, the form's own, one given to `ide_add_control`) refused before the setter with `bintana check`'s sentence, and a taken name each leaving the undo stack as it was, the whole call one undo step, `ide_save` and the `.form` read back, a handler and its body in the editor before the `.js`, a rename through `ide_set_properties` moving the handler in the `.js` and refusing a runtime global and a non-identifier, `ide_check` seen held while `bintana check` runs and answered `exit <code>` when it exits, and the form deleted after), **and the rest of what an agent needs** (`controltools`: the palette's classes, a class described with each property's text and values and each event's arguments, two properties set as one undo step and a refused pair putting back both, a control read as the form holds it, undo, redo, select, delete and undo again, the canvas as a PNG, a file read by name without switching tabs, one exact edit as one step of the editor's undo and the zero- and many-match refusals, a whole file set and a deletion, a syntax error the edit made named by `ide_problems` and gone once put right, the suite's program run to its exit with its output and code, then a project made by `ide_new_project` whose form runs until `ide_stop` ends it, and back to the suite's project), **the Agent access window** (`agentform`: opened from Edit, one per IDE, the box opening the port on a number the system picks, the address and token it shows reaching the server and written into a client configuration, a refused call listed and in Output while a read is only listed, a new token refusing the old one at once on the same address, the listener the same through every change of token, the token turned off -- a client with no Authorization let in on the same address, a web page still refused, the configuration with no headers, the choice remembered -- and on again refusing at once, and nothing answering once the box is unticked); and **every example's form is what the designer would save** (`exampleforms`: each example copied, opened, and each form serialised as Save writes it and compared with the file, a differing one left beside the run as the text to put in `examples/`) |

**The Git view is a tab** (`git` phase): double-clicking a changed file in the
side panel opens its diff in the tab; **History is the side panel's page beside
Changes**, with the commits and the files each touched, and choosing a row opens
its diff in the same tab. The tab is only the diff, titled
`diff: <file> (<branch>)` for a change and `Commit: <file> (<branch>)` for a
commit; its icon bar walks the differences and the changed files, and
fetch/pull/push and Open file are the menu's. The side panel is the only
list of changes, the only list of commits and the only place a change is staged
and committed. The two old windows
(`GitForm`, `LogForm`) are still driven directly by the phase, as the first shape
and as their own regression tests.

**A shipped library is held to its page the way the runtime is.** `tests/api.sh`
proves `docs/llm/report.md` documents everything `Report` publishes; it cannot
prove any of it is true, and for a library that draws, *true* is what the reader
needs. `tests/report` -- and `tests/markdown`, which is the same shape -- is the other half, and its shape is the reusable part:
`Save()` runs the same `Canvas_Draw` synchronously against an image surface, so
`Canvas.Dump()` on the next line is **that page's** calls — which is how a banded
document is asserted page by page with no screen and no waiting for a frame,
which would only ever show the current page. Off that dump it reads the words
that landed, the font each one was drawn in, and the transform the page was
placed with.

Two of its assertions are worth knowing about because they are not obvious. The
font in force for a run is the last `Font` line before its `Text` line, which is
how "one band's `Bold 18` leaked into every row under it" becomes something a
test can say. And **a frame that ran to the end is proved by the dump**, not by
`Save()` returning: the clip it opens and the `Pop` that closes it are in the
dump, and a frame that died halfway has neither. That assertion was written when
a throwing `Draw` could not be seen from outside at all; `Save` and `SavePdf`
fail now (`bta_emit_ok`), and the dump is still what tells a frame that finished
from one that merely did not throw.

`tests/ide` loads the **real** `ide/**/*.js` — its `project.btp` points at them — and
its `.form` files and `icons/` are symlinks to the IDE's own, so the two cannot
drift. A change to the IDE that breaks the IDE breaks this test.

## Running part of it

Both large projects can be asked for a part of themselves, and **they mean
different things by it**, because they are different shapes of test.

**An uncaught error in a handler is a failure.** The runtime prints one and
carries on -- right for an application, wrong for a suite -- so the driver takes
them over with `Application.OnError` and counts each as a failure with the place
it came from. It was added the day a window shipped throwing six of them into a
run that said *0 failed*: every assertion the phase made was true, and the
window was broken.

`tests/ide` is sixty-nine **phases**, each a generator with a scope of its own,
listed in `PHASES` at the bottom of `Driver.js`. `./tests/run.sh ide <name>` runs
every phase up to and including the last one whose name contains `<name>`:

```
welcome files designer palette pages clipboard arrange taborder preview tests
completion snippets folding handlers events goto images sounds watch foreign
prefixes background tooldirs treefolders inherited selfns views document help forms nested
projects menus folders strings settings columns records export installer apps
errors problems lex names refs outline modules check access quick recovery
unsaved session binding search git debug launch running
```

`unsaved` is the one about losing work: every road that used to drop typed
text without asking -- Close all and Close others, leaving the project,
writing a handler or renaming a control into a `.js` with unsaved edits,
renaming a form with its `.js` open -- and the recovery snapshot a clean close
or a discarded project leaves behind.

`./tests/run.sh ide list` prints that list, which is the copy that cannot go
stale; the one above is here to be read.

The saving is the point of it: `welcome files` is **125** assertions and
`designer` **428**, against **3379** for the whole project — measured at 4.0 s,
9.8 s and 548 s on the machine this was last run on, where what carries over to
another machine is the proportion and not the seconds. Iterating on an early
phase stops being minutes a time.

**It runs a prefix, not a selection**, and that is not a limitation to be fixed
later — it follows from what the test *is*. The phases are a narrative: each one
works on the project the ones before it built, renamed and edited, so a run can
stop early but cannot start late. Making them independent would mean each building
its own fixture, which is a different and much larger test.

**And a phase that opens a project goes through `openFresh`**, not through
`ide.openProject`. Since `Session`, opening a project gives it back the tabs it
was left with — so reopening the temporary project in the middle of a run would
drag the previous phase's strip along, and three phases assert what a fresh one
looks like. `openFresh` closes the tabs and forgets the remembered sessions
first, which is what a first open really is; it also keeps one run of the suite
out of the next one's settings, since `examples/hello` and `ide/` are the same
two paths every time. The `session` phase is the one that must *not* use it.

A partial run says so — `ide: 365 passed, 0 failed  [only welcome, files,
designer]` — because a green line that reads like the whole suite when eight of
a phase never ran is the worst thing this file could print. The same reason
`run.sh` exits 2 on a project name that matches nothing, instead of passing
without having tested anything.

One consequence worth knowing: only the `running` phase used to end the run (it
reports from the child's exit callback), so a run that stopped before it reported
nothing and hung until the timeout — which reads exactly like a frozen test.
`drive` now reports when the generator finishes, and whoever ends the run on its
own says so with `reportsItself`.

### tests/widgets selects

`tests/widgets` is 417 tests listed in `TESTS`, and a filter there **selects** rather
than running a prefix — `./tests/run.sh widgets record` is 201 assertions in a
few seconds, against 9880 for the whole project. It can select because these tests are
independent: each builds the controls it needs and deletes them again. The two that
are not say so in the file:

- `Serializer` runs first and stays first: it has to see the form exactly as the
  `.form` left it, and everything after dirties it.
- `Exec` is the asynchronous tail — it reports and quits — and what it checks
  includes what `Terminal` and `TimerShorthand` left behind, since a terminal's
  text is only readable a beat after being fed and a timer has to have fired. So
  `NEEDS` pulls those in both directions: asking for the tail brings them, and
  asking for either of them brings the tail that finishes them. Without the second
  direction, `run.sh widgets terminal` answered with half of the terminal's
  assertions and looked complete.

Two things filtering exposed, both of which had been unreachable:

- `checkTimers` reads what **`TimerShorthand`** sets, not `testTimer` — the filter
  `timer` matched both by substring and hid it. Asking for `terminal` did not, and
  the run died in an async callback where `Form_Open`'s try/catch cannot see it.
- `finish()` swept the scratch directory unconditionally, and listing one that was
  never created throws — from inside the catch that calls `finish()`, so the run
  reported nothing and waited for the timeout. Cleanup that fails must not sink the
  report.

Both are the same lesson: **a path the suite never takes is a path nobody has
tested**, and running part of a test suite takes paths the whole one does not.

## Windows, where the suite gets a desktop

```sh
./tests/run.sh smoke
./tests/run.sh widgets
./tests/run.sh widgets =DesignHeightShort
HEADLESS= ./tests/run.sh smoke      # this screen, for an icon or a theme
```

Windows has no Xvfb. `tests/run.sh` builds `tests/win-desktop.c` into
`build/win-desktop.exe` with the MSYS2 compiler and starts the runner on a
private `CreateDesktop` desktop, so no test window appears on the screen being
used. The child still sees an ordinary display, which is why `tests/runner`
takes its usual path instead of looking for `xvfb-run`. A machine without a
compiler falls back to the real screen with a sentence, and `HEADLESS=` is the
way back on purpose.

`tests/check.sh`, `tests/api.sh` and the console projects (`tests/pack`,
`tests/qr`, `tests/xlsx`) need no desktop. `tests/platform.sh` runs the console
project `tests/platform` on any host: its `Main.<platform>.js` variant (one
per system, each comparing `Environment.Platform` with its own hardcoded
`"linux"`, `"windows"` or `"macos"`) is selected by the logical `"Main.js"` in
`project.btp`, and CI runs the same command on Linux, Windows and macOS. `tests/ide` needs its `.form`
symlinks; a checkout without Developer Mode stores them as text files, and the
runner skips it with a warning, as `tests/check.sh` already does. `tests/serial`
has `tests/serial-win.sh` for a Windows port. The tests that need `/bin/sh`,
`xdotool`, `chmod`, `ln`, `gio`, `desktop-file-validate`, `soffice` or a POSIX
collation skip themselves with a line saying so; they are not failures.

`tests/run.sh` sets `GTK_IM_MODULE=none` on Windows. GTK 4's Win32 IME filter
crashes when a window message reaches a context that has already been destroyed
(the stack is in `libgtk-4-1.dll`), and it can land under any test once the
suite has been up for a few minutes. No test types IME text on Windows, so the
suite runs without one; that is a workaround for a GTK bug and not a runtime
setting. The other crash a native run used to take, a `g_utf8_to_utf16`-with-NULL
segmentation fault near the end, was GTK 4.24.1's clipboard
([`UPSTREAM-windows-clipboard-crash.md`](issues/UPSTREAM-windows-clipboard-crash.md)):
with `testClipboard`'s round trip skipped on Windows, no run has crashed since
(2026-11-12).

Measured on Windows 11 26H2 (2026-11-14), the whole `./tests/run.sh` on that
desktop with `TIMEOUT=2400`: `tests/ide` 3839/0, `tests/markdown` 171/0,
`tests/qr` 120/0, `tests/report` 259/0, `tests/smoke` 171/0, `tests/widgets`
6485/0 and `tests/xlsx` 57/0 -- 11102 assertions, none failed, with the
clipboard round trip skipped because of the GTK crash above. The crowding
failures in [`docs/agents/testing.md`](agents/testing.md) (the run of
2026-11-13 was 6370 passed, 2 failed) did not appear in this one; an earlier
run under gdb was 6112 assertions and 53 failures, many of them the slower
debugger and HTTP timing. `tests/ide` runs there with the terminal's
`cmd.exe` replacing `/bin/pwd` and the debugger accepting either separator in
a breakpoint's file.

The Windows differences worth knowing before reading a red run:

- **`Exec` merges stderr in C there.** GLib's `STDERR_MERGE` loses a console
  child's stderr on Windows, so the launcher always pipes both and
  `Exec.Wait`/`onLine` fold them. Without it a child's `Bintana error:` line
  was empty in `Output` and present only under `Stderr: "separate"`.
- **`testExecWait` holds `bintana-exec.exe`'s command line.** An empty
  argument (GLib's spawn drops it, the helper's `+` prefix carries it), a
  quoted argument ending in a backslash, and a `.cmd` found on `PATH` by its
  bare name with its exit status; the last is Windows-only. All three were red
  against the helper as first committed (2026-11-14). On Windows it also holds
  the lookup: the call's own PATH spelled `Path`, and `sort` or an unknown name
  absent from that PATH being Linux's `no such file or directory` rather than
  System32's `sort` or an `ExitCode` of 127.
- **`Exec.Wait.Output` keeps the child's line endings.** The line callback
  strips CRLF; a test that splits `Output` on `\n` uses `outputLines()` in
  `WidgetsForm.js`, or it compares a `\r` the platform put there.
- **There is no shared MIME database in the build tree, and `File.Info`
  answers the extension for the common media types** — `application/pdf`,
  `image/png` and their siblings — so the PDF assertions still mean something.
  A real content type is never overruled; only a platform answer that is just
  a dot-suffix is.
- **Several POSIX controls have no Windows counterpart.** `Printer.Send` opens
  the native, modal print dialog, which its own loop owns: a timer cannot
  close it, so `PrintAtQuit` skips. `Stop()` is `TerminateProcess`, which
  reports status `1` rather than a signal's `-1`, and there are no process
  groups: `ExecKill` skips. `DISPLAY` is X11's, so a console child still has a
  display: the form-needs-`DISPLAY` control skips while its `main` half runs.
- **The colour chooser is modal and nothing in JS can close it.**
  `testFileDialog` already refuses to open one for that reason; the two
  `Dialog.Color` calls got away with sitting open on Linux. It is skipped on
  Windows and only its refusals are asserted. The font chooser runs there: it
  had been skipped as a crash that turned out to be the clipboard's.
- **`ZipArchive.ExtractAll` refuses more names on Windows** (`:`, devices such
  as `CON`, a trailing dot or space, `<>"|?*`), and `testZip` asserts those
  refusals there and that `12:30.log` extracts elsewhere.

## What a test has to prove

**Make the round trip.** Assigning `TextBox1.Text` from JS has to reach GTK, come
back as a real `changed` signal, and land on `TextBox1_Change`. Asserting that a JS
property remembers what was assigned to it proves nothing about the binding:

```js
this.TextBox1.Text = "hi";
check("assigning Text raises Change", this.changes > before);
```

**Drive the UI, not the model.** `tests/ide` selects in the tree by setting
`FileTree.Key`, presses buttons with `Btn.Click()`, chooses menu items with
`Mnu.Click()`, and clicks the canvas through `Glass_MouseDown(x, y)` — the same
handlers the runtime would dispatch. The palette is exercised by clicking its real
buttons:

```js
palette(ide, "CheckButton").Click();
```

**Compile what was rewritten.** After the IDE edits a `.js`, `new Function(source)`
is the only honest way to claim it is still valid JavaScript.

**Assert against the layout, not against arithmetic.** Where a control ends up
inside a `Frame` is the theme's decision, so the test asserts that the real position
differs from the naive sum — if they matched, the test would be proving nothing.

## Two things that will bite

**Wrap `Form_Open` in try/catch.** An uncaught throw aborts `Form_Open` before
`Application.Quit` is ever reached, and the run hangs until the timeout instead of
failing with a message.

**Anything that depends on layout needs a frame first.** `PickAt`, `OriginIn` and an
unset `Width`/`Height` all read GTK's allocation, and a widget just created — or one
whose container was just made visible — has none until the main loop runs again.
`Form_Open` itself runs *before* the window is presented.

`tests/ide/Driver.js` is a generator for exactly this: each `yield` hands control
back to GTK for a frame.

```js
ide.openNamed("Form1.form");
yield;                       // hand GTK a frame
```

**One frame is not a promise.** GTK does not have to have allocated anything by
the next turn of the main loop, and under load it often has not — which is what
made a handful of these tests fail once every few runs on a busy machine. Never
count frames; wait for the thing itself:

```js
yield* until(() => ide.designer.rectOf(button).w > 0);   // a specific fact
yield* settled(ide);                                      // the layout stopped moving
```

`until(cond)` polls a frame at a time and gives up after thirty, so a genuinely
broken expectation still fails with real values rather than hanging.

**`tests/widgets` has an `until` of its own, and a waiting test has to be
counted.** It is callback-shaped rather than a generator — the assertions that
depend on the wait live inside it — so a condition that never comes true does not
fail loudly: it pushes its failure two seconds later, by which time the run has
reported, and the assertions inside it simply never ran. The total comes out a
few lower than the day before with nothing red to explain it. That is how a whole
block of `testWindowState` sat unrun for as long as it did, and why the sanitizer
— slow enough for the timeout to land first — is what finally showed it. `until`
counts what is outstanding now and `finish()` refuses to report while anything
is, so the silence is a red line again.

`settled(ide)` waits until two consecutive frames report identical geometry. Use
it around anything that reads **drawn** geometry, which is more than it sounds:
`align` works off the inset (drawn size against requested size) and `distribute`
off drawn positions, so driving either before the layout has settled measures the
previous frame and moves controls to where they used to be — *before* the call as
much as after it.

That distinction found a real mistake. `align left moves the others to the
anchor` asserted that two controls ended up with the same `X`; it only passed
because the insets had not been measured yet and both came back zero. Aligned
means the same *drawn* edge, and a Frame and a Label need requests one pixel
apart to get there.

The driver also waits for the first allocation before starting at all, by polling
`FileTree.Width` (a widget with no size of its own reports zero until GTK has
allocated the window).

## The public surface, which the suite does not cover

```sh
tests/api.sh
```

The public surface is meant to be **written down completely** — an application
author should never have to open `runtime/src` to learn whether a property
exists. Two checks make that a claim rather than a hope, and they are split by
what each of them can see:

- **`tests/api.sh` is here**, where the C, the prelude and a display-less
  runtime are. It parses the `JSCFunctionListEntry` tables and every `bta_emit`
  call, and fails when a member has no signature or no description beside it,
  when an event's comment disagrees with the arity it is raised with, when a
  library's events do not match the code that raises them, when the C throws
  a `JS_ThrowInternalError` (a class the engine makes uncatchable, so a refusal
  in it is one no program can handle), when a link in the Markdown that
  stayed points at a file that is gone, or when an example folder is in no
  chapter of `examples/tour.json` (or in two) or `examples/README.md` is not
  what `tools/examples.sh` writes from it.
- **`api.json` is the contract between the two halves**: every widget class
  with what it declares and from which class, every global with public members,
  the types no global holds, and the libraries' classes with their events. It
  is built by `tools/apijson/Catalog.js` out of the runtime's own verbs, and
  `tests/api` sources the same builder — so the file is compared with a second
  answer built here, and that answer is then held to the C: every member of a
  registration table, every event a `bta_emit` raises, every `type X` name and
  every nested global must be in it or the check names what is missing. **That
  is the half a repository with only the file cannot ask** — from `api.json` a
  page can be verified, and the file cannot be verified from itself. A
  description edited in the C and not regenerated is red here, which is what
  `./tools/apijson.sh` is for.
- **The pages are the other repository's.** `bintana-docs` checks every page
  against the same manifest: a member with no row, an event documented with the
  wrong number of arguments, a long page that lists a member and never explains
  it, a page the row writer would change, a link that does not land. Its CI
  builds the runtime at the ref in `bintana-ref.txt`, regenerates the manifest
  and compares it with the one it fetched, which is where the two halves meet.

It parses rather than links, so it answers when the runtime does not build,
which is the same bargain `tests/icons` and `tests/styles` make. The numbers
`./tests/api.sh` prints as this is written (2026-11-30): 15 class statics, 407
global verbs with their parameters named, 1351 members and events saying what
they are for, in C and in JavaScript, 7 members checked for shadowing a base
one, 466 members held to `api.json`, 29 top-level names in `lib/` with no two
libraries claiming one (a module counts only what it exports, which is why
`lib/markdown` becoming one took the figure from 88), all 69 globals the
runtime installs accounted for, every example in a chapter of
`examples/tour.json` with `examples/README.md` written from it, and 390 links
over the 91 pages that stayed. Every one of them has been stale at some point in this
repository.

**A library's events are read from the code that raises them**, which is the
one thing no class can answer about itself: `Widget.EventNames`,
`EventSignature` and `EventDoc` take `{ Sources: [...] }` and answer for a class
this process never ran out of its own `Emit(...)` calls, with the signature
comment above the `static Events` line that declares them — `static Events`
gives the order and is not what makes an event exist. `tests/api` parses the
same files with its own regexes and fails when a raise is missing from either
side, when a library event has no comment beside its declared list, or when the
declared arity and the emitted one disagree. Two readers, held to one answer,
because a scanner that misses a raise is otherwise silent.

**The class statics are read from where they are installed**, which is the hole
this had: `Widget.New`, `Types` and `Available` are built by
`JS_SetPropertyStr(ctx, ctor, …)` and are in no `JSCFunctionListEntry` table, so
the member scan could not see them. They are public, the IDE calls them, and
nothing would have failed had any of them lost its row — which `bintana-docs`'
check now demands, native statics only, out of the manifest.

**And every method and event declares its parameters**, which is what makes a
signature a fact instead of a sentence: a one-line comment above the C entry (or
above the class row for an event) is turned by the build into the table
`Widget.Signature` and `Widget.EventSignature` answer with, and the check fails
on a method or event with none. The first run found five events whose comment
had borrowed a same-named method's parameters: `ListBox.Select` is a method
*and* an event, and the two are asked about separately.

**And every native verb of a global does too**, which it did not: `File.Load`,
`Locale.Text`, `Widget.New` and 160 more were registered outside a class table
and the IDE's popup said `(...)` for each. The check asks `Widget.Members` of
every global the runtime installs and fails on a `Method` or `Static` with no
`Signature` — proved by deleting `/* Load(path) */` and watching it name
`File.Load`. A verb written in JavaScript passes without a comment, because the
parser reads its parameters out of its own source. **What a member is for**:
`tests/api.sh` fails on a native member or event with no description beside its
C entry, and `tests/widgets` asserts `Doc`, `Native` and `EventDoc`, while
`tests/ide`'s `completion` holds the popup's plain first sentence.

**Which globals are *installed* is asked of the runtime**, not parsed out of the
C and the prelude: `Runtime.Globals()` is what is on the global object — so
a name added anywhere is in it by construction — and `Widget.Members` says
whether anything public hangs off it. A global with members must be in
`api.json`, and a name with none — the language's builtins, the prelude's
helpers — is not part of the surface and is not demanded
anywhere. That is what moved the count from 39 to 36.

**The event arity is the half worth having.** A missing row is obvious the first
time somebody looks for it; a signature that is confidently wrong is not.
`MouseWheel` was written `(dx, dy, ctrl, shift)` in three documents and passes
two, for as long as nobody counted.

**`tests/api.sh` runs in CI**, which the desk scripts (`tests/bench.sh`,
`tests/icons.sh`, `tests/styles.sh`, `tests/pack.sh`) do not: it parses C
and Markdown, opens no window and costs a second, and every claim it checks is
the kind that rots without looking rotten.

**It asks the question the other way round too**: the checks above ask whether
what exists is written down, and the link check asks whether what is written
down still exists. `docs/issues/ISSUE-printing.md` was deleted the day printing
arrived and two pages went on pointing at it, still saying there was no printer
in prose that read as current. Code spans are taken out first, so an inline
example of Markdown syntax is prose about the format and not a link; a `.md`
under `examples/` is that project's own data and outside the scope, which is
what lets `examples/markdown/Guide.md` point at a picture that is deliberately
not there.

## The elements API, which needs no display

```sh
tests/media.sh
```

`Media.Element` and the classes behind it are the one part of the runtime
whose behavior is not a control's: a graph of GStreamer elements, a bus and a
withdrawal of messages from them. `tests/media` is a console project -- no GTK,
no window -- and `tests/media.sh` gives it a binary and, more importantly, a
`timeout`: **a pipeline the accounting forgot to answer keeps the console loop
alive forever, and a red run is what that has to look like.** The last scenario
is deliberately silent (no handler at all), so a regression there is exactly
that hang; the others assert the conversions, the refusals, the graph rules,
the bus kinds -- the `element` message among them, held to the `level`
element's two channels of dB numbers -- `Eos` flushing a WAV header whose
sizes are then read back, and `pad-added` over the suite's own `win.wav`.
`Media.Devices` is held to its shape on whatever the machine has (a runner
has no camera, and the per-device half says it skipped) and to listing each
device once -- red without starting the monitor, which answers a device per
provider. `Video.Attach` needs a display and is `tests/widgets`'s
`MediaAttach`: a live `videotestsrc` at the program's own caps over a
Video's clip, then `Play` back to the clip, red without the picture being
handed back. The elements it builds are `plugins-base` and `plugins-good`'s,
plus `textoverlay`: Debian and Ubuntu package the pango plugin that carries it
as `gstreamer1.0-x`, and a runner with only the first two stops at the first
conversion.

Four scenarios hold the lifetimes of the subscriptions, each of which crashed,
hung or leaked before: `busDrop` (a handler takes another wrapper of the same
bus off mid-dispatch), `restart` (an `eos` handler plays the pipeline again,
and only the accounting can end the second run -- a regression is the
timeout), `removedInTeardown` (a `pad-removed` handler that allocates while
the pipeline is finalised) and `subscriptionsGo` (twenty pipelines in a row,
with the file descriptors counted: a subscription lives with its pipeline, not
for ever). `tests/media.sh` sets `MALLOC_PERTURB_=165`, without which
`busDrop`'s use-after-free read stale memory and passed.

**Both hosts run it**: `bintana-gui` (the default) through `bintana-gui-media`,
and the core -- `BINTANA=./build/bintana tests/media.sh` -- through
`bintana-media`, which a `main` opens on its first touch of `Media`. CI runs it
both ways, 102 checks each, `decodebin`'s `no-more-pads` among them -- a signal
with no arguments, which the marshaller used to drop --
`Runtime.Parts()`, whose `media` row must be ready exactly when `Media` is
available, with a file when it is and a reason when not, and `Probe.Media` on the
suite's WAV, on an Ogg it writes with tags, on the cover of an MP3 and a FLAC
(`tests/media/cover.*`, 0.3 s of a tone and a 16x16 PNG, made with ffmpeg), on
`Element.Seek` taking the frame at 0.5 s of `tests/media/clip.webm` (a second of a
moving ball, so it differs from the first) and refusing a negative time and a
graph in Null, the bus's `tag` message on `cover.mp3`, `Duration` and `Position`
after a preroll, on
a missing file and a text file
(7 checks in a build with no GStreamer or no part installed, where
`Probe.Media` must refuse rather than answer `null`). It also runs in CI with
the hidden-GStreamer build beside it: `no-gst` builds with a `pkg-config` that
answers no for `gstreamer-1.0` and runs `tests/media.sh` against *both of that
build's hosts*, which is the only build that proves the refusal half compiles
and runs (`Media.Available` false, `Media.Element` naming the package).
`tests/headless.sh` runs `examples/convert` -- `lib/media`'s `Transcode` -- in the core: `win.wav` to Ogg
Vorbis, then the same again refused for an output that is already there, and a
file that is not media refused by `Start` before an output exists, the frame at
0.5 s of a video as a PNG (red when a paused pipeline owed a `main` nothing) and
a video converted to WebM -- and
`Probe.Media` as the first touch of the media part in the core, and
`--parts` in both hosts, in the build tree and copied to a directory with no
part beside them, where each says `not installed` and the places it looked.

## ODBC, which needs a driver

```sh
tests/odbc.sh               # sqliteodbc, and psqlODBC when a server can be had
POSTGRES=1 tests/odbc.sh    # the PostgreSQL half is required (CI)
POSTGRES=0 tests/odbc.sh    # sqliteodbc only
```

`Database.Odbc` is tested through real drivers, never a stand-in. `tests/odbc`
is a console project; the script writes an `odbcinst.ini` and an `odbc.ini` of
its own and points `ODBCSYSINI` and `ODBCINI` at them, so a DSN configured on
the machine neither helps nor breaks a run. sqliteodbc needs no server and is
required (no driver, exit 2 naming the package). The PostgreSQL half starts
`postgres:16` in Docker on `127.0.0.1:55433` when the image is already there --
it is never pulled silently -- with a password holding a `;` and a `}`, which is
what proves the connection string's bracing against a driver that reads it.
**A driver's messages come translated** (libpq answered in Spanish here), so a
check on a failure reads `Code`, the SQLSTATE, and never the text.

**`examples/invoices` runs there too**: its `--selftest` -- two invoices typed
into the bar (a price with a comma), a third refused in the middle of its
lines, a delete, and the status line wide enough to read -- once on
sqliteodbc and once on PostgreSQL, on a virtual
display through `tests/try.sh`, and the script compares the one line it
prints. The self-test empties its tables, so it refuses to run unless
`INVOICES_ODBC` names the database.

`tests/widgets` has `testDatabaseOdbc`, which runs in every build: the refusal
naming the package where there is no driver manager -- the `no-libxml` CI job
is also the build without unixODBC, and says so -- and the manager's own
`IM002` for a DSN that is not there where there is one. Windows keeps its
drivers in the registry, and running `tests/odbc` there is stage 6 of
[`odbc-plan.md`](plans/odbc-plan.md).

## A serial port, which needs a peer

```sh
tests/serial.sh
BINTANA_SERIAL_PORT=COM3 BINTANA_SERIAL_LOOPBACK=1 tests/serial-win.sh
BINTANA_SERIAL_PORT=COM3 BINTANA_SERIAL_PEER=COM4 tests/serial-win.sh
```

On POSIX, `SerialPort` is a tty: the kernel's line discipline, configured
through `termios`. `tests/serial` is a console project -- no display -- and
`tests/serial/peer.c` makes a pseudo-terminal with `posix_openpt` and hands the
slave's path in `BINTANA_SERIAL_PORT`. A pty is a tty, so the same
`tcgetattr`/`tcsetattr` path a USB adapter takes runs; the test opens it, sends
`PING` and reads `PONG` as a line, switches to byte mode and reads the two
bytes `0x00 0xFF`, and closes. `tests/serial.sh` gives it a timeout, because an
open port keeps the console loop alive until `Close` -- the accounting is part
of the assertion.

On Windows the loopback is one USB adapter whose TX is tied to RX, or HHD
Software's script port running `Loopback Serial Port (Push Model).ts`:
`BINTANA_SERIAL_LOOPBACK=1` sends the same line and the same two bytes back
through it, so no second process is needed. The peer mode is a pair -- a
com0com pair or HHD's bridge -- with `tests/serial/peer.ps1` on the other end,
opening it with the .NET Framework's `System.IO.Ports.SerialPort`, so the
runtime is tested against a stack it does not share. `tests/serial-win.sh`
waits for the peer's ready file and checks it answered.

**The test opens the line on one handle and the bytes on a second**, with
250 ms after the close and after the reopen. HHD's driver blocks the second
write on one handle: the first `PING` echoes and the next `WriteFile` stays
pending until `Close` cancels it with `ERROR_OPERATION_ABORTED` (995). A real
UART does not need this. With it, the peer mode passed five runs in a row on
2026-11-11 (19 assertions each); HHD's script-port loopback is flakier on its
trial and passed four of five in later repeats.

The pair is a kernel driver, and **com0com 3.0.0.0's signed driver is
cross-signed in 2017, which Windows 11 with Secure Boot refuses with
`CM_PROB_UNSIGNED_DRIVER` (Code 52) even though its catalog verifies**. HHD's
driver is signed by *Microsoft Windows Hardware Compatibility Publisher*
(Attested) and loads under Secure Boot. The script says what is missing and
installs nothing.

The refusals are the other half: an unknown option, a speed below 1, nine data
bits, an unknown parity or flow control, three stop bits, an empty `EndOfLine`,
`Open` with no `PortName`, `Open` on `/dev/null` (not a tty), and `Open` on
`COM999` (a port Windows does not have). `BINTANA_SERIAL_OPTIONAL=1` runs those
and skips the data path with a line that says so; the `windows` job runs that
way, because it has no pair. A real adapter's modem lines are the by-hand half.

`tests/widgets`' `SerialPort` holds the part: the properties, their
serialisation, and `FormPart.Types()`.

## A tray, which needs a status-notifier host

`tests/widgets`' `Tray` checks the object without showing an icon: the
one-tray rule, `Icon`/`Tooltip`, a menu that round-trips, the whole validation
tree (a missing `Text`, a missing `Action`, a duplicate action, a separator
with children, `Enabled` that is not a boolean), and `OnClick`/`OnMenu`
refusals. `Show` is deliberately not called from the suite itself: with a watcher
on the developer's desktop it would put an icon there, which the suite must never
do.

A child on `dbus-run-session` with no watcher is the other half: `Tray.Available`
is false and `Show` answers with a sentence naming `StatusNotifierWatcher`. A
third has `dbus-test-tool echo` answer for the watcher, on a bus of its own: the
icon outlives the last name of its tray, a real `Activate` reaches `OnClick`, and
hidden it goes (skipped, saying so, without the tool). The
real icon and menu are by hand on XFCE/KDE, and on GNOME with the AppIndicator
extension. The Linux backend itself is a `StatusNotifierItem` plus
`com.canonical.dbusmenu`; a private bus can call `Activate`, `GetLayout`,
`GetProperty` and `Event` without a panel, which is how the menu layout was
measured.

## Reproductions kept by hand

`tests/manual/` holds two standalone C programs and one Bintana project. None runs
in the suite and each earned its place by settling a question the suite could not:

| | |
|---|---|
| `cairo-cost.c` | what a frame of drawing costs, per figure and per point, straight against cairo. It was written before there was any binding to measure through, and it is what says the cost is in **covered pixels** -- 5,000 points as a readable curve 2.15 ms, the same 5,000 as a zigzag 109 ms. The numbers are in [widgets.md](https://github.com/getbintana/bintana-docs/blob/main/docs/widgets.md#drawingarea-and-painter) |
| `completion-popover.c` | sixty lines of plain GTK, with `gtk_source_init()` on one line that can be commented out, which is the shortest demonstration that the completion popover's collapse is a **missing initialisation** and not a bug in whatever provider is loaded. Being plain GTK with no `GApplication` of its own, it also shows that *where* the call goes matters |
| `touch/` | a Bintana project that logs every pointer event with the milliseconds since the last, on screen and in `probe.log`, and `inject.ps1`, which makes a Windows guest with no touch screen believe it has one (`InjectTouchInput`: tap, long press, swipe, pinch, two-finger pan). It answers *what does a finger reach a window as* before any gesture is designed. **`inject.ps1` has not been run**: it was written from the API's documentation, and a first run on Windows is its test |
| `touch/run.sh` | the same question on Linux, with a **virtual touch screen** (`touchsim.c`, uinput: tap, hold, swipe, pinch, rotate, two-finger pan; the one part run with `sudo`) and `gtkprobe.c`, plain GTK with every gesture grouped on one area. Part 1 says whether GTK delivers each gesture; part 2 plays the same touches at the TouchProbe project and counts what the runtime heard. It opens two windows **on the screen it is run from**, so it is for a person at the machine; not run by an agent, and not yet run at all |

The C ones are compiled by the comment at the top of each file. They are kept rather
than deleted because the question each answers comes back: the first every time
somebody proposes drawing more points, the second every time a popover misbehaves.

## Icons, which the suite cannot judge

`tests/icons.sh` checks every `Icon` declared in a `.form` against the icons this
desktop really has, **without a display**: it reads the theme and what it
inherits off the disk, adds the symbolic set GTK4 embeds in its own library, and
adds whatever the project ships in `icons/`.

**And whether the file it found will actually draw**, which turned out to be a
second question and not the same one. GTK 4.20 replaced the librsvg path for
symbolic icons with a parser of its own, and that parser does not apply
`transform` — so a theme that positions its artwork with one draws every such
icon outside its own box. elementary-xfce does it in 120 of its 258 symbolic
icons: the file is there, the name resolves, `Application.HasIcon` says yes, and
the button is blank. It was found by an arrow that would not appear in
`examples/agenda`, and the tool now reports those separately from the ones that
are simply absent.

Like the runner, the tool is a **Bintana console project** (`tests/icons`) and
the `.sh` is the bootstrap. Reading the themes off the disk is not an
implementation detail here but the whole design: `Application.HasIcon` would
answer about whatever display the process has, and a console project has none, so
the Adwaita-under-Xvfb mistake is not available to make.

It exists because the suite structurally cannot answer this. Under Xvfb GTK falls
back to Adwaita, so a name Adwaita ships and the user's theme does not passes
every assertion and draws nothing on the screen -- `view-more-symbolic` did it
once and `view-table-symbolic` did it again, the second time behind a
hand-written list of forms that had drifted from the directory.

```sh
tests/icons.sh            # every .form in the tree
tests/icons.sh ide        # only that directory
```

It exits non-zero when something is missing **or blank**, so it can be a step in a
checklist;
it is deliberately *not* part of `tests/run.sh`, because what it answers is about
the machine it runs on and CI's machine is not the one anybody looks at.

## Style classes, which it cannot judge either

`tests/styles.sh` is the same bargain for `Style`: it reads the theme's own
selectors and prints which classes exist and what each is written for — whether
it is qualified for a node (`button.suggested-action`), and whether its rules are
about the children rather than the thing carrying it (`.boxed-list > row`). It is
a console project too (`tests/styles`), and it reads the theme straight out of
the library: `gresource extract` writes to its output and the lines *are* the
answer, so there is no temporary file and no trap to remove it.

```sh
tests/styles.sh                 # the theme compiled into GTK
tests/styles.sh --all           # every class in it, by how much it is used
tests/styles.sh --json          # the same, as the table ide/modules/Styles.js holds
tests/styles.sh path/to/gtk.css # a theme of your own
```

`--json` prints JSON and nothing else — the header line the shell version printed
above it made the one mode meant for a machine the one mode a machine could not
read. It is how `ide/modules/Styles.js` is regenerated: the IDE's class chooser
orders by it, so that a `Button` is offered the button classes first and a
`ListBox` is not. That file says so in its header, and a stale row in it costs
ordering rather than a class nobody can write — the field it sits behind is free
text.

Nothing asserts a class name, and nothing could: which classes exist is the
theme's answer, and the desktop the program runs on is not this one. A class the
theme does not have is accepted, saved into the `.form`, and does nothing —
exactly the shape of failure `icons.sh` exists for. What the suite *can* check is
the other half, which is ours: which CSS node each control is, since a class that
lands on the wrong node cannot match whatever the theme says. `Widget.CssNode()`
asks GTK, and `tests/widgets` writes the whole table down — every placeable type,
or the run fails. It is there because three of those nodes moved in one afternoon
(`Panel` from `box` to `fixed`, `ColorButton` from `box` to `colorbutton`,
`Form`'s column now built only when there is a menu bar) and every assertion
stayed green: for the stylesheet of anyone using the runtime, each of those is a
rule that stops matching.

The vocabulary it prints, and the node table to read it against, are in
[widgets.md](https://github.com/getbintana/bintana-docs/blob/main/docs/widgets.md#styling-the-vocabulary).

## The metadata host, which opens no display

`tests/headless.sh` holds the console host and the metadata host
([notes/headless-runtime.md](notes/headless-runtime.md)) to the runtime they
describe. The same `tests/headless/Main.js` runs twice: once as a `main`
project under `bintana-gui`, whose class prototypes are the real ones, and once
under `bintana-meta`, which compiles the class rows with stubs and links no
GTK. The two outputs are diffed, and `ldd` is read for a toolkit.

```sh
./tests/headless.sh
```

It proves three things the rest of the suite cannot: the class metadata is
readable with **no GTK, GtkSourceView or VTE in the closure** (15 libraries
against 153), the answers are the same -- types, properties including
`DataField`, methods, members with `Doc`, events, signatures, text properties,
options, deferred properties and availability -- and a class row or a property
table that stopped being read is a diff rather than a green run. The
measurements behind the target are in
[notes/headless-runtime.md](notes/headless-runtime.md).

**The same script holds the core host.** `bintana --version`,
`check examples/hello`, and `check --json tests/smoke` are diffed against the
`bintana-gui` answers, and `ldd` is read again. **And every project `tests/check.sh`
checks -- 70 today -- is checked by both hosts**, whose output and exit status
must match: that comparison found `forms.js`'s global helpers and the core's
missing `setlocale`, which two projects had not. It is the first real
console runtime, not the test host: it loads `tools/check`, `lib/check` and the
generated `widgets.json` through `WidgetMeta.js`, and `check` is byte for byte
the graphical pass with **42 libraries against 153** and 38 MB against
57 MB on the IDE's own project. The binary links no widget file; the document
is 1.7 MB and is loaded only for `check`.

**`Console` reads a pipe the same way in both hosts**
(`tests/headless/projects/console`): stdin piped in, stdout and stderr kept
apart and each compared with its expected file -- a line, the rest as it came,
the end as `null`, `Write` and `WriteLine` in the order written, `Error` on stderr
with no prefix, and, nothing being a terminal, no status line and no colour.
The terminal half is `tests/widgets`' `Console`, whose child runs on a
`Terminal`'s pty: every stream a terminal, a status line rewritten and erased,
a line printed whole under it, a status wider than the screen cut so that
erasing it leaves nothing.

**`Privilege` is a global of both hosts** (`tests/headless/projects/privilege`):
a `main` sees the same facts and the same refusals under `bintana` and
`bintana-gui`, the core refuses an unelevated `--privileged`, and the fixture
keeps its helper at `helper/`, the first level, where the walk once loaded the
helper's `Main.js` as one of the application's sources and the run printed
nothing.

**`Desktop.OpenUri` under a `main` is refused the same way in both hosts**
(`tests/headless/projects/openuri`): an address with no scheme by name, and a
good one because a `main` has no desktop -- `bintana-gui` runs a `main` without
initialising GTK, and the guard is what keeps the address from reaching a
launcher with no display.

**`Application` has the same members with no display**
(`tests/headless/projects/nodisplay`): `Inhibit`, `HasIcon`, `Icons`, `Theme`,
`DecorationLayout`, `IconFolders` and `OnSecondInstance` answer what the
documentation promises in a `main` of either host, and refuse a wrong argument
there as in a window.

**A file handed to the desktop reaches its handler** (`tests/widgets`'
`DesktopOpenFile`), in a child with no session bus and a private `text/plain`
handler that writes down the path it was given -- spaces and all -- so nothing
opens on the person's desktop.

**A global's method read as a property is named** by `bintana check
tests/headless/projects/methodread`, in both hosts: `Printer.Names.length`, an
index, a `for…of` over it -- and not the call, the method handed on
(`map(Text.EscapeMarkup)`), its own `call`, or a property.

**A `.form` value that is not one of its property's values is an error** in
`bintana check tests/headless/projects/formenums`, both hosts the same lines
and exit 1: a word the setter refuses (`HAlign: "Middle"`), a number
(`VAlign: 2`), the form's own `Cursor`, `Label.Alignment: "Justify"`
(which the setter once made `Left` without a word), and another case
(`"center"`, `"horizontal"`) with the spelling to write -- and nothing for a right value. With the rule
taken out of `Check.form`, both hosts fail it.

**A file that is not UTF-8 is named, with its line**, by `tests/headless.sh`,
which writes the files itself and runs each one: an error for the byte in a
string, a template, a `.form` and the manifest, where the program does not load,
and a warning in a comment and for a UTF-16 file, where it does. A `U+FFFD`
written on purpose is not reported.

**What a form cannot be made of is an error** in `bintana check
tests/headless/projects/formclasses`, both hosts the same lines and exit 1: a
type nothing declares, a part among the controls and a control among the parts,
a class its module keeps, and a part's name, shape, property or value the loader
refuses. A property the form or a component has not got is a warning, one a
component inherits is held to the runtime's values, and one it declares or only
reads is not reported. A copy with a library that has a native half says nothing
of a type. With the previous `lib/check` the pass answered two lines out of the
twenty-one.

**A `.form` value of the wrong type is an error** in `bintana check
tests/headless/projects/formtypes`, both hosts the same lines and exit 1: a
word and the text of a number for a number, `true` for a width, `"false"` and
`1` for a boolean, a number and `null` for text, a word and a list of numbers
for a list of texts, `true` for a Decimal -- each saying what to write -- and
nothing for every shape a property declares (`Padding: 12`, a list of
`Shortcut`s, `Ratio: 1.5`, a Decimal as its text). The declarations themselves
are held to the getter by `tests/widgets`' `testPropertyTypes`: every
designable property of every class that can be built declares a type, and a
fresh control's value is of it. `testEnumCase` holds the setters to one rule
about case: every list of words whose own spelling round-trips (152) takes
another case and answers the list's spelling, but `SourceEditor`'s `Theme`
and `Language`, which are GtkSourceView's ids.

**A control with no name is a warning** in `bintana check
tests/headless/projects/formnames`, both hosts the same lines, exit 0 and 1
under `--strict`: one at the top and two inside a panel, each by its place in
the file (`children[2].children[1]`), and not a menu, which needs no name. The
IDE's `subclass` phase opens such a form and finds every control named --
after its class, past a `Separator1_Click` and a `function Label2` the `.js`
already had -- each with
its row in the control tree, the tab unsaved, and the names in the file once
saved; without `FormFiles.nameUnnamed` the tree's `TreeView.Add` throws on
the empty key. `tests/widgets`' `NamelessControls` holds the loader to the same
names, to `Children` and to what a save writes. `NodeShape` holds
`AddNode` and `BuildChildren` to the loader's rules, with the container as it was
after each refusal.

**What the language lacks or renamed is named**, before a run and during one.
`bintana check tests/headless/projects/retired` gives one line per row of
`Runtime.Replacements` the fixture uses -- a bare call, a call through a
missing object (`console.log`), `Object.keys`, a renamed member (`Text.Escape`),
a moved one (`File.Open`) and a name read rather than called (`BTA_VERSION`) --
and nothing for the class methods named `alert` and `fetch`; both hosts give
the same lines. `tests/headless/projects/renamed` makes one mistake per run,
uncaught, and the error report names the new spelling for a global's member,
for one of `Object`'s and, by the member alone, for a toast's; a member nobody
renamed keeps the engine's sentence and gets no hint.

**What JavaScript takes in silence is named too.**
`bintana check tests/headless/projects/clash`, from both hosts, gives a
method declared twice in one class (the later replaces the earlier, which is
never reached) and a script's function named like an export of `lib/mcp`,
which the project `uses` -- the run stops at load with `cannot define
variable`. Both cost an afternoon before either was a rule. `tests/ide`'s
`modules` phase asks the same two of the IDE's `Names`: a getter with its
setter and a static beside a method are not reported, a field beside a
method says the field wins, and a module's top level is not asked.

**And what stops a program before its first line.** `tests/headless/projects/gone`
and `nolib`, from both hosts and with exit 1: an `import` of a file that is not
there, a `startup` nothing declares, a library in `uses` that is not installed, and
an `On` of an event the control does not raise -- while a parameter or a variable
that is two things says nothing.

**Money below zero** is asked of the same `projects/locale` under es_AR, en_US, de_DE,
nl_NL, en_HK and ar_EG, those the machine has: where the minus goes, that a value
rounded to zero has none, and that `Locale.Parse` reads what `Locale.Currency` wrote.

**A method nobody calls is said, and only that.** `projects/dead`: `Form_Load` in a
form (and in one with no `.form`), `Clock_Tik` in a `Timer`, a handler of a control
that is gone -- and not `T_Refill`, which the program calls, by name, by a string or
from another file. `projects/menuscope`: a menu item is a name of its form.
`projects/objectkeys`: a key a column, a cell, a `DataGrid`'s column, a menu item or a
command does not have,
in the `.form` as an error and in the code as a warning -- and nothing of an object
with a spread, or of a list built elsewhere. `projects/optionalimport`: an `import` of a
library `uses` marks optional is a warning, installed or not, and one it does not name
an error; the run says which of the two stopped it. An `import optional` of a marked
library is silent, and one of a file or of a library not marked is an error.

**The drawing plugin spike** is built and run in the same script: a temporary
`drawing.so` carrying cairo draws a PDF, and the script prints its time beside
the same loop through the linked `Drawing`. It is a measurement, not an
assertion on the numbers.

**The ledger example** (`examples/ledger`) is the CLI the core exists for: it
reads the bundled CSV, groups `Decimal` amounts, draws a `ChartDocument` and
writes a PDF with `ReportDocument`. The script runs it with no display and
checks the PDF's magic and, when `pdftotext` is present, its rows.

**The dash example** (`examples/dash`) runs its own `--selftest` in the core:
the page, `/api/state` and `/api/history`, the WebSocket's hello, an update
and an action over one `Http.Server` port, and a wrong token refused. A build
with no libsoup says so and is not a failure. Nothing ran the self-test
before.

**`bintana check` and the IDE's palette see what a run loads**:
`tests/headless/projects/transitive` names only `report` and writes
`ChartDocument`, which `charts` brings because `report` names it. Both hosts'
`check` must report nothing, and `Runtime.Uses()` must answer `drawing
charts report`, in load order. In `tests/ide`, ticking only `report` puts
`charts`' components on the palette. Both read `Runtime.Uses` -- the run's
walk -- and both stopped at the project's own list before.

**A name is one library per program**: `tests/headless/projects/libshadow`
carries its own `inner` and uses a shared `outer` (from
`tests/headless/libpath`, through `BINTANA_LIB_PATH`) that names `inner` too.
Both hosts must load the project's copy only; resolving `outer`'s `uses` from
`outer`'s own directory loaded both and failed on a redeclaration.

**Library dependencies** are held by the report fixture: it now names only
`uses: ["report"]`, and `report`'s manifest pulls `charts` and `drawing`, so the
PDF still works. `tests/headless/projects/lazydraw` names no `drawing` and draws
all the same: `/proc/self/maps` has no cairo at the start and has it after; a
`Task` loads a `Bitmap` before the main thread draws; and the names standing in
for the module before it loads must be `Text`'s as the graphical host's
`Widget.Members` lists them (`textnames`).

**A UI library named by a `main`** is refused with its name and the missing
display (`tests/headless/projects/uilibrary`), before it loads, because its
`project.btp` declares `"display": true`. `tests/headless/projects/libtypo` has
a console library that calls an undeclared `FormatRow`, and the report must be
that `ReferenceError`, not the display sentence. **`tests/run.sh` exports it too**, for the same reason and with more at
stake: every graphical suite resolved `report`, `charts`, `markdown` and the
rest from a user's install when there was one. **The script exports
`BINTANA_LIB_PATH` to this tree's `lib/`**: a copy installed for the user is
searched before the one beside the binary, and an older `markdown` there
answered for the repository's. `tests/check.sh` and `tests/check-strict.sh`
export it as well — the check is a project of the tree and runs `lib/check`.

**A native plugin loads too**: `tests/headless/projects/plugin` names
`testplug`, and the script copies the suite's reference `.so` into a scratch
library directory, so a `main` gets `TestPlug` with no display.

**A report without its control** is the other document fixture:
`tests/headless/projects/report` uses `lib/report` and `lib/charts`, builds a
`ReportDocument`, writes a PDF and asserts that `Report`/`Chart` do not exist
in the core (they do in `bintana-gui`). `lib/report` reads `Printer.Papers`,
which both hosts answer out of one table (bta_util.c): the core's `Printer`
has `Papers` and nothing else, and the globals fixture holds both hosts to
GTK's 595x842, 612x792 and 420x595.

**The console globals are the graphical host's own**:
`tests/headless/projects/globals` is a `main` that asks `typeof` of `Http`,
`Database`, `Task`, `Zip`, `Gzip`, `Random`, `Cipher`, `Socket`, `Keyring`,
`Lock`, `Cancellable`, `Profile`, `Message` and `Desktop`; what `Logger`
answers for `Level`, `Target` and a `Handler`; `Application.Id` and
`Runtime.Replacements()`; that `Application.Quit("fail")` and `Text.LineOf(text, "two")` refuse
the word instead of reading 0; that `Source.Check` answers the right line and
column while the program has its own `Error.prepareStackTrace` (the core's copy
answered `0:0`); that the hatches are
closed (`Object.keys` and `eval` gone, `setTimeout` naming `Timer.After`);
that a missing file says `no such file or directory`; then compresses, zips,
queries an in-memory sqlite, serves and fetches over a local `Http.Server`,
and runs a `Task` that reads `Application.Arguments` on its thread. Both hosts
run it and their stdout must match; the run ends by itself when nothing is
owed an answer, so the core's loop is what is asked, and a `CRITICAL` on its
stderr is a failure. With `bta_http_init` taken out of the core the block goes
red on `Http is not defined`.

**`lib/mcp` speaks MCP over HTTP and stdio, with a token, Origin and Host refused, held calls, versions and the SSE fallback**:
`tests/headless/projects/mcp` starts an `McpServer` on an ephemeral loopback
port in the same process and calls it with `Http.Post` -- `initialize`,
`tools/list`, a tool that answers and one that throws, an unknown tool, a
notification (`202`), a batch, a wrong token (`401`), a token changed
while it listens (the old one refused, the new one let in, `undefined` refused), the
`text/event-stream` fallback; **held calls** (`McpCall.Hold`) answered and
failed from a timer, one past its 100 ms with the error naming the tool and
the `Answer` after it saying `false`, one answered before its handler
returned, `Answer` without `Hold` refused, and a batch that waits for its held
call and keeps its order; `initialize` keeping a version it speaks and
offering its newest for one it does not, and an `MCP-Protocol-Version` it
never offered answered `400`; **a server with no `Token`** answering a client
that sends no `Authorization` (or any), running its tools, and still refusing
a page's `Origin` and a `Host` that is not loopback; never offered answered `400`; **stdio**: the project starting itself again
with `--stdio` as a child, a session on its stdin -- `initialize`, a tool, a
held call refused with the reason, the schema checked -- and only JSON lines
out until stdin ends; never offered answered `400`; **the schema checked before the handler** -- a
missing argument, a wrong type, a value outside an `enum`, an argument the
schema does not have, a fraction for an integer, a nested missing key and a
wrong array item, each refused naming the place, and the call that fits
running once after seven that did not; a tool's options published as its
`title` and `annotations` and nothing it did not say; an object answered as
`structuredContent` with its JSON still the text, an array only as text, and
`McpServer.Image` as image content alone and beside a caption; a page's `Origin` (`403` with the right token,
`200` when it is in `Origins`) and a DNS-rebound `Host:` (`403`, while
`localhost:<port>` is `200`). It is a `main`, so the core runs it; a build
with no libsoup says so and `tests/headless.sh` accepts that answer, and
anything short of the last assertion is a failure. With the `Origin`/`Host`
check taken out, the three refusals go red; with a held call answered empty
at once, the echoed version and no header check, six assertions do; with no
schema check, no annotations, no `structuredContent` and no image content,
eleven do. A step whose answer lacks the shape it reads is a `FAIL` that
names the throw, not a run that stops until the 20 s guard.

**`Painter.Color` reads the same colours in both hosts**:
`tests/headless/projects/colors` assigns seventy-eight strings, draws each that
is taken, and prints which earlier sample drew the same pixels -- an equality,
so the answer holds on any machine. Both hosts are diffed against
`expected.txt`, which is what GDK answered (GTK 4.20) before both hosts used
`bta_color_parse`; the core's previous parser is thirty lines off.

**A `main` reads the desktop's locale in both hosts**:
`tests/headless/projects/locale` prints a number, a month and a sorted list
under `LANG=es_AR.UTF-8`, and the two hosts must print the same; where the
machine has `es_AR`, the core must write `1.234,50`. The core never called
`setlocale` and answered `1234.50`, `August` and byte order.

**`Application.OnError` takes an uncaught error in both hosts**:
`tests/headless/projects/onerror` assigns a handler and throws twice from
`Timer` callbacks, once with a name the language took away. Both hosts must
hand the handler the same two strings -- the replacement hint included -- and
end the run with 1. The core used to accept the assignment and never call it.

**A module that throws while it loads is reported**:
`tests/headless/projects/modthrow` is a `Main.js` with `export` and a `throw`
at the top level; the core must exit non-zero with the error on stderr. It used
to exit 1 in silence, because the core's own loader forgot a module's error.

**It runs a project's tests too**: `bintana test` on a `main` project reads
`tests/*Test.js` with `runTests` and no toolkit; a `startup` project's tests are
exec'd as `bintana-gui test`, which the fixture holds with the fake host.

**It runs a project's `main` too, and the fixtures are in
`tests/headless/projects/`.** `run` is a console project with a library in
`lib/greeting`: the script runs it through both hosts and diffs the output, so
`uses`, the library-first load order and `Application.Arguments` are held to
the graphical answer. So are `Runtime.LibraryPath` -- the project's own
`lib/` first, with no project named or an `undefined` one -- and
`Runtime.Libraries()`, which the core used to answer `""` and `[]` for. `bare` prints `typeof Widget` and must say `undefined` --
the core host has no toolkit even for a `main`. `window` declares `startup`:
the test writes a fake graphical host, points `BINTANA_GUI` at it, and holds
the dispatch to the words it was given and to the host's own exit status; a
`main` run with the same fake must not dispatch at all, and a
`BINTANA_GUI` that does not exist must be a sentence and exit 2. A
`BINTANA_GUI` that is the core again -- a symbolic link to it, or a script that
runs it -- must stop with 2 and a sentence within ten seconds; both used to
loop forever. The console
run costs **16.0 MB against 42.5 MB** on the same fixture, and the
`Drawing` one **33.0 MB against 56.0 MB** (`RelWithDebInfo`, 2026-11-13).

## The install, which the suite cannot see either

`tests/install.sh` answers a question none of the suite's projects can be asked:
whether what `make install` produces works. Everything else here runs the IDE as
`<repo>/ide`, where every file it could want is beside it because it was never
moved — and an install moves it.

```sh
./tests/install.sh              # needs cmake, Xvfb and xdotool
```

It installs the build into a staging prefix under `/tmp` (`cmake --install
--prefix`, which is what a packager does and the case most likely to be broken
by a path written down at configure time), checks that both project trees came
out whole -- and that the installed `bintana check` finds its own console project
and library one hop from the binary, fails a broken project with 1, answers the
same findings as JSON, and leaves a clean one at 0 with no output; that the
installed core loads the installed drawing module and writes the installed
ledger example's PDF, which is what proves the module is where this build's
libdir put it; that both media parts were installed and each installed host
opens its own (a `main` that builds an element and prints `Media.Available`) --
and then
**starts the installed IDE through the installed launcher** and asks the display
what appeared.

The window is the assertion, and it is one string:
`IDE de Bintana — hello` under `LANGUAGE=es`. Three separate things had to be
found for that title — the installed sources, the installed `po/es.po`, and the
project the launcher was handed — and no lighter check covers them. Its class is
the IDE's application id, which is what the installed `bintana-ide.desktop`
claims to match — and both ends are read out of the installed `project.btp`
rather than written down in the test, so what is checked is that the two
installed halves agree.

**It brings up an `Xvfb` of its own instead of using `xvfb-run`**, and that is
forced rather than chosen: `xvfb-run` owns its display for the length of one
command, and the whole check is a *second* command asking that display what the
first one drew. Nothing here ever touches the caller's screen, so unlike the
suite it is safe to run bare.

The failure modes it exists for are all quiet ones: a form nobody added to a
list, a catalogue that landed where the runtime does not look, a launcher
carrying the prefix it was configured with rather than the one it ended up in.
None of them is a build error, and none shows up until a menu entry opens a
window with something missing from it.

**And what an installed runtime offers a compiler is answered by compiling --
and then by loading.** The development surface a native plugin needs is one
header (`include/bintana/bta_plugin.h`) and the `bintana.pc` that points at it,
so the test finds the `.pc` anywhere under the staged prefix, asks
`pkg-config --cflags bintana` with `PKG_CONFIG_PATH` aimed at it, and builds
`tests/plugins/testplug.c` against that prefix with the answer. A header in the
wrong directory or a `Cflags` that points nowhere looks exactly like a
successful install until somebody outside this tree tries to build a plugin.

The plugin the compiler produced is then put in a library directory of its own
and the **installed** runtime is run against a console project that names it,
answering the half a compile cannot: the installed loader, its GModule, its ABI
check, and the global the plugin installs.

## How fast, which the suite does not measure

```sh
tests/bench.sh                         # every program, best of three
tests/bench.sh nbody primes --runs 5   # those, best of five
BINTANA=/other/bintana tests/bench.sh  # another build
```

`tests/bench` runs Gambas's eight benchmark programs -- the same algorithms at
the same sizes, written again in this language -- each in a process of its own,
timed inside the child so start-up is not counted, and checked against the
answer it must give. It prints the best of N, with the spread beside it.

Measured on this machine (GCC 16, best of three; Python is one run of
Gambas's own `.py` versions, process time):

| program | Debug `build/` | Release, no GCC fix | RelWithDebInfo | Release | CPython 3.14 |
|---|---|---|---|---|---|
| btree | 14103 | 4132 | 3706 | 3587 | 2458 |
| mandelbrot | 7400 | 1920 | 1989 | 1916 | 2243 |
| nbody | 8107 | 1839 | 1596 | 1822 | 1815 |
| polynom | 25051 | 11606 | 6445 | 6495 | 5409 |
| primes | 12926 | 6037 | 4507 | 4603 | 2828 |
| sort | 9187 | 3061 | 2374 | 2461 | 1573 |
| string1 | 44654 | 7801 | 10254 | 7813 | 3601 |
| string2 | 77105 | 34184 | 34608 | 33175 | did not finish |

`string2` is **3938** with the eleventh fork patch, which closes a rope leaf
like a binary counter instead of rebalancing the whole string every few dozen
leaves, and `string1` is **5505** with the twelfth, which searches a narrow
string with `memchr` and `memcmp`; the other six did not move, and the eight
together are **30.0 s** against the 65.5 of the RelWithDebInfo column. The
table is the engine before both.

Milliseconds. The Debug and the no-fix columns are one run each. Two things
in it are worth keeping: **the GCC 14+ fix is half of `polynom` and a quarter
of `primes`**, and **the strings are where the engine lost most** -- `string2`
appends 26 million short strings to one that ends 104 MB long, and the cost of
an append grew with the string until the eleventh patch (Python 3.14 is
quadratic there and was stopped after eleven minutes, which is why Gambas's own
runner skips it).

## Scratch state

Tests that touch the filesystem work under `/tmp` and clean up after themselves —
a project left behind makes the next run fail for something that is not the code.

The directory carries the runner's pid: the runner passes its own
`Environment.ProcessId` after the project path, it arrives as `Application.Arguments[0]`, and the projects build
`/tmp/bta-test-ide-<pid>` out of it. Without that, two suites at once — a flake
hunt beside an ordinary run, two CI jobs on one machine — edit each other's files,
and the collisions fail assertions that read exactly like real bugs (*"a form can
be created in a folder: expected true, got false"*). Invoked by hand with no
argument the directory is simply untagged.

**The runner holds the projects to it.** After each project it lists the
temporary folder for anything named `-<pid>` or `-<pid>-…`, and a project that
passed but left something fails the run with the names. Nothing checked before:
on 2026-11-30 `/tmp` held some 230 directories the suite had left, 116 MB with
test keys among them. The causes were a final sweep in `widgets` and `report`
that deleted files and kept every folder a test made, three `widgets` tests
(media clips, SMTP and Http TLS keys) with directories of their own outside
`SCRATCH`, and no sweep at all in `xlsx`, `tests/ide` or the runner's own
`bta-suite-<pid>`. A test that needs a directory makes it under its project's
scratch, and the project's report removes the whole tree. The one thing kept on
purpose is `bta-test-ide-<pid>-exforms`, and only when an example's form differs
from what the designer saves; that run has already failed for it.

`Application.ConfigDirectory` is per application id, so `tests/ide` writes its own
`~/.config/io.github.getbintana.test.Ide/recent.json` and can never touch the real IDE's list.
That test both uses and exercises the persistence: the second run of the suite reads
back a list whose `/tmp` entries no longer exist, which is what proves they get
filtered out.

## Under the sanitizer

```sh
./tests/asan.sh
```

Builds with clang and AddressSanitizer, runs the test projects, and reports
anything `tests/lsan.supp` did not suppress -- GTK, fontconfig and the GL stack
leak plenty of their own, and the suppression file is what keeps those out of the
way so that what is left is ours.

**The check metadata is made by a separate ordinary build.** `bintana-meta`
cannot link under ASan (its no-GTK link keeps the GObject class structs), so
`asan.sh` configures `build-meta`, builds `bintana-check-data`, and copies
`WidgetMeta.js`, `widgets.json` and `api.json` into `build-asan/check`. Without
them `tests/smoke`'s two `bintana check` assertions fail with *the check
metadata is not installed* -- a hole in the harness, not a sanitizer finding.

Both memory bugs this codebase has had were use-after-free: a wrapper collected
while GTK still showed the widget, and a handler that outlived the widget it
carried. Neither is deterministic, and both showed up as a crash that could as
easily not have happened. The sanitizer turns that into an answer.

The reports go to files rather than the terminal because the child project the
IDE test runs writes to a pty that the test then reads, and a leak summary in
there looks exactly like the child misbehaving -- which is a false failure I
walked into.

**The suite's own numbers are for a normal build, and the sanitizer makes them
wrong rather than finding anything.** A `Task.Stop` that lands in milliseconds
took 3051 ms against a 3000 ms bound, and an editor's scroll range stayed a
step longer than the sixty readings that tell a step from a settle. `asan.sh`
sets `BTA_TEST_SLOW=3`, which `tests/widgets` applies to `until`, `waitsFor`,
the settles and that one performance bound: a sanitized run then reports *slow*
and not *broken*. A normal run reads 1 and every number is the one written down;
raise it by hand (`BTA_TEST_SLOW=3 ./tests/run.sh`) on a machine that is simply
slower than the one the numbers came from, instead of editing them. The
Windows widgets job sets `BTA_TEST_SLOW=2` for its loaded runner.

**And one assertion is skipped there on purpose**, so `tests/widgets` counts
**6959** under the sanitizer and 6960 without it: "checking a module's text
forty times keeps nothing" reads its own process's RSS, and ASan's quarantine
holds what was freed -- 296 MB with the fix in, 4 KB with
`quarantine_size_mb=0`. It is the one place whose verdict the sanitizer
inverts, and it says so at the condition.

## Asking instead of looking

Most of what a screenshot gets asked is a number, and a number belongs in the
suite. `Bounds()` reports what GTK allocated (as against `Width`, which is the
request), and `Dump()` answers a subtree with those numbers, as text --
`Console.WriteLine(w.Dump())` shows it:

```js
eq("the dialog keeps its declared width", dlg.Bounds().Width, 640);
check("nothing was pushed out of the panel", box.Dump().includes("hidden") === false);
```

**When it really is the picture of a control, ask the control.** One line writes
its content box as a PNG, rendered by its own window -- no screen capture, no crop
and no window manager:

```js
File.SaveBytes("/tmp/rows.png", this.Control("Rows").Capture());
```

`Form.Control(name)` finds a control by its `Name` through the whole containment
tree, including one nested in panels or built in code; `Capture()` answers
`Bytes` and refuses a control that is hidden or not yet laid out. It is the
fastest way to answer *does this row, list or dialog body look right*, and it
saves the screenshot and the coordinates. A screenshot is still the tool for a
menu, a drag icon or the window's own furniture, which are not controls.

**An ad-hoc probe is a project, and `tests/try.sh <dir>` runs one** without
putting it on anybody's screen. It is `xvfb-run` around a session bus of its own
around the binary -- that order, so a portal the bus starts for a file chooser or
a print dialog draws on the virtual display too -- and it exists
because `HEADLESS` is read by the runner and *not* by `bintana`: `HEADLESS=1
./build/bintana <dir>` looks like the safe thing right up until the window opens. Two
files under a scratch directory and a `Console.WriteLine` of what they measured is how most
questions in this document were answered — what a property really does to an
allocation, which of two defaults GTK ships. `HEADLESS= tests/try.sh` is the way
back to a real screen for the questions that need one.

**First `Capture()`, then `tests/probe.sh`.** The control's own PNG answers what
the control draws; the probe asks the window around it -- `pixel` for a colour,
`region` for whether an area is uniform (which is what "blank" means), `diff` for
whether anything changed at all. See
[`docs/agents/testing.md`](agents/testing.md#verifying-by-hand).

## What the tests cannot see

Rendering, real key and pointer delivery, focus, window management, **whether a
disclosure arrow is actually drawn** (a `TableView` in tree mode answers
`Expanded(key)` about its *state*; that the arrow is on the row and openable is a
picture, and it was a picture that caught the bind/unbind bug), and **a drop
that starts outside the application**: nothing in the suite can drag a file out
of a file manager, so `AcceptFiles` and `FileDrop` are asserted as far as their
surface goes — the properties, the serialisation, the handler over a list of
paths — and the gesture itself is one to try by hand once, by dragging a picture
onto `examples/viewer`. Those are checked
by hand with `xdotool` and ImageMagick's `import`, and doing so has repeatedly found
what the suite could not: z-order occlusion, a desktop stealing a function key, a
relative path that only breaks under a real `cwd`, an icon that resolves but renders
blank, a drag that never starts because a `Button`'s gesture claimed the press, and a
click on a `Terminal` match that never arrived because VTE had claimed the sequence
— the suite covered the pattern, the parsing and the dispatch, and every one of
those passed while the click did nothing.

The way to check something that only a pointer can answer, without a screenshot
doing the deciding: patch the IDE's own `Form_Open` from an extra `.js` in a
throwaway project that loads the real `ide/**/*.js`, have it drive itself to the state
in question and `Console.WriteLine` what it measures, then click with `xdotool` and read the log.
That is how the output pane's links were checked both ways — that clicking one
goes to the line, and that dragging across one still selects text instead. The
pane is a read-only `TextEditor` now, and the same method answered the questions
its click rests on: that a click really does move the insertion cursor in one,
that `Line`/`Column` report where, that `Selection` is `""` for a click and the
covered text for a drag, and that a drag usually produces no `MouseUp` at all.
A two-file probe under the scratch directory and an `Xvfb` of its own was enough
for those — no IDE to drive, since the question was about the widget.

Three things that waste time when doing it:

- **The window manager places the window differently on every run.** Read the
  geometry (`xdotool getwindowgeometry --shell`) and click relative to it. On a
  bare `Xvfb` there is no window manager at all, so `xdotool windowactivate`
  fails -- harmlessly, but it prints an error that reads like the probe not
  working.
- **Gestures coalesce.** Two clicks in the same place 0.4 s apart are a double
  click, and a probe that does not know it measures three releases for five
  gestures and concludes the wrong thing. Leave over a second between distinct
  gestures, and print `MouseDown` beside whatever is being measured so the
  sequence is visible.
- **Capture the window, not the screen** (`import -window $WID`) — and make sure no
  earlier instance survived, or the screenshot shows a state that no longer exists.
  Menus and drag icons are separate surfaces, though, so those need the root window.
- **When a screenshot and an in-app measurement disagree, believe the measurement.**
  Print `OriginIn` and the widget's own numbers from inside the running application
  instead of estimating pixels off a scaled crop.

**The tab order is checked without pressing Tab.** `Form.FocusNext` /
`FocusPrevious` go through the same `gtk_widget_child_focus` GTK itself calls, so
what runs is the real surface `focus` vfunc and the real GTK walk, and `Focused`
says where it landed — declared order, ties falling back to the drawn order, and
an unfocusable control skipped. What is left for a person is the *key* arriving,
and the reason to check it is that an editor and a `Terminal` are supposed to
keep Tab for themselves: indentation and shell completion have to still work.

**Enter and Escape are declarations the suite can check and keys it cannot press.**
`Button.Default` / `Button.Cancel` are covered on every side that is measurable:
the flags, what the serialiser writes, that two of them resolve to one, that
deleting the button leaves the form with none — and `Form.DefaultButton` asks the
*window* rather than the flag, so it is the assertion that says `form_show` really
reached `gtk_window_set_default_widget`. What is left is the key arriving, which
is one run of the IDE: `Ctrl+N` opens a prompt, Escape must dismiss it, Enter in
the field must accept it. Worth doing after touching either, because a
`Form_KeyPress` that consumes the key first, a desktop that grabs it, and a
focused button that answers Enter itself are all invisible from inside.

**A file chooser cannot be in the suite at all**, and it is the sharpest case of
this: `Dialog.OpenFile`/`SaveFile`/`OpenFolder` are modal, nothing in JS can
close one, so the chooser sits on top of the form the *next* test measures. One
turned `testExec`'s pushed-surface assertions red while `testFileDialog` passed
on its own — `Dialog.Color`'s and `Dialog.Font`'s two each get away with it, and a
file dialog does not. So
the accepted options are checked by hand and every **refusal** is in the suite,
where a refusal shows nothing by construction: it throws before the chooser
exists. Checking the other half is four numbers off one capture — the title
reached GTK, `Name` prefilled the field, `Folder` set the breadcrumb, and the
listing under a `*.js *.mjs` filter shows `MAYUS.JS`, which is the whole reason
`*.ext` becomes a suffix instead of a glob.

**Translation is a test the suite cannot be.** `LANGUAGE=es ./build/bintana-gui ide
examples/hello` runs the IDE off `ide/po/es.po`, and running it that way found four
kinds of string that escape extraction and one layout that overflows -- none of
which any assertion was looking for. `examples/i18n` is the reduced case: the same
three buttons laid out four ways, and a report of which row ran past its room in
which language. Numbers, so the answer is not an impression.

Copy a project to `/tmp` before driving it interactively: a stray drag plus a save
will edit `examples/hello` for real.
