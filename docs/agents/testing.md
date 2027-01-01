# Testing

The traps and decisions of this area, each with what it cost and the rule it left. [`AGENTS.md`](../../AGENTS.md) states the rules that apply to every change; this file is the evidence behind them and the detail that only matters here.

## Tests

Seven Bintana projects are run by the suite — `ide`, `markdown`, `qr`, `report`,
`smoke`, `widgets` and `xlsx` — each printing `N passed, M failed` and quitting with a
non-zero status on failure. They are applications, not a harness — write
assertions the way the suite already does. A project is any directory under
`tests/` with a `project.btp` that does not declare `main`, so adding one is
adding a directory: nothing lists them. (The console projects — `api`, `bench`, `formfuzz`, `icons`,
`install`, `pack`, `runner`, `styles` — are tools and are driven by their own
`.sh`.)

**`tests/plugins/` is not a project**: it holds the C sources of the native
plugins the suite loads (`testplug.c` — the reference implementation
`docs/plugins.md` points at — plus a no-entry-point one and `abi1/`, a frozen
copy of the version-1 header). CMake builds them into
`<build>/testlibs/<name>/<name>.so`, and `tests/widgets` copies one from beside
the running binary into a scratch library. No `project.btp`, so the runner
walks past it.

**`tests/runner` is the suite's own runner, and it is a Bintana project too** —
a console one (`"main"`), so it needs no display and can be the thing that decides
whether the projects need a virtual one. `tests/run.sh` is ten lines: find the
binary, say so when there is none, `exec` it. The binary it picks is the one the
runner reports as `Application.Executable`, so `BINTANA=<path>` needs nothing passed down.
Do not grow the shell script back — the display, the hang guard, the filtering and
the reporting all live in `tests/runner/Main.js`.

`tests/ide` loads the **real** `ide/**/*.js` (see its `project.btp`) and drives
the IDE the way a user would. Its `.form` files are symlinks to the IDE's own,
so the two cannot drift — and **a form added to the IDE is a symlink added
here**, or the test project builds that dialog with no controls at all and the
first assignment to one of them throws `cannot set property 'Text' of
undefined`. The new `.js` has to go in `tests/ide/project.btp`'s `sources` too
**and in the IDE's own `ide/project.btp`**: a file listed only in the test
project's loads in the suite and is a `ReferenceError` in the real IDE —
`RecordForm` answered *RecordForm is not defined* on the first double click —
so `tests/ide` compares the two lists and names what is missing from either.

**The runner points `XDG_DATA_HOME` at a scratch directory under `/tmp`**
(`bta-suite-<pid>/data`), because `tests/ide`'s `apps` phase installs a menu
entry for real. Without it every suite run would leave a `bta-suite-app.desktop`
in the developer's menu, and only that phase would be able to say why. What is
deliberately *not* moved is `~/.config/<id>`: the projects' own settings
directory has always been written to by the tests, and `tests/ide`'s `settings`
and `session` phases are about it.

**A directory a test makes goes under its project's `SCRATCH`**, never a
`Path.Join(Environment.TempDirectory, "<name>-<pid>")` of its own: the
project's report removes `SCRATCH` as a tree, and the runner fails a project
that passed but left anything named after its pid in the temporary folder
([`docs/testing.md`](../testing.md#scratch-state)). Three tests had their own,
and every run left their keys and clips in `/tmp`.

**`tests/report` is how a shipped library is tested, and the shape is worth
copying.** `Save()` runs the same `Canvas_Draw` synchronously against an image
surface, so `Canvas.Dump()` on the next line is *that page's* calls -- which is
how a banded document is asserted page by page without a screen and without
waiting for a frame a preview would only ever give you for the current one. The
five regressions it covers are in the file's header, and every one of them was
put back and watched go red: a test that passes against the bug it names is not
a test.

Event tests must make the round trip: assigning `TextBox1.Text` from JS has to
reach GTK, come back as a real `changed` signal, and land on
`TextBox1_Change`. Testing the JS side alone proves nothing.

**Always wrap `Form_Open` in try/catch in a test project.** An uncaught throw
aborts `Form_Open` before `Application.Quit`, and the run hangs until the runner's
timeout instead of failing. The same shape of hang comes from *nobody reporting*:
in both large projects something has to call the reporter when the last thing that
would have is filtered out.

**`tests/asan.sh` is worth a run after anything that touches lifetimes.** It
builds with clang (Fedora ships compiler-rt but not gcc's `libasan`), runs the
projects, and reports what `tests/lsan.supp` did not suppress. Both memory
bugs this codebase has had were use-after-free that only showed up as a crash on
some machines; the sanitizer says so on every machine. A third joined them and
was found by reading rather than by running: `Painter.LineDash` built its
refusal message out of the array *after* `g_free`, which came out right on every
normal build because `g_free` does not poison -- the rejection list now carries
`p.LineDash = [-1]`, which is what makes the sanitizer the thing that would say
so next time.

**When `asan.sh` fails talking about the compiler, the problem is the cache.**
A `build-asan/` left over from another toolchain keeps that compiler's absolute
path in `CMakeCache.txt`, and CMake refuses to change the compiler of an
existing cache -- so the run dies in `cmake_check_build_system` with *"is not a
full path to an existing compiler tool"* before building anything, naming a
`clang` that is simply gone. `CC=` does not help, because the cache wins.
**Delete `build-asan/` and let the script reconfigure**; it is generated, git
ignores it, and the script creates it when it is missing.

**A frame is not a promise.** `tests/ide/Driver.js` has `until(cond)`: it yields
until something is true instead of counting frames by hand. A text change
re-measures on a frame of GTK's choosing, and a machine under a sanitizer takes
more of them -- counting is what made two of these tests flaky.

**A delay is a frame count in milliseconds, and an example's `--selftest` is a
test.** `examples/invoices` started its steps with `Timer.After(100)` and the
first step measured the status line: in `tests/odbc.sh` it failed two runs in
three whenever something else was running ("got 0"), on HEAD as well as on the
change that was being checked -- which made it look unrelated, and it was. With
every core loaded it failed four in four, the whole window 0x0 at 100 ms; idle,
ten passes in ten. It waits for the form to have a width now, bounded, and
passed twelve in twelve under the same load. **To tell a flake from a bug,
load the machine** (`sh -c 'while :; do :; done'` once per core) **rather than
re-running and hoping**; and kill the load by PID, since `pkill -f` on that
text also matches the shell that started it.

**And a settle that waits for a value to stop changing is waiting for a
convergence, and a convergence has steps.** A wrapped text is re-wrapped over
several frames, and the editor's scroll range walks up to its settled value in
plataus: measured, 488, then 506, then 560, then 1478, each plateau four to
six readings long. **A step is the same length as the last one**, so nothing
that compares lengths tells them apart -- a settle that asks for "six
readings that agree" can land on a step, and under load the steps are long
enough to land on. What tells them apart is that the last one never ends, so
the settle has to cover **more than one step**: the floor is twenty readings
against a longest measured step of six, and a bound that grows with the
plateaus the settle has seen, so a layout slower than the floor raises the
bar rather than being let through. And the value has to have **moved** after
a change: a reading that comes back unchanged is the old one.

`tests/widgets`' `testEditorMap` was the flake, and it was this: it asked for
"the room has stopped changing" and compared the reading with another one,
and under load the reading came back at a step's value (560) instead of the
settled one (938) and the assertion failed. The same way, twice out of three.
It is the second time a **wall-clock window** has been the culprit, after the
one `docs/testing.md` records above, and the rule is the same: a window is a
bet, and the way to make it a good one is to measure what it has to outlast.

**A floor in readings is a number for the machine it was measured on.**
`BTA_TEST_SLOW` (set to 3 by `tests/asan.sh`) multiplies the settle's floor,
the turn counts of `until` and `waitsFor`, and the one wall-clock
performance bound, so a sanitized run reports *slow* and not *broken*; a normal
run reads 1 and is unchanged. Under it the floor of sixty was **a step**: the map's room
was read at 506, and with the map gone the text went on to 938, so "the text
gets its room back" failed against a number that was never the map's. And
**each side of the map waits for its own settled reading** -- requiring the
value to have moved from the one before it and to have been still longer than
any plateau of its own -- instead of a plain "the first reading bigger than the
last": the reading just after the switch is still the text's old convergence,
and a step of it can be taller than where that convergence started. The
direction (taller with the map, shorter without) is the assertion; the settle
is what makes the two numbers worth comparing. The editor removes the map from
its box when `ShowMap` goes false; hiding it kept the map's column on Windows.

**When a total moves and nothing is red, three traces ask why.** They are
`tests/widgets`' own, read from the environment: `BTA_TEST_TRACE=1` says which
test began, `BTA_TEST_WAIT_TRACE=1` says once a second what `finish` is still
waiting for, and `BTA_TEST_ASSERT_TRACE=1` writes each assertion's name as it is
made -- sort two runs' traces and diff them, and the missing line is the check
that went quiet without a red line (a callback that never came, a branch that
took the other arm).

**And the sharper version: never assert that something has *not* happened yet.**
`until` fixes waiting for a frame; nothing fixes racing one. `tests/widgets`
asserted `ScrollY === 0` immediately after `GotoLine(380)`, on the reasoning
that a scroll asked for through a text mark lands on a later frame -- which is
true when the view has no validated allocation and **false when it has one**,
because `gtk_text_view_scroll_to_mark` then honours it at once. Measured at
about one failure in five, standalone, on an idle machine; it read as a
regression three separate times during unrelated work, which is the real cost of
a test like this. The assertion is gone and the `until` below it carries the
half that is real -- *the scroll does arrive*. The documents that stated the
same thing as a certainty (`reference/widgets/Editor.md`, `plans/git-plan.md`)
say *may* now. **A negative about timing is not a property of the code; it is a
bet on the scheduler.**

**An upper bound is the same bet, made tighter than it looks.** `testTask`
held a stopped task to 2.5 s (the child sleeps 10) and passed every time
`widgets` ran alone; at the end of a whole `run.sh`, after the IDE's four
minutes on a machine in use, the end crossing from the worker to the main loop
measured 3.1, 3.2 and 3.5 s in three runs and stopped a release
(2026-11-17). The bound is 6 s now: still nowhere near the child's own end,
which is the thing the test is about. Bound a duration by what it must not
reach, not by what it usually takes.

**A chain that waits on callbacks needs a ceiling of its own.**
`testHttpServerHold` builds six `Http.Get` chains and decrements `waiting` only
when the last one answers; a callback that never came left the suite at the
runner's 1200-second timeout with no line naming the request. A 30-second
watchdog calls the same `done` now, so the failure is one red line. The
watchdog is not an upper bound on an ordinary run -- it is the same rule as the
paragraph above, for a chain with no `until` around it.

**A test that cannot run says so, in a line or in an assertion.** The optional
dependencies fork the suite (`no-vte`, `no-gstreamer`, `no-libxml` …), and the
house style is to assert the refusal branch so the total stays the same in
every build. Where there is no verb to refuse — a widget the build does not
have — the guard prints `(skipping …)` naming what is missing;
`testVideoDroppedInHandler` and `testTerminalSpawnLifetime` used to return in
silence, which is the same failure the uncounted `until` above fixes: a
smaller total with nothing red to say why. A bare `return` is right only after
an assertion that already failed (`if (!got) return;`), because then the run is
red and the missing lines cannot be mistaken for a clean pass.

**Fuzzing the format is one child per case, and the case number is the seed.**
`tests/formfuzz` mutates the seed `.form` (root, `children`, `properties`, a
node's `type` and `name`, depth, truncation, …) and runs the runtime on each
case, because the loader runs at startup and a crash there is the question.
`tests/formfuzz.sh` drives it, under `build-asan` too. It found the pair this
section now keeps: a `.form` whose root was `null` loaded as an empty window,
and `bintana check` printed a stack trace for the same file instead of a row.
The shapes both refuse are in `formats.md`; the rules live in
`runtime/src/bta_form.c` and `lib/check/Check.js`, and the deep limit is the
same 128 in both because a file one refuses and the other accepts is a file
nobody can trust. **128 and not a rounder 512**: the check's walk is one
JavaScript frame per level, and under the sanitizer a 513-deep file hit
QuickJS's stack check before the guard, so the finding was *Maximum call stack
size exceeded* and the test that looked for the sentence was red only there. A mutation is chosen by `case % MUTATORS.length` and the node
by a deterministic generator, so a failure prints the case that reproduces it.
The other half -- `Serialize`, and `BuildChildren`/`AddNode` back from what it
wrote -- was fuzzed with random trees on a desk (2026-12-31) and **stays out of
the suite by decision**: random trees are for finding a defect, and what one
finds goes in `tests/widgets` as a case of its own (`NodeShape`, `TabAction`).

**And the same bet can hide in a test that waits, because what it waits *for*
is not the only clock in it.** `testExecControlLate` starts a child whose
grandchild writes to descriptor 3 a third of a second later, and asserts the
line is dropped -- which is only true if the job was freed first, and the job is
freed on a loop that does not start until the rest of `Form_Open` has run.
Under AddressSanitizer that takes longer than 0.3 s, so the exit, the read and
the write were all pending at once, the read was dispatched first, the line was
delivered while the job was alive -- correct behaviour -- and the test went red
in every sanitized run while passing five out of five standalone. Two seconds
instead of 0.3 went red again on 2026-12-23. **The clock is
gone now**: the grandchild waits for a file the test makes once the end has been
reported. So is `testHttpStream`'s, whose server sends the rest of its answer
when it is asked to, and not 200 ms later. A longer delay only moves the bet.
**A wait for a child to start or end is not a claim about speed**, though, and
gets half a minute: `until`'s two seconds for a program on a pty were short on
CI's runner (2026-12-23), and one that never ends is red all the same.
The lesson is the same one: **find every clock a test depends on, not only the
one it waits on.**

**A test with a clock of its own goes at the end of `TESTS`, in the group that
says so.** Thirteen assertions of five tests went red in CI's sanitizer job on
2026-12-23 with no sanitizer report: a two-second child, an `Exec` with a
`Timeout` of 20 s, a watchdog of 30. All the tests were started in one
`Form_Open`, so a clock started there ran against every test after it, and
`BTA_TEST_SLOW` does not reach a number written in the test. Measured: 10 to 17 s
of loop held after them here, 41 s sanitized, and more on the runner. It is
worse than a late start, too: **printing to a file runs a loop of its own inside
`Form_Open`**, so what was armed before it gets going there and is then frozen
half way. `tests/runner` writes a project's `FAIL` lines as one annotation under GitHub
Actions, which is read without a login.
To see it here, hold the loop for 45 s after `ExecCloseInput` with
`BTA_TEST_SLOW=3`: the old order gives CI's thirteen, down to the 13 111 lines
of 20 004. **Never two `widgets` at once, nor one after another that was
killed**: its HTTP servers sit on fixed ports (8471 to 8475), and a child left
behind by a killed run holds them, which reads as a hang.

**`tests/widgets` starts a test when eight waits or fewer are under way**, since
2026-12-30 (`MOST_WAITING`, `Form_NextTest`). Started all at once, some four
hundred waited together and spent each other's deadlines: six pushes in a day
went red, each on a test the one before had passed. Measured under the sanitizer
on four cores (`taskset -c 0-3`): twelve red before, none of those after, in
about the same time. Three things follow. **A test runs inside a handler of the form, and
the window may be up already** -- `Application.CurrentForm()` answers, and what
the `.form` said before any layout is read in `Form_Open` (`splitAtOpen`).
**Tests still overlap**, so one that holds the loop still belongs in the
blocking group. And **a wait nobody counts is not waited for**: use `until` or
`owe`/`paid`, or the next test starts on top of it.

**Two halves of a test on one server do not stop it from one of them.**
`SocketHandlerChanges` did, 50 to 70 ms in, while the other half's last bytes
were due at 60: about half its runs, alone, failed.

**That something does not wait is asked with a wait nobody could mistake.** A
`sleep 10` cut short and "under 6 s" is a clock against the machine: two sanitized
runs took 6 and 7. It is two minutes and one now (`Programs.Long`): the test
takes no longer, since nobody waits for it. The same for a program that spins
until something reaches it: until it is told, never so many turns.

**A child's own `Timeout` is written `* SLOW`, and a test of one says how far it
got.** A child ended by its deadline exits 1 on Windows, which reads as a program
that failed; `DebuggerOrders` did there on 2026-12-29 with nothing in the line to
tell a hang from a slow runner. It prints what it heard and when now, and the
eighteen tests that start `--debug` scale their deadline.

`tests/ide`'s `recovery` phase had one more: the IDE's own thirty-second
snapshot tick, which could land between answering the recovery offer and
asserting the snapshot was gone -- with the tab deliberately left dirty, so the
tick wrote a correct new one. Never inside an ordinary run, once under
`asan.sh`, whose `ide` takes ten minutes. The phase stops the tick and takes
its snapshots by hand.

**And a rectangle is not a promise either: measure it again before every
gesture.** The stack assertions took the overlay's rectangle once and aimed two
drops at it -- and what lands in a container changes that container's own
rectangle, so by the second drop the point was outside it. Green here, red under
`asan.sh`, which is the signature of this mistake rather than of a bug in the
code being tested. `middleOf(c)` re-reads `rectOf` each time and `settled(ide)`
goes between the gestures; three assertions came back green under the sanitizer
with nothing else changed.

**Anything that depends on layout needs a frame first.** `PickAt`, `OriginIn`
and an unset `Width`/`Height` all read GTK's allocation, and a widget that was
just created, or whose container was just made visible, has none until the main
loop runs again. `Form_Open` itself runs *before* the window is presented. This
is why `tests/ide/Driver.js` is a generator: each `yield` hands control back to
GTK for a frame. Add one after showing the designer, switching to a form tab,
or creating a control — before clicking on it.

## Verifying by hand

**A private display is not a private session.** GTK4 asks the desktop portal
(`xdg-desktop-portal`, over the session D-Bus) for the print dialog, and the
portal is a service of the *real* session: `Printer.Send` run under
`tests/try.sh` or an `Xvfb :97` of one's own put the dialog **on the user's
screen**, and the program sat waiting for an answer from there -- four dialogs
left behind, which the program's exit does not close, because they are the
portal's. Measured 2026-11-07, the hard way.

**And a private bus is not private either unless it is started inside the
display.** A private bus still activates the portals (their service files are
the system's), and **an activated service inherits the bus daemon's
environment**: `dbus-run-session -- tests/try.sh`, the advice that stood here,
started the daemon with the caller's `DISPLAY` and `XDG_RUNTIME_DIR`, so
`xdg-desktop-portal-gtk` drew on `:0` and `xdg-document-portal` mounted itself
over `/run/user/<uid>/doc` -- examples/sheets' *Open...* went to the real
desktop on 2026-11-28. `tests/try.sh` now does it in the right order by itself
(`xvfb-run`, then `dbus-run-session` with a runtime directory of its own and no
`WAYLAND_DISPLAY`); a hand-made `Xvfb` needs the same: export `DISPLAY`,
`XDG_RUNTIME_DIR` and `HOME` first, then start the bus, and read
`/proc/<dbus-daemon>/environ` once to be sure.

**The suite's projects get an empty bus, not try.sh's.** `tests/runner` puts
`env -u WAYLAND_DISPLAY dbus-run-session --config-file=<no servicedir>`
inside `xvfb-run` before each project, so nothing can be activated at all --
no portal, no notification daemon, no editor. That is stricter than
`try.sh`, which keeps the system's services for the probe that wants a real
portal on its private display. Checked on 2026-12-01: the child's
`/proc/<pid>/environ` names `DISPLAY=:99` and a `/tmp/dbus-…` address, no
test clears its environment (without `DBUS_SESSION_BUS_ADDRESS`, GLib
falls back to `$XDG_RUNTIME_DIR/bus`, which is the person's again), and the
runner itself -- a console project, outside the private bus -- touches the
person's bus only for GIO's `gvfs` client (`StartServiceByName
org.gtk.vfs.Daemon`, `ListMountableInfo`). A test that needs a service on
the bus starts its own (`testNotification`'s `dbus-monitor`).

**The journal is a noisy witness.** A desktop in use writes portal lines on
its own: on this machine `Inhibiting other than idle not supported` and
`org.freedesktop.ScreenSaver` failures arrived every few seconds during a
run, and `dbus-monitor` put every `Inhibit` on Firefox's pid. A
`Started dbus-:1.2-<app>` line is the useful one, and even that needs a
sender: watch `dbus-monitor --session` during the run, keep the method calls
whose destination is the app's name **or the unique name that owns it**
(GDBus talks to `:1.x` after the first call), and resolve each sender with
`GetConnectionUnixProcessID` *only for a hit* -- a watcher that resolves
every new connection makes connections itself and feeds on them.


Some things the suite cannot see: rendering, real key and pointer delivery,
focus, window management. Checking them has repeatedly found what the tests
could not — z-order occlusion, a desktop stealing a shortcut, a relative path
breaking only under a real `cwd`, an icon that resolves and renders blank, a drag
that never starts because a `Button`'s gesture claimed the press.

**Ask in this order.** A screenshot is the last resort, not the first: looking at
one is expensive and proves nothing twice.

**1. Ask the running application.** Most questions are numeric, and a number can
become an assertion that stays in the suite:

```js
Console.WriteLine(this.Dump());            // the widget tree, with what GTK really gave
this.Btn.Bounds()              // {X, Y, Width, Height}, allocated, window coords
this.Btn.Bounds(this.Panel1)   // the same in that container's coordinates
```

`Width`/`Height` report the **request**, which is a minimum — `Bounds()` is what
tells you a label declared 120 wide is really 433 and has stretched its window.
Note that `Bounds()` returns the drawn box -- the face, border and padding
included -- so it matches the size asked for unless the control could not fit in
it; `ClientBounds()` is the room *inside* (where a container's children go).
Until 2026-11-28 `Bounds()` was the content box and a 110x34 `Button` answered
76x24 (see `layout.md`).

**2. Ask the control for its own PNG.** **One line**, no window manager, no
external capture, no crop:

```js
File.SaveBytes("/tmp/rows.png", this.Control("Rows").Capture());
```

**By name, not by point.** `Form.Control(name)` walks the form's containment
tree and answers the control with that `Name`, or `null`; it reaches one nested
in panels and one built in code, so the probe only has to say which control it
wants. `PickAt(x, y)` stays for the case with no name -- a header, a part of a
control -- and is the only one that needs a coordinate.

`Capture()` renders the control's content box with the window's renderer and
answers `Bytes`; it refuses one that is hidden or not laid out. That is what to
reach for when the question is *what does this control look like* -- a row, a
list, a dialog's body -- and it costs a file instead of a screen, a crop and a
guess. The border and padding are not in the image; ask `ClientBounds()` for the
size it will have, and `Bounds()` for the face around it.

**3. Ask the window's screenshot for what is not a control.** `tests/probe.sh`
captures by window name and answers questions about the pixels:

```sh
tests/probe.sh shot   "Bintana IDE" /tmp/s.png    # capture + geometry to click by
tests/probe.sh pixel  /tmp/s.png 30 49             # srgb(237,216,182)
tests/probe.sh region /tmp/s.png 400x200+300+120   # mean= spread=   (spread~0: blank)
tests/probe.sh diff   /tmp/a.png /tmp/b.png        # pixels that differ
```

Use it for the window's own furniture, a menu or a drag icon (separate
surfaces), and for questions about the desktop around the control. A uniform
region is an empty one: that is the shape of the blank-band bug, and `region` is
how it stays found.

**4. Look, only for what has to be judged by eye** — does this icon read as a
frame, is this dialog well composed. Crop to the part in question: a window costs
ten times the corner of it that matters.

When a screenshot and an in-app measurement disagree, believe the measurement.

Three things that will waste your time:
- **The window manager places the window differently on every run.** Get the
  geometry from `probe.sh shot` (or `xdotool getwindowgeometry --shell`) and click
  relative to it. Hardcoded coordinates from an earlier screenshot land outside
  the window and look exactly like "the app lost focus".
- **Activate a window before clicking it.** GTK draws an unfocused window greyed
  out (`:backdrop`) — which looks exactly like every button being disabled — and
  the click that focuses it is eaten. `probe.sh shot` activates; a bare `xdotool
  click` does not.
- **`xdotool windowclose` destroys the X window; `windowquit` asks the program
  to close.** The first leaves the client alive with `GdkSurface … unexpectedly
  destroyed`, no window and a process that looks like a runtime bug -- measured
  2026-11-25 on a form closed that way, and again on a debug child, which no
  later Stop could reach. Use `windowquit` for the X button's road, and
  `windowkill` only when the client is meant to die.
- **Capture the window, not the screen**, and make sure no earlier instance
  survived (`pkill -x bintana`). A leftover window overlapping the new one produces
  screenshots of a state that no longer exists — which reads as a rendering bug
  and is not one. Menus and drag icons are the exception: they are separate
  surfaces and only appear in a root capture.
- **An uncaught error in a handler used to be a paragraph on stderr that nothing
  read.** The runtime prints one and carries on, which is right for an
  application -- a handler that throws should not take the window down -- and
  wrong for the suite: `GitForm` threw six TypeErrors into a run that reported
  *0 failed*, because the phase that opened it asserted the window existed and
  moved on. Every assertion it made was true and the window was broken.
  `tests/ide` installs `Application.OnError` now and counts one as a failure,
  with the first frame of its stack. **A new phase does not have to remember
  this**, which is the point; what it does mean is that a test deliberately
  provoking an error has to catch it.
- **`tests/ide/Driver.js` is sixty-eight phases, and the phase is the scope.** It used
  to be one 4000-line generator where every `const` shared one scope, so a name
  near the top collided with one added at the bottom and the suite died with
  `SyntaxError: invalid redefinition of lexical identifier` — three times in one
  sitting, over declarations 2000 lines apart. Add assertions inside the phase they
  belong to; a name only has to be unique within it now.
- **`tests/widgets` selects where `tests/ide` runs a prefix**, and the difference is
  the shape of the tests, not a missing feature: the widget tests each build what
  they need and delete it, so any one of them can run alone (`run.sh widgets record`
  is 71 assertions in 0.2 s). **`tests/alone.sh` is that claim measured**: each
  name in its own process, with only what `NEEDS` declares, so a test that has
  been leaning on the one before it is red there and green in the suite. It
  uses `run.sh widgets =Name`, the exact filter, because a bare name is a
  substring and `Page` would run four tests. Its couplings are declared in `NEEDS`, and they run one way:
  the async tail (`Exec`) checks what `Terminal` and `TimerShorthand` set up, so
  asking for the tail brings those two; asking for one of them alone does not bring
  the tail. A test whose deferred half lives in the tail and does not
  say so answers with half its assertions and looks complete.
- **A conversation with a child belongs in the async tail of `TESTS`, never in
  the synchronous part.** Every `Exec.Wait` after it freezes the main loop for
  as long as its child runs, and the `Timeout` of an asynchronous `Exec` is a
  wall clock. `modulesDebugger` ran from `testModules`: alone it passed, and in
  the whole project it lost 12 assertions once the touch tests added enough
  `Exec.Wait` children after it (`frameless`, `mousecancel`) -- the debugged
  child sat in `read` with the `break` order still queued in the parent until
  the 20 s were up. Found with `eu-stack` on the parent, whose main thread was
  in `sys_exec_wait`. It is `testModulesDebugger` now, beside `DebuggerOrders`.
  Again with `TableColumnResize`, `ExampleSales` and `TableHover` placed after
  the `Http` tests: alone each passed, together their `Exec.Wait`s held the loop
  past the `Http` and `Clipboard` timeouts (six red lines, every one
  "cannot reach ... timeout"). **A child that moves the pointer goes in the
  blocking head, beside `TableReorderDrag`** -- two of them running at once in
  the tail would fight over one pointer -- and one with no pointer is an async
  `Exec` in the tail, as `ExampleSales` is now.
- **The phases are a narrative, so a run can stop early but not start late.**
  `./tests/run.sh ide designer` runs the prefix ending at that phase —
  460 assertions against 3560 for the whole project -- 10 s against about 344 s on
  this machine -- which is what makes iterating on an early phase bearable. Each phase works on the project the ones before it built and
  renamed, so selecting one in the middle *alone* would fail on state that was
  never created.
- **The desktop may grab bare function keys.** On one measured, `F2`, `F3` and
  `Alt+F2` open its application finder and never reach the app. Menu `shortcut` accepts a list
  for this reason: *Find next* is `["F3", "<Control>g"]` and only the second one
  fires there. Verified by hand — the accelerator is registered and correct, and
  the key simply never arrives.
- **On this machine's `Xvfb`, `xdotool key F5` is Alt+F5** (2026-11-25). Every
  bare function key arrives after an `Alt_L` press and matches `<Alt>F6`, never
  `F6` -- an action with a bare function key looks dead, and under `xfwm4`
  `F9` is the window manager's Alt+F9 and never reaches the program. The
  keymap cannot be fixed from inside: `xmodmap -e` and `xkbcomp … $DISPLAY`
  both return 0 and change nothing, `setxkbmap -option srvrkeys:none` neither.
  A modified key (`ctrl+r`) is sent as written. So a bare function key is a
  question for a real keyboard; a `KeyPress` handler that prints the key is
  how to see the `Alt_L` for yourself.
- **And a stolen key steals the focus with it, which makes every test after it
  lie.** Pressing `F3` at the IDE opened the finder *in front of it*, so the next
  `Ctrl+G` went to the finder and looked like a broken accelerator, and the next
  `Escape` looked like an event the runtime never delivered. Both were fine. When
  a key does nothing, check `xdotool getactivewindow` before believing the app is
  at fault — and close the intruder with `pkill -x <its name>` (never `pkill -f`, whose pattern
  matches the shell command containing it, killing your own shell).

Copy a project to `/tmp` before driving it interactively — a stray drag plus a
save will edit `examples/hello` for real.

## Test traps

- **Output compared byte for byte must not be sorted by `Locale.Compare`.**
  `bintana check` ordered ties by the machine's collation, and `es_AR`
  ignores punctuation where the CI's `C` does not: a fixture written here
  (`formtypes`) was red on the runner only, and another (`formenums`) passed
  there by luck (2026-12-22). The tool sorts by code point now. Before
  trusting an `expected.txt`, run the script once under `LC_ALL=C.UTF-8`.

- **`tests/widgets` hung on Windows' CI because the build left out
  `bintana-exec.exe`.** It took about 90 s up to `319e7a02` (2026-11-25) and ran
  into its timeout in every push from `4239ef91` (2026-12-16) on, behind a green
  job: the step was `continue-on-error` until 2026-12-24, and is a gate now. That commit made the job build three
  named targets; the helper, the drawing part and the test plugins were not
  among them. `Exec` without its helper starts the child directly and says
  nothing, and there `sh` and `printf` (MSYS2's) answered empty with status 0
  while `cmd` answered. Both hosts depend on the helper now and the job builds
  everything. The run of `cca7e375` printed its
  report (7187 passed, 50 failed, nearly all of them a child's missing output)
  and the runner still waited out its 1200 s: most likely a child left without
  its stdin's end held the output pipe open. With the helper
  built the suite ends in 122 s (`057e9882`, 7585 passed, 26 failed). The job
  had no `python3` either, so no HTTP test had run there; it installs one. The
  26 were tests written on Linux -- `/tmp` handed to a native Python, LF
  expected of a console program, a GUI host on a pty, deadlines under what the
  loop is held for -- and one runtime fault, text mode on stdin (`runtime.md`).
- **A run that hangs says where, as an annotation, which needs no login.**
  `finish` gives up after three minutes in which no wait ended and names the
  ones left (`owe`/`paid`), and `tests/runner` adds the last line a project
  said, which with `BTA_TEST_TRACE=1` is the test a blocking call stopped in.
  **One annotation per project**: GitHub keeps ten per step, and with one per
  `FAIL` the line about the hang was the eleventh. **A test that waits for a
  callback says `owe("Name")` and `paid("Name")`, never a bare count.**
- **A crash under the sanitizer on CI says its stack.** `asan.sh` writes the
  reports to files, which went away with the machine: the run of `057e9882`
  (2026-12-24) ended `widgets` at `AddressSanitizer:DEADLYSIGNAL` and nothing
  said where. Under GitHub Actions each report is printed whole and its head is
  an annotation.
- **Two older hangs by hand on Windows are still unexplained** (2026-11-24, two
  of about eight whole runs; the runner's timeout ended one, a person the
  other). Both times the log was lost: the output went through a `grep` that
  waits for the end, and MSYS2's `/tmp` did not keep the file. Write the run's
  output to a file under the scratch directory first and read its tail. It is
  not the rename refusals (`bta_graceful.c`): one hang came before that change
  and one after.

- **The suite is headless by default, and that is a mechanism replacing a rule
  that failed five times.** `asan.sh` exported `HEADLESS=${HEADLESS:-1}` first,
  after four sanitizer runs went onto the user's desktop -- each of them the
  whole suite, dozens of windows over whatever the user was doing. `run.sh` went on
  needing the prefix by hand for a while longer, and was walked into again; both
  export `HEADLESS=${HEADLESS-1}` now, with `-` so an explicitly empty one still
  reaches a real screen. "Remember to" is not a mechanism. The same goes for a probe of your own under `/tmp` -- `xvfb-run`
  is one word. Even driving one by hand does not need the user's screen: xvfb is a real
  X server and `xdotool` works against it, so a resize or a click done "for
  real" belongs there too.
- **`HEADLESS=1` is read by `tests/runner`, the suite's own runner. The binary
  does not read it at all.** `HEADLESS=1 ./build/bintana-gui <project>` is a window on the user's desktop,
  and it *looks* exactly like the safe thing right up until it opens -- which is
  how a catalogue probe went onto the user's screen twice, sixty seconds each. Run an
  ad-hoc project with **`tests/try.sh <dir>`**, which is `xvfb-run` and cannot be
  forgotten; going back to a real screen there is `HEADLESS= tests/try.sh`, and
  it should be a question you can say out loud (an icon, a theme). Debugging
  under `gdb` changes nothing about this: `gdb --args xvfb-run -a ./build/bintana-gui
  <project>` debugs the same binary on a display nobody uses, and a bare
  `gdb ./build/bintana-gui tests/widgets` is a windowed suite on the user's screen held
  open by a breakpoint.
- **And a real screen is worse than an inconvenience: it fails assertions.** A
  run on the user's desktop put every window *on that screen* — dozens of them,
  taking the focus, and a stray click on one moves the focus and breaks whatever
  was measuring, which is a plausible source of any one-run-in-three failure.
  Measurements differ too: the same `tests/ide` that passes under xvfb failed a
  `Calendar`'s drawn size on that session, because the theme and the font are not
  the ones the numbers were written against. So `HEADLESS=` is for a question
  about the real desktop, never for an ordinary run. The exception is
  the one AGENTS.md already names: icons resolve against Adwaita under xvfb, so a
  run that is about an icon has to be a real one (`tests/ide` answers two
  assertions more on a real theme, which is that difference and not a bug).
- **The suite pins `LANGUAGE=C`, and a shipped catalogue is why.** The
  assertions are English, and a library may now carry its own `po/` — `lib/check`
  does, for the accessibility findings. Without the pin, a developer whose
  desktop is Spanish saw the finding translated while the test still expected
  the English sentence, and only that developer's run was red. A test about
  translation sets the language itself, in the child it starts or in the
  project it writes.
- **When Xvfb is missing, ask for it; another virtual display is a false red
  suite.** `run.sh` exports `HEADLESS=1` and the runner's only way to honour it
  is `xvfb-run`, so a machine without `xorg-x11-server-Xvfb` stops with *no
  display and no xvfb-run* — and the tempting next move is a display that is
  already there. **Measured, in one afternoon:** under
  `weston --backend=headless` the windows map and are never allocated, and
  `tests/widgets` came back **3215 passed, 75 failed** — `Bounds()` answering
  0x0, `never became true`, `expected 372x200, got 400x229` — every one of them
  a layout assertion reading as a real bug in code nobody had touched; the same
  weston with Xwayland did not finish a run at all. With `Xvfb` installed the
  same tree is **3263 passed, 0 failed**. The dependencies are in
  [`docs/installing.md`](../installing.md#running-the-test-suite), and **when
  one is missing the right move is to ask whoever is at the machine to install
  it** — not to improvise a substitute and not to run on their screen. A
  missing tool is one sentence; the alternatives cost more to disbelieve than
  the install costs to do, and the half hour spent on them is the half hour
  this note exists to save. `sudo dnf install xorg-x11-server-Xvfb xdotool` is
  the whole of it here.
- **A path pasted into a child's source is a JavaScript literal: write it with
  `JSON.stringify`.** `Path.Join("${SCRATCH}", ...)` inside a template is fine
  on Linux and on Windows turns `C:\src\...\tmp\bta-test-widgets` into a string
  with a tab and a backspace in it: the chart child could not save its PNG and
  eighteen assertions read `undefined`. `${JSON.stringify(SCRATCH)}` is right
  on both. Assertions about paths count either separator.
- **The suite's own servers are asked with `LOOPBACK` (a minute).** Tests
  overlap and a later test's `*Wait` blocks the loop; a timeout and an answer
  due during the block are dispatched timeout first. On Windows the blocks are
  longer, and five server tests read `timeout` at 5 s in the whole run while
  passing alone. `testNetwork`'s `LONG` is the same lesson, learned first.
  **A test's own silence deadline is shorter than that hold.** On 2026-12-25
  Windows CI's full `widgets` run failed `HttpSave`'s `/slow` at Timeout 500
  (a block every 100 ms) and, in another run, `ServerHandshakeTimeout` at
  Timeout 400 (the good client's TLS handshake); both had passed in earlier
  full runs and the time went to tests started later in the same `Form_Open`.
  `/slow` now sends four seconds of blocks against 2000 ms and the handshake
  gives 2000 ms -- the contracts are unchanged, only the room for the suite's
  own load is. Do not shrink them back to the old margins.
- **Windows has no Xvfb; `run.sh` gives it a private desktop.**  The helper is
  `tests/win-desktop.c`, built into `build/win-desktop.exe` by `run.sh` with the
  MSYS2 compiler; it creates a `CreateDesktop` desktop and starts the runner on
  it, so the default is virtual there too. `HEADLESS=` (empty) is the way to the
  real screen, exactly as on Linux, and a machine without `cc` falls back to it
  with a sentence. The child still sees a display, so `tests/runner` takes its
  ordinary path rather than looking for `xvfb-run`. Measured on Windows 11
  (2026-11-11): `tests/smoke` 171/0, `tests/markdown` 171/0, `tests/qr`
  120/0, `tests/report` 259/0 and `tests/xlsx` 57/0 on that desktop.
  `tests/widgets` runs natively there with `testClipboard`'s round trip
  skipped (the clipboard SEGV below): 6517 assertions (the last idle run was
  6517 passed, 0 failed on 2026-11-16). What is left is the suite's own
  crowding, none of it seen alone: `testHttpServer`'s TLS restart on an
  ephemeral port another socket took, `testNetwork`'s probe of a stopped
  server answering `Error` (both in [`network.md`](network.md)), and a timing
  check that comes and goes -- `Http.Stream`'s first-to-last gap (400 ms now,
  1500 ms deadline), or the lines `Exec` kept before a deadline. `tests/check.sh` is the no-display pass the Windows CI
  runs; it skips `tests/ide` with a sentence when Git wrote the project's
  `.form` symlinks as text files, which is what a checkout without Developer
  Mode does. The runner does the same now, so `tests/run.sh` continues with the
  other six projects instead of failing `ide` before it starts. Enable
  Developer Mode (or `core.symlinks=true` with the privilege) before believing
  anything about `tests/ide` on Windows. With the symlinks materialized it does
  run: the `apps` prefix (everything through installing the project) passed
  2732/0 on 2026-11-12, and the full project 3804/0 on 2026-11-13. What had been
  red there is fixed: `tar --force-local` for a `C:` path, path comparisons on
  either separator, the terminal's `COMSPEC` and prompt, the debugger matching
  a file component by component, and the branch's upstream read from porcelain
  v2 (`@{u}` does not survive the MSYS layer).
  CI runs it by hand since 2026-12-31 (`.github/workflows/windows-ide.yml`), with
  Git for Windows on `PATH`: a gate in `ci.yml` once it is green. The whole suite
  passed there on 2027-01-01, and two runs of the five so far had ended in `welcome`
  with `0xC0000005`, the same commit passing and crashing. Not reproduced under
  Wine 11.20 with the 0.5.0 package (the same GTK 4.24.2): some forty runs, three
  renderers, two cores, heap checking.
- **A Windows crash is read with GLib's own hook.** `G_DEBUGGER` holds a command GLib
  runs from its exception handler, `%p` the process and `%e` an event to signal, 259
  characters at most; the program runs at full speed until it faults, where gdb from
  the start is slow enough to hide a race. Wine runs the package and MSYS2's gdb both,
  so the hook can be tried on Linux: attach, `set $pc=0`, `detach`. **Any gdb command
  that fails ends the script**, gdb lets go and the fault calls it again for ever, so
  `tests/win-crash.gdb` asks everything through `thread apply -s`.
  **GitHub keeps 4 KB of an annotation and ten of a step**: the first report was one,
  and the other threads were cut from it, so `tests/win-crash.sh` splits it.
- **The crash in `welcome`, as far as it is known (2027-01-01).** The report of the
  third one: `gtk_css_style_snapshot_outline`, called at the end of
  `gtk_widget_create_render_node`, reads the outline of a style that is no longer
  one. By the shape of the stack the widget is the page showing in the IDE's
  `Pages`. No thread was loading an icon then, though GTK starts some eighteen such
  loads as the window opens. Under Wine no style changed between the two ends of a
  widget's drawing, in 846 of them. MSYS2 has no symbols for GTK: an address less
  the library's base, plus `ImageBase`, is found in `objdump -d` of the same build.
- **Windows editors write UTF-8 BOM and UTF-16, and the loader has to meet
  them.** PowerShell 5.1's `Set-Content -Encoding UTF8`/`Out-File`, Notepad's
  older *Unicode* and Visual Studio all write a BOM; a `project.btp` or `.form` saved that way
  failed with `Unexpected token '\ufeff'`, and a UTF-16LE `.js` with
  `unexpected character`. `bta_text_from_bytes` now drops a UTF-8 BOM and
  decodes UTF-16LE/BE (and UTF-32) with one, and `bta_read_file` and `File.Load`
  both go through it; bytes with no BOM are copied untouched, so the Latin-1
  foreign file and `File.LoadBytes` keep their bytes. **Copied by length, not
  with `g_strndup`**, which stops at the first NUL: the first version did, and
  `File.Load` of a binary file came back cut short -- the Sysprof capture
  `testProfile` and `tests/ide` read for its strings, five red lines on Linux
  only, since Windows has no capture (2026-11-13). `tests/widgets`'
  `TextEncodings` writes a project whose `.btp`, `.form` and `.js` use those
  encodings and runs a child, and asks `File.Load`/`File.LoadJson` for both
  UTF-16 byte orders. `FileWatch` now runs on Windows too: the deletion
  `File.Save` reports is held for 200 ms, so a save is one `Changed` and a real
  delete is one `Deleted` on both platforms. `SingleInstance` does too: a local
  mutex and a named pipe replace the session bus, and the test starts two real
  processes and reads the arguments and directory back from the first.
  `DesktopShortcut` points `APPDATA` at a scratch tree and writes, reads and
  removes a `.lnk` with its AppUserModelID; the IDE's `apps` phase uses the same
  object and passed 2732/0 through the dialog.
- **Two SEGVs on Windows, two different causes; read the critical before the
  crash to tell them apart.** A stack with no application frame says where a
  pointer was *used*, not who left it dangling.
  1. `gtk_im_context_ime_message_filter: assertion 'GTK_IS_IM_CONTEXT_IME
     (data)' failed`, then a SIGSEGV reached from `SendMessageW` (seen under
     gdb, 2026-11-11). **Ours:** the Windows `Terminal` never took its IM
     context off its area, and GTK's IME context only removes its display
     filter in a `focus_out` that still finds a surface -- see the terminal
     entry in [`widgets.md`](widgets.md). Fixed 2026-11-12; not seen since,
     though it was never on demand.
  2. `g_utf8_to_utf16: assertion 'str != NULL' failed`, then a SIGSEGV. **GTK's
     (4.24.1), set off by `testClipboard`.** It is *not* a window message: a
     native stack taken at the critical (`RtlCaptureStackBackTrace` in a
     `g_log_set_handler` for "GLib", then module+offset) is the main loop
     completing a `GTask` -> GDK's Win32 clipboard render
     (`clipboard_render_hdata_ready`) -> `g_output_stream_close` on a
     `GdkWin32HDataOutputStream` -> `transmute_utf8_string_to_cf_unicodetext`.
     A render request for text comes while the content GDK writes cannot be
     written as text (the test copies a string and replaces it with an image at
     once). The write fails, the failure branch still closes the stream, and
     `close()` converts a buffer that was never allocated. `g_utf8_to_utf16(NULL)`
     returns NULL with no `GError`, and the converter reads `wcptr[0]`. The
     request comes from *another process*: the clipboard belongs to the window
     station, so the private desktop does not isolate it, and clipboard history
     or any clipboard reader on the machine asks. That is why the moment varies
     and gdb hides it. Measured: three native runs out of three crashed; with
     `testClipboard` skipped, none did. Hammering `Get-Clipboard` against a
     project that alternates `Copy`/`CopyImage` gives `gdk_clipboard_write_async:
     assertion 'priv->local' failed` and `Clipboard rendering timed out`, and
     killed the process once in three, so it is a race, not a recipe. **The
     recipe is the empty string**: `Clipboard.Copy("")` plus one
     `Get-Clipboard` from PowerShell crashed two runs in two (zero bytes
     written leave the same buffer NULL). `Copy("")` now empties the
     clipboard on Windows instead (`sys_clip_copy`), three runs in three
     survive. The image race has no runtime fix short of a patched GTK, so
     `testClipboard` skips its round trip on Windows;
     [`UPSTREAM-windows-clipboard-crash`](../issues/UPSTREAM-windows-clipboard-crash.md)
     keeps the gap.
  `GTK_IM_MODULE=none` only removes the first. **It is not the `Exec` chain**:
  a run stopped at `ExecCloseInput` still crashed. Two processes do not help either:
  a fresh tail needs the tests before it (`TimerShorthand`'s timer is read by
  `checkTimers`). The suite on Windows also writes to the user's real clipboard.
- **A modal dialog left open sits on the next test.** `testFileDialog` already
  refuses to open one for that reason; `Dialog.Color`'s two got away with it on
  Linux and the font chooser is one more GTK/Win32 surface nobody can close
  from JS. The colour chooser is skipped on Windows and only its refusals are
  asserted. The font chooser runs there again: it had been skipped as the
  `g_utf8_to_utf16` crash, which was the clipboard's (above). On its own it
  survived four runs in four, and the suite with it ran without a crash
  (2026-11-12).
- **A test that walks a focus order has to own every stop in it.** `Fixed1` in
  `tests/widgets` had five children by the time `testTabOrder` ran — a scroller
  another test left in it, focusable — so "past the last one the focus leaves"
  walked into it and read exactly like a broken sort. Add a container of your own
  and put the controls in that.
- **And it has to re-grab the focus in the tail, not only before it.**
  `testTabOrder` grabbed once, synchronously, and walked in the async tail after
  every other test -- where anything shown since may have moved the focus, and
  the walk then fails with the focus sitting on the first control, which reads
  as a broken order. Adding six PDF exports shifted the tail's schedule enough
  to make that deterministic: three green-or-red runs became three red ones, and
  the bisect blamed the exports while the bug was the grab. Every walk in that
  test grabs first now, including the first one.
- **`gtk_widget_child_focus` refuses a widget that is not mapped**, answering
  false and moving nothing, and `Form_Open` runs *before* the window is
  presented. `grab_focus` does not care, so `SetFocus()` works there and every
  walk fails — which looks like the order being wrong rather than the window not
  being up yet.
- **A test that shows a window of its own changes the frame timing of the
  pushed-surface assertions in `testExec`**, which measure a form on the frame it
  settles and read `gap 16` back as `0` about one run in three. Not a new bug:
  `testFileDialog`'s choosers did it first, and the guard there waits for two
  equal readings, which two polls can both satisfy before the second layout pass.
  `DefaultButton`/`ActivatesDefault` are early in `TESTS` for this.
  **The stronger guard is in now** (2026-11-19): `testAnchorsPushed` waits for
  a steady width *and* the pusher's far margin, which only the second pass
  gives. Measured first in CI's image on two CPUs (4 failures in 26 full runs,
  the same two lines CI showed): the first pass's 558 held for two polls 13 ms
  apart, the second pass's 574 came 12-35 ms later -- the layout runs on the
  frame clock, below the timers `until` polls with. The second line it showed,
  "survives a resize: never became true", was a runtime defect: the `Resize`
  issued there was overwritten by the second pass's configure, which GTK writes
  back into the default size. That is fixed -- `bta_widget_relayout` repeats a
  shown form's request over the next frames -- and the test now asks **while
  that pass is in flight** and asserts the size arrives; the steady-width wait
  stays, because the margin it checks is the second pass's.
- **Submitting a modal with an xdotool key can haunt the run.** `key` sends
  down, waits 12 ms, sends up; a dialog that submits and closes inside that gap
  takes the up down with it -- `BadWindow` on the send, the release never
  processed, the key held server-side. What follows is auto-repeat into the
  newly focused window: the opener button re-fires and a phantom dialog sits
  there, one per submit, each invisible to a window capture of the main form.
  A thousand repeats were measured before anybody looked at the log. Submit
  with a mouse click (clean), and read `BadWindow` after a dialog-submit key
  as the signature. Real users cannot hit this: a physical release routes by
  focus instead of at a corpse. Found driving `examples/kanban`.
- **A test that opens a file chooser breaks the test after it, not itself.** A
  `Dialog.OpenFile`/`SaveFile`/`OpenFolder` is modal and nothing in JS can
  close one, so it stays on top of the form the next test measures: one left open
  turned `testExec`'s pushed-surface assertions red (`gap 16` read back `0`) while
  `testFileDialog` passed on its own, and the failure reads exactly like an anchor
  bug in code nobody touched. `Dialog.Color`'s two get away with it; a file dialog
  does not. Which is why the suite asserts every **refusal** -- those throw before
  the chooser exists, so they show nothing -- and the accepted options are on the
  by-hand list above. Verifying them is one capture: the title on the frame,
  `Name` in the field, `Folder` in the breadcrumb, and a `*.js *.mjs` filter
  listing `MAYUS.JS`, which is what says the pattern became a **suffix** and not a
  glob.
- **A test that starts a child with a window steals the focus from the suite
  that started it.** The library test spawns the runtime on a scratch project and
  went on with the rest of the run; the child's window took the focus and turned
  three of `testTabOrder`'s assertions red -- the hazard that test's own comment
  warns about, arriving from a direction it did not expect. The fix is
  `this.Visible = false` in the child's `Form_Open`, which runs *before* `Show()`
  returns, so the window is never mapped at all. A child that needs a widget but
  not a window is the shape to reach for: a console project cannot make one.
- **A test that throws on purpose must take `Application.OnError` first, and the
  test it breaks is somebody else's.** An uncaught error with no handler set
  opens a modal `GtkAlertDialog`, and `report_error` opens no second one until
  that one is dismissed (`reporting_error`, which is what stops a handler
  throwing on every tick from stacking dialogs forever). Nothing in a test
  dismisses it. So the moment `tests/widgets` grew a `Draw` that throws
  deliberately, the guard stayed up for the rest of the run and `testErrors` --
  three thousand assertions later, and about nothing to do with drawing -- failed
  with `an uncaught error reaches the application: expected 1, got 0`. Assigning
  `Application.OnError` means no dialog, and the message becomes assertable
  besides; put it back to `null` afterwards.
- **A flag surviving is not the effect happening, and a test that asserts the
  flag passes while the feature is dead.** `TableView.Sortable` read back `true`
  and the headers did nothing: a `.form` applies properties in the order the file
  lists them, which is alphabetical, so `Sortable` was set when there were no
  columns and `Columns` then rebuilt them with no sorter. The assertion
  *"re-declaring the columns keeps them sortable"* checked
  `t.Sortable === true` -- the flag -- and stayed green for the whole life of the
  bug. Two rules fall out of it:
  **assert the effect, not the state that was supposed to cause it**; and where
  the effect needs a pointer GTK will not let you fake, add the API that performs
  it (`SortColumn` is the header clicked from code) rather than settling for the
  flag. Reverting the fix and watching the new test go red is how you know it was
  ever a test.
- **A run that produces no criticals has not passed if the feature never ran.**
  The completion bug "did not reproduce" under Xvfb for a day, and the reason was
  that without the resources there is no popover to present and therefore no
  assertion to fail. A negative result is evidence only once the positive one has
  been seen at least once -- assert that the thing *happened*, not that nothing
  complained.
- **And an assertion about the output pane can pass on somebody else's line.**
  The test for the warning above searched the whole scrollback for the handler's
  name -- which `openHandler` had already logged, two steps earlier, naming the
  same method and the same file. It stayed green with the fix reverted. Take the
  length of `LogView.Text` before the gesture and search only what came after,
  and key on a phrase only the new message uses.
- **A test that waits must be counted, or it does not fail -- it goes quiet.**
  `tests/widgets`' `until` pushes its failure when it gives up, two seconds
  later, and the run had already reported: the assertions inside it never ran and
  the total was six lower than the day before with nothing red to say why. That is
  how the `Resize` bug above survived having a test written for it. `until` now
  counts what is outstanding and `finish()` refuses to report while anything is,
  so a condition that never comes true is a red line and not a smaller number.
- **`Maximized` and `FullScreen` read `false` on a form that was never shown, and
  that is correct.** They are states of a window, not requests remembered like
  `Modal`: GTK answers about the window that exists. A test asserting `Maximized`
  right after setting it fails for that reason and not because the property is
  broken -- assert after `Show()` and an `until(...)`, and expect nothing at all
  from `Minimize()`, which has no reader.
- **Driving the IDE by hand: the click that focuses the window is eaten, and it
  looks exactly like a broken feature.** Selecting a form in the file tree appeared
  to stop opening the designer after a change here -- the tree row highlighted and
  nothing else happened -- and the conclusion "the change broke it" survived two
  more screenshots. It was the focus. `probe.sh shot` activates, but a *sequence* of
  `xdotool` clicks with sleeps between them can still start out unfocused; activate
  immediately before the click that matters, and when a feature looks broken by hand
  while the suite is green, suspect the input before the code.
- **Gestures coalesce, so a probe that clicks twice in the same place is
  measuring a double click.** Two 0.4 s-apart clicks in that same sitting
  produced three `MouseUp`s for five gestures and one `DblClick` that never
  arrived, which read as `MouseUp` being unreliable -- it is not. Leave more than
  GTK's double-click time (1.2 s was ample) between gestures in a pointer probe,
  or the answer is about the coalescing and not about the widget.
- **A throw inside `Form_Open` hangs a phase-limited `tests/run.sh`**, because it
  becomes a dialog and the driver waits for a window that is sitting behind it.
  `Notebook.Append(child, label)` wants a *widget* for the label and threw a
  `TypeError` on a string; the run went to the 120 s timeout with nothing on
  stdout but the traceback. If a `run.sh <project> <phase>` stops producing
  assertions, read the traceback before believing the phase is slow.
- **A throw inside `Form_Open` becomes a dialog and nothing on the terminal, so
  headless it looks like the program worked.** `examples/clients` seeded its
  database with `Object.assign({ ClientId: c.Id }, o)` -- and **most of `Object`
  is not in this language** (`Object.keys`, `Object.assign` and the rest were
  taken away; `Dictionary` replaced them, see `llm/issues.md`). The `TypeError`
  landed in `Form_Open`'s own `try`, went to `Message.Error`, and a twelve-second
  headless run printed *nothing at all* while the application came up with an
  empty table. Two rules out of it: build an object and then assign to it rather
  than reaching for `Object.*`, and when a headless run of an example is silent,
  check what it *wrote* rather than trusting the silence.
