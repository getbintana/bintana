/*
 * Runtime smoke test.
 *
 * Runs inside Form_Open and quits with a non-zero status on any failure, so
 * `tests/run.sh` can gate on it.  Event assertions matter most: setting a
 * property from JS has to travel out to GTK, come back as a real signal, and
 * land on the form's Name_Event method.
 */
"use strict";

const fired = [];
let passed = 0;
const failures = [];

function check(name, cond, detail) {
    if (cond) {
        passed++;
    } else {
        failures.push(detail ? `${name}: ${detail}` : name);
    }
}

function eq(name, got, want) {
    check(name, got === want, `expected ${JSON.stringify(want)}, got ${JSON.stringify(got)}`);
}

function throws(name, fn) {
    try {
        fn();
        failures.push(`${name}: expected a throw, none happened`);
    } catch (e) {
        passed++;
    }
}

class TestForm extends Form {

    /* --- handlers the runtime is expected to find by name --------------- */
    Button1_Click()   { fired.push("Button1_Click"); }
    TextBox1_Change() { fired.push("TextBox1_Change"); }
    CheckBox1_Click() { fired.push("CheckBox1_Click"); }
    ListBox1_Select() { fired.push("ListBox1_Select"); }

    Form_Open() {
        fired.push("Form_Open");

        /* Without this, an unexpected throw would abort Form_Open before the
         * Quit and the run would hang until the timeout instead of failing. */
        try {
            this.runAll();
        } catch (e) {
            failures.push(`uncaught: ${e.message}\n${e.stack || ""}`);
        }

        Console.WriteLine("");
        for (const f of failures) Console.WriteLine(`  FAIL  ${f}`);
        Console.WriteLine(`smoke: ${passed} passed, ${failures.length} failed`);
        Application.Quit(failures.length ? 1 : 0);
    }

    /*
     * **Every shipped library, in one project.** This is the only place any two
     * of them are loaded together, and until it existed nothing was: each
     * library had a test project of its own, so the suite proved all three work
     * and never that any two work at once.
     *
     * What that hid was fatal and silent to the suite. A library's sources are
     * evaluated into the project's own global scope, so `lib/report` and
     * `lib/markdown` each declaring a top-level `const PAPERS` meant a project
     * naming both did not start at all -- `SyntaxError: redeclaration of
     * 'PAPERS'`, on line 1 of a file its author never wrote. `tests/api.sh`
     * compares the top-level names now; this is the other half, because a name
     * check cannot prove three libraries actually come up.
     */
    testLibrariesTogether() {
        /* `typeof` on a bare name rather than a lookup on the global object:
         * there is no `globalThis` here, and `typeof` is the one operator that
         * does not throw on a name that was never declared -- which is exactly
         * the answer being asked for. */
        check("Report is here with the others",   typeof Report === "function");
        check("and Markdown", typeof Markdown === "function");
        check("and Chart",    typeof Chart === "function");
        check("and both of the questions, and the about box", typeof Confirm === "function" && typeof AboutBox === "function" &&
                                       typeof AskText === "function");

        /* `lib/dialog`'s two classes are `Form` subclasses, so *building* one
         * runs the `.form` loader against the class -- which is the thing that
         * can be wrong and the thing a `typeof` cannot see. Neither is shown:
         * a smoke run leaves no window on screen, and what is asserted here is
         * that the form and its controls came up, not how a dialog behaves.
         * `tests/widgets` drives the behaviour. */
        const ask = new AskText();
        eq("a question's own class is what it is",
           ask instanceof AskText, true);
        eq("and it built its field", typeof ask.TxtValue.Text, "string");
        eq("with the focus going there, not to a button",
           ask.TxtValue.Focusable, true);
        const dlg = new Confirm();
        eq("and the yes/no is a form too", dlg instanceof Confirm, true);
        eq("whose accepting button carries the destructive style",
           dlg.BtnAccept.Style, "destructive-action");
        eq("and whose cancel is not Default, so Enter cannot destroy anything",
           dlg.BtnCancel.Default, false);
        eq("while the prompt's OK is, because there Enter is the answer",
           ask.BtnOk.Default, true);

        /* The declared prose, and *which* prose: the two labels each class owns
         * and not the caller's. This is the declaration the extractor would read
         * if it could reach a library, which it cannot -- `docs/llm/dialog.md`
         * says so and says what a project does instead. */
        eq("the yes/no declares its two labels",
           Confirm.TextProperties.join(","), "BtnAccept,BtnCancel");
        eq("and the prompt its own two",
           AskText.TextProperties.join(","), "BtnOk,BtnCancel");

        /* The third class, which is not a question: built and not shown, for
         * the reason the two above are. */
        const about = new AboutBox();
        eq("the about box is a form too", about instanceof AboutBox, true);
        eq("whose Close is what Escape presses", about.BtnClose.Cancel, true);

        /* And the table they used to keep a copy of each is one table. */
        eq("a paper size is the runtime's", Printer.Papers.A4.Width, 595);
    }

    runAll() {
        this.testLibrariesTogether();
        this.testFormLoader();
        this.testGeometry();
        this.testProperties();
        this.testEvents();
        this.testListBox();
        this.testContainers();
        this.testPrelude();
        this.testConsoleExit();
        this.testTaskTeardown();
        this.testLook();
        this.testTests();
        this.testPlatformSources();
        this.testCheck();
    }

    /* --- .form loading -------------------------------------------------- */
    testFormLoader() {
        eq("form.Text from .form", this.Text, "smoke");
        eq("form.Width from .form", this.Width, 320);

        for (const n of ["Label1", "Button1", "TextBox1", "CheckBox1", "ListBox1", "Panel1"]) {
            check(`${n} exists`, this[n] instanceof Widget, `this.${n} is ${typeof this[n]}`);
        }
        check("Button1 is a Button", this.Button1 instanceof Button);
        check("Button1 is also a Control", this.Button1 instanceof Control);
        check("Panel1 is a Container", this.Panel1 instanceof Container);
        check("nested child loaded", this.Nested1 instanceof Label);
        eq("nested child text", this.Nested1.Text, "nested");
    }

    /* --- geometry ------------------------------------------------------- */
    testGeometry() {
        eq("Button1.X from .form", this.Button1.X, 10);
        eq("Button1.Y from .form", this.Button1.Y, 40);
        eq("Button1.Width from .form", this.Button1.Width, 90);

        this.Button1.Move(33, 44);
        eq("Move sets X", this.Button1.X, 33);
        eq("Move sets Y", this.Button1.Y, 44);

        this.Button1.Resize(120, 40);
        eq("Resize sets Width", this.Button1.Width, 120);
        eq("Resize sets Height", this.Button1.Height, 40);

        this.Button1.X = 10;
        eq("X is assignable", this.Button1.X, 10);
    }

    /* --- properties ----------------------------------------------------- */
    testProperties() {
        eq("Label1.Text from .form", this.Label1.Text, "label");
        this.Label1.Text = "cambiado";
        eq("Label.Text round-trip", this.Label1.Text, "cambiado");

        eq("Button1.Text from .form", this.Button1.Text, "button");

        eq("Enabled defaults true", this.Button1.Enabled, true);
        this.Button1.Enabled = false;
        eq("Enabled round-trip", this.Button1.Enabled, false);
        this.Button1.Enabled = true;

        this.TextBox1.Password = true;
        eq("Password round-trip", this.TextBox1.Password, true);
        this.TextBox1.Password = false;

        this.TextBox1.ReadOnly = true;
        eq("ReadOnly round-trip", this.TextBox1.ReadOnly, true);
        this.TextBox1.ReadOnly = false;

        this.Label1.Alignment = "Right";
        eq("Alignment round-trip", this.Label1.Alignment, "Right");

        eq("Name reflects the .form", this.Button1.Name, "Button1");
        eq("a form answers to Form for events", this.Name, "Form");
    }

    /* --- events: JS -> GTK -> JS ---------------------------------------- */
    testEvents() {
        check("Form_Open fired", fired.includes("Form_Open"));

        const before = fired.length;
        this.TextBox1.Text = "hi";
        check("assigning Text raises Change",
              fired.length > before && fired[fired.length - 1] === "TextBox1_Change",
              `fired=${JSON.stringify(fired)}`);
        eq("TextBox1.Text round-trip", this.TextBox1.Text, "hi");

        this.CheckBox1.Active = true;
        check("assigning Value raises Click", fired.includes("CheckBox1_Click"));
        eq("CheckBox1.Active round-trip", this.CheckBox1.Active, true);

        /* A handler that does not exist must simply be ignored. */
        this.Label1.Text = "no handler";
        check("missing handler is not an error", true);
    }

    /* --- ListBox -------------------------------------------------------- */
    testListBox() {
        this.ListBox1.Items = ["one", "two", "three"];
        eq("Items sets Count", this.ListBox1.Count, 3);
        eq("Items round-trip", JSON.stringify(this.ListBox1.Items),
           JSON.stringify(["one", "two", "three"]));
        eq("nothing selected yet", this.ListBox1.Index, -1);

        this.ListBox1.Index = 1;
        eq("Index round-trip", this.ListBox1.Index, 1);
        eq("Text follows Index", this.ListBox1.Text, "two");
        check("selecting raises Select", fired.includes("ListBox1_Select"));

        this.ListBox1.Add("cuatro");
        eq("Add appends", this.ListBox1.Count, 4);

        this.ListBox1.RemoveRow(0);
        eq("Remove drops one", this.ListBox1.Count, 3);
        eq("Remove shifts the rest", this.ListBox1.Items[0], "two");

        this.ListBox1.Clear();
        eq("Clear empties", this.ListBox1.Count, 0);
    }

    /* --- containers ----------------------------------------------------- */
    testContainers() {
        const b = new Button();
        b.Text = "dinamico";
        b.Name = "Dyn1";
        this.Panel1.Add(b);
        b.Move(5, 40);
        eq("added child keeps geometry", b.X, 5);
        eq("dynamic Button.Text", b.Text, "dinamico");

        throws("Add rejects non-widgets", () => this.Panel1.Add(42));
        throws("Add rejects a form", () => this.Panel1.Add(new TestForm()));
        throws("leaf controls are not containers", () => this.Label1.Add(b));
        throws("abstract Widget is not constructible", () => new Widget());
        throws("abstract Control is not constructible", () => new Control());
    }

    /* --- rad.js prelude ------------------------------------------------- */
    testPrelude() {
        eq("Caption aliases Text", this.Button1.Caption, this.Button1.Text);
        this.Button1.Caption = "via caption";
        eq("Caption writes through", this.Button1.Text, "via caption");

        const names = this.Controls.map((c) => c.Name).sort();
        check("Controls lists the loaded controls",
              names.includes("Button1") && names.includes("Panel1"),
              `got ${JSON.stringify(names)}`);

        check("Message is available", typeof Message.Info === "function");
        check("Application.Directory points at the project",
              Application.Directory.replaceAll("\\", "/").endsWith("tests/smoke"),
              Application.Directory);
        /*
         * Two versions, and the point of the pair is that they are different
         * questions. `Runtime.Version` is the runtime's, out of the one place
         * CMakeLists declares it -- so `x.y.z` and not the empty string proves it
         * came from the build rather than from a literal somebody forgot.
         * `Application.Version` is the *project's*, and this project declares
         * none, which is the state every project written before the field
         * existed is in.
         */
        check("the runtime says which version it is",
              new Regex(/^\d+\.\d+\.\d+$/).IsMatch(Runtime.Version),
              Runtime.Version);
        eq("...as a member of Application: the global it was is gone",
           typeof BTA_VERSION, "undefined");
        eq("and a project that declares none answers with nothing",
           Application.Version, "");

        /*
         * The two halves of the library lookup, and the point of asserting them
         * together is that they are one search: `Libraries` says which names
         * there are and `LibraryPath` says where one of them is, over the same
         * six places. A name the first offers that the second cannot find would
         * mean two implementations had already drifted -- which is the whole
         * reason neither of them lives in the IDE.
         */
        const libs = Runtime.Libraries();
        check("the libraries that ship here are offered",
              libs.includes("charts") && libs.includes("report") &&
              libs.includes("dialog"),
              JSON.stringify(libs));
        check("every name it offers resolves",
              libs.every((name) => Runtime.LibraryPath(name) !== ""),
              JSON.stringify(libs.filter((n) => !Runtime.LibraryPath(n))));
        check("each one once, and in order",
              JSON.stringify(libs) === JSON.stringify([...new Set(libs)].sort()),
              JSON.stringify(libs));
        eq("and a name nothing has resolves to nothing",
           Runtime.LibraryPath("no-such-library-here"), "");
    }

    /* --- `bintana test`: a project's own tests ------------------------------
     *
     * A real project with a real `tests/` folder, run as a child under the
     * subcommand, in both shapes a project has (a startup form, and `main`):
     * what passed and failed, the status CI reads, the JSON the IDE reads, the
     * filter, a file whose class is missing, a wait that never holds, an error
     * in a callback landing on the test that was running -- and the half that
     * is easy to forget, that a normal run never loads `tests/`.
     */
    testTests() {
        const dir = Path.Join(Environment.TempDirectory,
                              `bta-smoke-tests-${Environment.ProcessId}`);
        Directory.Make(Path.Join(dir, "tests"));
        const write = (shape) => File.Save(Path.Join(dir, "project.btp"),
            JSON.stringify(shape === "main"
                ? { name: "smoke-tests", id: "io.github.getbintana.test.SmokeTests", main: "Go" }
                : { name: "smoke-tests", id: "io.github.getbintana.test.SmokeTests", startup: "Main" }));
        File.Save(Path.Join(dir, "Invoice.js"),
            "class Invoice {\n" +
            "  constructor(l) { if (l.some((x) => x < 0)) throw new RangeError('neg'); this.l = l; }\n" +
            "  get Total() { return this.l.reduce((a, b) => a + b, 0); }\n" +
            "}\n" +
            "class Main extends Form { Form_Open() { Console.WriteLine('the program ran'); Application.Quit(); } }\n" +
            "function Go() { Console.WriteLine('the program ran'); }\n");
        File.Save(Path.Join(dir, "tests", "InvoiceTest.js"),
            "class InvoiceTest extends Test {\n" +
            "  Setup() { this.inv = new Invoice([10, 5]); }\n" +
            "  testTotal() { this.Eq(this.inv.Total, 15); }\n" +
            "  testWrong() { this.Eq(this.inv.Total, 16, 'total'); }\n" +
            "  testRefuse() { this.Check(this.Throws(() => new Invoice([-1])) instanceof RangeError); }\n" +
            "  testLater() { let d = false; Timer.After(20, () => { d = true; }); this.Until(() => d, () => this.Check(d)); }\n" +
            "  testNever() { this.Until(() => false, () => {}, { Ms: 50, What: 'the reply' }); }\n" +
            "  testCallback() { Timer.After(5, () => nope()); this.Until(() => false, () => {}, { Ms: 150 }); }\n" +
            "}\n");
        File.Save(Path.Join(dir, "tests", "LostTest.js"),
                  "Console.WriteLine('tests were loaded');\nclass Elsewhere extends Test {}\n");

        const run = (...args) => {
            const res = Exec.Wait([Application.Executable, ...args], { Timeout: 20000 });
            const rows = res.Output.split("\n").filter((l) => l.startsWith("{"))
                            .map((l) => JSON.parse(l));
            return { code: res.ExitCode, out: res.Output, rows,
                     test: (n) => rows.find((r) => r.Event === "Test" && r.Name === n) };
        };

        try {
            for (const shape of ["startup", "main"]) {
                write(shape);
                const r = run("test", "--json", dir);
                eq(`${shape}: a failure ends the run 1`, r.code, 1);
                const done = r.rows.find((x) => x.Event === "Done");
                eq(`${shape}: ...and says how many of each`,
                   done && `${done.Passed}/${done.Failed}`, "3/4");
                eq(`${shape}: a test that holds passes`, r.test("testTotal").Ok, true);
                eq(`${shape}: one that does not says what it got`,
                   r.test("testWrong").Message, "total: expected 16, got 15");
                eq(`${shape}: ...and the line it is on`, r.test("testWrong").Line, 4);
                eq(`${shape}: a wait passes when it holds`, r.test("testLater").Ok, true);
                eq(`${shape}: and fails by name when it never does`,
                   r.test("testNever").Message, "the reply: never became true in 50 ms");
                check(`${shape}: an error in a callback is the running test's`,
                      !r.test("testCallback").Ok &&
                      r.test("testCallback").Message.includes("nope"),
                      JSON.stringify(r.test("testCallback")));
                check(`${shape}: a file without its class is a red line, not a smaller total`,
                      r.rows.some((x) => x.Class === "LostTest" && !x.Ok),
                      JSON.stringify(r.rows.filter((x) => x.Class === "LostTest")));
                check(`${shape}: the program itself does not run`,
                      !r.out.includes("the program ran"), r.out.slice(0, 300));
            }

            write("startup");
            const only = run("test", "--json", dir, "Total");
            eq("a filter keeps the tests whose name contains it", only.rows.length, 2);
            eq("and a run of passing tests ends 0", only.code, 0);

            const plain = run(dir);
            check("a normal run never loads tests/, even with no sources list",
                  plain.out.includes("the program ran") && !plain.out.includes("tests were loaded"),
                  plain.out.slice(0, 300));
            eq("--json is refused outside test", run("--json", dir).code, 2);
        } finally {
            Directory.DeleteTree(dir);
        }
    }

    /* --- platform source variants ------------------------------------------
     *
     * A `Foo.<platform>.js` file is the one the running build loads; a plain
     * `Foo.js` is the fallback. The other platforms' files are not read at all
     * -- intentionally broken here, so a loader that opened them would fail --
     * and `Environment.Platform` names the same tag the filename carries.
     */
    testPlatformSources() {
        const tags = ["linux", "windows", "macos"];
        const host = Environment.Platform;
        check("Environment.Platform is the build's tag",
              tags.includes(host), JSON.stringify(host));

        const dir = Path.Join(Environment.TempDirectory,
                              `bta-smoke-platform-${Environment.ProcessId}`);
        Directory.Make(Path.Join(dir, "lib", "mylib"));
        const write = (name, text) => File.Save(Path.Join(dir, name), text);
        const exe  = Application.Executable;
        const core = Path.Join(Path.Parent(exe),
                               Environment.OS === "Windows" ? "bintana.exe" : "bintana");

        const manifest = (extra) => write("project.btp", JSON.stringify({
            name: "smoke-platform",
            id: "io.github.getbintana.test.SmokePlatform",
            main: "Main", uses: ["mylib"], ...extra,
        }));

        try {
            write("Main.js",
                  "function Main() {\n" +
                  "    Console.WriteLine(`platform=${Environment.Platform}`);\n" +
                  "    Console.WriteLine(`what=${What.Variant()}`);\n" +
                  "    Console.WriteLine(`base=${Base.Variant()}`);\n" +
                  "    Console.WriteLine(`lib=${Lib.Variant()}`);\n" +
                  "}\n");
            manifest({});

            write("What.js",
                  "class What { static Variant() { return 'common'; } }\n");
            for (const tag of tags)
                write(`What.${tag}.js`, tag === host
                    ? "class What { static Variant() { return 'host'; } }\n"
                    : "this is not valid javascript\n");

            write("Base.js",
                  "class Base { static Variant() { return 'base'; } }\n");
            for (const tag of tags)
                if (tag !== host)
                    write(`Base.${tag}.js`, "this is not valid javascript\n");

            write(Path.Join("lib", "mylib", "project.btp"),
                  JSON.stringify({ name: "mylib" }));
            write(Path.Join("lib", "mylib", "Lib.js"),
                  "class Lib { static Variant() { return 'common'; } }\n");
            for (const tag of tags)
                write(Path.Join("lib", "mylib", `Lib.${tag}.js`), tag === host
                    ? "class Lib { static Variant() { return 'host'; } }\n"
                    : "this is not valid javascript\n");

            const run = Exec.Wait([core, dir], { Timeout: 20000 });
            eq("a project with variants runs", run.ExitCode, 0, run.Output);
            check("the host variant wins over the common file",
                  run.Output.includes("what=host"), run.Output);
            check("...and a file with no host variant falls back",
                  run.Output.includes("base=base"), run.Output);
            check("...and a library resolves its variants the same way",
                  run.Output.includes("lib=host"), run.Output);
            check("...and Environment.Platform is the same tag",
                  run.Output.includes(`platform=${host}`), run.Output);

            const autoCheck = Exec.Wait([core, "check", dir], { Timeout: 20000 });
            eq("check ignores the other platforms' variants", autoCheck.ExitCode, 0,
               autoCheck.Output);

            /* An explicit list may name the logical file, the variants, or
             * both: the host's variant loads once and the other ones are
             * dropped. The list warning accepts the logical name for the
             * resolved file, and does not call a variant listed on purpose
             * missing. */
            write("Only.js",
                  "class Only { static Variant() { return 'common'; } }\n");
            for (const tag of tags)
                write(`Only.${tag}.js`, tag === host
                    ? "class Only { static Variant() { return 'host'; } }\n"
                    : "this is not valid javascript\n");
            write("Main.js",
                  "function Main() {\n" +
                  "    Console.WriteLine(`only=${Only.Variant()}`);\n" +
                  "}\n");
            manifest({ sources: ["Main.js", "Only.js"] });
            const logical = Exec.Wait([core, dir], { Timeout: 20000 });
            eq("an explicit logical source resolves to the host variant",
               logical.ExitCode, 0, logical.Output);
            check("...and runs it", logical.Output.includes("only=host"), logical.Output);
            const logicalCheck = Exec.Wait([core, "check", dir], { Timeout: 20000 });
            check("check accepts a logical source satisfied by a variant",
                  logicalCheck.ExitCode === 0 &&
                  !logicalCheck.Output.includes("Only"), logicalCheck.Output);

            manifest({ sources: ["Main.js", "Only.js", `Only.${host}.js`,
                                 ...tags.filter((t) => t !== host).map((t) => `Only.${t}.js`)] });
            const listed = Exec.Wait([core, dir], { Timeout: 20000 });
            eq("listing the logical file and every variant runs", listed.ExitCode, 0,
               listed.Output);
            check("...loading the host's once", listed.Output.includes("only=host"),
                  listed.Output);
        } finally {
            Directory.DeleteTree(dir);
        }
    }

    /* --- `bintana check` ----------------------------------------------------
     *
     * The project pass with no window and no IDE: a project with an error, a
     * warning-only project under `--strict`, and a clean one. What is asserted
     * is the text a person reads, the JSON a tool reads, and the exit status a
     * CI reads -- the three spellings of the same answer.
     */
    testCheck() {
        const dir = Path.Join(Environment.TempDirectory,
                              `bta-smoke-check-${Environment.ProcessId}`);
        Directory.Make(dir);
        const write = (name, text) => File.Save(Path.Join(dir, name), text);
        const run = (...args) =>
            Exec.Wait([Application.Executable, "check", ...args],
                      { Timeout: 20000 });

        try {
            /* An error, a warning that is not one, and a file the manifest
             * forgot: the three shapes the pass exists for. */
            write("project.btp", JSON.stringify({
                name: "smoke-check", id: "io.github.getbintana.test.SmokeCheck", startup: "Main",
                sources: ["Main.js", "Missing.js"], nonsense: true,
            }));
            write("Main.js",
                "class Main extends Form {\n" +
                "    Form_Open() { this.Txt1.Typoo = 1; }\n" +
                "    Txt1_Clik() {}\n" +
                "}\n");
            write("Main.form", JSON.stringify({
                format: "bintana-form/1", class: "Main",
                children: [
                    { type: "TextBox", name: "Txt1", properties: { X: 1, Y: 1 } },
                    { type: "Page", name: "Txt1", properties: { X: 2, Y: 2 } },
                ],
            }));
            write("Stray.js", "class Stray {}\n");

            const bad = run(dir);
            eq("a project with an error ends 1", bad.ExitCode, 1);
            for (const [what, text] of [
                ["a missing source", "sources names Missing.js"],
                ["a duplicate control", "two controls are called Txt1"],
                ["a property the class lacks", "TextBox has no Typoo"],
                ["a handler for no event", "does not raise Clik"],
                ["a key nothing reads", "nonsense"],
                ["a file sources forgot", "Stray.js"],
            ]) check(`check says ${what}`, bad.Output.includes(text), bad.Output);

            const json = run("--json", dir);
            const rows = json.Output.split("\n").filter((l) => l.startsWith("{"))
                                 .map((l) => JSON.parse(l));
            check("--json is one object per finding",
                  rows.filter((r) => r.Event === "Finding").length >= 6,
                  JSON.stringify(rows.slice(0, 3)));
            check("each names kind, file, line and text",
                  rows.some((r) => r.Event === "Finding" && r.Kind === "Error" &&
                                   r.File === "project.btp" && r.Line === 0 &&
                                   r.Text.includes("Missing.js")),
                  JSON.stringify(rows.slice(0, 3)));
            const done = rows.find((r) => r.Event === "Done");
            check("...and a Done with the counts",
                  done && done.Errors >= 1 && done.Warnings >= 1,
                  JSON.stringify(done));

            /* Warnings alone are a green run unless the caller asked for the
             * other answer. */
            write("project.btp", JSON.stringify({
                name: "smoke-check", id: "io.github.getbintana.test.SmokeCheck",
                startup: "Main", sources: ["Main.js"],
            }));
            write("Main.js", "class Main extends Form { Form_Open() {} }\n");
            write("Main.form", JSON.stringify({
                format: "bintana-form/1", class: "Main",
                children: [
                    { type: "Label",  name: "Lbl1",
                      properties: { Text: "Name", X: 1, Y: 1 } },
                    { type: "TextBox", name: "Txt1",
                      properties: { X: 1, Y: 25 } },
                ],
            }));
            const warned = run(dir);
            eq("a warning alone is not a failure", warned.ExitCode, 0);
            check("...and is still said", warned.Output.includes("Txt1"),
                  warned.Output);
            eq("--strict makes it one", run("--strict", dir).ExitCode, 1);

            /* The one repair a machine can make: the caption above the field. */
            const fixed = run("--fix", dir);
            eq("a fixable warning is fixed", fixed.ExitCode, 0);
            check("...and says how many", fixed.Output.includes("fixed 1"),
                  fixed.Output);
            eq("...leaving a clean pass", run(dir).ExitCode, 0);

            /* The same form with a Latin-1 accent: written back as text, the
             * accent was gone. */
            const old = '{ "class": "Main", "properties": { "Text": "a\xF1o" }, "children": [ ' +
                '{ "type": "Label", "name": "Lbl1", "properties": { "Text": "Name", "X": 1, "Y": 1 } }, ' +
                '{ "type": "TextBox", "name": "Txt1", "properties": { "X": 1, "Y": 25 } } ] }';
            const latin = Path.Join(dir, "Main.form");
            const good  = File.Load(latin);
            File.SaveBytes(latin, new Bytes([...old].map((c) => c.charCodeAt(0))));
            const sum  = File.Hash(latin);
            const left = run("--fix", dir);
            check("--fix leaves a form that is not UTF-8 alone, and says so",
                  File.Hash(latin) === sum && left.Output.includes("not UTF-8"), left.Output);
            File.Save(latin, good);

            /* `singleInstance` is a key the runtime reads, so it is not one
             * "nothing reads" -- which is what the pass said of it while
             * `ProjectFile` did not declare it -- and a value the window's
             * runtime refuses at load is an error here too. So is a project
             * that runs with no id: both hosts refuse to start it. */
            const manifest = (extra) => write("project.btp", JSON.stringify({
                name: "smoke-check", startup: "Main", sources: ["Main.js"], ...extra,
            }));
            manifest({ id: "io.github.getbintana.test.SmokeCheck", singleInstance: true });
            const single = run(dir);
            eq("singleInstance with an id passes", single.ExitCode, 0);
            check("...and is not a key nothing reads", !single.Output.includes("singleInstance"),
                  single.Output);
            manifest({});
            const noId = run(dir);
            eq("a project that runs with no id is an error", noId.ExitCode, 1);
            check("...that says what it needs", noId.Output.includes("declares no id"),
                  noId.Output);
            manifest({ id: "io.github.getbintana.test.SmokeCheck", singleInstance: "yes" });
            const yes = run(dir);
            eq("a singleInstance that is not a boolean is an error", yes.ExitCode, 1);
            check("...that says so", yes.Output.includes("singleInstance is not true or false"),
                  yes.Output);
            /* A console project has no window to bring forward: there the key
             * does nothing, said as a warning, and a bad value is not an error. */
            write("project.btp", JSON.stringify({
                name: "smoke-check", id: "io.github.getbintana.test.SmokeCheck",
                main: "Main", sources: ["Main.js"], singleInstance: "yes",
            }));
            const consoleRun = run(dir);
            eq("singleInstance on a main project is not an error", consoleRun.ExitCode, 0);
            check("...but says it does nothing", consoleRun.Output.includes(
                      'singleInstance does nothing for a project with "main"'), consoleRun.Output);
            check("...and nothing more", !consoleRun.Output.includes("not true or false"), consoleRun.Output);
            /* ...and one whose id is not an application id: the runtime
             * refuses that too, and the id names the application's folders, so
             * `..` would be a path out of the user's config. */
            manifest({ id: "../Escape" });
            const badId = run(dir);
            eq("an id that is not an application id is an error", badId.ExitCode, 1);
            check("...that says so", badId.Output.includes('"../Escape" is not an application id'),
                  badId.Output);

            /* **255 bytes is the limit**, `g_application_id_is_valid`'s, and
             * `ProjectFile.idValid` used to leave it to a regex that did not
             * know: `check` passed an id the runtime refuses. */
            const id255 = "io.github." + "a".repeat(245);
            manifest({ id: id255 });
            const at255 = run(dir);
            eq("a 255-byte id passes", at255.ExitCode, 0, at255.Output);
            manifest({ id: id255 + "a" });
            const at256 = run(dir);
            eq("a 256-byte id is an error", at256.ExitCode, 1);
            check("...that says it is not an application id",
                  at256.Output.includes("is not an application id"), at256.Output);
            manifest({ id: "io.github.getbintana.test.SmokeCheck" });

            /* **A member a global lacks reaches the console check.** The console
             * host's own globals are partly stubs, so its `Widget.Members`
             * answers them from the `api.json` beside `widgets.json`; before
             * that `Database.Open` went through `bintana check` silently and
             * failed at the first run. `Text.Width` is the stub's trap: the
             * console's `Text` has `LineOf` alone, and the window's has it. */
            write("Main.js", "class Main extends Form { Form_Open() {\n" +
                             '    const db = Database.Open("x.db");\n' +
                             '    Text.Width("a"); File.Lod("x");\n} }\n');
            /* **Both hosts, by name.** This suite runs in `bintana-gui`, whose
             * `check` walks the live globals; the console host is the one that
             * reads `api.json`, and the one `bintana check` is. Run through
             * `Application.Executable` alone, this stayed green with the file
             * gone. */
            const exe  = Application.Executable;
            const core = Path.Join(Path.Parent(exe),
                                   Environment.OS === "Windows" ? "bintana.exe" : "bintana");
            const hosts = [exe];
            if (core !== exe && File.Exists(core)) hosts.push(core);
            check("the console host is beside this one", hosts.length === 2, core);
            for (const host of hosts) {
                const strays = Exec.Wait([host, "check", dir], { Timeout: 20000 });
                const said   = `${Path.Name(host)}: ${strays.Output}`;
                check(`${Path.Name(host)} check says Database has no Open, and what it has`,
                      strays.Output.includes("Main.js:2: warning: Database has no Open: it has Odbc, Sqlite"),
                      said);
                check("...and the member a typo was close to",
                      strays.Output.includes("File has no Lod: did you mean File.Load?"), said);
                check("...and not a member the console's stub lacks",
                      !strays.Output.includes("Text has no"), said);
            }
            write("Main.js", "class Main extends Form { Form_Open() {} }\n");

            /* **A library is not an application**: it has no id, `check` says
             * nothing, and `bintana test` runs it under the test host's id.
             * The test host is the runner's identity, not one invented for the
             * library, so `Application.Id` and its directories are real. */
            const libDir = Path.Join(dir, "library");
            Directory.Make(Path.Join(libDir, "tests"));
            File.SaveJson(Path.Join(libDir, "project.btp"),
                          { name: "smoke-library", sources: ["Lib.js"] });
            File.Save(Path.Join(libDir, "Lib.js"),
                      "class Lib { static Answer() { return 42; } }\n");
            File.Save(Path.Join(libDir, "tests", "LibTest.js"),
                      "class LibTest extends Test {\n" +
                      "  testHostIdentity() { this.Eq(Application.Id, 'io.github.getbintana.Test'); }\n" +
                      "  testLibrarySource() { this.Eq(Lib.Answer(), 42); }\n" +
                      "}\n");
            const libCheck = run(libDir);
            eq("a library without an id passes check", libCheck.ExitCode, 0, libCheck.Output);
            check("...and is not asked for one", !libCheck.Output.includes("declares no id"),
                  libCheck.Output);

            const libRun = Exec.Wait([core, "test", "--json", libDir], { Timeout: 20000 });
            eq("bintana test runs a library under the test host", libRun.ExitCode, 0,
               libRun.Output);
            check("...with both tests passed", libRun.Output.includes('"Passed":2'),
                  libRun.Output);
            check("...and Application.Id is the test host's",
                  libRun.Output.includes('"Name":"testHostIdentity"'), libRun.Output);

            File.SaveJson(Path.Join(libDir, "project.btp"),
                          { name: "smoke-library",
                            id: "io.github.getbintana.test.SmokeLibrary",
                            sources: ["Lib.js"] });
            const libWarn = run(libDir);
            eq("a library with an id is not an error", libWarn.ExitCode, 0, libWarn.Output);
            check("...but the id is a warning", libWarn.Output.includes("a library declares an id"),
                  libWarn.Output);

            const libWrong = Exec.Wait([core, libDir], { Timeout: 20000 });
            eq("the console host refuses a library", libWrong.ExitCode, 2);
            check("...saying what it is, not asking for an id",
                  libWrong.Output.includes("is a library") &&
                  !libWrong.Output.includes("declares no \"id\""), libWrong.Output);

            /* An absolute path in `sources` is the file itself, as the runtime
             * reads it -- joined to the project it was reported missing. */
            manifest({ id: "io.github.getbintana.test.SmokeCheck",
                       sources: [Path.Absolute(Path.Join(dir, "Main.js"))] });
            const absRun = run(dir);
            check("check finds a source named by its absolute path",
                  !absRun.Output.includes("sources names"), absRun.Output);
            manifest({ id: "io.github.getbintana.test.SmokeCheck" });

            /* **A database in the project is not a finding**: projects ship
             * one on purpose, and a warning on every open would be one nobody
             * could silence. Packaging names it instead (`Package.dataFiles`). */
            write("clientes.db", "x");
            const dataRun = run(dir);
            check("check says nothing of a database in the project",
                  !dataRun.Output.includes("clientes.db"), dataRun.Output);
            File.Delete(Path.Join(dir, "clientes.db"));

            /* A `.form` a person edited can be any JSON at all. The pass reads
             * files it did not write, so a shape it cannot walk is a row about
             * that file and not a stack trace that stops the pass -- which is
             * what a `null` root and a `children` left as an object used to
             * do. The loader refuses the same shapes (`bta_form.c`), asserted
             * in `tests/widgets`. */
            for (const [what, form, said] of [
                ["null",                     "null",                        "a .form is a JSON object"],
                ["an array",                 "[]",                          "a .form is a JSON object"],
                ["children not a list",      '{"children": 42}',            '"children" is not a list'],
                ["properties not an object", '{"properties": []}',          '"properties" is not an object'],
                ["menus not a list",         '{"menus": 42}',               '"menus" is not a list'],
                ["actions not a list",       '{"actions": 42}',             '"actions" is not a list'],
                ["a null child",             '{"children": [null]}',        "children[0] is not a control"],
                ["a child with no type",     '{"children": [{"name": "B"}]}', 'children[0] has no "type"'],
                ["a name that is not one",
                 '{"children": [{"type": "Button", "name": "a b"}]}',
                 'children[0] is called "a b", which is not a name'],
                ["a menu name that is not one",
                 '{"menus": [{"name": "a b", "text": "x"}]}',
                 'menus[0] is called "a b", which is not an action name'],
                ["menu children not a list",
                 '{"menus": [{"name": "M", "children": 42}]}',
                 'menus[0]: "children" is not a list'],
                ["a null menu item", '{"menus": [null]}',
                 "menus[0] is not a menu item"],
                ["a command with an underscore",
                 '{"actions": [{"name": "M_1", "text": "x"}]}',
                 'actions[0] is called "M_1", which is not an action name'],
                ["a command name that is not one",
                 '{"actions": [{"name": "a b", "text": "x"}]}',
                 'actions[0] is called "a b", which is not an action name'],
            ]) {
                write("Main.form", form);
                const res = run(dir);
                eq(`a form with ${what} is an error`, res.ExitCode, 1);
                check(`...saying ${said}`, res.Output.includes(said), res.Output);
            }

            write("Main.form", '{"children":[' +
                                '{"type":"Panel","children":['.repeat(128) +
                                '{"type":"Panel"}' + ']}'.repeat(129));
            const tooDeep = run(dir);
            eq("a tree past the depth limit is an error", tooDeep.ExitCode, 1);
            check("...naming the limit",
                  tooDeep.Output.includes("nests deeper than 128"), tooDeep.Output);

            /*
             * **`--components` answers for the components it names, and for
             * nothing an object inherits.** The map is a parsed JSON object,
             * and `map[type]` gave a node typed `constructor` a function: the
             * check threw on it, reported one false error for the file and
             * lost its real finding -- the `Clik` below.
             */
            write("project.btp", JSON.stringify({
                name: "smoke-check", id: "io.github.getbintana.test.SmokeCheck",
                startup: "Main", sources: ["Main.js"],
            }));
            write("Main.js",
                "class Main extends Form {\n" +
                "    Thing_Click() {}\n" +
                "    Other_Clik() {}\n" +
                "}\n" +
                "class Stepper extends Component {}\n");
            write("Main.form", JSON.stringify({
                format: "bintana-form/1", class: "Main",
                children: [
                    { type: "constructor", name: "Thing", properties: {} },
                    { type: "Stepper",     name: "Other", properties: {} },
                ],
            }));
            const comps = Path.Join(dir, "components.json");
            for (const [what, map] of [
                ["a component's events", { Stepper: ["Change", "Click"] }],
                ["an entry that is not a list beside it",
                 { Stepper: ["Change", "Click"], constructor: "Click" }],
            ]) {
                File.Save(comps, JSON.stringify(map));
                const res = run("--components", comps, dir);
                eq(`with ${what}, a type named like Object's own is one error, and the pass goes on`,
                   res.ExitCode, 1);
                check("...which is that nothing makes one",
                      res.Output.includes("constructor is not a control"), res.Output);
                check("...and the file's real finding is still said",
                      res.Output.includes("Stepper does not raise Clik"), res.Output);
            }
            File.Delete(comps);

            /* A clean project says nothing at all. */
            write("project.btp", JSON.stringify({
                name: "smoke-check", id: "io.github.getbintana.test.SmokeCheck",
                main: "Go", sources: ["Go.js"],
            }));
            write("Go.js", "function Go() {}\n");
            File.Delete(Path.Join(dir, "Main.form"));
            File.Delete(Path.Join(dir, "Main.js"));
            File.Delete(Path.Join(dir, "Stray.js"));
            const clean = run(dir);
            eq("a clean project ends 0", clean.ExitCode, 0);
            eq("and prints nothing", clean.Output.trim(), "");

            eq("no project is a usage error", run().ExitCode, 2);
        } finally {
            Directory.DeleteTree(dir);
        }
    }

    /* --- a run made to look another way ------------------------------------
     *
     * `--form`, `--theme`, `--text-scale` and `--rtl` are options of the run,
     * so the child is a real windowed project run under each, printing what it
     * sees -- which form opened, whether its ink says dark, how wide a sentence
     * comes out, which way a box lays out -- and quitting. The display is this
     * suite's own virtual one, which the child inherits.
     */
    testLook() {
        const dir = Path.Join(Environment.TempDirectory,
                              `bta-smoke-look-${Environment.ProcessId}`);
        Directory.Make(dir);
        File.Save(Path.Join(dir, "project.btp"),
                  JSON.stringify({ name: "smoke-look", startup: "First",
                                   singleInstance: true, id: "io.github.getbintana.test.SmokeLook",
                                   sources: ["Look.js"] }));
        File.Save(Path.Join(dir, "Look.js"),
            "class First extends Form { Form_Open() { Console.WriteLine('opened First'); Application.Quit(); } }\n" +
            "class Second extends Form {\n" +
            "  Form_Open() {\n" +
            "    this.Arrangement = 'Horizontal'; this.Resize(300, 60);\n" +
            "    this.A = new Label(); this.A.Text = 'Measure me please'; this.Add(this.A);\n" +
            "    this.B = new Label(); this.B.Text = 'B'; this.Add(this.B);\n" +
            "    Timer.After(300, () => {\n" +
            "      Console.WriteLine(`opened Second dark=${this.Dark} wide=${this.A.Bounds().Width}` +\n" +
            "            ` rtl=${this.B.Bounds().X < this.A.Bounds().X}`);\n" +
            "      Application.Quit(); });\n" +
            "  }\n" +
            "}\n");

        const run = (...opts) => {
            const res = Exec.Wait([Application.Executable, ...opts, dir], { Timeout: 15000 });
            const m = new Regex(/opened (\w+)(?: dark=(\w+) wide=(\d+) rtl=(\w+))?/).Match(res.Output);
            return m ? { form: m.Group(1), dark: m.Group(2), wide: Number(m.Group(3)), rtl: m.Group(4), code: res.ExitCode }
                     : { form: "", code: res.ExitCode, out: res.Output };
        };

        try {
            eq("with no option the startup form opens", run().form, "First");

            const plain = run("--form", "Second");
            eq("--form opens the one it names, single-instance or not", plain.form, "Second");
            eq("...in the desktop's own variant here", plain.dark, "false");
            eq("...laid out left to right", plain.rtl, "false");

            eq("--theme dark is the dark variant, as the ink says",
               run("--form", "Second", "--theme", "dark").dark, "true");

            const big = run("--form", "Second", "--text-scale", "2");
            check("--text-scale 2 makes a sentence about twice as wide",
                  big.wide > plain.wide * 1.8 && big.wide < plain.wide * 2.2,
                  `${plain.wide} then ${big.wide}`);

            eq("--rtl lays a box out the other way",
               run("--form", "Second", "--rtl").rtl, "true");

            eq("a theme that is not dark or light is refused",
               run("--theme", "blue").code, 2);
            eq("and a scale out of reason", run("--text-scale", "9").code, 2);
            eq("and a form with no name", run("--form").code, 2);
        } finally {
            Directory.DeleteTree(dir);
        }
    }

    /* --- a console program's exit status --------------------------------- */
    /*
     * **A traceback used to leave the status at 0**, and 0 is what a runner, a
     * build step and CI read as *it worked*: the error of a `Timer` callback
     * stopped at "Bintana error:", one line above an exit a script took for
     * success. The children are real console projects -- the thing being
     * asserted is another process's status, which no assertion inside this one
     * could see.
     */
    testConsoleExit() {
        const dir = Path.Join(Environment.TempDirectory,
                              `bta-smoke-exit-${Environment.ProcessId}`);

        Directory.Make(dir);
        File.Save(Path.Join(dir, "project.btp"),
                  JSON.stringify({ name: "smoke-exit", id: "io.github.getbintana.test.SmokeExit",
                                   main: "Main", version: "1.0",
                                   sources: ["Main.js"] }));

        try {
            const cases = [
                ["an error nobody caught fails the run",
                 "function Main(){ Timer.After(10, () => nope()); }", 1],
                ["Application.Quit outranks it",
                 "function Main(){ Timer.After(10, () => nope());" +
                 "               Timer.After(40, () => Application.Quit(7)); }", 7],
                ["and a program with nothing to report ends 0",
                 "function Main(){ Console.WriteLine(\"ok\"); }", 0],
            ];

            for (const [name, body, want] of cases) {
                File.Save(Path.Join(dir, "Main.js"), body);

                const res = Exec.Wait([Application.Executable, dir],
                                      { Timeout: 10000 });
                eq(name, res.ExitCode, want);
            }

            /* **A project that runs has an id**, and with none the host
             * refuses it as a usage error before any of it is loaded. */
            File.Save(Path.Join(dir, "project.btp"),
                      JSON.stringify({ name: "smoke-exit", main: "Main", version: "1.0",
                                       sources: ["Main.js"] }));
            const noId = Exec.Wait([Application.Executable, dir], { Timeout: 10000 });
            eq("a project with no id is refused", noId.ExitCode, 2);
            check("...saying what it lacks", noId.Output.includes('declares no "id"'),
                  noId.Output);
            check("...and never runs",
                  !noId.Output.split("\n").some((l) => l.trim() === "ok"), noId.Output);
        } finally {
            Directory.DeleteTree(dir);
        }
    }

    /*
     * **Quitting ends a task blocked in native code, and its child.**  The
     * teardown set the flag that reaches JavaScript between two opcodes, and
     * raised neither of the job's signals: a `Run` blocked in `Exec.Wait` --
     * handed its token or not -- waited out the two-second grace and was cast
     * adrift, its `sleep` still running after the program had gone.
     */
    testTaskTeardown() {
        if (Environment.OS.toLowerCase().includes("windows")) {
            Console.WriteLine("testTaskTeardown: skipped on Windows (sleep, pgrep and pkill are Unix)");
            return;
        }

        const dir = Path.Join(Environment.TempDirectory,
                              `bta-smoke-teardown-${Environment.ProcessId}`);
        const mark = `29.${Environment.ProcessId % 1000}`;

        Directory.Make(dir);
        File.Save(Path.Join(dir, "project.btp"),
                  JSON.stringify({ name: "smoke-teardown", id: "io.github.getbintana.test.SmokeTeardown",
                                   main: "Main", version: "1.0",
                                   sources: ["Sleeper.js", "Main.js"] }));
        File.Save(Path.Join(dir, "Sleeper.js"),
            "class Sleeper extends Task {\n" +
            "    Run(m) {\n" +
            `        if (m.token) Exec.Wait(["sleep", "${mark}1"], { Timeout: 0 }, this.Cancellable);\n` +
            `        else Exec.Wait(["sleep", "${mark}2"], { Timeout: 0 });\n` +
            "    }\n" +
            "}\n");
        File.Save(Path.Join(dir, "Main.js"),
            "function Main() {\n" +
            "    for (const token of [true, false]) {\n" +
            "        const t = new Sleeper();\n" +
            "        t.Done = t.Error = () => {};\n" +
            "        t.Start({ token });\n" +
            "    }\n" +
            "    Timer.After(500, () => Application.Quit(0));\n" +
            "}\n");

        try {
            const from = Date.now();
            const res  = Exec.Wait([Application.Executable, dir], { Timeout: 20000 });
            const took = Date.now() - from;

            eq("a program quitting with tasks blocked in Exec.Wait ends 0", res.ExitCode, 0);
            check("...without waiting out the teardown's grace", took < 1900, String(took));
            const left = Exec.Wait(["pgrep", "-f", `sleep ${mark}`]);
            eq("...and leaves no child running, token or not", left.Output.trim(), "");
        } finally {
            Exec.Wait(["pkill", "-f", `sleep ${mark}`]);
            Directory.DeleteTree(dir);
        }
    }
}
