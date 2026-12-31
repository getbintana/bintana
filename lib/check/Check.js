/*
 * What is wrong with the project, asked of the whole of it.
 *
 * `Live` reads the file on screen, which is one file. Most of what this
 * language accepts in silence is not about the file on screen at all: a `.form`
 * loses a control because another one has its name, a manifest lists a source
 * that is not there, a `.js` sits on disk that nothing loads. Those are just as
 * wrong in a file nobody has open, and until now nothing looked.
 *
 * **Eleven checks, and every one of them was measured before it was written.** Each
 * is a thing the runtime accepts without a word, found by writing it wrong on
 * purpose and watching what happened:
 *
 *     two controls of one name      the first one is gone -- two nodes in the
 *                                   file, one control on the window. A menu item
 *                                   and a command are bound by name too, so the
 *                                   same is true of them
 *     a control with no name        built, and unreachable: no handler, no
 *                                   `this.<name>`, nothing an agent can
 *                                   address. The IDE names it when it opens
 *                                   the form (`FormFiles.nameUnnamed`)
 *     a control named `Actions`     `this.Actions` answers the *form's* actions,
 *                                   so the control has no name at all. The
 *                                   runtime refuses such a form now -- control,
 *                                   menu item and command alike -- so what is
 *                                   left here is saying so before it is run
 *     a property the class lacks    applied, ignored, never mentioned
 *     a type nothing can make       a ReferenceError before the first window
 *     a part the loader refuses     the same; its own setters answer here
 *     a file that is not UTF-8      the program stops with the byte and no
 *                                   file name; `File.Load` answers U+FFFD, so
 *                                   nothing that reads text can see it
 *     source that does not compile  refused at the first line, whatever the file
 *                                   is, whether or not a `.form` sits beside it
 *     a `.js` nothing reaches      not loaded -- no `sources` entry and no
 *                                   relative `import`; the symptom is a
 *                                   ReferenceError in another file entirely
 *     a `startup`, a `uses` or an `import`   the program stops before its first
 *     with nothing behind it        window, and this pass said it was fine
 *     a key nothing reads           ignored; `"format"` was in one of this
 *                                   repository's own examples
 *     a member or a handler         `Names`, over every pair, not just the
 *                                   one on screen -- and a handler whose
 *                                   control was renamed or deleted
 *     a call to a name taken away   `setTimeout(fn, 100)` runs into a
 *                                   ReferenceError at the next run, and the
 *                                   replacement was nowhere in the project.
 *                                   `Names` asks the runtime's own table
 *     a name two modules export     loaded, and the use throws naming both
 *                                   at run time; `Names.ambiguous` says
 *                                   it where the word is, unless the file
 *                                   imports it
 *     a name nothing declares       `helpr()`, `totl = 3`: compiled, loaded,
 *                                   and a ReferenceError the day that line
 *                                   runs. `Names.unresolved` reads the
 *                                   compiler's free names against what the
 *                                   program and its libraries publish; the
 *                                   first run over this repository found
 *                                   `examples/clients` deleting a client
 *                                   through a `Confirm` its manifest had lost
 *     a member hiding a control's   `Expand(key)` on a component works until
 *                                   a `.form` says `Expand: true` and the
 *                                   method is gone; `Names.shadowing` holds
 *                                   the project's classes to the rule
 *                                   `tests/api.sh` holds the runtime's to
 *
 * The last four are why `Names` exists apart from `Live`: *does this
 * control have this member* has to have one answer, and a second copy of it
 * would be a second answer to drift from the first — and the last three of them
 * ask about no `.form` at all, so they run over a module too.
 *
 * **It runs no compiler and opens no file in a tab.** `File.LoadJson` and
 * `File.Load` are the whole of what it asks for, which is what keeps a pass over
 * a project cheap enough to run when one is opened -- with two exceptions, the
 * syntax pass below and the unresolved names, which ask the compiler for the
 * answers it is uniquely placed to give: whether a file parses, and which names
 * it leaves to somebody else.
 *
 * Prior art: this is *Build → Check* in Delphi and Lazarus, `Project → Compile`
 * in Visual Basic -- the pass that says what is wrong before you press Run. What
 * this language has instead of a compiler is a `.form` that says what every
 * control is, which turns out to be enough for the mistakes that hurt most.
 */
"use strict";

/*
 * The one import shape the parser's symbol report does not name: `import
 * "./x.js"` has no binding, so `Source.Symbols` answers nothing for it.
 * Read from the raw text, where the path is a string on purpose -- `Lex.blank`
 * would take exactly the path away.
 */
const SIDE_EFFECT_IMPORT = new Regex(
    "\\bimport[ \\t]*[\"']([^\"']+)[\"']", { Multiline: true });

/*
 * The digest of one text: `Hash.Sha256` over its bytes in process. It is the
 * C checksum and not `File.Hash`, which opens every file through GIO and cost
 * seconds on the IDE's own project; the same bytes here cost milliseconds.
 */
function digest(text) {
    return Hash.Sha256(new Bytes(text));
}

/* `this.Name`, in a text whose comments and strings are blank. */
const THIS_NAME = new Regex(/\bthis\.([A-Za-z_$][\w$]*)/);

export class Check {

    /** @param {object} host a project, its files and names, and where findings go.
     * `{ project, classes: { files, formOf, builtFrom, above }, names, problems: { report, clear } }`
     * is all this asks of it. The IDE passes itself; `bintana check` passes the
     * console project's own host, so neither has to be the other. */
    constructor(host) {
        this.host = host;

        /* The answer of the last pass, per project. `run()` reports it again
         * when no source or form has changed, which is what makes reopening a
         * project -- including switching A -> B -> A -- instant. The map is
         * small (one list of findings per project opened) and `forget` keeps
         * it: a project being left has nothing to answer for on screen, but
         * its answer is still true when it comes back. */
        this.cache = new Map();
    }

    /* The child's answer, in the cache `run` reads. `CheckJob` has already
     * established that the print still describes the project. */
    remember(print, found) {
        this.cache.set(this.host.project, { print, found });
    }

    /*
     * The project as it is, by content: every `.js`, `.form` and the manifest,
     * path and digest. A listing of sizes and mtimes would be cheaper, and it
     * misses a rewrite that landed in the same millisecond -- exactly what a
     * test does when it saves a fixture and asks again on the next line.
     *
     * The digest is `Hash.Sha256` over the text, in process, and not
     * `File.Hash`: hashing every file through GIO cost three seconds on the
     * IDE's own project, where the same bytes here cost about thirteen
     * milliseconds. The `.js` texts are handed back because `run()` reads them
     * next anyway; a `.form` or the manifest is small and read again where it
     * is parsed.
     */
    /* The files this build loads: a platform variant for another system, and
     * a plain file whose host variant shadows it, are not read here. */
    activeFiles() {
        const files = this.host.classes.files || [];
        return files.filter((file) =>
            ProjectFiles.isActive(file, this.host.project));
    }

    scan() {
        const files = this.activeFiles().slice().sort();
        const texts = new Map();
        const out   = [];

        for (const file of files) {
            const ext = Path.Extension(file).toLowerCase();

            if (file !== "project.btp" && file !== "project.json" &&
                ext !== "js" && ext !== "form")
                continue;

            let text;
            try { text = File.Load(Path.Join(this.host.project, file)); }
            catch (e) { continue; }         /* `code()` skips it too */

            if (ext === "js") texts.set(file, text);
            out.push(`${file}\t${text.length}\t${digest(text)}`);
        }
        return { files, texts, print: out.join("\n") };
    }

    /*
     * Whether the loader will *refuse* this name or merely shadow what it
     * lands on.
     *
     * `Widget.Member` answers what the name is on a bare `Form` -- the class,
     * not a window built to ask -- and the loader refuses two kinds: a
     * **read-only** member (`Actions`, `Menus`, `Controls`, `DefaultButton`,
     * `CancelButton`) and a **method** (`Close`, `Show`, `On`), which is not
     * writable since the runtime seals a control's methods. A settable
     * property is what is left, and the collision is all that can be said.
     */
    refusedByForm(base, name) {
        const kind = Widget.Member(base, name);
        return kind === "ReadOnly" || kind === "Method";
    }

    /* The runtime class a `.form`'s own class is built on: `Form` for a form,
     * `Component` -- and so `Container` -- for a component. The two do not
     * share the names that matter here: `Rows` is a method of `Form` and no
     * member of a component at all, and a component's `Rows` panel binds.
     * Walked through the project's `class X extends Y` declarations, which
     * `Names.classTree` already holds; `Form` is the answer when no class in
     * the chain is one the runtime knows, because that is the common case and
     * the one this rule was written for. */
    formBase(cls) {
        const tree = (this.host.names && this.host.names.classTree) || new Map();
        let at = cls;
        for (let hops = 0; at && hops < 32; hops++) {
            try {
                if (Widget.Members(at)) return at;
            } catch (e) { /* not a class the runtime answers for */ }
            at = tree.get(at);
        }
        return "Form";
    }

    /*
     * The pass. Everything it finds goes in under one source, so running it
     * again replaces what it said last time and nothing else -- the rule every
     * source of the Problems panel keeps.
     */
    run() {
        const host = this.host;
        if (!host.project) return [];

        const scan   = this.scan();
        const print  = scan.print;
        const cached = this.cache.get(host.project);

        if (cached && cached.print === print) {
            host.problems.report("project", cached.found);
            return cached.found;
        }

        const found = [];
        this.a11y = "warning";
        this.uses = [];
        this.listed = null;

        /*
         * The `.js` texts `scan()` just read, before anything asks a question
         * that spans files. Two do: the names a control built in code gives
         * itself (so a handler in one file is not called dead because the
         * control is built in another), and the files an explicit `import`
         * loads (so a manifest with a `sources` list is not told a module it
         * imports is never loaded). `code()` below reads the same text from
         * here rather than from disk a second time.
         */
        this.texts = scan.texts;
        this.files = scan.files;
        if (host.names && host.names.setBuiltNames)
            host.names.setBuiltNames(Names.builtIn([...this.texts.values()]));
        if (host.names && host.names.setAssigned)
            host.names.setAssigned(Names.assignedIn([...this.texts.values()]));
        if (host.names && host.names.setTexts)
            host.names.setTexts([...this.texts.values()]);
        if (host.names && host.names.setClassTree)
            host.names.setClassTree(Names.classTree([...this.texts.values()]));

        this.manifest(found);

        for (const file of scan.files) {
            const ext = Path.Extension(file).toLowerCase();

            /* One unreadable file is a row about that file, not the end of the
             * pass: a malformed `.form` used to throw here and the tool printed
             * a stack trace with nothing about the file that caused it. */
            try {
                if (ext === "form" || ext === "js") this.encoding(file, found);
                if (ext === "form") this.form(file, found);
                if (ext === "js")   this.code(file, found);
            } catch (e) {
                found.push({ kind: "Error", file, line: 0,
                             text: `the check could not read it: ${e.message}` });
            }
        }

        this.texts = null;
        this.files = null;

        /* The print is the one the pass read. A source changed from another
         * process while the pass ran is the next run's business: it reads a
         * different print and the pass runs again. Re-scanning here cost a
         * second copy of every source and a collection, for a case the next
         * open already answers. */
        this.cache.set(host.project, { print, found });

        host.problems.report("project", found);
        return found;
    }

    /* Everything this pass said, taken back: a project being closed has nothing
     * to answer for. */
    forget() {
        this.host.problems.clear("project");
    }

    /*
     * The one repair a machine can make without inventing prose: a caption
     * that sits immediately above a field, and no `For` on either side.
     * `finding.fix` is `{ label, field }`, as `Accessibility.entries` wrote it.
     *
     * **One implementation, two callers**: `bintana check --fix` and the IDE's
     * Problems panel both reach this method, so a repair that works in CI is
     * the repair the panel applies. Answers whether the file changed; the
     * caller runs the pass again.
     */
    applyFix(finding) {
        if (!finding || !finding.fix || !finding.file)
            return false;

        const path  = Path.Join(this.host.project, finding.file);
        /* Read as text it loses the bytes that are not UTF-8, and this writes
         * it back: the caller says why it was left alone. */
        try { File.LoadBytes(path).ToText(); }
        catch (e) { throw new Error("it is not UTF-8, and writing it would lose its accents"); }
        const form  = File.LoadJson(path);
        const label = nodeNamed(form.children, finding.fix.label);

        if (!label) return false;

        label.properties = label.properties || {};
        if (label.properties.For) return false;
        label.properties.For = finding.fix.field;

        File.SaveJson(path, form);
        return true;
    }

    /* --- the bytes ----------------------------------------------------------- */

    /*
     * A file that is not UTF-8. The loader refuses the byte wherever it means
     * something -- a string, a template, a name, all of a `.form` and of the
     * manifest -- and says which byte and not which file. In a comment it is
     * passed over, and so is a whole file in UTF-16 with its mark: those run,
     * and what does not work is the IDE, which will not write them.
     */
    encoding(rel, found) {
        let bytes;
        try { bytes = File.LoadBytes(Path.Join(this.host.project, rel)); }
        catch (e) { return; }
        try { bytes.ToText(); return; }
        catch (e) { /* which byte, below */ }

        const row = (kind, line, column, text) =>
            found.push({ kind, file: rel, line, column, length: column ? 1 : 0, text });
        const runs = "it runs, and the IDE opens it read-only: save it as UTF-8";

        const mark = bytes.Length > 1 ? bytes.At(0) * 256 + bytes.At(1) : 0;
        if (mark === 0xFFFE || mark === 0xFEFF) {
            row("Warning", 0, 0, `the file has a UTF-16 or UTF-32 mark and is not UTF-8; ${runs}`);
            return;
        }

        const { text, bad } = Check.decoded(bytes);
        if (!bad.length) return;

        const comments = Path.IsExtension(rel, "js") ? Lex.comments(text) : [];
        const loud = bad.find((b) => !comments.some((c) => c.Index <= b.at && b.at < c.End));
        const one  = loud || bad[0];
        const line = Text.LineOf(text, one.at);
        const said = `the byte 0x${one.byte.toString(16).toUpperCase()} is not UTF-8`;
        row(loud ? "Error" : "Warning", line, one.at - text.lastIndexOf("\n", one.at - 1),
            loud ? `${said}: the program will not load -- save the file as UTF-8`
                 : `${said}, in a comment; ${runs}`);
    }

    /* The text of bytes that are not all UTF-8, a U+FFFD for each that is not,
     * and where those are: `{ text, bad: [{ at, byte }] }`. */
    static decoded(bytes) {
        const bad = [];
        let   text = "";
        for (let i = 0; i < bytes.Length;) {
            const byte = bytes.At(i);
            const n = byte < 0x80 ? 1 : byte < 0xC0 ? 0 : byte < 0xE0 ? 2 : byte < 0xF0 ? 3 : 4;
            if (n === 1) {
                text += String.fromCharCode(byte);
                i++;
                continue;
            }
            let good = "";
            if (n && i + n <= bytes.Length)
                try { good = bytes.Slice(i, n).ToText(); } catch (e) { /* not one */ }
            if (!good) bad.push({ at: text.length, byte });
            text += good || "\uFFFD";
            i    += good ? n : 1;
        }
        return { text, bad };
    }

    /* --- the manifest -------------------------------------------------------- */

    /*
     * `sources` is a **whitelist** once it is there, which is the half nobody
     * expects: a project with no `sources` loads every `.js` under it, and one
     * with a `sources` loads exactly those -- plus whatever a relative `import`
     * reaches, which is a load the list was never asked about. So adding a file
     * and forgetting the manifest is a file that never loads, and what says so
     * is a `ReferenceError` in whichever other file called it.
     *
     * The keys are `ProjectFile`'s own -- it is a `Record`, so what a
     * manifest may hold is a list this class does not have to keep.
     */
    manifest(found) {
        const rel  = !File.Exists(Path.Join(this.host.project, "project.btp")) &&
                     File.Exists(Path.Join(this.host.project, "project.json"))
                         ? "project.json" : "project.btp";
        const path = Path.Join(this.host.project, rel);
        this.encoding(rel, found);

        let cfg;
        try {
            cfg = File.LoadJson(path);
        } catch (e) {
            found.push({ kind: "Error", file: rel, line: 0, text: e.message });
            return;
        }

        /* How loudly the accessibility rows speak: the manifest's one word for
         * all of them, read here because this is where the manifest is read. */
        this.a11y = Accessibility.level(cfg);

        /* Keys the runtime reads that the record does not model, because they
         * belong to a library and not to an application: `display` marks a
         * library as a window project's -- `true` for a library of controls, or
         * the list its console half skips (`bta_library_needs_display`,
         * `bta_library_display_files`) -- and `worker` is the files a `Task`
         * worker evaluates (`bta_library_worker_sources`). Read as unknown keys
         * they were reported as ones nothing reads, which is the opposite. */
        const runtimeKeys = ["display", "worker"];

        const known = new ProjectFile().PropertyNames().map((n) => n.toLowerCase())
                                       .concat(runtimeKeys);
        for (const key in cfg) {
            if (known.includes(key.toLowerCase())) continue;
            found.push({
                kind: "Warning", file: rel, line: 0,
                text: `"${key}" is not something a project.btp says: nothing reads it`,
            });
        }

        /* `singleInstance` is a window's: a second run brings the first's
         * window forward. A `main` project has none -- `run_console` runs it
         * before the single-instance machinery, in either host -- so there the
         * key does nothing, which is a warning and not a refusal.
         *
         * For a window project, a value that is not a boolean is an error
         * `bta_app_new` refuses to start: `"yes"` read as false would be two
         * windows where one was asked for. */
        if ("singleInstance" in cfg) {
            if (cfg.main)
                found.push({ kind: "Warning", file: rel, line: 0,
                             text: 'singleInstance does nothing for a project with "main": ' +
                                   "there is no window to bring forward" });
            else if (typeof cfg.singleInstance !== "boolean")
                found.push({ kind: "Error", file: rel, line: 0,
                             text: "singleInstance is not true or false, and the project is refused at load" });
        }

        /* **An application has an id**: both hosts refuse to start one
         * without (exit 2), so the pass says it before the run does. The
         * sentence is `ProjectFile.Validate`'s. A library declares neither
         * startup nor main and has none; an id on one is a warning, and
         * `bintana test` runs it under the test host's id. */
        if ((cfg.startup || cfg.main) && !cfg.id)
            found.push({ kind: "Error", file: rel, line: 0,
                         text: "declares no id: every application needs one -- its settings " +
                               "and data are kept under it, and its window, menu entry and " +
                               "package are named after it. Add a reverse-DNS name like " +
                               "io.github.you.App" });
        else if (!cfg.startup && !cfg.main && cfg.id)
            found.push({ kind: "Warning", file: rel, line: 0,
                         text: `a library declares an id ("${cfg.id}"), which only an ` +
                               "application uses -- a library is loaded with \"uses\"; " +
                               "add a startup form or a main function, or remove it" });

        /* ...and one that is an application id: the runtime refuses any other
         * (`g_application_id_is_valid`), and the id names a directory, so a
         * `..` or a `/` in it would be a path out of the user's config. The
         * rule is `ProjectFile.idValid`, the same the dialogs apply. */
        if (cfg.id && !ProjectFile.idValid(String(cfg.id)))
            found.push({ kind: "Error", file: rel, line: 0,
                         text: `"${cfg.id}" is not an application id -- a reverse-DNS ` +
                               "name like io.github.you.App, and the runtime refuses to " +
                               "start the project" });

        this.reaches(cfg, rel, found);
        this.uses   = Array.isArray(cfg.uses) ? cfg.uses.map(String) : [];
        this.listed = Array.isArray(cfg.sources) ? cfg.sources.map(String) : null;

        if (!Array.isArray(cfg.sources)) return;     /* none is "load everything" */

        /*
         * A `sources` list is what the *project* loads, and an explicit
         * `import` is a load too: `import "./Helpers.js"` reads a module the
         * list does not name. The list is still a whitelist for everything
         * else, which is the mistake this warning exists to catch.
         */
        const imported = this.imported();
        const listed   = cfg.sources.map((s) => String(s));
        const files    = this.files || this.activeFiles();

        for (const file of files) {
            if (!Path.IsExtension(file, "js")) continue;
            if (listed.includes(file) ||
                listed.includes(ProjectFiles.logicalPath(file))) continue;
            if (imported.has(file)) continue;
            /* `bintana test`'s, which a run never loads on purpose. */
            if (isTestFile(file)) continue;

            found.push({
                kind: "Warning", file, line: 0,
                text: `sources does not list this file, so it is never loaded`,
            });
        }

        for (const named of listed) {
            /* An absolute path is the file itself, as the runtime reads it
             * (`manifest_path`); joined to the project it named nothing. */
            const path = Path.IsAbsolute(named) ? named : Path.Join(this.host.project, named);
            if (File.Exists(path)) continue;

            /* A logical name is satisfied by its host variant beside it. */
            const variant = ProjectFiles.hostVariant(named);
            if (variant) {
                const vpath = Path.IsAbsolute(variant)
                                  ? variant
                                  : Path.Join(this.host.project, variant);
                if (File.Exists(vpath)) continue;
            }

            found.push({
                kind: "Error", file: rel, line: 0,
                text: `sources names ${named}, which is not there`,
            });
        }
    }

    /*
     * What the manifest names and the run needs before anything else: a library
     * that is there to load, and the class or function the program starts at.
     * Without them it stops with an error and no window, and a check that said
     * nothing was the only thing a person with no IDE had asked.
     */
    reaches(cfg, rel, found) {
        const error = (text) => found.push({ kind: "Error", file: rel, line: 0, text });

        let missing = false;
        for (const lib of Array.isArray(cfg.uses) ? cfg.uses : []) {
            /* `name?` is one the project works without. */
            if (typeof lib !== "string" || !lib || lib.endsWith("?")) continue;
            if (Runtime.LibraryPath(lib, this.host.project)) continue;
            missing = true;
            error(`uses names ${lib}, and no library of that name is installed ` +
                  "or in the project's lib/");
        }

        /* A name a missing library would have brought is that one's finding. */
        const host    = this.host.names && this.host.names.host;
        const answers = host && host.answers ? host.answers() : null;
        if (missing || !answers) return;

        for (const [key, word] of [["startup", "class"], ["main", "function"]]) {
            const name = cfg[key];
            if (typeof name !== "string" || !name) continue;
            const dotted = Names.dotted(name);
            if (dotted) {
                error(`${key}: ${dotted}`);
                continue;
            }
            const rivals = this.host.names.rivals(name);
            if (rivals) {
                error(`${key} is ${name}, exported by ${rivals}, and the name alone cannot say ` +
                      "which: give one of them another name");
                continue;
            }
            if (answers.known.has(name)) continue;

            const at = answers.kept.get(name);
            error(at ? `${key} is ${name}, which ${at[0]} keeps to itself: ` +
                       `write export ${word} ${name}`
                     : `${key} is ${name}, and no file of the project declares it`);
        }
    }

    /*
     * Every `import` of a file that is not there, at its line: the runtime
     * refuses to load the file that says it. A bare name is a library's, and
     * has to be in `uses` -- without its `?`, unless it is an `import optional`: a
     * file that imports the library the ordinary way does not load where it is
     * not installed, and a file in `sources` takes the whole program with it.
     */
    imports(text, rel, syms, found) {
        const said = new Set();
        const ask  = (from, line, optional) => {
            if (!from || said.has(`${from} ${optional}`)) return;
            said.add(`${from} ${optional}`);
            if (optional) {
                const why = this.optional(from);
                if (why) found.push({ kind: "Error", file: rel, line, text: why });
                return;
            }
            if (from[0] !== "." && from[0] !== "/") {
                const wrong = this.library(from, rel);
                if (wrong) found.push({ ...wrong, file: rel, line });
                return;
            }
            if (!(from.startsWith("./") || from.startsWith("../"))) return;

            const named = Path.Absolute(Path.Join(this.host.project, Path.Parent(rel), from));
            const tag   = ProjectFiles.platformOf(named);
            if (tag && !ProjectFiles.isActive(named)) {
                found.push({ kind: "Error", file: rel, line,
                             text: `import of "${from}", which is ${tag}'s file and not this ` +
                                   `platform's: import the name with no platform in it` });
                return;
            }
            const path = ProjectFiles.hostFile(named);
            if (path !== named &&
                path === Path.Absolute(Path.Join(this.host.project, rel))) {
                found.push({ kind: "Error", file: rel, line,
                             text: `import of "${from}", which is this file: that name is this ` +
                                   `platform's file, and what the two share goes in a file of ` +
                                   `another name` });
                return;
            }
            if (File.Exists(path) && !File.IsDir(path)) return;
            const near = File.Exists(`${path}.js`) ? ` -- did you mean "${from}.js"?` : "";
            found.push({ kind: "Error", file: rel, line,
                         text: `import of "${from}", and there is no such file${near}` });
        };

        for (const s of syms) if (s.Kind === "Import") ask(s.From, s.Line, s.Optional);

        const code = Lex.blank(text);
        for (const m of SIDE_EFFECT_IMPORT.Matches(text))
            if (code.startsWith("import", m.Index))      /* not one in a comment */
                ask(m.Group(1), Text.LineOf(text, m.Index), false);
    }

    /* Why the runtime refuses an `import optional` of that, or "". */
    optional(name) {
        if (name[0] === "." || name[0] === "/")
            return `import optional is for a library that may not be installed, and "${name}" is a file`;
        if ((this.uses || []).includes(`${name}?`)) return "";
        return `import optional of ${name}, which uses does not mark optional: write it ` +
               `"${name}?" there, or import it without the word`;
    }

    /* What is wrong with importing that library, or `null`. */
    library(name, rel) {
        const uses = this.uses || [];
        if (uses.includes(name)) return null;      /* missing is `reaches`' to say */

        if (uses.includes(`${name}?`)) {
            const listed = this.listed;
            if (listed && !listed.includes(rel) && !listed.includes(ProjectFiles.logicalPath(rel)) &&
                !this.imported().has(rel)) return null;
            return { kind: "Warning",
                     text: `imports ${name}, which uses marks optional: where it is not ` +
                           `installed this file does not load, and neither does the program ` +
                           `-- import optional { … } leaves the names undefined there` };
        }

        /* One a library of the project's brings answers too. */
        let loaded;
        try { loaded = Runtime.Uses(this.host.project); } catch (e) { return null; }
        if (loaded.some((dir) => Path.Name(dir) === name)) return null;
        return { kind: "Error",
                 text: `imports ${name}, and no library of that name is in uses: ` +
                       `add it there, or write a file as a path ("./${name}.js")` };
    }

    /*
     * The project's own files that a relative `import` loads, in the spelling
     * `sources` uses. A bare specifier names a library, and a path that leaves
     * the project is not one of its files; both are left alone. The binding
     * forms come from the runtime's parser -- `Source.Symbols` -- because
     * `import` has more than one spelling; the side-effect form
     * (`import "./x.js"`) has no binding for the parser to report, so it is the
     * one shape read from the raw text, where the path is a string on purpose.
     */
    imported() {
        const out = new Set();
        if (!this.texts) return out;

        const add = (file, from) => {
            if (!from || !from.startsWith(".")) return;

            const target = Path.Relative(
                Path.Absolute(Path.Join(this.host.project,
                                        Path.Parent(file), from)),
                this.host.project).replaceAll("\\", "/");

            if (target && target !== ".." && !target.startsWith("../"))
                out.add(ProjectFiles.hostFile(target, this.host.project));
        };

        for (const [file, text] of this.texts) {
            /* `import "./x.js"` binds nothing, so the parser has no symbol to
             * report; it is still a load. */
            for (const m of SIDE_EFFECT_IMPORT.Matches(text))
                add(file, m.Group(1));

            let syms;
            try { syms = Source.Symbols(text); } catch (e) { continue; }

            for (const s of syms)
                if (s.Kind === "Import" && !s.Optional) add(file, s.From);
        }
        return out;
    }

    /* --- one .form ----------------------------------------------------------- */

    /*
     * The shape of a `.form`, against the loader's rules
     * (`runtime/src/bta_form.c`): object at the root, an object for
     * `properties`, lists for `children`, `menus` and `actions`, a `type` on
     * every control, and a depth a person could still read. `null` and an
     * absent key are the same "not written", which is how the serialiser
     * leaves a form with no menus.
     *
     * **Everything is reported, and nothing throws.** A row is file-level
     * (`line: 0`) because JSON in this language has no line to point at; the
     * message names the path through the tree instead. `true` means the
     * loader would build what is there, and the callers below may walk it.
     */
    formShape(root, rel, found) {
        const MAX_DEPTH = 128;        /* BTA_FORM_MAX_DEPTH in bta_form.c */
        const bad = (text) => found.push({ kind: "Error", file: rel, line: 0, text });
        const object = (v) => v !== null && typeof v === "object" && !Array.isArray(v);
        const ident = (v) => typeof v === "string" &&
                             new Regex(/^[A-Za-z_$][A-Za-z0-9_$]*$/).IsMatch(v);
        /* GLib's action name, not a JavaScript identifier: `form.<name>` is
         * what a menu item or a command becomes, and `_` is refused there
         * while `-` and `.` are allowed. */
        const actionName = (v) => typeof v === "string" &&
                                  new Regex(/^[A-Za-z0-9.-]+$/).IsMatch(v);
        let ok = true;

        if (!object(root)) {
            bad(`a .form is a JSON object`);
            return false;
        }

        const properties = (v, where) => {
            if (v === undefined || v === null) return true;
            if (!object(v)) {
                bad(`${where ? where + ": " : ""}"properties" is not an object`);
                ok = false;
                return false;
            }
            return true;
        };

        const list = (v, where, key) => {
            if (v === undefined || v === null) return true;
            if (!Array.isArray(v)) {
                bad(`${where ? where + ": " : ""}"${key}" is not a list`);
                ok = false;
                return false;
            }
            return true;
        };

        /* A path is useful for the first few levels and unreadable at five
         * hundred: a deep error says the depth instead of spelling out every
         * index above it. */
        const beneath = (where, i, depth) =>
            depth > 4 ? `a control at depth ${depth}`
                      : `${where ? where + "." : ""}children[${i}]`;

        const control = (node, where, depth) => {
            if (depth > MAX_DEPTH) {
                bad(`the tree nests deeper than ${MAX_DEPTH}`);
                ok = false;
                return;
            }
            if (!object(node)) {
                bad(`${where} is not a control`);
                ok = false;
                return;
            }
            if (typeof node.type !== "string" || !node.type) {
                bad(`${where} has no "type"`);
                ok = false;
                return;
            }
            if (node.name !== undefined && node.name !== null && !ident(node.name)) {
                bad(`${where} is called ` +
                    `${JSON.stringify(node.name)}, which is not a name`);
                ok = false;
            }
            properties(node.properties, where);

            /* The menu a control shows from its own press is a property, not a
             * block of the form, and `Names.tableOf` walks it: a `null` in it
             * threw there even though the form itself was otherwise fine. */
            const popup = object(node.properties) ? node.properties.Menu : undefined;
            if (popup !== undefined && popup !== null) {
                if (Array.isArray(popup)) {
                    for (let i = 0; i < popup.length; i++)
                        menu(popup[i], `${where}.properties.Menu[${i}]`, 2);
                } else if (object(popup)) {
                    menu(popup, `${where}.properties.Menu`, 2);
                } else {
                    bad(`${where}: "Menu" is not a menu`);
                    ok = false;
                }
            }

            if (list(node.children, where, "children"))
                for (let i = 0; i < (node.children || []).length; i++)
                    control(node.children[i], beneath(where, i, depth + 1), depth + 1);
        };

        const menu = (node, where, depth) => {
            if (depth > MAX_DEPTH) {
                bad(`the tree nests deeper than ${MAX_DEPTH}`);
                ok = false;
                return;
            }
            if (!object(node)) {
                bad(`${where} is not a menu item`);
                ok = false;
                return;
            }
            if (node.name !== undefined && node.name !== null &&
                !actionName(node.name)) {
                bad(`${where} is called ${JSON.stringify(node.name)}, ` +
                    `which is not an action name`);
                ok = false;
            }
            if (list(node.children, where, "children"))
                for (let i = 0; i < (node.children || []).length; i++)
                    menu(node.children[i], beneath(where, i, depth + 1), depth + 1);
        };

        properties(root.properties, "");

        if (list(root.children, "", "children"))
            for (let i = 0; i < (root.children || []).length; i++)
                control(root.children[i], `children[${i}]`, 1);

        /* The parts, which the loader refuses in the same words. */
        if (list(root.components, "", "components"))
            for (let i = 0; i < (root.components || []).length; i++) {
                const node = root.components[i], where = `components[${i}]`;
                if (!object(node)) {
                    bad(`${where} is not a component`);
                    ok = false;
                } else if (typeof node.type !== "string" || !node.type) {
                    bad(`${where} has no "type"`);
                    ok = false;
                } else if (!ident(node.name)) {
                    bad(node.name === undefined || node.name === null || node.name === ""
                        ? `${where}, a ${node.type}, has no name: the form will not load`
                        : `${where} is called ${JSON.stringify(node.name)}, which is not a name`);
                    ok = false;
                } else if (!properties(node.properties, where)) {
                    ok = false;
                }
            }

        if (list(root.menus, "", "menus"))
            for (let i = 0; i < (root.menus || []).length; i++)
                menu(root.menus[i], `menus[${i}]`, 1);

        const command = (node, where, depth) => {
            if (depth > MAX_DEPTH) {
                bad(`the tree nests deeper than ${MAX_DEPTH}`);
                ok = false;
                return;
            }
            if (!object(node)) {
                bad(`${where} is not a command`);
                ok = false;
                return;
            }
            if (typeof node.name !== "string" || !node.name) {
                bad(`${where} has no "name"`);
                ok = false;
            } else if (!actionName(node.name)) {
                bad(`${where} is called ${JSON.stringify(node.name)}, ` +
                    `which is not an action name`);
                ok = false;
            }
            if (list(node.children, where, "children"))
                for (let i = 0; i < (node.children || []).length; i++)
                    command(node.children[i], `${where}.children[${i}]`, depth + 1);
        };

        if (list(root.actions, "", "actions"))
            for (let i = 0; i < (root.actions || []).length; i++)
                command(root.actions[i], `actions[${i}]`, 1);

        return ok;
    }

    /*
     * Three things a form file can say that the loader takes without a word.
     *
     * The collision one is the subtlest and the measurement is worth keeping:
     * a control named `Close` **wins** -- `this.Close` is the label, and the
     * method is what is lost -- while a control named `Actions` **loses**, since
     * that one is a getter with no setter and the assignment goes nowhere. The
     * same mistake resolves two different ways depending on what it lands on,
     * and neither way says anything. So the test is `Widget.Member` against the
     * class, which answers for both -- and is the `in` this used to run on a
     * bare `Form` made to ask.
     */
    form(rel, found) {
        let root;
        try {
            root = File.LoadJson(Path.Join(this.host.project, rel));
        } catch (e) {
            found.push({ kind: "Error", file: rel, line: 0, text: e.message });
            return;
        }

        /*
         * A file a person edited is a claim until the shape is proven. The
         * walkers below assume an object root, lists of object nodes, and a
         * `type` on each; a truncated save (`null`), a `children` left as an
         * object, or a `null` in a list used to make this pass **throw** -- the
         * tool printed a stack trace, the IDE's panel showed nothing, and the
         * one file the person needed to hear about was the one that stopped the
         * pass. `formShape` reports the same rules the loader enforces, so the
         * two refuse the same file.
         */
        if (!this.formShape(root, rel, found))
            return;

        /*
         * The names come from `Names`, which walks all three blocks a
         * `.form` binds by name -- `children`, `menus` and `actions`. This
         * class had a walk of its own that read `children` alone, so a menu
         * item called `Close` was a collision nothing looked for.
         */
        const seen = {};
        /* A part is refused under any name the form already has, a settable
         * property's and another part's included. */
        const parts = new Set((root.components || []).map((node) => node.name));
        /* The compiler pairs a class with its form by this name, and one with a
         * dot pairs with none: every bare name of the form would be undefined. */
        const dotted = Names.dotted(typeof root.class === "string" ? root.class : "");
        if (dotted) found.push({ kind: "Error", file: rel, line: 0, text: `class: ${dotted}` });

        const base = this.formBase(root.class);
        const what = base === "Form" ? "form" : "component";
        for (const node of this.host.names.tableOf(root)) {
            if (seen[node.name])
                found.push({
                    kind: "Error", file: rel, line: 0,
                    text: parts.has(node.name)
                        ? `two controls are called ${node.name}: the form will not load`
                        : `two controls are called ${node.name}: only the ` +
                          `last one is built`,
                });
            seen[node.name] = true;

            if (Widget.Member(base, node.name) !== "") {
                /*
                 * Two different futures, and the reader does different things
                 * about them -- so they are two different rows. A **read-only**
                 * member (`Actions`, `Menus`, `Controls`, `DefaultButton`,
                 * `CancelButton`) or a method (`Close`, `Show`) makes the
                 * bind fail, and all three loaders refuse the form now: the
                 * program will not start. A settable property is shadowed,
                 * the form runs, and this is the only thing that will ever
                 * say so.
                 *
                 * **The class is the `.form`'s own**, resolved to the runtime
                 * class it is built on: a component's chain reaches `Component`
                 * and not `Form`, which is why a `Rows` panel in a component is
                 * no collision at all -- and was reported as one, as an error,
                 * for this repository's own `lib/propertygrid`.
                 */
                const refused = parts.has(node.name) || this.refusedByForm(base, node.name);
                const member  = Widget.Member(base, node.name) === "Method" ? "method"
                              : this.refusedByForm(base, node.name) ? "read-only member" : "member";

                found.push({
                    kind: refused ? "Error" : "Warning", file: rel, line: 0,
                    text: refused
                        ? `${node.name} is also a ${member} ` +
                          `of ${base}: the ${what} will not load`
                        : `${node.name} is also a member of ${base}: one of ` +
                          `the two is unreachable under that name`,
                });
            }
        }

        /* A control that takes a name the program or the runtime publishes:
         * the loader refuses the `.form`, and this says it before a run does. */
        for (const problem of this.host.names.formReserved(root, rel))
            found.push(problem);

        /*
         * The properties, which is a walk of `children` and only of `children`:
         * what a menu item or a command declares is `text`, `icon`, `shortcut`
         * -- keys of the file, in lower case, and not properties of a class.
         */
        const walk = (nodes, at) => {
            (nodes || []).forEach((node, i) => {
                /* A warning: it runs, and a person may have meant it -- but
                 * the name is how anything finds a control, and the IDE gives
                 * it one the moment the form is opened there. Where it is is
                 * said as `formShape` says it, since there is no name to. */
                if (node.type && !(typeof node.name === "string" && node.name))
                    found.push({
                        kind: "Warning", file: rel, line: 0,
                        text: `${at}[${i}], a ${node.type}, has no name: nothing can reach it ` +
                              `-- no handler, no this.<name> -- and the IDE names it ` +
                              `${String(node.type).split(".").pop()}<n> when it opens the form`,
                    });
                const stranger = this.host.names.notAControl(node.type);
                if (stranger)
                    found.push({ kind: "Error", file: rel, line: 0,
                                 text: `${stranger} (${node.name || "unnamed"})` });

                if (node.properties && node.type && !stranger)
                    for (const key in node.properties) {
                        /* The class the value is held to: the control's, or for
                         * a component the runtime's it is built on. */
                        const owner = this.host.names.propertyOwner(node.type, key);
                        if (owner !== "") {
                            const wrong = FormValues.notAnOption(owner || node.type, key, node.properties[key]) ||
                                          FormValues.notOfType(owner || node.type, key, node.properties[key]) ||
                                          FormValues.unknownKey(node.type, key, node.properties[key],
                                                                this.host.names.keysOf(node.type, key));
                            if (wrong)
                                found.push({ kind: "Error", file: rel, line: 0,
                                             text: `${wrong} (${node.name || "unnamed"})` });
                        } else {
                            /* A property the runtime renamed (`ColumnSpan`)
                             * says its new name, as the run would. */
                            const use = this.renamedTo(node.type, key);
                            found.push({
                                kind: "Warning", file: rel, line: 0,
                                text: use
                                    ? `${node.type}.${key} was renamed: write ${use.split(".").pop()} ` +
                                      `(${node.name || "unnamed"})`
                                    : `${node.type} has no ${key}: the value is ` +
                                      `read and does nothing (${node.name || "unnamed"})`,
                            });
                        }
                    }

                walk(node.children, `${at}[${i}].children`);
            });
        };
        walk(root.children, "children");

        /* What the form keeps that is not a control. */
        for (const node of root.components || []) {
            const said = FormPart.Types().includes(node.type)
                ? FormValues.ofPart(node.type, node.properties)
                : [`${node.type} is not a component a form can hold ` +
                   `(${FormPart.Types().join(", ")}): the form will not load`];
            for (const text of said)
                found.push({ kind: "Error", file: rel, line: 0, text: `${text} (${node.name})` });
        }

        for (const said of FormValues.unknownInBlocks(root))
            found.push({ kind: "Error", file: rel, line: 0, text: said });

        /* The form's own properties, against the runtime class it is built on:
         * a `Cursor` or an `HAlign` of the window is as enumerated as a
         * control's. */
        if (root.properties && typeof root.properties === "object")
            for (const key in root.properties) {
                const wrong = FormValues.notAnOption(base, key, root.properties[key]) ||
                              FormValues.notOfType(base, key, root.properties[key]);
                if (wrong)
                    found.push({ kind: "Error", file: rel, line: 0,
                                 text: `${wrong} (the ${what})` });
                else if (this.host.names.propertyOwner(root.class, key) === "")
                    found.push({ kind: "Warning", file: rel, line: 0,
                                 text: `${root.class} has no ${key}: the value is read and ` +
                                       `does nothing (the ${what})` });
            }

        /* What a screen reader cannot name, at the severity the project chose --
         * and nothing at all when it chose `off`. */
        const kind = Accessibility.kind(this.a11y);
        if (kind)
            for (const entry of Accessibility.entries(root)) {
                const row = { kind, file: rel, line: 0, text: entry.text };
                if (entry.fix) row.fix = entry.fix;
                found.push(row);
            }
    }

    /*
     * What a property the runtime renamed is called now, from its row in
     * `Runtime.Replacements` -- keyed by the class that declared it
     * (`Widget.ColumnSpan`): the node's own class, or `Widget`, which every
     * control in a `.form` is. `""` for a key no row names.
     */
    renamedTo(type, key) {
        if (!this.renamedRows) this.renamedRows = Runtime.Replacements();
        for (const owner of [type, "Widget"]) {
            const use = this.renamedRows[`${owner}.${key}`];
            if (use) return use;
        }
        return "";
    }

    /* --- one .js ------------------------------------------------------------- */

    /*
     * Two questions about a source file, and only one of them needs a `.form`.
     *
     * **The syntax check is the one that used to be missing, and it was missing
     * for the reason the second one is skipped.** `Live` checks the file on
     * screen and the save-time check in `TabSet` checks the tab in front of
     * you, so a module -- a `.js` with no `.form` beside it, which is most of
     * them -- was read by nobody at any point. The answer came from the run
     * instead, as a `ReferenceError` in whichever *other* file called it, and
     * `Source.Check` was sitting right there with a line and a column
     * in it. There is nothing a `.form` can add to that question and the check
     * asks none, which is why it does not have one.
     *
     * The cost is a compile per file, and it was measured rather than guessed:
     * 610 us a file over this repository's own 63 `.js` and 1.07 MB of ide/,
     * 39 ms for the whole set, three rounds agreeing to within 4%. It is
     * proportional to the bytes and not to the number of files, so a project of
     * four hundred small modules costs less than one large form. It runs once,
     * when a project opens, and again on demand from Project -> Check.
     */
    /*
     * The class and the names a `.form` puts in a method's scope: its class and
     * every name `Names.tableOf` reads. What `Source.Check` gets for a form's
     * own file.
     */
    formScope(root, rel) {
        const names = this.host.names.tableOf(root).map((node) => node.name)
                          .filter((name) => typeof name === "string");
        return {
            Class: typeof root.class === "string" ? root.class : Path.Stem(rel),
            Names: names,
        };
    }

    /*
     * A `.form` of its own replaces the parent's whole, and the parent's methods
     * came along: one that uses a control this form does not have fails when it
     * runs, at a line of the parent, which is right.
     *
     * Left alone: a method the class declares again without calling the parent's,
     * a name something above it answers to or the program assigns or builds, and
     * one the parent asks about first (`if (Total)`, `Total?.Text`).
     */
    lacking(rel, form, text, controls, found) {
        const above = this.host.classes.above(rel);
        if (!above.length) return;

        const members = (source, name) => {
            try {
                return Source.Symbols(source).filter((s) => s.Parent === name &&
                    ["Method", "Getter", "Setter", "Field"].includes(s.Kind));
            } catch (e) { return []; }
        };
        const names    = this.host.names;
        const has      = new Set(controls.map((c) => c.name));
        const replaced = new Set();
        const said     = new Set();
        const below    = (source, name) => {
            for (const m of members(source, name)) {
                has.add(m.Name);
                if (!new Regex(`\\bsuper\\.${Regex.Escape(m.Name)}\\b`).IsMatch(source))
                    replaced.add(m.Name);
            }
        };
        below(text, Path.Stem(ProjectFiles.logicalPath(rel)));
        for (const { Name, Text: source } of above)
            for (const m of members(source, Name)) has.add(m.Name);

        for (const { Name, Path: path, Text: source, Form } of above) {
            let theirs = [];
            try {
                if (Form) theirs = names.tableOf(File.LoadJson(Form)).map((c) => c.name)
                                        .filter((n) => typeof n === "string");
            } catch (e) { /* that form's own finding */ }

            const gone = new Set(theirs.filter((n) => !has.has(n) &&
                !(names.builtNames && names.builtNames.has(n)) &&
                !(names.assigned && names.assigned.has(n))));
            if (gone.size) {
                const own  = members(source, Name).sort((a, b) => a.Line - b.Line);
                const code = Lex.blank(source);
                const uses = [];
                try {
                    for (const u of Source.FormUses(source, Name, theirs))
                        uses.push({ name: u.Name, line: u.Line });
                } catch (e) { /* the parent's syntax is its own finding */ }
                for (const m of THIS_NAME.Matches(code))
                    uses.push({ name: m.Group(1), line: Text.LineOf(code, m.Index) });

                uses.sort((a, b) => a.line - b.line);
                for (const { name, line } of uses) {
                    if (!gone.has(name) || said.has(name)) continue;
                    const member = own.filter((m) => m.Line <= line).pop();
                    if (!member || replaced.has(member.Name)) continue;

                    const word = `(?:\\bthis\\.)?\\b${Regex.Escape(name)}\\b`;
                    if (new Regex(`${word}\\s*(?:\\?\\.|&&)|\\bif\\s*\\(\\s*!?\\s*${word}\\s*[)|]`)
                            .IsMatch(code)) continue;

                    said.add(name);
                    const root  = Path.Absolute(this.host.project);
                    const where = Path.Within(path, root) ? Path.Relative(path, root) : path;
                    found.push({ kind: "Warning", file: form, line: 0,
                        text: `${name} is not in this form, and ${Name}.${member.Name} uses it ` +
                              `(${where}:${line}): a .form of its own replaces the one of ` +
                              `${Name}, so that line fails when it runs` });
                }
            }
            /* What this one declares again hides the ones above it as well. */
            below(source, Name);
        }
    }

    code(rel, found) {
        let text = this.texts ? this.texts.get(rel) : undefined;

        if (text === undefined) {
            try {
                text = File.Load(Path.Join(this.host.project, rel));
            } catch (e) {
                return;                   /* a half-written file is not this pass's */
            }
        }

        /* The names a bare use could have meant on this form. `unresolved`
         * says a control is reached through `this` -- and suggests the right
         * one -- where the project pass used to offer the unrelated class
         * `Label` for `Label1`. The form is read before the syntax check, so
         * the check compiles the text **as the form's own file**: a bare
         * `Btn = 1` or `delete Btn` is refused like the runtime refuses it,
         * and a local still wins. */
        /* A class with none of its own is built from its parent's: the same
         * names are in its scope, and a handler of its own answers for them. */
        const form = this.host.classes.formOf(rel) || this.host.classes.builtFrom(rel);
        const path = form && (Path.IsAbsolute(form) ? form
                                                    : Path.Join(this.host.project, form));
        let controls = null;
        let scope    = null;
        if (form) {
            try {
                const root = File.LoadJson(path);
                if (root && typeof root === "object") {
                    controls = this.host.names.tableOf(root);
                    scope    = this.formScope(root, rel);
                    if (!this.host.classes.formOf(rel))
                        scope.Class = Path.Stem(ProjectFiles.logicalPath(rel));
                }
            } catch (e) {
                /* The form's own finding is `form()`'s; a file that does not
                 * parse has no control names to offer. */
            }
        }

        if (controls && this.host.classes.formOf(rel))
            this.lacking(rel, form, text, controls, found);

        const bad = scope
            ? Source.Check(text, scope.Class, scope.Names)
            : Source.Check(text);
        if (bad)
            found.push({ kind: "Error", file: rel, line: bad.Line, text: bad.Message });

        let syms = [];
        try { syms = Source.Symbols(text); } catch (e) { /* `bad` said it */ }
        this.imports(text, rel, syms, found);
        for (const problem of this.host.names.events(text, controls || [], rel, -1))
            found.push(problem);

        for (const problem of this.host.names.ownHandlers(text, rel, -1))
            found.push(problem);

        /* The names the language has taken, which asks no `.form` and so runs on
         * a module as well as on a form's own class. `Names` owns it and
         * `Live` runs the same one over the file on screen. */
        for (const problem of this.host.names.curated(text, rel, -1))
            found.push(problem);
        for (const problem of this.host.names.ambiguous(text, rel, -1))
            found.push(problem);
        for (const problem of this.host.names.unresolved(text, rel, -1, controls,
                                                         form !== null))
            found.push(problem);
        for (const problem of this.host.names.globalUses(text, rel, -1))
            found.push(problem);
        for (const problem of this.host.names.shadowing(text, rel, -1))
            found.push(problem);
        for (const problem of this.host.names.twice(text, rel, -1))
            found.push(problem);
        for (const problem of this.host.names.libraryClash(text, rel, -1))
            found.push(problem);

        if (!form) return;

        let root;
        try {
            root = File.LoadJson(path);
        } catch (e) {
            return;                       /* the .form's own problem, `form()` says it */
        }

        /* The shape `form()` already judged; its rows say what is wrong, so
         * this pass only needs the answer. Without it a `children` left as an
         * object made every `.js` beside it report a second, invented problem
         * ("value is not iterable") on top of the real one. */
        if (!this.formShape(root, form, [])) return;

        const table = this.host.names.tableOf(root);
        for (const problem of this.host.names.check(text, table, rel, -1))
            found.push(problem);
    }
}

/* The control with that name, at any depth: how `applyFix` finds the caption
 * a finding names. A plain walk and not `Names.tableOf`, which is about the
 * names a form binds and carries the type with each one. */
function nodeNamed(nodes, name) {
    if (!Array.isArray(nodes)) return null;
    for (const node of nodes) {
        if (!node || typeof node !== "object") continue;
        if (node.name === name) return node;
        const deeper = nodeNamed(node.children, name);
        if (deeper) return deeper;
    }
    return null;
}

/* `bintana test` reads this folder; a normal run never loads it, and the
 * missing-source warning would be wrong about every file in it. A project-relative
 * path, as every finding is. */
function isTestFile(file) {
    return String(file).split("/")[0] === "tests";
}
