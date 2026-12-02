"use strict";

/*
 * The globals a console program is written with, asked the same way under
 * `bintana` and `bintana-gui`; `tests/headless.sh` diffs the two outputs.
 * Nothing here quits by hand: the run ends when the server, the request and
 * the task have nothing left to answer, which is the core's loop being
 * asked whether anything is still owed.
 */
const dir = Path.Join(Environment.TempDirectory,
                      `bta-globals-${Random.Uuid()}`);

function language() {
    Console.WriteLine(`types: ${[Http, Database, Task, Zip, Gzip, Random, Cipher, Socket,
                     Keyring, Lock, Cancellable, Profile, Message, Desktop]
                    .map((g) => typeof g).join(" ")}`);
    Console.WriteLine(`hatches: Object.keys ${typeof Object.keys}, eval ${typeof eval}`);
    const logged = [];
    Logger.Handler = (level, text) => { logged.push(`${level}:${text}`); return true; };
    Logger.Debug("below the floor");
    Logger.Info("at the floor");
    Logger.Handler = null;
    Console.WriteLine(`Logger: ${Logger.Level} ${Logger.Target} [${logged.join(" ")}]`);
    try {
        setTimeout(() => 0, 1);
    } catch (e) {
        Console.WriteLine(`setTimeout: ${e.message}`);
    }
    try {
        File.Load(Path.Join(dir, "missing"));
    } catch (e) {
        Console.WriteLine(`File.Load: ${e.message.replace(dir, "<dir>")}`);
    }
    Console.WriteLine(`Application: ${Application.Id} ${typeof Runtime.Replacements()}`);
    for (const [what, call] of [["Quit", () => Application.Quit("fail")],
                                ["LineOf", () => Text.LineOf("a\nb", "two")]]) {
        try {
            call();
            Console.WriteLine(`${what} took a word for a number`);
        } catch (e) {
            Console.WriteLine(`${what}: ${e.name}: ${e.message}`);
        }
    }
    Console.WriteLine(`LineOf: ${Text.LineOf("a\nb", 2)}`);
    /* The sheets a document lays out on: one table in both hosts, where the
     * core had none and lib/report kept a copy. */
    Console.WriteLine(`Papers: ${JSON.stringify(Printer.Papers)}`);
    /* `Source.Check` reads the line and column off the stack it builds, and a
     * program that set `Error.prepareStackTrace` must not change them: the
     * graphical host guarded it and the core's copy did not. */
    Error.prepareStackTrace = () => "a stack of the program's own";
    const broken = Source.Check("let ok = 1;\nlet = ;");
    Error.prepareStackTrace = undefined;
    Console.WriteLine(`CheckSource: ${broken.Line}:${broken.Column}`);
    try {
        Object.prototype.leak = 1;
        Console.WriteLine("Object.prototype took a new name");
    } catch (e) {
        Console.WriteLine(`Object.prototype is closed: ${e.name}`);
    }
}

function data() {
    Console.WriteLine(`Random.Bytes: ${Random.Bytes(16).Length}`);

    const text = "a line that repeats. ".repeat(50);
    const packed = Gzip.Compress(new Bytes(text));
    Console.WriteLine(`Gzip: ${packed.Length < text.length}, ${Gzip.Decompress(packed).ToText() === text}`);

    Directory.Make(dir);
    const path = Path.Join(dir, "two.zip");
    Zip.Create(path).Add("a.txt", "first").Add("b.txt", "second").Finish();
    const zip = Zip.Open(path);
    Console.WriteLine(`Zip: ${zip.Read("b.txt").ToText()}`);
    zip.Close();

    const db = Database.Sqlite(":memory:");
    db.Execute("create table t (n integer)");
    db.Execute("insert into t values (41)");
    Console.WriteLine(`Sqlite: ${db.Query("select n + 1 as m from t")[0].m}`);
    db.Close();

    let held = false;
    Lock.Hold("globals", () => { held = true; });
    Console.WriteLine(`Lock: ${held}`);
    Message.Info("a message from {0}", "main");
}

function later() {
    const srv = Http.Server({ Host: "local", Port: 0 });
    srv.Request = (req) => req.Answer(200, `got ${req.Method}`);
    srv.Start();
    Http.Get(`${srv.Url}ping`, { Timeout: 5000 }, (r) => {
        Console.WriteLine(`Http: ${r.Status} ${r.Body.ToText()}`);
        srv.Stop();
        /* After the answer, so the two lines come in one order: the task's
         * thread would otherwise race the request. */
        const t = new Square();
        t.Done  = (v) => {
            Console.WriteLine(`Task: ${v.square} [${v.args}]`);
            Console.WriteLine(`Task globals: ${v.names}`);
            Console.WriteLine(`Task Keyring: ${v.keyring}`);
            Console.WriteLine(`Task Desktop: ${v.desktop}`);
            Console.WriteLine(`Task Network: ${v.network}`);
        };
        t.Error = (err) => Console.WriteLine(`Task failed: ${err}`);
        t.Start(12);
    });
}

function Main() {
    try {
        language();
        data();
        later();
    } finally {
        Timer.After(0, () => Directory.DeleteTree(dir));
    }
}
