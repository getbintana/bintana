"use strict";

/*
 * The IDE's control port: the IDE's MCP tools, over the transport in
 * `lib/mcp` (JSON-RPC 2.0 on HTTP) inside the IDE's own process, so an agent
 * drives the *live* designer -- the canvas, the control tree, the property
 * grid, the tab's dirty mark -- and not the files on disk.
 *
 *     bintana-gui ide <project> --control 7333
 *
 * `ControlPort` is what the tools do; `ControlTools` is how they are
 * described to a client; `McpServer` is the listener, the library's, which
 * any application gets with its own tools. The token, the port number and the
 * record of calls are this IDE's choices, not the library's. The tools touch
 * the Designer, never the file: `addControl` places the control, selects it
 * and calls `touch()`, which is what refreshes the canvas and marks the tab dirty;
 * `save` is the only verb that writes the `.form`, and it goes through
 * `TabSet.save`, the same path the Save button takes. `openHandler` is
 * `FormFiles.openHandler`, so the `.js` tab opens at the new method. The disk
 * is an output, not the channel.
 */

const IDENTIFIER = new Regex("^[A-Za-z_$][A-Za-z0-9_$]*$");
/* What `token()` writes: sixteen random bytes in hex. A file that says anything
   else was not written by it, and is replaced rather than trusted. */
const TOKEN = new Regex("^[0-9a-f]{32}$");
const PORT  = new Regex("^[0-9]+$");
/* How long `ide_check` lets `bintana check` run. */
const CHECK_TIMEOUT = 120000;
/* How many of the agent's calls `activity` keeps. */
const ACTIVITY = 100;

/* The words that name what a call was about, from its arguments: the control,
   the class, the file or the form, and the properties set -- not the values,
   which can be a whole file. */
function Summary(args) {
    const bag = args || {};
    const parts = [];
    for (const key of ["type", "class", "control", "name", "form", "file", "method", "event", "directory"])
        if (typeof bag[key] === "string" && bag[key]) parts.push(bag[key]);
    if (bag.properties && typeof bag.properties === "object")
        parts.push(Dictionary.Keys(bag.properties).join(", "));
    return parts.join(" ");
}

/* The time of day, for a line a person reads beside others. */
function Clock() {
    const now = new Date();
    const two = (n) => String(n).padStart(2, "0");
    return `${two(now.getHours())}:${two(now.getMinutes())}:${two(now.getSeconds())}`;
}

export class ControlPort {

    /** @param {MainForm} ide */
    constructor(ide) {
        this.ide      = ide;
        this.mcp      = null;
        this.address  = "";
        /* The token this server took, `""` when it takes none. */
        this.secret   = "";
        /* What the agent called, oldest first and bounded: what the Agent
           access window lists. */
        this.activity = [];
    }

    /*
     * `target` is a TCP port (`7333`), `0` for one the system picks, or a Unix
     * socket path. The transport is `lib/mcp`; this class is only the IDE's
     * tools. The IDE logs the address; with a port, the client's URL is
     * `http://127.0.0.1:<port>/mcp`.
     */
    start(target) {
        /* The token is asked for unless the person turned it off
           (`requireToken`): then the boundary is loopback and the Origin and
           Host checks, which keep a web page out either way. */
        const token  = ControlPort.requireToken ? this.token() : "";
        this.secret  = token;
        const server = new McpServer({
            Name: "bintana-ide",
            Version: "0.1",
            Token: token,
            Instructions:
                "This is a running Bintana IDE, with a person at it. " +
                "ide_state shows the project, the tabs and the form in the " +
                "designer. Before placing or changing a control, ide_classes " +
                "lists what can be placed and ide_describe what a class " +
                "accepts; ide_get_control reads a control as the form holds " +
                "it. Edits go to the live designer and editor, with undo, and " +
                "nothing is written to disk until ide_save. After a change, " +
                "ide_problems says what is wrong and ide_capture shows the " +
                "form; ide_run runs the program on the person's screen and " +
                "ide_output reads what it printed."
        });

        for (const definition of ControlTools.definitions())
            server.Tool(definition.name, definition.description,
                        definition.inputSchema,
                        (args, call) => this.called(definition, args, call),
                        { OpenWorld: false, ...definition.options });

        this.mcp     = server;
        this.address = server.Start(target);
        this.ide.log(token
            ? `Control: ${this.address}\n` +
              `Control: send "Authorization: Bearer ${token}" ` +
              `(kept in ${ControlPort.tokenFile})\n`
            : `Control: ${this.address}\n` +
              Locale.Text("Control: no token -- any program on this computer can drive this IDE; a web page still cannot\n"));
        return this.address;
    }

    /*
     * The token every request must carry. **Kept, not made per run**: a
     * client's configuration names it once (`headers` in OpenCode's), and a
     * token that changed with every start of the IDE would be copied from the
     * log every time -- which is how a token ends up turned off. It lives in
     * the IDE's configuration directory, which the runtime creates `0700`
     * (`bta_app_dir`); delete the file and the next start makes another, which
     * is also how it is revoked.
     *
     * **Not `Keyring`**: its answer is a callback, and the Secret Service may
     * open an unlock prompt first, so the port would start some seconds after
     * the IDE or not at all -- and the token sits in plain text in the client's
     * configuration anyway. A vault would guard one copy of two.
     */
    token() {
        const file = ControlPort.tokenFile;
        if (File.Exists(file)) {
            const kept = File.Load(file).trim();
            if (TOKEN.IsMatch(kept)) return kept;
        }
        const made = Random.Bytes(16).ToHex();
        File.Save(file, `${made}\n`);
        return made;
    }

    /*
     * The IDE's command line: `{ project, control }`, each `""` when absent.
     * The first positional argument is the project; `--control` takes the
     * next one only when it is a target -- digits (a port) or an absolute path
     * that is not a directory nor a `.btp` (a Unix socket) -- and is `"0"`
     * otherwise. Without that rule `ide --control ~/app` listened on a socket
     * called `~/app` and opened no project, since a socket path and a project
     * path look alike.
     */
    static commandLine(args) {
        const list = Array.isArray(args) ? args.map((a) => String(a)) : [];
        let project = "";
        let control = "";
        for (let i = 0; i < list.length; i++) {
            if (list[i] === "--control") {
                const next = i + 1 < list.length ? list[i + 1] : "";
                control = isTarget(next) ? list[++i] : "0";
                continue;
            }
            if (!project) project = list[i];
        }
        return { project: project, control: control };
    }

    /* The port the server listens on, as `start` takes it again: the number
       the system gave for `0`, or the socket path. `""` when it is closed. */
    get port() {
        const at = this.address;
        if (!at) return "";
        return at.startsWith("unix:") ? at.slice(5)
            : at.slice(at.lastIndexOf(":") + 1, at.lastIndexOf("/"));
    }

    /*
     * Whether a client must send the token: `true` unless the person turned
     * it off in Agent access. Remembered, like the port number, because it is
     * about how this machine's clients are configured -- and read at every
     * start, so `--control` follows it too.
     */
    static get requireToken() { return Settings.Get(ControlPort.requireKey, true) !== false; }
    static set requireToken(on) { Settings.Set(ControlPort.requireKey, !!on); }
    static get requireKey() { return "control.token"; }

    /** Where the control port's token is kept. */
    static get tokenFile() {
        return Path.Join(Application.ConfigDirectory, "control-token");
    }

    stop() {
        if (this.mcp) this.mcp.Stop();
        this.mcp = null;
        this.address = "";
        this.secret = "";
    }

    /*
     * A new token, and the old one revoked: the file is replaced, and a
     * running port is started again on the port it had -- the server takes its
     * token when it is made -- so a client holding the old token is refused
     * from the next request on. Answers the new token.
     */
    renewToken() {
        const file = ControlPort.tokenFile;
        if (File.Exists(file)) File.Delete(file);
        if (!this.address) return this.token();
        const port = this.port;
        this.stop();
        this.start(port);
        return this.token();
    }

    /*
     * A tool, called: the call itself, and **what the person sees of it**. A
     * call that changes something -- every tool not marked `ReadOnly` -- is a
     * line in Output, refused or not, so what an agent did stays readable after
     * the fact; every call is in `activity`, which the Agent access window
     * lists. A held call (ide_check, ide_run) is noted when it is made.
     */
    called(definition, args, call) {
        const reads = !!(definition.options && definition.options.ReadOnly);
        try {
            const answer = this.call(definition.name, args, call);
            this.note(definition, args, reads, "");
            return answer;
        } catch (e) {
            this.note(definition, args, reads, e.message);
            throw e;
        }
    }

    note(definition, args, reads, refused) {
        const title = (definition.options && definition.options.Title) || definition.name;
        const what  = Summary(args);
        const line  = refused
            ? Locale.Text("{0} {1}{2} -- refused: {3}", Clock(), title, what ? ` (${what})` : "", refused)
            : `${Clock()} ${title}${what ? ` (${what})` : ""}`;
        this.activity.push({ Tool: definition.name, Line: line, Refused: !!refused });
        if (this.activity.length > ACTIVITY) this.activity.shift();
        if (!reads) this.ide.log(Locale.Text("Agent: {0}\n", line));
        this.ide.agentChanged();
    }

    call(name, args, call) {
        switch (name) {
        case "ide_state":          return this.state();
        case "ide_classes":        return this.classes();
        case "ide_describe":       return this.describeClass(args);
        case "ide_get_control":    return this.getControl(args);
        case "ide_new_project":    return this.newProject(args);
        case "ide_open_form":      return this.openForm(args);
        case "ide_new_form":       return this.newForm(args);
        case "ide_add_control":    return this.addControl(args);
        case "ide_set_properties": return this.setProperties(args);
        case "ide_select":         return this.selectControl(args);
        case "ide_delete":         return this.deleteControl(args);
        case "ide_undo":           return this.undoRedo(false);
        case "ide_redo":           return this.undoRedo(true);
        case "ide_add_handler":    return this.addHandler(args);
        case "ide_open_source":    return this.openSource(args);
        case "ide_get_source":     return this.getSource(args);
        case "ide_edit_source":    return this.editSource(args);
        case "ide_set_source":     return this.setSource(args);
        case "ide_set_method":     return this.setMethod(args);
        case "ide_save":           return this.save();
        case "ide_check":          return this.check(call);
        case "ide_problems":       return this.problems();
        case "ide_capture":        return this.capture();
        case "ide_run":            return this.run(args, call);
        case "ide_output":         return this.output(args);
        case "ide_stop":           return this.stopRun(call);
        }
        throw new Error(`no tool called ${name}; the tools are ${ControlTools.names().join(", ")}`);
    }

    /* ---------------------------------------------------------------- the IDE */

    /*
     * The designer of the form being worked on. **A tool that writes code
     * leaves the `.js` tab active** (`ide_add_handler`, `ide_set_method`), so
     * the next designer tool arrives in code mode: when the active file is a
     * `.js` with a `.form` beside it, that form is the one meant, and it is
     * brought back -- the move a person makes with the design tab.
     */
    designer() {
        if (!this.ide.designing) {
            const file = this.ide.activeFile || "";
            const form = file.endsWith(".js")
                ? Path.Join(Path.Parent(file), `${Path.Stem(file)}.form`) : "";
            if (form && File.Exists(Path.Join(this.ide.project, form))) {
                this.ide.openInTab(form);
                this.ide.switchToTab(form);
            }
        }
        const design = this.ide.designer;
        if (!this.ide.designing || !design || !design.root)
            throw new Error("no form is open in the designer; open one with ide_open_form");
        return design;
    }

    widget(name) {
        const design = this.designer();
        if (!name) {
            if (!design.selected) throw new Error("nothing is selected in the designer");
            return design.selected;
        }
        const found = design.allControls().find((c) => c.Name === name);
        if (!found) throw new Error(`no control called ${name} in ${design.root.class}`);
        return found;
    }

    typeOf(widget) {
        /* A project's component is a `Component` stand-in carrying the node it
           really is; the form says `About`, and so must the answer here. */
        if (widget.__node) return widget.__node.type;
        return widget.constructor.__type || widget.constructor.name;
    }

    describe(design, widget) {
        const parent = design.parentOf(widget);
        return {
            Name: widget.Name,
            Type: this.typeOf(widget),
            Parent: parent === design.surface
                ? design.root.class
                : (parent && parent.Name ? parent.Name : ""),
            X: widget.X, Y: widget.Y,
            Width: widget.Width, Height: widget.Height
        };
    }

    state() {
        const ide  = this.ide;
        const tabs = [];
        for (const [name, state] of ide.tabs.openTabs)
            tabs.push({ File: name, Dirty: ide.tabs.dirtyOf(name, state) });

        const out = {
            Project: ide.project,
            ActiveFile: ide.activeFile,
            Designing: ide.designing,
            Tabs: tabs
        };
        const design = ide.designer;
        if (design && design.root) {
            out.Form = {
                Class: design.root.class,
                File: design.path ? Path.Relative(design.path, ide.project) : "",
                Dirty: design.dirty,
                Selection: design.selected ? design.selected.Name : "",
                Controls: design.allControls().map((c) => this.describe(design, c))
            };
        }
        return out;
    }

    /* ------------------------------------------------------------- the result */

    /*
     * What the Problems panel says: the project pass run now (`Check.run`,
     * in this process, and cached while nothing moved -- the same pass the
     * IDE runs on a save), the code's live checks, and the last run's
     * errors. Unlike `ide_check`, it reads the tabs as they are, saved or
     * not, and it answers places an agent can go to.
     */
    problems() {
        if (!this.ide.project) throw new Error("no project is open");
        this.ide.check.run();
        const rows = [];
        for (const [source, list] of this.ide.problems.bySource)
            for (const p of list) {
                const row = { Kind: p.kind, File: p.file || "", Line: p.line || 0,
                              Text: p.text, From: source };
                if (p.column) row.Column = p.column;
                rows.push(row);
            }
        return {
            Errors: rows.filter((r) => r.Kind === "Error").length,
            Warnings: rows.filter((r) => r.Kind === "Warning").length,
            Problems: rows
        };
    }

    /*
     * The form in the designer as a picture: `Capture` of the drawn surface,
     * what the person sees on the canvas. An agent that placed six controls by
     * coordinates sees whether they overlap instead of computing it.
     */
    capture() {
        const design = this.designer();
        let png;
        try {
            png = design.surface.Capture();
        } catch (e) {
            throw new Error(`the canvas could not be captured: ${e.message}. It ` +
                            "has to be on screen: the designer tab active and " +
                            "the IDE's window not minimised");
        }
        return [`${design.root.class} in the designer, ` +
                `${design.surface.Width} by ${design.surface.Height}:`,
                McpServer.Image(png)];
    }

    /*
     * Runs the project the way F5 does -- every dirty tab saved first, the
     * launch configuration chosen in the IDE -- and **opens its window on the
     * person's screen**, as F5 would. The call is held for `wait_ms` (1.5 s
     * unless told) or until the program exits, and answers what it printed so
     * far: a program that throws in `Form_Open` says so here. `ide_output`
     * reads the rest, `ide_stop` ends it.
     */
    run(args, call) {
        const ide = this.ide;
        if (!ide.project) throw new Error("no project is open");
        if (ide.running)
            throw new Error("the project is already running; ide_output reads it, " +
                            "ide_stop ends it");
        const wait = typeof args.wait_ms === "number" ? args.wait_ms : 1500;
        if (wait < 0 || wait > 30000)
            throw new Error("wait_ms is between 0 and 30000");

        ide.run();
        const runner = ide.runner;
        const run    = runner.runs;
        call.Hold(wait + 10000);
        const started = Date.now();
        const look = () => {
            if (runner.runs !== run || runner.exit !== null || Date.now() - started >= wait) {
                call.Answer(this.runState(0));
                return;
            }
            Timer.After(100, look);
        };
        Timer.After(Math.min(100, wait), look);
    }

    /* The current or last run: whether it is going, how it ended, and its
       lines from `from` on, with where to read from next. */
    runState(from) {
        const runner = this.ide.runner;
        const first  = runner.dropped;
        const start  = Math.max(from, first);
        const lines  = runner.lines.slice(start - first);
        const out = {
            Running: this.ide.running,
            Output: lines.join("\n"),
            Next: first + runner.lines.length
        };
        if (runner.exit !== null) out.ExitCode = runner.exit;
        if (start > from) out.Missed = start - from;
        const errors = this.ide.problems.of("run");
        if (errors.length)
            out.Errors = errors.map((p) => ({ File: p.file, Line: p.line, Text: p.text }));
        return out;
    }

    output(args) {
        if (!this.ide.runner.runs) throw new Error("nothing has run yet; ide_run starts the project");
        return this.runState(typeof args.from === "number" ? args.from : 0);
    }

    /* Stops the run, as the Stop button does, and answers once it has ended. */
    stopRun(call) {
        const ide = this.ide;
        if (!ide.running) throw new Error("the project is not running");
        ide.runner.stop();
        call.Hold(15000);
        const look = () => {
            if (!ide.running) call.Answer(this.runState(0));
            else Timer.After(100, look);
        };
        Timer.After(100, look);
    }

    /* -------------------------------------------------------------- discovery */

    /*
     * What can be placed: the palette's own tabs, as this build offers them
     * (`PALETTE` already leaves out a type `Widget.Available` refuses), and the
     * components the designer offers beside them -- the project's and the
     * libraries' it uses. An agent that guessed a class name learned it was
     * wrong from the error; now it asks first.
     */
    classes() {
        const tabs = PALETTE_TABS
            .map((tab) => ({ Tab: tab.name, Types: tab.types.filter((t) => PALETTE.includes(t)) }))
            .filter((tab) => tab.Types.length);
        const design = this.ide.designer;
        const components = design && design.components
            ? design.components.map((c) => c.name) : [];
        return {
            Palette: tabs,
            Components: components,
            Hint: "ide_describe answers a class's properties, with the values each " +
                  "accepts, its events and its methods."
        };
    }

    /*
     * One class, as the IDE itself knows it: `Widget.Members` through the
     * completion engine (so a class of the project is read from its sources),
     * with the description written beside each member; a property's legal
     * values (`Widget.PropertyOptions`); each event's arguments and purpose
     * (`EventSignature`, `EventDoc`). It is the text the editor's completion
     * and tooltips show a person.
     */
    describeClass(args) {
        const type = args.type.trim();
        const only = typeof args.only === "string" ? args.only : "";
        const design  = this.ide.designer;
        const known = Widget.Types().includes(type) || PALETTE.includes(type) ||
                      (design && design.isComponent && design.isComponent(type)) ||
                      this.ide.classExists(type);
        if (!known)
            throw new Error(`no class called ${type}; ide_classes lists what can be placed`);

        const members = this.ide.completion.rawMembers(type);
        const found   = this.ide.completion.declaredClasses();
        const sources = found.sources.has(type) ? [...new Set(found.sources.values())] : [];
        const out = { Type: type };

        if (!only || only === "properties") {
            out.Properties = members
                .filter((m) => m.Kind === "Property" || m.Kind === "ReadOnly")
                .map((m) => {
                    const row = { Name: m.Name, Doc: m.Doc || "" };
                    /* What it holds, as `ide_set_properties` and the check
                       hold a value to it: `number`, `string|string[]`. */
                    if (m.Returns) row.Type = m.Returns;
                    if (m.Kind === "ReadOnly") row.ReadOnly = true;
                    let values = null;
                    try { values = Widget.PropertyOptions(type, m.Name); } catch (e) { values = null; }
                    if (Array.isArray(values) && values.length) row.Values = values;
                    return row;
                });
        }
        if (!only || only === "events") {
            let names = [];
            try { names = Widget.EventNames(type, { Sources: sources }); } catch (e) { names = []; }
            out.Events = names.map((name) => {
                const row = { Name: name };
                try {
                    row.Signature = Widget.EventSignature(type, name, { Sources: sources }) || "()";
                    row.Doc = Widget.EventDoc(type, name, { Sources: sources }) || "";
                } catch (e) { /* a class the runtime cannot resolve answers names only */ }
                return row;
            });
        }
        if (!only || only === "methods") {
            out.Methods = members
                .filter((m) => m.Kind === "Method")
                .map((m) => ({ Name: m.Name, Signature: m.Signature || "()", Doc: m.Doc || "" }));
        }
        return out;
    }

    /*
     * A control as the form holds it: the properties the `.form` would carry
     * for it (`Designer.nodeOf`, the serialiser's own reading -- what differs
     * from a fresh control), its children by name, the events it raises and
     * the handlers the code already has for it. Without `control`, the form:
     * its own properties. `ide_state` answers names and geometry; this is
     * what an agent reads before it changes a control it did not make.
     */
    getControl(args) {
        const design = this.designer();
        if (!args.control) {
            return {
                Form: design.root.class,
                Properties: design.root.properties || {},
                Controls: design.surface.Children.map((c) => c.Name)
            };
        }
        const widget = this.widget(String(args.control));
        const parent = design.parentOf(widget);
        const node   = design.nodeOf(widget, design.isFixed(parent));
        const events = design.eventsOf(widget);
        const handled = FormFiles.handlersIn(this.ide.formFiles.siblingSource(),
                                             widget.Name, events);
        return {
            Name: widget.Name,
            Type: this.typeOf(widget),
            Parent: parent === design.surface ? design.root.class
                                               : (parent && parent.Name ? parent.Name : ""),
            Properties: node.properties || {},
            Children: (node.children || []).map((c) => c.name),
            Events: events,
            Handlers: handled.map((e) => `${widget.Name}_${e}`)
        };
    }

    /* ------------------------------------------------------------- creating */

    /*
     * From nothing: `MainForm.createProject` is the same road the New project
     * dialog takes -- project.btp, the metainfo, app.css, `forms/Form1.form`
     * and its `.js`, the class rescanned and the form opened. Nothing here
     * writes a file of its own.
     *
     * **A dialog cannot answer an MCP call**, so everything the dialog would
     * have checked is checked first and refused with a sentence: an existing
     * project, a folder with something in it, unsaved tabs, a malformed id.
     * Only an empty (or new) directory is accepted.
     */
    newProject(args) {
        const ide = this.ide;
        const raw = typeof args.directory === "string" ? args.directory.trim() : "";
        if (!raw) throw new Error("directory is required: an absolute path for the new project");
        const dir = Path.Absolute(raw);

        if (File.Exists(Path.Join(dir, "project.btp")))
            throw new Error(`${dir} is already a Bintana project`);
        if (File.Exists(dir))
            throw new Error(`${dir} is a file, not a directory`);
        if (File.IsDir(dir) && Directory.List(dir).length)
            throw new Error(`${dir} is not empty; create the project in a new or empty folder`);
        if (ide.hasDirtyTabs())
            throw new Error("there are unsaved tabs; save them before creating a project");
        const id = typeof args.id === "string" ? args.id.trim() : "";
        if (id && !ProjectFile.idValid(id))
            throw new Error(`"${id}" is not an application id; use a reverse-DNS ` +
                "name like io.github.you.App");

        Directory.Make(dir);
        if (!ide.createProject(dir,
                typeof args.description === "string" ? args.description : "",
                args.console === true, id))
            throw new Error(`the IDE could not create the project in ${dir}`);

        return {
            Project: ide.project,
            ActiveFile: ide.activeFile,
            Form: ide.designer && ide.designer.root ? ide.designer.root.class : "",
            Hint: "The designer is open on the first form; add controls, then ide_save."
        };
    }

    /*
     * A second form (or a component) in the open project: `FormFiles.writeForm`
     * writes both files and registers the `.js` in `sources`, which is the step
     * a hand-written project forgets. The folder defaults to `forms/`, the
     * project's own convention.
     */
    newForm(args) {
        const ide = this.ide;
        if (!ide.project) throw new Error("no project is open; create one with ide_new_project");
        const name = typeof args.class === "string" ? args.class.trim() : "";
        if (!IDENTIFIER.IsMatch(name))
            throw new Error(`"${name}" is not a usable class name`);
        const kind = args.component === true ? "Component" : "Form";
        let folder = typeof args.folder === "string" ? args.folder.trim() : "";
        while (folder.startsWith("/")) folder = folder.slice(1);
        while (folder.endsWith("/")) folder = folder.slice(0, -1);
        if (!folder) folder = FORM_DIR;
        const where = `${folder}/${name}`;
        if (File.Exists(Path.Join(ide.project, `${where}.form`)) ||
            File.Exists(Path.Join(ide.project, `${where}.js`)))
            throw new Error(`the project already has ${where}`);
        if (ide.classExists(name))
            throw new Error(`the project already declares a class called ${name}`);

        const file = ide.formFiles.writeForm(where, kind);
        if (!file) throw new Error(`${where} could not be written; the IDE's log says why`);
        /* The tree is built from the files it has read; a just-written form is
           not in it until the list is refreshed, and `openInTab` answers "the
           tree has no ..." otherwise.  `FormFiles.createForm` does the same. */
        ide.listFiles();
        ide.openInTab(file);
        ide.switchToTab(file);
        return { Created: file, Class: name, Kind: kind, Designer: ide.designing };
    }

    formFile(name) {
        const ide = this.ide;
        if (typeof name !== "string" || !name)
            throw new Error("which form? Pass its class name or its .form file");
        if (name.endsWith(".form")) {
            const path = Path.IsAbsolute(name) ? name : Path.Join(ide.project, name);
            if (!Path.Within(path, ide.project))
                throw new Error(`${name} is outside the project`);
            if (!File.Exists(path)) throw new Error(`no form at ${name}`);
            return Path.Relative(path, ide.project);
        }
        const short = name.includes(".") ? name.split(".").pop() : name;
        const forms = Directory.Files(ide.project, { Pattern: "*.form", Recursive: true });
        const classes = [];
        let found = "";
        for (const path of forms) {
            const tree = File.LoadJson(path);
            classes.push(tree.class);
            if (tree.class === name) return Path.Relative(path, ide.project);
            if (!found && (tree.class === short || tree.class.endsWith(`.${short}`)))
                found = Path.Relative(path, ide.project);
        }
        if (found) return found;
        throw new Error(`no form called ${name}; the forms are ${classes.join(", ")}`);
    }

    openForm(args) {
        const file = this.formFile(args.form);
        if (!this.ide.openInTab(file))
            throw new Error(`the IDE could not open ${file}`);
        this.ide.switchToTab(file);
        return { Opened: file, Designer: this.ide.designing };
    }

    addControl(args) {
        const design = this.designer();
        const type   = args.type;
        if (typeof type !== "string" || !type)
            throw new Error("type is required, such as Button");
        if (!Widget.Types().includes(type) && !design.isComponent(type) &&
            !design.isPart(type))
            throw new Error(`"${type}" is not a class the palette offers`);

        const parent  = args.parent ? this.widget(String(args.parent)) : null;
        const before  = design.snapshot();
        const history = design.history();
        const names   = new Set(design.allControls().map((c) => c.Name));

        /* `Designer.addControl` pushes its own undo step, and the name and
           properties below ride on it: one Ctrl+Z takes the whole call back.
           A second push here was a step that undid nothing. */
        design.addControl(type, parent);
        const made = design.allControls().find((c) => !names.has(c.Name));
        if (!made) {
            design.restore(before);
            design.rewind(history);
            throw new Error(`${type} was not placed: the palette does not ` +
                `offer it, or ${parent ? parent.Name : "the form"} cannot ` +
                "hold controls");
        }

        try {
            const properties = (args.properties && typeof args.properties === "object")
                ? args.properties : {};
            /* `Name` among the properties is the name, as in a `.form`. */
            const wanted = typeof args.name === "string" && args.name
                ? args.name : Dictionary.Get(properties, "Name");
            if (typeof wanted === "string" && wanted)
                this.nameNew(design, made, wanted);
            for (const key of Dictionary.Keys(properties))
                if (key !== "Name") this.setOne(design, made, key, properties[key]);
            design.touch();
            this.ide.refresh();
        } catch (e) {
            design.restore(before);
            design.rewind(history);
            this.ide.refresh();
            throw e;
        }

        return {
            Form: design.root.class,
            Saved: false,
            Control: this.describe(design, made),
            Hint: "The canvas and the tab's dirty mark are live; ide_save writes the .form."
        };
    }

    /*
     * Why `widget` may not be called `name`, as a sentence, or `""`. The
     * designer's own questions (`renameRefusal`) -- an identifier, not taken,
     * no handlers already named for it -- plus one the grid does not ask: a
     * name the runtime or the project already publishes, which the check pass
     * would refuse at load.
     */
    renameRefused(design, widget, name) {
        /* `Runtime.Globals()` is what the check pass asks (`Names.formReserved`):
           `Timer`, `File` and the rest are not widget types, and a control
           called one of them makes the loader refuse the form. */
        if (Runtime.Globals().includes(name) || Widget.Types().includes(name) ||
            this.ide.classExists(name))
            return `"${name}" is a name the project or the runtime already publishes`;
        const refused = design.renameRefusal(widget, name);
        if (!refused) return "";
        if (refused.why === "invalid")
            return `"${name}" is not usable as a control name: an ASCII identifier, ` +
                   "since it is the prefix of the control's handlers";
        if (refused.why === "taken")
            return `${design.root.class} already has a control called ${name}`;
        if (refused.why === "foreign")
            return `${refused.file} names it and is not UTF-8, so its handlers cannot ` +
                   "follow: convert the file first";
        return `the code already has ${refused.handlers.join(", ")}; rename or ` +
               "delete them first, or the renamed control's handlers would collide";
    }

    /* A control just placed by `ide_add_control`: it has no handlers to carry,
     * so the name is set and rides on the add's own undo step. */
    nameNew(design, widget, value) {
        const name = String(value).trim();
        if (name === widget.Name) return;
        const refused = this.renameRefused(design, widget, name);
        if (refused) throw new Error(refused);
        widget.Name = name;
    }

    /*
     * An existing control's rename, by the grid's road: `Designer.applyRename`
     * moves its handlers in the `.js`, saves the form and clears the undo
     * history -- a rename cannot be undone without the code and the form
     * disagreeing. Setting `Name` on the widget, as any other property, left
     * the handlers behind under the old name, and the control stopped
     * answering.
     */
    renameExisting(design, widget, value) {
        const name = String(value).trim();
        const old  = widget.Name;
        if (name === old) return { Control: old, Renamed: false };
        const refused = this.renameRefused(design, widget, name);
        if (refused) throw new Error(refused);
        if (!design.applyRename(widget, name))
            throw new Error(`${old} could not be renamed; the IDE's log says why`);
        this.ide.refresh();
        return {
            Control: name,
            Was: old,
            Saved: true,
            Hint: "A rename moves the handlers in the .js and saves the form, " +
                  "as the property grid does; it clears the designer's undo."
        };
    }

    setOne(design, widget, key, value) {
        if (widget.__node)
            throw new Error(`${widget.Name} is a component; its own properties ` +
                "belong to its own form, and the designer writes only its " +
                "geometry here");
        const type = this.typeOf(widget);
        const kind = Widget.Member(type, key);
        if (!kind)
            throw new Error(`${type} has no property ${key}. Its properties ` +
                `are: ${Widget.PropertyNames(type).join(", ")}`);
        if (kind !== "Property")
            throw new Error(`${type}.${key} is ` +
                (kind === "Method" ? "a method, not a property" : "read-only"));
        /* What `bintana check` would say of the value in the `.form`, said
           before the setter sees it: a boolean setter takes `"false"` as
           `true` without a word, so the setter alone is not the authority.
           The same sentence as the check, from the same rule. */
        const wrong = FormValues.notAnOption(type, key, value) ||
                      FormValues.notOfType(type, key, value);
        if (wrong) throw new Error(wrong);
        /* Then the setter, for what only it knows (a key a table has not, a
           size out of range): it throws here, before the form is ever saved,
           and the call is undone. */
        widget[key] = value;
    }

    /*
     * Several properties of one control, or of the form, **as one edit**: one
     * undo step, and all or none -- the first the setter refuses puts back
     * every one before it. An agent sets a control's text, size and place
     * together; one call each was three steps to undo and three round trips.
     * `Name` is a rename by the grid's road, which saves the form and clears
     * the undo, so it goes last, after the others are in.
     */
    setProperties(args) {
        const design     = this.designer();
        const properties = args.properties;
        const keys       = Dictionary.Keys(properties);
        if (!keys.length)
            throw new Error("properties is empty: give at least one, such as { \"Text\": \"OK\" }");

        const widget = args.control ? this.widget(String(args.control)) : null;
        if (!widget && Dictionary.Has(properties, "Name"))
            throw new Error("the form's name is its class; rename the form from the " +
                            "project tree");
        if (widget && Dictionary.Has(properties, "Name")) {
            /* Refused before anything changes, so a bad name costs nothing. */
            const name = String(properties.Name).trim();
            const refused = name === widget.Name ? "" : this.renameRefused(design, widget, name);
            if (refused) throw new Error(refused);
        }

        const rest = keys.filter((k) => k !== "Name");
        if (rest.length) {
            const before  = design.snapshot();
            const history = design.history();
            design.pushUndo(before);
            try {
                for (const key of rest) {
                    if (widget) this.setOne(design, widget, key, properties[key]);
                    else        this.setFormOne(design, key, properties[key]);
                }
                design.touch();
                this.ide.refresh();
            } catch (e) {
                design.restore(before);
                design.rewind(history);
                this.ide.refresh();
                throw e;
            }
        }

        const answer = {
            Form: design.root.class,
            Control: widget ? widget.Name : design.root.class,
            Set: rest,
            Saved: false
        };
        if (widget && Dictionary.Has(properties, "Name")) {
            const renamed = this.renameExisting(design, widget, properties.Name);
            answer.Control = renamed.Control;
            if (renamed.Was) {
                answer.Was = renamed.Was;
                answer.Saved = true;
                answer.Hint = renamed.Hint;
            }
        }
        return answer;
    }

    setFormOne(design, property, value) {
        const kind = Widget.Member("Form", property);
        if (!kind)
            throw new Error(`Form has no property ${property}. Its ` +
                `properties are: ${Widget.PropertyNames("Form").join(", ")}`);
        if (kind !== "Property")
            throw new Error(`Form.${property} is read-only`);
        const wrong = FormValues.notAnOption("Form", property, value) ||
                      FormValues.notOfType("Form", property, value);
        if (wrong) throw new Error(wrong);
        design.setFormProperty(property, value);
    }

    /*
     * The designer's own undo and redo, for the form in it: what Ctrl+Z does.
     * A rename cleared the history, as it does for a person.
     */
    undoRedo(redo) {
        const design = this.designer();
        const stack = redo ? design.redoStack : design.undoStack;
        if (!stack.length)
            throw new Error(redo ? "there is nothing to redo" : "there is nothing to undo");
        if (redo) design.redo(); else design.undo();
        this.ide.refresh();
        return {
            Form: design.root.class,
            Undone: !redo, Redone: redo,
            Dirty: design.dirty,
            Controls: design.allControls().map((c) => c.Name)
        };
    }

    selectControl(args) {
        const design = this.designer();
        const widget = this.widget(args.control ? String(args.control) : "");
        design.select(widget);
        design.scrollIntoView(widget);
        design.refresh();
        return { Selected: widget.Name, Type: this.typeOf(widget) };
    }

    deleteControl(args) {
        const design = this.designer();
        const widget = this.widget(args.control ? String(args.control) : "");
        const name   = widget.Name;
        design.select(widget);
        design.deleteSelected(true);
        this.ide.refresh();
        return {
            Deleted: name,
            Saved: false,
            Hint: "The handlers in the .js stay, as the IDE keeps them on a Delete."
        };
    }

    addHandler(args) {
        /* `FormFiles.openHandler` refuses unless the designer is the active
           half; `designer()` brings the form back from its `.js`. */
        const design = this.designer();
        const widget = this.widget(args.control ? String(args.control) : "");
        const event  = typeof args.event === "string" ? args.event : "";
        if (!event) throw new Error("event is required, such as Click");
        const events = design.eventsOf(widget);
        if (!events.includes(event))
            throw new Error(`${widget.Name} does not raise ${event}; it ` +
                `raises: ${events.join(", ")}`);
        if (!this.ide.formFiles.openHandler(widget.Name, event))
            throw new Error(`the handler ${widget.Name}_${event} could not be ` +
                "written; the IDE's log says why");
        return {
            Handler: `${widget.Name}_${event}()`,
            Opened: true,
            Hint: "The .js tab is open at the method. Use ide_set_method to " +
                "write its body, or type it in the editor and save."
        };
    }

    /* ---------------------------------------------------------------- source */

    /* The active tab's editor, or a sentence saying why there is none. When
       the designer is the active half, its form's sibling `.js` is what a
       caller who asks for source means, so it is opened first. */
    sourceState() {
        let state = this.ide.tabs.activeState();
        if (!state || state.mode !== "edit") {
            const form = this.ide.activeFile || "";
            if (form.endsWith(".form")) {
                const js = Path.Join(Path.Parent(form), `${Path.Stem(form)}.js`);
                if (File.Exists(Path.Join(this.ide.project, js))) {
                    this.ide.openInTab(js);
                    this.ide.switchToTab(js);
                    state = this.ide.tabs.activeState();
                }
            }
        }
        if (!state || state.mode !== "edit" || state.foreign || state.synthetic)
            throw new Error("the active tab is not an editable source file; " +
                "open a .js with ide_open_source");
        const editor = state.editor || this.ide.Editor;
        if (!editor) throw new Error("no editor is open");
        return { state: state, editor: editor };
    }

    /* A file of the project, by its path inside it: refused outside it or
       when there is nothing there. Answers the path relative to the project. */
    projectFile(name) {
        const ide = this.ide;
        if (!ide.project) throw new Error("no project is open");
        const path = Path.IsAbsolute(name) ? name : Path.Join(ide.project, name);
        if (!Path.Within(path, ide.project))
            throw new Error(`${name} is outside the project`);
        if (!File.Exists(path)) throw new Error(`no file at ${name}`);
        return Path.Relative(path, ide.project);
    }

    openSource(args) {
        const relative = this.projectFile(args.file.trim());
        if (!this.ide.openInTab(relative))
            throw new Error(`the IDE could not open ${relative}`);
        this.ide.switchToTab(relative);
        return { Opened: relative, Designing: this.ide.designing };
    }

    /*
     * A file's text as the IDE has it: an open tab's editor, unsaved edits
     * included, or the file on disk when no tab holds it -- **without opening
     * or switching anything**, since reading is not a move a person would see.
     * Without `file`, the active source tab, as before.
     */
    getSource(args) {
        if (!args.file) return this.sourceState().editor.Text;
        const relative = this.projectFile(args.file.trim());
        const state = this.ide.openTabs.get(relative);
        if (state && state.editor) return state.editor.Text;
        return File.Load(Path.Join(this.ide.project, relative));
    }

    /*
     * One exact edit in a source file: `old_text` must occur **once**, and it
     * becomes `new_text`. The file is opened in its tab if it is not, and the
     * edit goes through the editor's own search and replace -- so it is one
     * step of the editor's undo, where a whole-buffer write
     * (`ide_set_source`) loses the history. Nothing is written to disk until
     * `ide_save`. Zero matches or several are refused with the count, and
     * the agent quotes more of the surrounding text.
     */
    editSource(args) {
        const relative = this.projectFile(args.file.trim());
        const oldText  = args.old_text;
        const newText  = args.new_text;
        if (!oldText) throw new Error("old_text is empty: quote the text to replace");

        if (!this.ide.openInTab(relative))
            throw new Error(`the IDE could not open ${relative}`);
        this.ide.switchToTab(relative);
        const live = this.sourceState();
        const text = live.editor.Text;

        let count = 0;
        let at    = -1;
        for (let i = text.indexOf(oldText); i >= 0; i = text.indexOf(oldText, i + 1)) {
            if (count === 0) at = i;
            count++;
        }
        if (count === 0)
            throw new Error(`old_text is not in ${relative}; ide_get_source shows ` +
                            "the text as the editor has it");
        if (count > 1)
            throw new Error(`old_text occurs ${count} times in ${relative}; quote ` +
                            "enough of the text around it to name one");

        const expected = text.slice(0, at) + newText + text.slice(at + oldText.length);
        const editor = live.editor;
        editor.Search(oldText, { CaseSensitive: true });
        editor.FindNext();
        editor.Replace(newText);
        editor.Search("");
        /* The search engine is GtkSourceView's and the count above is this
           file's: if they ever disagree, the buffer is set to what was asked,
           at the price of the editor's undo. */
        if (editor.Text !== expected) editor.Text = expected;

        editor.Modified = true;
        live.state.dirty = true;
        this.ide.tabs.render();
        this.ide.refresh();
        return {
            File: relative,
            Line: editor.LineOf(at),
            Saved: false,
            Hint: "The editor shows it now, as one undoable step; ide_save writes the file."
        };
    }

    /*
     * **A buffer write, not a file write.** `Editor.Text` replaces what the
     * tab shows and leaves it modified; the `.form`/`.js` on disk is untouched
     * until `ide_save`, exactly as with the designer tools. GTK resets the
     * editor's own undo history on a whole-buffer set, which is the one thing
     * this costs; the tab's dirty mark and Save are the IDE's.
     */
    replaceSource(state, editor, text, what) {
        editor.Text = text;
        editor.Modified = true;
        state.dirty = true;
        this.ide.tabs.render();
        this.ide.refresh();
        return {
            File: state.name,
            Changed: what,
            Saved: false,
            Hint: "The editor shows it now; ide_save writes the file."
        };
    }


    setSource(args) {
        if (typeof args.text !== "string")
            throw new Error("text is required: the file's whole source");
        const live = this.sourceState();
        return this.replaceSource(live.state, live.editor, args.text, "the whole file");
    }

    /*
     * The targeted one: `body` is what goes **inside** the braces of
     * `<method>()`, without the signature and without the outer braces.
     * `FormFiles.setMethodBody` finds them. **A body that would stop the file
     * compiling is refused and nothing is written**: the answer said it had gone
     * well over a file that no longer loaded. One already broken takes it, since
     * this may be what mends it.
     */
    setMethod(args) {
        const method = typeof args.method === "string" ? args.method.trim() : "";
        if (!method) throw new Error("method is required, such as btnSaludar_Click");
        const live = this.sourceState();
        const text = live.editor.Text;
        const next = setMethodBody(text, method,
            typeof args.body === "string" ? args.body : "",
            Path.Stem(live.state.name));
        if (next === null)
            throw new Error(`no method called ${method} in ${live.state.name}`);

        const form  = this.ide.formOf(live.state.name);
        const scope = form ? this.ide.formFiles.formScopeOf(form) : null;
        const check = (source) => scope ? Source.Check(source, scope.Class, scope.Names)
                                        : Source.Check(source);
        const bad   = check(next);
        if (bad && !check(text))
            throw new Error(`${live.state.name} would not compile with that body, and ` +
                            `was left as it was: line ${bad.Line}: ${bad.Message}`);
        const answer = this.replaceSource(live.state, live.editor, next,
                                          `method ${method}`);
        const written = Source.Symbols(next).find((s) =>
            s.Kind === "Method" && s.Name === method);
        live.editor.GotoLine(written ? written.Line : 1);
        return answer;
    }

    save() {
        if (!this.ide.activeFile) throw new Error("no tab is open to save");
        /* Ctrl+S writes over it with the notice in view; nobody here sees one. */
        if (this.ide.tabs.wouldSaveOver())
            throw new Error(`${this.ide.activeFile} changed on disk since it was opened, ` +
                "and was not saved over. Ask the person at the IDE: the bar over the " +
                "tab reloads the file or keeps what is open, and then ide_save works");
        if (!this.ide.save())
            throw new Error(`could not save ${this.ide.activeFile}; the IDE's log says why`);
        return { Saved: this.ide.activeFile };
    }

    /*
     * `bintana check` on the project as it is on disk, **without stopping the
     * IDE**: the call is held and the child's exit answers it. It was an
     * `Exec.Wait` on the window's loop, so the designer froze for as long as
     * the check took -- seconds on a real project -- while the agent waited.
     * The child's own `Timeout` is the deadline; the hold's is a backstop
     * past it.
     */
    check(call) {
        const project = this.ide.project;
        if (!project) throw new Error("no project is open; open or create one first");

        const lines = [];
        call.Hold(CHECK_TIMEOUT + 10000);
        const child = Exec.Run([Application.Executable, "check", project],
            { Timeout: CHECK_TIMEOUT },
            (line) => lines.push(line),
            (code) => {
                if (child.TimedOut) {
                    call.Fail(`bintana check did not finish in ${CHECK_TIMEOUT / 1000} s`);
                    return;
                }
                const output = lines.join("\n").trim();
                if (code === 0)
                    call.Answer(output ? `exit 0\n${output}` : "exit 0: the project loads");
                else
                    call.Answer(`exit ${code}\n${output}`);
            });
    }
}

/* What `--control` may take as its value: a port, or a Unix socket path that is
   not where a project would be. */
function isTarget(value) {
    if (!value || value.startsWith("--")) return false;
    if (PORT.IsMatch(value)) return true;
    return value.startsWith("/") && !value.toLowerCase().endsWith(".btp") &&
           !File.IsDir(value);
}
