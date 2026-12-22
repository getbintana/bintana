/*
 * Running the project, and reading what it printed.
 *
 * The child is an `Exec`, and what it printed goes into a `TextEditor` -- the
 * shape `examples/usage` documents, and the one every other application would
 * write.  The pane used to be a `Terminal`: a real pty, for a consumer that
 * never typed into it, never coloured anything and never ran `less`.  What the
 * IDE does is launch a child and show what it printed, and neither of those
 * needs a terminal.
 *
 * What this class adds is the other direction: a traceback names a place, and a
 * place is somewhere to go.  A terminal answered that with `LinkPattern` and an
 * event; a text buffer answers it with the token under the click, which is
 * `linkAt` below -- ten lines, and testable without a pointer.
 *
 * `MainForm` keeps `log` and the pane's one handler -- a control's events are
 * looked up on the form, and `log` is what the whole IDE writes with -- and
 * hands the work here.
 */
"use strict";

/* Where the tick is remembered. A property of this window and not of any
 * project: the same project is run both ways. */
const STRICT_KEY = "run.strict";
/* How many of a run's last lines `lines` keeps. */
const RUN_LINES = 5000;

export class Runner {

    /** @param {MainForm} ide */
    constructor(ide) {
        this.ide = ide;
        /* The child, while there is one: an Exec handle. */
        this.job = null;
        /* The form being previewed, while one is: see `preview`. */
        this.previewJob = null;
        /* Lines waiting for the end of the turn: see `log`. */
        this.pending  = [];
        this.flushJob = null;
        /* The Sysprof capture this run is writing, while it is a profiled one;
         * the last one written; and whether a capture opens in Sysprof when the
         * run ends -- the suite turns that off, since it would open a window. */
        this.capture      = null;
        this.lastCapture  = null;
        this.openCaptures = true;
        /* A traceback being read as it arrives, and what this run has already
         * reported: see `heard`. */
        this.trace    = null;
        this.reported = [];
        /* What the current run printed, line by line, and how it ended: for
         * whoever was not watching the pane -- the control port answers an
         * agent from these. Bounded, so a chatty program does not grow the
         * IDE; `dropped` counts what the bound let go. `runs` tells one run
         * from the next. */
        this.lines   = [];
        this.dropped = 0;
        this.exit    = null;
        this.runs    = 0;
    }

    /*
     * A line from the child: into the pane, and **read for a traceback as it
     * arrives**.
     *
     * The traceback used to be looked for only when the run ended, and only
     * if it ended badly. A form project does not end when a handler throws:
     * the runtime prints the error and keeps the window up, so the click that
     * failed said where in the output pane and nowhere else -- no row in
     * Problems, no editor at the line -- until the program was closed by hand.
     * That is the first thing a new project does wrong, and the person is
     * looking at their program, not at the pane.
     *
     * The runtime writes a blank line, `Bintana error: <message>`, a hint
     * line when it has one, the stack one `at` frame a line, and a blank line
     * (`bta_error.c`). So a traceback starts at its announcement and ends at
     * the first empty line after it -- or at the next announcement, or at the
     * exit, for an error thrown with no stack.
     */
    heard(line) {
        this.log(`${line}\n`);
        this.lines.push(line);
        if (this.lines.length > RUN_LINES) {
            this.lines.shift();
            this.dropped++;
        }

        const plain = new Regex(/\x1b\[[0-9;]*m/g).Replace(line, "");
        if (plain.includes("Bintana error:")) {
            this.endTrace();
            this.trace = [plain];
        } else if (this.trace) {
            if (plain.trim() === "") this.endTrace();
            else                     this.trace.push(plain);
        }
    }

    /* The traceback being read is complete: report it, once. */
    endTrace() {
        if (!this.trace) return;
        const text = `${this.trace.join("\n")}\n`;
        this.trace = null;
        this.reportError(text);
    }

    /*
     * One traceback, into Problems and the editor -- **unless this run has
     * already said the same thing**. A timer that throws every tick would
     * otherwise move the editor on every tick, and a program that dies of the
     * error it just reported (a throw in `Form_Open` ends the run) would be
     * reported twice: once as it was printed, once at the exit.
     *
     * The rows accumulate for the length of the run, since several handlers
     * may fail and each is a place to go; `start` empties them.
     */
    reportError(text) {
        const where = this.errorLocation(text);
        if (!where) return false;

        const row = {
            kind: "Error",
            file: this.relative(where.path),
            line: where.line,
            text: this.errorMessage(text),
        };
        if (this.reported.some((r) => r.file === row.file && r.line === row.line &&
                                      r.text === row.text))
            return false;

        this.reported.push(row);
        this.ide.problems.report("run", this.reported.slice());
        /* The traceback in the pane before the line `open` writes under it. */
        this.flushLog();
        this.open(where.path, where.line);
        return true;
    }

    /*
     * A line of the child's output, **collected and put in once per turn**.
     *
     * A program that prints in a tight loop otherwise asked the pane for one
     * `Append` -- and one full-buffer copy of its text -- per line. Lines are
     * batched into one append on the next turn, which is what `Timer.After(0)`
     * is for.
     */
    log(text) {
        this.pending.push(text);
        if (this.flushJob) return;

        this.flushJob = Timer.After(0, () => {
            this.flushJob = null;
            this.flushLog();
        });
    }

    flushLog() {
        if (!this.pending.length) return;

        const batch = this.pending.join("");
        this.pending.length = 0;
        this.ide.log(batch);
    }

    /*
     * Run, or run with a profile: the same plan with `--profile <file>` added,
     * so the run writes a Sysprof capture of the runtime's own marks -- each
     * event dispatched, each form built, each `Profile.Begin`/`End` the program
     * makes. Nothing else changes: a profiled run is a run, and a second road
     * to start a project would be a second answer to how it is started.
     */
    start(profile = false) {
        const ide = this.ide;
        if (!ide.project) return;

        /* A .form and its .js travel together: running with either unsaved would
         * execute something other than what is on screen. */
        ide.saveAllDirty();

        const plan = ide.launch.plan();
        /* In the temporary directory and not the project: a capture is a
         * measurement of one run, not a file of the program. */
        this.capture = profile
            ? Path.Join(Environment.TempDirectory,
                        `${Path.Name(ide.project)}-${Date.now()}.syscap`)
            : null;
        const options = this.capture ? [...this.options(), "--profile", this.capture]
                                     : this.options();

        this.spawn([...options, ide.project, ...plan.arguments], plan.options);
    }

    /*
     * The child itself, from the arguments after the executable on: the log
     * line that says what ran, the buttons, and the two callbacks every run
     * reads its output and its exit through. Split out of `start` so a test
     * can run a project of its own through the same road.
     */
    spawn(args, options) {
        const ide = this.ide;

        ide.clearLog();
        this.pending.length = 0;
        /* The console is cleared, and what the last run said about itself goes
         * with it: a place a program died at two runs ago is not a fact about
         * the program on screen now. */
        ide.problems.clear("run");
        this.trace    = null;
        this.reported = [];
        this.lines    = [];
        this.dropped  = 0;
        this.exit     = null;
        this.runs++;

        ide.log(`> bintana ${args.join(" ")}\n`);
        ide.running = true;
        ide.refresh();

        /*
         * The lines arrive split and without their newline, which is what the
         * pane puts back: `Append` writes at the end and scrolls there.  stdout
         * and stderr are merged on purpose -- a traceback interleaved with the
         * program's own output in the wrong order is worse than either.
         */
        /*
         * The chosen configuration says the rest: the arguments after the
         * project directory, where to start, and what to put in the
         * environment. A project that declares none plans an empty run, which
         * is exactly what this line was before there were any.
         */
        this.job = Exec.Run([Application.Executable, ...args],
                            options,
                            (line) => this.heard(line),
                            (code) => this.finished(code));
    }

    /*
     * One form, run the way the look says (`PreviewForm.plan`).
     *
     * **A child of its own, beside Run and not instead of it**: a preview is
     * looked at and closed, often while the program itself is running, so it
     * neither clears the console nor takes the Stop button. One at a time --
     * a second preview replaces the first, which is what pressing Preview again
     * after a change means. The chosen configuration's environment is kept
     * under the look's language, so a project that needs `DATA_DIR` to start
     * still starts.
     */
    preview(formName, look) {
        const ide = this.ide;
        if (!ide.project) return;

        ide.saveAllDirty();
        if (this.previewJob && this.previewJob.Running) this.previewJob.Stop();

        const plan    = ide.launch.plan();
        const wanted  = PreviewForm.plan(formName, look);
        const options = { Directory: plan.options.Directory,
                          Environment: { ...(plan.options.Environment || {}),
                                         ...wanted.environment } };
        const argv    = [...wanted.args, ide.project, ...plan.arguments];

        ide.log(`> LANGUAGE=${wanted.environment.LANGUAGE} bintana ${argv.join(" ")}\n`);
        const job = Exec.Run([Application.Executable, ...argv], options,
                             (line) => this.log(`${line}\n`),
                             (code) => {
                                 if (this.previewJob === job) this.previewJob = null;
                                 if (code !== 0) this.log(Locale.Text("[preview ended with code {0}]\n", code));
                             });
        this.previewJob = job;
    }

    stopPreview() {
        if (this.previewJob && this.previewJob.Running) this.previewJob.Stop();
        this.previewJob = null;
    }

    /*
     * What this run is, as against what the project is.
     *
     * `--strict` makes a control refuse a property its class does not have, so
     * `this.Lbl.Txt = "x"` throws where it is written instead of doing nothing
     * forever -- the half of that question `Live` and `Check` cannot
     * answer, because it needs the program to be running.
     *
     * **Two things can turn it on and they mean different things.** The chosen
     * launch configuration may say a run is strict -- that is the project's, it
     * is versioned, and the whole team gets it. The tick in the menu is yours
     * and says *strictly anyway*, on top of whichever is chosen.
     *
     * So they are an `||` and not a choice: the tick only ever **adds**
     * strictness. A development switch that could quietly make checking looser
     * than the project asked for would be a worse thing to have than not to
     * have, and there is a way to say that already -- edit the configuration,
     * which is where the project said it.
     */
    options() {
        const strict = Settings.Get(STRICT_KEY, false) ||
                       this.ide.launch.plan().strict;

        return strict ? ["--strict"] : [];
    }

    /* The tick put back where the last session left it. A menu item's state
     * belongs to the runtime and starts at false, so a setting that nothing
     * restores is a setting that is on in the file and off on the screen. */
    restore() {
        this.ide.MnuStrict.Value = Settings.Get(STRICT_KEY, false);
    }

    /* Chosen. The item has already moved its own tick and hands over what it
     * became, so all that is left is writing it down. */
    chose(on) {
        Settings.Set(STRICT_KEY, on);
    }

    /* What the Stop button means, in the one place that knows there is a child
     * at all.  Pressed twice is an ordinary thing to do, so it asks first. */
    stop() {
        if (this.job && this.job.Running) {
            this.stopping = true;
            this.job.Stop();
        }
    }

    /* The child is over. A run that ended badly said where, so go there rather
     * than making the user read the traceback and find the file by hand. */
    finished(code) {
        const ide = this.ide;

        this.job = null;
        this.exit = code;
        /* Stopped by the person, which is no failure to go and find. */
        const asked = this.stopping;
        this.stopping = false;
        /* Whatever arrived in the same turn as the exit, before the traceback
         * below is read out of the pane -- and a traceback the exit cut short,
         * which has no blank line to end it. */
        this.flushLog();
        this.endTrace();
        ide.log(asked ? Locale.Text("\n[stopped]\n")
                : code === 0 ? Locale.Text("\n[finished ok]\n")
                : Locale.Text("\n[finished with code {0}]\n", code));

        /* The person may have been watching the program, not the IDE. A run
         * that ends is a notification when the IDE is elsewhere; when it is
         * here, the Output already says so and a Toast would repeat it. */
        const result = asked ? Locale.Text("Run stopped")
                     : code === 0 ? Locale.Text("Run finished")
                     : Locale.Text("Run ended with code {0}", code);
        ide.alert(result, { Urgency: code !== 0 && !asked ? "High" : "Normal" });

        ide.running = false;
        ide.refresh();
        /* **What the run wrote is the project's too.** examples/ledger says
         * "wrote expenses.pdf" and the tree went on showing three files: a
         * run changes the disk like a save does, so it ends where a save
         * does. */
        if (ide.project) ide.listFiles();

        if (this.capture) this.captured(this.capture);
        this.capture = null;

        if (code !== 0 && !asked) this.findErrorLine();
    }

    /*
     * A profiled run is over: say where the capture is and open it.
     *
     * No capture is not an error to report here: a build without
     * sysprof-capture refuses `--profile` with a sentence of its own, and that
     * sentence is already in the log. Sysprof is what reads the file -- the
     * format is its own -- so with none installed, the path is the answer.
     */
    captured(path) {
        const ide = this.ide;

        if (!File.Exists(path)) return;
        this.lastCapture = path;
        ide.log(`${Locale.Text("Profile written to {0}", path)}\n`);

        if (!Application.HasCommand("sysprof")) {
            ide.log(`${Locale.Text("Open it in Sysprof to read it.")}\n`);
            return;
        }
        if (this.openCaptures)
            Exec.Run(["sysprof", path], {}, () => {}, () => {});
    }

    /*
     * A place clicked in the log.
     *
     * The pane is an ordinary read-only `TextEditor`, and a click in one moves
     * the insertion cursor: `Line` and `Column` say where it landed, `Text` has
     * the rest, and `linkAt` puts those three together.  Measured, on a real
     * pointer under Xvfb -- which is what this replaced a terminal's
     * `LinkPattern` with.
     *
     * `Selection` is the guard.  A click leaves none; a drag leaves the text it
     * covered, and dragging across a place to copy it must not go there.  (A
     * drag does not usually produce a `MouseUp` here at all -- GTK's own drag
     * gesture claims the sequence -- but that is a second line of defence and
     * not one to lean on.)
     */
    followClick() {
        const view = this.ide.LogView;
        if (view.Selection !== "") return false;

        const link = this.linkAt(view.Line, view.Column, view.Text);
        return link ? this.clicked(link) : false;
    }

    /*
     * The place written at a line and column of some text, `""` for none.
     *
     * This is what `LinkPattern` used to do inside VTE, and it is split out
     * from the click for the reason that matters: a test can drive it without a
     * pointer, which is where the behaviour actually is.  `line` and `column`
     * are 1-based, the way `Editor` reports them.
     *
     * The token is the run of characters a place can be made of around that
     * column -- letters, digits, the separators of a path, and the colons a
     * `file:line:column` carries -- and `SOURCE_LINK` is matched inside it.
     * Not against the whole line: `at Form_Open (/tmp/Main.js:42:9)` holds one
     * place, and a click at either end of that line is on neither of them.
     */
    linkAt(line, column, text) {
        const row = ((text || "").split("\n")[line - 1] || "").replaceAll("\\", "/");
        if (!row) return "";

        /*
         * **A path may hold a space**, and the token walk below stops at one --
         * so a place in `/tmp/My Projects/Main.js` was unclickable. This first
         * pass looks for a whole place containing the click and allows the
         * space: an absolute path, or a relative one with a folder in it. It is
         * not a looser token walk -- prose does not match, because the pattern
         * still has to end in `.js:NN`.
         */
        const spaced = new Regex(
            "(?:[A-Za-z]:[\\\\/][\\w./+ \\\\-]+|[/~][\\w./+ \\\\-]+|" +
            "[\\w.+\\-]+[/\\\\][\\w.+\\- ]+(?:[/\\\\][\\w.+\\- ]+)*)" +
            "\\.(?:js|form|json):\\d+");

        for (const m of spaced.Matches(row)) {
            if (column - 1 >= m.Index && column - 1 < m.Index + m.Value.length)
                return m.Value;
        }

        const TOKEN = new Regex(/[\w./+:\\-]/);
        let from = column - 1;

        /* The cursor clamps to the end of the line, so a click anywhere in the
         * empty space to the right of a traceback would otherwise read the
         * frame it ends with -- a click on nothing, going somewhere. */
        if (from >= row.length) return "";

        /* A click just past the end of a word does land on the space after it,
         * and there the character before is the one that was aimed at. */
        if (!TOKEN.IsMatch(row[from])) from--;
        if (from < 0 || !TOKEN.IsMatch(row[from])) return "";

        let to = from;
        while (from > 0 && TOKEN.IsMatch(row[from - 1])) from--;
        while (to + 1 < row.length && TOKEN.IsMatch(row[to + 1])) to++;

        const found = new Regex(SOURCE_LINK).Match(row.slice(from, to + 1));
        return found ? found.Value : "";
    }

    /*
     * A place, as text: `file.js:42`, with the column a traceback adds allowed
     * and ignored.  Answers whether it went anywhere.
     */
    clicked(text) {
        const at = new Regex(/^(.*):(\d+)(?::\d+)?$/).Match(text);
        return at ? this.open(at.Group(1), Number(at.Group(2))) : false;
    }

    /*
     * Opens a file the log named, at a line.  Only files of this project: a
     * traceback runs through the runtime's own frames and through whatever else
     * the program read, and those are not the IDE's to open.  Answers whether it
     * went anywhere.
     */
    open(path, line) {
        const ide = this.ide;
        if (!ide.project) return false;

        /* Tabs are keyed by the name relative to the project, which is what the
         * file tree and `openInTab` both speak. */
        let name = path;
        if (Path.IsAbsolute(path)) {
            if (!Path.Within(path, ide.project)) return false;
            name = Path.Relative(path, ide.project);
        }
        if (!File.Exists(Path.Join(ide.project, name))) return false;
        if (!ide.openInTab(name)) return false;

        /* A .form opens in the designer, which has no lines to go to. */
        if (ide.Editor) {
            ide.Editor.GotoLine(line);
            ide.Editor.SetFocus();
        }
        ide.log(`${name}:${line}\n`);
        return true;
    }

    /*
     * The innermost frame of the last traceback that belongs to this project.
     *
     * A traceback is printed innermost first, so the first frame naming a file of
     * ours is the one that threw -- what is under it is `(native)` or the
     * runtime's own.  `start` clears the pane, so anything found here is from
     * this run.
     */
    errorLocation(text) {
        if (!text) return null;

        /* The last error and not the first: a program can survive several, and
         * the one worth going to is the one that just happened. */
        const said  = text.lastIndexOf("Bintana error:");
        const where = (said >= 0 ? text.slice(said) : text).replaceAll("\\", "/");

        for (const m of new Regex(`(${SOURCE_LINK})`).Matches(where)) {
            const at = new Regex(/^(.*):(\d+)$/).Match(m.Group(1));
            if (!at) continue;
            const path = at.Group(1);
            /* Ours, or the runtime's? Only the first question has an answer the
             * IDE can act on. */
            if (Path.IsAbsolute(path) &&
                !Path.Within(path, this.ide.project)) continue;
            return { path, line: Number(at.Group(2)) };
        }
        return null;
    }

    /*
     * Where the run that just failed died, if it said.
     *
     * Looked for once and not on a retry.  `Exec` calls the exit callback only
     * after both pipes have seen EOF, and `Append` puts a line in the buffer as
     * it arrives -- so by the time `finished` runs, everything the child printed
     * is in `Text`.  This used to be ten tries thirty milliseconds apart,
     * because VTE digests what it is fed on its own time and the exit signal
     * could arrive before the last of the traceback was on screen.  There is no
     * pty left to wait for.
     *
     * Giving up quietly is still the right answer when the program died of
     * something that named no line at all. Most tracebacks have been reported
     * by now, as they arrived (`heard`); this is the net under that, and
     * `reportError` says nothing twice.
     */
    findErrorLine() {
        this.reportError(this.ide.LogView.Text);
    }

    /*
     * What the run died of, as one line.
     *
     * The escapes are taken off, and **that is a defence and no longer a
     * correction**. The runtime used to write `Bintana error:` in red whether or
     * not anything was listening in a terminal, which was true and invisible
     * while this pane was a VTE that ate them; finding them here the day it
     * became a text buffer is what got `isatty` put in front of that `fprintf`,
     * so a child of this IDE writes none. What a child may still write is
     * colour of *its own* -- a program that paints its own output does not stop
     * doing so because the IDE is reading it -- and one line of a traceback is
     * not the place to show it.
     */
    errorMessage(text) {
        const said = text.lastIndexOf("Bintana error:");
        if (said < 0) return Locale.Text("the run ended badly");

        const line = text.slice(said + "Bintana error:".length).split("\n")[0];
        return new Regex(/\x1b\[[0-9;]*m/g).Replace(line, "").trim()
            || Locale.Text("the run ended badly");
    }

    /* A path the traceback named, as a tab is keyed. Absolute is what a
     * traceback writes; relative is what everything in this IDE speaks. */
    relative(path) {
        return Path.Relative(path, this.ide.project);
    }
}
