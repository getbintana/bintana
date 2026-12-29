/*
 * Creating, renaming and deleting the project's forms and files -- and writing
 * into their code, which is the half that makes it more than a file manager.
 *
 * A form is two files that travel together, so nothing here touches one alone:
 * renaming a form moves the `.form` and the `.js`, rewrites the class in the
 * code, follows the namespace its folder implies, retypes every other `.form`
 * that places the class, and tells `project.btp`.  Doing four of those five and
 * forgetting the fifth is a project that no longer runs, and the failure would
 * turn up in a running program rather than here.
 *
 * The line it will not cross is *someone else's code*: references from other
 * `.js` files are reported (`warnDanglingReferences`), never rewritten.  The
 * `.form` files are the IDE's own format and are rewritten; a JavaScript file is
 * the programmer's.
 *
 * `openHandler` is the other half: double clicking a control writes the handler
 * and jumps to it, which is the central gesture of a RAD.  It is here because
 * that means editing the class's source, and `insertMethod` below is what knows
 * how.
 */
"use strict";

/*
 * Index of the bracket that closes the one at `open`, or -1. `code` is what
 * `Lex.blank` leaves: a brace in a string, a comment, a template or a regular
 * expression is a space by now, and an index in it is one in the source.
 */
function closing(code, open) {
    const opens = code[open], closes = opens === "(" ? ")" : "}";
    let depth = 0;

    for (let i = open; i < code.length; i++) {
        if (code[i] === opens) depth++;
        else if (code[i] === closes && --depth === 0) return i;
    }
    return -1;
}

/*
 * Replaces the body of `method` in `source`, keeping its signature and the
 * indentation around it; answers the new source, or `null` when the text has
 * no method by that name.
 *
 * **The body opens after the parameters close**, which is not the first brace
 * nor always on the first line: `Open(opts = {})` had its default replaced and
 * the file left broken. With two classes in the file, `owner`'s method is the
 * one meant. The body is re-indented relative to its own least-indented line, so
 * a pasted block keeps its shape inside the method.
 */
export function setMethodBody(source, method, body, owner = "") {
    const named = Source.Symbols(source).filter((s) =>
        s.Kind === "Method" && s.Name === method);
    const found = named.find((s) => s.Parent === owner) || named[0];
    if (!found) return null;

    let at = 0;
    for (let line = 1; line < found.Line; line++) {
        at = source.indexOf("\n", at);
        if (at < 0) return null;
        at++;
    }
    let end = source.indexOf("\n", at);
    if (end < 0) end = source.length;

    let lead = 0;
    while (at + lead < end && (source[at + lead] === " " || source[at + lead] === "\t"))
        lead++;
    const leading = source.slice(at, at + lead);

    const code = Lex.blank(source);
    const name = new Regex(`(?<![\\w$.#])${Regex.Escape(method)}\\s*\\(`)
                     .Match(code.slice(at));
    if (!name) return null;
    const params = closing(code, at + name.Index + name.Length - 1);
    if (params < 0) return null;
    let open = params + 1;
    while (open < code.length && !code[open].trim()) open++;
    if (code[open] !== "{") return null;
    const close = closing(code, open);
    if (close < 0) return null;

    const lines = new Regex("\\r\\n")
        .Replace(String(body === null || body === undefined ? "" : body), "\n")
        .split("\n");
    while (lines.length && !lines[0].trim()) lines.shift();
    while (lines.length && !lines[lines.length - 1].trim()) lines.pop();

    let least = -1;
    for (const line of lines) {
        if (!line.trim()) continue;
        let n = 0;
        while (n < line.length && (line[n] === " " || line[n] === "\t")) n++;
        if (least < 0 || n < least) least = n;
    }
    if (least < 0) least = 0;

    const inner = lines.map((line) =>
        line.trim() ? `${leading}    ${line.slice(least)}` : "").join("\n");
    return source.slice(0, open + 1) + `\n${inner}\n${leading}` + source.slice(close);
}

/*
 * Inserts an empty method in the class.  It goes at the end of the body, which
 * is where one would write it; if the body could not be delimited with
 * confidence it falls back to the start, which is always correct even if it
 * ends up in reverse order.
 */
function insertMethod(source, className, method) {
    const declaration = new Regex(`class\\s+${Regex.Escape(className)}\\b[^{]*\\{`);
    const code        = Lex.blank(source);
    const found       = declaration.Match(code);
    if (!found) return null;

    const open  = found.Index + found.Length - 1;
    const close = closing(code, open);
    const at    = close >= 0 ? close : open + 1;

    /* One blank line before the method, whatever the class ended with: a body
     * that already closed on a blank line (examples/usage's) got two. */
    let end = at;
    while (end > 0 && (source[end - 1] === " " || source[end - 1] === "\t")) end--;
    const gap     = source.slice(0, end).endsWith("\n\n") ? "" : "\n";
    const snippet = `${gap}    ${method}() {\n        \n    }\n`;
    const out     = source.slice(0, at) + snippet + source.slice(at);

    /* The cursor goes to the blank line of the body, the one after the signature.
     * `at` and `snippet` are for a caller inserting into a live editor rather
     * than writing the whole text back. */
    return { source: out, at, snippet,
             line: Text.LineOf(out, out.indexOf(`${method}() {`, at)) + 1 };
}

export class FormFiles {

    /** @param {MainForm} ide */
    constructor(ide) {
        this.ide = ide;
    }

    /* ------------------------------------------------------- creating things */

    newForm() {
        if (!this.ide.project) {
            Message.Warning("Open a project before creating a form.");
            return;
        }
        const suggested = this.ide.suggestFormName();
        return AskForm.prompt(Locale.Text("New form"),
                              Locale.Text("Class name (a folder is allowed):"), suggested,
                              (name, useNs) => this.createForm(name, "Form", useNs),
                              this.ide.namespaceOption(suggested)).selectName();
    }

    /* Writes both files and registers them.  Without touching the UI, so it
     * serves just as well when creating a project from scratch.  Answers with the
     * `.form` it wrote, or null -- which was a boolean and a field on the window
     * that the one caller needing the name read back out of. */
    writeForm(where, kind = "Form", useNamespace) {
        const folder = folderOf(where);
        const name   = Path.Stem(where);

        if (!CLASS_NAME.IsMatch(name)) {
            Message.Error("\"{0}\" is not usable as a class name.", name);
            return null;
        }
        if (folder && !folder.split("/").every((part) => FOLDER_NAME.IsMatch(part))) {
            Message.Error("\"{0}\" is not usable as a folder.", folder);
            return null;
        }

        /*
         * **The namespace comes from the neighbours' code, never from the folder's
         * name.** A folder is where a file sits; a namespace is what the code
         * says, and the prologue written below is what makes it true. So what is
         * on offer here is the namespace the classes already in this folder are
         * in -- which keeps a batch written in one place consistent -- and a
         * folder with no namespaced class in it offers nothing.
         *
         * `useNamespace` may also be a string, which is how a caller asks for a
         * namespace outright: creating the *first* class of one is a decision
         * nobody can infer.
         */
        const here = this.ide.namespaceHere(folder);
        const ns   = typeof useNamespace === "string" ? useNamespace
                   : useNamespace === false          ? ""
                   : useNamespace === undefined      ? here
                   : here;
        const full = ns ? `${ns}.${name}` : name;

        /* By the name a .form would use: Widgets.Stepper and Parts.Stepper are
         * two classes and both may exist, but two bare Steppers are a project
         * that cannot say which one it means. */
        if (this.ide.classExists(full)) {
            Message.Error("The project already has a {0}.", full);
            return null;
        }

        const formFile = inFolder(folder, `${name}.form`);
        const jsFile   = inFolder(folder, `${name}.js`);
        const formPath = Path.Join(this.ide.project, formFile);
        const jsPath   = Path.Join(this.ide.project, jsFile);

        if (File.Exists(formPath) || File.Exists(jsPath)) {
            Message.Error("The project already has a {0}.", name);
            return null;
        }
        if (folder) Directory.Make(Path.Join(this.ide.project, folder));

        /* A component has no title: it is not a window.  Everything else about
         * the two files is the same, which is the point of a component. */
        const component = kind === "Component";
        const properties = component ? { Width: 200, Height: 60 }
                                     : { Text: name, Width: 400, Height: 300 };

        File.SaveJson(formPath, {
            format: "bintana-form/1",
            class: full,
            properties,
            children: [],
        });

        File.Save(jsPath, this.classSource(name, ns, kind));

        /* Without this the class never loads and the form does not exist at run
         * time.  With its folder: "sources" is a list of paths. */
        this.ide.registerSource(jsFile);
        return formFile;
    }

    /*
     * The code for a new class.  With a namespace it is declared and then
     * assigned into it -- plain JavaScript, no module system: `Namespace` makes
     * the object, the assignment puts the class in it, and `class Name` keeps
     * the constructor named after the file.
     */
    classSource(name, ns, kind) {
        /* A module extends nothing: it is a class of the project's own, and the
         * two the runtime offers are for the two things that go on a screen. */
        const extend = kind === "Component" ? " extends Component"
                     : kind === "Module"    ? ""
                     :                        " extends Form";
        const body   = kind === "Form" ? "\n\n    Form_Open() {\n    }\n" : "\n\n";

        if (!ns) return `class ${name}${extend} {${body}}\n`;

        return `Namespace("${ns}");\n\n` +
               `${ns}.${name} = class ${name}${extend} {${body}};\n`;
    }

    /*
     * A module: one class, one file, no window.
     *
     * The third thing a project is made of and the only one that had no menu
     * item -- a form and a component are two files each and the IDE wrote them
     * both, while a plain class was "make a file, then remember to put it in
     * `sources`", which is the step that is forgotten and the failure that
     * follows is `X is not defined` at run time.
     *
     * With nothing open it goes to `modules/`, beside the other two conventions,
     * and it takes a folder in the name like everything else here.
     */
    newModule() {
        if (!this.ide.project) {
            Message.Warning("Open a project before creating a module.");
            return;
        }
        const suggested = this.ide.suggestFormName("Module");
        return AskForm.prompt(Locale.Text("New module"),
                              Locale.Text("Class name (a folder is allowed):"), suggested,
                              (name, useNs) => this.createModule(name, useNs),
                              this.ide.namespaceOption(suggested)).selectName();
    }

    createModule(name, useNamespace) {
        const jsFile = this.writeModule(name, useNamespace);
        if (!jsFile) return false;

        this.ide.listFiles();
        this.ide.openInTab(jsFile);
        this.ide.log(Locale.Text("Created {0}\n", jsFile));
        return true;
    }

    /*
     * Writes the file and registers it, which is the half nobody remembers.
     *
     * The name is checked against the project's *form* classes, which is the
     * check this IDE can make: a loose class is not in any `.form` and nothing
     * lists them, so two modules of one name in two folders is still a project
     * the runtime will refuse to load and this will not have warned about. The
     * file's own path is checked, which catches it in the folder that matters.
     */
    writeModule(where, useNamespace) {
        const folder = folderOf(where);
        const name   = Path.Stem(where);

        if (!CLASS_NAME.IsMatch(name)) {
            Message.Error("\"{0}\" is not usable as a class name.", name);
            return null;
        }
        if (folder && !folder.split("/").every((part) => FOLDER_NAME.IsMatch(part))) {
            Message.Error("\"{0}\" is not usable as a folder.", folder);
            return null;
        }

        /* The neighbours' namespace, or the one the caller named: see `newForm`. */
        const here = this.ide.namespaceHere(folder);
        const ns   = typeof useNamespace === "string" ? useNamespace
                   : useNamespace === false          ? "" : here;
        const full = ns ? `${ns}.${name}` : name;

        if (this.ide.classExists(full)) {
            Message.Error("The project already has a {0}.", full);
            return null;
        }

        const jsFile = inFolder(folder, `${name}.js`);
        const jsPath = Path.Join(this.ide.project, jsFile);

        if (File.Exists(jsPath)) {
            Message.Error("The project already has a {0}.", jsFile);
            return null;
        }
        if (folder) Directory.Make(Path.Join(this.ide.project, folder));

        File.Save(jsPath, this.classSource(name, ns, "Module"));

        /* Without this the class never loads, and the first thing that names it
         * fails at run time with a word nobody wrote. */
        this.ide.registerSource(jsFile);
        return jsFile;
    }

    createForm(name, kind = "Form", useNamespace) {
        const formFile = this.writeForm(name, kind, useNamespace);
        if (!formFile) return false;

        this.ide.listFiles();
        this.ide.openInTab(formFile);
        this.ide.log(Locale.Text("Created {0} and {1}\n", formFile, sibling(formFile, "js")));
        return true;
    }

    /*
     * A component is a form that is not a window: the IDE creates it the same
     * way, and from then on the palette offers it like any control.
     */
    newComponent() {
        if (!this.ide.project) {
            Message.Warning("Open a project before creating a component.");
            return;
        }
        const suggested = this.ide.suggestFormName("Part");
        return AskForm.prompt(Locale.Text("New component"),
                              Locale.Text("Class name (a folder is allowed):"), suggested,
                              (name, useNs) => this.createForm(name, "Component", useNs),
                              this.ide.namespaceOption(suggested)).selectName();
    }

    /*
     * Renaming the **file** that is open -- which is what F2 and the File menu
     * mean, and what the project tree's menu means.
     *
     * It was called `renameSelected`, and so was the one that renames the
     * selected *control* four hundred lines further down: two methods, one name,
     * and in JavaScript the later one wins. So F2 renamed a control, this was
     * dead code, and nothing said so -- `tests/ide` calls `renameForm` directly
     * and never went through the menu. Two names now, and a test for the path.
     */
    renameSelectedFile() {
        if (!this.ide.activeFile) return;

        /* A .form or .js with unsaved changes cannot be renamed on disk
         * without losing them: the UI has nowhere to put that state. */
        if (this.ide.isDirty()) {
            Message.Warning("Save the changes before renaming.");
            return;
        }

        if (this.ide.isFormPair(this.ide.activeFile)) {
            /* Asked by its short name, resolved by its qualified one: two
             * namespaces may hold a class of the same name, and only the file
             * being looked at says which one is being renamed. */
            const file = this.ide.activeFile;
            this.ide.renamePrompt = AskForm.prompt(
                Locale.Text("Rename form"),
                Locale.Text("New class name (a folder moves it):"),
                Path.Stem(file),
                (name) => this.renameForm(this.ide.qualifiedName(file), name));
        } else {
            this.ide.renamePrompt = AskForm.prompt(
                Locale.Text("Rename file"),
                Locale.Text("New name (a folder moves it):"),
                Path.Name(this.ide.activeFile),
                (name) => this.renameFile(this.ide.activeFile, name));
        }
    }

    /*
     * Renaming a form moves both files and rewrites the class name: if only the
     * .form moved, the runtime would look for <Class>.form and not find it.  It
     * renames the corresponding tab as well.
     */
    renameForm(oldClass, target) {
        const oldFormFile = this.ide.formOfClass(oldClass);
        if (!oldFormFile) {
            Message.Error("The project has no single class called {0}.", oldClass);
            return false;
        }
        /* Everything below works on the short name -- what the class is called
         * in its own file -- and on the qualified one, which is what a .form
         * and project.btp use for it. */
        const oldName = Path.Stem(oldFormFile);

        /* A bare name renames in place; one with a folder moves the pair as
         * well, which is the only sane reading of typing a path in there. */
        const newName   = Path.Stem(target);
        const newFolder = target.includes("/") ? folderOf(target)
                                               : folderOf(oldFormFile);

        if (!CLASS_NAME.IsMatch(newName)) {
            Message.Error("\"{0}\" is not usable as a class name.", newName);
            return false;
        }
        if (newFolder && !newFolder.split("/").every((part) => FOLDER_NAME.IsMatch(part))) {
            Message.Error("\"{0}\" is not usable as a folder.", newFolder);
            return false;
        }

        const newFormFile = inFolder(newFolder, `${newName}.form`);
        const newJsFile   = inFolder(newFolder, `${newName}.js`);

        if (newFormFile === oldFormFile) return true;
        if (File.Exists(Path.Join(this.ide.project, newFormFile))) {
            Message.Error("{0} already exists.", newFormFile);
            return false;
        }

        /* **The `.js` half is asked about too, before anything is written.** A
         * module called `Utils.js` has no `.form`, so the question above does
         * not see it, and renaming a form to `Utils` wrote over it. */
        const oldJsFile = sibling(oldFormFile, "js");
        const hasJs     = this.ide.files.includes(oldJsFile);
        if (File.Exists(Path.Join(this.ide.project, newJsFile))) {
            Message.Error("{0} already exists.", newJsFile);
            return false;
        }
        /* And a new name is written into it as text, which would be the file
         * with its accents gone. A move that keeps the name writes nothing. */
        if (hasJs && newName !== oldName &&
            TabSet.notUtf8(Path.Join(this.ide.project, oldJsFile))) {
            Message.Error("{0} is not UTF-8, so its class cannot be renamed. Convert the file first.",
                          oldJsFile);
            return false;
        }

        const oldFull = this.ide.qualifiedName(oldFormFile);
        const oldNs   = oldFull.includes(".") ? oldFull.slice(0, oldFull.lastIndexOf(".")) : "";

        /* The class is renamed in the file and in its open tab, which are two
         * texts when something was typed: both have to be possible before either
         * is written. */
        const retext = (source) => this.ide.refactor.classIn(source, oldName, newName, oldNs);
        let   onDisk = null;
        if (hasJs && newName !== oldName) {
            onDisk = retext(File.Load(Path.Join(this.ide.project, oldJsFile)));
            const refused = onDisk.Refused ||
                            retext(this.ide.refactor.sourceOf(oldJsFile)).Refused;
            if (refused === "broken")
                Message.Error("{0} does not compile, so its class cannot be renamed. Fix it first.",
                              oldJsFile);
            else if (refused === "taken")
                Message.Error("{0} already uses the name {1} for something else.",
                              oldJsFile, newName);
            else if (refused)
                Message.Error("The uses of {1} in {0} cannot be told apart, so its class cannot be renamed.",
                              oldJsFile, oldName);
            if (refused) return false;
        }

        /* The rename is made from the files, so an unsaved `.form` is saved
         * first -- the bargain writing a handler already makes. The `.js` half
         * is not: its tab is carried along below, typed text and all. */
        const formState = this.ide.openTabs.get(oldFormFile);
        if (formState && this.ide.tabs.dirtyOf(oldFormFile, formState) &&
            !this.ide.tabs.saveAllDirty([oldFormFile])) return false;
        if (newFolder) Directory.Make(Path.Join(this.ide.project, newFolder));

        /*
         * **A move does not change a namespace.** It used to: moving a file
         * between folders rewrote its `Namespace(...)` to match the new folder,
         * so dragging a file in the tree renamed a class and every `.form` that
         * placed it. A namespace is what the code declares, so a file operation
         * cannot be what changes it -- and the class keeps the one it had,
         * wherever the file lands.
         *
         * Changing a class's namespace is an edit to that line, which is a change
         * to the code and belongs to whoever is writing it.
         */
        const newFull = oldNs ? `${oldNs}.${newName}` : newName;

        if (newFull !== oldFull && this.ide.classExists(newFull)) {
            Message.Error("The project already has a {0}.", newFull);
            return false;
        }

        if (TabSet.refuseForeign(this.ide.project,
                [oldFormFile, "project.btp",
                 ...(newFull !== oldFull ? this.formsPlacing(oldFull) : [])]))
            return false;

        const oldForm = Path.Join(this.ide.project, oldFormFile);
        const newForm = Path.Join(this.ide.project, newFormFile);

        const node = File.LoadJson(oldForm);
        node.class = newFull;
        File.SaveJson(newForm, node);
        File.Delete(oldForm);

        if (hasJs) {
            const oldJs = Path.Join(this.ide.project, oldJsFile);
            const newJs = Path.Join(this.ide.project, newJsFile);

            if (newName === oldName) {
                File.Rename(oldJs, newJs);
            } else {
                File.Save(newJs, onDisk.Text);
                File.Delete(oldJs);
                if (onDisk.Left.length)
                    this.ide.log(Locale.Text("{0} still says {1} in a string or a comment, at line {2}\n",
                                             newJsFile, oldName, onDisk.Left.join(", ")));
            }
            this.ide.renameSource(oldJsFile, newJsFile);
        }

        this.ide.renameEntry(oldFull, newFull);
        this.warnDanglingReferences(oldName, newName);

        /* Every .form that places this class names it by its old name.  They are
         * JSON and the IDE owns their shape, so they are rewritten rather than
         * reported -- unlike the .js, where a warning is the honest limit. */
        const retyped = this.retypeForms(oldFull, newFull, newFormFile);
        if (retyped.length) {
            this.ide.log(Locale.Text("Renamed {0} to {1} in {2}\n", oldFull, newFull, retyped.join(", ")));
        }

        /* The tabs follow the files, and **their text follows too**: the `.js`
         * tab used to keep `class Form1` under its new name, and saving it
         * wrote that into NewName.js -- undoing the rename, dirty or not. The
         * `.form` was saved above, so it is reloaded; the `.js` gets the same
         * edit the file got, on top of whatever was typed into it. */
        this.ide.renameTab(oldFormFile, newFormFile);
        this.ide.tabs.reloadFromDisk(newFormFile);
        if (hasJs) {
            this.ide.renameTab(oldJsFile, newJsFile);
            if (newName !== oldName)
                this.ide.tabs.rewriteSource(newJsFile, (now) => {
                    /* The file was written above, and has nothing left to rename. */
                    const done = retext(now);
                    return done.Refused ? now : done.Text;
                });
        }

        this.ide.listFiles();
        this.ide.openInTab(newFormFile);
        this.ide.log(Locale.Text("Renamed {0} to {1}\n", oldFormFile, newFormFile));
        return true;
    }

    /*
     * Rewrites the type of every control that places this class.  A form that
     * says "Widgets.Stepper" would silently stop finding it once the class moved
     * to another namespace, and the failure would surface as an empty control in
     * a running program rather than here.
     *
     * `skip` is the file just written, which is the class's own.
     */
    retypeForms(oldFull, newFull, skip) {
        if (oldFull === newFull) return [];
        const touched = [];

        for (const file of this.ide.files) {
            if (file === skip || !Path.IsExtension(file, "form")) continue;

            const path = Path.Join(this.ide.project, file);
            let root;
            try {
                root = File.LoadJson(path);
            } catch (e) {
                continue;      /* not ours to repair */
            }

            let changed = false;
            const walk = (nodes) => {
                for (const node of nodes || []) {
                    if (node.type === oldFull) {
                        node.type = newFull;
                        changed = true;
                    }
                    walk(node.children);
                }
            };
            walk(root.children);

            if (changed) {
                File.SaveJson(path, root);
                touched.push(file);

                /* Whatever is open has to take it too, or saving that tab
                 * would put the old type back: its **designer**, and not only
                 * `state.root`, which a tab behind another one never read
                 * again. A tab with unsaved work gets the same retype on top
                 * of that work and stays unsaved -- `rewriteSource`'s bargain
                 * for a `.js` -- and a clean one is simply the file again. */
                const state = this.ide.openTabs.get(file);
                if (state && state.mode === "design" && !state.foreign) {
                    if (this.ide.tabs.dirtyOf(file, state)) {
                        const live = state.designer && !state.stale
                            ? state.designer.serializeForm() : state.root;
                        walk(live.children);
                        this.ide.tabs.setRoot(file, live, true);
                        try { state.onDisk = File.Load(path); } catch (e) { /* gone */ }
                    } else {
                        this.ide.tabs.reloadFromDisk(file);
                    }
                }
            }
        }
        return touched;
    }

    /* The forms that place a class, which `retypeForms` will write. */
    formsPlacing(full) {
        const places = (nodes) => (nodes || []).some((node) =>
            node.type === full || places(node.children));

        return this.ide.files.filter((file) => {
            if (!Path.IsExtension(file, "form")) return false;
            try {
                return places(File.LoadJson(Path.Join(this.ide.project, file)).children);
            } catch (e) {
                return false;      /* not ours to repair */
            }
        });
    }

    /* The `.js` beside a form when it says one of these names and the IDE cannot
     * write it, or `""`: a control renamed there would leave its handlers. */
    foreignCode(formPath, names) {
        const js = Path.Relative(Path.Join(Path.Parent(formPath), `${Path.Stem(formPath)}.js`),
                                 this.ide.project);
        const text = this.ide.refactor.sourceOf(js);
        if (text === null || !names.some((name) => text.includes(name))) return "";
        return TabSet.foreignAmong(this.ide.project, [js]);
    }

    /* References from other files are left alone: warning is better than
     * blindly rewriting someone else's code. */
    warnDanglingReferences(oldName, newName) {
        const pattern = new Regex(`\\b${Regex.Escape(oldName)}\\b`);
        const guilty  = this.ide.files.filter((f) =>
            Path.IsExtension(f, "js") &&
            Path.Stem(f) !== oldName &&
            pattern.IsMatch(File.Load(Path.Join(this.ide.project, f))));

        if (guilty.length) {
            this.ide.log(Locale.Text("Careful: {0} still name {1}\n", guilty.join(", "), oldName));
            Message.Warning("These files still name {0}:\n{1}\n\nThey have to be updated by hand.",
                            oldName, guilty.join("\n"));
        }
    }

    renameFile(oldFile, target) {
        /* A bare name stays where it is: the prompt shows the file and not a
         * path, and nobody typing "notes.json" means "move it to the top". */
        const newFile = target.includes("/") ? target
                                             : inFolder(folderOf(oldFile), target);

        if (!Path.Name(newFile).includes(".") ||
            newFile.split("/").slice(0, -1).some((part) => !FOLDER_NAME.IsMatch(part))) {
            Message.Error("\"{0}\" is not usable as a file name.", target);
            return false;
        }
        if (newFile === oldFile) return true;
        if (File.Exists(Path.Join(this.ide.project, newFile))) {
            Message.Error("{0} already exists.", newFile);
            return false;
        }

        const intoFolder = folderOf(newFile);
        if (intoFolder) Directory.Make(Path.Join(this.ide.project, intoFolder));

        File.Rename(Path.Join(this.ide.project, oldFile),
                    Path.Join(this.ide.project, newFile));
        this.ide.renameSource(oldFile, newFile);

        this.ide.renameTab(oldFile, newFile);
        this.ide.listFiles();
        this.ide.openInTab(newFile);
        this.ide.log(Locale.Text("Renamed {0} to {1}\n", oldFile, newFile));
        return true;
    }

    /* --- tidying an existing project ----------------------------------------
     *
     * The convention -- `forms/`, `components/`, `modules/` -- arrived after
     * this IDE had already written a great many flat projects, and it only ever
     * applied to what was created *next*. So a project from before stayed as it
     * was: thirty-five files in one directory, which is the shape the convention
     * exists to prevent. This is the one-command answer.
     *
     * **Only what is at the root moves.** A file in a folder is where the
     * programmer put it, and moving it would be the IDE overruling that -- and
     * worse, `widgets/Stepper` is possibly `Widgets.Stepper`, so moving it would
     * rename the class. Everything else at the root stays too: `app.css`,
     * `project.btp`, an image; the convention names three kinds of *class*
     * file, not a place for everything.
     *
     * It is a series of renames and not a new mechanism, which is what makes it
     * safe: `renameForm` already moves a pair, follows it in `sources`, and
     * rewrites every `.form` that places it; `renameFile` already moves a loose
     * one. A tidy that invented its own file moving would be a second
     * implementation of the hardest part of this file.
     */
    tidyPlan() {
        const plan = [];

        for (const file of this.ide.files) {
            if (folderOf(file)) continue;               /* somebody's own folder */

            const ext = Path.Extension(file).toLowerCase();

            if (ext === "form") {
                const folder = this.ide.components.some((c) => c.file === file)
                    ? COMPONENT_DIR : FORM_DIR;
                plan.push({ file, pair: true,
                            to: inFolder(folder, Path.Stem(file)) });
            } else if (ext === "js" &&
                       !this.ide.files.includes(sibling(file, "form"))) {
                plan.push({ file, pair: false,
                            to: inFolder(MODULE_DIR, Path.Name(file)) });
            }
        }
        return plan;
    }

    tidyProject() {
        if (!this.ide.project) {
            Message.Warning("Open a project before tidying it.");
            return;
        }
        /* The same refusal renaming makes, for the same reason: a file with
         * unsaved changes cannot be moved on disk without losing them. */
        if (this.ide.isDirty()) {
            Message.Warning("Save the changes before tidying the project.");
            return;
        }

        const plan = this.tidyPlan();
        if (!plan.length) {
            Toast.New("Nothing to tidy: every class is already in a folder.").Show(this.ide);
            return;
        }

        const lines = plan.map((m) => `${m.file}  ->  ${m.to}${m.pair ? " (+ .js)" : ""}`);
        ConfirmForm.ask(Locale.Text("Tidy files into folders"),
                        Locale.Text("{0} of them will move:\n\n{1}",
                                    plan.length, lines.join("\n")),
                        Locale.Text("Tidy"), () => this.tidy(plan));
    }

    tidy(plan) {
        let moved = 0;

        for (const move of plan) {
            /* A pair is moved by its *class*, which is what carries the `.form`
             * and the `.js` together and what every other `.form` names it by.
             * The name does not change: a folder a tool named is not a
             * namespace, so `Form1` stays `Form1`. */
            const ok = move.pair
                ? this.renameForm(this.ide.qualifiedName(move.file), move.to)
                : this.renameFile(move.file, move.to);

            if (ok) moved++;
            else break;         /* it has said why; going on would bury it */
        }

        this.ide.listFiles();
        this.ide.log(Locale.Text("Tidied {0} of {1} into folders\n", moved, plan.length));
        return moved;
    }

    /* Careful: this deletes files.  The designer's one, which deletes a
     * control, is `ide.designer.deleteSelected()`. */
    deleteSelectedFile() {
        if (!this.ide.activeFile) return;

        const targets = this.ide.pairOf(this.ide.activeFile);
        ConfirmForm.ask(Locale.Text("Delete from project"),
                        Locale.Text("These will be deleted from disk:\n\n{0}",
                                    targets.join("\n")),
                        Locale.Text("Delete"), () => this.deleteFiles(targets));
    }

    /*
     * **To the trash when there is one.**
     *
     * Deleting is the operation with no way back, and every file manager on
     * every desktop answers that the same way: the file goes to the trash and
     * the person decides later. An IDE that offers *Delete* and means `unlink`
     * is harsher than the desktop it runs on -- and the file it takes is
     * somebody's afternoon.
     *
     * A trash lives on the filesystem the file is on, so a project on a stick,
     * on a share or on tmpfs has none; `File.Trash` says so instead of quietly
     * deleting, and *this* is where the decision belongs. What the console says
     * is which of the two happened, because "deleted" and "recoverable from the
     * desktop's trash" are not the same sentence to whoever changes their mind.
     */
    deleteFiles(targets) {
        const trashed = [], stuck = [];

        for (const name of targets) {
            const path = Path.Join(this.ide.project, name);
            if (!File.Exists(path)) {
                trashed.push(name);      /* already gone: only the tab and the source list */
                continue;
            }
            try {
                File.Trash(path);
                trashed.push(name);
            } catch (e) {
                stuck.push(name);
            }
        }

        this.removed(trashed, `Moved to the trash: ${trashed.join(", ")}\n`);
        if (!stuck.length) return true;

        /*
         * **No trash is a question, not a licence.** This used to fall through
         * to `File.Delete` on the spot, so on exactly the filesystems the
         * comment above names the confirmation had said *delete* and the file
         * was gone for good -- the one outcome the trash exists to avoid, taken
         * without saying so. The dialog is what a test drives.
         */
        return ConfirmForm.ask(Locale.Text("Delete permanently"),
            Locale.Text("There is no trash here, so these cannot be recovered once deleted:\n\n{0}",
                        stuck.join("\n")),
            Locale.Text("Delete permanently"), () => this.deleteForGood(stuck));
    }

    /* The second answer, and a failure is said rather than thrown: a handler
     * that throws leaves the tree listing files that are half gone. */
    deleteForGood(targets) {
        const gone = [], failed = [];

        for (const name of targets) {
            try {
                File.Delete(Path.Join(this.ide.project, name));
                gone.push(name);
            } catch (e) {
                failed.push(`${name}: ${e.message}`);
            }
        }

        this.removed(gone, `Deleted ${gone.join(", ")}\n`);
        if (failed.length)
            Message.Error("Could not delete:\n\n{0}", failed.join("\n"));
        return failed.length === 0;
    }

    /* What follows a file leaving the project, however it left. */
    removed(names, said) {
        if (!names.length) return;

        for (const name of names)
            if (Path.IsExtension(name, "js")) this.ide.dropSource(name);

        /* Close the tabs of what was deleted before re-listing the tree. */
        for (const name of names) this.ide.closeTabByName(name, /* force */ true);

        this.ide.warnMissingStartup();
        this.ide.listFiles();
        this.ide.log(said);
    }

    /*
     * Carries the references to a renamed control over to the code.  Two precise
     * patterns instead of a global replace of the name:
     *
     *   this.Button1        ->  this.BtnSave        (access to the control)
     *   Button1_Click(...)  ->  BtnSave_Click(...)  (handler, declared or called)
     *
     * Since "_" counts as a word character, the first pattern does not tread on
     * the handlers, and neither of them touches a Button10 that merely shares a
     * prefix.  Returns how many references moved.
     */
    /*
     * **A handler is the control's name and one of its events, and nothing
     * longer.** The pattern was `Old_(\w+)`, and `\w` takes `_`: renaming `Btn`
     * moved `Btn_Ok_Click` -- the handler of a control called `Btn_Ok` -- to
     * `Save_Ok_Click`, which answers for nobody. The suffix is one of `events`
     * (the control's own list, which the designer has) and must end the word,
     * so `Old_Ok_Click` cannot be read as `Old` + `Ok_Click`. With no list the
     * suffix is still a single word with no `_` in it, which no event has.
     *
     * `names` is what the form has on the canvas, when the caller is one: a
     * control dropped and used in the code before the first save is not in the
     * `.form`, and its bare uses kept the old name.
     */
    renameHandlers(formPath, oldName, newName, events, names) {
        const jsPath = Path.Join(Path.Parent(formPath),
                                 `${Path.Stem(formPath)}.js`);
        if (!File.Exists(jsPath)) return 0;

        const quoted  = Regex.Escape(oldName);
        const member  = new Regex(`\\bthis\\.${quoted}\\b`);
        const suffix  = events && events.length
            ? `(${events.map((e) => Regex.Escape(e)).join("|")})`
            : "([A-Za-z0-9]+)";
        const handler = new Regex(`\\b${quoted}_${suffix}\\b`);
        const scope   = this.formScopeOf(formPath);
        if (scope && names) scope.Names = names;
        let   moved   = 0;

        /* Counted on the text the user is looking at: the file and the tab can
         * differ, and the log line is about what changed where they will read. */
        this.ide.tabs.rewriteSource(Path.Relative(jsPath, this.ide.project), (source) => {
            moved = 0;
            /* The bare names first, at the positions the compiler resolved:
             * a local, a static member, a constructor and a string are not
             * among them, which a pattern over the whole file cannot say. */
            if (scope) {
                const uses = Source.FormUses(source, scope.Class, scope.Names)
                                .filter((u) => u.Name === oldName);
                if (uses.length) {
                    moved += uses.length;
                    source = this.replaceFormUses(source, uses, oldName, newName);
                }
            }
            source = member.Replace(source, () => {
                moved++;
                return `this.${newName}`;
            });
            return handler.Replace(source, (match) => {
                moved++;
                return `${newName}_${match.Group(1)}`;
            });
        });
        return moved;
    }

    /*
     * The class and the names a `.form` puts in scope: its controls, parts,
     * menu items and actions, which is `Names.tableOf`'s list and the
     * compiler's own (`form_names_each`).
     *
     * The path is the project's or a whole one: read against the IDE's own
     * directory, a tab's `forms/F.form` was never there and nobody was refused.
     */
    formScopeOf(formPath) {
        let root;
        try {
            root = File.LoadJson(Path.IsAbsolute(formPath)
                ? formPath : Path.Join(this.ide.project, formPath));
        } catch (e) {
            return null;
        }
        if (!root || typeof root !== "object") return null;

        const names = this.ide.names.tableOf(root).map((node) => node.name)
                          .filter((name) => typeof name === "string");
        return {
            Class: typeof root.class === "string" ? root.class : Path.Stem(formPath),
            Names: names,
        };
    }

    /*
     * Replace the bare uses by their line and column, from the end so the
     * earlier offsets stay true.  The text is checked first: a column the
     * source does not spell the name at is left alone rather than moved to
     * whatever is there.
     */
    replaceFormUses(source, uses, oldName, newName) {
        const starts = [0];
        for (let i = source.indexOf("\n"); i >= 0; i = source.indexOf("\n", i + 1))
            starts.push(i + 1);

        const rows = [];
        for (const use of uses) {
            const from = starts[use.Line - 1];
            if (from === undefined) continue;
            const at = from + use.Column - 1;

            if (source.slice(at, at + oldName.length) === oldName)
                rows.push(at);
        }
        rows.sort((a, b) => b - a);
        for (const at of rows)
            source = source.slice(0, at) + newName + source.slice(at + oldName.length);
        return source;
    }

    /*
     * Opens a control's handler, creating it if it does not exist.  It is the
     * central gesture of a RAD: double click a button and you are writing what
     * it does, without having to remember the naming convention.
     */
    /*
     * What the `.js` beside the form being designed says **now**.
     *
     * The tab when it is open, and the file otherwise: a handler written a
     * moment ago and not yet saved is still a handler, and everything asking
     * this is asking in order not to be surprised by one.
     */
    siblingSource() {
        if (!this.ide.activeFile || !this.ide.project) return "";

        const jsName = sibling(this.ide.activeFile, "js");
        const state  = this.ide.openTabs.get(jsName);
        if (state && state.editor) return state.editor.Text;

        const jsPath = Path.Join(this.ide.project, jsName);
        return File.Exists(jsPath) ? File.Load(jsPath) : "";
    }

    /*
     * Which events of that control the source answers.
     *
     * Static and taking the text, because the caller that matters walks a whole
     * pasted subtree asking about one name after another and reading the file
     * once is the difference between a lookup and a lot of I/O.
     *
     * **The methods come from `Source.Symbols`, which is the parser's
     * answer.** This was a pattern anchored at four spaces, and the anchor was
     * the whole difficulty: `\b` alone found `this.Button1_Click()` in a *call*
     * and counted a handler as written because something mentioned it, while
     * exactly four spaces missed a method somebody indented differently. The
     * compiler knows which of the two it is looking at, and this is where that
     * is asked for.
     */
    /* `events`, when the caller has them, is what the suffix has to be one
     * of; without them it is still one word with no `_`, because
     * `Btn_Ok_Click` is `Btn_Ok`'s handler and not `Btn`'s -- which made a name
     * look taken, and made a rename refuse, over another control's code. */
    /*
     * **Every control of a `.form` has a name, and one without is given one
     * where the file is read** -- `Separator1`, as the palette would have
     * named it. The runtime loads a nameless control, and a hand-written form
     * often has one (a rule between two rows); but the name is the control's
     * identity everywhere in the IDE: the control tree keys its rows by it
     * (and `TreeView.Add` refuses an empty key), the property grid's title,
     * a rename, a handler, the agent port's `control`. Naming it once here
     * keeps every one of those a lookup by name; the tab is then unsaved, so
     * the names reach the file, and `bintana check` says the same of a form
     * nobody opened. Pure JSON: `root` is changed in place, and the answer is
     * how many were named.
     *
     * A name is free when no node of the file binds it -- controls, parts,
     * menu items and commands share one scope on the form -- and no handler in
     * `source` already answers to it, as `Designer.uniqueName` asks.
     */
    static nameUnnamed(root, source) {
        if (!root || typeof root !== "object") return 0;
        const taken = new Set();
        const unnamed = [];
        const walk = (nodes, controls) => {
            if (!Array.isArray(nodes)) return;
            for (const node of nodes) {
                if (!node || typeof node !== "object") continue;
                if (typeof node.name === "string" && node.name !== "") taken.add(node.name);
                else if (controls && typeof node.type === "string") unnamed.push(node);
                walk(node.children, controls);
            }
        };
        walk(root.children, true);
        walk(root.components, false);
        walk(root.menus, false);
        walk(root.actions, false);

        for (const node of unnamed) {
            const stem = node.type.split(".").pop();
            let n = 1;
            while (taken.has(`${stem}${n}`) ||
                   FormFiles.handlersIn(source, `${stem}${n}`).length) n++;
            node.name = `${stem}${n}`;
            taken.add(node.name);
        }
        return unnamed.length;
    }

    static handlersIn(source, controlName, events) {
        if (!source || !controlName) return [];

        const prefix = `${controlName}_`;
        return Source.Symbols(source)
                          .filter((s) => s.Kind === "Method" &&
                                         s.Name.startsWith(prefix))
                          .map((s) => s.Name.slice(prefix.length))
                          .filter((e) => events && events.length
                                         ? events.includes(e)
                                         : e !== "" && !e.includes("_"));
    }

    openHandler(controlName, eventName) {
        if (!this.ide.designing || !this.ide.activeFile) return false;

        const base   = Path.Stem(this.ide.activeFile);   /* the class's name */
        const jsName = sibling(this.ide.activeFile, "js");
        const jsPath = Path.Join(this.ide.project, jsName);

        if (!File.Exists(jsPath)) {
            Message.Error("{0} does not exist, there is nowhere to write the handler.", jsName);
            return false;
        }

        /* The .js is about to be written: the .form has to be saved, or the two
         * files would end up describing different forms. */
        const state = this.ide.tabs.activeState();
        if (state && this.ide.liveDirty(state) && !this.ide.save()) return false;

        /*
         * **The open tab is the source, when there is one.** This used to read
         * the file, write the method into it and then `reloadFromDisk` the
         * tab -- which assigns the editor's `Text`, so whatever had been typed
         * into the `.js` and not saved was gone, and the undo history with it.
         * With the tab open the method goes into its editor as one insertion:
         * nothing typed is lost, Ctrl+Z takes the method back out, and a tab
         * that was clean is saved again so the file says what it did before.
         */
        const js     = this.ide.openTabs.get(jsName);
        const editor = js && js.editor ? js.editor : null;
        const wasDirty = editor ? this.ide.liveDirty(js) : false;

        const method = `${controlName}_${eventName}`;
        const source = editor ? editor.Text : File.Load(jsPath);
        /* The parser's answer, the same one `handlersIn` reads: a pattern found
         * `this.BtnOk_Click()` inside a call and took it for the declaration,
         * and the menu marked the handler as written while the double click
         * jumped to the call instead of writing the method. */
        const found = Source.Symbols(source)
                                 .find((s) => s.Kind === "Method" &&
                                              s.Name === method);

        let line;
        if (found) {
            line = found.Line;
        } else {
            if (TabSet.refuseForeign(this.ide.project, [jsName])) return false;

            const written = insertMethod(source, base, method);
            if (!written) {
                Message.Error("Class {0} not found in {1}.", base, jsName);
                return false;
            }

            /* Synthesised code, checked before it lands: insertMethod works on
             * text, and a file the IDE broke is worse than a handler it did not
             * write.  Asking is not running -- Source.Check only compiles. */
            /* A file that does not compile is refused even when the IDE did not
             * break it -- deliberately (the `handlers` phase asserts it): the
             * handler is inserted into text, and landing it in a file whose
             * structure the parser cannot read is a guess about where the class
             * ends. The answer is `{Message, Line, Column}` -- handed whole to
             * the message it read `[object Object]`. */
            const scope = this.ide.activeFile
                ? this.formScopeOf(this.ide.activeFile) : null;
            const bad   = scope
                ? Source.Check(written.source, scope.Class, scope.Names)
                : Source.Check(written.source);
            if (bad) {
                Message.Error("Adding {0}() to {1} would break it:\n{2}:{3}: {4}",
                              method, jsName, bad.Line, bad.Column, bad.Message);
                return false;
            }

            if (editor) {
                const start  = source.lastIndexOf("\n", written.at - 1) + 1;
                const column = [...source.slice(start, written.at)].length + 1;

                editor.Select(Text.LineOf(source, written.at), column, 0);
                editor.Insert(written.snippet);
                /* A tab off screen answers `dirtyOf` from its copied flag. */
                js.dirty = true;
                if (!wasDirty) this.ide.tabs.saveAllDirty([jsName]);
            } else {
                File.Save(jsPath, written.source);
            }
            line = written.line;
            this.ide.log(Locale.Text("Added {0}() to {1}\n", method, jsName));
        }

        this.ide.openInTab(jsName);
        this.ide.Editor.GotoLine(line);
        /* **A method just written puts the cursor after its indentation**, at
         * the end of the body's blank line: `GotoLine` leaves it in column 1,
         * so the first line of every new handler was typed in front of the
         * eight spaces meant for it -- flush left, with the indentation
         * trailing behind it. Measured on a fresh project, 2026-11-25. */
        if (!found) {
            const body = this.ide.Editor.Text.split("\n")[line - 1] || "";
            this.ide.Editor.Select(line, [...body].length + 1, 0);
        }
        this.ide.Editor.SetFocus();
        this.ide.renderTabs();
        return true;
    }
}
