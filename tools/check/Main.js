/*
 * `bintana check <project>`: the IDE's project pass from a shell.
 *
 * A console project, like `tests/api` and `tools/llms`: no display, no window,
 * and the runtime loads it only when the subcommand runs. The check itself is
 * `lib/check`, so what answers here is the same code an application can use --
 * and nothing about it is loaded by a run that never asks.
 *
 *   bintana check <project>            text, one line per finding
 *   bintana check --json <project>     one JSON line per finding, and one Done
 *   bintana check --strict <project>   warnings fail the run too
 *   bintana check --components <file>  the IDE's component events, as JSON
 *   bintana check --fix <project>      apply the unambiguous Label.For repairs
 *
 * The exit code is what a CI reads: 1 for an error, or for a warning under
 * `--strict`; 0 otherwise, and 2 when the command itself could not start.
 */
"use strict";

function usage() {
    Console.WriteLine("usage: bintana check [--json] [--strict] [--components <file>] [--fix] <project-dir>");
}

function main() {
    let json = false, strict = false, fix = false, target = null, components = null;
    let bad = null;
    const args = Application.Arguments;

    for (let i = 0; i < args.length; i++) {
        const arg = args[i];

        if (arg === "--json")       json = true;
        else if (arg === "--strict") strict = true;
        else if (arg === "--fix")    fix = true;
        else if (arg === "--components") {
            const path = args[++i];
            if (!path) bad = "--components needs a file";
            else       components = path;
        } else if (arg === "-h" || arg === "--help") {
            usage();
            Application.Quit(0);
            return;
        } else if (arg.startsWith("-")) bad = arg;
        else if (target) bad = arg;
        else target = arg;
    }

    if (bad || !target) {
        if (bad) Console.WriteLine(`bintana check: unexpected '${bad}'`);
        usage();
        Application.Quit(2);
        return;
    }

    const root = Path.Absolute(target);
    if (!File.IsDir(root)) {
        Console.WriteLine(`bintana check: '${target}' is not a directory`);
        Application.Quit(2);
        return;
    }

    const files = new ProjectFiles(root);
    files.scan();

    const sources = files.sources();
    /* Read once: `Names.ambiguous` asks who owns a name for every file it
     * walks, and `Owners.of` reads and parses every source. Rebuilding it per
     * file was O(files²) -- 12.6 s against this repository's own `ide/`, 3.2 s
     * with the map made once. */
    const owners  = Owners.of(sources);

    /*
     * The IDE runs this check as a child, and a component of the project is a
     * class this process cannot build. The events it declares come from the
     * IDE's `Classes.componentEventsMap()` in a file beside the command; a
     * shell without one says nothing about a component's events, which is the
     * refusal it has always made.
     */
    let componentEvents = null;
    if (components) {
        try {
            const map = File.LoadJson(Path.Absolute(components));
            /* `Dictionary.Has`, never `map[type]`: a parsed object answers
             * for what every object inherits, and a node typed `constructor`
             * got a function back -- `events.includes` threw, and the file's
             * check became one false error with its real findings gone.  A
             * value that is not a list is a malformed entry: nothing is said. */
            componentEvents = (type) =>
                Dictionary.Has(map, type) && Array.isArray(map[type]) ? map[type] : null;
        } catch (e) {
            Console.WriteLine(`bintana check: cannot read --components: ${e.message}`);
            Application.Quit(2);
            return;
        }
    }

    /* What the program answers by name, for the unresolved-name check: the
     * project's own files, a `sources` entry that lives outside it (a test
     * project that runs the IDE's own files lists `../../ide/...`), and every
     * library it `uses` -- read once, like the owners. A library that is not
     * installed is skipped: the runtime says so, with every path it tried. */
    const program = sources.slice();
    let   manifest = {};
    const manifestPath = File.Exists(Path.Join(root, "project.btp"))
                             ? Path.Join(root, "project.btp")
                             : Path.Join(root, "project.json");
    try { manifest = File.LoadJson(manifestPath) || {}; }
    catch (e) { manifest = {}; }
    const readAll = (paths) => {
        for (const path of paths) {
            if (program.some((s) => Path.Absolute(Path.Join(root, s.path)) === path)) continue;
            try { program.push({ path, text: File.Load(path) }); }
            catch (e) { /* unreadable: the manifest check says so */ }
        }
    };
    if (Array.isArray(manifest.sources))
        readAll(manifest.sources
            .filter((s) => typeof s === "string" && Path.IsExtension(s, "js"))
            .map((s) => Path.Absolute(Path.Join(root, s)))
            .filter((p) => !Path.Within(p, root) && File.Exists(p)));
    /* The libraries a run loads, a library's own `uses` included -- the
     * runtime's walk, not a second one here. This read only the project's
     * own list, so `uses: ["report"]` and a `ChartDocument` (from `charts`,
     * which `report` names) was "not declared" for a program that runs. A
     * library that is not installed makes the walk throw; that is the
     * manifest check's finding, and the check then reads what does resolve. */
    let libraries;
    try {
        libraries = Runtime.Uses(root);
    } catch (e) {
        libraries = (Array.isArray(manifest.uses) ? manifest.uses : [])
            .map((lib) => typeof lib === "string" ? Runtime.LibraryPath(lib, root) : "")
            .filter((dir) => dir);
    }
    /* The libraries' own files, kept apart as well: what they export is a
     * name a script of the project may not declare (`Names.libraryClash`). */
    const fromLibraries = [];
    for (const dir of libraries) {
        const active = Directory.Files(dir, { Pattern: "*.js", Recursive: true })
            .filter((path) => ProjectFiles.isActive(path, dir));
        readAll(active);
        for (const path of active) {
            try { fromLibraries.push({ path, text: File.Load(path) }); }
            catch (e) { /* unreadable: the manifest check says so */ }
        }
    }
    const answers = Owners.answers(program);
    const libraryOwners = Owners.of(fromLibraries);

    const keys    = Names.declaredKeys(program.map((s) => s.text));

    /* Whether that is every class the program has: not when a library it names
     * is missing, nor when one has a native half, which publishes names no
     * source here shows. */
    const native  = (dir) => ["so", "dll", "dylib"].some((ext) =>
        File.Exists(Path.Join(dir, `${Path.Name(dir)}.${ext}`)));
    const missing = (dir) => {
        let uses;
        try { uses = File.LoadJson(Path.Join(dir, "project.btp")).uses; } catch (e) { return false; }
        return Array.isArray(uses) && uses.some((lib) => {
            if (typeof lib !== "string") return true;
            const name = lib.endsWith("?") ? lib.slice(0, -1) : lib;
            return !Runtime.LibraryPath(name, root);
        });
    };
    const complete = !libraries.some(native) && ![root, ...libraries].some(missing);
    let   classes  = null;

    const names   = new Names({
        owners: () => owners,
        answers: () => answers,
        libraryOwners: () => libraryOwners,
        complete: () => complete,
        declaredClasses: () => classes ||
            (classes = Names.declaredClasses(program.map((s) => s.text))),
        componentEvents,
        componentKeys: (type, property) => keys.get(`${type}.${property}`) || null,
    });

    /* The `.form` a class with none of its own is built from. Worked out the
     * first time a class extends one of the program's: most projects have none. */
    let heritage = null;
    const heritageFor = (rel) => {
        const own = sources.find((s) => s.path === rel);
        if (!own) return null;

        const name = Path.Stem(ProjectFiles.logicalPath(rel));
        let   up;
        try { up = Heritage.supers(Source.Symbols(own.text)).find((c) => c.Name === name); }
        catch (e) { return null; }
        if (!up || !Heritage.mayInherit(up.Super)) return null;

        heritage = heritage || new Heritage(
            program.map((s) => ({ text: s.text, path: Path.IsAbsolute(s.path)
                ? s.path : Path.Absolute(Path.Join(root, s.path)) })),
            [root, ...libraries].flatMap((dir) =>
                Directory.Files(Path.Absolute(dir), { Pattern: "*.form", Recursive: true })));
        return heritage;
    };
    const whole = (rel) => Path.Absolute(Path.Join(root, rel));
    const builtFrom = (rel) => {
        const h = heritageFor(rel);
        return h ? h.formOf(whole(rel)) || null : null;
    };
    const above = (rel) => {
        const h = heritageFor(rel);
        return h ? h.above(whole(rel)) : [];
    };

    const host = {
        project: root,
        classes: { files: files.activeFiles(),
                   formOf: (rel) => files.formOf(rel), builtFrom, above },
        names,
        problems: { report() {}, clear() {} },
    };
    const check = new Check(host);
    let   found = check.run();
    let   fixed = 0;

    if (fix) {
        for (const f of found) {
            if (!f.fix || !f.file) continue;
            try {
                if (check.applyFix(f)) fixed++;
            } catch (e) {
                Console.WriteLine(`bintana check: could not fix ${f.file}: ${e.message}`);
            }
        }
        if (fixed) found = check.run();
    }

    if (fix) {
        if (json)
            Console.WriteLine(JSON.stringify({ Event: "Fixed", Count: fixed }));
        else
            Console.WriteLine(`fixed ${fixed} accessibility row${fixed === 1 ? "" : "s"}`);
    }

    /* Worst first, then by place, and the same order in both spellings.
     * **By code point, not by `Locale.Compare`**: this output is compared
     * byte for byte by CI and by `tests/headless.sh`, and a collation is the
     * machine's -- `es_AR` ignores punctuation and `C` does not, so
     * `Items is [1,2]` and `Items is "one, two"` came out in either order
     * and the fixture was red on the runner only. The IDE's panel, read by a
     * person, keeps the person's collation. */
    const rank = { Error: 0, Warning: 1, Info: 2 };
    const ordinal = (a, b) => a < b ? -1 : a > b ? 1 : 0;
    found.sort((a, b) => (rank[a.kind] - rank[b.kind]) ||
                         ordinal(a.file, b.file) ||
                         (a.line - b.line) ||
                         ordinal(a.text, b.text));

    let errors = 0, warnings = 0, infos = 0;

    for (const f of found) {
        if (f.kind === "Error") errors++;
        else if (f.kind === "Warning") warnings++;
        else infos++;

        if (json) {
            const row = {
                Event: "Finding",
                Kind:  f.kind,
                File:  f.file,
                Line:  f.line || 0,
                Text:  f.text,
            };
            if (f.fix) row.Fix = f.fix;
            Console.WriteLine(JSON.stringify(row));
        } else {
            Console.WriteLine(`${f.file}:${f.line || 0}: ${String(f.kind).toLowerCase()}: ${f.text}`);
        }
    }

    if (json)
        Console.WriteLine(JSON.stringify({ Event: "Done", Errors: errors, Warnings: warnings,
                               Infos: infos, Strict: strict }));

    Application.Quit(errors || (strict && warnings) ? 1 : 0);
}
