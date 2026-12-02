/*
 * A project's own tests: writing one, running them, and reading the answer.
 *
 * **The runtime runs them and this reads what it says.** `bintana test --json`
 * loads the project, then `tests/*Test.js`, and prints one JSON line per test
 * (see `Test` in rad.js). Nothing here knows what a test is beyond those lines:
 * a second runner inside the IDE would be a second answer to *did it pass*, and
 * it would be the one CI never runs.
 *
 * The answer is a page of the bottom panel beside Output and Problems -- a row
 * per test, its time, and for a failure the message -- because that is where
 * Lazarus, Visual Studio and Qt Creator all put it, and for `Problems`' reason:
 * a failure is about a line, and the line is what one keeps looking at. A
 * failed row goes to its line, through `Runner.open`, like every other place
 * in this IDE.
 *
 * What the child prints that is not a result -- the program's own `Console.WriteLine`, a
 * traceback -- goes to Output, where a run's output always goes.
 */
"use strict";

/* The folder `bintana test` reads, and the only one: see `Test` in rad.js. */
export const TEST_DIR = "tests";

const TEST_KIND_W = 34;
const TEST_TIME_W = 70;
const TEST_NAME_W = 260;

export class Tests {

    /** @param {MainForm} ide */
    constructor(ide) {
        this.ide = ide;
        this.job = null;
        /* Parallel to the table's rows: which result each one is. */
        this.rows = [];
        this.passed = 0;
        this.failed = 0;
    }

    /* Whether the child is still running: what Stop and `leaving` read. */
    get running() {
        return !!(this.job && this.job.Running);
    }

    /* Stops the child, as `Runner.stop` does. The exit callback clears
     * `this.job`; setting it here would lose the last lines it printed. */
    stop() {
        if (this.running) this.job.Stop();
    }

    /* Whether a project-relative file is one of the tests, which a normal run
     * never loads and `sources` therefore never lists. */
    static isTest(file) {
        return file.split("/")[0] === TEST_DIR;
    }

    /*
     * Another project is open: the results on the page were the last one's.
     * They stayed -- `examples/plan`, which has no tests, opened under the
     * green rows of `examples/kanban`'s -- and a run still going is stopped,
     * since its lines would arrive on the new project's page.
     */
    forget() {
        this.stop();
        this.rows = [];
        this.passed = this.failed = 0;
        this.show();
    }

    /* --- writing one ------------------------------------------------------- */

    newTest() {
        if (!this.ide.project) {
            Message.Warning("Open a project before creating a test.");
            return;
        }
        AskForm.prompt(Locale.Text("New test"), Locale.Text("What it tests (a class name):"),
                       "Invoice", (name) => this.create(name));
    }

    /*
     * `tests/<Name>Test.js`, with one test in it that fails until it is
     * written -- a template that passes says something that is not true.
     */
    create(name) {
        const base = name.endsWith("Test") ? name.slice(0, -4) : name;
        if (!CLASS_NAME.IsMatch(base)) {
            Message.Error("\"{0}\" is not usable as a class name.", name);
            return null;
        }
        const cls  = `${base}Test`;
        const file = `${TEST_DIR}/${cls}.js`;
        const path = Path.Join(this.ide.project, file);
        if (File.Exists(path)) {
            Message.Error("{0} already exists.", file);
            return null;
        }

        Directory.Make(Path.Join(this.ide.project, TEST_DIR));
        File.Save(path,
            `/* Tests for ${base}. Run them with Project > Run tests. */\n` +
            `class ${cls} extends Test {\n` +
            `\n` +
            `    /* Before each test, on a new instance. */\n` +
            `    Setup() {\n` +
            `    }\n` +
            `\n` +
            `    testSomething() {\n` +
            `        this.Fail("not written yet");\n` +
            `    }\n` +
            `}\n`);

        this.ide.listFiles();
        this.ide.openInTab(file);
        this.ide.log(Locale.Text("Created {0}\n", file));
        return file;
    }

    /* --- running them ------------------------------------------------------ */

    run(filter) {
        const ide = this.ide;
        if (!this.begin()) return;

        const plan = ide.launch.plan();
        const argv = ["test", "--json", ide.project, ...(filter ? [filter] : [])];
        ide.log(`> bintana ${argv.join(" ")}\n`);

        const job = Exec.Run([Application.Executable, ...argv], plan.options,
                             (line) => this.line(line),
                             (code) => this.finished(job, code));
        this.job = job;
        ide.refresh();
    }

    /* What every run starts with, plain or debugged: the files saved, the last
     * answer cleared, the page in front. False with no project. */
    begin() {
        const ide = this.ide;
        if (!ide.project) return false;
        if (this.job && this.job.Running) this.job.Stop();

        ide.saveAllDirty();
        this.rows = [];
        this.passed = this.failed = 0;
        this.show();
        this.reveal();
        return true;
    }

    /*
     * The tests under the debugger: breakpoints, the stack and the values as
     * for the program, and the results on this page as for a plain run -- the
     * child is `bintana test --debug --json`, its lines come here and its
     * control channel goes to the debugger. **The one under the caret** when
     * the caret is inside a `test` method of a test file, since a test that
     * fails is the one being debugged; every test otherwise.
     */
    debug() {
        if (this.ide.debugger_.running) return false;
        const filter = this.testUnderCaret();
        if (!this.begin()) return false;
        return this.ide.debugger_.start({
            test:   filter,
            onLine: (line) => this.line(line),
            onExit: (code) => this.finished(null, code),
        });
    }

    /*
     * `Class.method` of the test method the caret is in, or `""`. Asked of the
     * parser (`Source.Symbols`): a method is a `Method` row with its class
     * as `Parent`, and the function it opens is the `Scope` that starts on the
     * same line -- the lines it spans say whether the caret is inside.
     */
    testUnderCaret() {
        const file = this.ide.activeFile || "";
        const ed   = this.ide.Editor;
        if (!ed || !new Regex(/^tests\/.*Test\.js$/).IsMatch(file)) return "";

        let syms;
        try { syms = Source.Symbols(ed.Text); } catch (e) { return ""; }
        const line = ed.Line;
        for (const m of syms) {
            if (m.Kind !== "Method" || !m.Name.startsWith("test")) continue;
            const body = syms.find((s) => s.Kind === "Scope" && s.Line === m.Line);
            if (body && body.Line <= line && line <= body.End) return `${m.Parent}.${m.Name}`;
        }
        return "";
    }

    /* One line of the child's: a result, or something for Output. */
    line(text) {
        let row = null;
        if (text.startsWith("{")) {
            try { row = JSON.parse(text); } catch (e) { row = null; }
        }
        if (!row || typeof row.Event !== "string") {
            this.ide.runner.log(`${text}\n`);
            return;
        }
        if (row.Event === "Test") {
            this.rows.push(row);
            if (row.Ok) this.passed++; else this.failed++;
            this.show();
        }
    }

    finished(job, code) {
        if (this.job === job) this.job = null;
        this.ide.runner.flushLog();
        /* 0 and 1 are the two answers; anything else is a run that did not get
         * as far as answering, and the reason is in Output. */
        if (code !== 0 && code !== 1)
            this.ide.log(Locale.Text("[tests did not run: code {0}]\n", code));
        else
            this.ide.log(Locale.Text("[tests: {0} passed, {1} failed]\n", this.passed, this.failed));

        if (code !== 0 && code !== 1)
            this.ide.notify(Locale.Text("Tests did not run: code {0}", code),
                            { Urgency: "High" });
        else
            this.ide.notify(Locale.Text("Tests: {0} passed, {1} failed",
                                        this.passed, this.failed),
                            { Urgency: this.failed ? "High" : "Normal" });
        this.show();
        this.ide.refresh();
    }

    /* --- the view ---------------------------------------------------------- */

    show() {
        const table = this.ide.TestView;
        if (!table) return;

        table.Columns = [{ Text: "", Width: TEST_KIND_W },
                         { Text: Locale.Text("Test"), Width: TEST_NAME_W },
                         { Text: Locale.Text("Time"), Width: TEST_TIME_W },
                         { Text: Locale.Text("Message") }];
        table.Clear();
        /* Failures first: a list of forty green rows with one red one at the
         * bottom is a list that hides the only row worth reading. */
        this.shown = this.rows.filter((r) => !r.Ok).concat(this.rows.filter((r) => r.Ok));
        for (let i = 0; i < this.shown.length; i++) {
            const r = this.shown[i];
            table.Add(["", r.Name ? `${r.Class}.${r.Name}` : r.Class,
                       r.Ok ? `${r.Ms} ms` : "", r.Message || ""]);
            const icon = this.icon(r.Ok);
            if (icon) table.SetIcon(i, 0, icon);
        }
        this.say();
    }

    icon(ok) {
        const names = ok ? ["object-select-symbolic", "emblem-ok-symbolic"]
                         : ["dialog-error-symbolic", "dialog-error"];
        return names.find((name) => Application.HasIcon(name)) || "";
    }

    say() {
        const box = this.ide.ConsoleBox;
        const at  = this.page;
        if (!box || at < 0) return;
        if (!this.tab) {
            this.tab = new Label();
            box.SetTabLabel(at, this.tab);
        }
        this.tab.Text = this.failed
            ? Locale.Plural("{0} test failed", "{0} tests failed", this.failed)
            : Locale.Text("Tests");
    }

    get page() {
        const box = this.ide.ConsoleBox;
        if (!box || !this.ide.TestView) return -1;
        return box.Children.findIndex((c) => c.Name === "TestView");
    }

    /* The panel turned to the page, and shown if it was put away. */
    reveal() {
        if (this.page >= 0) this.ide.showConsole(this.page);
    }

    /* A row double clicked: a failure goes to its line. */
    activated() {
        const r = (this.shown || [])[this.ide.TestView.Index];
        if (!r || !r.File) return false;
        return this.ide.runner.open(r.File, r.Line || 1);
    }
}
