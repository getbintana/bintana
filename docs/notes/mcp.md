# Driving a Bintana application from outside: MCP

**Status: the library and the IDE's control port are in the tree, with no
runtime change.** What an application author reads is elsewhere: `llm/mcp.md`,
the `McpServer` and `McpCall` reference pages and the IDE guide's *An agent at
the IDE* in `bintana-docs`, and guides 08 and 12 in `bintana-llm`.

| what | who it is for |
|---|---|
| `lib/mcp` -- the protocol and its transports | any Bintana application that publishes its own functions as tools |
| `ide/modules/ControlPort.js`, `ControlTools.js`, `ide/forms/AgentForm` | an agent working **with the IDE open**: it changes the live designer and editor, and writes the files only on Save |
| `examples/mcp-paint` | the smallest application with tools of its own |

An agent writing a console program needs none of this: the guide for writing
an application with no IDE and `bintana check` are its tools.

## The library

An application names `"mcp"` in its `uses` and registers only what it allows:

```js
this.mcp = new McpServer({ Name: "notes", Version: Application.Version, Token: token });
this.mcp.Tool("notes_list", "Every note", { type: "object", properties: {} },
              () => this.listNotes(), { ReadOnly: true });
this.mcp.Start(7333);
```

**The library is the skeleton and nothing more**: the protocol (tools, their
kinds, the schema checked, versions, content, a held answer) and its two
transports with the checks the transport itself needs (`Host`, `Origin`, a
bearer `Token`). No command-line flag, no stored token, no window, no activity
log, no shared control: when the server starts, on which port, where its token
lives and what the person sees are the application's. The IDE's `--control`,
`control-token` and Agent access window are the IDE's answers, built on this
like any application's would be; `mcp-paint` gives its own, smaller ones.

`Tool(name, description, schema, handler, [options])` registers the
application's function; `Start([port])` listens on loopback (`0` asks the
system, a path is a Unix socket) and answers `Url`; `Stop()` closes it and
ends every held call. `Name`/`Version` are `serverInfo`, `Instructions` is the
sentence the client shows its model, `Host` is `"local"` unless it is
explicitly `"any"`, and `Token`, when given, requires
`Authorization: Bearer <token>` on every request. **With no token the server
works the same**, and the boundary is loopback and the two checks below.

**The tools are the application's, and that is the design.** A generic
`set_property` over a live window is remote control with no business rules
and no undo; an application publishes the actions that mean something
(`notes_add`, `invoice_post`) and nothing more. The one generic tool worth
having is read-only: the state an agent needs to choose what to call.

**Loopback is not a boundary against a browser**, so two checks come before
the token and answer `403` whatever it says. Any page the person has open can
POST to `127.0.0.1` -- a `text/plain` body needs no preflight, and the page
need not read the answer for the tool to run -- and a name the page controls
can be re-pointed at `127.0.0.1` after it loaded (DNS rebinding), which makes
the request same-origin. So a request with an `Origin` is refused unless the
origin is in `Origins` (empty by default: an MCP client is not a page and
sends none), and on a loopback port the `Host:` must be `127.0.0.1`,
`localhost` or `[::1]` with that port, since a rebound request arrives under
the attacker's name. A Unix socket and `Host: "any"` skip the second check.
The checks do not depend on the token: a server with none keeps them.

**A tool that waits holds its call.** A handler runs on the GTK loop, so an
`Exec.Wait` in it would freeze the window for as long as the child runs. The
handler's second argument is an `McpCall`: `call.Hold([timeout])` inside the
handler lets it return unanswered, and `call.Answer(value)` or
`call.Fail(error)` answers from the callback -- `HttpRequest.Hold`'s bargain,
one level up, with the HTTP request under it held with no deadline of its own.
The call's deadline is 30 s unless told, and passing it is a tool error that
names the tool, which the client can read, rather than the request's bare
`503`; an `Answer` after it says `false`, and so does one after `Stop`. A batch
answers when its last held call has, in the batch's order. A late answer runs
inside the application's own callback, so a transport that cannot take it any
more is swallowed there rather than thrown into an `Exec`'s exit.

**The library checks the schema, so no application has to.** `invalid` holds
the arguments to the tool's schema before the handler runs -- `type` (one or a
list), `required`, `properties`, `additionalProperties: false`, `enum`,
`items`, nested -- and a call that does not fit is a tool error that names the
place (`strict: at.x is required`, `tags[1] must be a string, not a number
(2)`), which is what the model reads to correct the call. A keyword it does not
know is not checked, rather than refused: the schema is the application's. The
protocol allows a JSON-RPC `-32602` instead; a tool error is chosen because a
client shows it to the model, and a protocol error it may not.

**A tool says what kind it is.** The fifth argument -- `Title`, `ReadOnly`,
`Destructive`, `Idempotent`, `OpenWorld` -- is published as `title` and
`annotations`, and a client uses them to decide what to ask the person before a
call (one that only reads can go through). Only what the application wrote is
published: the protocol's defaults for an unmarked tool are the client's to
assume.

**An answer is data, or a picture.** A plain object returned is also
`structuredContent`, so a client reads it as data without parsing the text (an
array is only text: `structuredContent` is an object). `McpServer.Image(bytes,
[mimeType])` is image content, alone or in an array beside strings.

**Versions are negotiated.** `initialize` keeps the client's version when it is
one of `2025-06-18`, `2025-03-26` and `2024-11-05` -- the tools half is the
same in the three -- and offers `2025-06-18` otherwise: the client decides
whether it can talk to that. A later request whose `MCP-Protocol-Version`
header names a version never offered is `400`, as the transport asks.

**HTTP for a window, stdio for a program the client launches.** An
application with a window is already running when the agent arrives, so the
client connects to it: `lib/mcp` uses `Http.Server`, a global every Bintana
application has, and adds no privileged API. `McpServer.Serve()` is the other
transport, for a `main` a client launches as a command: one message a line on
stdin, one answer a line on stdout, until stdin ends. **It reads with
`Console.ReadLine`, which blocks the loop**, so a held call could never be
answered there -- the timer, the child's exit, the task's `Done` would all wait
for a turn that does not come until the input ends. `Hold` is refused on stdio
with that sentence instead (with the refusal taken out, the test's client
waited until its 20 s guard). A `Task` cannot read stdin for it: a worker's
`Console` has no `ReadLine` (measured 2026-12-20). A read that does not block
would be a runtime verb; nothing here needs one today.

`tests/headless/projects/mcp` is the library's test, a server in the same
process asked over `Http.Post`: `initialize`, `tools/list`, a tool, a refusal,
a notification, a batch, a wrong token, the token changed while it listens, the
SSE fallback; held calls (answered
late, failed late, past their time with the late `Answer` saying `false`,
answered before the handler returned, `Answer` without `Hold` refused, a batch
waiting for one); the schema refusing seven ways and a call that fits running
once; the annotations, `structuredContent` and images; the version kept or
offered and an unknown header refused; a server with no token; stdio, the
project starting itself again with `--stdio` as a child; a page's `Origin` and
a rebound `Host`. `tests/headless.sh` runs it in the core.

## The live IDE

```sh
bintana-gui ide <project> --control 7333
```

The IDE is a `startup` project like any other; `--control` (or the Agent
access window) starts an `McpServer` on loopback inside its process, at `/mcp`,
and the IDE logs the address and the token. A client that speaks the
Streamable HTTP transport connects to `http://127.0.0.1:7333/mcp`. In OpenCode:

```json
{
  "mcp": {
    "bintana_live": {
      "type": "remote",
      "url": "http://127.0.0.1:7333/mcp",
      "headers": { "Authorization": "Bearer <the token the IDE logged>" },
      "enabled": true
    }
  }
}
```

**`--control` takes a port, or a path where no project is.** Its value is a
socket path when it is absolute, and a project is a path too: `ide --control
~/app` must open the project, not listen on a socket called `~/app`.
`ControlPort.commandLine` takes the next word only when it is digits, or an
absolute path that is neither a directory nor a `.btp`; anything else is the
project, and the port is `0`.

**The token is kept, not made per run**: `ControlPort.token()` writes sixteen
random bytes in hex to `control-token` in the IDE's `Application.ConfigDirectory`
the first time and reads it back after, so a client is configured once.
Deleting the file revokes it, and the next start makes another. A file that is
not 32 hex digits is replaced, not trusted. It is not in `Keyring`, on purpose:
that answers through a callback and the Secret Service may prompt to unlock
first, so the port would start late or not at all, and the token is in plain
text in the client's configuration anyway.

**Edit > Agent access... is the same port, from the menu and in sight.**
`AgentForm` is an ordinary form with no privileged call:

- a check box opens and closes the port (`MainForm.startControl` and
  `stopControl`), beside the port number, `0` for one the system picks. The
  number is remembered (`control.port` in `Settings`); **whether the port is
  open is not** -- each session starts closed unless `--control` asked, because
  a door a click left open last week is not a decision made today;
- the address and the token, each with a Copy button, and the client's
  configuration ready to paste;
- **New token...** asks, replaces the file and, if the port is open, gives it the
  new token (`ControlPort.renewToken`, `McpServer.Token`): a client holding the
  old one is refused from the next request. **The port is not closed for it**:
  it used to be, to listen again on the same number, and on Windows CI that
  number was refused as already in use (2027-01-01), so the port was lost;
- **"Require a token"** can be unticked, for a client that cannot send a
  header (remembered as `control.token`, read at every start so `--control`
  follows it too). The open port takes that at once, with no token; any
  program on this computer can then drive the IDE, the window says so in those
  words, and a web page still cannot. On unless unticked: the IDE writes code
  that is then run;
- what the agent did, newest first, filled again after every call
  (`MainForm.agentChanged`). **Every call that changes something is also a line
  in Output** -- `Agent: 10:30:34 Delete a control (NoSuchControl) -- refused:
  ...` -- refused or not, so it can be read after the window is closed; a tool
  marked `ReadOnly` is listed but not written there, or polling `ide_state`
  would bury the rest.

The window is not modal, so the person keeps working and watches.

**The twenty-six tools are the IDE's own modules**, not a parallel model of the
form, in four groups: what to look at, what to change, code, and the result.
Their definitions -- descriptions, schemas, kinds -- are `ControlTools.js`; what
each does is `ControlPort.js`.

| tool | what it calls |
|---|---|
| `ide_state` | the project, every open tab and its dirty mark, the designer's form, selection and controls with their geometry |
| `ide_classes` | the palette's tabs as this build offers them (`PALETTE`), and the components `design.components` offers beside them |
| `ide_describe` | `Widget.Members` through the completion engine (a project class read from its sources) -- each property's `Type`, its member's `Returns` --, `Widget.PropertyOptions`, `Widget.EventNames`/`EventSignature`/`EventDoc` -- each member with the description the editor's completion shows |
| `ide_get_control` | `Designer.nodeOf`, the serialiser's reading of a control; its children, events, and the handlers `FormFiles.handlersIn` finds for it |
| `ide_new_project` | `MainForm.createProject` -- project.btp, metainfo, app.css, `forms/Form1.form` and its `.js`, rescanned and opened |
| `ide_open_form` | `TabSet.open` / `switchTo` |
| `ide_new_form` | `FormFiles.writeForm` + `ide.listFiles()` + `TabSet.open` |
| `ide_add_control` | `Designer.addControl` -- placed, selected, on the canvas, one undo step, tab dirty |
| `ide_set_properties` | each value held to its property's type and values by `FormValues` (check's rule, check's sentence), then through the live widget's setter (or `Designer.setFormProperty`), all in one undo step and all or none; `Name` through `Designer.applyRename` |
| `ide_select` | `Designer.select` / `scrollIntoView` |
| `ide_delete` | `Designer.deleteSelected` |
| `ide_undo`, `ide_redo` | `Designer.undo` / `redo`, Ctrl+Z's road |
| `ide_add_handler` | `FormFiles.openHandler` -- writes `<Control>_<Event>()` and opens the `.js` tab at it |
| `ide_open_source` | `TabSet.open` for a `.js` or any text file of the project |
| `ide_get_source` | an open tab's editor text, unsaved edits included, or the file on disk -- nothing opened or switched |
| `ide_edit_source` | the editor's `Search` + `FindNext` + `Replace` on the one place `old_text` occurs: one step of the editor's own undo |
| `ide_set_method` | `FormFiles.setMethodBody` + the editor's `Text` -- the body of one method, signature kept |
| `ide_set_source` | the editor's `Text`, the whole file |
| `ide_save` | `TabSet.save`, the Save button's road -- refused when the file changed on disk, which the person settles at the bar over the tab |
| `ide_check` | `bintana check` on the project as it is on disk, through `Exec.Run` with the call held: the window keeps working while it runs |
| `ide_problems` | `Check.run` (the project pass, in process, cached) and every source of the Problems panel: the code's live checks and the last run's errors |
| `ide_capture` | `Capture` of the designer's surface, answered with `McpServer.Image` |
| `ide_run` | `MainForm.run`, F5's road -- every dirty tab saved, the chosen launch configuration -- held until the program exits or `wait_ms` passes |
| `ide_output` | `Runner.lines`, what the run printed (the last 5000 lines), its exit code, and the line to read from next |
| `ide_stop` | `Runner.stop`, the Stop button's road, held until the program has ended |

**An agent must not edit blind.** Without the first group it would guess a
class and a property and learn from the error; without the last it could not
read what Problems said, what the program printed or how the form looks. Each
tool takes the road a person takes, and a few are worth their reasons:

- **The disk is an output.** `ide_add_control` places the control, selects it
  and calls `touch()`, which refreshes the canvas and marks the tab; the
  `.form` keeps its bytes until `ide_save` writes it -- the canonical form
  `File.SaveJson` writes. A value the widget's setter refuses (`Width: "wide"
  is not a number`) is the tool's error, and the edit is put back.
- **One call is one undo step, and a refusal leaves none.**
  `Designer.addControl` pushes its own step, and the name and properties the
  call sets ride on it, so one Ctrl+Z takes the whole call back.
  `Designer.restore` puts the surface back but not the stacks, so the tools
  keep `Designer.history()` and `rewind` it when the setter refuses: no step
  that undoes nothing, no redo thrown away. `ide_set_properties` sets several
  values the same way, all or none.
- **A value is held to its type before the setter.** The setter is the
  authority for what it knows (a range, a key), but a boolean setter takes
  `"false"` as `true` and `0` as `false` without a word, so the port asks
  `FormValues` first -- the rule `bintana check` asks of a `.form` -- and an
  agent reads the same sentence either way: `Button.Visible is "false", not
  true or false`, `write 120, a number`. `ide_describe` gives each
  property's `Type`, so the agent can send the right one the first time.
- **`Name` is a rename, by the grid's road.** A name set on the widget would
  leave its handlers in the `.js` under the old one, and the control would
  answer nothing. `Designer.renameRefusal` answers why a name is not free (not
  an identifier, taken, or already the prefix of handlers in the code) as data,
  and `applyRename` moves the handlers, saves the form and clears the undo --
  so the grid keeps its dialogs and the port says the same as a sentence. The
  port also refuses a name in `Runtime.Globals()` (`Timer`, `File`), which
  would make the loader refuse the form.
- **A designer tool brings the form back.** `ide_add_handler` and
  `ide_set_method` leave the `.js` tab active; the next designer tool finds the
  `.form` beside it and switches to it first, the move a person makes.
- **`ide_edit_source` is how an agent edits code.** An exact `old_text` that
  occurs once becomes `new_text` -- the edit agents are best at -- and it goes
  through the editor's search and replace, so it is one step of the editor's
  undo. `ide_set_source` and `ide_set_method` set the whole buffer, which GTK
  takes as a new document and drops the history. Measured before it was
  written: `Search` finds a literal of several lines with brackets and `//` in
  it, `Replace` needs `FindNext` first (`Search` does not move the cursor),
  and `Undo` brings the old text back.
- **`ide_set_method` writes a body.** `body` is what goes inside the braces;
  the brace reader is `FormFiles.setMethodBody`, which shares `endOfBlock` with
  `insertMethod` rather than carrying a second counter. A signature that spans
  lines is left alone on purpose: the Events page writes them on one.
- **Adding a handler writes a file before `ide_save`**: `FormFiles.openHandler`
  saves a dirty `.form` first so the two files never describe different forms,
  then inserts the method and puts the caret in its body.
- **`ide_new_project` and `ide_new_form` take the dialogs' roads.** A dialog
  cannot answer an MCP call, so everything the New project dialog would have
  asked is checked first (an empty directory, no dirty tabs, a valid id) and
  refused with a sentence. A form written in code is not in the tree until
  `ide.listFiles()` runs -- `TabSet.open` resolves against it and would answer
  "the tree has no forms/Dialog1.form" -- so `ide_new_form` refreshes as
  `FormFiles.createForm` does.
- **`ide_run` opens the program's window on the person's screen**, as F5
  does; the person is at the IDE, and the agent ran what they would have run.
  The call is held until the program exits or `wait_ms` passes, so a program
  that throws in `Form_Open` answers its error in the same call. The runner
  keeps the run's lines for the port (`Runner.lines`, bounded, `dropped`
  counting what the bound let go).

`tests/ide` drives all of it over HTTP: `control` (the command line, the
token kept and read back, no token `401`, a page's `Origin` `403`, the
annotations, a schema refusal), `controledit` (the editing tools on a form of
their own, the undo stack counted around every refusal, a rename moving its
handler, `ide_check` seen held while `bintana check` runs), `controltools`
(discovery, several properties at once, undo and redo, code read and edited,
Problems, the canvas as a PNG, a program run to its exit, a project made from
nothing whose form runs until stopped) and `agentform` (the window through its
own controls, a new token, the token turned off and on).

## An example: mcp-paint

`examples/mcp-paint` is a canvas of points, lines, arrows and text with no
drawing tools of its own; the agent is the tool:

```sh
./build/bintana examples/mcp-paint --mcp 7333
```

`--mcp` is the example's own flag, read by a function of its own: the library
knows no command line. `canvas_state` answers the canvas size and the figures;
`canvas_view` answers the canvas as a picture (`Capture`, through
`McpServer.Image`), so the agent looks at what it drew; `draw_batch` takes a
whole list of figures, validates every one before any lands, appends, saves
`paint.json` and repaints once; `draw_clear` empties it; `draw_export` writes
the same `Draw` as a PNG. Each tool says what kind it is, and the server takes a
token made for the run, logged with the address. A figure is one of

    { "kind": "point", "x": 40, "y": 40, "size": 8, "color": "#2980b9" }
    { "kind": "line",  "x1": 40, "y1": 40, "x2": 400, "y2": 40, "width": 3 }
    { "kind": "arrow", "x1": 220, "y1": 170, "x2": 220, "y2": 230 }
    { "kind": "text",  "x": 60, "y": 80, "text": "Sala", "size": 20 }

Measured with `XDG_DATA_HOME` in `/tmp`: a small floor plan -- four walls, an
interior wall, a door arrow, a window, three labels and a point, eleven
figures -- went in one call and one repaint, and `draw_export` wrote a 640x428
PNG with each figure's colour where it was asked. A batch whose second figure
is `"kind":"nope"` is refused by the schema before the handler runs
(`draw_batch: items[1].kind must be one of "point", "line", "arrow", "text"`)
and leaves the count where it was; `canvas_view`, read back with `curl`, is
the PNG of what was just drawn.

**Why this example.** A person asking for a technical plan is not asking to
drag thirty lines; the work is deciding where they go, which is what a model
does well. One prompt and one batch beat drawing it by hand, and the canvas
shows the result as it arrives.

## What the runtime already had

| what | how it is used |
|---|---|
| `Http.Server` | the HTTP transport: `SocketPath` or loopback `Port`, `Request`, `Answer`, `Hold`, `MaxBody` |
| `Console.ReadLine` / `WriteLine` | the stdio transport: a line each way, blocking read, `null` at end of input, every write flushed |
| `JSON`, `Bytes.ToBase64` | the protocol, and image content |
| `Exec.Run` | `ide_check`, held until the child exits |
| `Widget.Members`, `PropertyOptions`, `EventSignature`, `EventDoc` | what a class is, for `ide_describe` |
| `Capture` | the designer's surface and the paint canvas as PNGs |
| `Designer`, `TabSet`, `FormFiles`, `Runner`, `Check` | the IDE's own model: every tool goes through them |

Two traps were paid for:

- **`Widget.Member` answers `""`, not `null`, for a member the class does not
  have.** `Widget.Member("Button", "Nope")` is falsy and
  `Widget.Member("Button", "Width")` is `"Property"`; a `=== null` test calls
  every typo "read-only".
- **A method declared twice in a class is the later one.** `ControlPort`'s
  `describe(design, widget)` for `ide_state` and a second `describe(args)`
  were one method; `bintana check` reports it now (`Names.twice`).

## The gap that is left: a property has no type

`Widget.Member` says a member's *kind*, never what it holds. The setter is the
only authority, and it answers at run time -- which the live IDE gets for free.
`bintana check` parses names and classes but does not build the form, so
`Width: "wide"` passes it and fails when the project runs (measured). The fix
is in the class table -- publish a property's type in its member row, or make
`check` apply values to a form model with no window.

## Still open

- **A read of stdin that does not block** would let `Serve` hold calls and
  answer more than one at a time. It is the runtime's (GIO's asynchronous line
  reads, or `Console.ReadLine` inside a `Task`), and nothing needs it: an
  application with a window speaks HTTP, and a console program is written
  with the guide and `bintana check`.
- **`examples/mcp-paint`'s tools are measured by hand** (with `curl`, on a
  virtual display), not by the suite.
