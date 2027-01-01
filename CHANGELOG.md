# Changelog

What changed in each release, in the terms an application author and whoever
runs the runtime care about. The full history is `git log`; this file is the
one-page answer to *what is new since the release I have*.

## Unreleased

- **`McpServer.Token` can be changed while the server listens.** The old token is
  refused from the next request, with the port and the calls being answered left as they
  are. In the IDE, *New token* and *Require a token* no longer close the port and open it
  again, which on Windows could lose it.
- **The IDE's project panel can be widened on a small screen.** In a window about 1000 px
  wide it stopped at 174 px.
- **`GotoLine`, `Select` and `Append` on an editor made a moment ago show what they
  were asked for.** A `TextEditor` mostly stayed at its first line, and a log filled
  before it was shown always did. One whose text was set before it was shown could
  also be scrolled a page past its end.
- **An answer that arrived while the program was busy is not a `Timeout`**, even if
  the program was busy several times in a row: `Http`, `Network.Reach`, `Socket` and
  `ServerSocket`.
- **Two classes with one name each keep what is theirs.** A component, form or
  `Record` takes the `.form` or `.record` beside its own file: with a `Stepper.form`
  in two folders, one class could come up with the other's form and nothing said.
  Two `Task` classes of one name run, chosen with `import`; they were refused.
- **A class with no `.form` is built from its parent's.** `class Invoice extends
  Document`, with only a `Document.form`, opened an empty window and said nothing; a
  component did not load. Now it has the parent's controls, by name in its own methods
  too, and one of its own still replaces the parent's whole. `bintana check`, the
  completion and the palette know it, and `check` says when a `.form` that replaces the
  parent's leaves out a control the parent's methods use. **A program that relied on the empty window** gives
  the class a `.form` with no children.
- **A control with no name in a `.form` is given one, and is no longer lost.** It was on
  the screen and nowhere else: out of `Children`, dropped by `SaveForm`, and a named
  button inside a nameless `Panel` ran no handler. Now it is `Separator1`, its class and
  the first number free, which is what the IDE writes when it opens the file; `bintana
  check` still warns, since another control can move the number.
- **A value a control refuses is not saved as its design value.** `SetDesign` threw and
  had noted it already, so the next save wrote it and the control did not build from
  that file. In the property grid a refused value, of either kind, is said and leaves
  no undo step.
- **`BuildChildren` and `AddNode` refuse a node that is not one before they touch
  anything.** `BuildChildren` emptied the container first, so a bad tree cost what was
  in it. Both keep a `.form`'s rules now and say its sentences: a `name` such as `a b`,
  a `properties` that is a list, `children` on a `Label` (an empty list too), a `strip`
  where there is no tab strip or a tree deeper than 128 is an error, where some of them
  passed. A value only the control can refuse is still met while building: `AddNode`
  takes out what it had added.
- **A control taken out of a `Notebook`'s tab strip is out of it.** After `Delete`,
  `Remove` or an `Add` elsewhere, `GetAction` still answered it, a save wrote it, and
  the next `SetAction` was a GTK error.
- **`Namespace()` is gone, and a class goes by its own name.** `Gadgets.Stepper = class
  Stepper` is `export class Stepper`; two of one name are told apart by `import`. A
  `.form`, `startup` or `Widget.New` that names a class with a dot is refused, by the
  runtime and by `bintana check`, saying the word to write.
- **`bintana check` finds the `.form` of a class in a folder on Windows.** It took each
  control named in `ui/Base.js` for a name nobody declared, with `ui/Base.form` beside it.
- **`bintana check` says when a `.form` or `startup` names a class that two files
  export**, the libraries' included: it does not load. And it no longer asks for an
  `import` on the line that has it.
- **A context menu set in `MouseDown` shows its last item.** On a `DrawingArea`, a
  `Label`, an `Image`, an editor or a list it opened 13 pixels short and cut it.
- **A second run of a `singleInstance` project is not lost on Windows.** Two files
  opened together started two copies, and one's arguments were dropped about half the
  time, with that copy leaving `0`. `OnSecondInstance` hears it once `Form_Open` is
  over; a copy started while the first is closing opens by itself; and another program
  sitting on the pipe no longer keeps it out.
- **A download with `SaveTo` is not lost, nor the window stopped, when another program
  holds its file on Windows.** An antivirus opens a file as it is closed, and one that
  took more than a second ended a complete download with *permission denied* and left
  a `.part` behind; meanwhile the window did not answer. It waits up to ten seconds
  now, with the program running, and `Stop` ends the wait.
- **`Socket` and `Network.Reach` connect at once on Windows, and to this machine
  directly.** The first connection of a program waited 2 to 3 s for a search of a
  proxy, so a short `Timeout` failed; and with a proxy in the environment
  (`ALL_PROXY`), one to `127.0.0.1` went through it, on every platform.
- **An `import` takes this platform's file, as `sources` does.** `import { X } from
  "./Foo.js"` loads `Foo.windows.js` on Windows when it is there; it loaded the plain
  file. Importing another platform's file by its name is an error, and so is a
  platform's file that imports the plain one it stands for. `bintana check` says all
  three.
- **`Dark` answers the ground, not the state of the control.** A disabled `Button`,
  `Label` or `TextBox`, and one in a window that is not the active one, answered
  `true` on a light desktop. `Painter.Dark` is the same answer.
- **`Session.Ask` and `ReadLine` keep to their `Timeout` on Windows**, and a raised
  token or a task's `Stop` ends them at once: they waited for the program to end by
  itself.
- **The `.sha256` beside the Windows zip is that zip's.** In 0.4.2 and 0.5.0 it was
  of an earlier archive, and `sha256sum -c` refused a good download.
- **A clip played just after stopping another starts on a machine with one
  processor.** `Video` and `AudioPlayer` could stay with `Playing` true, no picture and
  `Position` 0.
- **`examples/editor` chooses its spelling language and turns grammar checking
  on and off.** View › Spell language lists `Spell.Languages()` and sets
  `Spell.Language`; View › Grammar check drives `GrammarCheck` (disabled for a
  dictionary-only language), while Spell check keeps working separately. Both
  switches and the language are remembered, and the selftest checks them.

## 0.5.0 — 2026-12-26

[Compare with 0.4.2](https://github.com/getbintana/bintana/compare/v0.4.2...v0.5.0)

The first fifteen minutes, walked through on a fresh project -- new project,
three controls, a handler, a run -- and what got in the way.

### Runtime and libraries

- **The engine is quickjs-ng v0.19.0.** A string that had been a property name no
  longer hides the key made by appending to it, several uses of freed memory in
  modules, generators, `Map` and `Set` are gone, and some of the engine's own
  error messages are worded differently.
- **The debugger reads a control by its bare name everywhere the code does**: at a
  breakpoint on a handler's first line, and in a function inside a handler, where
  `Lbl.Text` was *Lbl is not defined*. `this` in a generator shows what it is.
- **`++Btn`, `(Btn) = x`, `[Btn] = x` and `for ([Btn] of x)` are refused**, as
  `Btn = x` already was: each replaced the form's control and said nothing.
  `this.Btn = x` is how to do it on purpose. `delete this.rows[Btn]`, which was
  refused, is not.
- **A control in a method's parameter default is read off `this`**, without
  writing `this.`: `f(x = Lbl.Text)` and an arrow in the default work, while a
  plain function there has no form scope (the `<form>` local is bound in the
  body). It used to fail with `ReferenceError: <form> is not defined`.
- **`Source.Symbols` marks a destructuring parameter optional only when it has a
  default**, as it does the others, and has the parameter of `x => ...`.
- **A certificate a `Socket` accepted with its own `Tls` is no longer good for
  the rest of the program.** After a `Tls: { Cert }` or `{ Ca }`, a socket with
  `Tls: true` and a bare `Http.Client()` reached that server too.
- **Taking `Tls` away from an `Http.Client`, or changing it, takes effect on the
  next request**, which reused the connection the old one had accepted.
- **A `Cookie` written in `Headers` is dropped by a redirect to another host or
  port, or from `https` to `http`**, as `Authorization` already was. A program
  that counted on it asks with `FollowRedirects: false` and follows by itself.
- **`Console.ReadAll` and `ReadLine` read a pipe's bytes as they are on
  Windows.** `ReadAll` turned CR LF into LF, and a 0x1A byte ended the input.
- **A focus or pointer event that rebuilds a table no longer hangs or kills the
  program**: `LostFocus`, `GotFocus`, `MouseEnter`, `MouseLeave`, `Hover`,
  `DragEnter` and `DragLeave`. A
  search box that filled the table as it was left did it, and so did a button's
  `MouseLeave`. The focus's two are still raised by the time `SetFocus` returns,
  and before the `Select` that follows.
- **`ServerSocket.Timeout`**: a client has 30 seconds for its TLS handshake, or
  what you say, and `0` is forever as it was. One that connected and said nothing
  held its connection for good.
- **A program that was busy when a `Timeout` passed no longer loses a connection
  already made.** `Socket.Connect` failed with `Timeout`, and `Network.Reach`
  said a host that answers does not.
- **An `Http` `Timeout` waits half a second, not a tenth, for what already
  arrived** before it cancels a download whose loop was held past the deadline;
  a loaded Windows runner's I/O completion outlasted the shorter grace and cut
  blocks that were already waiting. The silence contract is unchanged.
- **A `Socket` that only writes stays connected.** With no `OnData` and no `OnLine`
  it could be collected while open, and its `OnClosed` never came.
- **`Spell.Grammar(text)` checks the sentences, not only the words**: agreement,
  tense and punctuation, with a message and corrections for each. `Skip` tells it
  which parts are a formula or code, and the sentence is still read across them;
  `Scan` takes it too. `GrammarCheck` on both editors underlines it in blue.
- **`Spell` works in a console program and in a `Task`**, and `Languages` says
  which languages have `Grammar`. A region needs no dictionary of its own:
  `es_MX` is checked with `es`, and `es` alone is a language now.
- **`Spell` needs liblanguage 0.6 instead of libspelling** when the runtime is
  built, and a language is a file with words and grammar or a Hunspell
  dictionary ([installing](docs/installing.md#the-optional-dependencies)). A
  language takes about 20 MB, and its grammar is loaded by the first check that
  asks for it: 60 MB more for Spanish and 160 for English. The words added to Enchant's dictionaries are
  taken over the first time, and the personal dictionary is one for every
  language.
- **The Linux tarball carries liblanguage 0.6.0 and the Spanish pack**, so
  `Spell`, `Editor.SpellCheck` and `Editor.GrammarCheck` work out of the box
  in Spanish without a separate build. Other packs from liblanguage's releases
  go in `liblanguage/` under the user's data directory and need no rebuild.
  The Windows zip and setup do not bundle it yet: liblanguage 0.6.0's release
  tag has no Windows port, so Spell there still needs a build with it.
- **`Stop`, a new `Uri` or a `Delete` while a clip is still starting no longer
  freezes the program**, and a `Play` after it no longer aborts it.
- **`Csv.Parse` and `File.LoadCsv` read a file two to five times faster**: 50 000
  rows of three columns in 60 ms, where they took 250. The rows are the same.
- **Sorting with `Locale.Compare` is up to ten times faster**: a thousand names in
  under 2 ms, where they took 10, and 50 000 in about half the time. No program
  has to change. `COLLATE LOCALE` is ordered by the same function, and a few
  pairs that end in punctuation after a Chinese character and a digit change
  places in both.
- **Long lists fill in a fraction of a second.** `ListBox.Items` with 20 000 rows
  took 18.7 s and takes 0.3; a `TreeView` filled again with 8000 nodes, up to
  37 s and now 0.02; `TableView.SetCell` down a column of 20 000, 2.8 s and now
  0.01. So do `TreeView.Clear`, `SetText` and `SetIcon`, a filtered
  `TableView.Selection`, and a `DataGrid` being edited.
- **Writing a cell or a node's text no longer opens a node the reader closed**,
  in a `TreeView` or a tree `TableView`.
- **`TableView.Filter` is asked again only about the row `SetCell` wrote**, and
  not at all by `RemoveRow`. A filter that looks at anything but its row needs
  `Refilter()`, as it always said.
- **`Close()` inside `Form_Open` closes the form**, which is never on screen. It
  did nothing, and the form opened.
- **`File.Save` and `File.SaveBytes` write through a symbolic link** and leave it.
  They replaced it with a file, and what it pointed at kept the old text.
- **`Directory.Copy` refuses a folder inside the one it copies.**
- **A `Task` starts in a third of the time**: an empty one took 11.5 ms and takes
  3.6. The runtime's own JavaScript is compiled when Bintana is built and not by
  each one, which also takes a few milliseconds off every program's start.
- **A `Timeout` or a `Stop` while a `Task` is still loading says so**, and not
  `interrupted`.
- **`Task.Stop` ends a task already cancelled**, and a second `Stop` can bring the
  end closer.
- **`Socket`**: turning `Line` off in `OnLine` hands the rest of the packet to
  `OnData`, and connecting again from `OnError` stays connected. A `ServerSocket`
  out of descriptors says so once and tries again, rather than holding the loop.
- **`Exec.Wait` ends at its `Timeout`** though a grandchild that left the group
  holds the output.
- **`ComboBox.Items = [...]` drops the old keys**, and the first row's `Select`
  reads its `Key`.
- **`SpinBox` and `Slider`: a `Min` above `Max` takes it along**, and the other way
  round; it was ignored. A `Slider`'s `Value` has the decimals its `Step` needs.
- **`Activate` on a `ListBox` or `RowList` whose `Select` empties it** answers
  `false`; it used a freed row.
- **`Xlsx.Read` gives a length of time (`[h]:mm`) as its hours**, `36:00`, and not
  a date in 1899.
- **`Markdown` closes a fence with as many backticks as opened it**, or more.
- **`Http.Server.Allow` holds for a server that only has a `WebSocket`
  handler.** The list was read by the `Request` handler's road alone, so with no
  `Request` any peer was let in. **If you rely on `Allow` for WebSocket, update.**
- **Crashes fixed**: a `ServerSocket` that only writes to its clients, at the
  next collection; a `TableView` cleared from its own `Select` when it is a tree
  or on demand; a `WebSocket` handler that stops or drops its server.
- **An open `UdpSocket`, `WebSocket` or `SerialPort` is not collected** when the
  program holds no reference to it, as the reference always said.
- **`Exec.Run` reads on past a line that is not UTF-8**, with U+FFFD in it. It
  took one for the end of the output.
- **A `Task` that reports faster than `Progress` runs no longer freezes the
  window**: the reports arrive in slices, in order, all before `Done`.
- **`Exec.Open`: a program kept and asked a line at a time, in place.**
  `const s = Exec.Open(["bc", "-q"]); s.Ask("2^64")` writes the line and
  answers the line the program prints, blocking the caller and nothing else
  -- in the window and **in a `Task`**, where `Exec.Run`'s callbacks are
  refused. For a program asked many questions in a row (a computer-algebra
  server, a language server): one process instead of one per question, ~0.5
  ms a question instead of a program's start. Also `Write`, `ReadLine`,
  `CloseInput`, `Close()` (its exit code), `Kill()`, `Running`, `ExitCode`,
  `ProcessId` and `TimedOut`. `Timeout` is each call's deadline (30 s unless
  set, `0` waits forever, and `Ask(text, { Timeout })` its own); **a call that
  does not end in time, is cancelled or is stopped with its task ends the
  program**, since its late answer would be read as the next question's.
  stderr is not read. A session dropped with its program running ends it.
- **`Exec.Wait` no longer sleeps between events.**  It waited in turns of a
  millisecond, and a child's run is several events (its output, its end, the
  pipes' EOF): `/bin/true` took 5 ms, most of it asleep.  On Linux and macOS
  the wait now blocks until something happens, and a timeout source wakes it
  at the deadline: `/bin/true` takes 1.7 ms, and a program run once per call
  (a computer-algebra server) saves 5 ms a call.  Windows keeps the old loop,
  where a source attached late was not woken by its deadline.
- **`BigFloat`: floating point at the bits asked for, rounded the way asked
  for.** `new BigFloat("0.1", 256)`, then `Add`, `Sub`, `Mul`, `Div`, `Pow`,
  `Sqrt`, `Exp`, `Log`, the trigonometric functions and their inverses,
  `BigFloat.Pi` -- each one **correctly rounded**, in `"Even"` (the default),
  `"Away"`, `"Zero"`, `"Up"` or `"Down"`, the names `Decimal` uses. `Down` and
  `Up` are the two ends of an interval that holds the exact answer, which is
  what a calculation needs to know its digits are right: `1 - cos(1e-8)` is
  `5e-17` here and `0` in a double. A value is 128 bits unless asked (up to
  65536), reads a number exactly and a text at its bits, and writes itself with
  `ToText([digits], [how])` and `ToNumber([how])`. **No operators**: `x + 1`
  throws rather than joining texts; the operations are methods. A value works
  in a `Task` but does not cross one -- its text does. The arithmetic is
  Bellard's libbf (MIT, `vendor/libbf`), which QuickJS carried until 2025.
- **A `Flow` no longer scrolls itself.** It is the wrapping and nothing else,
  so a page that needs a scroll puts a `Scroller` around it -- one for the
  page, not one per section. The IDE's palette and the factory's gallery are
  wrapped that way; the forms that only need the wrap are lighter for it.
- **A `Flow` inside an `Expander` or `Frame` sizes it to the height it wraps
  into at the width it is given**, and follows when that width changes or the
  caption folds. The slot measures a height-for-width child at its allocated
  width, as GTK's own boxes do; there is no `Bounds()` pass or caption constant.
- **`Split.Moved(position)` reports the divider moving** as the person drags it
  or `Position` is assigned, with the new position in pixels from the start of
  the axis; the last one after a drag is where it was left.
- **A workbook can be read.** `Xlsx.Read(path)`, `Xlsx.ReadSheet(path, which)` and
  `Xlsx.Sheets(path)` are the other half of the library that wrote `.xlsx`: every
  sheet in the workbook's order, **a cell as the value the file holds** -- text as a
  string, a number as a number (`1234.50` is the double `1234.5`), a boolean as
  `true`/`false`, a date serial as `YYYY-MM-DD` or with its time, an error its own
  text -- and `Merges`, `HiddenRows`, `HiddenColumns` and `Formulas` beside the
  cells. `MaxRows`/`MaxColumns` are a viewer's ceiling (`Truncated` says there was
  more) and `FillMerges` copies a range's value across it; a trailing `Cancellable`
  stops a read between rows, so the `Task` of a viewer ends a sheet nobody is
  waiting for. An `.xls`, a password-protected workbook and a Word document are
  named as OLE containers, with what reopens them, by the reader -- **the
  identification is the workbook's and not `Zip`'s**. Reading is synchronous --
  seconds for a big sheet -- and a worker reaches it with `import { Xlsx } from
  "xlsx"`. `examples/sheets` is now a `Task` over the library instead of a second
  reader, and `tests/xlsx` holds the reader to a workbook built by hand (shared
  strings, a sheet whose file name is not its position, absent rows, the 1904
  epoch, date formats, a merge, a hidden row) and to a workbook `soffice` produced,
  as well as to the round trip.
- **A drawing can stay a `Bitmap`.** `Drawing.ToBitmap(width, height, draw)`
  and `DrawingArea.ToBitmap([width], [height])` are `ToPng` without the PNG:
  the same frame, kept as a `Bitmap` value, so a cached figure or a thumbnail
  is drawn again without encoding and decoding it. The cairo ARGB32 is
  unpremultiplied into the pixbuf; the same refusals as `ToPng`, no display
  needed.
- **What the documentation promised is now the surface.** `Timer.Delay` and
  `Tick`, and every part's `Name`, are accessors rather than fields set in a
  constructor, so completion and `api.json` see them (`Delay` refuses a
  negative or non-number); `Logger.Handler` is a real member, `null` until
  assigned. `api.json` has a `Parts` section: what a `.form` can declare beside
  its controls, by the name it writes (`Connection`, `Model`, `Timer`…), with
  the class that answers, its properties, events and members.
- **`Application` is one object in every host.** A `main` project and a
  `Task`'s thread had no `Inhibit`, `HasIcon`, `Icons`, `Theme`,
  `DecorationLayout`, `IconFolders` or `OnSecondInstance`; they answer what no
  display means now (`Inhibit` is `{ Active: false }`, as documented), with
  their arguments checked as in a window. `HasIcon(3)` and
  `OnSecondInstance = 5` are refused in the graphical host too.
- **A `main` that calls a graphical global is told what it needs.** `Dialog`,
  `Screen`, `Clipboard`, `Printer`, `Tray`, `Notification`, `Popover`, `Probe`,
  `Media`, `AudioPlayer`, `Video`, `PdfDocument` and the drawing globals are
  still names in the console host -- `bintana check` must not call them
  undeclared -- but their members now refuse with "needs a display -- run it
  with bintana-gui" (or GStreamer, poppler, the drawing module) instead of
  `TypeError: not a function`.
- **The console host, the graphical host and a `Task` worker install the
  console globals from one list.** A worker now has the real `Key`; `Keyring`,
  `Desktop`, `Network`, `Message`, `Dialog`, `Screen` and `Clipboard` there are
  names whose verbs refuse with "report it and let the main thread do it"
  instead of `ReferenceError`s, and `tests/headless/projects/globals` prints
  what a task sees in both hosts.
- **A `Task` can have a library's native half.** A plugin that declares
  `BTA_PLUGIN_WORKER_SAFE` -- one line, its author's promise that its C runs
  on several threads -- is initialised again in every task, in the task's
  context and on its thread, so a task uses the library as the window does
  (`bintana-qalculate` makes the promise). A plugin without the line, any
  built before it existed, is absent from a task, as before; the plugin ABI
  did not change. `Runtime.Worker` is `true` in a task and `false` elsewhere,
  so a library can say *not in a task* rather than *not built*.
- **A drawing can be typed into.** `DrawingArea.InputMethod = true` puts the
  desktop's input method in front of its keys: a dead key and its letter, a
  compose sequence or an input method's answer arrive as one
  `TextInput(text)`, and what is still being composed as `Preedit(text,
  cursor)`; `SetCaret(x, y, width, height)` says where the candidate window
  goes. A key that becomes text is then not a `KeyPress` (Return, BackSpace,
  the arrows and Ctrl shortcuts still are). Off by default.
- **`Text.Caret(text, index, [font], [options])`** answers where a caret is
  drawn before a character -- on an empty line and at the end of the text
  too, where `Bounds` has no rectangle to give -- as `{ X, Y, Height }`.
- **A `TextEditor` aligns its lines.** `Alignment` takes `Left`, `Center` or
  `Right` -- the words a `Label`, a `TextBox` and `Painter.Text`'s `Align` use
  -- and applies to every line, wrapped ones included, so a paragraph drawn
  centred on a page is edited in place centred. A `SourceEditor` has none.
- **A control can answer its own PNG, and the form finds it by name.**
  `Widget.Capture()` renders the control at the content box GTK allocated and
  answers `Bytes`, so a test or a tool needs no screenshot, crop coordinates or
  desktop: it refuses a control that is hidden or not yet laid out.
  `Form.Control(name)` walks the containment tree and answers that control, or
  `null` -- the one line a probe needs: `this.Control("Rows").Capture()`.
- **A list has headers, and rows can be made equal.** `ListBox.Header(index,
  text, [style])` and `RowList.Header(...)` put a band above a row using GTK's
  own header -- across the list, not selectable, outside `Count` -- and
  `Homogeneous` makes every row as tall as the tallest. The IDE's property grid
  uses both: its group titles are no longer rows with a hand-tuned padding, and
  the filter moves each header to the first row still shown.
- **What the language does not have says what to write instead**: `Promise`,
  `console`, `fetch`, `atob`/`btoa`, `performance`, `require`, `process`,
  `window`, `document`, `localStorage`, the typed arrays and more have rows in
  `Runtime.Replacements`, so the `ReferenceError` and `bintana check` name
  the replacement -- `check` also for a call through one (`console.log`).
- `HasIcon` answers a boolean, `Text.Measure` declares the `Lines` it answers,
  `Dump()` is described as the text it answers, and 59 methods that answer
  something declare what (`Csv.Parse`, `Dictionary.Keys`, `Regex.Match`…).
- `Console.IsTerminal` is `Console.OutputIsTerminal`, beside
  `InputIsTerminal` and `ErrorIsTerminal`.
- **`Desktop.OpenFile` with no session bus goes to GIO directly**, as
  `OpenUri` already did: GTK 4.14's launcher crashes looking for the portal
  there. And the suite no longer opens its own source in the developer's
  editor: the launch is a test of its own, in a child with no bus.
- **`toLocaleString`, `toLocaleDateString` and `toLocaleTimeString` are
  refused**, as `localeCompare` is, and the message names `Locale.Number` or
  `Locale.Date`. With no `Intl` they wrote the engine's format whatever the
  desktop -- `1234.5` with no grouping, `12/31/1969`, `09:00:00 PM` on a
  Spanish one -- and their `timeZone` option answered local time in silence.
  A plain object's `toLocaleString`, which answered `[object Object]`, is
  refused too.
- **`==` and `!=` are `===` and `!==`**: they no longer convert before
  comparing, so `0 == ""`, `1 == "1"` and `new Decimal("1") == 1` are false.
  **So is `null == undefined`**: `x == null` no longer catches `undefined`;
  ask `x === null || x === undefined`.
- **`for...in` over a plain object recites only what was put in it, now for
  certain.** `Object.prototype` is closed to new names before a project runs,
  so `Object.prototype.x = 1` throws instead of adding `x` to every loop in the
  program; `Application.ProtectPrototype()`, which did that on request, is
  gone. And `{ __proto__: p }`, which gave a literal a prototype of the
  program's choosing, is a syntax error, as is `obj.__proto__`. `JSON.parse`
  and a computed `["__proto__"]` key still make an ordinary key.
- **`using` is a syntax error**, and `DisposableStack`, `AsyncDisposableStack`
  and `SuppressedError` are gone: nothing the runtime hands out was
  disposable, so `using r = port` failed at run time. Close a resource with
  its `Close()`.
- **`isNaN`, `isFinite`, `parseInt` and `parseFloat` are gone as globals**;
  their rows name `Number.isNaN` and the rest. The global `isNaN("x")` and
  `isFinite(" ")` converted text first and answered `true`; the `Number`
  versions answer about the value. (`Number.parseInt` is the same function
  the global was, so that pair is one spelling, not a stricter answer.)
- **Renamed, so the name says what it answers** (the old names are gone, and
  each says the new one when it is used):
  - `File.BaseName` is `Path.Stem` (`/a/c.js` → `c`): a base name is the name
    *with* its extension everywhere else. `File.Directory` is `Path.Parent`,
    which no longer reads as the `Directory` global.
  - `Locale.Matches` is `Locale.Contains`: it answers whether the text
    contains every word typed, folded, beside a `Regex.Matches` that answers a
    list.
  - `Task.Max([limit])` is the property `Task.Limit` (`Task.Limit = 4`): it
    read with no argument and wrote with one.
  - Whether a resource is open is `IsOpen` everywhere: `Connection`,
    `OdbcConnection`, `PdfDocument` and `Key` called it `Open` (beside `Open()`
    methods elsewhere) and `WebSocket` called it `Opened`. `SerialPort` already
    said `IsOpen`.
  - `ColumnSpan` is `GridColumnSpan`, beside `GridRowSpan`; a `.form` that
    still says `ColumnSpan` fails to load naming the new one, and
    `bintana check` says so first.
  - `Decimal.Number()` is `Decimal.ToNumber()`: a conversion is `To…`, as
    `Bytes.ToText()` is.
  - `Dialog.SelectFolder` is `Dialog.OpenFolder`, beside `OpenFile`,
    `OpenFiles` and `SaveFile`: the four choosers as the desktop names them.
  - `Desktop.Entries.Exec(argv)` is `Desktop.Entries.ExecLine(argv)`: it
    builds the line after `Exec=` and runs nothing, beside an `Exec` that does.
- **`Path` is the arithmetic on a path, out of `File`.** `Join`, `Name`,
  `Parent`, `Stem`, `Extension`, `Absolute`, `Relative`, `Within`,
  `IsAbsolute` and `IsExtension` ask nothing of the disk, and are
  `Path.Join(a, b)` and the rest now — the `File`, `Directory` and `Path` that
  .NET has in `System.IO`. `File` keeps what reads, writes or asks the disk.
  `File.Join(a, b)` and the other nine refuse naming the `Path` member.
- **`Application` is the program; `Runtime` and `Source` are not.** What the
  runtime answers about itself is `Runtime`: `Runtime.Version` (was
  `Application.RuntimeVersion`), `Globals()`, `Parts()`, `Replacements()`,
  `Libraries()`, `LibraryPath()` and `Uses()`. What the compiler answers about
  a text is `Source`: `Source.Check` (was `Application.CheckSource`),
  `Symbols`, `FreeNames` and `FormUses`. `Application` keeps the program's
  identity, folders, arguments, forms, errors and desktop -- `Version` beside
  `Runtime.Version` is no longer a pair to tell apart by reading. Each old
  name refuses naming the new one, a read of `Application.RuntimeVersion`
  included.
- **The IDE completes the keys of an options object, and `bintana check`
  names a misspelt one.** Every verb that takes `options` declares its keys
  with an `@options` line beside it (C) or in its JSDoc, published as the
  member's `Options` in `Widget.Members` and `api.json`, and as `Options` in
  `Source.Symbols`. Inside the `{ }` written where a call's `options` go, the
  completion offers the keys not yet written; `bintana check` says
  `Exec.Wait has no option Timout: did you mean Timeout?`. `tests/api.sh`
  fails on a member whose signature takes options and declares none.
- **Every verb refuses a key its options do not have.** `Csv.Parse({ Separatr:
  "," })`, a dialog's unknown option and a `TableView.Add` node used to run on
  with the key nobody read; now the runtime holds them to the very `@options`
  list the completion offers and `bintana check` flags -- in check's own
  sentence, so `{ Recursiv: true }` says `did you mean Recursive?` instead of
  listing one folder. The verbs that already had a sentence of their own keep
  it.
- **A match's groups have one door: `Group(n)` or `Group("name")`.** The
  `Groups` array beside it answered the numbered ones too, and the tree used
  both by who wrote the line; reading `Groups` now says to use `Group`, and
  `GroupCount` says how many there are (the whole match included).
- **`var` is refused**, a `SyntaxError` at the word: `let`, or `const` for a
  name that does not change. Nothing in this tree used it; function scope,
  hoisting and a second declaration of one name were all it added (fork
  patch 28, under the same switch as `==`, `__proto__` and `using`).
- **`Dictionary.Get(bag, key)`**, the reading half of `Has`: the value the bag
  itself holds, or `undefined` -- never what every object inherits, as
  `bag["constructor"]` is. For a key that comes from outside the program, on
  any bag, whatever made it.
- **A regular expression literal is a pattern for `Regex`, and runs nothing on
  its own.** `new Regex(/\d+\.\d+/i)` takes a literal -- no backslash doubled,
  `i`/`m`/`s`/`u` as the options -- and `new Regex(text)` stays for a pattern
  built at run time. The literal's `.test` and `.exec`, and `replace`, `split`,
  `match`, `matchAll` and `search` of a string given one, throw naming the
  `Regex` call (`/x/.test(text) is not part of this language: use
  new Regex(/x/).IsMatch(text)`), and `bintana check` marks them where they are.
  One contract instead of two: no `lastIndex`, groups as `m.Groups[1]`, and
  `Replace` replacing every match unless given a count -- a `replace` without
  `/g` did one, which is `Replace(s, y, 1)`. `new Regex(/x/)` used to read the
  literal as the text `"/x/"` and match nothing, and `new Regex(undefined)`
  searched for `"undefined"`; both are refused now. A compiled pattern is kept
  and shared, so a `new Regex(/x/)` inside a loop compiles once.
- **`Exec(argv, …)` is `Exec.Run(argv, …)`**, beside `Exec.Wait` — the
  `Run` and `Wait` that `Privilege` already has. `Exec` was the one global a
  program called, and its signature was published nowhere: completion offered
  `Exec.` and nothing but `Wait`. `Exec` is an object now, a call of it says
  `Exec(...) is not part of this language: use Exec.Run(…)`, and
  `bintana check` marks the call (its row is `Exec()` in
  `Runtime.Replacements()`) and leaves `Exec.Wait` alone.
- **Percent-encoding is `Uri.Encode(text)` and `Uri.Decode(text)`.**
  `encodeURIComponent` and `decodeURIComponent` are gone, with `encodeURI` and
  `decodeURI` (an address is built from parts, each encoded), and each names
  `Uri` when it is used. `Uri` refuses anything but text or a number, and
  `Decode` names the text whose escape is broken.
- **The options come before the callback, everywhere.** `Network.Probe` and
  `Network.Reach` took them after (`Reach(host, port, callback, { Timeout })`);
  they are `Probe([options], callback)` and
  `Reach(host, port, [options], callback)` now, and the old order is refused
  saying which comes first. `Dialog.Color` and `Dialog.Font` took what they
  open on as a second argument; they are `(title, [options], callback)` like
  every dialog, with `{ Current }`.
- **Signatures say what is optional and call a callback `callback`.** An
  optional `options` of a verb written in JavaScript showed as required
  (`File.LoadCsv(path, options)`); it is `[options]` now, and `[opts]`,
  `cb` and `then` became `[options]` and `callback` throughout `api.json` and
  completion.

  **A renamed property is refused under its old name** rather than read as
  `undefined`: `db.Open` throws *Connection.Open is not part of this language:
  use Connection.IsOpen*, where `if (db.Open)` used to be false for ever.
- **Plain objects no longer carry `hasOwnProperty`, `isPrototypeOf` or
  `propertyIsEnumerable`**: `Dictionary.Has(bag, key)` and `instanceof` are
  the words, and an uncaught call names them. `Array.fromAsync` has a row too.
- **A program may use any name**: the runtime's own helpers are no longer
  names of the program. A project that declared `function regexFlags` broke
  every `Regex`, one with `function csvDetect` made `Csv.Parse` stop
  splitting columns, one with `const GLOBAL` did not load ("redeclaration of
  'GLOBAL'"), and a project of tests with its own `function runTests`
  replaced the test runner -- some fifty helpers were exposed that way, and
  completion offered them. `hasOwn` is one of them: use `Dictionary.Has(bag,
  key)`.
- **`Widget.Members` takes a class as well as a name**, for a class no
  global holds: `Widget.Members(FormPart.New("Model").constructor)`.
- **`Locale.Size(bytes)` and `Locale.Duration(seconds)`**: `"1,5 MB"` and
  `"1:02:03"`, with this desktop's decimal mark. `Size` counts in 1000s as
  file managers do (`{ Binary: true }` for `KiB`, `{ Decimals: n }`);
  `Duration` shows hours only when there are some, and `{ Hundredths: true }`
  reads like a stopwatch (`"4:05,27"`). Nine examples had written their own,
  and one wrote `1.5 MB` in a Spanish window; they use these now.
- **`Regex.IsMatchAt(text, index)`**: whether a match starts exactly at
  `index`, without copying the text -- the question a scanner asks beside a
  name, which before meant `^` on `text.slice(index)`, a copy and a scan per
  question. What must come before a place is a lookbehind, `(?<=\bof )`.
  `bintana check` asks it that way now.
- **A control's appearance is its own stylesheet**, so changing one
  control's `Background`, `Foreground`, `Font`, `Padding`, `Radius`,
  `Shadow` or `Border` no longer reloads every styled control's on the
  display, and a closed form's styles go with it rather than when the
  collector gets to them. A program that opens and closes many styled forms
  stops slowing down as it goes: the IDE's designer opens a form in 110 ms
  where it had reached 1.3 s, and `tests/ide` takes 195 s instead of 688.
- **The suite runs every project on a session bus of its own**, with no
  service to activate, so nothing it does can reach the developer's desktop
  through a portal, a launcher or a notification -- whether or not the test
  remembered to isolate itself. `tests/run.sh` needs `dbus-run-session` now
  (the `dbus-daemon` package).
- **`bintana check` names a method read as a property** on a global:
  `Printer.Names.length`, `Screen.Monitors[0]`, `for (… of
  Runtime.Globals)` -- "is a method: write Printer.Names()". The call,
  the method handed on and a property are left alone.
- **`Http.Server.Stop` waits for its own server's traffic only.** It
  defers while one of its handlers runs or one of its late answers is still
  going out -- and it used to count every server's, so a server stopped while
  another one handled a request or streamed a held answer stayed `Running`,
  its port or socket held until somebody else's client finished.
- **Seven members renamed, one verb one name** (the 2026-12-01 audit):
  `Text.Escape` is `Text.EscapeMarkup` (`escape` is a URL encoding);
  `Text.Size` is `Text.Measure`; `Csv.Format` is `Csv.Stringify`, like
  `JSON.stringify` and `Xml.Stringify`; `Csv.Load`/`Csv.Save` are
  `File.LoadCsv`/`File.SaveCsv`, beside `LoadJson` and `LoadXml`; `File.Open`
  is `Desktop.OpenFile`, beside `OpenUri` -- it never read the file;
  `Desktop.Shortcut.Write`/`Remove` are `Install`/`Uninstall`, like
  `Desktop.Entries`; and a toast is made an error with `AsError()`, not
  `Error()`. **The old names are gone**, and each has a row in
  `Runtime.Replacements`: `bintana check` names the new spelling where the
  old one is written, and an uncaught `Text has no function Escape` says
  `use Text.EscapeMarkup(text)`. `Object.keys` and its kin get the same
  sentence at run time now.
- **`BTA_VERSION` is `Runtime.Version`**, beside the project's
  `Application.Version`; the global is gone and its `ReferenceError` names the
  member.
- **`Connection.Tables()` is a method** (SQLite and ODBC), as the
  `Connection` part's already was: it asks the database every time. So are
  `PdfDocument.Signatures()`, which verifies the bytes and the certificates at
  every call, and `Printer.Names()` and `Printer.Default()`, which ask the
  print system and wait. Code that read them as properties now holds a
  function: `doc.Signatures.length` is `undefined`. The rule -- a property is
  state the object holds, a method asks -- is in `docs/extending.md`.
- **`print` is gone: a line of output is `Console.WriteLine`.** `print` was
  the runtime's first line writer, a bare global from before there was a
  `Console` to put it in. A program that still calls it stops with
  `ReferenceError: print is not defined: use Console.WriteLine(...values)`, and
  `bintana check` warns with the same sentence. Inside a `Task`, `Console` has
  its writing half (`WriteLine`, `Write`, `Error`, `Style` and the facts); the
  examples, the IDE's templates, the tools and the suite are moved over.
- **`Console`: the terminal the program was started from.** `ReadLine`,
  `ReadAll` and `ReadSecret` read stdin -- nothing in the runtime could before
  -- `Write` is stdout with no newline, `Error` a line on stderr with no level
  or prefix, `Status` a progress line on stderr rewritten in place and drawn
  only on a terminal, `Style` colour that never lands in a file, and
  `OutputIsTerminal`, `InputIsTerminal`, `ErrorIsTerminal`, `Width` and `Colors` say
  what the streams are connected to. `print` stays the program's output and
  `Logger` its diagnosis; both keep a status line under what they write.
- **`AskText.Prompt(…, { Password: true })`** (`lib/dialog`) hides what is
  typed and answers it as typed: a password is not trimmed, since a space is
  part of it.
- **`Modified` is already true inside the `Change` an edit raises**, on
  `TextEditor` and `SourceEditor`. It read false on every keystroke there, so a
  title's asterisk or a Save command drawn in `Change` was one edit late.
- **`Http.Server` and `WebSocket` grew the server half.** An unanswered
  `Upgrade: websocket` is handed to the `WebSocket` handler, while an answer
  still refuses it, so a page and a live channel share one port. The
  server-side socket carries the handshake's `Headers`, `Query` and `Origin`,
  and `WebSocketOrigin`/`WebSocketProtocols`/`WebSocketKeepalive` shape it.
  `Allow` takes CIDR blocks; `Tls` takes `ClientCA`/`RequireClientCert` and the
  client presents `ClientCert`; `SocketPath` listens on a Unix socket,
  clearing one a crash left behind, and `Http.Client({ SocketPath })` speaks
  to it (or to Docker's). A refused upgrade reaches the client as
  `Kind: "Handshake"` with the `Status` answered. `examples/dash` is the
  one-port dashboard, and `tests/headless.sh` runs its self-test.
- **`Directory.DeleteTree` and `Directory.Delete(path, true)` no longer follow
  a symbolic link.** They walked into a link to a folder, so a tree holding a
  link to somewhere else emptied that folder too, and a link to its own parent
  recursed until the path was too long. A link is now deleted and what it
  points at stays, as with `rm -rf`.
- **`Directory.Copy` copies a symbolic link inside the tree as a link**, as
  `cp -R` does. It used to follow them: a link to a folder became a copy of
  it, a link to a file a copy of the file, and a link to the tree's own
  folder copied the tree inside itself forty levels deep without an error.
  The folder named as `from` may itself be a link and is followed.
  `Directory.Copy(from, to, { FollowLinks: true })` copies what the links
  point at instead, and refuses one that leads back into the copy;
  `lib/package` uses it, so a package still carries a shared folder a project
  reaches through a link.
- **`ServerSocket` clears a Unix socket a crash left behind**, as
  `Http.Server` does, instead of refusing every `Listen` after the crash; a
  live server's socket and a file that is not a socket are still refused.
  `Socket` and `ServerSocket` refuse a `Path` longer than a Unix socket can
  name (107 bytes on Linux), which GLib used to cut silently.
- **GStreamer is a runtime part, and a console program has `Media`.** Neither
  `bintana` nor `bintana-gui` links GStreamer any more: `bintana-media` and
  `bintana-gui-media` do, installed beside `bintana-drawing`. A `main` now has
  `Media.Element`, `Media.Devices` and `AudioPlayer` -- it used to get an empty
  object -- loaded the first time it touches them, so one that never does never
  maps GStreamer. **`examples/convert`** is the shape of `ffmpeg -i in.flac
  out.mp3`: anything GStreamer reads in, `.mp3`, `.ogg`, `.opus`, `.flac`,
  `.wav` or `.m4a` out, tags kept. An installation without the parts still
  runs: `Video`, `AudioPlayer` and `Media` exist, a form with a `Video` loads,
  `Available` is false and playing says the part is not installed -- which is
  what lets an application that plays nothing be packaged without GStreamer
  and its plugins (the packaging step does not do that yet). One loader,
  `BtaPart`, serves drawing and media, and is how the next optional engine
  moves out of the hosts (`docs/extending.md`).
- **`Transcode` writes video and thumbnails.** `.webm` (VP8 and Opus),
  `.mkv` and `.mp4` (H.264, where the machine has an encoder) besides the
  sound formats, and `.png` or `.jpg` -- one picture, the frame at `At`
  seconds, exactly. `Width` scales with the shape kept, `VideoBitrate` sets
  the picture's. `examples/convert` takes `-ss`, `-w` and `-b:v`, as ffmpeg
  does.
- **The bus says `tag`, and an `Element` says `Duration` and `Position`.**
  `Bus.On("tag", (name, tags, scope) => ...)` gives the tags a pipeline
  finds, in `Probe.Media`'s shape; `Duration` and `Position` are seconds
  asked of the graph now (`-1` while it cannot say) -- a progress bar and a
  title for a pipeline of a program's own.
- **`Element.Seek(seconds)`**, exact and flushing, for a pipeline that is
  Paused or Playing -- what a thumbnail is made with. **A pipeline asked to be
  Paused keeps a `main` running until it has prerolled** (its `async-done`):
  a console program that paused to seek used to end right there, leaving an
  empty file.
- **`Probe.Media(path)`: what an audio or video file is, with nothing
  decoded.** Its length, whether it seeks, its bitrate and container, its
  title, artist and album, one row per sound stream (`Codec`, `Channels`,
  `Rate`) and per picture stream (`Codec`, `Width`, `Height`, `Rate`), and
  every tag, and its cover as `Bytes` (`Bitmap.FromBytes(info.Cover)` puts it
  on a `Picture`). Tens of milliseconds for a local file; `null` for a file that is
  not there or not media, as `Probe.Image` answers. In a window and in a
  `main`; without the media part it says so.
- **`lib/media`: `Transcode.Start(input, output, options)`.** One media file
  into another audio format -- `.mp3`, `.ogg`, `.opus`, `.flac`, `.wav`,
  `.m4a` -- in a window or a `main`, with `Bitrate`, `Overwrite`,
  `OnProgress`, `OnDone` and `OnError`. What is wrong before converting -- the
  extension, the bitrate, the files, a missing encoder, and an input that is
  not media or has no sound, which `Start` reads with `Probe.Media` first and
  answers as `Input` -- is thrown at once; what only converting shows arrives
  at `OnError`, and a half-written
  output never stays behind. `examples/convert` is now the command line around
  it.
- **`bintana --parts` and `Runtime.Parts()` say which parts are here.**
  One line per part the host can have -- the file it opened, or why not:
  not installed (naming every place looked at), from another build, or a
  runtime built without the library. A program that plays nothing on a
  machine where a `Video` should play is one command away from the reason.
- **A GStreamer signal with no arguments reaches its handler.**
  `Element.On("no-more-pads", …)` subscribed and was never called: the
  delivery dropped any signal that carried only its emitter.
- **`Message` is a window of the runtime's own, and can be waited for.** It
  was GTK's alert: under Xfce a 131x97 box with no title, no icon and no
  margin, headed *Warning* or *Error* in English whatever the language. Now it
  is titled with `Application.Name`, carries the icon of its kind, wraps at a
  readable width, its text can be copied, and Enter or Escape closes it. **A
  function last is `done`**, run once it has been closed --
  `Message.Error("Cannot open {0}", path, () => Application.Quit(1))` -- where
  quitting on the next line used to close the error before it was read. With
  no display it prints and runs `done` at once.
- **`Scroller.FollowFocus`.** A `Scroller` scrolls to whatever takes the focus
  inside it, which is GTK's and what a long form wants; for a control wider
  than the view GTK goes to its *far edge*. `FollowFocus = false` keeps the
  view where it is, for a surface that takes the focus as a whole.
- **`bintana check` reports a control misspelt in code, with or without
  `this.`.** `this.Labl1.Text` beside a `Label1` went through the whole check
  and failed at the first run as *cannot set property 'Text' of undefined*; it
  is now `Form1 has no control or member Labl1 … did you mean Label1?`, in the
  check and underlined in the IDE as it is typed. A bare `Label1.Text` -- the
  first line a person writes -- is told it is `this.Label1`, instead of the
  misleading *did you mean Label?*, and a bare `TextBox2` suggests
  `this.TextBox1`.
- **`Widget.Members` on a class with no `static Signatures` no longer poisons
  the context.** The `Signatures` lookup called `JS_GetOwnProperty` on
  `undefined`, which throws and leaves the exception pending; the next caller
  saw `TypeError: not an object`, and in the IDE's live check the `catch` was
  skipped. `Timer` is the class that showed it; the fix is the guard in
  `own_property`.
- **`Toast` is a message over the window that asks nothing, and goes by
  itself.** `Toast.New("Saved").Show()`, with `Action`, `Duration`, `Error` and
  `Position` chainable; the newest replaces the previous and resets its timer
  (3 s, 6 after `Error`, `0` until closed). Five examples were writing this by
  hand and four shared the bug of the first timer hiding the second message;
  all five use the runtime now for the message, and `examples/notify` keeps its
  `Overlay` for the spinner over the work. **The form is implicit**: `Show()`
  uses the form whose handler is running,
  `Form_Open` included, and falls back to the active window for a timer. New
  `Application.CurrentForm()` and `ActiveForm()` say the same to any code, and
  `Message` now parents itself to the current form instead of whichever window
  happened to be active.

- **`Bounds()` and `OriginIn()` answer the face a control draws, and
  `ClientBounds()` the room inside it.** Both measured the *content* box,
  inside the CSS border and padding: a `Button` declared 110x34 answered
  76x24, 17 pixels in from each side of the face it drew. `Bounds()` is now
  the border box -- what GTK allocated and picks a click by -- and still 0x0
  for a control never laid out. **`ClientBounds([container])`** is new: the
  content box of where a container's children go, the space their `X`/`Y`
  are written in (below a form's menu bar, below a frame's label). Code that
  used `Bounds()` as the room inside a bordered or padded container wants
  `ClientBounds()` now; `examples/gpx` was the one in the tree.
- **`GotoLine` and `Select` reveal the line on an editor made in the same
  turn.** GTK dropped a scroll asked of a view with no size yet, so the view
  stayed at the top; the request is now made again on the view's first size.
- **`Shortcut` says that `space` never fires**, like `Return`: the window
  claims both, for the control with the focus and for its default button.
- **`CanUndo` says it is stale inside `Change`**, where GTK has not closed
  the undo step yet, and how to read it.
- **A `DecimalBox` nobody had given a value stays at zero once shown.** It
  read the spin's own double back on the first frame, and GTK had started
  that at the minimum: the field showed `-1000000000000000` a frame after
  `0`, in a running form and in the designer.
- **`Format` keeps the indent of a line that continues a statement** -- the
  body of a braceless `for`, an operand after `||`, arguments aligned under
  their parenthesis -- when it is deeper than the depth. It used to bring each
  to the block's depth: over the IDE and the examples, 2374 lines rewritten
  before and 498 after.
- **`lib/report` prints the report header above the page header** on the
  first page, as its band table says ("once, at the very top"); it came out
  under it, column titles over the masthead.
- **`lib/dialog`, `lib/pdfview` and `lib/propertygrid` carry a Spanish
  catalogue.** Every application's Confirm and AskText said *Cancel*, *OK* and
  *Delete* in English on a Spanish desktop.
- **`Picture.Fit` survives a `Zoom`.** A zoom wrote `Fill` into it, so
  `Zoom = 0` stretched the picture and a saved form said `"Fit": "Fill"`. And
  a zoomed picture given more room than its zoom needs is drawn at its zoom in
  the middle of it, so an `Expand`ing picture in an arranged `Scroller` sits
  centred and still has the whole view for `Fit` when the zoom is off.
- **A saved form says `Expand: true` once**, not beside the `HExpand` and
  `VExpand` it already means: every expanding control of a form saved from the
  designer grew two lines.
- **`Button.Ellipsize`** (and `ToggleButton`'s): a caption longer than the
  button ends in "…" instead of widening it. Placed by position, a button's
  words were its width, and `examples/camera`'s link to the last file made the
  window wider than the form.
- **`Background` and `Foreground` read back as they were written**: `#e01b24`
  came back as `rgb(224,27,36)`, and every form saved from the designer
  rewrote every colour it had.
- **A saved `Grid` or `Flow` keeps its two gaps**: `Spacing` (both at once,
  reading back as the column's) was written beside `RowSpacing` and
  `ColumnSpacing`, and applied last on load it set the rows to the columns'
  gap -- `examples/qr`'s options came back 8 and 8 from 6 and 8. Equal, the
  two are written as `Spacing`; apart, as themselves.
- **An error `Toast` says so with an icon, and its words keep the toast's
  colour**: they wore the theme's error red on its dark `osd` ground, and
  `examples/notify`'s "The server did not answer" could not be read.
- **`Application.IconFolders`**: folders of icons a program adds to the theme
  after its project's `icons/` and its libraries', assigned whole -- the ones
  assigned before are taken out. What a program that shows another project's
  forms needs; the IDE drew examples/vector's tools as blank buttons.
- **`ReportDocument.Directory`**: the folder a report's relative `Image` files
  are read from, `Application.Directory` by default. Static, so no `.form`
  writes it; the IDE drew examples/report without its logo.
- **A `Message` is titled with the application's name through the catalogue**:
  the IDE's said "Bintana IDE" over a window that said "IDE de Bintana".
- **`Http` says what it knows**: a server that answered and then stopped is
  "'…' answered 200 and then stopped: timeout", with that `Status`, not
  "cannot reach"; a `Wait`'s deadline says "timeout" and not GLib's "the
  operation was cancelled"; and what arrived since the last `Progress` (ten a
  second at most) is reported before the end, so a stalled download's bar
  shows what came.
- **A `ListBox` keeps its chosen row through new `Items`**, while there still
  is one, as a `ComboBox` did; a list edited in the designer lost its `Index`.
- **A saved `ComboBox` writes its `Items` and not the choice they make**: the
  `Index: 0` and the `Text` of the first row that assigning them picks came
  out beside them, two lines for one item added in the designer.
- **A form is `Focused` while its window is the active one**, also with no
  control focused in it: disabling the control that had the focus turned it
  `false` for the window in front, and `examples/backup` sent its "done"
  notification to the person looking at it. `Application.ActiveForm()` says
  what it is: the last form focused, which stays so while another
  application is in front (`tests/windowing.sh` asserts both).
- **`tests/try.sh` runs the program on a bus of its own, inside its virtual
  display.** A file chooser, a print dialog or a notification went through the
  desktop portal of the caller's session -- the real screen.

### IDE

- **A commit runs its hooks to the end**, with the window alive, and one that is
  refused says why. It was cut at eight seconds, in silence.
- **A warning from git no longer hides changed files** from *Changes*.
- **Renaming a menu item moves its handler**, and renaming a control that is not
  saved yet moves its uses in the code.
- **The form's grips follow its corner on a slow machine too.** They were placed
  once, and stayed where the form had been if it was laid out later.
- **The translation editor opens this project's catalogue**, not the last one's
  under the same name, and leaving a project asks about its unsaved work.
- **Five ways to lose work are closed**: changing a form's `Arrangement` dropped
  its `Timer`s, `Connection`s and `Model`s; renaming a local or a field over
  unsaved text wrote over other code in the file; renaming a form to a module's
  name replaced the module, and one whose `.js` is not UTF-8 lost its accents; a
  clone that finished left the open project without asking; and *Recover* then
  *Save all* wrote over a file that had changed since the crash.
- **The canvas no longer jumps sideways at the first click.** On a form wider
  than the canvas -- a new project's 400 pixels at the IDE's default size --
  clicking a control scrolled to the form's right edge and the control was
  gone, so the double click that writes its handler never landed.
- **A new handler puts the cursor inside its body, indented**; the first line
  typed used to go flush left, in front of the indentation.
- **`F5` runs the project**, as in Visual Basic, beside `Ctrl+R`. It used to
  re-list the project's files; *Refresh* keeps its button and its menu item.
- **The status line no longer widens the window.** It named the file, the
  control and its geometry at their natural width, and the window grew by
  about 150 pixels over a few clicks; it ends in `…` now, with the whole of it
  as a tooltip.
- **`this.` offers a form's parts** (a `Timer`, a `Connection`, a `Model`), and
  a control dropped on the canvas is offered before the form is saved.
- **Open an example**, on the welcome page and in the File menu. It lists the
  examples that came with the runtime, `hello` first, and opens a *copy* in
  the folder New project uses, at its startup form: installed, the examples
  are read-only, and in the source tree they are the repository's own.
  `hello`, `calculator` and `sysnote` have a description now, like the rest.
- **Double click or Enter on a file in the project tree puts the cursor in
  it.** A click opens it and leaves the keys in the tree; typing after a
  double click on *code* used to walk the tree, and Enter opened whatever
  file the arrows had reached.
- **The debugger answers in a form's handlers.** Every expression asked in a
  method of a class that extends another -- which every form is -- failed with
  *SyntaxError: missing formal parameter*, so the immediate box and the
  watches were useless exactly where they are needed; in an arrow inside one,
  `this` was the wrong object. Fixed in the QuickJS fork's `JS_DebugEval`. And
  the values panel drew every value as `…` even when the answer had arrived.
- **`Watch` enables as the expression is typed.** The button's sensitivity was
  only refreshed when the window moved -- a tab switch, a run state -- so an
  expression typed while stopped left the button grey and a click did nothing
  until something else happened to refresh the IDE.
- **A property typed and then clicked away from is kept.** The property grid
  and the menu editor applied a text field on Enter only, and lost it when the
  focus went to the canvas, another row or a button; they apply on leaving the
  field as well, as VB's property window did.
- **Stop is not a failure.** Stopping a program, above all one paused on a
  breakpoint, reported *the run ended badly* at that line in Problems; it says
  *[stopped]* now and reports nothing.
- **A new project's first table can be made from the Data console.** A
  connection to a SQLite file that does not exist yet refused every
  statement, so the only way to a first table was a program. A statement
  that writes (`CREATE TABLE …`) run from the console now creates the file and
  its folder and shows the table; a query on a missing file is still refused,
  and looking does not create anything. The *not there yet* sentence names
  the path relative to the project, where the absolute one pushed the side bar
  and the console apart.
- **The menu editor's hint is translated**: it was assigned from a constant no
  catalogue could reach.
- **The IDE's Output speaks its language**: *Saved*, *Added Button1_Click()
  to*, *Project:*, *Renamed* and some forty other lines were English in the
  Spanish IDE, and one (*Ojo: … todavia nombran a …*) was Spanish in the
  English one.
- **A renamed control's handler is not called an orphan.** Renaming from the
  property grid changed the form without moving the version the code tab's
  serialised form is cached by; the live check beside it read the old name and
  said *no control is named BtnSave: BtnSave_Click will never be called* about
  the handler it had just moved. `Designer.renameControl` moves the version
  now, and `tests/ide` opens the code tab first, as a double click does.
- **Every component in the tray is reachable.** A form can own more parts than
  fit; `uptime` declares five and the tray showed the first, leaving the rest
  in a vertical scroll inside a one-row strip. The tray is a row that scrolls
  sideways now, so every part has a button.
- **A first commit without a Git identity says how to set it.** Git's failure
  carries the two `git config --global …` commands, and the IDE used to leave
  them only in `Salida`; the Commit button looked like it had done nothing.
  The runtime's selectable message now shows Git's own words.
- **`Record`, `Source` and `DataField` are one Data group** in the property
  grid. A form that edits a record shows its source beside its record, and a
  control's field joins them once the form names the record; before that the
  row stays where it was, with the hint that says why.

- **The Data console keeps what it ran, copies a table's `SELECT` and writes
  its answer as CSV.** A *History* drop-down beside *Run* holds the last
  twenty statements and puts one back in the box for editing; *Copy* puts the
  selected table's query -- the preview's own, quotes and limit included -- on
  the clipboard; *Export* writes the rows the query answered as CSV, header
  first, all of them and not only the page the table shows. A write that fails
  says why in the status line, where an uncaught error in the chooser's
  callback was a traceback and no visible answer.
- **Project → Package for Flatpak…** writes the build context a Flatpak is
  built from: the metainfo, the `.desktop`, the icon, a copy of the project and
  the manifest, into `<project>-flatpak/` beside it. `tools/pack.sh` did this
  from a shell and `lib/package` is what both call; the IDE had no door. A
  project with no application info is told so before a folder is asked for and
  taken to the dialog that writes it, and the Output leaves the
  `flatpak-builder` command beside the manifest it names.
- **The IDE confirms without a window.** Export, package, the Windows
  installer, a commit, installing the user's menu entry, and the short
  "nothing to tidy" / "nothing to translate" / "a class with nothing" answers
  are a Toast over the window; errors and instructions keep their Message.
  The Output keeps the command and the history either way.
- **A task that ends while the IDE is behind another application sends a
  desktop notification**, and clicking it brings the IDE forward. The Toast is
  for the window that has the focus; a failure adds the notification only when
  the IDE is elsewhere, because its `Message` or Problems row is already the
  answer in front. Export, package, the Windows installer, tests and a run use
  it.
- **A `Vertical` or `Horizontal` form can be dragged smaller in the designer.**
  Resizing ran the anchors' arithmetic on the box's children, which pinned
  each to the size it was drawn at, so the form never got smaller than it
  opened; and undo and save wrote that drawn size into the `.form`, so the
  running form could not shrink either. A form saved with the bug keeps those
  `Width`/`Height` on its top-level children until they are taken out of the
  `.form`; `examples/plan`, `viewer` and `uptime`'s settings and the IDE's
  Commands dialog had them, and now get smaller (`plan` from 876 to 368
  wide) with the same layout at their declared size.

- **The designer's outline and grips sit on the control's face.** They were
  17 pixels inside every `Button`, and a dragged button snapped its guides and
  was dropped into a container that far off. A `Calendar` from the palette is
  251x224, the size a month is drawn at.
- **A control added to a grid is sized like its neighbour.** Into a keypad
  whose keys declare no size, the palette's `Button` came with 110x34 -- a
  minimum, and in a homogeneous grid every column's -- and widened the keypad
  and the window. It now takes its cell like the keys around it.
- **What the palette adds and the control tree picks is scrolled into view.**
  At 1100x720 the canvas shows about 360 pixels of a form, and a control
  added below that was selected out of sight.
- **Double clicking a control shows the handler it wrote.** With the `.js`
  closed, the new method at the end of a long file opened below the fold.
- **Undo and Redo follow the editor while typing.** Both stayed grey however
  much was typed, while Ctrl+Z worked.
- **Update translations answers with a Toast, in the IDE's language.** "7
  strings extracted. Updated: es.po." was a modal window in English; it is a
  Toast unless there is something to do (no msgmerge, no catalogue, lint
  warnings). The translation editor's *Translation* caption is translated too.
- **New projects and example copies go in `~/Bintana`** when no folder was
  chosen before, made the first time. Every example opened was copied loose
  into home -- `~/notes`, `~/todo` -- and `~/notes` is `~/Notes`, that
  example's own data folder, where case is not told apart.
- **A control from the palette finds the room beside a narrow one.** The
  search jumped past the widest control of a column, and on a form with a
  wide field at the top it found nowhere and dropped the control on the first
  label.
- **The record editor fits its Spanish**: *Como:*, *Por defecto:* and the
  hint under the fields were cut or overlapped. Its rules column says
  `decimals 2`, the file's own word, instead of `2 places`.
- **A form with a library's components opens in the designer.** Two
  `Chart`s on a panel (examples/charts has four) threw "the tree already has a
  'Canvas'": the control tree walked into each component's own controls. It no
  longer does, and a click on a component selects the component, not what it
  draws in.
- **Opening a project clears the last one's test results** from the Tests
  page.
- **The report designer's band names are translated** and no longer drawn
  over the band's content.
- **Undoing back to what was saved leaves the form clean**: no star on the
  tab, nothing for Save, and no *Recover* offer for a form that was never
  changed.
- **A save takes the recovery snapshot along at once**: an IDE that died
  within thirty seconds of a save offered, next time, a form older than the
  file.
- **A control from the palette on a full form hides as little as it can.** It
  fell back to the corner: on examples/sheets a new Button landed squarely on
  *Open...*.
- **A component in a box is saved without a size nobody gave it.** The
  designer wrote the size it was drawn at -- the component's own -- so
  examples/composites' `Suggest` came out of its first save with a floor of
  360.
- **The property grid no longer offers `Designing` or `Modified`**, which the
  file never keeps; `Designing` was the first row of a component's root.
- **Update translations says how many strings each catalogue has left**, in a
  Message, instead of the Toast that read as done.
- **A list of strings is edited one item per line.** `Items`, `Tabs` and the
  like carry a button in their field that opens the list in a dialog; the
  field held one line of JSON, and adding an item meant typing quotes and
  brackets without a mistake.
- **A broken `project.btp` is said once, not at every read.** Every refresh
  read it, so the warning came back at each save and took the keys meant to
  repair the file.
- **Opening a project forgets the row the last tree had selected**: a
  catalogue picked in one project was opened by the next double click in
  another, which had none.
- **A run ends in the IDE's language**: "[finished ok]" and "[finished with
  code N]" were the two lines of the Output the catalogue never saw.
- **A console example opens on the file its `main` is declared in**, as a
  form example opens on its first form; `ledger` opened on *Nothing open*, and
  so did `webhook`, `http`, `serve` and `session`, whose manifests name no
  `sources`.
- **What a run wrote is in the tree when it ends**: `ledger` said "wrote
  expenses.pdf" beside a tree that went on showing three files.
- **A run, a test run or an export that ends behind another application is a
  desktop notification**, as it was meant to be: the IDE asked
  `Application.ActiveForm()` alone, which answers with its own window
  whatever is in front, and never sent one.
- **The hint in Run configurations wraps** beside Cancel and Save instead of
  running on under them, and the window has room for its three lines in
  Spanish.
- **A handler written from the designer has one blank line before it**, not
  two, when the class already ended on one.
- **A project's own icons and its reports' pictures draw in the designer**:
  opening a project sets `Application.IconFolders` to its `icons/` and
  `ReportDocument.Directory` to its folder.
- **The IDE's desktop notifications say its name in the IDE's language.**
- **The outline lists top-level functions too**, and so does *Go to symbol*
  (`Ctrl+Shift+O`): a console project's `Main.js` -- `function Main()`, no
  class -- had an empty panel beside it. A nested function is not listed, and
  an exported one is its `export` row, once.

### Examples

- **`tally`**, a filter: the words most used in what is piped in or in the
  files named. stdin through `Console.ReadAll`, a usage line instead of a wait
  when nothing is piped, a progress line on stderr, and bars and bold only for
  a person at a terminal -- `count<TAB>word` for the next program in a pipe.
- **`convert` and `ledger` speak to the terminal through `Console`**: their
  usage and refusals are `Console.Error` (no `Error:` level in front), the
  conversion's progress is one line rewritten in place, and `ledger -` reads
  its CSV from stdin.
- **`factory` has an inspector**: a click on a sample's caption puts the
  control in a `PropertyGrid` (`lib/propertygrid`) beside the samples, and an
  edit there changes the running control. Its `--selftest` puts every control
  the runtime has through the grid.
- **`usage` can be watched in Sysprof.** Each thread marks a span per folder
  it walks (`Profile.Begin`/`End`), the window keeps two counters and marks
  Stop and the end; `bintana --profile out.syscap examples/usage ~` and the
  capture shows which folder took the time on which thread. In an ordinary run
  the marks cost nothing and stay in.
- **`gpx` checks a file against the GPX 1.1 schema** (`Xml.Schema`, compiled
  once, and `Validate`): a button says *Valid GPX 1.1* or how many problems,
  and lists them by line. A third sample has four mistakes on purpose and is
  still drawn, since reading is lenient. The check found one in the example's
  own `02-costanera.gpx`: a track's `<extensions>` after its segments, where
  GPX 1.1 puts it before them.
- **`viewer` edits as well as shows**: the picture is a `Bitmap`, so turning,
  mirroring and cropping to the middle square are `Rotate`, `Flip` and
  `Crop`, *Back to the file* is the bitmap it started from, and *Save a copy*
  writes the one on screen. A strip of thumbnails along the bottom is made a
  picture per turn of the loop.
- **`clock` tells the time in other cities.** A click or ←/→ turns the face
  to the next one, the right button's menu chooses them from `Zone.List()`,
  and the face says the offset, whether it is summer time, whether it is
  already tomorrow there, and when the clocks next change -- all of it
  `Zone`'s arithmetic, none of it a table in the example.
- **`catch`**: a game in real time on the keyboard -- a basket catches the
  rain and dodges the hail. The loop is a `Timer` whose steps are measured by
  a `Stopwatch`, the keys are held (`KeyPress` and `KeyRelease`), and the game
  pauses and lets go of them when the window loses the focus.
- **`extend`**, and a chapter of its own: a library of the project's own in
  `lib/fuzzy`, with a native half in C (`fuzzy.c`, built by its `build.sh`)
  that the library works without. It finds the API name you misspelled, and
  says which half answered and how long it took.
- **`wizard`**: a sign-up in steps on a `Switcher` with no strip, bound to a
  `.record`: each step is checked before the next -- the field's own refusal,
  the record's `Validate()`, and the rules only the form knows -- and the
  first complaint is said under the step with the focus taken to its control.
  Uses `LevelBar`, `Expander`, `Switch` and a masked `TextBox`.
- **`launcher`**: other programs run three ways -- `Exec` into a log line by
  line with stderr marked, `Terminal` on a pty for what is typed into,
  `Exec.Wait` for an answer now -- with no shell anywhere, and the example
  put in the desktop's menu (or taken out) with `Desktop.Entries`.
- **`chat`**: a chat on the local network with no server -- `UdpSocket`
  broadcasts who is here, a `ServerSocket` on a port the system picks hears
  lines, a `Socket` to each peer says them, and `Network` says what the
  machine reaches. Its `--selftest` runs two nodes on loopback and broadcasts
  nothing.
- **`pdf`**: a PDF shown in `lib/pdfview`, read through `PdfDocument` (its
  text, what it says about itself, its signatures, verified), searched with the
  accents folded, and protected: `Encrypt` writes a copy that opens only with
  the password, asked with `AskText`'s new `Password` option. Its sample is a
  three-page mock agreement for using Bintana, drawn by `Drawing.SavePdf` --
  a joke, and it says so on every page.
- **`vault`**: passwords kept encrypted -- `Cipher` seals the file, `Random`
  makes the key and the passwords, `Keyring` keeps the key so nobody types
  one, and a copied password leaves the clipboard after 20 seconds if it is
  still there. Its `--selftest` uses a key of its own and never asks the
  real keyring.
- **`editor`**: a text editor the classic way -- a menu bar, commands shared
  by the menu, the toolbar and the keys (`actions`), check and radio items,
  recent files, find and replace on a `SourceEditor`, a file dropped on the
  window, the size it was left at, and a three-answer *save the changes?* of
  its own. `--selftest` drives it through the same handlers.
- **A tour.** `examples/tour.json` puts the examples in eight chapters, each
  from basic to advanced; *Open an example* shows them that way, and
  `examples/README.md` is the same list for whoever reads the tree.
- **`http` is both ends of HTTP, and needs no network.** It starts an
  `Http.Server` on loopback -- a login that sets a cookie, a small JSON API,
  the example's own files -- and a client with a cookie jar logs in, uses every
  verb and reads a file, exiting 0 only when every answer was the expected
  one; `--serve` keeps the server up for a browser or `curl`. It replaces
  `http` against jsonplaceholder, `session` against httpbingo and `serve`.
  `pulse` is gone too: `uptime` shows the same three parts (a `Timer`, a
  `Connection` and an `HttpClient`) and more.
- `dash`: a live dashboard in the browser on one `Http.Server` -- the page,
  `/api/state` and `/api/history`, and the WebSocket on one port after an
  unanswered upgrade is handed off; a self-test drives it with no browser.
- `calculator`: the separator key wears the desktop's separator (it said `,`
  over a display reading `0.5`), the window title is English like the rest of
  the tree, and the header no longer claims the keypad has no spacing.
- `stopwatch`: start and stop are `S` -- a `space` shortcut never fired, so
  the space bar did nothing -- and the display opens in the desktop's
  separator.
- The links in the examples' comments to pages that moved to `bintana-docs`
  point there, absolute, so they work from a copy too.
- `table`: the *Rows it holds* and *Rows that nest* pages declared 540 wide,
  less than their own buttons, which came out cut by the window's edge; the
  first page's table did not stretch. Each page now declares the size its
  controls were drawn in, a stray separator is gone, and the description says
  three ways, as the window does.
- `bound`: the balance field is as wide as it draws, and *Kind* no longer
  touches it. `quote`: *Discount %* was under its field and *Add* under
  *Remove*; every control there now declares the size it draws.
- `files` and `table` built a status line out of two literals joined with
  `+`, which the extractor reads as the first half; each is one string, and
  `tests/ide` holds every example to it.
- `kanban`: the selected card's priority line was its colour on the
  selection's blue, unreadable; it takes the selection's ink while selected.
- `sales`: the filter folds accents (`Locale.Matches`), so *azucar* finds
  *Azúcar*, as `contacts` and `files` already taught.
- `drawing` and `markdown`: a long path in the status line no longer widens
  the window (780 to 1109, 980 to 1275); `drawing`'s pie has colours enough
  for a sixth slice, and its header no longer calls `lib/charts` a plan.
- `viewer`: the picture is centred, *Fit*'s other modes work (`Cover` was a
  32-pixel square in the corner), zooming in from a fit starts from what is
  on screen instead of 5%, and the sample image no longer carries an old name.
- `composites`: the editable combo's list shows its rows again (one, with a
  scrollbar, since the popover change), the rich select's rows are not cut,
  and the placeholder is in the `.form`, where the translator sees it.
- `i18n`, `agenda` and `flood`: their Spanish catalogues translate everything
  their forms declare -- `i18n` had *Anchors...* in English -- and
  `tests/ide` holds every example with a catalogue to it. `markdown` hands a
  web address to `Desktop.OpenUri` and its messages to the catalogue.
- `pomodoro`: the notification and the paused tooltip are whole sentences for
  the catalogue; "min" and the parentheses were built around the translated
  part.
- `usage`: a double click (or Enter) on a folder opens it, as Open does.
- **Every example's form is what the designer writes**, so a learner who
  changes one property and saves sees one line move: they were written by
  hand, and one value changed in `qr` was thirty lines of diff, in `pulse`
  sixty. `tests/ide`'s `exampleforms` phase opens each one in the designer and
  holds it to that.
- `video`: "Loading…" is replaced once the clip moves; it stayed under a
  picture that was playing.
- `gpx`: the map's `Draw` no longer shows the attribution or rewrites the
  status line while GTK is drawing -- two "Trying to snapshot … without a
  current allocation" warnings every run -- but after the frame.
- `gpx`, `feeds`, `kanban`, `charts` and `clients`: a count that can be one is
  a `Locale.Plural` ("1 thing the shape does not model", not "1 things").
- `camera` and `recorder`: a recording that fails before any frame or sound
  reaches it leaves no empty file behind (one more per retry). `recorder` says
  "Could not record." in its heading and the reason on the line under it,
  where the heading had cut GStreamer's sentence off; `camera`'s link to the
  last file no longer widens the window with a long name.
- `invoices`: the status line, where a database error is said, showed "…":
  it was `HAlign: Start` with `Ellipsize`, so it had no width to show
  anything in. Its `--selftest` measures it.
- `invoices`: its self-test still read `Grid` after the control was renamed
  `Grid1` (a reserved name), so `tests/odbc.sh` failed on both databases.

## 0.4.2 — 2026-11-25

[Compare with 0.4.0](https://github.com/getbintana/bintana/compare/v0.4.0...v0.4.2)

**This is the release after 0.4.0.** The 0.4.1 tag was created but never
published as a release; its notes below are part of this one.

### Runtime and libraries

- **Every project that runs declares an `id`, and the runtime does not start
  one that does not.** It was optional, and a project that grew reached the
  installer, the metainfo, `singleInstance` or a Windows toast and was
  refused there, late, after its name was everywhere. Both hosts now refuse
  at load with a sentence that says what to add (`"id":
  "io.github.you.App"`), `bintana check` reports it first, and the IDE's New
  project proposes one from the name. Project settings refuses to clear it,
  and `bintana check` holds a 255-byte id to the limit the platform applies.
  A library (no `startup`, no `main`) has none: it is loaded with `uses`, not
  run, and an id on one is a warning. `bintana test` runs a library under the
  test host's id, `io.github.getbintana.Test`, so its tests have a real
  `Application.Id` and directories without inventing one for the library. A
  library with a display half runs them in the graphical host, since those
  tests may build controls; one without runs in the console.
  **Breaking**: a project without an id must add one.
- **`Application.ConfigDirectory` is `~/.config/<id>`, and the new
  `Application.DataDirectory` is `~/.local/share/<id>`**, both created at
  startup and both named by the id, as a native program's or a Flatpak's are.
  Configuration goes in the first and what the application makes -- a
  database, a saved document -- in the second. On Windows both are
  `%LOCALAPPDATA%\<id>`. **Breaking**: `ConfigDirectory` was
  `~/.config/bintana/<name>`, and what was saved there is not moved. A
  `Task` worker sees `Application.Id` and `DataDirectory` too, and the
  examples that keep a database or a document use `DataDirectory`.
- **`Application.CacheDirectory`, the third: `~/.cache/<id>`**, created at
  startup, for what can be thrown away and made again -- thumbnails, a
  downloaded copy, an index. On Windows it is `%LOCALAPPDATA%\<id>\Cache`,
  since GLib's cache directory there is the browser's. A `Task` sees it too.
- **`bintana check` refuses an id that is not an application id**, as the
  runtime does: it only said *missing* before, and the id is a folder name
  now, so `"../x"` would be a path out of the config.
- **`bintana check` sees a member a global does not have**: `Database.Open`
  says `Database has no Open: it has Odbc, Sqlite`, and `File.Lod` offers
  `File.Load`. The IDE's live pass said it; the console check could not ask
  the globals and was silent until the first run. It reads them from the
  `api.json` now installed beside `widgets.json`.
- **A new id leaves the old folders, and says so.** Project settings shows it
  under the id while the one typed is new, and `bintana apps remove` names the
  config, data and cache folders it leaves (`Kept` in `--json`).
- **A failed call says what it called.** The engine threw `TypeError: not a
  function` and named nothing, so a line with three calls left the reader to
  guess which. It now reads the caller's bytecode for what put the function on
  the stack and says `Database has no function Open` for a member that is not
  there, or `grid.rows.add is a number, not a function` and `local is
  undefined, not a function` for a value that is there and cannot be called.
  A call's own result (`f()()`) and a callback a native function calls keep
  the old sentence, since neither has a name. Nothing is added to the ordinary
  call: the walk happens only on the way to the error.
- **`Zone`, a new global: the IANA time zones.** `Day` is a date and `Time` a
  time of day, neither with a zone; `Zone` turns an instant into the `Day` and
  `Time` a place reads, and back. `Zone.At(id, when)` is the offset (minutes
  east of Greenwich), the abbreviation and whether it is daylight saving time;
  `Zone.Next` the next time the clocks move, with both readings;
  `Zone.Day`/`Zone.Time` the wall clock there; `Zone.Instant(id, day, time)`
  the reverse, with an hour that happens twice read as the first and one the
  clocks skipped moved forward; `Zone.List` and `Zone.Info` the zones that are
  places, with country and coordinates; `Zone.Local` this machine's zone as
  an IANA id, on Windows too. QuickJS has no `Intl`, so until now
  `toLocaleString({ timeZone })` silently answered the local zone.
- **The runtime reads the TZif files itself**, on every platform:
  `/usr/share/zoneinfo` on Linux and macOS (or `TZDIR`), and on Windows a copy
  the portable tree and the setup now carry in `share/zoneinfo` (about 0.9 MB,
  from MSYS2's `tzdata`). GLib was measured on Windows and takes no IANA id
  there, and the ICU in `System32` carries tzdata 2022g, which answers wrong
  today for Cairo, Almaty, Asunción and Nuuk. The reader was checked against
  Python's zoneinfo and `zdump` over 418 zones, 1850-2099, the second before
  and the second of every transition, in the fat and the slim TZif forms.
- **A window on Windows starts no session bus.** GApplication asks for the
  session bus while registering, whatever its flags, and GLib on Windows
  autolaunches one: a `gdbus.exe` daemon beside every window program, for as
  long as it ran, in an MSYS2 tree, and `win32 session dbus binary not found`
  on stderr in the portable tree and the setup. Nothing here uses the bus on
  Windows, so the runtime registers with an address GLib refuses at once
  (`disabled:`), only for that call and only when `DBUS_SESSION_BUS_ADDRESS`
  is not set. The `widgets` test counts the `gdbus.exe` children of a window
  child and of the suite itself, which is what an MSYS2 tree shows: GLib
  reuses a bus it autolaunched, so the suite's own was the one to see.
- **A popover that stays goes away with its window's turn.** On X11 a popover
  is a surface of its own above every window, and one that does not hide
  itself -- the SourceEditor's completion list, a `TextBox`'s, a
  `Popover.Show(..., { Autohide: false })` -- went on floating over whatever
  application the person moved to. When a form's window stops being the active
  one they are put away: the completion lists for good (the next key offers
  them again), the program's own popovers parked and shown again when the
  window is active -- with no `Closed` and `IsOpen` still true; a `Close` while
  parked is a close. `tests/windowing.sh` checks it on Xvfb with xfwm4.
- **`Locale.Date` on Windows writes what Windows writes.** GLib does not ask
  Windows for `%x`, `%A` or `%B`: with no `nl_langinfo` it takes them from its
  own catalogue, so every Windows date was `11/22/26` -- month first, two
  digits, in any language -- and with the catalogue a Spanish desktop read
  `22/11/26` and `Domingo`, while the regional format the person chose was never
  read. Windows now writes them itself (`GetDateFormatEx`, `GetTimeFormatEx`):
  the short date with the year widened to four digits, the day's and the
  month's names, in the user's regional format, or in the locale `LC_ALL`,
  `LC_TIME` or `LANG` names, `C` being the invariant one -- so a Spanish
  desktop reads `31/08/2026`, `lunes`, `agosto` on Windows and on Linux alike.
  `Weekday` and `Month` are the Gregorian calendar's names in every locale --
  they go in a sentence with a day and a year the program holds -- where ar-SA,
  whose Windows calendar is the Hijri, named 31 August `ربيع الأول`; `Date`,
  `Time` and `DateTime` stay in the person's calendar, as Windows writes them.
- **Windows speaks the desktop's language in GLib's and GTK's words.** The
  portable tree and the setup carry the `glib20`, `gtk40` and
  `gtksourceview-5` catalogues, every language (about 7 MB compressed): a
  Spanish Windows got `Monday` from `Locale.Date(day, "Weekday")` -- the names
  are GLib's there, with no glibc -- and GTK's own menus and dialogs in
  English. Only those domains: MSYS2's `share/locale` is every package's.
- **A partial `Painter.Font` keeps the surface's family.** `p.Font = "Bold 11"`
  replaced the whole description, so the missing family went to Pango's own
  default and drew serif beside a sans interface; it is said over the font
  the painter starts with now -- the control's, or the desktop's under
  `Drawing` -- and each assignment over that start, not over the last.
  `Text.Width` and the rest measure a partial font the same way. And every
  frame starts at the control's font: the layout was kept across frames, so a
  frame that set no `Font` drew in the last frame's, and a `Font`, theme or
  text scale given to the control after its first frame never reached it.
- **`Field.Bool` takes its default as the others do, and refuses the rest.**
  `Field.Bool({ def: true, as: "on" })` is read now, beside `Field.Bool(true)`
  and `Field.Bool(false, { as: "on" })`. Before, options handed first were
  taken for the default and lost -- `as` and all, so the field read a key
  nobody wrote -- and a `def` among the options was overwritten by the absent
  first argument, both in silence. A default given both ways, or one that is
  not `true` or `false`, is a `TypeError` where the field is declared.
- **`bintana check` knows `singleInstance`.** The key the runtime reads to
  hand a second run to the first was reported as one "nothing reads", because
  `ProjectFile` never declared it -- so a project that used it could not pass
  `--strict`. It is a field now, and for a window project the check says as
  errors the two manifests the runtime refuses to start: a value that is not
  `true` or `false`, and `true` with no `id`. On a `main` project the key does
  nothing -- there is no window to bring forward -- and the check says so as a
  warning.
- **`Directory.Delete(path, true)` takes the tree, as .NET's does.** The second
  argument is recursive, and the way is **platform-normal**: a read-only file
  on Windows, or a folder without write permission on POSIX, is refused.
  `Directory.Delete(path, false, stop)` and `Directory.Delete(path, true,
  stop)` take a `Cancellable` last. `DeleteTree` remains the **force** verb:
  it takes read-only files on Windows and gives the owner write permission to
  folders on POSIX.
- **`Directory.DeleteTree` takes a read-only file on Windows and a read-only
  folder on POSIX**, and names the entry that would not go. Windows refused one
  and the error said *invalid argument* about the folder the walk began at --
  which is how the IDE's installer threw after writing a setup, its build
  folder holding MSYS2's read-only time-zone files. On POSIX, a `0555` folder
  stopped every child it held; the force verb now adds the owner's write bit
  before walking.
- **The first HTTP request on Windows no longer waits 2.4-3 s.** GIO's proxy
  resolver discovered on its own what Windows already knows -- to
  `127.0.0.1` too. The runtime asks Windows now: `HTTP_PROXY`, `HTTPS_PROXY`
  and `NO_PROXY` first, then the user's Internet settings (a fixed proxy and
  its exceptions, or automatic detection and a configuration script, through
  WinHTTP). On every platform the machine's own addresses go direct.
  Measured: 3133 ms to 8 ms for the first request to a LAN address.
- **An `Http.Client` built with options uses the system's proxy.** It went
  direct whatever the system said, while `Http.Get` used it: libsoup 3 reads
  the resolver the client was given as *no proxy*.
- **The member check says what the line does.** `this.MnuSave.Emit("Click")`
  was reported as an assignment that would do nothing; a call is now a
  TypeError when it runs, a read gives undefined, and the nearest member is
  offered when one is close (`did you mean Text?`).

### IDE

- **A control from the palette lands where nothing else is.** A click on the
  palette put the control at the form's corner and stepped it diagonally only
  past a control with the very same corner, so a Label, a TextBox and a Button
  clicked in a row sat half on top of each other -- the first thing a new
  project does, and the first thing it had to undo. They now go down a column
  from the corner, 8 px apart, and to the next column when the form is full;
  dragging from the palette still drops where the pointer is.
- **Designing after a rename is saved.** Renaming a control saves its `.form`
  from the designer, and the tab was not told: its watch took the IDE's own
  write for somebody else's, said the file had changed on disk, and Save All
  refused to write it -- so every caption and property set after naming the
  controls was lost at the next save. The designer now tells the tab what it
  wrote, whoever calls it.
- **A new form goes where the suggestion says.** File > New form offers
  `forms/Form2` with only the name selected, so typing a name keeps the folder;
  it used to select all of it, and a second form named by typing landed beside
  `project.btp`. The same for a new module and a new component.
- **A text field from the palette starts empty.** A `TextBox`, `TextEditor` or
  `SourceEditor` used to start holding its own name, which is data and not a
  caption: a search box filtered by `TextBox1` and a new application's list
  came up empty with its rows in the database. Captions (`Label`, `Button`
  ...) still start as the control's name.
- **Export project works with the tar Windows has.** It passed GNU tar's
  `--force-local` on every Windows, and the `tar` in `System32` is bsdtar,
  which refuses it -- so Export failed everywhere but under MSYS or Git's
  shell. The option now goes only to a tar that says it is GNU's.
- **The Windows installer asks for an id before a file.** A new project
  usually has none, and the installer offered `bintana-app-0.0-windows-x86_64.exe`
  and refused only after a file was chosen. It now says so first and opens
  Project settings on the id.
- **An error while the program runs goes to its line then.** A handler that
  throws does not end a form project -- the runtime prints the traceback and
  the window stays up -- and the IDE read the traceback only at the exit, so
  the click that failed said where in the output pane and nowhere else until
  the program was closed. Each traceback is now read as it arrives: a row in
  Problems and the editor at the line, while the program is still running.
  The same error is said once per run, however often it is thrown.
- **The editor underlines a member a runtime global does not have.**
  `Database.Open(path)`, `File.Read(p)`, `Message.Show(t)` -- the name another
  library taught -- went through every check and failed at the first run as
  `TypeError: not a function`, with no word of which (the run names it now,
  above, but only once the line runs). The live pass now says
  `Database has no Open: it has Odbc, Sqlite`, or `Timer has no Aftr: did you
  mean Timer.After?`, from the same `Widget.Members` completion offers after the
  dot. The language's own globals (`Date`, `Math`, `JSON` ...), a class the
  project declares under the same name, and a member the file defines or asks
  about with `typeof` are left alone. `bintana check` does not report it yet:
  its console host knows the widget classes' members and not the globals'.

- **The palette offers the libraries a project does not use yet.** Its last
  tab, *More*, names each library this machine has with the controls it brings
  (`report: Report`); a click adds it to `uses` and shows its tab. `Report`,
  `Chart` and `DataGrid` were nowhere in the palette until a library was named
  in Project settings, and nothing said so.
- **The menu editor has a *Menu* button**, which adds a menu at the end of the
  bar whatever is selected. *Submenu* goes inside a selected menu, and a tree
  with rows always has a selection, so a second menu on the bar could not be
  made.
- **A report with no bands opens its designer with a page header and a
  detail**, the detail selected. A `Report` off the palette opened with an
  empty band list and an Add that refused.
- **The Windows installer logs a build folder it could not delete** instead of
  throwing after the setup was written.
- **On Windows, a write, rename or delete of a file just made waits out a
  program that holds it a moment.** Defender, the search indexer and OneDrive
  open a file as it is closed, and Windows refuses to write, rename or delete a
  file open elsewhere: a `SaveTo` download, `ZipWriter.Finish` or `Gzip`
  failed now and then with *permission denied*, and a cancelled download left
  its `.part`. Such a refusal is tried again for up to a second
  (`bta_graceful.c`). `File.Save`, `File.SaveBytes`, `Locale.Write`, `Zip`'s
  extraction, `Desktop.Entries`, `File.Rename`, `File.Delete`,
  `Directory.DeleteTree` and `PdfDocument`'s form fields and encryption all do
  the same, while a read-only path is refused at once -- `File.Save` no
  longer spends 315 ms discovering it. **A read-only directory is refused
  too**: Windows 11 26H2 does not honor its own "not honored on directories"
  sentence, as `RemoveHeld` found; `Directory.DeleteTree` now clears the bit
  for folders as well as files.
- **`PdfDocument.AddFields`, `Encrypt` and `Sign` replace a PDF's own file on
  Windows.** PoDoFo kept the document open while the finished file was renamed
  over it, and poppler kept the reading half open, so the rename (or the
  in-place signing) was refused with *permission denied* after the whole
  retry -- a report's form, a same-file encryption and an in-place field write
  all failed. Both handles are closed before the replacement, and the reading
  half is opened again afterwards.
- **`Keyring` on Windows uses the Credential Manager even when an MSYS2
  libsecret is installed.** CMake found that port and the binary imported the
  Secret Service calls while `Keyring.Provider` named the Credential Manager,
  so every store answered false. libsecret is looked for on Linux only, and the
  provider's `#if` order puts the platform first. The suite now drives a
  Windows Credential Manager round trip with a name unique to the process.
- **The Windows Apps page shows the application's icon, publisher and
  size.** The uninstall key had no `DisplayIcon` without a project icon, no
  `Publisher` without a developer in the metainfo, and never an
  `EstimatedSize`: the icon falls back to the runtime's, the size is measured
  after the copy, and a new metainfo names a developer (the id's prefix and
  the user's name, editable in *Application info*).
- **A new project starts at version 0.1.0**, the release its metainfo already
  named; it had none, and its installer said `0.0`.
- **Uninstalling from *Installed applications* says which folders stay**, as
  `bintana apps remove` does.
- **A report on a form says it is shown when the program runs**, and that
  `Visible = false` keeps it off the window while it still prints and saves.
- **The IDE's Spanish catalogue is complete again**: 926 of 926, the dialogs
  of these days included, every one read and not taken from msgmerge's
  guesses.
- **A setup is named after the application**: `Cotizaciones-0.1.0-setup.exe`
  where it was `bintana-cotizaciones-0.0-windows-x86_64.exe`, the Linux
  command's spelling. `Nsis.Script` answers the name in `Setup`, and the IDE's
  chooser and `tools/pack --nsis` both use it.
- **A `sources` entry may be an absolute path.** The loader joined every
  entry to the project folder, so on Windows `C:/shared/x.js` became
  `C:\proj\C:/shared/x.js` and the program stopped with `cannot read`; and
  `bintana check` reported such a file as missing.
- **The installer and `tools/pack` name the databases they carry**
  (`Package.dataFiles`, and `Data` in what `Package.Write` answers). Run starts
  a program in its project folder, so a relative `Database.Sqlite("x.db")`
  leaves the file there, and the package copies everything in it. Named and
  not left out: a project may ship a database on purpose.

## 0.4.1 — 2026-11-22

[Compare with 0.4.0](https://github.com/getbintana/bintana/compare/v0.4.0...v0.4.1)

### Runtime and libraries

- **`SourceEditor.ShowCompletion()` answers whether it asked.** It answered
  `true` whenever the editor had a window, and `gtk_source_completion_show` is
  `void` and returns silently when the library considers the completion
  blocked -- no focus, a selection, a paste in flight. So a program (and the
  suite's round-trip test) was told "asked" for a show that never happened. It
  answers `false` for the states this side can see: no window, not visible, no
  focus, a selection. The popover is still built on its own time, so `true` is
  *asked*, not *shown*. The test had been skipping twelve assertions whenever
  the window was inactive -- which on a display with no window manager is the
  ordinary state -- and now waits on the verb instead.

- **A stalled `Http` download times out again when the program never lets the
  loop go idle.** The confirmation a `Timeout` gets before it cancels was a
  `G_PRIORITY_DEFAULT_IDLE` source, and an always-ready source -- a `Timer` of
  0 ms -- starves it: the server's stall ended, the whole answer arrived, and a
  download silent for six `Timeout`s completed instead of timing out (CI's
  sanitizer run on 0.4.0). It is a 100 ms timeout now, which priority cannot
  starve. Measured with nothing else in the program: a 0 ms `Timer` and a
  stalled download finished with its 100000 bytes before and times out now;
  `tests/widgets`' `HttpSave` holds it with `starved.bin`.

- **A `Resize` on a form that is already on screen is no longer lost.** GTK
  writes a configure's size back into the window's default size -- that is how
  a person's own resize is remembered -- so a configure still in flight for the
  size *before* the request (a form growing to fit what it holds, or two
  `Resize` calls a frame apart) landed after it and replaced it, and the next
  layout computed the old size. GTK 4 removed `gtk_window_resize` and has no
  way to ask again. The request is repeated over the next frames now, until the
  window has it or ten frames pass: bounded, so a person's own drag is not
  fought for longer than a moment. Measured on GTK 4.14.5 with two CPUs,
  `tests/widgets`' "survives a resize" went red 4 runs in 26 with the window at
  574 where 648 was asked; with the retry it does not, and this machine's 4.22
  never lost it.

### IDE

- **The designer's undo history is bounded by memory, not only by a step
  count.** It kept 200 JSON snapshots of the whole form, and a snapshot is the
  form: measured with the runtime's own serializer, 34,726 characters for a form
  of 300 controls and 355,298 for one of 3,000 -- 68 MB of history, 135 MB with
  the redo stack beside it. Each stack stops at 16 MB now and always keeps the
  newest; 200 stays the depth, so a form of ordinary size is unchanged.

## 0.4.0 — 2026-11-20

[Compare with 0.4.0-rc2](https://github.com/getbintana/bintana/compare/v0.4.0-rc2...v0.4.0)

**0.4.0 is 0.4.0-rc2 with what follows.** Everything new since 0.3.0 -- the
two hosts, and the rest -- is in the 0.4.0-rc1 and 0.4.0-rc2 sections below,
and this release carries all of it.

**What changed since 0.4.0-rc2:**

- **`Desktop.OpenUri(uri)`** hands an address to whatever the desktop opens it
  with -- a browser for `https:`, the mail program for `mailto:` -- through
  `GtkUriLauncher`, so it goes through the portal where there is one. There was
  no verb for it: `File.Open` is for files, and `LinkButton` opens only its own
  `Uri`. It answers once the request is made; an address with no scheme is
  refused (a path is `File.Open`'s), and so is any address under a `main`.
  With no session bus it goes to GIO directly: GTK 4.14's launcher crashes
  looking for the portal there (an upstream issue in `docs/issues/`).
- **An `Http` `Timeout` no longer fires because the program was busy.** A
  program that held its own main loop longer than the `Timeout` -- a long
  handler, a blocking call -- could come back to a download cut as silent while
  its blocks were waiting in the socket. The guard now lets what already
  arrived be read first, and a download's silence is counted from when a block
  arrives, not from when it is written to disk.
- **A Windows setup's `.cmd` launcher starts the host the project asks for.**
  `bintana.exe` for a project with a `main`, whose output is the window the
  `.cmd` is run in, and `bintana-gui.exe` through `start ""` for one that opens
  a form -- so the IDE's own launcher no longer opens with a console behind it
  for as long as it runs. The rule is the core's own (`bta_project_has_main`),
  and the Start Menu shortcut was already the graphical host.
- **The reference the runtime builds lists the libraries a project uses**, and
  its links to the long form open on Windows. `Application.Globals()` cannot
  see a library's class (a lexical binding), so the fallback reference had no
  Libraries section; and `Doc_Link` knew only `xdg-open`, so *More detail* was a
  dead address in the corner on a Windows install. It opens through
  `Desktop.OpenUri` now.
- On Windows, a window maximized from the system title bar stays maximized when
  a menu or any other restyle asks for a layout: the runtime keeps GTK's
  toplevel layout in step with the state the desktop set.
- `Widget.Members` refuses a qualified name that resolves to nothing
  (`Nope.Thing`, `Desktop.Nope`) as it refuses a bare one, instead of answering
  `[]`. The empty answer made the graphical host's `check` -- the one the IDE's
  Problems panel shows -- report a false error on a component of a namespace
  (`class: "Gadgets.Stepper"`) that the console `bintana check` passed.
- **The IDE lists and removes the applications it installed.** *Project →
  Installed applications…* is the other half of *Install as user
  application…*: it lists the entries that carry the project path -- a packaged
  application's are not listed and not touched -- says where each one points,
  and removes the selected entry after asking. An entry whose project had been
  moved, renamed or deleted could only be removed from that project, which is
  what left it in the menu for good. It shows the files the entry installed --
  the menu entry, and the `.ico` on Windows -- and **`bintana apps` is the same
  list from a terminal**: `bintana apps`, `files <id>`, `remove <id>…`, with
  `--json` for a script. Both refuse an entry a packager exported, because the
  folder is the desktop's and not this project's. The three of them are
  `lib/apps`, one answer: `Apps.List`, `Apps.Files`, `Apps.Uninstall`.

## 0.4.0-rc2 — 2026-11-18

[Compare with 0.4.0-rc1](https://github.com/getbintana/bintana/compare/v0.4.0-rc1...v0.4.0-rc2)

**What changed since 0.4.0-rc1:**

- `cmake --install` lays down `LICENSE-QuickJS`, and the Windows zip and setup
  carry the licences of the third-party binaries they bundle under
  `share/licenses/bintana`, with the version of every MSYS2 package the tree
  was built from. `THIRD-PARTY-NOTICES.md` maps them, and says plainly that a
  release does not attach the third-party source and that every GStreamer
  plugin is copied, FFmpeg, the DVD libraries and FDK AAC included.
- **`MenuItem.Visible`**: a hidden item leaves the menu and takes its
  shortcut with it, and keeps its `Enabled` for when it comes back. The IDE
  uses it to show *Windows installer…* only on Windows: elsewhere it wrote an
  `.nsi` with no payload beside it, which nothing could compile.
- **`lib/package` refuses an `id` that is not an application id** before it
  writes anything. It went unquoted into the Flatpak build commands and into
  file names, so a hand-edited `project.btp` with `../x` wrote outside the
  output folder and one with `a.b;c` ran `c` in the build.
- `cmake --install` no longer copies `docs/` -- the contributors' notes,
  plans and audit -- into `share/doc/bintana`; it installs the README, this
  CHANGELOG and the notices. The reference is the `bintana-docs` package.
- `bintana check` asks the `.form`'s own runtime class about a name collision
  instead of always asking `Form`; `lib/` and `ide/` are part of the check now.
- The Windows executables carry a version resource, so Explorer, Task Manager
  and the UAC prompt show `0.4.0` instead of a blank.
- The setup refuses a non-empty folder it did not install, and its uninstaller
  leaves a folder without the marker alone rather than deleting it.
- `bintana --help` lists the whole command line, not four usage lines.
- Release assets carry a `.sha256`, and the package/windows jobs wait for the
  suite, the sanitizer and the submodule pin before they publish.
- **The final 0.4.0 is the repository's *latest***: the CI took any letter in
  the tag for a pre-release, and the `v` of `v0.4.0` is one. A tag is now
  checked before anything is built (`tools/release-tag.sh`): `vX.Y.Z` or
  `vX.Y.Z-rcN` matching `CMakeLists.txt`, or nothing is published.
- The quickstart names `RelWithDebInfo`; the build is no longer silently
  three times slower for a first-time reader.
- **A path is text.** `Video.Save(undefined)`, `Painter.Image(42)` and
  `Environment.CurrentDirectory = 42` are refused (`… expects a path, as a
  string`) instead of writing `./undefined`, reading a file called `42` or
  entering `./42`. `Picture.File = null` takes the picture off, like `""`,
  instead of looking for a file called `null`.
- `TableView.SetCell`, `SetIcon` and `SetStyle` report a value whose
  conversion throws, and leave the cell as it was; they used to empty it and
  leave the exception pending for the next call.
- **`Http.Get`, `GetWait`, `Request` and `RequestWait` take `SaveTo: path`**:
  the answer is written to that file as it arrives, one 64 KiB block in memory
  whatever its size, through a `.part` beside it that is renamed at the end and
  removed on any other end. The record says `Saved` and `Length`; a non-2xx is
  answered into `Body` with no file made. `Progress(received, total, handle)`
  reports it at most ten times a second and once at the end, and with `SaveTo`
  **`Timeout` is the silence allowed, not the length**, so a download that keeps
  arriving is never cut -- a blocking one used to die at 30 s, and held the
  whole answer in memory twice.
- **An answer read into memory has a ceiling, which can break a program that
  downloads more than 256 MiB into `Body`**: `MaxSize` (per request or on
  `Http.Client`, 256 MiB unless asked, `0` for none). A declared length past it
  is refused before the body is read, anything else once it passes it --
  counted decoded, so a small gzip that inflates is held to it too -- with the
  new `Kind: "TooLarge"` and the status the server answered. A `Stream` line
  may be 1 MiB; one with no end past that ends the stream as `TooLarge` instead
  of growing until the process dies. `SaveTo` is not counted.
- **A `TableView` cell setter has a ceiling**: `SetCell`, `SetIcon`, `SetUri`,
  `SetStyle` and `SetEditable` reach a declared column or a cell the row
  already holds, and `SetCell` the one right after its last, which adds it.
  Anything further is a `RangeError` naming the two numbers; it used to grow
  the row to reach it, so `SetCell(0, 2e9, …)` took the process down and a
  swapped row and column wrote a cell no column shows.
- A refusal that quotes a path or a zip entry is no longer cut at 255 bytes
  (`File`, `Directory`, `Zip`, `Database.Sqlite`, `PdfDocument`, desktop
  entries, a drawing's `Save`).
- `WebSocket` and `SerialPort` failures are in the runtime's own words, like
  every other failure, instead of the desktop's language.
- **The IDE:** *Recover* keeps the copy of a file that could not be reopened
  and offers it again, instead of deleting the only copy. *Save all* does not
  write over a file that changed on disk while its tab was in the background;
  it names it and leaves it to be answered from its tab. Quitting asks about
  catalogues open in the translation editor, and *Save all and quit* saves
  them. Discarding from the Git window counts only what is there to throw
  away. A few report designer hints and the breakpoint dialog's title stay in
  the IDE's language.

## 0.4.0-rc1 — 2026-11-16

[Compare with 0.3.0](https://github.com/getbintana/bintana/compare/v0.3.0...v0.4.0-rc1)

### Two hosts: `bintana` and `bintana-gui`

- **`bintana` is the core, and it links no GTK.** It answers `--version` and
  `check`, runs a project's `main` and `bintana test` for it, and execs
  `bintana-gui` for a project that declares `startup` -- and for that
  project's tests -- with the whole command line. `bintana-gui` is the host
  that opens windows, and `bintana-ide` execs it. A command that worked before
  works the same way through the dispatch: `bintana examples/hello` still opens
  the window, and `--form`, `--theme`, `--text-scale` and `--rtl` go to the
  graphical host. A `main` maps 17 libraries instead of 153. **On Windows the
  split is the same two hosts**: `bintana.exe` is the console core (CUI) and
  `bintana-gui.exe` the graphical host (GUI subsystem), with
  `bintana-drawing.dll` for a `main` that draws. A shortcut starts the GUI
  host, so no console follows the window; `bintana-gui.exe --version` and
  `--help` open a small message box when there is no console to print to.
  **`Exec` starts every child through `bintana-exec.exe`**, a GUI-subsystem
  helper that passes `CREATE_NO_WINDOW` and the pipes `Exec` made, so a console
  tool a windowed application runs -- `git` while the IDE opens a project, a
  compiler -- has no window of its own: the same no-terminal contract as
  Linux. The runtime ships the helper beside both hosts. An empty argument
  reaches the child (GLib's spawn dropped it), a quoted one ending in a
  backslash keeps its closing quote, and a `.cmd` or `.bat` runs by its bare
  name. A bare name is looked up on the PATH the child is given -- the call's
  own `Environment` PATH in any spelling of the name (`PATH`, `Path`), or the
  program's -- and only there, a relative entry read from the call's
  `Directory`: one that is not on it is `Exec failed: no such file or
  directory`, as on Linux, instead of System32's program of that name or an
  `ExitCode` of 127. The child's `argv[0]` is the name it was called by, as on
  Linux. An empty PATH entry is skipped rather than read as the current
  folder, so `Environment: { PATH: "" }` finds nothing on Windows, where Linux
  reads it as the current folder; and `PATH: null` searches System32 and the
  Windows folder, where Linux's default (`/bin:/usr/bin:.`) also has the
  current folder.
- **The core is the same language as the graphical host.** It closes the same
  names, runs `rad.js` the same way and links the same console globals --
  `Http`, `Database`, `Task`, `Zip`, sockets, `SerialPort`, `Keyring`,
  `Message`, `Logger` with `Level`/`Target`/`Handler` -- with
  `Application.OnError`, `Id`, `ProtectPrototype`, `LibraryPath`,
  `Libraries`, the desktop's locale and the same report for an uncaught error.
  `Application.Quit` sets the exit status, and `--profile` works on a `main`.
- **Drawing with no display.** `Painter`, `Drawing`, `Bitmap` and `Text`'s
  measurements live in `bintana-drawing.so`, installed in `<libdir>/bintana`.
  The core loads it the first time one of them is used, or at the start when
  `uses` names `drawing`, so a `main` that never draws loads no cairo or Pango.
  `Drawing.Save`, `ToPng` and `SavePdf` write a picture or a PDF with no window.
  `Painter.Color` reads one written colour syntax in both hosts and on any GTK
  (`hsl()` included) instead of whatever GDK's parser answered.
- **`ReportDocument` and `ChartDocument` run in a `main`.** `lib/report` and
  `lib/charts` are each a document module and a control module, and the core
  loads the document without the control. `Printer.Papers` answers in both
  hosts (A4, Letter and A5, in points). `examples/ledger` reads a CSV, draws a
  chart and writes a PDF report -- `bintana examples/ledger out.pdf`, with no
  display.
- **A library's `project.btp` may name `uses` too.** The list resolves
  transitively, dependencies first, and always from the project, so a project
  that carries its own copy of a library gets exactly one copy per name.
  `uses: ["report"]` brings `charts` and `drawing`. `Application.Uses([project])`
  answers the resolved list, and `bintana check` and the IDE's palette follow
  it. A library marks itself graphical with `"display": true`, or lists the
  files that are graphical; the core refuses such a library by name before any
  of it runs, where it used to fail later with a `ReferenceError`.
- **Native plugins load in the core**, before `rad.js`, with the same host
  table the graphical host hands them. A `main` can use `TagLib` with no
  display, and a plugin that cannot load is a sentence and exit 2.

### Changes that can break a program or a package

- **A package installs two binaries and a module**: `bin/bintana`,
  `bin/bintana-gui` and `<libdir>/bintana/bintana-drawing.so`. A package that
  ships only `bin/bintana` runs `check` and `main` projects and cannot open a
  window. `cmake --install` lays all three down.
- **`Keyring.Available` is gone**; `Keyring.Provider` says which store a build
  uses (see below).
- **`lib/report` and `lib/charts` are modules.** They export `Report`,
  `ReportDocument`, `Chart` and `ChartDocument`. The constants 0.3.0 left in
  the global scope (`PALETTE`, `KINDS`, `FORMATS`, `ALIGNS` and the rest) are
  private now.
- **The helpers in `forms.js` are no longer globals.** `mixIn`, `applyNode`,
  `savableValue`, `showError`, `rememberWindow` and the rest were
  undocumented, but a program could call or replace them.
- **`Exec` looks a bare name up on the PATH the child is given, on Linux
  too.** A call with `Environment: { PATH: … }` used to have its command
  searched on the *program's* PATH there: a tool only the call's PATH named
  was `no such file or directory`, and of two tools of one name the program's
  ran. Now the call's PATH decides on every platform, a relative entry is
  read from `Directory`, and a call with no PATH of its own is unchanged.
- **`File.Relative` answers with `/` on Windows**, as on every other platform:
  the answer names something inside a tree, and Windows accepts `/`.

### Language and IDE

- **The project manifest is `project.btp`.** `project.json` becomes
  `project.btp` across the tree; a project written before the rename still runs
  from the old name, and nothing new writes it. The type is registered, a double
  click opens the project in the IDE, and `bintana`, `bintana test` and
  `bintana check` take the file as well as the directory.
- **`Application.FreeNames`** answers the names a piece of source uses and
  nothing declares, and `bintana check` reports them. Name collisions are loud
  now: a control's sealed method, a project class that hides one, and a name two
  modules export used with no `import` are refused with the place and the name.
- **`Application.Theme`** forces light or dark for the program, and the form's
  `ThemeChange` arrives with the new colours; `""` puts the desktop's back.
- **`Application.ProtectPrototype`** closes `Object.prototype` to new names, so
  a plugin cannot polyfill into every `for...in` in the program.
- A `.form` raises no handler by name while it loads: `Index`, `Text` and a
  component's `Value` declared in the file reach none of `Select`, `Change` or
  the component's own event, where the program's own assignments still do.
- **`Editor.Format`** reindents the selection or the whole file, and the IDE
  renames a local, a parameter or a class field across the project.
- **The debugger is complete**: hit counts on a breakpoint and a logpoint, a
  breakpoint inside a `Task` stopping on the worker's thread while the window
  runs, Pause reaching a spinning task, edit and continue a member at a time,
  data breakpoints on a task's objects, the value of a name under the pointer,
  the Breakpoints page, and *Debug tests* for the test under the caret. DAP is
  the one thing written down to evaluate.
- **History is a page of the side panel**, beside Changes: the commits, the
  files each touched, and the diff opened in the **Git tab** in the main panel.
  The changes list, the ticks and the commit box stay in Changes, so there is one
  sidebar and no duplicate; the tab is the diff, titled `diff: <file> (<branch>)`
  for a change and `Commit: <file> (<branch>)` for one from History, and
  fetch/pull/push are the menus'. Its bar has icon buttons for previous/next
  difference, jump to file and previous/next changed file, with the old Side by
  side/Unified toggle on the right. The old Changes and History windows remain
  as the first shape and as the suite's own.
- **The IDE's Data view**: a project's `.conn` files, a form's `Connection` part
  and a loose `.db` are one entry per path, with tables, columns, a schema and a
  SQL console. `ConnectionForm` edits sqlite and ODBC connections, and an ODBC
  password is the name of an environment variable, never in the file.
- **The report designer** drags the bands and their elements on the page, and a
  `Report` with `Input`/`Signature` is a fillable PDF form.
- A control subclass declared in the project is drawn as the runtime control it
  extends, with its own design values, without evaluating the class.
- The accessibility level is a project setting, and the IDE's check reports at
  it.

### Data

- **`Database.Odbc`**, one API for the server the office runs -- SQL Server,
  MySQL/MariaDB, PostgreSQL, Firebird, an Access file -- on unixODBC and
  `odbc32`: `Query`, `Execute`, `Script`, `Each`, `Transaction`, `Columns`,
  `Tables`, `Dialect`, and `Table`/`Cursor`/`Model` on any engine. The text
  layer is UTF-8 on unixODBC and UTF-16 on Windows, the driver's SQLSTATE is
  `Code`, and a `Decimal` stays exact where the driver reports it exactly.
  `ConnectionPart` takes `Driver: "Odbc"`, and `examples/invoices` is a billing
  screen over three models and one transaction.
- **`Database.Sqlite` completed** as the model a second driver answers:
  `Cursor`, `Each`, the language's order in a statement (`COLLATE LOCALE`) and
  an `Update` that writes only what changed.
- **`lib/datagrid`**: frozen columns, a row of totals under each column, one
  sort across both halves, groups, a rectangle of cells, copy and paste to a
  spreadsheet, and the selection and hover shared by both halves.
- **PDF**: `PdfDocument` reads (poppler) and writes (PoDoFo), encrypts with
  AES-256, `Probe.Pdf` measures without a window, `lib/pdfview` shows a page,
  `Printer.Preview` previews what `DrawPage` draws, and `PdfDocument.Sign` signs
  with a `Key` from a file, a smart card or a PKCS#11 token; `Signatures`
  verifies.
- **`Bitmap`** loads once and scales, crops, rotates and flips into new
  pictures; `Picture.Source` shows one and `Painter.Image` draws one.
- **`Cipher`** is AES-256-GCM, and `Key` loads PEM, DER, PKCS#12 and encrypted
  PKCS#8 keys.
- `examples/sales` is a year of sales in a `DataGrid`.

### Runtime and libraries

- **Transports**: `Socket`/`ServerSocket` (TCP and Unix, TLS with a CA or a
  pin), `UdpSocket` (unicast and broadcast), `WebSocket` (client and
  `Http.Server` upgrade), `SmtpClient` (plain or implicit TLS) and
  `SerialPort`, each a part a form can own.
- **`Http.Server` `req.Hold([timeout])`** lets a handler answer from a callback,
  with one `Answer`, a deadline, and a 503 when it passes.
- **`Media.Devices`** lists the cameras and `Video.Attach` shows a pipeline;
  `examples/camera` previews, photographs and records.
- **`GridRow`/`GridColumn`/`GridRowSpan`** place a child at a cell; `-1`
  follows the order, so every form written before keeps its layout.
- **`TextBox.Mask`** and **`TextBox.Completion`**: the shape of what is typed,
  and a list of words offered without restricting the text.
- **`Direction`** is left-to-right, right-to-left or inherited, with mirrored
  icons and `Start`/`End` swapped in a `Fixed`.
- **`TableView`** gained a rectangle of cells, a tree folded from the keyboard,
  `Hover`/`HoverRow`, `ScrollX`, `ColumnWidths`, `Headers`, `ColumnResize`, Tab
  leaving the grid, and `AddRows`/`NodeToggle`.
- **`lib/propertygrid`** edits an object's properties as rows.
- A control removed or freed by its own event handler no longer leaves
  `bta_emit` reading freed memory after the handler returns.
- **`Stop`, `Kill` and `Timeout` reach a job whose leader has already gone**,
  as when `sh -c "server & echo up"` leaves the server holding the output: every
  Unix child writes its pid back before `exec`, so the job's process group is
  known even if GLib has already reaped the leader.

### Platform and parts

- **On Windows the application follows the system's dark mode.** GTK's Win32
  backend never reads Windows' *app mode* (Settings → Personalization →
  Colors), so a desktop in dark mode drew every window light. With
  `Application.Theme` at `""` the runtime now reads it from the registry at
  start and again when Windows announces a change, live: open forms restyle,
  raise `ThemeChange` and `Dark` answers the new ground. `Application.Theme`,
  `--theme` and a `GTK_THEME` the user set still outrank it.
  `tests/widgets`' `ThemeWindows` holds the form to the registry.
- **The Windows installer can register what the application opens.**
  `Nsis.Script(project, out, { Files, Schemes })`, and `--file <ext>[=<name>]`
  / `--scheme <name>` on `tools/pack.sh --nsis`, register file extensions and
  URL schemes for the user. The application appears in *Open with*, takes
  over an extension only when nothing had it, and the file or URL arrives as
  `Application.Arguments[0]`. The uninstaller removes what is still its own.
  Windows' own extensions (`.exe`, `.lnk` …) and the system's and browser's
  schemes are refused. The IDE's *Windows installer…* does not offer it yet.
- **A text file saved the way Windows editors save it now loads.** Notepad,
  PowerShell 5.1 and Visual Studio can all save a UTF-8 BOM, and PowerShell
  5.1's `Out-File` and Notepad's older *Unicode* write UTF-16LE with one. A
  `project.btp` or `.form` that arrived that way stopped at
  `Unexpected token '\ufeff'` while a UTF-16 `.js` said `unexpected character`.
  `File.Load` now drops a UTF-8 BOM and decodes UTF-16LE/BE and UTF-32LE/BE
  with one, and the project, `.form`, module and `.po` loaders do the same
  through `bta_read_file`. Bytes with no BOM are still returned unchanged, so a
  Latin-1 source file and `File.LoadBytes` keep their bytes.
  `tests/widgets`' `TextEncodings` holds it with a child project whose `.btp`,
  `.form` and `.js` use those encodings.
- **`File.Watch` reports an atomic save once.** Windows' monitor answers a
  `File.Save` with a deletion followed by a change -- or with a bare `Created`
  for a path that was already there -- so a listener could close the file it
  was just told to reload. A deletion is now held for 200 ms: if the path is
  back, the pair is one `Changed`; if it is still gone, it is one `Deleted`, a
  moment later. A new file still reports `Created`, and the test runs on both
  platforms now.
- **`singleInstance` works on Windows, and a project's id becomes its
  AppUserModelID.** There is no session bus on a normal Windows machine, so
  GLib's `GApplication` left every run its own instance. The first run now owns
  `Local\BintanaSingle-<id>` and serves a named pipe; a second run writes its
  working directory and `Arguments` as one `(sas)` message, exits `0`, and the
  first calls `Application.OnSecondInstance` and raises its window. The same
  `project.btp` id is set with `SetCurrentProcessExplicitAppUserModelID`, so the
  taskbar groups the application rather than `bintana-gui.exe`; the toast's
  shortcut already uses that id.
- **Install as user application works on Windows.** The IDE now writes a
  `.lnk` in the user's Start Menu through `Desktop.Shortcut`, with the project's
  id as its AppUserModelID, the project as its argument and working directory,
  and the name/icon the dialog chose; its record lives under
  `%APPDATA%\Bintana\apps`, not beside the shortcut in the menu. A project PNG
  becomes the shortcut's `.ico`, and uninstall removes the shortcut and that
  generated icon. The notification backend no longer overwrites an installed
  application's shortcut with its generic one.
- **A privileged task is a helper project, not a root window.** `Privilege.Run`
  and `Privilege.Wait` start a `main` project declared in `project.btp`'s
  `"privileged"` array with the operating system's consent: `pkexec` and
  polkit's agent on Linux, UAC through an unelevated launcher on Windows. The
  application's own window is never elevated; the helper answers through the
  same `Exec` job (`Stop`, `Kill`, `onLine`, `onExit`) and reads
  `Privilege.Elevated`, `CanElevate` and `Invoker`. A helper that declares
  `startup` is refused before the dialog, and a `Task` cannot ask. A directory
  with its own `project.btp` is a project of its own: the application does not
  load the helper's sources, and `bintana check` knows the `"privileged"` key.
- **`Logger.Target = "EventLog"` on Windows.** `Logger` now writes to the
  Application log that `eventvwr.exe` shows: `Debug` and `Info` as Information,
  `Warning` as Warning and `Error` as Error, with the line as the message.
  Writing needs no administrator. `bintana --register-event-source` from an
  elevated prompt registers the `Bintana` source with this executable as its
  message file, so the viewer describes the event; without it the event is still
  recorded with its data and no description. The message table is compiled into
  the executable from `runtime/src/bintana-events.mc`. On Linux the word is
  refused, as `"Journal"` is on Windows, instead of becoming a file named
  `EventLog`.
- **The IDE's export and its Windows paths.** `tar` gets
  `--force-local` on Windows, so a path beginning `C:` is not read as a remote
  host, and the path comparisons in `tests/ide` accept the native separator.
  The terminal test drives `cmd.exe` and reads its prompt; the debugger matches
  a breakpoint's file one component at a time, with `/` and `\` the same on
  Windows; and a branch's upstream comes from `git status --porcelain=v2
  --branch`, since `@{u}` does not survive Git for Windows' MSYS layer. The
  `apps` prefix runs 2732/0 there and the full project 3804/0.
- **`SerialPort`**, a serial device on the main loop: `PortName`, `Speed`,
  `DataBits`, `Parity`, `StopBits`, `FlowControl`, `Line`/`EndOfLine`,
  `Data`/`Line`/`Error`, queued `Write`/`WriteLine`, and the `FormPart`.
  Linux is POSIX `termios`. On Windows `Open` is `CreateFileW` on `COM3` (or
  `\\.\COM3`) and a `DCB` for speed, data bits, parity, stop bits, flow control
  and DTR/RTS. A COM handle is not pollable by GLib, so a reader thread does
  the waiting and a writer thread drains `Write`: the window never blocks, and
  every `OnData`/`OnLine`/`OnError` still runs on the main loop. The properties,
  the `.form` round trip and the events are the same as Linux.
  `tests/serial-win.sh` exercises the data path over an HHD virtual port
  (loopback and peer); the peer mode passed five runs in a row on Windows 11
  (2026-11-11).
- **A `SerialPort` handler may close its own port.** `OnData` or `OnLine`
  could close the port and drop the last reference, and the check the delivery
  makes after the handler then read a released wrapper. The delivery holds the
  wrapper across the handler now.
- **`Tray`**, the application's status icon, with a native menu: `Show`/`Hide`,
  `Icon`, `Tooltip`, `Menu` (data with `Text`/`Action`/`Checked`/`Items`),
  `OnClick` and `OnMenu`, plus `Tray.Available`/`CanMenu`. Linux is built on
  `StatusNotifierItem` and `dbusmenu`; Windows is built on `Shell_NotifyIcon`
  with a hidden window and an `HMENU`; macOS is a stub that says so.
- **`examples/pomodoro`** puts the tray and a notification together: the window
  is only the settings, put away while a phase runs, with the time left in the
  tooltip and a notification at each change. Where there is no
  status-notifier host it waits minimised, since there would be no way back.
- **A `Video` keeps its picture when the audio endpoint cannot open.** The
  first audio-sink failure rebuilds the pipeline once with a `fakesink` and the
  audio branch off, so a virtualized Windows session with no audio device shows
  the clip silently instead of failing whole. A second failure is reported.
- **The Windows installer carries Video and PDF.** The NSIS payload now copies
  GStreamer's plugins, its scanner and its data, and poppler's CMaps, the same
  directories the portable ZIP has. Without them the installed IDE launched but
  answered `Video=false` and `PdfRead=false`; `tests/pack` asserts they travel.
- **`Exec`'s `Control` stream works on Windows.** There is no descriptor 3 to
  inherit there, so `Exec` creates a named pipe and passes its name in the
  child's `BINTANA_CONTROL_PIPE`; `bintana --debug` opens it, which makes the
  IDE's debugger and its breakpoints work on Windows. The callback, the
  one-line-at-a-time protocol, `Write` on stdin and the rule that the control
  stream ending is not the run ending are unchanged. A child of your own opens
  that environment variable and writes lines to it; Unix still gets descriptor
  3.
- **`Terminal` runs a child on Windows.** ConPTY (Windows 10 1809+) gives it a
  real console -- input, output and window size -- and libvterm turns the VT
  stream into a grid drawn by the runtime, with scrollback, colours, selection,
  `LinkPattern` and a scrollbar. `Terminal.Available` is true, the IDE's
  Terminal tab appears, and `ssh` is an ordinary interactive child. The three
  verbs mean what they do on Linux: `Stop` sends the console interrupt and
  `Kill` terminates the process and its job. A build without libvterm behaves
  as before: the class exists, draws, and the three verbs refuse naming the
  package. Linux keeps VTE.
- **A `Task` worker can import a shipped library on Windows.** A worker's
  module map hands an import over as a whole path, and the loader only
  recognized POSIX absolute paths: `C:\...\lib\xlsx\Xlsx.js` was taken for a
  library of that name and refused. A drive-letter or UNC prefix is a path now,
  so the same `import { Xlsx } from "xlsx"` works in a worker on both systems.
- **`Network.Online` can be true on Windows.** GLib's Win32 monitor only
  knows that a route exists, so `Connectivity` was `"Routed"` forever and
  `Online` never true. Windows' own internet check (NCSI, through the Network
  List Manager) answers now: `"Full"`, `"Local"` (a captive portal included)
  or `"None"`. `OnChange` still follows GLib's notices, so a program waiting
  to be online reads `Online` again rather than only listening.
- **`ZipArchive.ExtractAll` refuses what only Windows reads as more than a
  name**: a `:` (which writes an NTFS alternate data stream into another
  file), a device such as `CON`, `NUL`, `COM1` or `CONIN$` whatever its extension, a
  part ending in a dot or a space, and `<>"|?*` or a control character. The
  whole archive is refused before a byte is written, as for `../`. On Linux
  those letters are still ordinary names.
- **`Printer.Names` and `Printer.Default` work on Windows.** The Windows
  implementation asks `EnumPrintersW`/`GetDefaultPrinterW` instead of GTK's
  Unix-only `gtk_enumerate_printers`; `Printer.Send`/`ToFile` already used
  `GtkPrintOperation`, whose Win32 backend is the native dialog and printer
  driver. A machine with no printer still answers `[]`/`""`; `null` remains for
  a session that cannot ask.
- **`Keyring` on every platform.** `Available` is gone and `Provider` says
  which store a build uses: `"SecretService"` on Linux with libsecret,
  `"File"` (`0600` under `Application.ConfigDirectory/secrets/`) without it,
  `"CredentialManager"` on Windows and `"Keychain"` on macOS. The same three
  asynchronous verbs, names refused past 255 bytes encoded and a value past
  2560 bytes uniformly.
- **A notification can be clicked and can carry buttons**:
  `Notification.OnActivate = (id, action) => …`, `Buttons: [{ Label, Action }]`,
  and `CanActivate`/`MaxButtons` say what the platform delivers. Linux and macOS
  deliver the click; Windows does too, through a WinRT toast with up to three
  buttons and `Withdraw` -- the first `Send` writes the Start Menu shortcut that
  registers the project's AppUserModelID, which an unpackaged toast needs.
- **`Dialog.Font(title, [current], cb)`** is the desktop's font chooser, the
  same asynchronous bargain as `Dialog.Color`: the callback is handed a Pango
  description (`"Cantarell Bold 12"`), exactly what `Widget.Font` takes, and is
  not called when the person cancels.
- **A `Timer` can be declared in a `.form`.** The file carries it in
  `components`, the loader binds it to the form by name, and `Timer1_Tick` is
  the form's handler -- the same rule a control's event follows. `FormPart` is
  the base for a form's non-visual objects; `Timer` is the first one.
- The designer has a **component tray** under the canvas: the palette's
  `Timer`, `Connection`, `Model` and `HttpClient` create one there (or a drop
  on the canvas does), the tree lists it, the property grid edits it, a double
  click opens the handler, and a save writes `components`. A Timer is not
  started while the form is being drawn; a closed form stops its timers and
  closes its connection.
- **A `Connection` is one database file; a `Model` is one record over one
  table.** A form can carry as many Models as it needs and they share the one
  connection -- two tables do not open the same database twice. The Model
  creates its table from the record's shape on first use.
- **`examples/pulse`** puts the three together: a Timer polls a local
  `Http.Server` through an `HttpClient`, and each beat is one row in SQLite
  through a `Connection`.
- **`examples/uptime`** is the other shape of it: every 30 seconds a Timer asks
  a list of URLs through an `HttpClient` and writes one row per site into a
  `Model` over the one `Connection` -- a failure included, with status 0 and
  the reason. `Checks`, `Sites` and `Config` are three Models over the same
  `Db`; `Config` holds the interval and timeout, and the first time the
  database is created `sites.json` is imported into the `sites` table once
  (`Seeded`), then the table is the source. `Config` is edited in a
  `UptimeSettings` component with its own `.form`, shown in a popover behind
  the *Settings* button beside *Check now*: the interval and timeout are
  `DecimalBox` fields with their units inside, and the same popover lists the
  sites with Add/Remove. The `--selftest` half lives in `SelfTest.js` so the
  form reads the same either way. The rows are `Record`/`Table`, not
  hand-built SQL.

### What still differs on Windows

The same program runs on both; these are the places where it is told
something different, so a program meant for both reads them once.

- **`Exec`**: `Stop` ends the job at once (there is no SIGTERM to catch), a
  killed child's `ExitCode` is `1` rather than `-1`, and `ProcessId` is the
  `bintana-exec.exe` helper's. `Exec.Wait`'s `Output` is the child's bytes as
  written -- a console program's CRLF included -- where the line callbacks end
  a line at LF, CRLF or CR on both systems. A command that exists but that
  Windows refuses to start answers `ExitCode` 127 with a `bintana-exec:` line
  on stderr, where Linux throws.
- **`Terminal.Stop`** sends Ctrl+C, which a child may ignore; `Kill` ends it.
- **`Privilege.Invoker.Id`** is the user's name, not a numeric uid, and
  `CanElevate` is true for every user (UAC asks for an administrator's
  password when the user is not one).
- **`Notification`** ignores `Icon`, and a click that starts a closed
  application does not carry its action.
- **`Desktop.Entries`** writes `.desktop` files that no Windows menu reads;
  `Desktop.Shortcut` is the Windows word. `Application.ConfigDirectory` and
  the data directory are the same folder there (`%LOCALAPPDATA%`).
- **`Socket`/`ServerSocket` with `Path`** (Unix sockets) refuse; a TCP port
  on `127.0.0.1` is the portable road.
- **Collation**: `Locale.Compare` and `COLLATE LOCALE` follow Windows' own
  order, which is not glibc's for every accent and case.
- **Not in the Windows build this release ships**: `PdfDocument`'s writing
  half -- `Encrypt` and `Sign` (no PoDoFo), the Journal (`"EventLog"` is
  Windows' target) and the IDE's Sysprof capture.
  `Database.Odbc` is built on `odbc32` but has not yet been run against a
  server on Windows.
- **Known crash**: replacing text on the clipboard with an image while another
  program reads it can end the process inside GTK 4.24.1
  ([`docs/issues/UPSTREAM-windows-clipboard-crash.md`](docs/issues/UPSTREAM-windows-clipboard-crash.md)).

## 0.3.0 — 2026-11-04

[Compare with 0.2.1](https://github.com/getbintana/bintana/compare/v0.2.1...06cca0a74b52ecec7f3e774ec801a37ae52eedc3)

### Language

- **Modules.** A file with `export` is a module: what it exports reaches every
  other file by its bare name and the rest stays private. A name two modules
  export, used with no `import`, is refused at load; `import` chooses between
  them. `import()` and top-level `await` are refused by name.
- **QuickJS 0.18.0**, the interpreter is two to three times faster in release
  builds, and long string appends and searches are linear.
- `--strict` makes a control refuse a property its class does not have, and
  `bintana check --strict` is the project pass the IDE runs.
- Uncaught errors are shown in a window of Bintana's own with a Copy button,
  and a console program exits 1 instead of 0.
- An error a program catches carries the same sentence on every desktop, not
  GLib's translated one.

### Runtime and libraries

- **`Cancellable`.** A token shared by a `Task` stops every blocking call it
  was handed, is the last argument of the file, directory, `Exec`, `Http`,
  `Hash`, `Gzip` and `Zip` verbs, and a raised token starts nothing. A task's
  `Timeout` and `KillAfter` end a call that was handed no token; `Task.Max`
  refuses what is not a count.
- **`Locale` in a `Task`**, whole: a catalogue per thread, pinned to the
  language at `Start`, with `Compare`, `Matches`, `Number`, `Date`, `Currency`,
  `Parse`, `Text`, `Plural` and `Context`.
- **Networking.** `Network` reports connectivity, metered state and changes,
  `Inhibit` keeps the machine awake, and `Http.Client` gained `Tls: { Ca, Cert }`,
  an `Http1` option per client or call, cancellation while streaming, and a
  server body cap (`MaxBody`).
- **`Directory`** refuses a folder it cannot read with the reason, instead of
  answering an empty list; `File.Join` normalises `.` and `..`; `Dialog.OpenFiles`
  picks several files.
- **Accessibility.** `AccessibleName`, `AccessibleDescription`, `Label.For` and
  `AccessibleInfo` on every control, and an IDE check that reports a field no
  label names, a button with no words and no short tooltip, and a picture with
  no name.
- **Binding.** `Form.Record`, `Control.DataField`, `Bind(record)` and
  `Form.Source` fill a form from a record or a table and write it back, mark a
  refused field with `Error`, and `examples/bound` is the loop-free version of
  `examples/clients`.
- `Record` shapes as `.record` files, XML sequence order (`static Xml.Order`),
  XSD validation, and a `SaveXml` that no longer grows slower with every save.
- `Zip` reads and writes archives, `Xlsx` writes workbooks, `Gzip`, `Random`
  and `Hash.Hmac`/`Verify` arrived.
- `Probe.Image` measures a picture from its header with no window, and a
  drawing with no control draws its ink from the application's first window.

### Controls

- **`TableView`** filters (`Filter`, `Refilter`), reorders columns
  (`Reorderable`, `ColumnOrder`, `MoveColumn`), hides one without moving the
  numbers, declares a cell's editor (`Text`, `Number`, `Date`, `Check`, `Combo`,
  `Custom`), carries a tree's expander in a chosen column, adds rows in one
  batch, and publishes its row and heading geometry.
- `ComboBox.AllowEmpty`, `RowList.Index` waiting for its rows, and a form's
  `Activate`, `Deactivate` and `StateChange`.
- **Touch and gestures.** `MouseCancel` when a second finger arrives,
  `LongPress` with the context menu, `Screen.Touch`, and `Swipe`/`Transform`
  behind the opt-in `Gestures` property.
- A form with no frame (`Decorated`, `DragToMove`), `Popover.Show`/`Close`,
  commands as a class of their own, and menu labels in the catalogue.
- `Media.Element` builds GStreamer elements by name, links them, configures
  and subscribes to them; `Notification.Send` and `Withdraw` are there too.

### IDE

- **The IDE is modules**, every file exporting what another uses, and its
  workspace is per tab: palette, tree, canvas or editor and property grid.
- A View menu for the panels and the editor's look; snippets, folding and the
  minimap; a Problems panel that repairs what it can; the outline, completion
  and rename follow what a module exports.
- **Arrange in boxes** turns a region of a `Fixed` form into rows, columns and
  grids, keeping the names and handlers, with the editor taking the height and
  each row's gap; overlapping controls are refused and the whole arrangement is
  one undo.
- **The debugger** opens an object's values a level at a time (`expand`), stops
  where a field changes (`watch`), runs to the cursor, records logpoints, and
  *Project → Run with profiling* writes a Sysprof capture.
- **The Changes page** is a tree of ticks per file, with stage, unstage,
  discard and commit.
- **`bintana check`** runs the project pass from a shell, with `--components`
  and `--strict`; the IDE runs the same implementation.
- An about box (`lib/dialog`'s `AboutBox`), the IDE's Spanish catalogue, and a
  project's own accessibility severity.
- A project can be single-instance: a second run hands its arguments to the
  first.

### Packaging and installation

- The runtime, the IDE, the examples and the libraries install into a prefix;
  `bintana-0.3.0-linux-<arch>.tar.gz` is that tree, and the Windows job builds
  the portable zip and the per-user setup. The Windows tree now wears the
  system's title bar, starts without a console, and carries its registry and
  the Vulkan loader.
- Flatpak: the BaseApp is `0.3`, the IDE and `examples/hello` are built on it,
  and the repository publishes static deltas.
- `tests/pack.sh` holds the Flatpak manifests and this version to the one
  number in `CMakeLists.txt`.

### Documentation

- The audit was pruned to what is still owed; the answered findings are gone
  and the comparison table was checked against the tree.
- `api.json` is the public surface as data, and `tests/api.sh` holds it, the
  member descriptions and the documentation links to the code.
- `llms-full.txt` is regenerated from the pages `llm.txt` lists.
