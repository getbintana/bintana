# The IDE

The traps and decisions of this area, each with what it cost and the rule it left. [`AGENTS.md`](../../AGENTS.md) states the rules that apply to every change; this file is the evidence behind them and the detail that only matters here.

## The IDE's own tree, and the workspace per tab

**The IDE's own tree is `forms/` and `modules/`.** A form is two files that
travel together, so `MainForm.form` and `MainForm.js` live side by side in
`ide/forms/`; the loose classes -- `Designer`, `TabSet`, `Classes` -- are in
`ide/modules/`. That is the shape the IDE now creates for any project (a new
form with nothing open goes to `forms/`), and it was applied here first because
this is the biggest project there is to try it on: the root had thirty-five
files in it.

Two things follow. A path in a document or a test is `ide/forms/MainForm.js`
now; and **a folder a tool named is not a node in the project view.** `TOOL_DIRS`
in `ide/modules/Classes.js` lists the four -- `forms`, `components`, `modules`,
`po` -- and the view reads off it: a `forms` node with a `Formularios` inside it
says one thing twice. A folder the programmer organised means something; a folder
a tool named does not.

That rule used to have a second half -- *and it is not a namespace either* --
which is gone, because **no folder's name is a namespace any more**: a namespace
is what the code declares and nothing else, so there is nothing to exempt.
`namespaceHere(folder)` answers what the classes already in a folder declare,
which is what the New form dialog offers; the first class of a namespace is told
which one. See the note above it, and [`docs/ide.md`](https://github.com/getbintana/bintana-docs/blob/main/docs/ide.md#folders-and-namespaces-which-are-not-the-same-thing).

**Every file of the IDE is a module** (see *A file with `export` is a
module*). A file in `ide/modules/` says `export class <name>`, named like the
file -- `Designer`, `TabSet`, `Classes` -- and a form says `export class
MainForm extends Form`, since a form's name is what the runtime looks it up by.
What one file uses of another is exported where it is declared and reached by
its bare name, with no `import`; everything else is the file's own. It was
`Namespace("Ide")` and `Ide.Designer` until the modules plan, and the move
found what the shared scope had been hiding: of its top-level names, **100 are
exported** -- the 46 classes, the 26 forms and 28 more another file uses
(`SOURCE_LINK`, `PALETTE`, `inFolder` ...) -- and the rest are private now. The
list was taken from fork patch 16's
free names, not from a search for words, which also offered `lines`, `snap`
and `plain` -- locals of the same spelling in other files. **A name a test
reads** (`GRID`, `PALETTE_TABS`, `completionScopeNames`) is exported for that
reason, and `tests/ide/Driver.js` stays a script. A new top-level name used
from a second file wants `export` where it is declared, and the load says so
otherwise: `ReferenceError: X is not defined`, at the use.

**The IDE is written in Bintana and has no privileged API.** When the IDE
needs something the runtime lacks, the fix is a runtime feature every
application then gets — not a special case in the IDE.

The corollary runs the other way too, and is easy to forget: before writing C,
check whether the thing is expressible as a Bintana form. `AskForm` and
`ConfirmForm` are dialogs, not runtime primitives.

**The workspace belongs to the tab, and the strip is above it.** `Workspace`
(`ide/modules/Workspace.js`) builds, once per open file, everything under the
tab strip: the palette, the control tree and the design bar on the left, the
canvas or the editor in the middle, and the property grid, the events page or
the outline on the right. It is per tab because a widget belongs to one parent
and a notebook puts its pages under its own strip, so a shared panel cannot be
under it -- it stood beside the whole notebook and the strip stopped at the
editor's edge. The cost was measured with Sysprof before the choice was made:
the whole workspace is ~7 ms with an empty palette, the palette is most of it
at ~14 ms in the IDE, against the 44-211 ms a form tab already costs to open
(the canvas, the designer and the form built for real). What follows from that:
- **A widget built in code is not published on the form.** Only the `.form`
  loader does `form[name] = control`; `Container.Add` binds it for dispatch and
  nothing else. So `ide.WidgetTree`, `ide.PropGrid` and the rest do not exist
  by construction: `TabSet.placeContent` repoints them at the active page's,
  and at `null` where the page has no such half. A new per-tab widget wants its
  line there, or no handler can reach it.
- **A palette button belongs to the page it is on.** Its `On("Click")` closes
  over its own designer, so a reference held across a tab switch adds to the tab
  it came from -- which a user cannot do and a test did, until it refetched
  after the switch.
- **A named menu item cannot be per tab.** The control tree's menu exposes its
  items on the form, and a second tree's `MnuTrRename` is a name the runtime
  refuses; the three items are commands now (`ActTrRename`, `ActTrExpand`,
  `ActTrCollapse`), the bargain `CANVAS_MENU` had already made.
- **`Session` remembers the widths, not the widgets.** The per-page splits are
  rebuilt with every tab, so `Session.divider(name, fallback)` answers with the
  live value of the page on screen and falls back to the saved one, and
  `DIVIDERS` lists `PageSplit`/`CenterSplit`/`SideSplit`/`EditSplit`.
- **A tab that is a view and not a file has a name the tree does not have.**
  `git:tab` is `GitTab`'s key in `openTabs`, and `switchNow` used to point
  `FileTree.Key` at it; the strict setter refused, correctly, because the tree
  has no such row. A state with `synthetic: true` clears the tree's selection
  instead, and `Session.saveTabs` skips it -- reopening it by name would ask for
  a file the project does not have. The git view is the first of these.
- **The project panel folds to its own strip, and the half of the split stays
  under it.** `MainForm.foldSide` hides the content and keeps the half -- hiding
  the half whole would hand its room to the work area and GTK would hide the
  divider with it (`gtk_paned_size_allocate`, the one-child branch), taking the
  strip down too. The divider moves only *after* the content is out, because a
  `Split`'s half cannot be squeezed below what it holds: a `Position` of 30 with
  the tree up clamps to the tree's own minimum, and with the content hidden it
  lands on the strip's (~36 in Adwaita; the 30 is a request). The width to come
  back to is not the divider's while folded, so it is kept beside the fold --
  `side: { hidden, width }` in `session.window`, read and written by
  `Session.side`/`noteSide` -- and re-applied by `Form_Open` before the window
  is mapped. For that to work the half itself declares **no** `Width`: a
  declared `Width` on a split's child is a floor that survives the content
  going away (measured; see `docs/agents/layout.md`). Its content is
  `SideView`, the button that folds it `BtnSideHide` (in `SideHead`, beside the
  view chooser), and what takes its place is `SideStrip`: **one button per
  view, each opening its own** -- the single `BtnSideShow` it replaces could
  only bring back whatever was up. Those buttons are **built from the view
  list** and not declared in the .form, because how many there are is that
  list's answer and a .form is loaded once (`buildSideStrip`). The half is
  arranged **`Horizontal` with the strip first**, so the buttons sit against
  the leading edge and keep their natural width: measured, with the divider
  dragged out while folded the half goes 36 -> 120 and a button keeps its own
  width (arranged `Vertical` with the strip last it stretched across the half,
  which a drag made a six-hundred-pixel button).
- **The side bar's views are one list, and the chooser and the strip are two
  roads filled from it.** Each panel publishes its rows beside itself --
  `ProjectTree.sideEntries` for the tree's two groupings, `Changes.sideEntries`
  for the git page -- and `MainForm.sideViews` is the one place that lists them,
  so another panel is a page of `SideStack` in the .form plus a row where its
  class lives, with nothing in the window counting them. A row carries the
  chooser's `text` (the literal inside `Locale.Text`, where the extractor finds
  it), the strip button's `tip` and `icons` (the first the desktop really has
  wins and the IDE's own come last, so a button is never blank),
  the `page` of `SideStack` and the `show` that brings it up. `dressViews`
  fills `CmbView.Items` and `buildSideStrip` makes the buttons from the same
  rows; both roads end in `showSideView`, which remembers `side.view` -- a
  view's index, beside `ProjectTree`'s own `tree.view`, which is what the tree
  is built from. **A view is not a page**: the tree's two groupings share
  `TreePage`, which is why the strip has three buttons and the stack two, and
  `Changes.visible` asks the stack (`SideStack.Children[Current] ===
  ChangesSplit`) rather than a number in the chooser's list that a panel added
  before it would move. **The Changes page is a `Split`** -- the list over the
  commit box -- and not a panel with a fixed 72-pixel box under it: a message
  with a body is written in a box whose height the person chooses. Its name is
  in `Session`'s `DIVIDERS` and in `END_FIXED` (the box is the half that keeps
  its height, `COMMIT_H` when nobody has chosen), which is the same bargain
  `RightSplit` makes for the console. The swap itself is a `Switcher`'s and not a `Visible`
  per child: *one of these shows* is what a stack is, and it keeps the column's
  floor across the swap because it measures every page -- which is what a view
  change wants and the reason the fold above is a panel and not a page. A page
  behind still reports `Visible: true` and keeps the last rectangle it was
  given, so neither of those says what is on screen (measured;
  `docs/agents/widgets.md`).
- **And the canvas is what is left, which at the declared 1100 is 281.** The
  project's tree, the tab's controls column and its side panel each keep a
  floor, so the room a form is drawn in shrank by the panels this change moved
  under the strip -- and `tests/ide`'s `nested` phase, which asserts there is
  room *around* a 360 form, went red with this commit and stayed red for every
  commit after it, while the message said *suite green*. The window it ran in
  is whatever the test project's `ConfigDirectory` last saved, so a run that inherited
  a wider one passed. The phase sizes the window it measures in now; **a test
  about the room around something sets the room**, because the settings file
  the suite shares is somebody else's state. The same inheritance put the
  `palette` phase's property grid at 188 px after a run that left the console
  higher, so `Driver.js` deletes `session.window` at load, before `Form_Open`
  can restore it: every run starts at the window `MainForm.form` declares.

`tests/ide`'s `designer` phase holds the shape -- the strip spans, the panels
begin below it, the canvas and both panels are inside the page -- and the
whole-project count in [`docs/testing.md`](../testing.md) moves with it.

- **A focus moved from a double click is taken back by its release**
  (2026-11-25). `FileTree_Activate` set the editor's focus and the typing still
  went to the tree: the row is focused when the button comes up, after the
  second press that raised `Activate`. `Timer.After(0)` is enough -- the
  release is already queued -- and `tests/ide`'s `files` phase waits for
  `Editor.Focused` after an `Emit("Activate")`, which has no release and so
  passes either way: the deferral was found on a real double click, under
  `xdotool` on a private `Xvfb`, and only there.
- **Walk a first project at the declared 1100x720 before calling a change to
  the workspace done.** Every jump of this session -- the canvas scrolling to
  the form's right edge at the first click, the status line widening the
  window, the structure list showing two rows -- was invisible in a window
  wide enough for the whole form, which is every window the author worked in.

## Components on the tray

- **A part is not a surface child.** `Designer.parts` holds the live
  `FormPart`s; `buildSurface` rebuilds them from `root.components`, `snapshot`
  and `serializeForm` carry them, and the surface's `Children` never sees one.
  The designer creates them with `__setDesigning(true)`, so a Timer's
  `Enabled: true` is the value the file declared and no source is armed.
- **The tray is the part's place.** `PartsTray` is built per designer and put
  under the canvas (`TabSet`); it is a `Scroller` around a row of flat
  buttons, hidden while the form has none. **The row and not a `Flow`**: a
  vertical Flow inside a one-row tray hid every part after the first --
  `uptime` declares five and showed `Clock` -- so the row keeps its natural
  width and the scroller gives it a horizontal bar. A click selects, a double
  click opens the handler, and the row accepts a palette drop: `addPart` gives
  the part a free name and the tree lists it beside the controls. Dropping on
  the canvas does the same -- the gesture creates, it does not position.
- **The tree and the name checks learn both lists.** `ControlTree` walks
  `surface.Children` and then `designer.allParts()`; `uniqueName`, the rename
  collision check, delete and undo include the parts. A part selected on the
  wrong side of the canvas has no outline and no handles: `Chrome` and
  `Designer.rectOf` answer `null` for anything without `Bounds`, which is also
  what keeps the property grid the only place it is edited.
- **`FormPart` answers the property grid's five questions**, and `PropertyOptions`
  is one of them: without it the grid called a method the base class did not
  have and a click on the palette failed after the part was made. `Timer`
  declares `Properties = ["Delay", "Enabled"]` and `Events = ["Tick"]`;
  `Connection` declares `Path`, `Model` declares `Connection`, `Record` and
  `TableName`, and `HttpClient` declares `BaseUrl`, `Timeout`, `Http1` and
  `FollowRedirects`. The last three are **registered under those names** while
  their classes are wrappers (`ConnectionPart`, `ModelPart`, `HttpClientPart`):
  `FormPart.TypeName(part)` is what the tree, the tray and the save write, not
  `constructor.name`. A `Model`'s `Connection` row is the form's Connection
  parts and its `Record` row the project's records, the same list a form's own
  `Record` uses.

## Messages: a Toast, unless it must be read

**A short success or a "nothing to do" answer is a Toast** over the window:
export and package, the Windows installer, a commit, installing the user's menu
entry, nothing to tidy or translate, a translation update with nothing to ask
('N strings extracted. Updated: es.po.' -- a missing msgmerge, no catalogue yet
or lint warnings make it a Message), a class with no body, a theme class that is
not the project's. **An error or an instruction is a Message** -- the two
windows are not interchangeable: a code path, a database list, "no application
info", "no template" and every `Message.Error` are read, not glanced at.

The Toast is shown **in the form that asked**: `Show(this.ide)` in a module
whose operation belongs to the main window (`Exporter`, `Installer`, `Changes`,
`Translations`, `FormFiles`), `Show(this)` inside a dialog (`ClassForm`,
`StyleForm`). The no-argument `Show()` uses `Application.CurrentForm()` and is
for a handler; an `Exec` callback has no current form, which is why the export
and installer name the main window explicitly. `AppForm` closes before the
message can be seen in it, so its `onChanged` carries `"install"`/`"remove"`
to `MainForm`, which shows the Toast there.

`tests/ide`'s `export`, `apps`, `git`, `folders` and `forms` phases assert the
panel's text where the old `Message.Info` was.

**A task that can outlast the person's attention says so off the window.**
`MainForm.notify` asks `activeForm()` -- `Application.ActiveForm()` when that
form is `Focused`, since `ActiveForm()` alone stays the IDE's last window while
another application is in front: a Toast in that form when an IDE window is
the one in front, `Notification.Send` otherwise -- another application in
front, or the window minimized. `alert` is the same for a failure whose
`Message`/Problems row is already the answer: it adds only the notification,
never a second Toast. `Notification.OnActivate` brings the IDE forward. The
runner sets `BINTANA_TEST` and the IDE answers with a Toast, so no test can send
a real notification; `p_export` replaces `Notification.Send` for the off-window
path. Export, package, the installer, tests and a run use it; a commit and an
install are too short to be worth an interruption.

## The data view

- **The record rows are one group in the grid.** `Record` and `Source` are
  Form's, `DataField` is every Widget's, and the groups had them scattered
  between the class's own properties and Behaviour. `DATA` puts them under
  **Data**; `DataField` joins only once the form names a record, because before
  that there is no field list to offer and the row's hint says so. A control in
  a form with no `Record` keeps `DataField` where it was.
- **It is a page of the side bar and a page of the bottom panel, both built in
  code.** `Data.install()` appends the schema page to `SideStack` and the
  console page to `ConsoleBox`; `MainForm.Form_Open` calls it before
  `dressViews` and before `buildTerminal`, because both of those fill lists
  from the pages that exist. A page built in code is not on the form, so
  `consoleFocus` names it (`DataConsole`) and `Data` holds the widgets; adding
  it to `MainForm.form` instead would mean two pages of a `.form` that depends
  on the project.
- **The path is the identity of a database.** A `.conn` file, a form's
  `Connection` part and a loose `.db`/`.sqlite` file all become descriptors
  keyed by the absolute path, so `uptime.db` named by both a form and a `.conn`
  is one entry and its models are merged. The name the first one found wins;
  the `.conn` is read first so the project's resource names it.
- **A missing database is not created by looking.** `Database.Sqlite(path)`
  creates a file, so the view checks `File.Exists` and says *not created*
  instead. It also opens a connection only to read `Tables()`/`Columns` and
  closes it again; the console opens its own for a run.
  **But it is created by a statement run on purpose** (2026-11-25): the
  console refused everything on a missing file, so a new project's first table
  had to be made by a program. A statement that writes, run from the console,
  makes the folder and the file and refreshes the schema; a query on a missing
  file is still refused. And the *not there yet* sentence says the path
  relative to the project: the absolute one is one word with no space to wrap
  at, and its natural width pushed the side bar and the console apart.
- **A model is a mapping, not a schema.** `Connection`/`Model` components are
  read from the `.form` JSON, the record fields come from `Binding.records()`,
  and a model whose table has not been created is listed with that sentence
  rather than dropped.
- **`Query` and `Execute` are chosen by the first word**, with comments and
  space skipped: `SELECT`, `WITH`, `PRAGMA` and `EXPLAIN` answer rows; the rest
  answer `{ Changes, LastId }`. The first word is read here and not by a second
  SQL parse.
- **The `.conn` row belongs to `Data`.** `ProjectTree` files a `.conn` under
  *Connections*, `MainForm` keeps `selectedConnection` beside the record and
  image cases, and a double click calls `Data.openFile` -- the same
  `selected*`/`Activate` shape the other two use, so the status bar and the
  menu cannot disagree. **Editing one is the tree's menu** (*Edit
  connection...*, `MainForm.editConnection`) and a new one *File > New
  connection...*, both through `ConnectionForm`: the double click stays the
  Data view's, since looking is what a connection is opened for. A new `.conn`
  is written at the project's top because that is the only place `rowsFrom`
  looks (`<name>.conn` beside `project.btp`), and its name refuses a dot
  because a `Source` splits at the first one. The dialog opens the database
  only once `File.Exists` says it is there: `Database.Sqlite` creates what it
  does not find, and a dialog that created the program's database by looking
  at its path would be writing data the program had not.
- **`tests/ide`'s `data` phase is the guard.** It builds a real SQLite file and
  a `.conn`, adds a `Shop.form` with a `Connection` and a `Model`, presses the
  `.conn` row, previews a table, runs a query and an update, then removes the
  `.conn` and asserts the form's own Connection still names the database --
  and between the two drives `ConnectionForm` through both menu items: the
  state line, a missing file left uncreated, Cancel, a key it does not show
  kept on OK, and the three refusals of a new name. A build without sqlite
  skips it and says so.
- **The console's history, clipboard and CSV belong to the view, not the
  database.** `Data` keeps `sqlHistory` (the last twenty statements) and
  `resultRows` (what the last query answered); *History* puts a statement back
  in the box without running it, *Copy* puts `selectFor`'s query -- the
  preview's own, quotes and limit included -- on the clipboard, and *Export*
  writes `resultRows` with `File.SaveCsv`, header first. None of the three opens a
  connection: they are things done to what is already on screen. **The write
  is wrapped**: the chooser's callback runs inside a signal, where an
  exception is a traceback on stderr, so a folder that does not exist is a
  line in the console saying what the filesystem answered.

## The stack buttons

- **The design bar's two arrows step one place; they do not go all the way.**
  `ActRaise`/`ActLower` are the command names -- old ones, and the test names
  still say them -- but their handlers call `Designer.restack`, which calls
  `Widget.MoveForward`/`MoveBackward`: one sibling, from the front backwards or
  the back forwards when several are selected, so two controls do not step over
  one another. `Raise`/`Lower` remain the runtime's all-the-way verbs and are
  what the tests use to put a painted order back; the *Form* menu and both
  context menus carry them as `ActToFront`/`ActToBack`, which call
  `Designer.restackAll` and are grey at the same edges.
- **The arrows follow the control tree.** Its rows are in paint order, so the
  front is the last row: forward is `go-down-symbolic` and backward
  `go-up-symbolic`. A `Fixed` has no `Reorder` to call (`Raise`/`Lower` were its
  only order verbs), so the runtime's step moves the GTK sibling itself; a
  `Flow`, `RowList`, `Notebook`, `Switcher` and `Overlay` go through
  `bta_container_reorder` because their child wrappers are not their order.
- **At an edge the button is grey and the move is not an edit.** `canStep`
  checks the selection against its parent, and `restack` returns before
  `pushUndo` when no selected control has anywhere to go -- the same bargain the
  keyboard arrows already made.

## The lattice and the centring commands

- **The board draws the grid it snaps to.** `Chrome.lattice` is one
  `DrawingArea` over `Glass`, sized to the *form* and not to the board, painted
  with thin lines at `Designer.gridStep()` (4). One area and not a `Panel` per
  line: a 360x260 form is ninety vertical and sixty-five horizontal lines, and
  that many widgets would cost more than the designer. It is added before the
  outline bars, so selection chrome stays above it. **View > Design grid**
  hides it and shows it again; the tick is `Settings`' `designer.grid` (on by
  default), and the handler walks every open form tab, since each designer has
  its own chrome.
- **A centre works with one control; the edge commands do not.** `AlignCentreH`
  / `AlignCentreV` with one control centre it in its parent (`centreMove`), and
  with several pull every other control onto the primary's centre line. The
  edge and size commands still need two -- there is nothing to align against
  with one -- and keep the old `many` gate.
- **`Centre in form` is its parent's centre.** A control nested in a `Panel`
  has coordinates in that panel; centring it in the window would mean a
  different coordinate space. The command centres each selected control in the
  container it is in, which is the form for the usual case. The parent's
  declared `Width`/`Height` is the coordinate space, the same design-size rule
  the fixed surface uses.

## Control subclasses

- **The project's class is parsed, not run.** `Classes.classBases()` reads each
  `.js` with `Source.Symbols` -- the same parser the completion and the
  checker use -- and keeps `Super`. `controlBase(type)` follows that chain until
  it reaches a name `Widget.Available` says this process can build; `Form` and
  `Component` end it, because a form is not a control and a component is already
  the other case. Nothing from the project is evaluated, which is the condition
  this feature was waiting for.
- **The base is built for real.** `Designer.buildNode` turns `{ type: "MyList",
  properties: {...} }` into the base's node (`ListBox`) with only the
  properties the base has, builds that, and puts the original node on the
  control as `__node`. The subclass's own accessors and `design` values stay in
  the node; the serialiser writes `type: "MyList"` back because `nodeOf` reads
  `__node`.
- **The property grid reads both halves.** `Designer.subclassBase` says whether
  a `__node` target is a control subclass; `PropertyGrid.allKeys` then offers the
  live base's `PropertyNames` plus the accessors `Classes.subclassProperties`
  reads from the source. A base property is read and written on the live control
  (so `Items` draws, `Index` selects), and the node is updated in the same step so
  the next save keeps it; a property only the subclass declares lives in the
  node, and its design value is shown from `node.design` without the class
  running.
- **When the chain does not end in a runtime control, the old stand-in stays.**
  An unknown type, a base this build does not have, or a base the designer
  cannot build is still the grey `Component` node -- the file is kept, never
  rewritten to the base.

## IDE traps

- **A class verb asked about the edited project's name answers out of the
  IDE's own process unless it is handed `Sources`.** `Widget.Members(name)` and
  the event verbs resolve a bare name the way a program resolves its own -- and
  the program is the IDE, so a project with neither was offered the IDE's
  `Markdown.` (124 members) and `AskForm.` (119). Pass `{ Sources: [...] }`,
  **`[]` when the project declares nothing by that name**: with `Sources` an
  undeclared name is the runtime's or nobody's (`bta_module_runtime_owns`). It
  hid because the test asked about `Confirm`, the one library the IDE did not
  load; it showed the day the IDE named `dialog` to use `AboutBox`.
- **A library's component is loaded by `uses`, never by `sources`.**
  `Designer.newControl` registered every placed component's `.js` in the
  manifest, and a library's is absolute and outside the project: the palette
  phase of `tests/ide` left `/tmp/…/lib/gadgets/Dial.js` in the fixture's
  `sources`, and the runtime joins a source onto the project directory, so the
  next run of that project failed with `cannot read /tmp/…/tmp/…/Dial.js`.
  Nothing ran the fixture after the palette phase until *Preview* did. A spec
  with `library` set is not registered now, and the palette phase asserts the
  manifest is left alone.
- **A preview is a second child, not a second `Run`.** `Runner.preview` keeps
  its own `previewJob` and never touches `ide.running`, the console's contents
  or `job`: Stop, the debugger and the run's error-to-line all read those, and
  a form looked at while the program runs must not take them over.
  `MainForm.leaving` stops it, since nobody is left to close its window.
- **A test run is a child too, and Stop is its Stop.** `Tests.running` is
  `job.Running`, `MainForm.stopRun` and `leaving` call `Tests.stop()`, and
  `ActStop` is enabled while either a program or a test run is going. Without
  it a test that never answered could only be ended by quitting the IDE, which
  left the child behind as well.

- **A row's tooltip is set on every sync, so where the editor is built is not
  where it goes.** `sync()` writes `editor.Tooltip = because || this.rowHint(key)`
  on every pass -- and it says so, that it would overwrite what the editor was
  built with. A row that has something to say for itself says it in
  `rowHint(key)`, which is where `Style`'s hint lives. The tooltip of a
  `DataField` row -- which record its fields come from, and whether the field
  it holds is one of them -- is one of those.
- **The IDE is a project, and a project does not have `Object.keys`.** The
  hatches take it away, and the table of what replaces what is in
  `runtime/src/bta_runtime.c`: `Dictionary.Keys(bag)` is the replacement, and
  `Object.defineProperty` is "a get/set pair declared in a class" -- so the
  way to change a prototype is a class of accessors mixed into it, which is
  what the prelude does at load time.
- **A regular expression says where it matched; `api.json` does not say so.**
  `Regex.Match` answers a `Match` with `Index` and `Length` -- a walk that
  continues from a match starts at `m.Index + m.Length` -- but a `Match` is not
  a global, so it is not in the manifest, and an audit that read the manifest
  filed it as missing. Read `runtime/js/rad.js` (or the reference page) before
  believing a JavaScript class has no member.

- **A form is asked whether it is closing, and the answer is a return value.**
  `on_close_request` in `bta_controls.c` hands back what `Form_Close` returned, so
  **true keeps the window open** -- `KeyPress`'s convention, and returning nothing
  (which is every handler written before this) lets it go. It governs `Close()`
  as much as the X, so a Cancel button, Escape and the frame's button are one
  road. What a handler must not do is close its own window again from inside
  itself; `Application.Quit`, or a `Close()` from the dialog's answer, are a
  return to the main loop away and are fine. This is what `PoForm` and the IDE's
  own quit are built on -- both used to have to choose what the *ungovernable*
  path did, and both chose differently.
- **Selecting a row must never start a process.** A tree selection moves with the
  arrow keys, so "open it when it is selected" -- which is what the IDE does for
  every file -- would spawn a translation editor once per row walked through. A
  catalogue is opened on `Activate` (double click, or Enter) instead, and the
  status bar says so, because a click that appears to do nothing is worse than
  either. That also means it is never *open*, so the tree's menu could not act on
  it the usual way: `selectedCatalogue` is what the left button pointed at, kept
  separately from the open file and released the moment anything else is chosen.
- **A right click does not move a `TreeView`'s selection.** So a context menu item
  that aims at the row it was opened over acts on a *different* row — whichever was
  selected last. The IDE's tree menu acts on the file that is **open** instead,
  which is what the File menu's Rename and Delete already did; the left button is
  what opens, so *select then ask* is the gesture. Found by right-clicking a form
  and getting a menu greyed out for the previous selection.
- - **The project tree's filter prunes after building and does not filter while
  adding.** `ProjectTree.node` is the one door every row goes through (it records
  each row's parent and label, because a `TreeView` cannot be asked who a node's
  parent is), and `prune()` removes what does not match and calls `ExpandAll`. A
  match keeps its whole subtree and the way up to it; a removed key must leave
  `byKey` **and** `labels`, or `Git.markTree` calls `SetText` on a row that is not
  there. `TxtFilter_Change` fires while the `.form` loads, before `projectTree`
  exists -- the *field initialiser does not beat the load* trap -- so it asks.
- **The control tree's filter (`TreeFind`) is per tab and its state is the
  designer's.** The box is built in `Workspace` beside `PropFind` and repointed by
  `TabSet.placeContent`; `TreeFind_Change` hands the text to `designer.tree`
  (`ControlTree.setFilter`), which keeps it, folds it into `shape()` so a changed
  filter rebuilds and an edit does not, and skips what neither matches nor holds a
  match. A match keeps its subtree.
- **Every control in the designer has a name**, because everything finds it by
  one: the control tree's keys (`TreeView.Add` refuses an empty key, and the
  tree stopped building), the grid's title, a rename, a handler, the agent
  port's `control`. The palette and a paste name what they make; a `.form`
  written by hand may not (`bintana-math-papper` had twelve nameless
  `Separator`s), so `FormFiles.nameUnnamed` names those where `TabSet` reads
  the file -- after the class, past what the file and the sibling `.js`'s
  handlers hold -- and the tab is unsaved until they are written. A
  synthetic key in the tree alone was tried (2026-12-16) and left every other
  lookup by name blind to the control. `bintana check` warns of the same.
- **The options buttons beside both filters are commands, never named items.**
  The project tree's is declared in `MainForm.form` (`BtnFtOptions`, `Menu` of
  `ActFt*` actions, popped by `BtnFtOptions_Click`); the control tree's is
  `Workspace.treeOptions`, one per tab, whose `Menu` (`TREE_OPTIONS`) is assigned in
  `bind()` because a menu needs the page to be in the window, and whose click is an
  `On` closing over its own button. A named item would be a second `MnuX` per tab.
- **`TreeView.SetTooltip(key, text)` is per node, and the project tree puts the
  path there** (`ProjectTree.tip`), left off where it would repeat the label. It is
  not translated and it costs the rows one `gtk_widget_set_tooltip_text` on bind --
  which also has to *clear* it, since rows are recycled.
- **Filters are not remembered, and Escape empties them.** `openProject` clears
  `projectTree.filter` and `TxtFilter`; `TxtFilter_KeyPress`/`TreeFind_KeyPress`
  empty the box and hand the focus to the tree. `Ctrl+Alt+F` and `Ctrl+Alt+C` focus
  the two. The control tree keeps the **selected** control on the tree whatever the
  filter says (it is part of `shape()`), and `sync()` refreshes first when a filter
  is set, or a control picked on the canvas that the box hides has no row.
- **No tab open is a state with a message, not an empty room.** `TabSet.render`
  hides the strip when `Tabs.Count` is 0 (a notebook with no page still takes
  space) and shows `EmptyBox` in its place -- declared in `MainForm.form`, visible
  by default because the welcome page is the first state and `render` has not run
  then. `tests/ide`'s *nothing in the work area is showing* assertion exempts it.
- **A side by side diff is not two files side by side.** The viewer showed the
  old version on the left and the new one on the right, scrolled together, and
  that is genuinely useless: nothing says which lines are the change, and after
  the first added line the two columns are off by one, so the locked scrolling
  lines up code with unrelated code. What makes it a diff is the padding -- a
  `Gap` row facing every added line -- and the paint. `Diff` reads git's own
  unified output for both; it never computes a diff, and the reason is worth
  keeping: the pair a viewer is handed can be four thousand lines, and an LCS of
  that is a table of sixteen million cells.
- **git names a file from the root of the repository; the IDE names it from the
  root of the project.** They are the same sentence only when the project *is*
  the repository, which is what every test and every hand-run had been. Open
  `examples/clients` -- a project inside *this* repository -- and git says
  `examples/clients/ClientsForm.js` where `openInTab`, the tree's keys and
  `Path.Join(project, …)` all say `ClientsForm.js`. Nothing errors: the tree
  marks nothing because no name ever matches, and the diff's worktree pane comes
  up **empty**, because it went looking for
  `<project>/examples/clients/ClientsForm.js`. `Git` keeps git's own answer
  (`rev-parse --show-prefix`) and crosses the boundary in `strip`/`full`; and
  every listing carries `-- .`, since a repository can hold more than this
  project and the panel must not offer to stage somebody else's folder.
- **The designer's surface stands in for the form, so a form property it must
  answer to has to be copied onto it by hand.** `buildSurface` applied
  `Arrangement` and nothing else, so a form declared `Horizontal` with
  `Spacing: 12` was drawn with no gap at all -- the grid said 12, the canvas
  showed 0, and the running form was right. `Margin`, `Padding`, `Font`,
  `Radius`, the colours and the rest were in the same state. `FORM_LOOK` in
  `Designer.js` lists what the surface wears; `applyFormLook` applies it after
  the arrangement on every rebuild (a missing key goes back to a fresh
  control's value) and `setFormProperty` for a later edit. `Style` is
  deliberately not in the list: the surface's own `Style` is `background`.
  **`Margin` and `Padding` are one padding here** (`formBox`), on the surface
  *and* on Glass: the runtime puts both inside the window, a real `Margin` on
  the surface left a ring of the board's colour that made the grips look off
  the corner, and the surface's room is its content box (`ClientBounds()`;
  `Bounds()` answered it until 2026-11-28), so a surface padded alone put
  every selection outline padding-pixels off its control (558 against 598 with
  40). **`Border` insets too and its width is part of `formInset()`**: a CSS
  border shrinks the content box exactly like a padding, so the surface wears
  the border, its own padding is the inset *less* the border, and Glass wears
  the whole inset as padding and no border -- the same border drawn twice with
  alpha would come out darker. Without that the outlines landed a border-width
  off and the far grips two of them (measured with a probe: content 100x100 in
  a 200 board). A sum past the 1000 a `Padding` carries per side is clamped, so
  a form the runtime accepts still opens. **The grips go on the corner that is
  drawn, not on the declared size**: contents that cannot get narrower keep the
  window bigger than asked, so `layoutFormHandles` reads the surface's
  allocation plus `formInset()` and looks again (`settle`) until it stops
  changing (nothing announces that allocation). A test that sets a form size
  drives the grid's editor, not `setFormProperty`, which does not relayout the
  chrome by itself. A new form property that changes layout wants a line in
  `FORM_LOOK`.
- **`refresh()` runs on every keystroke, so nothing in it may spawn a child.**
  The IDE's `refresh()` is called from typing, from selecting, from every tab
  switch; asking a tool a question there costs a process per event. `Git`'s
  branches were already filled in `refreshGit()` for this reason, and the
  remotes joined them: *is there anywhere to fetch from* reads `remoteNames`,
  which the last refresh worked out, and never `git remote`. The general shape:
  anything in `refresh()` must be a field somebody else filled.
- **The chrome looks several times for a size that moved** (`Chrome.settle`: 30 ms
  and doubling, five looks). Nothing raises an event for a rectangle that
  changed, and the one look it had ran before the frame when the loop was held:
  the grips stayed on the old corner for good (CI's sanitizer; reproduced by
  holding the loop 150 ms after the edit, still wrong 8 s later).
- **The form's resize grips encode the selection, and a tab just opened has no
  allocation to draw them on.** Grey while a control is selected, the selection's
  blue when the form is, and no line along the form's edge: always-blue grips made
  the form read as selected beside a selected control. `Glass` has no allocation
  on the first frame of a new tab, so the grips drew nothing until something
  moved -- the layout asks again until there is one (the `Chrome.position` rule).
  The side panels' titles are `heading` labels from `Workspace.titled`; `text`
  arrives already through `Locale.Text`, since the literal has to be at the call
  site for the extractor.
- **The IDE has a sheet of its own, and it is for the class a theme cannot
  name.** `ide/app.css` is found by name beside `project.btp` -- the source
  tree and the installed tree alike, `ide/` being copied whole -- and
  `tests/ide` has it symlinked beside the forms, so the suite runs the IDE
  dressed as it ships. Today it dresses one thing: the property grid's group
  headings, which wear the theme's `heading` (the type) plus the IDE's own
  `prop-group` (the band over the group), with `HAlign Fill` so the band spans
  the row. `titlebar`/`default-decoration` were the first attempt and are the
  desktop's *window* chrome -- backdrop handling and decoration metrics -- not
  a section band, which is what a class of our own is for.
- **The designer held a control at 0 on the near edges and at nothing on the far
  ones.** Every move was `Math.max(0, x)`, so with a `Padding` on the form (or a
  panel) a control could be dragged, dropped, nudged or grown past the right and
  bottom of the content box, and the running form clipped it. `keepInside` in
  `Designer.js` is the one place that knows the room (`parent.Bounds()` is the
  content box, whose origin is X=0) and all five roads go through it -- drag,
  handle resize, `dropInto`, `dropControl`, and the arrows. A room that is not
  laid out yet (0x0) is no limit, and a control bigger than the room stays at 0.
  `tests/ide`'s `palette` phase asserts the keys and a drag past the corner;
  **a new road that moves a control has to ask `keepInside` too**, or it is the
  sixth hole. The align-to-anchor moves (`Designer.js` near `anchor.X + at.x`)
  still use only `Math.max(0, ...)`: they line a control up with another, so the
  far edge is the anchor's problem.
- **The surface is a box when the form says `Vertical` or `Horizontal`, and
  three roads treated it as `Fixed` regardless.** `examples/notify` (an
  `Overlay` filling a `Vertical` form) could not be dragged below the 520x380
  it opened at, though the running form goes down to 356x209. (1) Resizing the
  form ran `adaptChildren` on the surface: a child with no alignment (`Auto`)
  keeps its size there, and `Resize` turned the *allocated* 520x380 into a
  request -- a minimum. (2) `snapshot()` and (3) `serializeForm()` passed
  `nodeOf(c, true)`, and `parentIsFixed` makes `collectProperties` skip the
  `SizeRequest()` check, so every top-level child of a box was written with the
  size it was drawn at: an undo applied it, a save put it in the file. All
  three ask `isFixed(this.surface)` now, as the nested case already did. A
  `.form` saved before the fix still carries those numbers; the IDE cannot tell
  them from declared ones. `tests/ide`'s `projects` phase (the `Elastic` form)
  asserts the shrink, the undo and the save -- and that block used to edit
  `Bar`'s `Width` while believing it edited the form's, because the outline
  check before it left `Bar` selected.
- **The IDE's menu entry is `<id>.devel.desktop`, because `<id>.desktop` is the
  Flatpak's.** A desktop file's name is its desktop-file id and a user-level one
  wins, so installing a project from the IDE under its bare id hid the packaged
  application of the same id and the menu started the source tree. The window
  is still matched by `StartupWMClass` (the id), and an entry an older IDE left
  under the bare id is found by `X-Bintana-Project` like any other, so Update
  moves it and Uninstall removes it. `Apps.entryId` is the one place the
  name is decided -- the dialog's state line asks it too.
- **Checking the event name against `EventNames()` found a handler the IDE had
  been installing on controls that cannot raise it**, which is the whole argument
  for checking it in one sentence. `PropertyGrid.bindEditor` wired
  `Prop_<Key>_IconClick` on **every** editor in design mode, and two of the three
  shapes `makeEditor` builds there have no icon in the field to click: the
  `ITEM_OF` drop-down is a `ComboBox`, and a design *number* is a `TextBox`
  deliberately given no sample button. Under dispatch by name those were two
  properties written onto `MainForm` that nothing would ever look up -- no error,
  no warning, and no way to find them short of reading both functions together.
  `On` threw on the first one, naming the fourteen events a `ComboBox` does
  raise. **The guard is asked of the icon** (`editor instanceof TextBox &&
  editor.Icon`) and not by repeating `makeEditor`'s condition, so the two cannot
  drift.
  **And the guard was put on one branch of two.** The other wired the chooser
  by the key's *name* -- `Icon`, `Columns`, `Style` -- and `Grid.Columns` is a
  number, so it gets a spin: selecting any `Grid` threw out of `On` and left the
  grid half built. The pickers ask the icon now too, and `tests/ide`'s `forms`
  phase selects a grid. **A key's name is not its editor's shape**; ask the
  editor.
- **What the IDE kept dispatching by name is exactly what is not a widget.**
  Nineteen sites in seven files became `On`; what is left is three, all menu
  items -- `MenuBar`'s leaves and `PropertyGrid`'s sample entries -- because a
  GTK4 menu is a model and an item has no note to carry a handler on. So
  `MenuBar.clear()` still exists and is half of what it was (the `_MouseDown`
  line went with the entries, which are `Label`s), and `bar.owned` now holds menu
  item names only. `tests/ide` still drives one of those by name
  (`ide[`${leaf}_Click`]()`), which is the assertion that the named road is still
  there for the half that needs it.
  **The sample menu could not be converted and had to be fixed in place.**
  `pickSample` rewired nine `PropSample<N>_Click` on every open, each closing
  over that click's editor and key -- so the set left on the form held the editor
  and the control of whichever field was sampled last, for the life of the
  process, with no `delete` anywhere. It is wired **once** now and reads
  `this.sampleKey`. A handler that cannot live on a widget has to be given a
  target it looks up rather than one it closes over.
- **`AddNode` parents a control before it applies its properties**, so a value the
  runtime refuses throws with the subtree already half built. Anything that
  catches that -- the designer, which stands in for what it could not build --
  has to take the leftovers out first, or the stand-in's node and the controls
  that did get built are both written to the file. The IDE's own `MainForm` went
  through one save and came back with six controls duplicated.
- **...and `AddNode` builds the node *and its whole subtree* in one call, which
  makes a failure land on an ancestor.** The designer caught the throw for a
  component it cannot instantiate while the panel around it was being built, so
  the panel became the stand-in and its siblings were deleted: opening
  `examples/qr/QrForm.form` was a board with one grey `[Panel TextPage]` and
  nothing else on it, and the save was innocent (a stand-in carries its node),
  which is why it read as "the IDE cannot open this form". `buildNode` builds
  one level at a time now -- `parent.AddNode({ ...node, children: [] }, true)`
  and then recurses -- so the stand-in replaces exactly the node that failed.
  `tests/ide`'s `forms` phase has the nested case.
- **...and `Serialize` writes a stand-in as the `Component` it is drawn with.**
  `nodeOf` hands back the node a stand-in carries, and it was only asked about
  the surface's own children: for anything else it called `Serialize`, whose
  walk is the runtime's and knows nothing of `__node`. So a `Report` inside a
  scroller came back from the first *edited* save as `"type": "Component"`,
  tinted, with the drawing's `Arrangement` and `Spacing` -- and the application
  lost `Paper` and `PageCount`. The undo snapshot and an `Arrangement` change
  called `Serialize` directly, so there even a component on the form itself
  turned into a plain `Component` that the next save wrote down for good.
  `standInsBack` walks the node `Serialize` wrote beside the controls and swaps
  each stand-in's entry for its own node (a notebook's strip widgets included);
  the runtime still decides which children are written. **Anything that writes
  the surface goes through `nodeOf`, never `Serialize`.** The existing test was
  green throughout because it saved a clean tab, which writes nothing: the
  `forms` phase now edits first, and undoes, redoes and rearranges.
- **A cut and a paste is a move, and keeps the name.** The clipboard of a cut
  carries `cut: true` and the form it came from; `Designer.keptName` hands the
  name back unless a control on screen has it (the second paste of one cut is a
  copy) or the paste lands in another form whose `.js` answers for that name.
  The handlers that stayed in the `.js` are the point of keeping it, so a cut
  deletes quietly (`deleteSelected(true)`, no *orphaned handlers* line).
- **Whether a word is a variable is a question for the compiler, and it can be
  asked from here.** `Refactor.renameLocal` took every word of the function, so
  `this.name` and a key moved with the local and `{ size }` lost its key. A text
  scan cannot tell an object from a block or a key from a ternary, and it does not
  have to: `roleOf` puts in place of the word a spelling only one of them accepts
  (`"k": k0` for a shorthand) and `Source.Check` answers. `proven` then gives each
  group of uses a name nothing has and compares `Source.FreeNames`, so a wrong
  split is a refusal. **It has a blind side**: an exported name taken for a local
  leaves nothing undeclared in its own file (`PALETTE`, declared on the line of an
  arrow), which is `keepsTop`. What proved it was not the cases thought of but
  renaming 5915 locals of `lib/` and `ide/` in a copy and running every suite on
  that copy; the first pass of it found `PALETTE`.
  A form's rename (`classIn`) asks the same `roleOf`: it was a `\b` pattern over
  the whole `.js`, and a form called what its table is had its query rewritten.
- **Two methods of the same name in one class: the later one wins, silently.**
  `MainForm` had two `renameSelected` four hundred lines apart -- one renaming the
  open file, one renaming the selected control -- so F2 renamed a control and the
  file rename was dead code. Every test about renaming passed, because they all
  called `renameForm` directly and never went through a menu. In a 2000-line class
  this is easy to do and impossible to see; `grep -c "^    <name>("` before adding a
  method, and drive the *menu item* in a test, not only the method under it.
- **Moving a method out of a class is only half done until the old one is gone,**
  and this is the same trap wearing a hat: `MainForm` keeps a one-line delegation
  per method that left (`formOf(f) { return this.classes.formOf(f); }`), so a
  leftover definition of the same name further down would win over the delegation
  and the helper would sit there unused. `grep -n "^    <name>(" ide/*/*.js` should
  answer exactly twice -- once in the helper, once as the delegation.
- **`Form_Close` closes by returning, so the X never reaches `quit()`.** A true
  answer keeps the window open and a falsy one lets it go -- so the path with
  *nothing to ask* closes without calling anything, and anything owed on the way
  out that is only written in `quit()` is owed on the commonest way out and never
  paid. `MainForm.leaving()` is the list both doors pass through (the terminal's
  shell, the session); put new work there and not in `quit()`. Found by reading
  the settings file after a real session and finding nothing in it -- no test
  could have failed, because the test drove `quit()`.
- **Write the thing that cannot fail first, and let the fallible follow-up
  report.** Project settings renamed the metainfo *before* writing
  `project.btp`: a metainfo that would not parse threw out of the accept
  callback with the dialog already closed, losing every edit, and a refused
  field left the file renamed to an id the manifest never got. `apply()`
  answers whether it wrote, and the metainfo follows only a written one
  (`Manifest.followIdentity`), carrying `<name>` along with the id -- a renamed
  project used to leave `<name>` behind and `Package.Write` then refused.
- **An operation that renames a file the IDE may have open renames the tab
  too.** `Metainfo.rename` deleted the old file while its tab kept the old
  path, and saving the tab wrote it back beside the new one, old id and all --
  two metainfo files, and `Metainfo.find` free to pick the stale one. `FormFiles`
  already did `renameTab` + `reloadFromDisk`; `Manifest.metainfoMoved` is the
  same pair. A rename onto a file that exists is refused, and only a stock
  `<icon>` is rewritten -- a `remote` or `local` one is the author's.
- **`--` is not literal: git still globs what follows it.** Discarding
  `data[1].json` also restored `data1.json`, silently and with no undo.
  `Git` passes `--literal-pathspecs` on every call; a new git call built
  outside `run`/`remote` has to carry it too. An untracked folder is one
  porcelain row (`?? d/`) and `File.Delete` takes only an empty directory, so
  discarding one threw halfway -- it goes to the trash now, like every other
  delete the IDE makes. **And the panel reads `status -uall`**, so a folder git
  has never seen arrives as the files inside it: a row nobody can tick, open or
  ignore is not a row. The folder-shaped discard path stayed -- a path that
  names one can still be handed in, and the panel is not the only caller.
- **An ignore entry is a pattern and the path is not.** *Add to .gitignore*
  writes the path into **the project's own** `.gitignore` (made when there is
  none) as `/` plus the name: anchored, so a root file does not also ignore
  every file of that name below it; with `\ * ? [ ]` escaped, so
  `data[1].json` does not take `data1.json` with it -- the pathspec lesson one
  file over; and inside the project, so a repository holding several never has
  a file beside it edited. The suite asserts the effect and not the line: the
  ignored file leaves the list, its neighbour with the glob-ish name stays, and
  asking twice writes one entry.
- **`restore --staged` needs a `HEAD`, and a repository with no commit has
  none.** Taking a file out of the index on a fresh repository answered
  `fatal: could not resolve 'HEAD'` -- measured, in the first repository the
  Changes panel was used on, where the tick flipped back and a line landed in
  the log. `Git.unstage` asks first (`rev-parse --verify -q HEAD`) and uses
  `git rm --cached -f -r --` there: `-r` for a record naming a whole new folder,
  `-f` for a file edited after the `add` (git refuses that one otherwise), and
  `--cached` so the worktree file stays. Any other verb that restores *from
  HEAD* has the same hole, and `git diff --cached` does not: it compares
  against the empty tree and works.
- **`File.Load` cannot say a file was not UTF-8; it answers U+FFFD.** An IDE
  that saved what it read destroyed every Latin-1 accent. The test is
  `Bytes.ToText()` throwing, not a search for U+FFFD (a file may hold one). A tab
  with `state.foreign` is read-only and every writing road refuses it -- save,
  save all, `rewriteSource`, recovery -- so a new road that writes a tab asks
  `state.foreign` first. **And one that writes a file nobody opened asks
  `TabSet.refuseForeign(project, names)`, about every file it will write and
  before the first**: a rename moved the other files and skipped that one, and
  F2, a class placed by a form, a handler written from the designer,
  `project.btp`, a `.record`, a `.conn`, `app.css` and a `.po` went through
  `File.Load`/`LoadJson`/`Locale.Read` and came back with `U+FFFD` for each
  accent. `Check.applyFix` (`bintana check --fix`) asks the bytes itself.
- **A handler is `<name>_<one event>`, never `<name>_\w+`.** `\w` takes `_`,
  so renaming `Btn` moved `Btn_Ok`'s `Btn_Ok_Click`, and `Btn` read as taken
  because of it; renaming also clears undo, so it could not be taken back.
  `handlersIn`/`renameHandlers` take `designer.eventsOf(control)`.
- **A design tab behind another has a live designer, and it is what saves.**
  Setting `state.root` alone was invisible: `loadActiveState` loads nothing by
  design, so after a rename or a retype, saving that tab wrote the old `.form`
  back beside the new one. Go through `TabSet.setRoot`, which marks the tab
  `stale` so it reloads when shown -- and never load a background designer
  directly, since it would drive the shared side panel.
- **The suite's temp directory may have no trash, and the old delete hid it.**
  `File.Trash` fails where it has none, so every *Delete from project* in
  `tests/ide` fell through to a permanent `File.Delete` without a word -- the
  very thing the comment above `deleteFiles` said it never did. It asks now
  (*Delete permanently*), and a test that deletes goes through
  `deleteAnswering()`. Whether a trash exists is the machine's, so a test of the
  no-trash road fakes `File.Trash` rather than relying on it.
- **An unanswered recovery offer outlives its dialog.** Closing it with the X
  means *later*: the tick used to find nothing dirty and forget the snapshot
  while the dialog was still asking. The tick and every door out keep it now,
  and it rides along in every snapshot of that project until Recover or
  Discard -- so a phase that opens a project with a pending snapshot leaves the
  offer held for the phases after it, and one that asserts exact snapshot
  contents calls `ide.recovery.drop()` first. **And "Recover" answers only
  for what came back**: a file of the snapshot that no longer opens (deleted,
  renamed, become something else) used to be dropped with the rest, its only
  copy gone and the log saying "Recovered 1 of 2". What did not reopen stays
  as the unanswered offer and a `Message.Warning` says so; Discard lets it go.
- **Save All does not write over a file somebody else changed.** The reload
  bar is shown for the tab on screen only, so a `git pull` under a tab in the
  background was undone by Save All without a word. `saveAllDirty` skips a tab
  with `changedOnDisk`, brings the first such tab to the front where its bar
  is, names them in a warning and answers `false` -- so *Save all and quit*
  does not quit. Saving that tab from its own tab, or hiding the bar, is the
  answer; `save()` on the active tab still writes, since its bar is in view.
  **What has no bar in view asks the disk itself**: `ide_save` refuses
  (`TabSet.wouldSaveOver`; the watch may not have spoken yet) and `PoForm` puts
  a question, so its `save` and `saveUnsaved` take what to do next (2026-12-28).
  Hiding the bar notes what is on disk as seen, or the next look finds it again.
- **Quitting asks about windows that are not tabs.** `Application.Quit` asks
  no window, so the catalogue editor's unsaved work went with Ctrl+Q while
  `confirmQuit` counted tabs only. It counts `PoForm.unsavedFiles` too, and
  *Save all and quit* saves both halves before deciding. A new window with
  unsaved state of its own needs the same two lines.
- **Discard is asked in one place.** `Git.askDiscard` is the question for both
  the Git window and the Changes panel, and it counts only what the worktree
  holds (`worktree`): the window's copy had drifted and counted files whose
  change was only staged, where `git restore` does nothing. It asks git, at the
  question and at the answer, and not `stateOf`: a file committed from a terminal
  was still new there, and was deleted (2026-12-28).
- **`ide_set_method` finds the body after the parameters close**, over
  `Lex.blank`: the first brace was the default's in `Open(opts = {})`. A body
  that would break a file that compiles is refused (`setMethodBody`, 2026-12-28).
- **The IDE does not chase editing from two sides at once.** A project is edited
  in the IDE, by an agent through its tools, or wholly outside it. The reload bar,
  the catalogue editor's question and Discard are where that line is.
- **`-z` rename records carry two paths in either column.** Consume the old
  name and still read both letters: filing `R?` as staged-only hid the edit in
  an `RM`, which could then be neither staged nor discarded. And **push asks
  where** when the branch follows nothing and there are several remotes --
  `--set-upstream origin` was a guess that failed on a repository whose only
  remote had another name.
- **A first commit with no Git identity was silent.** `git commit` failed with
  the two `git config --global …` commands in its output, and the IDE put that
  output only in `Salida`; the Commit button stayed there, looking like it had
  done nothing. `Changes.commit` now raises the runtime's selectable message
  with Git's own words when `user.name`/`user.email` is the fault, so the
  commands are on screen and can be copied. The test replaces `ide.git.commit`
  with that failure and asserts the message, without needing a machine whose
  Git has no identity.
- **A `force` flag on a close is a decision nobody asked about, and five
  roads were taking it.** `closeByName(name, true)` skips the dirty question,
  which is right *after* a question -- and Close all, Close others and
  `openProject` called it with none, so opening a recent project dropped
  unsaved work in this one without a word. The same afternoon found the other
  shape of the same loss: writing a handler, renaming a control and renaming a
  form all rewrote the `.js` **on disk** and then `reloadFromDisk`'d (or
  ignored) the open tab, so text typed there and not saved was replaced, or a
  stale tab saved `class Form1` back over the rename. The rules now:
  **several tabs going is one question** (`TabSet.whenSettled`, which
  `closeMany` and `MainForm.leaveProject` ask); **every door out of a project
  asks before anything moves** (`leaveProject` on Open, Recent, New and Clone
  -- inside `openProject` is too late, since a new project has moved `project`
  to write its first form); and **a change the IDE makes to source goes to both
  copies** (`TabSet.rewriteSource`: the file, and the open editor with its dirty
  state kept) or, for a new handler, into the live editor as one insertion that
  undo takes back. `reloadFromDisk` on a tab is only for a tab known clean.
  `tests/ide`'s `unsaved` phase drives each road; against the old code ten of
  its assertions fail before a missing dialog stops the phase.
  **And the recovery snapshot is an answer too**: it went only in `quit()`, so
  saving and closing with the X within thirty seconds left it behind to offer
  older text back. `leaving()` forgets it when nothing is dirty, and
  `leaveProject` forgets it once the question is settled.
- **A `design` key that is not a property makes `AddNode` throw, and the control
  silently becomes a stand-in.** The designing branch applies the block *over*
  `properties`, so `"design": { "Item": "Chip" }` on a `RowList` does not do
  nothing -- it raises, `Designer.buildNode` catches it, and a real control turns
  into a grey `[RowList]` box. That is why what a list draws is the node's own
  `item` key beside `design` and not inside it. It is also the good case: a typo
  in a design block cannot be a value that quietly never applies.
- **An uncaught error is shown in a window of Bintana's own, and C only asks
  for it.** `showError(message, stack)` at the end of `forms.js` is built out of
  the controls an application uses -- a generic title, a header with the
  message, the backtrace apart in a monospace `TextEditor`, **Copy** (which
  copies the message and the stack and says *Copied*) beside **Close**, which is
  also Escape -- and `show_error_window` in `bta_runtime.c` calls it through
  `bta_forms_hook`: forms.js hands it over with `formsHooks`, and it is no
  longer a global name.
  Two things hold it together. **It is one at a time in JavaScript**
  (`errorWindowOpen`, put down by the form's `Close`), because `reporting_error`
  in C is down again the moment the call returns; a handler that throws on a
  timer would stack a window per tick without it. And **the `GtkAlertDialog` is
  still there as the fallback**, with the same two buttons: the error that stops
  a program before `forms.js` has run (`bta_report_fatal`) has nothing else to
  be shown in, and one thrown by `showError` itself is consumed and answered by
  the alert rather than becoming a second error. The words are not translated: a
  prose position the runtime owns has no catalogue. It is a lower-case function,
  so it is not part of the surface -- do not make it a class a project could
  declare over. **`forms.js` is baked into the binary**, so changing it needs a
  rebuild, and a stale `build/` can hide that: if the repo moves,
  `build/CMakeCache.txt` names the old directory and CMake refuses it
  (*different than the directory ... where CMakeCache.txt was created*), so
  `cmake --build build` fails with a `CMake Error` -- and a command that filters
  its output to `error|warning` can read that as "built" and test the old
  binary. Delete `build/CMakeCache.txt` and `build/CMakeFiles` and configure
  again. A dialog with
  no buttons set said `Cerrar`, GTK's own, which is how an old binary shows
  itself in a capture.
- **The IDE copies its dirty tabs aside every thirty seconds, and never writes
  to the project to do it.** `Recovery.js`, into
  `Application.ConfigDirectory/recovery/<digest of the project path>.json`. An
  autosave that saved in place would take away what closing without saving is
  for, so this one cannot: the only thing it can cost is a stale file in the
  config directory. It is read once, when a project opens, and `quit()` deletes
  it on every ordinary way out -- *quit without saving* is an answer, and a
  snapshot that outlived it would offer to undo a decision. `TabSet.contentOf`
  reads the **live** editor or surface rather than `state`, because the active
  tab is the one whose saved state is stalest and the one a crash takes. How
  often is `Settings`' `recovery.seconds` (File > Autosave...), `0` for off, and
  turning it off keeps whatever snapshot exists: it may be the only copy of that
  work.
- **A feature whose cost is measured on the road it opens is not a line, and the
  measurement is the feature.** Tab drag-to-reorder is the case: GTK 4 spells it
  *per page*, so it is asked for every page as it arrives, and there are two
  roads in (`bta_notebook_page_added` for the loader/`Add`/the designer, and
  `notebook_append` which bypasses both) -- and then the notebook can change its
  own order, which means every list kept beside it is a cache, and
  `TabSet.tabOrder` is one. It was built, the docs written, `Reordered`
  published, `tabs reordered` asserted -- and with the feature in, moving between
  a form tab and a code tab left **the page on screen and the tab the names
  speak for as two different answers**: the side panel stuck on the form's, a
  click on a control selecting nothing, and (before the handlers learned to ask)
  a `TypeError` on every mouse motion over the canvas. **None of that was
  reproducible from a fresh session** -- twelve driven tab switches, strip
  clicks, closes of either tab, a sweep of every file-tree row, each compared
  pixel-for-pixel against a healthy reference -- and it still followed a user
  around, so it was reverted rather than explained.
  **The cause was found later, parked in `ide/tab-reorder` as a red assertion
  that had been asking the wrong question.** `TabSet.nameOfPage` walked its
  `openTabs` `Map` with `for...in`, and `for...in` visits the properties of the
  object, of which a `Map` has none -- so it named **no page at all**, and the
  list was rebuilt empty on the first reorder. From then on `Tabs_Switch` (which
  had been changed to read the page through that function) found no name, so a
  tab click moved the notebook and nothing else: the panel stayed on the tab the
  names spoke for while the strip showed another, which is the reported symptom
  exactly. The parked test asked *why the moved page cannot be named*; the answer
  was *not one page -- every page*, and one word (`of` for `in`) turns the whole
  phase green. It is rebuilt with the notebook as the truth: `Tabs_Switch` reads
  `tabs.nameAt(index)` from `Children`, and `reordered()` rebuilds the list from
  the same walk; `tests/ide`'s designer phase asserts both halves across a
  `Reorder`, and `tests/widgets`' notebook test asserts the event itself.
  **The drag gesture itself has no test, because it is a pointer gesture** -- and
  under Xvfb a synthetic press-and-move did not reach GTK's drag path at all. The
  check by hand is GTK's *other* real road, which refuses unless the page **is**
  reorderable: focus a tab and press `Alt+Left`, and `Reordered` arrives with the
  new index (measured on a probe: `[A,B,C]` became `[B,A,C]`, `index=0`). The
  enabling line itself was measured through the CSS class the setter adds
  (`reorderable-page` on every page of a notebook with three).
  Three things, and they are the ones to remember: **a second copy of an answer
  is where the bugs live** (`tabOrder` beside the notebook's own order is exactly
  that, and the drag is what makes them disagree), **an un-reproducible symptom
  following a user is still the feature's**, and **a function that silently
  answers "no" is what turns a loud crash into a wrong panel** -- `for...in` over
  a `Map` is the quietest kind, and it is why the reverted state was a panel
  disagreeing with the screen rather than an error anybody could read. The two
  halves that were always *proved* stayed: the five canvas handlers ask whether
  there is a designer before dereferencing it (`tests/ide` goes red without them,
  and reproduces the reported `TypeError` by name), and
  `TabSet.placeContent` brings the canvas names down with the designer
  instead of leaving them naming the last form.
- **The palette's completeness is asserted, not maintained.** `PALETTE_TABS` in
  `ide/modules/Palette.js` was six types short -- `TreeView`, `SourceEditor`,
  `Terminal`, `RowList`, `Overlay`, `Flow` -- so the IDE was drawn with controls
  its user could not place, and nothing said so *because the icons were already
  there*: `PALETTE_ICON` is shared with the control tree, which needs an icon for
  whatever a form holds. `tests/ide`'s palette phase now asks `Widget.Types()` and
  fails on anything not offered (`Form` and `Component` excepted), so a widget
  added to the runtime lands in that assertion until it has a tab and an icon.
- **Two palette buttons must not be the same picture, and every other assertion
  passes while they are.** Each button had *an* icon and the icon existed, yet
  `ListBox` and `Separator` both drew `view-list-symbolic` and `Panel`, `Grid` and
  `TableView` all drew `view-grid-symbolic` -- a fallback chain reaching the same
  theme name from two entries is all it takes. There is an assertion for it now,
  and it can only see the theme the suite runs under (Adwaita, under Xvfb); the
  developer's own desktop is answered off the disk the way `tests/icons.sh` does
  it, and what it answered lives in the comments beside the names.
- **A name freed by deleting a control is not free: the code still answers for
  it.** Deleting leaves the handlers in the `.js` on purpose, and `uniqueName`
  counted up over the live controls only -- so `Button1` deleted and a button
  drawn came back as `Button1` and inherited `Button1_Click` without a word. Both
  halves are defensible alone and are a silent capture together, which is the
  shape to look for: ask what *else* holds the name before handing it out. The
  check is the file and not a counter, because a counter forgets overnight and
  the file does not.
- **A completion handler is asked about the word, and `before` stops where the
  word starts.** Both halves were guessed wrong the first time. `_` is a word
  character, so a handler being written arrives *as the word* (`Ok_`, then
  `Ok_Cl`) with `before` holding only the indentation -- code that looked for
  `Ok_` to the left of the word answered for exactly one keystroke and then
  stopped. And after a dot the word is what has been typed since (`Te`), so a
  handler keying off `before` alone keeps working while one keys off the cursor
  position does not. Measured through `ShowCompletion` and pinned in
  `tests/widgets`; do not invent these arguments in a test, which is how the
  broken case passed one.
- **The selection chrome is drawn from an allocation, so selecting something
  just created draws nothing.** The outline reads `Bounds()`; the status bar and
  the property grid read the selection itself -- so a control that GTK has not
  laid out yet is *named* as selected and not *shown* as selected, which reads
  as the selection having failed. `Chrome.position()` used to re-draw once after
  30 ms, which is the counting-frames mistake wearing a hat: it happened to be
  enough for the palette, whose click is followed by a layout pass, and was not
  for a paste, whose control arrives in a clipboard callback. It asks again
  until the selection has a size now, bounded, because a control genuinely can
  be 0x0 -- a page nobody is looking at has no allocation and never will while
  it is hidden.
- **`git status --porcelain=v1 -z` spells a rename `R  new\0old\0`**, and the
  IDE read it the other way round: the new file was marked `[D]` and the old
  one was the row offered to open, so a renamed file could not be clicked and
  the tree marked the wrong half. Measured with a real `git mv`; `filesIn`
  (`show --name-status -z`, `R100\0old\0new\0`) was already right -- the two
  commands order the pair differently, which is why the wrong one survived.
- **A project-local `lib/` is the project's files, and not a library, unless
  `uses` names it.** `Classes.rescan` walks the whole project directory into
  `files`, and the six-place search only turns a directory into a library when
  the manifest says so -- so a scan that means *the project's own code* has to
  ask `Classes.inLibrary(file)` itself, which is what `Refactor` does and
  what the tree already did to file a component under its library tab.
  Measured with `tests/ide`'s own fixture: `lib/gadgets/Dial.js` was scanned,
  and its `turn` made a rename of a project method refuse for a class the
  project had never heard of. The same asymmetry runs the other way -- a
  library *is* declared and must not be written, so `Refactor` reads its
  classes to refuse a collision and never rewrites one.
- **The IDE's output pane was a `Terminal` for nothing, and the audit is the
  lesson rather than the fix.** Consumer by consumer, everything that used it
  wanted `Run`, `Clear`, `Text`, `Stop` and `Exit` -- and *nothing* used stdin,
  typing, ANSI colour, `Kill`, `ScrollbackLines` or `less`. The one thing VTE
  uniquely gives, an interactive terminal, had no caller. It is `Exec` plus a
  read-only `TextEditor` now, which is what `examples/usage` already documented,
  and the dependency stopped being required in the same change. Before keeping a
  heavy widget because of what it *can* do, list what the callers actually call.
- **A `.record` is a document, so it gets a category and a dialog and no tab.**
  The tree already had the shape for a file the IDE shows but does not open as
  text -- a catalogue goes to a translation editor, an image to a viewer -- and
  a record's shape is the third: `EDITABLE.record = false` is what keeps it out
  of a tab (the table says how a file *opens*, not whether it is the project's,
  which is every file `scan` finds), the category says what kind of thing it
  is, and the double click hands it to `RecordForm` through
  `MainForm.editRecord`. The
  dialog edits the *document* and not a control's property, so it reads and
  writes the file whole -- and **the options it does not show are kept**: each
  row brings its spec and an edit touches only the keys its controls own, which
  is what lets an option the IDE has never heard of (`attribute` today, whatever
  tomorrow) survive an OK. The fields are checked through `Field.Spec`, the road
  the runtime's own loader takes, so a misspelt option is refused with the
  sentence the project would have read at load rather than by a second copy of
  the rules that would drift -- the column dialog's lesson, one document over.
- **The tree shows every file of the directory, and `TabSet`'s table says how
  one *opens* -- not whether it is the project's.** It used to be the second
  thing: `Classes.scan` listed an extension the table did not name *not at
  all*, so the audio or the data an application ships was invisible in the
  project view (a `.wav`, a `.gpx`, a `.tar`) -- a file of the project the
  person who put it there cannot see. A kind with a road of its own still gets
  the same four things: an `EDITABLE` entry (its language, or `false` for
  never-a-tab), a category, an icon, and the double click said for it
  (`RecordForm` for a shape, `ImageForm` for a picture, `openOutside` for a
  sound). What no category claims lands under `Other`, with the desktop's own
  answer for the click (`opensAsText`: text opens in a tab, anything else goes
  out). One list (`SOUND_EXTS`) is read by the table and by the tree, so
  never-a-tab and grouped cannot drift. Held by `tests/ide`: `sounds` for the
  category, and `views` for the unknown-kind half and for what the two views
  now differ about -- grouping, not membership.
- **A window's panels are shown and hidden from the View menu, and the items
  are views over the widgets rather than a second copy of them.**
  `MnuViewProjectPanel` folds and unfolds the side panel through the same
  `foldSide`/`unfoldSide` its own button and its strip use; `MnuViewOutput` is
  the console's `Visible` and `MnuViewToolbar` the toolbar's; and
  `dressViewMenu` brings the items to what the window is doing after any
  road moves one of them -- which is why *Show problems* and a project check
  end in `showConsole` and not in an assignment: the panel has three roads up
  and one place that dresses them. What is away is furniture of the window like
  the fold, so it rides in `session.window.view` (`Session.view`) and is applied
  in `Form_Open` before the window is mapped.
  **The console's height is not kept anywhere, and that was measured rather
  than assumed**: hiding a half is one widget's `Visible`, and GTK's paned hands
  the room to the half that is left and hides the handle
  (`gtk_paned_size_allocate`, the branch where only one child is visible)
  without touching `start_child_size` or `last_allocation` -- and `RightSplit`
  grows by its `Start` half, so `gtk_paned_compute_position` gives the console
  back the height it had when it comes up again (asserted to the pixel by
  `tests/ide`'s `session`).
  **And a half that is put away cannot say how much room it is worth**, which
  is why `Session.saveWindow` skips a split whose last child is not `Visible`:
  `Position` still holds where the divider was, so `size - Position` grows with
  the window while the half does not, and the last `ends` the file holds stands
  instead. The same phase resizes the window with the console away and asserts
  that number did not move.
  **The panels' own choices are two dynamic radios, and their entries are the
  lists' answers**: *Side panel* is filled from `sideViews()` and *Bottom panel*
  from the notebook's own `Tabs`, so a page built in code is a row with nothing
  here counting pages, and the side bar's three views stay one list with three
  roads into it (the chooser, the strip and this). They are assigned **once**,
  in `Form_Open` after `buildTerminal`, and never again -- assigning `Items` is
  what rebuilds a submenu, and the Problems tab's label is a `Label` that
  `Problems.say` mutates, so a menu that re-read it would say `2 problems`
  there. The mark is the widget's own answer (`CmbView.Index`,
  `ConsoleBox.Current`) and choosing an entry is the same `openSide`/
  `showConsole` the other roads take.
  **The editor's line numbers, wrap and syntax theme are the reader's and not a
  tab's**: one value each, written by the menu, read by `dressEditor` when
  `TabSet` makes an editor, and applied to every open tab at once
  (`TabSet.eachEditor`) so switching tabs cannot undress one. The theme entries
  are `Widget.PropertyOptions("SourceEditor", "Theme")` -- ids and not prose,
  because a catalogue that translated `cobalt` would be translating a keyword,
  which is the column editor's combo one menu over -- and with nothing chosen
  the mark falls back to what the editor on screen reports, the runtime's own
  default being a theme too.
  **The three *Focus ...* commands bring the thing into view first**: the tree
  unfolds its panel on its own page (*Files* when the panel was left on that
  grouping, *Project* otherwise -- *Changes* is a page of the same panel and is
  not this tree, whatever shape its own list has), the console is shown, and
  the focus inside it is the page's own choice -- the stack for the debug page
  rather than its first button, which is what a notebook cannot say.
  **Full screen is a command and not a tick**, and the reason is a state the
  desktop owns: `FullScreen` reads back what the window manager did, and a
  mapped window on a display with no manager at all (the suite's `Xvfb`) does
  not change at all -- measured, and set while the window is *not* mapped it
  does read back, and cannot be taken back while it is. A tick a desktop can
  overrule is a tick that would lie, so the item moves what the window says it
  is now; `tests/ide` presses it for the throw it would be and asserts nothing
  about the state, the way `Maximized` is left alone. `Ctrl+B`, `Ctrl+J` and
  `F11` are the keys, and the toggles, both submenus, the editor settings and
  the focus commands are all driven in that phase, each through the roads it
  has.
- **A history bounded by a count is blind to the size of what it counts.** The
  designer kept 200 snapshots of the whole form and nothing said how big one
  was: measured with the runtime's own serializer, a form of 300 controls is
  34,726 characters a snapshot and one of 3,000 is 355,298 -- 68 MB of history,
  135 MB with the redo stack beside it, for a form nobody would call unusual.
  `Designer.trimHistory` bounds each stack by `Designer.undoBytes` (16 MB) as
  well, keeping the newest always, since the state the form is in has to be
  somewhere; 200 stays the depth, so a normal form is unchanged. The measure
  and the bound are `tests/ide`'s `undomemory` phase, whose synthetic snapshots
  are then thrown away and the real stacks put back.
- **A sentence built while a fixed dialog is open is a sentence that sizes the
  dialog.** *New project*'s hint carries the whole folder path and the dialog
  declares `Resizable: false`; the label asked for its natural width, so every
  letter typed widened the window and the window manager moved it -- measured
  on XFCE, a name typed a letter at a time walked the dialog down the screen.
  The label is `Ellipsize`d and declares its full text as the tooltip. Text a
  dialog gets when it is built may be as wide as it likes; text assigned later,
  in a form whose size is a promise, cannot be.
- **The first project is not created in the IDE's own folder.**
  `Application.Directory` is the folder the program was started from -- the
  installed app's under a package -- and *New project* used it with no project
  open. The base folder is now the last one a project was created in, home the
  first time; it is written down under `new.base` beside the recent list.
  `Environment.HomeDirectory` is the global; `File` has no such member, and a
  first draft of this fix put the literal text `undefined` in the field.

## The designer's pages: the page shown is a design value

A `Notebook` or `Switcher` on the canvas shows one page, and reaching another
used to be editing `Current` in the grid. **`Current` is the page the
application opens on, and the page the designer shows is `design.Current`**,
written with `SetDesign`, so looking at a page is never an edit. Two things
were rejected on the way and should not come back: saving the page looked at
as `Current` (Delphi's `ActivePage`: the program then opens wherever the
designer was left), and letting the press through the Glass to the real strip
(it would make the drawn controls live). What bit, in the order it was found:
- **A drawn control ran the IDE's handlers.** Every control on the canvas is
  bound to `MainForm`, so a drawn `Notebook` named `Tabs` that changed page ran
  the IDE's `Tabs_Switch` and moved the IDE to another file -- and the IDE's own
  `MainForm.form`, opened in itself, is full of those names. `Container.Designing`
  on the surface closes the **named road only** for everything inside it
  (`bta_widget_drawn`, a walk up GTK's parents asked only once a named handler
  was found, so it costs nothing on the 3849 dispatches out of 3850 that find
  none). `On` stays open because the designer listens to drawn controls with it
  (`Chrome`'s `Allocated`), and the three doors that refuse a handler pair skip
  a drawn control, since its named handler can never run. Removing the line in
  `Designer` is an uncaught error in `tests/ide`'s `pages` phase.
- **A declared `Current` was lost, and `MainForm.form` carried the proof.** The
  loader applies properties before children, so the index reached a container
  with no pages; it is a deferred property now, applied once they are built, and
  `Designer.buildNode`, which builds the children itself, does the same.
  The day it started working, `tests/ide`'s welcome assertion went red: the IDE
  window declared `Pages.Current: 1`, written by the designer when somebody saved
  `MainForm.form` while looking at the workspace page -- Delphi's `ActivePage`
  problem, in this tree -- and it had been harmless only because it was lost.
  The runner passes the IDE an argument, so `Form_Open` takes the `openProject`
  branch and never assigns the welcome page. **A `.form`'s `Current` means
  something now**: the audit found no other one above 0.
- **`showPage` is the only road that changes a drawn container's page.** The
  serialiser believes `__declared.Current` only while the page shown is the one
  it applied, so a `Current` assigned behind its back is written down as the
  initial page. The initial page is followed **by the page widget**
  (`Designer.initialPages`), not by index, and `nodeOf` re-writes the notes just
  before every serialisation (`settlePages`) -- a reorder or a delete moves the
  indices under them. `buildNode` holds `design.Current` back until the pages
  exist, or `SetDesign` takes the empty container's `-1` for the declaration.
- **`PageAt` and the two structures it reads.** A notebook's tab is the label
  *and the padding around it*: the label's parent is the tab widget, and asking
  only for the label missed most presses. **A `GtkStackSwitcher` drops the
  button of a hidden page instead of hiding it** (measured on 4.22), so the k-th
  shown button is the k-th shown page, and counting buttons made the third page
  answer as the second. The designer converts with `Bounds(this.surface)`, not
  `LocalPoint`: `LocalPoint` answers in the slot, and a `Switcher`'s slot is the
  stack under the strip, so a press on a top strip came out negative.
- **A page is an object, and three of the gestures already existed.** A new page
  container arrives with two `Panel` pages (`seedPages`, in `newControl`, so the
  palette and a drop both get them), and with one selected the palette's click
  goes to the page on screen (`intoShownPage`); *Add page* passes the container
  to `addControl` explicitly, which is the one road where a new control is meant
  to be a page. The *Tab* row is **not a property**: `TAB_KEY` in
  `PropertyGrid` is a row the grid adds for a page and writes to its container's
  `Tabs[index]`, so the file says what it always said. Moving a page needed
  nothing -- the arrow keys reorder a child of any container with an order -- and
  deleting one is `Delete`, which is why the four page commands the plan listed
  became one (`ActAddPage`).
- **A `Split` gets the same seed, for a reason of GTK's.** With no `Position`
  set a paned puts its divider where the first child's natural size ends, and
  an empty half has none -- so an empty split had its handle against the edge,
  invisible. `seedHalves` adds two `Panel`s and writes `Position` as half the
  palette's size along the split's axis.
- **A test that holds a control across an undo holds a corpse.** `restore`
  rebuilds the surface, so `book` from before the undo is a notebook no longer
  on it: `book.Tabs` answered the old tabs and `book.Count` the old count while
  every edit went to the new one. Look it up by name after anything that
  restores.
- **Nothing about pages is drawn over the canvas.** The first version had a
  page bar (`‹ 2 / 3 Datos › +`) under the page container around the
  selection, and it covered the form: it showed while *any* control inside a
  page was selected, and a container reaching the canvas's bottom edge had no
  room under it, so the bar went inside, over its contents. Previous, next and
  *Add page* are commands now (`ActPrevPage`, `ActNextPage`, `ActAddPage`) in
  the design bar under the control tree, enabled from `Designer.refresh` like
  the rest of it.
- **A tab is clicked on the release, and a press that moves grabs the
  container.** The first version ended the press at the page, which left a
  `Switcher` with nowhere to be dragged from: its buttons span the whole strip
  and its body is the page, so every point of it answered something other than
  the switcher. `tabPress` turns into a move of the container after `TAB_DRAG`
  pixels and the page does not change; one released in place is the click,
  and only then is the page shown and selected. A `Notebook` happened to work
  only through the empty strip beside its tabs. `tests/ide`'s `pages` phase drags `Steps` from its first button.
- **A strip that scrolls hides a tab.** `testPageAt`'s side-strip case failed
  with a `SetAction` button in a 160-pixel notebook: three tabs and the button
  do not fit, and the strip scrolls. The test sweeps a band of parallel lines
  and keeps the one that met the most, since nothing hands out a tab's
  rectangle.
- **The canvas's pick is GTK's, and GTK picks by the border box.** A `Separator`
  with room is a rule *inside* its declared size -- the room is a CSS margin --
  and `gtk_widget_real_contains` tests the border box, so a click on the space
  around a rule came back as the bar the separator is in: a separator with room
  could not be selected on the canvas at all. `Designer.hitTest` asks its own
  `roomAt` after GTK's answer -- the innermost control whose `Bounds()`
  contains the point, hidden ones skipped -- which finds exactly the controls
  whose rectangle is bigger than what they draw, and nothing else: an ordinary
  control's `Bounds()` *is* its border box, so GTK would have returned it.
  `tests/ide`'s `designer` phase clicks two pixels into the room and asserts
  the selection.

## Action: a command in several places

- **The measurement in `widgets.md` understated the case, and finding out how is
  the whole argument for the feature.** It said nine commands in the IDE were
  reachable from both a menu and a button. What it did not say is that their
  availability was computed in **two files with two different expressions**:
  `Designer.refresh` set the buttons and the context menus from
  `selection.length > 0`, and `MainForm.refresh` set the menu bar's items from
  `design && designer.selected !== null`. Whether those agreed was not a
  question anybody could answer by reading either one. It is three assignments in
  one place now, and the second place cannot come back because a bound control
  **refuses** an `Enabled` of its own.
- **`Action` is applied last by the loader, and that is not tidiness.** A command
  lends its label and its icon to a control that declared neither, so binding
  before the control's own `Icon` had been set gave a 34-pixel flat toolbar
  button the command's *words* as well -- and it grew until it pushed the tab
  strip under half the window. Caught by the IDE's own layout assertion
  (`the tabs still span the width`) the first time three of its buttons were
  converted, because **the serialiser writes properties sorted and `Action` sorts
  before `Icon`**. `apply_properties` does two passes for it, the mirror of
  `Arrangement` going first.
- **An icon suppresses the lent label.** The rule that falls out of the above: a
  control that declared an icon is an icon control and takes no words; one that
  declared neither gets both, which is what a menu-shaped button wants.
- **A bound control writes back neither the lent label nor an `Enabled`.** The
  label uses the loader's own `__declared` note -- declared nothing, applied the
  command's -- so the command stays the one place it lives, and a program that
  assigns its own afterwards makes the note stale and wins. `Enabled` is skipped
  outright in `collectProperties`, because it used to be written: saving a form
  while a command was disabled put `"Enabled": false` on every control naming it
  and **the file would not load again**, since the loader is refused the same
  assignment. Found by serialising the first form that had a command.
- **A menu item that points at a command resolves it in the *form's* group, not
  the menu's.** A popover has its own group under a different prefix for its own
  items, so an `{ "action": … }` there had to be spelled `form.` and looked up on
  the form -- otherwise a context menu naming a command would silently get a
  second, empty one. GTK resolves it by walking up from wherever the popover is
  parented.
  **An item that points at a command refuses an `enabled` of its own**, and that
  is the same rule as the pair above: the command is the object, so an `enabled`
  there is a value nothing reads -- and it would look exactly like the one that
  greys every place the command appears. A plain item's spec *does* take
  `enabled` (the key `actions` already had), which is what lets a menu built for
  the moment say *not now* without leaving the entry out.
- **A command raises `Execute`, and a menu item still raises `Click`.** It was
  `Click` for both, because `on_menu_activate` and `on_action_activate` were
  written as one event -- and a command is not clicked: it runs from a button,
  a menu item, an accelerator or code. `Execute` and not `Activate`, because
  `Activate` here already means *Enter or a double click on a row* (`ListBox`,
  `TreeView`, `TextBox`), and it is Delphi's own pair: `TMenuItem.OnClick`
  beside `TAction.OnExecute`. The method that runs one from code is
  `Execute()`. **A form still carrying a command's old `<Name>_Click` is
  refused at load** (`bta_actions_build`), naming the method -- a handler under
  a name the dispatch never asks for is silent, and the rename crossed
  fifty-one handlers in four repositories. And **`tests/api` could not see an
  event a type raises**: the manifest's `Types` carried no events, so the
  command's `Click` passed only because `Button` raises one too, and `Execute`
  was the first name to fail. `API_TYPE_EVENTS` in `tools/apijson` gives
  `Action` and `MenuItem` theirs -- two entries, because nothing can be asked
  for the events of an object a form makes per item -- and the check counts
  them.
- **And the IDE lost six names it only had for want of somewhere to put a
  command.** `MnuCvDel`, `MnuTrDel`, `MnuCvRaise`, `MnuTrRaise`, `MnuCvLower`,
  `MnuTrLower` existed because "a menu item is exposed on the form by name, and
  two widgets cannot both own `MnuDel`" -- its own comment. An item that points
  at an action owns nothing, so it needs no name. Two handlers that delegated to
  a *button's* handler are gone with them, which was the clearest smell there
  was: there had been nowhere to put the command, so one of the four became its
  owner.

**The toolbar is commands, and a command is not a menu item.** File, Edit, Run,
Check and Git share their commands (`ActSave`, `ActUndo`, `ActRun`, `ActGitPull`
...) between the menu and the toolbar buttons (`BtnSave` ... keep their names:
the designer tests address them), and `refresh` sets each command's `Enabled`
once -- a bound button refuses its own. Three things found by converting: a
test that called `MnuSave.Click()` on a disabled item was inert, while
`ActSave.Execute()` on a disabled command **throws**; the command palette read
only named menu items, so it silently lost every converted command until
`QuickForm.readCommands` learned to read `Form.Actions`; and `MainForm.form`
growing past 65535 bytes turned `found.push(...hits)` in `SearchForm` into "too
many arguments" for a pattern like `a*` -- the spread was always a limit, the
form just crossed it. Icons must be ones the desktop has (`./tests/icons.sh
ide`): `document-save-all`, `bug-symbolic` and `emblem-ok-symbolic` are not in
Adwaita; and `object-select-symbolic` *is* there but draws empty on GTK 4.20
(`icons.sh` lists it under EMPTY, not under NOT on this desktop -- read both
lists). The designer's alignment, size, distribution and tab-order commands
are in `DesignGroup`, shown only while a form is designed; `LblBranch` is set in
`showBranches`, not `refresh`, because asking git costs a child process.

**Snippets are a table and a key, and the key is the hard half.**
`SourceEditor.InsertSnippet` is GtkSourceView's own (`${1:name}` places, `$0`,
Tab and Shift+Tab by the view itself while one lasts), so `ide/modules/Snippets.js`
is a table of triggers for `js` and the rule for *which word is one*: a whole
word, only where a word could start (`x.for`, `before` and `$for` are names, and
Tab there is an indent), and never with a selection, which is the Tab of a
snippet already open. It is wired to **`Editor_KeyPreview`** and not to
`Editor_KeyPress`: the latter never hears a Tab (see *A key an editor would take
is not `KeyPress`'s* in [widgets.md](widgets.md)). The word is read in
**characters**, as `Column` counts, not UTF-16 units. `Object.keys` and regex
literals are not in this language: the module found out by running, as the
table of triggers is read with `Dictionary.Keys` and `Dictionary.Has`. With the
completion's popup open Tab still expands -- `for` is a word in its own right --
and that was measured with a real keyboard, not assumed. **The minimap** is
View > Minimap (`editor.minimap`, off by default), applied to every open tab
and to each born later by `dressEditor`, like the other two settings.

**Folding in the IDE is `Folding.js` and one rule: lines between the braces.**
`Folding.ranges(text)` scans `Lex.blank`'s output -- strings, templates, regexes
and comments already blanked, line breaks kept -- with a stack of `{`/`[`, and a
block from line 3 to line 9 is the range `3..9` with the closer's trimmed text as
its `Tail`: the closer is hidden with the rest and the editor shows `foo() { … }`,
as Android Studio does (the first version left the `}` on its own row, and "beyond
the icon it is not clear there is folded code"). A `} else {` closer is the first
block's tail and the second's opening line, so it goes and comes with the first.
Two blocks opening on one line are one marker, the outer; a block on one line has
none; an unbalanced file answers for the part that balances. It is for `js`
only. The markers are brought up to the text where the other checks already
run -- `Live.pass`, on the pause -- and when a tab opens (`TabSet`), so
folding costs one more scan of a text that is read once for all of them.
Ctrl+Shift+[ closes the block the cursor is in (the innermost not already
closed, so twice closes the one around it) and Ctrl+Shift+] opens the one on its
line, both through `Editor_KeyPreview` like the snippets' Tab; View has *Fold
all* and *Unfold all*. What is folded is one editor's view and is not saved.
The audit's other I1 suggestion, a live syntax check, was **not** built:
`Live.js`'s header already argues against it and the argument holds.

**Format code is the runtime's reindenter and not a second implementation.**
Edit > *Format code* (`ActFormat`, Ctrl+Shift+I) calls `Editor.Format()` on the
active code tab and is off on a form tab, on a read-only editor and on a
language the reindenter does not speak -- markdown and XML open in the same
editor, and formatting either would take the indentation out of prose and tags.
The verb
formats the selection when there is one and the whole file otherwise; the IDE
does not decide the rule. `tests/ide` drives the menu item and one undo, and
`tests/widgets`' `Format` holds the reindenter itself -- see
[widgets.md](widgets.md).

**F1 with no reference package works, and the audit that said it opened nothing
was half out of date.** F1 on a name already fell back to the topic the runtime
builds (`Completion.reference`); what was missing was everything around it: on
`F1` over nothing the IDE warned and the window, opened by a topic, had an empty
tree and a label. `HelpForm.source` (the IDE's `Completion`, set by
`MnuReference_Click` so the form does not reach into the IDE) is what a window
with no `root()` is built from: `fillBuilt` makes a node per control and per global
(`topic:Name` where a page's key is its path), `index` is the page it opens on, and
`showTopic` is what a node, a `topic:` link and Back all go through. **History is
keys, not paths** -- `current` is a page's path or `topic:Name` or `index:` -- because
it used to hold only `Doc.Path` and a generated page has none, so Back from one went
nowhere. **`Runtime.Globals()` includes the controls' own names**, so listing
both put `AspectFrame` in the tree twice and `Add` refused it: the globals of the
list are those that are not controls. The no-package path cannot be run where the
package is installed, so `p_help` stands `HelpForm.root` in for `""` and opens a
window of its own, and is red with the tree not built.

**A library's class is a lexical binding, so the built tree had no Libraries
section.** `Runtime.Globals()` cannot see `Chart`, `Package` or a component's
`Confirm`, so a build with no reference package could browse the controls and the
runtime's own globals and nothing else -- and the libraries are half of what a
program author reaches for. `Completion.libraryClasses` reads the classes the
libraries this project `uses` declare (`Classes.libraries`, which is
`Runtime.Uses`, so a library the project does not load is not offered), and
they are the third section of `fillBuilt`. **Every class they declare, the
internal helpers included**: which ones are public is a fact about the
documentation and not about the source, and a list of the public ones here would
be the hand-written table this module exists without.

**And the road to the long form was shut on Windows.** `Doc_Link` knew only
`xdg-open`, which a Windows install does not have, so *More detail* -- the last
line of every built topic, and the last line of the index -- only put the address
in the corner. `openAddress` is one function with the two spellings, and asks the
Windows one first, because an MSYS2 shell can put an `xdg-open` on the PATH of a
machine whose own opener is the shell's. The index is also what a window with no
`source` opens on now (a label and a blank page read as a broken help rather than
as one that is not installed), and its title is `Reference` and not
`Reference -- Reference`, which is what composing a title out of the index's own
name came up with.

**The accessibility check is a pure function over a `.form`'s JSON, and every
row is one severity.** `Accessibility.findings(root)` (`lib/check/Accessibility.js`)
is called from `Check.form`, so it runs in the pass that already reads every
`.form` and reports under the `project` source: three rules -- a field with
neither `AccessibleName` nor a `Label.For` naming it (the caption just above it,
when it has no `For`, is offered as the fix), a `Button`/`ToggleButton` with no
`Text`, no `Action` whose entry in `actions` has `text`, and no `Tooltip` of 60
characters or fewer (the runtime's `A11Y_TOOLTIP_MAX`, counted in characters),
and an `Image`/`Picture` with no `AccessibleName`. **The severity is the
manifest's one word** (`"accessibility"`: `warning` by default, `info`, `off`),
read in `Check.manifest` -- where the manifest is read anyway -- and used for
every row: the first design had images as `Info` and the rest `Warning`, and the
decision was that a project which treats accessibility as advice treats it so
for all of it. The word is a `ProjectFile` field (`Naming = "lower"`, so the key
is `accessibility`) and not a bare key, or `Check`'s own *a key nothing reads*
pass would flag it; it is validated in `Validate` because a `Field` speaks about
one value and the three words are the IDE's. **`AccessibleHidden: true` is the
way to quiet a row that is also true**: GTK's hidden state, which a screen reader
needs in order to skip a logo. **`ProjectForm` has the box** (`CmbPrA11y`,
under the description): it shows `Accessibility.level` of what the file says,
by index like `Kind` since its entries are translated, and an untouched box
writes nothing -- a manifest with no word keeps none, one with a word that is
not a level keeps it for `Validate` to report -- while choosing *warnings*
takes the word out, since that is what no word means. A row's `line` is `0` as every `.form`
row's is; the control is named in the text.

**The pass runs as a child process, started after the window is visible.**
`CheckJob` (`ide/modules/CheckJob.js`) waits for `Form.Visible` and then a frame
(`100 ms`), because a `Timer.After(0)` -- or half a second -- ran before GTK had
drawn the first frame; the pass then held the main loop for its whole length and
the window was mapped with nothing in it for ten seconds. `Visible` is `false`
inside `Form_Open` and `true` once `Show` has presented the window; measured on
Xvfb, the window with content is there at ~1.5 s. Then it starts
`bintana check --json <project>` through `Exec`, parses the one-line JSON the
tool prints, and reports under the `project` source when `Done` arrives. **The
window keeps painting and taking clicks while the child reads the project.**
Measured on Xvfb: the child was in `ps` at 2 s, a `Ctrl+P` at 2 s opened the
quick-open window, and the child was gone by 9 s.

**A `Task` is not this child.** A task's worker deliberately runs `rad.js` and
not `forms.js`, so it has no `Widget`; `lib/check` asks `Widget.Types`,
`Widget.Member` and `Widget.EventNames` for every control, and `Member` reads
the prototype the worker does not have. The runtime already has the pass as a
command, and the IDE already runs commands as children (`Run`, `Git`, the
project's tests), so the child is the same code from a shell.

**The component map is what the child cannot ask.** A form's control can be a
component of the project, whose events live in the IDE's `Classes`; a console
child has no IDE. `Classes.componentEventsMap()` is written to a temporary file
and passed as `--components`, and `tools/check` hands it to `Names` as
`componentEvents`, so the child checks the same pairs the in-process pass did.
The file is removed when the child ends or is stopped.

**A child reads the disk while the person types.** `CheckJob` takes the same
content fingerprint `Check.run` uses -- `Hash.Sha256` over every `.js`, `.form`
and `project.btp`, in process -- before it starts and again when the child
ends. If it moved, the answer is about two versions and is dropped, not shown.
That is the case the old in-process pass could not have: it held the loop, so
nobody could type during it.

`Check.run` keeps the same fingerprint and per-project cache for the in-process
pass that `tests/ide` and `bintana check` run; `Check.remember` is how a current
child answer enters it, and the check phase asserts a second run returns the
same array. `forget` clears the panel but **keeps the cache**: a project being
left has nothing to answer for on screen, and its answer is still true when it
comes back.

**The repair is data beside the sentence.** `Accessibility.entries(root)` is the
same walk as `findings`, each row `{ text, fix }`; `fix` is `{ label, field }`
when the caption immediately above a field **has static text** and is the answer
-- the one repair that needs no new prose and no new translation. An empty label
(a path or timestamp set at runtime), a status with a `{0}`, and a long help
sentence are not captions and are not offered. `bintana check --fix` applies those
`Label.For` repairs, rewrites the `.form` through `File.SaveJson`, and re-runs
so what it prints is what is left. The IDE's own forms were brought to zero
warnings this way; the rows the child sends carry the same `fix`, which is what
a Problems quick-fix would apply. The rest -- a field with no caption, a
picture, a button with no words -- needs a decision: `AccessibleName`, or
`AccessibleHidden` when the control is decoration.

**A malformed `.form` is a row about that file, not the end of the pass.**
`Check.formShape` reads the shape the loader reads (`bta_form.c`): an object at
the root, an object for `properties`, lists for `children`, `menus` and
`actions`, a `type` and an ASCII name on each control, and at most 128 levels.
It reports every defect as an `Error` at `line: 0` and stops walking that file;
the rest of the project is still checked. The fuzz pass found both halves of
this: a `null` `.form` loaded as an empty window, and the same file made
`bintana check` print a stack trace -- `children` and `menus` were walked by
`for...of` and `node.name` was read off `null`. `code()` runs the same shape
check before `tableOf`, or every `.js` beside a broken form reported a second,
invented problem. The loader now refuses the same shapes with a sentence, so
the application does not start on a file the panel is already complaining
about.

**The one repair is the same bytes in the shell and in the panel.**
`Check.applyFix(finding)` is the method `bintana check --fix` calls, and the
Problems panel's secondary-click *Fix* calls the same one -- two ideas of what
`Label.For` should be would drift on the first change. The row carries the
`fix` the check wrote; `MnuProblemFix` is a context menu built on the form by
`Problems.installMenu()` (a menu item is not a widget, so its handler is
written with `this.ide.MnuProblemFix_Click`, as `MenuBar` does for a preview),
and `Enabled` follows the selected row. A form open with unsaved edits is
refused: the pass reads the disk, so fixing now would repair the old bytes and
the tab would write them back. A successful repair reloads an open tab through
`TabSet.reloadFromDisk` and starts `CheckJob` again; the panel is left showing
the old row until the child answers, which is the same wait every check has.
`tests/ide`'s `p_problems` drives it through `MnuProblemFix.Click()` against a
scratch `.form`, so the handler, the menu item and the rewrite are one road.

**A name a `.form` binds can come from four places, and one is a property.**
`Names.tableOf` walks `children`, root `menus`, `actions` and each control's own
`properties.Menu` -- a popup menu is a property of the button that shows it, so
the three file blocks could not see it. Missing that fourth place reported every
popup item in the tree as a handler with no control: 24 of the IDE's 35 false
"no control is named" rows. The other 11 came from a control built in a *different
file* (`Workspace.js` builds `WidgetTree`, `MainForm.js` handles its events), so
`Check.run` now reads every `.js` once and hands `Names.setBuiltNames` the whole
project's `.Name = "..."` and `this.X = ...` names. `Names.members`/`handlers`
run over `Lex.blank` like `curated` already did -- code inside a generated string
is text, not a member assignment. And a `sources` list is not the only load: a
relative `import` is one too, resolved with `Source.Symbols` and compared as
a project-relative path, so a helper reached only by an import is no longer
"never loaded" -- the case was `examples/sheets/SheetParts.js`, which the
example imports from the library by name now. **Measured on this repository:** `bintana check ide` went from 135
warnings (100 accessibility, 35 false) to 100, and the command-line tool from
12.6 s to 3.7 s -- the CLI had been rebuilding `Owners.of` for every file it
walked, which was O(files²). The pass still reads every source before it reports,
so `Run` holds the texts only for the length of the pass and `code()` uses them
instead of reading the disk twice.

**A finding carries the word, not only the line.** `Names` yields `column` and
`length` beside `line`; the indices a `Regex` gives are UTF-16, and
`charsBetween` converts them to the characters `Column`, `Select` and
`Diagnostic` count, so an emoji before the token does not move the underline.
`Live.mark` adds a `Diagnostic` with the same sentence the gutter mark carries:
the gutter says *which line*, the underline says *which word*, and the tooltip
is the sentence at the pointer. The project pass's `.form` rows have `line` 0
and no column, so they keep their place in the Problems list and draw nothing in
an editor. `Diagnostics("Warning")` is what `tests/ide` asserts, which is the
range GTK really holds and not the call having been made.

**The save-time syntax error is the same pair in `Error`.**
`TabSet.checkSyntax` clears both `Marks("Error")` and `Diagnostics("Error")` and
adds both from `Source.Check`; the span is the word at the column
the parser named, or one character when it stopped on punctuation or at the end
of the line -- the `)` it expected. `Live` writes `Warning`, so a line carrying
a syntax error and a name complaint keeps both, which is the same rule the
gutter has carried since the mark existed.

## The report designer

**A report is a component whose shape is data.** `lib/report`'s `Report` holds
`Sections` -- bands with elements at points -- and the runtime's serialiser now
writes a plain object or array as JSON, so `Sections` travels in the `.form` as
an ordinary property. That one change is what makes a designed report possible:
the loader assigns the object back through the real setter, and the report's
`Data` stays in code.

**The designer draws the same `Sections` the report prints.**
`Designer.reportStandIn` does not build the component's `.form` (a `DrawingArea`
that paints nothing without the project's code); it builds a `DrawingArea` whose
`Draw` calls `ReportDocument.PaintDesign`, and a label that says how to edit it.
Double-clicking the stand-in opens `ReportForm`, which edits a copy of
`Sections` on a page, with `ReportDocument.DesignLayout` giving every band and
element box in points. On OK the node's `properties` are replaced and
`designer.touch()` marks the form dirty; `ReportForm`'s answer is the whole
shape, so Cancel costs nothing.

**A real `Report` is not built, even though the IDE uses the library.**
`buildNode` intercepts a report before `AddNode`: the surface is `Designing`,
and that silences the named handlers of everything inside it -- `Canvas_Draw`
included -- so a real control would be a blank page. The stand-in's `Draw` is
an `On` handler, which still answers under `Designing`. The `Report` library is
in the IDE for `ReportDocument`, the dialog and the preview, not to instantiate
the component.

**What the dialog must not lose.** A `Sections` Image can hold `Bytes` (a chart
the report drew), so the dialog's copy is not `JSON.parse(JSON.stringify())` --
that would turn the `Bytes` into `{}` and lose the picture. `ReportForm.clone`
shares `Bytes` and `Decimal` and copies plain data. The property grid hides
`Sections` and `Data` for a report (`Designer.reportHidden`): they are not a
text field, and the page is where they are edited.

**The IDE uses the library it designs for.** `ide/project.btp` and
`tests/ide/project.btp` both declare `uses: ["report"]`; the IDE's own runtime
loads `ReportDocument`, and the test project does the same so the dialog is not
a class only the real IDE has. `tests/ide` also symlinks `ReportForm.form` like
every other IDE form.

**A report with `Input` or `Signature` is a form.** The designer's palette has
the two elements beside `Text` and `Box`, and the property grid edits the field
name, `Input` (`Text`/`Check`), value, checked state, read-only, required,
multiline and max length. The static page is still Cairo's; `Report.SavePdf`
writes it, then `PdfDocument.AddFields` (PoDoFo) adds the widgets. A signature field
is left empty: the signer's own application fills it. A form is one page and
ignores `Data`; a field in a page header or footer repeats with the band, so a
name declared twice is refused. See
[widgets.md](widgets.md) for the PDF layer and [build-and-tools.md](build-and-tools.md)
for the optional PoDoFo build.

## What could lose the author's work

Found by a review on 2026-12-23, each with a test in `tests/ide`:

- **`Designer.buildSurface` replaces the parts with what it is given.** A caller
  that passes only `children` leaves the form with no `Timer`, `Connection` or
  `Model`, and the next save writes it so. Changing `Arrangement` did.
- **An offset belongs to one text.** `rewriteSource` hands its callback the
  file on disk *and* the editor's text, which differ while the tab is unsaved: a
  callback that works by position (`replaceRows`) leaves a text that is not the
  one it measured alone, and the rename is one more unsaved edit. A callback
  that works by pattern may change both.
- **A form is a pair, and the `.js` half can exist on its own.** Asking only
  whether `<New>.form` exists let a rename write over a module.
- **Ask again after anything that waits.** `leaveProject` before a clone
  answered for the tabs as they were before it.
- **A recovery snapshot carries `disk`, a digest of the file its work was on
  top of** (`TabSet.diskMark`). One that no longer matches comes back with the
  *changed on disk* notice, which is what makes Save All refuse it.

## Renaming a local

**The caret says which binding a bare name means.** `Refactor.rename(word, to,
where)` takes `{ file, at }` from the editor (`MainForm.renameSymbol` passes
`Editor.Offset`; `RefsForm` passes the selected row). `bindingAt` reads the
parser's `Scope` entries -- each function with its line span and its parameter
list -- and its `Variable` entries, and resolves a use to the innermost scope
around it that declares the name, walking outward. A nested function that
declares its own `sum` wins over the outer one; a use in a nested function that
declares nothing resolves to the outer binding. A top-level `let`/`const`/`var`
is the file's binding when no function declares it.

**A block is not a `Scope`.** The parser reports functions and not `if`/`for`
blocks, so a `let`/`const` inside one cannot be attributed to the block by the
same model. `blockedVariable` counts braces on `Lex.blank` and refuses the
rename with *declared in a block* -- a wrong edit that still runs is the one
outcome worse than a refusal. A `var` is function-scoped and stays safe.

**A class field is covered too.** The parser reports `total = 0;` as a `Field`
of its class (patch 20), and `renameField` moves the declaration and the
`this.total` uses of that class, leaving a bare `total` (a local), another
class's field and a static method's `this` alone. A `this.total` in a subclass
that does not declare its own field is an inherited use and is **refused**, as
is one in a nested function or a field initializer: those cannot be attributed
safely, and a missed use is a wrong rename that still runs.

## Renaming a control

**The version and the tree move together.** `TabSet.contentOf` serialises a
design tab's form once and caches it by `designer.version`, because the code
beside it asks for the form on every caret move. `Designer.renameControl`
renamed the widget, saved the file and moved the handler in the `.js`, but
never called `touch()`: the serialisation stayed at the old name. The code
tab's live pass then read the old form and said *no control is named BtnSave:
BtnSave_Click will never be called* about the handler it had just moved, after
the form on disk already said `BtnSave`. It takes the code tab to be open and
to have run once before the rename -- the state a double click leaves -- which
is why the fresh-project walk of `tests/widgets` did not see it. `renameControl`
now calls `touch()` before `save()`, so the cache is invalidated and `save`
still clears `dirty`. `tests/ide`' `handlers` phase opens `Child.js`, runs
`live.pass`, switches to the design tab, renames the control and back, and
asserts no orphan; without the `touch()` it is one red.

## Unresolved names

**`Names.unresolved` is a third pass of `Live` and of the project check**,
beside `curated` and `ambiguous`, and the runtime half -- `Source.FreeNames`
and why `hasOwn` needed more than the photograph -- is in
[`modules.md`](modules.md#a-file-with-export-is-a-module). What the IDE adds:

- **The program's names come from the completion's cache**, not from disk:
  `declaredClasses().answers` is built in the same loop as `tops` and `owners`,
  over the files on disk, the libraries the project `uses` and the open tabs'
  live text -- so a function written in another tab and not saved is not a
  finding. `bintana check` builds the same answer with `Owners.answers` over the
  walk, the `sources` that live outside the project (`tests/ide` lists
  `../../ide/...`) and the libraries.
- **The caret rule is the same as the other two**: the word the caret is in is
  not reported, so `modWithI` half typed says nothing until the caret leaves.
- **A suggestion is offered only when it is unique**: one edit for a name under
  five letters, two from five on, none under three, and a tie says nothing. The
  candidates include the file's own locals, because `totl` is usually `total`
  three lines up.
- `tests/ide`'s `modules` phase holds the sentences, the columns, the caret and
  the live round trip (a row in Problems and the word underlined).

## A member a runtime global does not have

`Names.globalUses` is the fourth pass: `Database.Open(path)`, the name another
library taught, which `unresolved` cannot see (`Database` is answered by the
runtime, so it is never free) and which the run reported only as `TypeError:
not a function`. Measured 2026-11-23, while walking a new project's first
fifteen minutes on Windows. The run says `Database has no function Open` now
(QuickJS patch 21, [`quickjs.md`](quickjs.md)), but only when the line runs;
this pass is what says it while the line is typed.

- **The answer is `Widget.Members(name)`**, the verb completion asks after the
  dot: it answers for a global bag of functions (`File`, `Locale`) and for a
  class with its statics (`Timer` lists `After` and `Every`). It throws for a
  name it does not know (`Markdown`, a library's) and answers `[]` for `Math`
  and `JSON`; both mean *say nothing*.
- **It documents only what the runtime wrote a line for.** `Members("Date")`
  is `["UTC"]`, so the first run over this tree reported 76 `Date.now` and
  `Date.parse` -- the language's own globals are excluded by name
  (`LANGUAGE_GLOBALS`), a list the specification fixes.
- **The console host answers it from `api.json`**, which is `bintana check`
  and the IDE's Check (a child). `widgets.json` holds the widget classes only,
  and `bintana-meta` installs no global, so `widget-meta.js` reads the
  `Globals` and `Types` of the `api.json` that CMake copies (and installs)
  beside it. **Not the live objects**: the console's `Text` is `LineOf` alone,
  `Printer` is `Papers`, and every GUI global is an empty stub, so a walk would
  call `Text.Width` a mistake in a window project. Two traps found on the way,
  2026-11-23:
  - `globalThis` is sealed by the time a check asks; the script reads the path
    it needs at load, where `WidgetDataPath` is read.
  - Without `api.json`, `Members` refuses and the pass says nothing, which is
    exactly what it looked like before. `tests/smoke` asserts the finding
    through `bintana check`, so a build that stops copying the file goes red
    there.

  `tests/check.sh` over the tree, after: no global-member finding (the only
  `has no` is a control's, `Label has no Add`).
- **`Names` already had a field `this.globals`** (`nearby` caches
  `Runtime.Globals()` in it). A method of that name replaced it, `nearby`
  iterated a function, and `bintana check` said *the check could not read it:
  value is not iterable* about `tests/widgets` -- with every other finding of
  that file gone. Check a name against the fields before adding a method here.

## A run's error, while it runs

`Runner.heard` reads each line of the child as it arrives, and a traceback
goes to Problems and the editor goes to its line **then** -- not at the exit.
Before, `findErrorLine` ran only when the run ended with a code that was not
0, and a form project does not end when a handler throws: the runtime prints
the traceback and keeps the window up. So the commonest first failure -- click
a button, the handler throws -- said where in the pane and nowhere else until
the program was closed by hand. Measured 2026-11-23, walking a new project.

- **The shape is `bta_error.c`'s**: a blank line, `Bintana error: <message>`,
  a hint line when there is one (not indented, so "frames are `at` lines" is
  not the rule), the stack, a blank line. A traceback is the announcement up
  to the first empty line after it, or the next announcement, or the exit
  (an error thrown with no stack has no blank line of its own).
- **Said once per run** (`reportError` keeps `reported`): a timer that throws
  every tick would otherwise move the editor every tick, and a program that
  dies of the error it just printed (a throw in `Form_Open`) would be reported
  as it was printed and again at the exit. The rows accumulate, since several
  handlers can fail in one run; `spawn` empties them.
- **`spawn(args, options)` is the child**, split out of `start` so
  `tests/ide`'s `errors` phase runs a console project of its own through the
  same callbacks: it throws on a timer and waits for a file the test writes,
  which is what makes *still running* a fact rather than a race.

## The examples, offered as a tour

`ExampleForm` lists the examples as `examples/tour.json` orders them: a
`TreeView` with a node per chapter, numbered as `examples/README.md` numbers
it, and a row per example that says its level (`hello · basic`, `ledger ·
intermediate (console)`). Selecting a chapter shows its `about` and disables
*Open a copy*. The tour is data beside the examples, not IDE code, because
`examples/README.md` is written from the same file (`tools/examples.sh`) and
`tests/api.sh` holds every folder to it.

- **The tour carries its own translations** (`{ "en": …, "es": … }` per title,
  text and level name) and `ExampleForm.said` picks `Locale.Current`, then its
  language, then English. The extractor reads code and forms, not JSON, so a
  chapter title routed through `Locale.Text` would be in no template, and an
  entry added to `es.po` by hand comes back obsolete at the next `msgmerge`.
- **Without a readable tour the list is what it was**: the folders in
  alphabetical order with `hello` first, under one node. A folder the tour
  does not name goes under *Other examples* rather than nowhere.
- `tests/ide` compares the dialog with the tour file itself -- the chapters,
  the order, a node per chapter plus a row per example, the level in the row --
  so the assertion moves with the tour instead of pinning a count.

## The examples, walked as a learner

Walked 2026-11-28 on a private Xvfb at the IDE's starting size (1100x720), in
Spanish: `hello`, `calculator`, `todo`, `notes`, `stopwatch`, in a second
round `files`, `contacts`, `table`, `clients`, `bound` and `quote`, in a third
`kanban`, `plan`, `report`, `charts`, `sales` and `agenda`, in a fourth
`drawing`, `viewer`, `sheets`, `composites`, `i18n` and `markdown`, in a
fifth `tictactoe`, `flood`, `vector`, `subclass`, `pomodoro` and `clock`, in a
sixth `ledger`, `usage`, `backup`, `factory`, `downloads` and `qr`, and in a
seventh `webhook`, `serve`, `pulse`, `uptime` and `invoices` (on sqliteodbc, as
`tests/odbc.sh` runs it), and in an eighth `http`, `jokes`, `session`,
`video`, `gpx`, `feeds`, `sysnote` (up to the permission, which is the
person's), `camera`, `recorder` (no audio server in the private session) and
`notify`, each opened as a
copy, read, run and changed through the designer and the editor. What the IDE
did wrong, each fixed and asserted in `tests/ide` (the runtime's half is in
`layout.md` and `widgets.md`):

- **A control added to a grid is sized like its neighbour** (`gridNeighbour`,
  `takesCell`). The palette's size is a minimum; in the calculator's
  homogeneous keypad one `Button` at 110x34 widened all four columns and the
  window. When the control beside the new one declares no size it takes its
  cell the same way. `SizeRequest()` and not `Width`, which reads the
  allocation when nothing was declared -- every key on the canvas answered
  86x78 and the rule never fired. The `forms` phase builds a keypad.
- **The palette's new control and the tree's pick are scrolled into view**
  (`Designer.scrollIntoView`). The canvas shows ~360 pixels of a form at the
  starting size; a 520-high form put the palette's `Button` below the fold,
  selected and invisible. **Not from `reveal`**, which every selection runs: a
  press on the canvas is on something already in view, and scrolling under a
  drag moves the control by the scroll. The `forms` phase scrolls a 1400-high
  form both ways.
- **The free spot is searched every grid step, not past the widest control**
  (`placeFree`). Jumping from a column to beyond its widest control missed
  every hole beside a narrow one: on `examples/bound` the 440-wide Name field
  sent the search off the right edge and a TextBox landed on the Name label,
  with room beside the date picker. The `forms` phase has a crowded form.
- **The record editor was laid out for English** (`RecordForm.form`): *As:*,
  *Default:* and the three-line hint did not fit their Spanish (*Como:*,
  *Por defecto:*), the colons hidden under the fields and the hint over the
  *Holds* field. Not covered by `tests/ide`, which runs in English; seen in
  Spanish and measured with `Bounds()`. Its rules column is the file's tokens
  on purpose; `2 places` was not one and is `decimals 2` now.
- **What a component holds is not this form's** (`Designer.walksInto`,
  `owner`). A component from a shipped library the project uses is built for
  real inside a panel, and `examples/charts`' four `Chart`s each have a
  `DrawingArea` named `Canvas`: the control tree walked into them and opening
  the form threw "the tree already has a 'Canvas'", and once that was fixed a
  click on a chart selected its `Canvas`. Every walk now stops at a
  `Component` and a click climbs to the outermost one. The `forms` phase puts
  two `Chart`s in a panel; with `Report` the test passed red and green alike,
  because the suite's `Report`s come out as stand-ins.
- **Opening a project forgets the last one's test results** (`Tests.forget`):
  examples/plan, which has no tests, opened under examples/kanban's green rows.
- **A full form gets the place that hides least** (`placeFree`). With no hole
  anywhere it fell back to (16,16) and moved on only from a control at exactly
  those coordinates: `examples/sheets` -- *Open...* at (12,12), a table filling
  the rest -- took a new Button squarely over *Open...*. The places the search
  stops at are already weighed, so it keeps the one that covers the least of
  the others. The `forms` phase has a full form.
- **Undoing back to the saved depth is clean** (`Designer.dirty` is an
  accessor, `savedDepth`). Every undo marked the form dirty, so a control added
  and undone left a star, an enabled Save and -- the IDE killed -- a *Recover*
  offer. A save ends a gesture run (`undoMerge`, the grid's open edit), or an
  undo after it would land on the saved depth with something else on screen;
  `dirty = true` from outside (a recovered snapshot) means no depth is clean.
  The `menus` phase used to `ActSave` after undo-redo back to its save and
  hit a disabled command: it asserts the clean state now.
- **A method declared twice in a class is the later one, and nothing says
  so.** `ControlPort` had `describe(design, widget)` for `ide_state` and
  gained a `describe(args)` for `ide_describe`; the second replaced the first,
  and `ide_add_control` failed with `cannot read property 'trim' of
  undefined` from a stack that pointed at the line before. `bintana check`
  said nothing then; it says so now (`Names.twice`: a member declared again in
  one class, a field beside a method of its name), in the project pass and as
  you type.
- **A rename is not a property assignment.** `Name` set on the widget leaves
  `<Old>_Click` in the `.js` and the control answering nothing.
  `Designer.renameRefusal` (the checks, as data) and `applyRename` (handlers
  moved, form saved, undo cleared) are what `renameControl` is made of, for a
  caller with no dialog -- the control port renames that way, and
  `controledit` reads the `.js` after. Neither asks whether the name is a
  runtime global (`Runtime.Globals()`), which the check pass refuses at load;
  the port asks, the grid still does not.
- **`restore` puts the surface back, not the history.** A caller that pushes,
  tries and is refused -- the control port setting a value its setter refuses
  -- would leave its push on the stack as a step that undoes nothing, and
  would have thrown the redo away. `Designer.history()` and `rewind(history)`
  keep and put back both stacks, the saved depth and the dirty mark. And
  **`Designer.addControl` pushes its own step**: a caller that pushes before
  it makes the first Ctrl+Z do nothing visible, so the port leaves the push to
  it. `controledit` counts the stack around each refusal and undoes the
  control in one step.
- **A save rewrites the recovery snapshot** (`MainForm.afterSave` calls
  `Recovery.snapshot`). It waited for the tick, so a save and a kill within
  thirty seconds offered the pre-save form next time; `recovery` asserts it
  with the tick held.
- **A stand-in in a box writes no size it was not given** (`nodeOf`). It
  wrote `control.Width/Height` always -- the component's own `.form` size --
  so `examples/composites`' `Suggest` in a vertical panel saved `Width: 360`.
  The rule is the runtime serialiser's, with `SizeRequest()` against the one
  it was built with (`__built`) standing for "the designer resized it".
- **The grid offers no `Designing` or `Modified`** (`NOT_DESIGNED` in
  `PropertyGrid.js`): settable, so `PropertyNames` lists them, and in the
  serialiser's `NOT_SAVED`. A component's root showed `Designing` first.
- **Update translations counts what each catalogue has left**
  (`Translations.pending`, the catalogue editor's rule: empty or fuzzy) and
  says it in a Message. `examples/i18n` came out of it with three strings in
  English and a Toast. The `strings` phase also holds every example that ships
  `po/es.po` to translating all its prose -- `i18n`, `agenda` and `flood` did
  not. A second `msgmerge` over a catalogue filled by its own msgids marked
  one entry fuzzy (msgmerge's guess, honestly left to do), so the Toast case
  is asserted through `report` with a catalogue written by hand.
- **A list of strings is edited one item per line** (`ListForm`, opened from
  the button `PropertyGrid.isTextList` puts in the field). `Items` was one
  line of JSON: a size added to examples/flood's combo was `,"Huge (22×22)"`
  typed between brackets, and a missing quote answered "Unexpected end of JSON
  input". The answer is written into the field and applied, so it is one undo
  entry like a typed value. `ListForm` is a form like the others: its `.form`
  is a symlink in `tests/ide` and its `.js` is in both `project.btp`s. The
  `columns` phase drives it through the field's `IconClick`. (Its first draft
  used `TextArea`, which is no class: the multi-line one is `TextEditor`, and
  `Editor` is abstract. The `forms` phase's full form had the same
  `TextArea`, drawn as a stand-in without anyone noticing.)
- **The grid asks the declared type where the value is not enough**
  (`PropertyGrid.declares`, through `FormValues.returnsOf`). The editor was
  chosen by what the control held, and `Shortcut -> string|string[]` holds
  `""` until it is a list: no list button, so a second key could not be added
  from the grid, and once a list, one key typed back was a `JSON.parse`
  error. Now a field whose property declares `string[]` has the button, and
  its text is the list when it starts with `[` and the text otherwise. The
  `columns` phase drives both. The other editors stay chosen by value, which
  `testPropertyTypes` holds to the declaration for every fresh control.
- **A broken `project.btp` is said once per breakage** (`Manifest.update`,
  `broken` keyed by path and message). The class scan reads the manifest on
  every refresh and every save refreshes, so a `project.btp` typed broken in
  the IDE's own editor raised the modal at each save and each refocus, and
  the keys meant to repair it went to the dialog. `settings` reads it three
  times broken and expects one warning.
- **Opening a project forgets the tree's selected row** (`selectedCatalogue`
  and its four siblings). The new tree is built without a `Select`, and the
  row the IDE selects itself (the opened form) raises none when clicked again,
  so a double click in examples/vector opened examples/flood's `po/es.po`. The
  `tests` phase activates the IDE-selected row; activating row 0 instead
  changed the selection, cleared it through `Select`, and passed without the
  fix.
- **A run's last line goes through the catalogue** (`Runner.finished`,
  `Debugger`): "[finished ok]" and "[finished with code N]" were literals
  beside a translated "[stopped]", so examples/ledger -- whose whole result
  is the Output -- ended in English. The `strings` phase now runs the IDE's
  extractor over `ide/` and holds `ide/po/es.po` to translating every msgid
  it finds, fuzzy counting as not translated; it found only these two.
- **A console example opens on its `main`** (`MainForm.mainFile`: the source
  that declares the function, else the first). `openExample` already put a
  form example's first form on screen for the reason it gives -- *Nothing
  open* asks the person to know which file to look at -- and examples/ledger
  opened on exactly that, its tree collapsed. **A manifest with no `sources`
  loads every `.js`**, and the first version read `sources` alone, so
  examples/webhook, http, serve and session still opened on *Nothing open*;
  the scan's `.js` files stand in for them. `welcome` opens a ledger copy and
  a webhook copy.
- **A run that ends relists the project** (`listFiles` from
  `Runner.finished` and the debugger's end). `listFiles` is "everything that
  changes a file on disk ends here", and a run is one: examples/ledger's PDF
  was not in the tree until something else refreshed it. `running`'s child
  writes a file and the tree is asked for it.
- **A file written in code is not in the tree until `listFiles()` runs.**
  `FormFiles.writeForm` writes both files and registers the source, but
  `TabSet.open` resolves against the project tree; without the refresh it
  answers "the tree has no forms/Dialog1.form". `FormFiles.createForm` already
  refreshes, and the control port's `ide_new_form` had to learn it
  (2026-12-04).
- **The IDE is in front when its active form is `Focused`**
  (`MainForm.activeForm`). `Application.ActiveForm()` is GTK's
  `get_active_window`, the last window focused, and it stays the IDE's while
  another application is in front -- measured, and now asserted in
  `tests/windowing.sh`, since a bare Xvfb activates nothing. So `notify` and
  `alert` never sent a desktop notification. `export` gives `ActiveForm` that
  shape (a form that is not `Focused`) and expects the notification.
- **Run configurations' hint wraps beside the buttons** (`LblLcDefaults`:
  `Wrap`, 218 wide). It was one line 220 wide in a `Fixed` holding a sentence
  of 355 in English, so it ran on under Cancel and Save. `launch` measures it
  against Cancel's left edge. **And in Spanish it is three lines**, the last
  below the window's edge at 512 high: the form is 540 now, its bottom-anchored
  controls moved with it, and `launch` measures the catalogue's sentence --
  the suite runs in English, where two lines fit and the first fix looked done.
- **The designed project's icons and report pictures draw** (`openProject`).
  examples/vector's tool buttons were blank on the canvas -- the icons are in
  its `icons/`, and the IDE's search path had the IDE's -- and examples/report's
  logo was looked for in the IDE's folder, because `ReportDocument` read a
  relative `File` from `Application.Directory`. Both are public now
  (`Application.IconFolders`, `ReportDocument.Directory`) and set when a
  project opens; `welcome` opens examples/vector and examples/hello and asks
  `HasIcon` both times.
- **The outline lists top-level functions** (`Navigator.symbols`, and
  `Ctrl+Shift+O` with it). The written decision was methods alone, set when the
  regular expressions became the parser so as not to change two answers in one
  step; every console example then opened beside an empty panel. `Kind:
  "Function"` is a top-level declaration only (a nested one is a `Scope`), and
  `Outline.refresh` drops a function row whose `export` row is at the same line.
  `methodsOf` stays methods: a handler is a method. The `outline` phase asserts
  it.
- **A written handler gets one blank line, not two** (`insertMethod`): it
  put a newline before the method whatever the class ended with, and a body
  that closed on a blank line (examples/usage) got a second. `handlers` makes
  the class end that way before writing one.
- **The report designer's band names are translated and stay in the margin**:
  *Report header* and the rest were English, and drawn over the band's own
  content (the logo, the *Category* heading) since nothing held them to the
  page's margin.
- **The palette goes into the selected container**, as VB's does into a
  selected frame -- so in `todo`, a `RowList` selected only to change its
  height took the new `Button` as a row. That is the decision and it stands;
  it reads as a trap the first time.
- **Undo and Redo were grey while typing** (`widgets.md`, *Editors*):
  `Editor_Change` reads them again on the next turn.
- **Projects go in `~/Bintana` when nothing says otherwise**
  (`MainForm.defaultProjectsBase`, made by `readyBase` the first time it is
  used). Home was the fallback, and the examples landed loose in it; `notes`
  copied to `~/notes` keeps its data in `~/Notes`, one folder on Windows and
  macOS. A missing folder typed by hand is still refused. The suite runs in the
  person's own home, so the `welcome` phase points the default at a scratch
  folder instead of making the real one.
- Seen and left: the designer does not wear the project's `app.css` (a CSS
  provider is display-wide and would restyle the IDE); the editor copies an
  indentation and never adds one after `{` (GtkSourceView 5 has no JavaScript
  indenter; *Format code* fixes it); the examples list has no type-ahead.

## A whole application, built as a newcomer would

Walked 2026-11-23 on Windows: an expense list (a search box, a `TableView`, a
total, an *add* dialog with a `ComboBox`, SQLite underneath), designed through
the palette and the property grid, run, run again, then packaged. What it
tripped on, each fixed and asserted in `tests/ide`:

- **Whoever writes a file an open tab shows calls `TabSet.wrote(name)`.** The
  tab's watch compares the disk with `state.onDisk`, and `Designer.save()` --
  called directly by `renameControl` and by renaming actions -- wrote the
  `.form` without updating it. The watch then flagged the IDE's own write as
  foreign and Save All skipped the tab: everything designed after naming the
  controls was lost, under a notice that blamed nobody. `Designer.save` now
  says it wrote; `unsaved` asserts `onDisk` right after a rename, since the
  watch's own event comes when it comes.
- **A prompt that offers a folder selects only the name** (`AskForm.selectName`):
  `SetFocus` selects all, and a name typed over `forms/Form2` made a root-level
  form.
- **A field's Text is data** (`VALUE_TEXT` in `Designer.js`): `newControl`
  seeded every `Text` with the control's name, and a search box then filtered
  by `TextBox1`.
- **`tar` on Windows is bsdtar unless MSYS is ahead of it**, and bsdtar refuses
  `--force-local`. The suite runs under MSYS and saw GNU tar, so Export was
  green here and broken on every plain Windows. `Exporter.tar()` asks
  `tar --version`; `export` drives `System32\tar.exe` by its path.
- **The IDE could export the tree but not package it.** `tools/pack.sh` and
  `lib/package` had the Flatpak build context -- metainfo, `.desktop`, icon,
  the project and the manifest -- and the File menu had no door. *Package for
  Flatpak…* asks for a folder and writes `<project>-flatpak/` inside it, so
  choosing the projects folder does not drop four files among the projects.
  **The metainfo is checked before the folder**, as `Installer` checks the id:
  a new project has none until *Application info* writes one, so the sentence
  comes first and the dialog opens; the library's refusal after a folder was
  picked was too late to be useful. On success the Output carries
  `flatpak-builder <manifest>`, the command the next step copies. The `export`
  phase stands in for `Metainfo.find`, `Package.Write`, `Dialog.OpenFolder`
  and `Message.Info`, so all of it is driven without a window.
- **The installer's refusal for no id came after the chooser.** `Installer.run`
  reads `ide.manifest.read()` -- `Package.configOf` throws on exactly this --
  and opens Project settings on `TxtPrId`. A project made since the id became
  required always has one; this is for a manifest edited by hand.

It also wrote `Application.DataDirectory`, which did not exist, for the
database -- the first name a person reaches for. That walk is what made the
id required and the directories named by it; see *Every project has an id*
below.

**The second walk, 2026-11-24**: an exchange-rate viewer -- a menu bar made
in the menu editor, a `TableView` filled by `Http.Get` from a local
`Http.Server` the probe ran in the IDE's process, a `Report` designed with a
double click and saved with `SavePdf`, Check, and the Windows installer
through `makensis`. The installer refuses a development checkout (it stages
`bin/bintana.exe` from the runtime's own tree), so that half ran from a tree
`tools/windows-portable.sh` made. What it found:

- **`Report` was nowhere in the palette**, being `lib/report`'s, and nothing
  said so; the way to it was a list in Project settings one has to know to
  open. The palette's last tab, *More*, offers each library this machine has
  and the project does not use, with the components it brings
  (`Classes.offeredLibraries`); a click names it in `uses`
  (`Manifest.useLibrary`) and shows its tab.
- **The menu editor could not make a second menu on the bar.** *Submenu* goes
  inside a selected menu, and a `TreeView` with rows always has a selection,
  so *Ayuda* landed inside *Archivo*. *Menu* (`BtnMenu_Click`) appends to the
  bar whatever is selected.
- **A Report off the palette opened the designer with no band**, and Add said
  *Add a Detail band first*. `ReportForm.edit` proposes a page header and a
  detail, the detail selected, on its copy.
- **The installer threw after writing the setup**: `Directory.DeleteTree` of
  its build folder met MSYS2's read-only `zoneinfo` files, which `g_remove`
  refuses on Windows -- and then tries `rmdir` on, so the error said *invalid
  argument* about the root. The runtime now clears the bit on what it is
  deleting anyway and names the entry that would not go
  (`bta_sys.c`, `delete_entry`); the installer logs a cleanup failure instead
  of throwing past its own success.
- **`this.MnuImprimir.Emit("Click")` was called an assignment** by the member
  check. The sentence now follows the line: a call is a TypeError, an
  assignment does nothing, a read is undefined -- with the nearest member when
  one is close. (A menu item is raised with `Click()`; it has no `Emit`.)
- **The first HTTP request of a process takes 2.4-3 s on Windows**, a request
  to `127.0.0.1` included: GIO's proxy resolver (MSYS2 ships `libproxy` and
  `gnome`, both measured) runs WPAD discovery, because Windows' default
  *Automatically detect settings* is on (`DefaultConnectionSettings` flags
  `0x09`). `GIO_USE_PROXY_RESOLVER=dummy` makes it 14 ms. Fixed the next day
  with a resolver that asks WinHTTP (`bta_proxy.c`, and *Proxies* in
  `network.md`).

## Every application has an id

Decided 2026-11-23: the id stopped being optional for a project that runs,
because one that grew always reached something that needs it -- the installer,
the metainfo, `singleInstance`, a toast on Windows -- and was refused there,
after the name was in a dozen files. **An application -- a project with
`startup` or `main` -- declares one; a library has neither and none**, and the
hosts say it is a library rather than asking for an id. The runtime refuses an
application without one (`bta_project_id_ok`); `ProjectFile.Validate` says it
first; and nothing the IDE makes as an application is without one:

- **`NewProjectForm.suggestId(name)` proposes it**: the prefix the last
  project was made with (`newProject.idPrefix` in Settings), or
  `io.github.<login>` the first time, and the name as one element. The field
  follows the name until the person types in it -- a `TextBox`'s `Change` is
  GTK's and comes for an assignment too, so the proposal is written under a
  flag (`proposing`) that tells it from typing.
- **`createProject` and `createConsoleProject` take the proposal when given
  no id**, and always write the metainfo now, since there is always a name
  for the file.
- **`ConfigDirectory` and `DataDirectory` are `<config>/<id>` and
  `<data>/<id>`**: a project's settings moved when this landed (no migration,
  by decision), the IDE's own and the suite's included. **`CacheDirectory`**
  is the third: `<cache>/<id>`, and on Windows `%LOCALAPPDATA%\<id>\Cache`,
  because `g_get_user_cache_dir` answers the browser's INetCache there
  (`bta_app_cache_path`).
- **The id's format is the runtime's in every door**: `bta_project_id_ok`
  (`g_application_id_is_valid`), `ProjectFile.idValid` in the dialogs and in
  `ProjectFile.Validate`, and `Check.manifest`, which only said *missing* until
  2026-11-23. It matters more than it did: the id is a folder name now, and
  `"../x"` is a path out of the config.
- **A new id leaves the old folders behind, and only says so.** Project
  settings shows a line under the field (`LblPrIdNote`) while the id typed is
  not the project's, and `bintana apps remove` names the folders it does not
  delete (`Apps.Kept`, which reads the id off the `<id>.devel` entry, since the
  project may be what was deleted). A line and not a modal: the suite changes
  the id five times in a row, and so does a person correcting a typo.
- **A library is not an application.** It has no id; `Check` warns if one
  declares it, and `bintana test` runs it under the test host's id,
  `io.github.getbintana.Test`, so a library's tests have a real
  `Application.Id` and directories without inventing one for the library. A
  library with a display half runs them in the graphical host, because they
  may build controls; one without, in the console.

## Breakpoints: on, off, kept

**The marks are the state, both kinds.** A breakpoint on is a `Bookmark`
mark, one off is an `Inactive` mark (a runtime kind added for it: a hollow
circle that moves with the editing like any mark), and `Debugger.list()` reads
them live from every open editor and from `marks`/`offMarks` for closed files
-- so the Breakpoints page, `snapshot()` and `all()` (what a run arms: the on
ones only) cannot disagree with the gutter.

- **The settings follow the mark, and only because `follow` moves them.** GTK
  moves a mark with its text and says nothing, and a condition is kept by
  `file:line`: a line typed above left it behind, so the breakpoint stopped every
  time and the next one put on the old line got it. `Editor_Change` calls
  `Debugger.edited`, and `list()` and `all()` ask for every open tab, since a
  rename edits the ones behind. Marks keep their order, so the same number of them
  elsewhere is an edit, and the first is still the first. A mark that is moved on
  purpose (`armed`) is unmarked and marked and then followed, never both followed
  and moved by hand. What the run knows it by (`ids`, `hitCounts`) moves too, or
  F9 on a line that moved during a run clears nothing.
- **A deleted line does not take its breakpoint**: GTK leaves the mark on the line
  below, which is what brings it back on Undo, and its settings stay with it. Two
  that end on one line are one breakpoint, the settings the lower one's.
- **Switching projects never cleared the debugger.** `marks` is keyed by the
  project-relative path, so a project opened after another armed the other's
  `Main.js:12` in its own `Main.js`. `openProject` now calls
  `debugger_.load(session.debugOf(dir))` -- which `reset()`s first -- after the
  tabs are discarded and before `restoreTabs`, so each reopened tab finds its
  marks in the map the way a closed file's always did. `tests/ide`'s debug phase
  opens a twin project with a file of the same path, and goes red without it.
- **`load` touches no editor.** What it replaces is the memory of closed files;
  an open tab's marks are its editor's. In the real flow the tabs are gone by
  then; a test that calls `load` with a tab open has to set that file aside.
- **The session keeps the debugger in `session.projects[dir].debug`**:
  `{ breakpoints: [{ file, line, off?, when?, log?, hits? }], watches }`, and an
  entry with no tabs but a breakpoint is kept. A settings file is something a
  person edits, so `load` skips an entry of the wrong shape and a hit count the
  dialog would refuse.
- **The passes are asked at every stop** (`{"do":"hits"}`) and cleared when a
  run starts, not when it ends, so the last run's counts stay on the page.
- **`Watch` is enabled by `refresh()`, and typing in its box does not call it.**
  The expression field has no `Change` handler: its `Text` moved, `refresh()`
  did not, and the button stayed grey from the empty state until a tab switch
  or another event refreshed the window -- measured 2026-11-25, the first
  watch of a stopped program. `TxtImmediate_Change` now sets the same
  `BtnWatch.Enabled`; `BtnWatch_Click` turns it off when it clears the box.

## Edit and continue

**`HotSwap.Plan` is pure and the debugger is the plumbing.** `Debugger.start`
reads every project `.js` from disk after the save (`loaded`), `TabSet.save`
and `saveAllDirty` call `debugger_.saved(file, text)` after `checkSyntax`, and
the answers are collected per save (`swaps`, by the command id) before one
report. The design and the measured limits are in
[`plans/debug-plan.md`](../plans/debug-plan.md#edit-and-continue-a-member-at-a-time).

- **A save the program does not take whole is not the new baseline**, so the
  next save sends the applied members again (the runtime answers the same) and
  the refusal stays said until the run ends.
- **The tab's italics are `TabSet.render` asking `debugger_.behind(file)`**;
  every place that changes it calls `render`, since the label is only redrawn
  there.
- **A breakpoint moves with the editing that a hot save is**: the debug phase's
  cleanup forgets its file's breakpoints wherever they are, since F9 on the old
  line would add one.


## Databases in the IDE

- **`Data.open(db)` is the one place the IDE opens a database**, for the Data
  view, the designer's table list (`Binding.tablesOf`) and the connection
  dialog's *Connect*: `Database.Sqlite` for a file, `Database.Odbc` for a
  server. An ODBC password is never in the project -- a `.conn` names the
  environment variable (`password_env`) and a form's part sets it in code the
  IDE cannot run -- so a part opens in the IDE only when its DSN carries it.
- **A server is never asked on a keystroke**: the dialog connects on its
  button, the designer's table list keeps a server's answer for 30 s, and the
  console reads a select over ODBC a row at a time up to what it shows.
- `tests/ide` names sqliteodbc by its library's path (`Driver=/…/libsqlite3odbc.so`,
  which unixODBC accepts) so it reads nothing the machine registered, and
  skips the ODBC half without one.

## Git's two streams, and a commit is a job (2026-12-23)

- **`Git.run` answers `out` and `said`.** Git warns on stderr and goes on; with
  both streams in one, a folder it could not open was the first record of
  `status` and the changed files after it were gone from the panel. `out` is
  parsed, `said` is what a person reads -- `switch` talks on stderr.
- **`Git.commit(message, done)` is an `Exec.Run`**: hooks take what they take,
  and through `run` they were killed at eight seconds with the window frozen and
  nothing said. Two callers, the Changes page and `GitForm`, and both show what
  git or the hook answered.

## Renames that left the code behind (2026-12-23)

- **`applyRename` passes the names on the canvas**, not the `.form`'s: a control
  dropped and used in the code before the first save is not in the file.
- **A menu item's rename moves `<Old>_Click`**, by `setActions`' bargain: not
  undoable, the form saved. `MenuForm` keeps what each item was called by the
  item itself, so one moved about the tree is still known; and an `onAccept` that
  answers `false` leaves the dialog up with the edit in it.
- **The translation editor is keyed by the whole path.** `po/es.po` is a file in
  every project, and the window on the last one's came up for this one's.
  `leaveProject` asks about them and `openProject` closes them.

## A shortcut that is pressed (2026-12-28)

- **`KeyPress` is enough to capture one**, measured with real keys under `xfwm4`:
  each combination captured was given to a `Button.Shortcut` and pressed again.
  The key arrives by its GDK name, so `ISO_Left_Tab` is Shift+Tab and Ctrl and `+`
  is `plus` with Shift held; `ShortcutForm.spec` leaves that Shift out, and GTK
  still matches it. A combination a menu of the window behind has reaches the
  modal dialog and not the menu. Super is not in `KeyPress`' arguments.
- **A focusable `Panel` listens, not the form**: with the focus on a button, Enter
  and space are the button's and Tab is GTK's, so the dialog can be left with the
  keyboard.
