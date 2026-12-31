/*
 * What the project contains: its files, its classes, and what each class is
 * called.
 *
 * The scan is the answer to every question here, and it is worked out once per
 * listing rather than per caller, because the callers ask in loops.
 *
 * The rules this file holds are the *runtime's*, written down:
 *
 *   - a class goes by its own name, whatever folder its file is in: a `.form`
 *     and `startup` name it that way, and two that share one cannot be told
 *     apart there -- which is what `warnDuplicateClasses` says out loud;
 *   - a form is two files that travel together, and its `.js` is the one beside
 *     it -- two folders may each have a `notes.js`.
 *
 * `MainForm` keeps the surface: `files`, `components`, `className` and the
 * rest read as the window's own, and `tests/ide` drives them by name.
 */
"use strict";

/* A form's name is the name of a JS class. */
/*
 * Where a new class goes when nothing says otherwise -- named after the
 * categories the project view groups by, so a directory ends up shaped like the
 * view one reads it in. Shared with `NewProjectForm`, which starts a project
 * with the same shape rather than leaving it to be tidied later.
 */
export const FORM_DIR      = "forms";
export const COMPONENT_DIR = "components";
export const MODULE_DIR    = "modules";

/*
 * The folders a *tool* names, and what belongs in each.
 *
 * Three are the IDE's own -- it writes there without being asked -- and `po/`
 * is the runtime's, which looks for the catalogues in it. None of the four is
 * an organisation somebody chose, and two things follow from that, both of them
 * the same rule said twice: **a folder the programmer organised means
 * something, a folder a tool named does not.**
 *
 *   - The project view does not draw them (`ProjectTree.isToolFolder`): a
 *     `forms` node with a `Formularios` inside it is one thing said twice, the
 *     second half a translation of the first.
 *   - The organiser files into them and leaves everything else alone.
 *
 * Only at the root, and only while the folder holds nothing but its own kind:
 * a `src/forms/` somebody nested is theirs, and so is a `.png` left in
 * `modules/`.
 */
export const TOOL_DIRS = {
    [FORM_DIR]:      (f) => ["form", "js"].includes(Path.Extension(f).toLowerCase()),
    [COMPONENT_DIR]: (f) => ["form", "js"].includes(Path.Extension(f).toLowerCase()),
    [MODULE_DIR]:    (f) => Path.IsExtension(f, "js"),
    po:              (f) => Translations.isCatalogue(f),
};

export const CLASS_NAME = new Regex("^[A-Za-z_$][A-Za-z0-9_$]*$");

/* What may name a folder inside the project: no dots, so no "..", and nothing
 * that would turn a relative path into an absolute one. */
export const FOLDER_NAME = new Regex("^[A-Za-z0-9_-]+$");

/* ------------------------------------------------------------------------
 * What a component's class publishes about itself.
 *
 * A control written in C states three things next to its properties -- the
 * events it raises, the values a property accepts, which of its strings hold
 * prose -- and `EventNames()`, `PropertyOptions()` and `TextProperties()` hand
 * them to whoever is editing one.  A component written in JS could state none
 * of them: those three walk the *class table*, and a class of the project is
 * not in it, so a Stepper answered with Widget's mouse events, no drop-down
 * anywhere, and nothing the extractor would collect.
 *
 * So the class says it, where `Record` already says its `Fields`:
 *
 *     class Stepper extends Component {
 *         static Events         = ["Change"];
 *         static Options        = { Step: ["1", "5", "10"] };
 *         static TextProperties = ["Caption"];
 *     }
 *
 * Named after the questions they answer, so the declaration and the method that
 * publishes it read as the same thing said on two sides of the process line.
 *
 * Read out of the **text**, like everything else in this file: the IDE does not
 * load the project's code.  That is also what makes a declaration worth more
 * here than the `get`/`set` pairing below -- a literal list is what it says it
 * is, where an accessor has to be inferred from a shape that also occurs in a
 * comment or a string.  Anything that is not a literal is not read: a list
 * built at run time is not something text can answer for, and half a list is
 * worse than none.
 * ---------------------------------------------------------------------- */

const DECLARES_EVENTS  = new Regex("\\bstatic\\s+Events\\s*=\\s*\\[([^\\]]*)\\]");
const DECLARES_TEXTS   = new Regex(
    "\\bstatic\\s+TextProperties\\s*=\\s*\\[([^\\]]*)\\]");
/* Values are lists, so the first `}` after the opening one really is its
 * closing brace -- there is nothing between them that could nest. */
const DECLARES_OPTIONS = new Regex("\\bstatic\\s+Options\\s*=\\s*\\{([^}]*)\\}");

/* One `Name: [ ... ]` inside a static Options block. */
const OPTION_ENTRY = new Regex("([A-Za-z_$][\\w$]*)\\s*:\\s*\\[([^\\]]*)\\]");

/* An accessor, by the serialiser's own rule read off the text. */
const DECLARES_GETTER = new Regex(
    "\\bget\\s+([A-Za-z_$][A-Za-z0-9_$]*)\\s*\\(\\s*\\)");
const DECLARES_SETTER = new Regex(
    "\\bset\\s+([A-Za-z_$][A-Za-z0-9_$]*)\\s*\\(");

/* A double- or single-quoted literal, either way. */
const LITERAL_STRING = new Regex(`"([^"\\\\]*)"|'([^'\\\\]*)'`);

/* The strings of a literal list, in the order written and without repeats. */
function stringsIn(text) {
    const out = [];

    for (const match of LITERAL_STRING.Matches(text)) {
        /* Whichever of the two alternatives matched.  A group that did not take
         * part reads `""` here, which falls through to the other one -- and an
         * empty literal was never worth collecting either way. */
        const value = match.Group(1) || match.Group(2);
        if (value && !out.includes(value)) out.push(value);
    }
    return out;
}

/* What one component's source declares, as the three answers it can give. */
function contractIn(source) {
    const events = DECLARES_EVENTS.Match(source);
    const texts  = DECLARES_TEXTS.Match(source);
    const opts   = DECLARES_OPTIONS.Match(source);

    const options = {};
    if (opts) {
        for (const entry of OPTION_ENTRY.Matches(opts.Group(1))) {
            const values = stringsIn(entry.Group(2));
            /* A property whose list came out empty is one this cannot read, and
             * an empty drop-down is worse than the text field it replaced. */
            if (values.length) options[entry.Group(1)] = values;
        }
    }

    return {
        events:         events ? stringsIn(events.Group(1)) : [],
        textProperties: texts  ? stringsIn(texts.Group(1))  : [],
        options,
    };
}

/*
 * The properties of a component, by the serialiser's own rule applied to the
 * text: an accessor with **both** a getter and a setter.  A getter without a
 * setter is left out for the reason it always is -- the `.form` could never put
 * the value back.
 */
function accessorsIn(source) {
    const gets = {}, sets = {};

    for (const match of DECLARES_GETTER.Matches(source)) gets[match.Group(1)] = true;
    for (const match of DECLARES_SETTER.Matches(source)) sets[match.Group(1)] = true;

    return Dictionary.Keys(gets).filter((k) => sets[k]).sort();
}

/*
 * Declared first, then inherited -- which is `EventNames()`'s order, and the
 * reason `EventNames()[0]` is the event a control is really about.  A name said
 * on both sides is one name: the answer is a set, not a tally.
 */
function ownThenInherited(own, inherited) {
    const out = [];
    for (const name of own.concat(inherited))
        if (!out.includes(name)) out.push(name);
    return out;
}

/*
 * A project file is a path relative to the project -- "widgets/Stepper.form" --
 * and its folder is "" when it sits at the top.  The empty string, and not ".",
 * so that joining is plain concatenation and two paths for the same file cannot
 * both exist: everything here is compared by string.
 */
export function folderOf(file) {
    const dir = Path.Parent(file);
    return (dir === "." || dir === "/" || dir === file) ? "" : dir;
}

export function inFolder(folder, name) {
    return folder ? `${folder}/${name}` : name;
}

/* The file next to this one with another extension: a form's code, a class's
 * design.  Both live in the same folder, always -- that is what makes them a
 * pair rather than two files that happen to share a name. */
export function sibling(file, ext) {
    return inFolder(folderOf(file), `${Path.Stem(file)}.${ext}`);
}

export class Classes {

    /** @param {MainForm} ide */
    constructor(ide) {
        this.ide = ide;

        /* Every file under the project, hidden ones aside, as paths relative to
         * it. */
        this.files      = [];
        /* Which of its classes are components, as the palette needs them. */
        this.components = [];
        /* The class the project starts at: what the tree marks with a play
         * triangle, read once per listing rather than once per node. */
        this.startupClass = "";
        /* `names()`, worked out on demand and thrown away by every rescan. */
        this.cache = null;
        /* The classes of the project's `.js` files and what each extends, for
         * a control subclass the designer can draw as its base. Read on the
         * first such node, not on every listing. */
        this.controlClasses = null;
        /* Which `.form` a class with none of its own is built from: on demand
         * too, since most projects have no such class. */
        this.heritage = null;
        /* file -> what its class extends, as it is asked. */
        this.extending = new Map();
    }

    /*
     * Reads the project again.  Everything above is answered from this, and it
     * is the one place that goes to disk for it -- so a listing costs one walk
     * and one read per `.js`, whatever asks afterwards.
     */
    rescan() {
        this.files        = [];
        this.components   = [];
        this.startupClass = "";
        this.offered      = null;
        this.cache        = null;
        this.sourcesChanged();
        if (!this.ide.project) return;

        this.files      = this.scan("");
        /* Where the libraries are, before anything asks what is a component: a
         * project may keep one in its own `lib/`, and those files are inside the
         * project tree without being the project's classes. */
        this.libraries  = this.resolveLibraries();
        /* The project's first, so a project that keeps its own copy of a
         * component shadows a library's rather than the other way round -- the
         * same order the runtime's own library search has. */
        this.components = this.componentsInProject()
                              .concat(this.componentsInLibraries());
        this.components.push(...this.componentsByParent());

        const config = this.ide.manifest.read();
        this.startupClass = config ? config.Startup : "";

        this.warnDuplicateClasses();
    }

    /* A saved source may extend something else than it did. */
    sourcesChanged() {
        this.controlClasses = null;
        this.heritage       = null;
        this.extending      = new Map();
    }

    /*
     * Every file of the project, as paths relative to it -- hidden ones
     * (`git` and company) aside.
     *
     * **The tree is the project's, so a file is not left out for having an
     * extension nobody has taught the IDE** (`notes.bin`, a `.gpx`, an `.svg`,
     * a `.tar` an export left behind): it is shown, and the tree files it under
     * `Other` when no category claims it. What `TabSet`'s table says is how a
     * file *opens*, not whether it is the project's -- and whether a file that
     * is not text even opens here is the desktop's answer (`opensAsText`), not
     * a second list. A folder is not a category the IDE invented either: it is
     * where the programmer put the file, and the runtime finds a class's .form
     * by name wherever it is.
     */
    scan(folder) {
        const out  = [];
        const here = folder ? Path.Join(this.ide.project, folder) : this.ide.project;

        for (const name of Directory.List(here)) {
            if (name.startsWith(".")) continue;      /* .git and company */

            const rel = inFolder(folder, name);
            if (File.IsDir(Path.Join(this.ide.project, rel)))
                out.push(...this.scan(rel));
            else
                out.push(rel);
        }
        return out;
    }

    /*
     * Two modules may each keep a class of one name, and `import` says which --
     * but a `.form` and `startup` have only the name, and cannot. Said in the
     * console and not in a dialog: this is rebuilt on every refresh, and a
     * modal on every refresh would be unusable.
     */
    warnDuplicateClasses() {
        const seen = {};
        for (const file of this.files) {
            if (!Path.IsExtension(file, "form")) continue;

            const name = Path.Stem(file);
            (seen[name] = seen[name] || []).push(file);
        }

        for (const name in seen) {
            if (seen[name].length > 1) {
                this.ide.log(Locale.Text("Warning: {0} are all {1}; a .form cannot say which one it means\n",
                                          seen[name].join(", "), name));
            }
        }
    }

    /*
     * A free name, in the folder being worked in.  Class names are global -- the
     * runtime finds a form by name, wherever the file is -- so a name is free
     * only when no folder in the project has it.
     */
    /*
     * Where a new class goes when nothing says otherwise.
     *
     * **Beside whatever is open**, which is the rule that was always here: one
     * creates a form while working on another, and the one being created belongs
     * with it. What is new is the answer when there is nothing to be beside --
     * the project root, which is where everything landed and how a root becomes
     * unmanageable: a project of twenty forms is forty files in one directory,
     * with `project.btp` and `app.css` somewhere among them.
     *
     * So the root sends it to a folder named after what it is: `forms/`,
     * `components/`. The same words the project view groups by, which is the
     * point -- the directory ends up shaped like the view one reads it in.
     *
     * A folder says where a file lives and not what the class is called.
     */
    homeFor(stem) {
        const folder = this.ide.activeFile ? folderOf(this.ide.activeFile) : "";
        if (folder) return folder;

        if (stem === "Part")   return COMPONENT_DIR;
        if (stem === "Module") return MODULE_DIR;
        return FORM_DIR;
    }

    suggestName(stem = "Form") {
        const folder = this.homeFor(stem);

        let n = 1;
        while (this.exists(`${stem}${n}`)) n++;
        return inFolder(folder, `${stem}${n}`);
    }

    /*
     * The .form of a class, wherever it is; null when the project has none --
     * or has two, since guessing which one the caller meant is how a rename
     * moves the wrong file.
     */
    formOfClass(name) {
        const forms = this.formsOfClass(name);
        return forms.length === 1 ? forms[0] : null;
    }

    formsOfClass(name) {
        return this.files.filter((f) => Path.IsExtension(f, "form") &&
                                        this.className(f) === name);
    }

    /*
     * The `.js` that declares a class, by the name a `.form` or a `new` would
     * use for it -- `Runner` answers `modules/Runner.js`, `MainForm`
     * answers `forms/MainForm.js`.
     *
     * The companion of `formOfClass`, and the half it cannot do: most of a
     * project's classes have no `.form` at all -- eighteen of the IDE's own --
     * and a completion that can only reach the ones that do would answer for a
     * form and go quiet for a module.
     *
     * Only while one file answers to it, for the reason `formOfClass` gives.
     */
    fileOfClass(name) {
        const sources = this.files.filter(
            (f) => Path.IsExtension(f, "js") && this.isActiveSource(f));

        const mine = sources.filter((f) => this.className(f) === name);
        return mine.length === 1 ? mine[0] : null;
    }

    /* The class a file of the project is about: the one named after it. */
    className(file) {
        return Path.Stem(ProjectFiles.logicalPath(file));
    }

    /*
     * The classes of the project's `.js` files, and what each extends.
     *
     * **Read and parsed, never run.** `Source.Symbols` is the parser the
     * completion and the checker already use; a class's `Super` is the name
     * written after `extends` -- the one its own file declares, when an `import`
     * calls it something else -- and a heritage that is an expression is empty.
     * That is exactly enough to know that `MyList extends ListBox` can be drawn
     * as the `ListBox` it will be, without evaluating a line of the project.
     *
     * Read on the first control subclass the designer meets, and kept for the
     * listing: a form of plain controls pays nothing.
     */
    classBases() {
        if (this.controlClasses) return this.controlClasses;

        const map = new Map();
        for (const file of this.files) {
            if (!Path.IsExtension(file, "js")) continue;
            if (!this.isActiveSource(file)) continue;
            try {
                const source = File.Load(Path.Join(this.ide.project, file));
                for (const { Name, Super } of Heritage.supers(Source.Symbols(source)))
                    if (!map.has(Name))
                        map.set(Name, { super: Super, file, source });
            } catch (e) {
                /* A file that does not parse is not a class to draw; the
                 * checker, not the designer, reports it. */
            }
        }

        this.controlClasses = map;
        return map;
    }

    /* The runtime widget a project class ultimately extends, or "". */
    controlBase(type) {
        const map = this.classBases();
        let   name = type;

        for (let depth = 0; depth < 32; depth++) {
            const info = map.get(name);
            if (!info || !info.super) return "";
            if (info.super === "Form" || info.super === "Component")
                return "";

            let available = false;
            try { available = Widget.Available(info.super); } catch (e) { available = false; }
            if (available) return info.super;

            name = info.super;
        }
        return "";
    }

    /* What a control subclass declares itself, read from its source. */
    subclassProperties(type) {
        const info = this.classBases().get(type);
        return info ? accessorsIn(info.source) : [];
    }

    subclassTexts(type) {
        const info = this.classBases().get(type);
        if (!info) return null;
        const contract = contractIn(info.source);
        return contract.textProperties || null;
    }

    subclassOptions(type, prop) {
        const info = this.classBases().get(type);
        if (!info) return null;
        const contract = contractIn(info.source);
        return contract.options[prop] || null;
    }

    /* Whether the running build loads this file. The project tree shows every
     * variant; the class index reads only the one this platform runs, as the
     * runtime does (`ProjectFiles.isActive`). */
    isActiveSource(file) {
        return ProjectFiles.isActive(file, this.ide.project);
    }

    /*
     * Every class of the project that has a `.form`.  Worked out once per
     * listing, because the callers ask in loops.
     */
    names() {
        if (!this.cache) {
            this.cache = this.files
                                .filter((f) => Path.IsExtension(f, "form"))
                                .map((f) => this.className(f));
        }
        return this.cache;
    }

    /*
     * Whether the project already has a form or component of this name.
     */
    exists(name) {
        return this.names().includes(name);
    }

    /*
     * Which of the project's classes are components, by what their code says.
     * The IDE cannot ask the class -- it is the project's, and lives in the
     * project's process -- so it reads the declaration, which is the same thing
     * the runtime will act on.
     */
    componentsInProject() {
        const out = [];

        for (const file of this.files) {
            if (!Path.IsExtension(file, "form")) continue;
            /* **A vendored library is not the project's own.** `<project>/lib/x`
             * is the first place `uses` looks and those files are inside the
             * tree -- so without this the same class is a project component *and*
             * a library one, and the palette grows two buttons for it. It stays
             * in the project tree, which is right: it is a file in the project
             * and editing it is allowed. It is simply not the project's class. */
            if (this.inLibrary(file)) continue;

            const base = Path.Stem(file);
            const js   = Path.Join(this.ide.project, sibling(file, "js"));
            if (!File.Exists(js)) continue;

            const declares = new Regex(
                `class\\s+${Regex.Escape(base)}\\s+extends\\s+Component\\b`);
            try {
                const code = File.Load(js);
                if (!declares.IsMatch(code)) continue;

                /* Its own .form says how big it wants to be, which is the size
                 * the designer should give it when it is placed. */
                const props = File.LoadJson(Path.Join(this.ide.project, file))
                                  .properties || {};
                /* Everything the class publishes about itself, read while its
                 * source is already open -- so what the designer, the grid, the
                 * completion and the extractor ask costs no read of their own,
                 * and none of them can be looking at an older file than the
                 * others. */
                out.push({ name: this.className(file), file,
                           source: sibling(file, "js"),
                           Width: props.Width, Height: props.Height,
                           properties: accessorsIn(code), ...contractIn(code) });
            } catch (e) {
                /* Unreadable, or not JSON: not something to offer in a palette. */
            }
        }
        return out;
    }

    /*
     * The project's classes that extend a component and not `Component` itself:
     * components as well, drawn from their own `.form` or from the one they
     * inherit, with what the parent publishes behind what they publish.
     *
     * Asked of the text first. Parsing every source of a project on each
     * listing is what `classBases` avoids, and most have no class like this.
     */
    componentsByParent() {
        if (!this.components.length) return [];

        const extend = new Regex(/\bclass\s+[\w$]+\s+extends\s+([A-Za-z_$][\w$]*)/);
        const known  = new Map(this.components.map((c) => [c.name, c]));
        const some   = this.files.some((file) => {
            if (!Path.IsExtension(file, "js") || this.inLibrary(file) ||
                !this.isActiveSource(file)) return false;
            try {
                return extend.Matches(File.Load(Path.Join(this.ide.project, file)))
                             .some((m) => Heritage.mayInherit(m.Group(1)));
            } catch (e) { return false; }
        });
        if (!some) return [];

        const bases = this.classBases();
        const out   = [];
        const made  = (name, hops) => {
            if (known.has(name)) return known.get(name);
            const info = bases.get(name);
            if (!info || !info.super || hops > 32 || this.inLibrary(info.file) ||
                this.className(info.file) !== name) return null;

            const parent = made(info.super, hops + 1);
            const file   = parent && this.builtFrom(info.file);
            if (!file) return null;

            const own = contractIn(info.source);
            let   size = parent;
            if (file !== parent.file)
                try {
                    size = File.LoadJson(Path.Join(this.ide.project, file)).properties || {};
                } catch (e) { return null; }

            const one = {
                name, file, source: info.file, Width: size.Width, Height: size.Height,
                properties:     ownThenInherited(accessorsIn(info.source), parent.properties).sort(),
                events:         ownThenInherited(own.events, parent.events),
                textProperties: ownThenInherited(own.textProperties, parent.textProperties),
                options:        { ...parent.options, ...own.options },
            };
            known.set(name, one);
            out.push(one);
            return one;
        };
        for (const name of bases.keys()) made(name, 0);
        return out;
    }

    /*
     * The components of the libraries this project `uses`, offered like its own.
     *
     * **Where a library lives is the runtime's answer and not the IDE's.**
     * `Runtime.LibraryPath(name, project)` is the same six-place search
     * `"uses"` itself resolves through, published for exactly this: the IDE opens
     * *other* projects, so it has to ask about their libraries rather than its
     * own, and a second copy of that list here would drift the first time either
     * was fixed -- and the copy that drifted would be the one nobody runs from a
     * shell.
     *
     * A library is a flat directory of `.js` and `.form` pairs, so this is the
     * project's own walk with two differences: the paths are absolute, which is
     * what keeps them from matching anything that compares against a
     * project-relative one (the tree's categories, the organiser's plan), and
     * `library` says which one it came from -- which is what gives it a tab of
     * its own in the palette instead of sitting in the project's.
     *
     * A library that is not installed is skipped in silence here on purpose: the
     * runtime stops the program and prints every path it tried, which is a better
     * place to say it than a palette with one tab missing.
     */
    /*
     * Where each one is, as `[{ name, dir }]`, asked of the runtime.
     * A library that is not installed is skipped in silence: the runtime stops
     * the program and prints every path it tried, which is a better place to say
     * it than a palette with one tab missing.
     */
    /*
     * **Every library a run loads**, a library's own `uses` included:
     * `Runtime.Uses` is the run's own walk. Reading the project's list
     * here stopped at the first level, so a project that names `report` had
     * no `Chart` in its palette though `charts` is loaded with it. A library
     * that is not installed makes the walk throw; then the names that do
     * resolve are offered, as before.
     */
    resolveLibraries() {
        const project = this.ide.project;

        try {
            return Runtime.Uses(project)
                       .map((dir) => ({ name: Path.Name(dir), dir }));
        } catch (e) {
            const config = this.ide.manifest.read();
            const out    = [];

            for (const name of (config ? config.Uses : []) || []) {
                const dir = Runtime.LibraryPath(name, project);
                if (dir) out.push({ name, dir });
            }
            return out;
        }
    }

    /* Whether a project-relative file is inside one of them. */
    inLibrary(file) {
        if (!this.libraries || !this.libraries.length) return false;

        const path = Path.Absolute(Path.Join(this.ide.project, file));
        return this.libraries.some((lib) => Path.Within(path, lib.dir));
    }

    componentsInLibraries() {
        return this.componentsIn(this.libraries || []);
    }

    /*
     * **The libraries this machine has that the project does not load, with
     * the components each would put in the palette** -- `[{ name, components }]`,
     * only those with one at least.
     *
     * A `Report` is a component of `lib/report`, and a palette built from the
     * project's `uses` does not have it until the library is named there. The
     * first walkthrough of a report found exactly that: nothing on screen said
     * the control existed, and the way to it was a list in Project settings
     * one has to know to open. The palette's last tab offers these instead
     * (`Palette.build`), and a click names the library (`Manifest.useLibrary`).
     *
     * Worked out on the first question after a listing, and kept until the
     * next: a palette is built on every switch between forms.
     */
    offeredLibraries() {
        if (this.offered) return this.offered;

        const project = this.ide.project;
        const loaded  = new Set((this.libraries || []).map((l) => l.name));
        const out     = [];
        let   names   = [];

        try { names = project ? Runtime.Libraries(project) : []; } catch (e) { names = []; }
        for (const name of names) {
            if (loaded.has(name)) continue;
            const dir = Runtime.LibraryPath(name, project);
            if (!dir) continue;
            const components = this.componentsIn([{ name, dir }]).map((c) => c.name);
            if (components.length) out.push({ name, components });
        }
        this.offered = out;
        return out;
    }

    componentsIn(libraries) {
        const out = [];

        for (const { name: library, dir } of libraries) {
            for (const path of Directory.Files(dir, { Pattern: "*.form",
                                                      Recursive: true })) {
                const base = Path.Stem(path);
                const js   = Path.Join(Path.Parent(path), `${base}.js`);
                if (!File.Exists(js)) continue;

                const declares = new Regex(
                    `class\\s+${Regex.Escape(base)}\\s+extends\\s+Component\\b`);
                try {
                    const code = File.Load(js);
                    if (!declares.IsMatch(code)) continue;

                    const props = File.LoadJson(path).properties || {};
                    out.push({ name: base, file: path, source: js, library,
                               Width: props.Width, Height: props.Height,
                               properties: accessorsIn(code), ...contractIn(code) });
                } catch (e) {
                    /* Unreadable, or not JSON: not something to offer. */
                }
            }
        }
        return out;
    }

    /* --- what a component's class publishes ----------------------------------
     *
     * The four questions the runtime answers about a control, answered for a
     * class the IDE cannot hold: `PropertyNames`, `EventNames`, `TextProperties`
     * and `PropertyOptions`, off the last listing's read of its source.
     *
     * **Null means "not a component of this project"** -- a type nothing here
     * can speak for -- and is not the same answer as an empty list, which is a
     * component that has none.  Every caller has something else to do with the
     * first and nothing to do with the second.
     */

    /* What the last listing found out about one, or null. */
    componentClass(type) {
        return this.components.find((c) => c.name === type) || null;
    }

    componentProperties(type) {
        const found = this.componentClass(type);
        return found ? found.properties.slice() : null;
    }

    /* Most derived first: what the class declares, then what any widget raises.
     * The head of it is what a double click writes. */
    /*
     * A component's own `.form`, parsed -- what the designer draws when a list
     * declares it as its item.
     *
     * The path knowledge is here and not at the call site because there are two
     * of them: a component of the *project* is listed by a path relative to it,
     * and one out of a library by an absolute one. Every other reader of a
     * component goes through this class for exactly that reason.
     *
     * `null` for a name nothing here has, and for a file that cannot be read --
     * which are the same answer to whoever is drawing: nothing to draw.
     */
    componentTree(type) {
        const spec = this.components.find((c) => c.name === type);
        if (!spec || !spec.file) return null;

        const path = Path.IsAbsolute(spec.file)
            ? spec.file : Path.Join(this.ide.project, spec.file);
        try {
            return File.LoadJson(path);
        } catch (e) {
            return null;
        }
    }

    componentEvents(type) {
        const found = this.componentClass(type);
        return found ? ownThenInherited(found.events,
                                        Widget.EventNames("Component"))
                     : null;
    }

    /*
     * Every component's events, as one plain map, for a process that is not
     * this one.
     *
     * The project check runs in a child so the window stays live (`CheckJob`),
     * and the child cannot read `Classes` -- it is a console project with
     * `lib/check` and nothing of the IDE. This is the one answer it needs, in
     * the shape `Task.Start` and a JSON file can carry: `["Change", …]` per
     * component type, libraries included.
     */
    componentEventsMap() {
        const out = {};

        for (const c of this.components)
            out[c.name] = ownThenInherited(c.events,
                                           Widget.EventNames("Component"));
        return out;
    }

    /*
     * Which of a component's properties hold prose -- **null when its class
     * declares none**, which is the one place the rule above bends and does so
     * on purpose.
     *
     * A class that has not been told to say is not a class saying "nothing of
     * mine is prose": it is one that has not been asked yet, and the callers
     * have kept an answer for that since before this existed -- the extractor
     * collects nothing rather than guess, design mode offers everything rather
     * than hide it.  Answering `[]` here would turn both of those into a claim
     * the source never made, and would silently drop the captions of every
     * component written before today.
     */
    componentTextProperties(type) {
        const found = this.componentClass(type);
        if (!found || !found.textProperties.length) return null;

        return ownThenInherited(found.textProperties,
                                Widget.TextProperties("Component"));
    }

    /* The values one of its properties accepts, or null where it is free-form
     * -- which is the answer `PropertyOptions` gives, for the same reason. */
    componentOptions(type, prop) {
        const found = this.componentClass(type);
        const values = found && found.options[prop];
        return values ? values.slice() : null;
    }

    /* A form is two files that travel together; everything else travels alone. */
    pairOf(fileName) {
        const ext = Path.Extension(fileName).toLowerCase();
        if (ext !== "form" && ext !== "js") return [fileName];
        if (!this.isFormPair(fileName)) return [fileName];

        const form = sibling(fileName, "form");
        const js   = sibling(fileName, "js");
        return this.files.filter((f) => f === form || f === js);
    }

    /* Its pair is the file beside it, not merely one with the same name: two
     * folders may each have a notes.js, and only one of them is this form's. */
    isFormPair(fileName) {
        return this.files.includes(sibling(fileName, "form"));
    }

    /*
     * The form a file stands for, whichever half of it this is: a `.form`, or the
     * `.js` beside it, both mean the same form.  Null for anything that is not one
     * half of a pair -- a module, a stylesheet, the manifest itself.
     */
    formOf(file) {
        if (!file || !this.isFormPair(file)) return null;

        const form = sibling(file, "form");
        return this.files.includes(form) ? form : null;
    }

    /*
     * The `.form` whose controls a file's class has: its own, or its parent's
     * when it has none, as the runtime builds it. **For reading**: what is
     * opened, renamed or deleted with a file is `formOf`'s, since this one may
     * be another class's -- or a library's, and then it is a whole path.
     */
    builtFrom(file) {
        const own = this.formOf(file);
        if (own || !this.extendsOne(file)) return own;

        const form = this.heritageOf().formOf(Path.Absolute(Path.Join(this.ide.project, file)));
        if (!form) return null;
        const root = Path.Absolute(this.ide.project);
        return Path.Within(form, root) ? Path.Relative(form, root) : form;
    }

    /* The program's classes above a file's, nearest first (`Heritage.above`). */
    above(file) {
        return this.extendsOne(file)
            ? this.heritageOf().above(Path.Absolute(Path.Join(this.ide.project, file))) : [];
    }

    /* Whether a file's class extends one of the program's. Its own text answers,
     * which is all most classes cost: this is asked on every pause, and the
     * whole project is read only for one that does. */
    extendsOne(file) {
        if (!file || !Path.IsExtension(file, "js")) return false;
        if (!this.extending.has(file)) this.extending.set(file, this.superOf(file));
        return Heritage.mayInherit(this.extending.get(file));
    }

    superOf(file) {
        try {
            const source = File.Load(Path.Join(this.ide.project, file));
            const mine   = Heritage.supers(Source.Symbols(source))
                                   .find((c) => c.Name === this.className(file));
            return mine ? mine.Super : "";
        } catch (e) { return ""; }     /* one that does not parse is the checker's */
    }

    heritageOf() {
        if (this.heritage) return this.heritage;

        const root    = Path.Absolute(this.ide.project);
        const whole   = (file) => Path.Join(root, file);
        const sources = [], forms = [];

        for (const file of this.files) {
            if (Path.IsExtension(file, "form")) forms.push(whole(file));
            if (!Path.IsExtension(file, "js") || !this.isActiveSource(file)) continue;
            try { sources.push({ path: whole(file), text: File.Load(whole(file)) }); }
            catch (e) { /* an unreadable file declares nothing */ }
        }

        for (const { dir } of this.libraries || []) {
            const lib = Path.Absolute(dir);
            for (const file of Directory.Files(lib, { Pattern: "*.js", Recursive: true })) {
                if (!ProjectFiles.isActive(file, lib)) continue;
                try { sources.push({ path: file, text: File.Load(file) }); }
                catch (e) { /* an unreadable file declares nothing */ }
            }
            forms.push(...Directory.Files(lib, { Pattern: "*.form", Recursive: true }));
        }
        return this.heritage = new Heritage(sources, forms);
    }

    /* The files whose classes are built from this `.form` and are not beside
     * it: a control renamed there is renamed in their code too. */
    heirsOf(form) {
        return this.files.filter((f) => Path.IsExtension(f, "js") &&
                                        this.isActiveSource(f) &&
                                        !this.isFormPair(f) &&
                                        this.builtFrom(f) === form);
    }
}
