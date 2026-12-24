/*
 * Other programs, run from a window -- and this one, put in the desktop's
 * menu.
 *
 * ## Three ways to run a program, and when each is right
 *
 *   Exec.Run(argv, options, onLine, onExit)
 *       The ordinary one. The child runs on its own, each line it prints
 *       arrives as it is printed, and `onExit(code)` comes once both pipes
 *       are drained -- so the last line is already in when it does. Into a
 *       read-only `TextEditor`, whose `Append` writes at the end and scrolls
 *       there, that is a log pane: what a build, a backup or `df` wants.
 *       `Stop()` ends the child **and its own children** (the whole process
 *       group), which is the difference between stopping a script and
 *       orphaning what it started.
 *   Terminal.Run(argv)
 *       A real pty, for a program a person types into or that draws with
 *       colour and cursor movement -- `top`, a shell, an editor. Its `Exit`
 *       event carries the status. A pty is paid for only where it buys that.
 *   Exec.Wait(argv)
 *       Blocks until the answer is in. It freezes the window while it waits,
 *       so it is for programs that answer in milliseconds: here, the line
 *       about this machine at the top of the log.
 *
 * **No shell, anywhere.** A command is an array -- the program, then each
 * argument -- so nothing is split on spaces or expanded behind your back. The
 * box splits what is typed on whitespace and nothing more: `echo $HOME` prints
 * `$HOME`. A command that needs a shell asks for one: `sh -c "…"`.
 *
 * A ready-made command whose program is not on this machine is marked so
 * (`Application.HasCommand`) rather than failing when it is run.
 *
 * ## In the menu
 *
 * *In the applications menu* writes a `.desktop` file with `Desktop.Entries`
 * -- for this user, no root and no package -- whose command starts this very
 * project with this very runtime (`Desktop.Entries.ExecLine` quotes it the
 * format's way, which is three rules deep). Unticking removes it.
 *
 *   bintana examples/launcher
 *   bintana examples/launcher --selftest
 */
"use strict";

/* Ready-made commands. `terminal: true` runs on a pty. */
const TASKS = [
    { name: "Disk space", argv: ["df", "-h"] },
    { name: "Who am I", argv: ["id"] },
    { name: "Count to five", argv: ["sh", "-c", "for i in 1 2 3 4 5; do echo $i; sleep 1; done"] },
    { name: "Errors too", argv: ["sh", "-c", "echo to stdout; echo to stderr >&2; exit 3"] },
    { name: "Processes", argv: ["top"], terminal: true },
    { name: "A shell", argv: [Environment.Get("SHELL") || "sh"], terminal: true },
];

/* An array as a person reads it: a word with a space in it, in quotes. */
function shown(argv) {
    return argv.map((a) => (new Regex(/\s/).IsMatch(a) ? `"${a}"` : a)).join(" ");
}

class LauncherForm extends Form {

    Form_Open() {
        this.job  = null;
        this.test = Application.Arguments.includes("--selftest");
        if (this.test) this.Remember = false;

        LstTasks.Items = TASKS.map((t) => Application.HasCommand(t.argv[0])
            ? t.name : Locale.Text("{0} (not on this machine)", t.name));

        if (!Widget.Available("Terminal")) ChkTerminal.Enabled = false;

        /* One answer now, from a program that gives it at once. */
        try {
            const r = Exec.Wait(["uname", "-srm"]);
            if (r.ExitCode === 0) TxtOut.Append(`# ${r.Output.trim()}\n`);
        } catch (e) {
            /* No uname here (Windows): nothing to say, and nothing wrong. */
        }

        this.menuShown();
        if (this.test) Timer.After(0, () => this.selfTest());
    }

    /* A child left running when the window goes would outlive it. */
    Form_Close() {
        if (this.job && this.job.Running) this.job.Stop();
        if (Term.Running) Term.Stop();
        return false;
    }

    /* --- choosing ---------------------------------------------------------- */

    LstTasks_Select() {
        const task = TASKS[LstTasks.Index];
        if (!task) return;
        TxtCommand.Text = shown(task.argv);
        ChkTerminal.Active = !!task.terminal && Widget.Available("Terminal");
        this.chosen = task;
    }

    LstTasks_Activate() { this.BtnRun_Click(); }

    /* The command as an array. A ready-made one is taken as it was written;
     * a typed one is split on whitespace, with "quoted words" kept whole --
     * and that is all: no variables, no globs, no pipes. */
    argv() {
        if (this.chosen && TxtCommand.Text === shown(this.chosen.argv)) return this.chosen.argv;
        const out = [];
        let word = null, quoted = false;
        for (const ch of TxtCommand.Text) {
            if (ch === "\"") { quoted = !quoted; word = word || ""; continue; }
            if (!quoted && new Regex(/\s/).IsMatch(ch)) {
                if (word !== null) out.push(word);
                word = null;
                continue;
            }
            word = (word || "") + ch;
        }
        if (word !== null) out.push(word);
        return out;
    }

    /* --- running ----------------------------------------------------------- */

    BtnRun_Click() {
        const argv = this.argv();
        if (!argv.length) return;
        if (!Application.HasCommand(argv[0])) {
            LblStatus.Text = Locale.Text("{0} is not on this machine.", argv[0]);
            return;
        }
        if (ChkTerminal.Active) this.inTerminal(argv);
        else this.inLog(argv);
    }

    BtnStop_Click() {
        if (this.job && this.job.Running) this.job.Stop();
        else if (Term.Running) Term.Stop();
    }

    inLog(argv) {
        if (this.job && this.job.Running) return;
        Pages.Current = 0;
        TxtOut.Append(`\n$ ${shown(argv)}\n`);
        this.clock = new Stopwatch().Start();
        this.running(true, argv[0]);

        /* `Stderr: "separate"` hands each line its stream, so an error can be
         * marked as one; merged (the default) keeps the order exactly. */
        this.job = Exec.Run(argv, { Stderr: "separate" },
            (line, stream) => TxtOut.Append(stream === "err" ? `! ${line}\n` : `${line}\n`),
            (code) => this.ended(code));
    }

    inTerminal(argv) {
        if (Term.Running) return;
        Pages.Current = 1;
        Term.Clear();
        Term.Feed(`$ ${shown(argv)}\r\n`);
        this.clock = new Stopwatch().Start();
        this.running(true, argv[0]);
        Term.Run(argv);
        Term.SetFocus();
    }

    Term_Exit(code) { this.ended(code); }

    ended(code) {
        const took = Locale.Number(this.clock.Elapsed / 1000, 1);
        this.running(false);
        LblStatus.Text = code === 0
            ? Locale.Text("Done in {0} s.", took)
            : code === -1 ? Locale.Text("Stopped after {0} s.", took)
            : Locale.Text("Ended with status {0} after {1} s.", code, took);
        if (this.onEnded) this.onEnded(code);
    }

    running(on, what) {
        BtnRun.Enabled = !on;
        BtnStop.Enabled = on;
        if (on) LblStatus.Text = Locale.Text("Running {0}...", what);
    }

    /* --- the menu entry ---------------------------------------------------- */

    menuShown() {
        this.showingMenu = true;
        ChkMenu.Active = Desktop.Entries.Installed().includes(Application.Id);
        this.showingMenu = false;
    }

    ChkMenu_Click() {
        if (this.showingMenu || this.test) return;
        if (ChkMenu.Active) {
            const path = Desktop.Entries.Install(Application.Id, this.entry());
            LblStatus.Text = Locale.Text("In the menu: {0}", path);
        } else {
            Desktop.Entries.Uninstall(Application.Id);
            LblStatus.Text = Locale.Text("Taken out of the menu.");
        }
    }

    /* What the menu shows, and the command it runs: this runtime, this
     * project's folder. */
    entry() {
        return {
            "Desktop Entry": {
                Type: "Application",
                Name: "Bintana Launcher",
                Comment: "Run other programs from a window",
                Exec: Desktop.Entries.ExecLine([Application.Executable, Application.Directory]),
                Icon: "utilities-terminal",
                Categories: "Development;Utility;",
            },
        };
    }

    /* --- --selftest -------------------------------------------------------- */

    /*
     * Each road once: a command into the log, line by line, with its stderr
     * marked and its status; a command on the terminal and its exit; an answer
     * from Exec.Wait; and the menu entry written -- to a temporary file with
     * `Write`, never to this user's menu.
     */
    selfTest() {
        Application.OnError = (message) => {
            Logger.Error(`launcher: ${message}`);
            Application.Quit(1);
        };
        const wrong = [];
        const check = (what, ok) => { if (!ok) wrong.push(what); };
        const finish = () => {
            Console.WriteLine(wrong.length ? `launcher: wrong: ${wrong.join("; ")}` : "launcher: ok");
            Application.Quit(wrong.length ? 1 : 0);
        };

        const sorted = Exec.Wait(["sort"], { Input: "b\na\n" });
        check("Exec.Wait answers at once", sorted.ExitCode === 0 && sorted.Output === "a\nb\n");

        const file = Path.Join(Environment.TempDirectory,
                               `launcher-selftest-${Environment.ProcessId}.desktop`);
        Desktop.Entries.Write(file, this.entry());
        /* The folder's name and not its path: the format writes a backslash twice. */
        const text = File.Load(file);
        check("the entry names this runtime and this project",
              text.includes("Type=Application") && text.includes(Path.Name(Application.Directory)));
        File.Delete(file);

        LstTasks.Index = TASKS.findIndex((t) => t.name === "Errors too");
        check("a ready-made command fills the box", TxtCommand.Text.startsWith("sh -c"));
        this.onEnded = (code) => {
            check("its status arrives", code === 3);
            check("its lines, stderr marked", TxtOut.Text.includes("to stdout\n") &&
                                              TxtOut.Text.includes("! to stderr\n"));
            check("and the status line says so", LblStatus.Text.includes("3"));
            check("typed words split on spaces, quotes kept whole",
                  JSON.stringify((() => { this.chosen = null; TxtCommand.Text = 'echo "a b" c'; return this.argv(); })())
                  === '["echo","a b","c"]');

            if (!Widget.Available("Terminal")) { finish(); return; }
            this.onEnded = (status) => {
                check("the terminal's child ends with its status", status === 0);
                check("and what it printed is on the terminal", Term.Text.includes("from the pty"));
                finish();
            };
            this.chosen = null;
            TxtCommand.Text = 'sh -c "echo from the pty"';
            ChkTerminal.Active = true;
            this.BtnRun_Click();
        };
        this.BtnRun_Click();
    }
}
