/*
 * The test runner, in the language it tests.
 *
 *   ./tests/run.sh                all of them
 *   ./tests/run.sh widgets        only that project
 *   ./tests/run.sh ide menus      only that one, stopping after its `menus` phase
 *   ./tests/run.sh ide list       what phases it has
 *
 * `tests/run.sh` is ten lines of shell that check there is a binary and hand it
 * this project; everything the old script did is here.  The shell that is left
 * is the part that has to work when the runtime does not -- a runner written in
 * Bintana cannot be what tells you that Bintana will not build.
 *
 * **This is a console project** (`"main"` in project.btp): it opens no window
 * and needs no display, which is what lets it be the one that *decides* whether
 * the suite needs a virtual one.  The projects it runs are ordinary Bintana
 * applications and do need a display; finding them one is the job.
 */
"use strict";

/* <repo>/tests/runner -> <repo>.  Asked of the project and not of the working
 * directory: the answer is the same wherever it was started from. */
const ROOT  = Path.Parent(Path.Parent(Application.Directory));
const TESTS = Path.Join(ROOT, "tests");

/*
 * The binary under test is **the one running this**.
 *
 * `tests/run.sh` resolves `BINTANA=<path>` and executes it, so by the time this runs
 * the choice has already been made and `Application.Executable` is what was chosen.
 * The old script carried the path around and passed it down; there is nothing to
 * carry.
 */
const BINTANA = Application.Executable;

/*
 * The graphical host beside it. This runner is a console project, so it runs
 * in the core `bintana`; each test project is a `startup` one, and the core
 * execs `bintana-gui` for it. `BINTANA_GUI` names the host when a build keeps
 * it somewhere else, the same variable the core itself honours.
 */
const BINTANA_GUI = Environment.Get("BINTANA_GUI") ||
                    Path.Join(Path.Parent(BINTANA),
                              Environment.OS === "Windows" ? "bintana-gui.exe"
                                                           : "bintana-gui");

/*
 * GTK's portal and D-Bus chatter, and Mesa's complaint about a virtual display
 * having no GPU.  Neither says anything about the runtime.
 *
 * Applied to every line, which is coarser than it looks like it should be:
 * `Exec` can keep the two streams apart (`Stderr: "separate"`), and filtering
 * only stderr would mean a project's own `Console.WriteLine` could never be eaten by a
 * filter aimed at the toolkit.  **It would not work here.** `xvfb-run` runs its
 * command as `"$@" 2>&1` -- it merges the two itself, before we ever see them --
 * so under the virtual display, which is the ordinary case, there is only one
 * stream to separate and every line arrives as `out`. Splitting would filter
 * nothing and look like it was filtering.
 *
 * **Anchored, and that is not tidiness.** It used to match anywhere in the line,
 * which quietly ate a test's own failure report: `tests/ide` says what a check
 * saw by quoting the log view, the log view had `libEGL warning` in it, and so
 * two red lines never reached the terminal -- the summary said `2 failed` with
 * nothing above it saying which. A filter aimed at the toolkit must not be able
 * to swallow what a project says *about* the toolkit.
 *
 * The prefix is GLib's own `(name:pid): ` stamp, which these lines carry when
 * they come from a running program and do not when they come from Mesa.
 */
const NOISE = new Regex(/^(?:\([^)]*\): )?(?:Gdk-WARNING|Gtk-WARNING|libEGL warning)/);

/*
 * The guard against a hang, which is a real failure mode here: an uncaught throw
 * in `Form_Open` aborts before `Application.Quit` and the project would sit there
 * forever.
 *
 * It has to stay well clear of how long a project legitimately takes -- `tests/ide`
 * drives the whole IDE, twice that under a sanitizer, which is what `TIMEOUT` is
 * for (`tests/asan.sh` raises it).  A guard set just above the real time turns a
 * slow machine into a red suite, and that is worse than waiting.
 *
 * **Six hundred, because `tests/ide` measures 4m45 here** -- and the comment above
 * this line said *3m30* when the guard was 300, which is the second time the
 * suite has grown into its own guard. It did trip once: a passing run reported
 * `timed out after 300s` and the next run of the same code passed in 285. A
 * guard fifteen seconds from the real time is not a guard, it is a coin toss.
 *
 * The suite grows into it over many changes rather than in one: everything up to
 * and including the `help` phase is 25 seconds, so what takes the time is the
 * second half -- the phases that open and reopen projects. **That is measured
 * and it is one project's doing**: `ide` is 285 seconds of a 300-second suite,
 * against 8.8 for `widgets` and about 3 each for the other three. Running the
 * projects in parallel would buy nothing; whatever is to be won is inside this
 * one. Worth a look one day; a guard that a passing run trips is worth nothing
 * today.
 *
 * **And every run now says what each project cost** (`== widgets passed in
 * 9.0s`), so this paragraph is history and the next measurement of the guard is
 * read off a run rather than remembered from here.
 *
 * **Twelve hundred, the third time**: `ide` passed in 624 s alone and a full run
 * reported `timed out after 600s`, exactly the coin toss above -- while the next
 * full run took 409, so one machine's real time moves by half. Twice the slow
 * end, so the next growth is read off a run long before it trips.
 */
const TIMEOUT = Number(Environment.Get("TIMEOUT")) || 1200;

/*
 * The grace between the guard's two signals, handed to `Exec` as `KillAfter`.
 *
 * `xvfb-run` is a shell script that takes its X server down when asked, which is
 * worth waiting five seconds for; killing it outright leaves the server orphaned
 * to init.  This used to be two `Timer`s and a flag in a closure here -- the
 * runtime does the guard now, and answers `TimedOut` on the handle, which is the
 * part that could not be written out here at all.
 */
const GRACE = 5000;

/*
 * Where the projects' `Desktop` goes, which must not be the user's own.
 *
 * `Desktop.Entries` writes menu entries into `$XDG_DATA_HOME/applications` and
 * `Desktop.Shortcut` into `%APPDATA%`'s Start Menu, and the IDE test installs
 * one for real -- so without this a suite run would put a `bta-test-ide` entry
 * in the developer's menu, every run, and the icon would outlive the test that
 * made it.  A scratch data home per run, named after the pid like the projects'
 * own directories, keeps the desktop out of it; `APPDATA` covers the Windows
 * shortcut and is inert on Linux.
 *
 * It is set for the children and not here: the runner is a console project and
 * never touches an entry.  `Application.ConfigDirectory` is deliberately **not**
 * moved -- that is the project's own settings directory, and the tests have
 * always written there.
 */
const DATA_HOME = Path.Join(Environment.TempDirectory,
                            `bta-suite-${Environment.ProcessId}`, "data");

/*
 * `BINTANA_PROFILE=<dir>` profiles every project the run starts, one capture
 * per project.
 *
 * An environment variable and not an argument, because the runner **builds**
 * each child's command line: `./tests/run.sh --profile x` would hand the flag
 * to the runner, which is not the program being measured.  The variable is
 * read here and becomes `--profile <dir>/<project>.syscap` in the argv below.
 *
 * One file per project and not one for the suite: a capture is one run, and
 * several processes writing one file would truncate each other's -- the
 * runner's own reason for passing the pid down to the projects, applied to the
 * profiler.  `tests/widgets Profile` is what holds the other end of it.
 */
const PROFILE = Environment.Get("BINTANA_PROFILE") || "";

function Main() {
    const only  = Application.Arguments[0] || "";
    const extra = Application.Arguments[1] || "";

    warnIfStale();

    const projects = chosen(only);
    if (!projects.length) {
        /* A name that matches nothing is a mistake, not an empty pass: a run that
         * tested nothing must not end well. */
        Logger.Error(`no test project matches "${only}" -- try: ${all().join(" ")}`);
        Application.Quit(2);
        return;
    }

    const wrap = display();
    if (!wrap) {
        if (wrap === null)
            Logger.Error("no display and no xvfb-run -- install xorg-x11-server-Xvfb (or xvfb)");
        Application.Quit(2);
        return;
    }

    /* `Directory.Make` creates any missing parent, so the variable can name a
     * directory that is not there yet. */
    if (PROFILE) {
        Directory.Make(PROFILE);
        Console.WriteLine(`== profiling into ${PROFILE}`);
    }

    run(projects, wrap, extra, 0, 0);
}

/*
 * One project, then the next.  Sequentially, and that is not laziness: each one
 * opens windows, and two suites racing for the pointer fail assertions that look
 * like real bugs.
 */
/*
 * **What a project leaves in the temporary folder is a failure.** The
 * projects name their scratch after the pid passed below and promise to
 * remove it (docs/testing.md, "Scratch state"); nothing held them to it, and
 * on 2026-11-30 /tmp held some 230 directories the suite had left, 116 MB
 * with test keys among them -- a sweep that deleted files and kept folders,
 * three tests with directories of their own, two projects with no sweep at
 * all. Anything named `-<pid>` or `-<pid>-...` after a project that passed
 * is named and fails the run. A project that failed is only told: it may have
 * been killed on the way to its sweep, and `tests/ide` keeps the designer's
 * text for an example form that differs.
 */
const SUITE_DIR = Path.Join(Environment.TempDirectory, `bta-suite-${Environment.ProcessId}`);

function leftovers() {
    const mine = new Regex(`-${Environment.ProcessId}(-|$)`);
    try {
        return Directory.List(Environment.TempDirectory)
            .filter((n) => mine.IsMatch(n) && n !== `bta-suite-${Environment.ProcessId}`);
    } catch (e) {
        return [];
    }
}

/* **On GitHub a failure is an annotation too.** A job's log asks for a login
 * even on a public repository, and its annotations do not: a red run used to
 * say "Process completed with exit code 1" to whoever could not sign in.
 *
 * **One for the whole project, not one per line**: GitHub keeps the first ten
 * of a step and drops the rest, and the line that said where a run hung was
 * the eleventh (2026-12-24). A message carries its line ends as `%0A`. */
const ANNOTATED = 100;

function annotate(project, lines) {
    if (Environment.Get("GITHUB_ACTIONS") !== "true") return;
    const said = lines.slice(0, ANNOTATED);
    if (lines.length > ANNOTATED) said.push(`...and ${lines.length - ANNOTATED} more`);
    const text = said.join("\n").replaceAll("%", "%25").replaceAll("\r", "%0D").replaceAll("\n", "%0A");
    Console.WriteLine(`::error title=${project}::${text}`);
}

function run(projects, wrap, extra, i, failed) {
    if (i >= projects.length) {
        try {
            if (File.IsDir(SUITE_DIR)) Directory.DeleteTree(SUITE_DIR);
        } catch (e) {
            Console.WriteLine(`== ${SUITE_DIR} could not be removed: ${e.message}`);
        }
        Application.Quit(failed ? 1 : 0);
        return;
    }

    const name = projects[i];
    Console.WriteLine(`== ${name}`);

    /*
     * **What each project cost is printed with its result**, because the suite
     * is five minutes and one project is almost all of it: `tests/ide` was 285
     * of a 300-second suite the last time anybody measured, and that number
     * cannot be watched by guessing.  `Stopwatch` and not `Date`: this is a
     * duration, and an NTP step mid-run is not a slow test.
     */
    const watch = new Stopwatch().Start();
    /* What an earlier project left is that project's, already named. */
    const before = leftovers();

    const argv = [...wrap.argv, BINTANA,
                  /* `BINTANA_PROFILE`: one capture per project, named after it.
                   * Before `--strict`, because the option and its argument have
                   * to sit together and before the project. */
                  ...(PROFILE ? ["--profile",
                                 Path.Join(PROFILE, `${name}.syscap`)] : []),
                  /* **Every project runs strict.** These are our own, and under
                   * the switch a control refuses a name its class does not have
                   * instead of taking it and doing nothing -- which is the bug
                   * three shipped libraries had, each of them creating a field
                   * the first time it drew and throwing there the moment
                   * anybody turned the mode on. The suite is a run we control,
                   * so it is the run that has it on.
                   * `docs/notes/strict-checks.md`. */
                  "--strict",
                  Path.Join(TESTS, name),
                  /* The pid, which the projects use to name their scratch
                   * directories: two suites at once -- a flake hunt beside an
                   * ordinary run, two CI jobs on one box -- would otherwise fight
                   * over one /tmp directory, and the collisions look exactly like
                   * real failures. */
                  String(Environment.ProcessId)];
    if (extra) argv.push(extra);

    /* What the project said last: with `BTA_TEST_TRACE=1` that is the test it
     * was in, which is what a hang needs to say and its log keeps to itself. */
    let last = "";
    const red = [];
    const job = Exec.Run(argv,
        { Environment: { ...wrap.env, XDG_DATA_HOME: DATA_HOME,
                         APPDATA: DATA_HOME },
          Timeout: TIMEOUT * 1000, KillAfter: GRACE },
        (line) => {
            if (!NOISE.IsMatch(line)) Console.WriteLine(line);
            if (line.trim()) last = line.trim();
            if (line.startsWith("  FAIL")) red.push(line.trim());
        },
        (code) => {
            const secs = (watch.Elapsed / 1000).toFixed(1);
            if (code !== 0) {
                Console.WriteLine(job.TimedOut ? `== ${name} FAILED (timed out after ${TIMEOUT}s)`
                                   : `== ${name} FAILED (exit ${code}, ${secs}s)`);
                annotate(name, [job.TimedOut ? `timed out after ${TIMEOUT}s; it last said: ${last}`
                                             : `exit ${code}; it last said: ${last}`, ...red]);
                failed++;
            } else {
                Console.WriteLine(`== ${name} passed in ${secs}s`);
            }
            const left = leftovers().filter((n) => !before.includes(n));
            if (left.length) {
                const where = Environment.TempDirectory;
                Console.WriteLine(`== ${name} left ${left.length} in ${where}: ${left.join(", ")}`);
                if (code === 0) {
                    Console.WriteLine(`== ${name} FAILED (a project removes its scratch)`);
                    failed++;
                }
            }
            run(projects, wrap, extra, i + 1, failed);
        });
}

/*
 * Which display the projects get, and what to tell them about it.
 *
 * An existing X or Wayland session is used as it is; with none there is
 * `xvfb-run`, which is what lets the suite run over ssh and in CI.  `HEADLESS`
 * set to anything **non-empty** forces the virtual display even when there is a
 * real one -- and `HEADLESS=` (empty) is the way back to the real screen, for
 * the one question that needs a real icon theme.
 *
 * Answers null when there is no display and no xvfb-run, which is the one case
 * with nothing to offer, and false when there is no private bus to put it on.
 */
function display() {
    const forced = (Environment.Get("HEADLESS") || "") !== "";

    if (!forced && Environment.HasDisplay)
        return { argv: [], env: { BINTANA_TEST: "1" } };

    if (!Application.HasCommand("xvfb-run"))
        return null;

    const bus = privateBus();
    if (!bus)
        return false;            /* said already, by privateBus */

    return {
        argv: ["xvfb-run", "-a", "--server-args=-screen 0 1280x1024x24", ...bus],
        /* A GL context is what a virtual display is least likely to have, and
         * the tests do not need one: the cairo renderer draws the same widgets. */
        env: { BINTANA_TEST: "1",
               GDK_BACKEND: "x11",
               GSK_RENDERER: Environment.Get("GSK_RENDERER") || "cairo",
               /* GTK's own settings -- the file chooser's last folder and
                * sort, the colour chooser's custom colours -- went to the
                * developer's dconf, and were read from it: the suite wrote
                * the person's preferences and its dialogs started from
                * them. dconf writes through a service on the bus, which the
                * private bus below does not have, so they failed with a
                * warning instead. In memory, they are the run's alone. */
               GSETTINGS_BACKEND: "memory" },
    };
}

/*
 * **A virtual display is not a private session**, and the projects get a bus
 * of their own as well: what goes before each one's argv, inside `xvfb-run`.
 *
 * The display moved and the D-Bus session did not, and everything a desktop
 * does for a program arrives over that bus -- the portals that draw file
 * choosers and print dialogs, the launcher behind `Desktop.OpenFile`, the
 * notification daemon, the tray's watcher. Each test that could reach one was
 * told to isolate itself, and two forgot: on 2026-12-01 the journal showed
 * GNOME Builder D-Bus-activated by `tests/widgets` at every run and a print
 * portal dialog on the developer's screen (docs/agents/media-desktop.md).
 * "Remember to" is not a mechanism; this is.
 *
 * **An empty bus, not a bare `dbus-run-session`.** The default configuration
 * names the system's service directories, so the private bus *activates the
 * real services* -- the portal, the notification daemon, the settings daemon
 * -- and those draw wherever their own environment says. A `<busconfig>` with
 * no `<servicedir>` owns nothing and starts nothing: a call to a name nobody
 * holds fails at once, and GTK takes its own dialogs, on the virtual display.
 * It is still a bus, so what a project *owns* there works: `singleInstance`'s
 * GApplication, a test's own `dbus-monitor`. And it is what CI always had,
 * which has no desktop at all -- the suite now asserts the same thing on a
 * developer's machine as there.
 *
 * `WAYLAND_DISPLAY` goes too: GTK prefers it when it is set, and only
 * `GDK_BACKEND=x11` stood between a child that dropped that and the real
 * screen. Answers null, with the sentence said, when there is no
 * `dbus-run-session`: falling back to the person's bus would be the thing
 * this exists to stop.
 */
function privateBus() {
    if (!Application.HasCommand("dbus-run-session")) {
        Logger.Error("no dbus-run-session for the projects' private bus -- install dbus-daemon");
        return null;
    }
    const conf = Path.Join(SUITE_DIR, "bus.conf");
    Directory.Make(SUITE_DIR);
    File.Save(conf,
        '<!DOCTYPE busconfig PUBLIC "-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN"\n' +
        ' "http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd">\n' +
        '<busconfig>\n' +
        '  <type>session</type>\n' +
        `  <listen>unix:tmpdir=${Environment.TempDirectory}</listen>\n` +
        '  <auth>EXTERNAL</auth>\n' +
        '  <policy context="default">\n' +
        '    <allow send_destination="*" eavesdrop="true"/>\n' +
        '    <allow eavesdrop="true"/>\n' +
        '    <allow own="*"/>\n' +
        '  </policy>\n' +
        '</busconfig>\n');
    return ["env", "-u", "WAYLAND_DISPLAY",
            "dbus-run-session", `--config-file=${conf}`, "--"];
}

/* Every test project, in the order the directory gives, which is sorted. */
function all() {
    return Directory.List(TESTS).filter(isTestProject);
}

function chosen(only) {
    return all().filter((name) => !only || name.includes(only));
}

/*
 * **The IDE project is a set of symlinks to the IDE's own forms.**  A Windows
 * checkout without Developer Mode stores the link as a text file holding its
 * target; the project then has forms that are not forms and every test in it
 * fails before it starts.  `tests/check.sh` already skips it in that state;
 * the runner says so once and runs the rest, because the other six projects
 * still say what they were built to say.
 */
let ideUsable;

function ideFormsAreReal() {
    if (ideUsable !== undefined)
        return ideUsable;

    const sample = Path.Join(TESTS, "ide", "MainForm.form");
    if (!File.Exists(sample)) {
        ideUsable = false;
        return ideUsable;
    }

    try {
        ideUsable = File.Load(sample).trim().startsWith("{");
    } catch (e) {
        ideUsable = false;
    }
    if (!ideUsable)
        Logger.Warning("tests/ide skipped: its .form files are symlinks stored "
                       + "as text; enable Developer Mode or clone with symlinks");
    return ideUsable;
}

/*
 * A directory with a manifest, and that manifest declaring a form.
 *
 * The second half is what keeps this project from running itself, and it is the
 * rule rather than a name to skip: a project that declares `main` is a tool, and
 * a test that did not go through GTK would prove nothing about a GTK binding
 * anyway.
 */
function isTestProject(name) {
    const manifest = Path.Join(TESTS, name, "project.btp");
    if (!File.Exists(manifest)) return false;

    if (name === "ide" && !ideFormsAreReal())
        return false;

    try {
        return !File.LoadJson(manifest).main;
    } catch (e) {
        /* A manifest that cannot be read is a project that cannot run, and
         * saying so beats skipping it quietly. */
        Logger.Warning(`${name}/project.btp could not be read: ${e.message}`);
        return false;
    }
}

/*
 * A stale binary is worse than no binary: `rad.js` is baked into it, so editing
 * the prelude and running the suite would test the previous one and pass.  Same
 * for any `.c`.
 *
 * It says so rather than rebuilding, because `BINTANA=<path>` may point anywhere --
 * including at a sanitizer build that takes two minutes to link.
 */
function warnIfStale() {
    /* **Both hosts, and the drawing module.** The suite runs in the core and
     * the projects in the graphical host, and `main` projects draw through the
     * module loaded beside them; one can be rebuilt and another left behind,
     * and a stale one is worse than no binary.
     *
     * **They do not compile the same sources, so the comparison is against the
     * newest of them.** `bta_runtime.c` is the graphical host's and the core
     * answers those symbols from `bta_headless.c` (`BTA_HEADLESS_SOURCES` in
     * CMakeLists.txt), so comparing each source with each binary in turn called
     * a touched `bta_runtime.c` stale in the core -- which never builds it --
     * and said "rebuild first" after a rebuild that had nothing left to do.
     * One `cmake --build build` relinks all three: a source older than the
     * newest is one an earlier build of this tree included. */
    const ext = Environment.OS === "Windows" ? "dll" : "so";
    const binaries = [BINTANA, BINTANA_GUI,
        ...["bintana-drawing", "bintana-media", "bintana-gui-media"]
            .map((part) => Path.Join(Path.Parent(BINTANA), `${part}.${ext}`))]
        .filter((path, i, all) => File.Exists(path) && all.indexOf(path) === i);

    /* Everything a binary is made of: the C, the headers, and rad.js, which is
     * the one that does not look like a source. */
    const sources = [Path.Join(ROOT, "CMakeLists.txt")];
    for (const pattern of ["*.c", "*.h", "*.js", "CMakeLists.txt"])
        for (const dir of [Path.Join(ROOT, "runtime"), Path.Join(ROOT, "vendor")])
            sources.push(...Directory.Files(dir, { Pattern: pattern, Recursive: true }));

    let built = null;
    for (const binary of binaries) {
        const info = File.Info(binary);
        if (info && (!built || info.Modified > built.info.Modified))
            built = { path: binary, info };
    }
    if (!built) return;

    const newer = sources.find((path) => {
        const info = File.Info(path);
        return info && info.Modified > built.info.Modified;
    });
    if (newer)
        Logger.Warning(`${newer} is newer than ${built.path} -- rebuild first: cmake --build build`);
}
