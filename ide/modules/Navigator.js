/*
 * Go to the definition of whatever the cursor is on.
 *
 * The gesture every environment in this family has -- Shift+F2 in Visual Basic,
 * Ctrl+click in Gambas and Lazarus, F12 everywhere since -- and the one thing
 * this IDE could only answer with *Find in project*, which is a search and not
 * an answer: it finds the mentions and leaves the choosing to whoever asked.
 *
 * **The doctrine is `Completion`'s, word for word: table lookups, never
 * inference, and silence where nothing says what a name is.** A project's
 * classes are read out of its files, a form's controls out of the `.form`
 * beside the code, and a method out of the class body it is declared in. What
 * this deliberately does not do is follow a value: `const x = makeThing(); x.`
 * proposes nothing in the completion popup for the same reason it goes nowhere
 * here -- answering would mean writing a JavaScript analyser, and a wrong jump
 * is worse than none.
 *
 * The runtime's own names are not here either, and that is not a gap: `File`,
 * `TableView` and the rest have no definition in this project to go to, and F1
 * already opens their page. Two keys, two questions.
 */
"use strict";

/*
 * **What a file declares is the parser's answer, not a pattern's.**
 *
 * These two used to be regular expressions, and they were the same answer
 * written four times in this tree -- `FormFiles.handlersIn`, the outline, the
 * go-to-symbol list and the handler writer each had one. Four patterns that
 * disagreed about what a declaration is: one wanted exactly four spaces of
 * indentation, one matched a mention in a call, and every one of them found a
 * method inside a comment and none of them could tell a class body from an
 * object literal.
 *
 * `Source.Symbols` is the compiler's own parse with nothing run, so the
 * answer is right by construction and there is one of it. It is also faster:
 * measured on this IDE's own `MainForm.js`, 110 KB, the parse is 3.4 ms against
 * 5.1 ms for `handlersIn`'s pattern and 6.9 ms for the symbol one.
 *
 * `methodsOf` is the methods alone, for the questions that are about a
 * method (where a handler is). **What a file declares -- the outline and the
 * go-to-symbol list -- is its methods and its top-level functions**: a
 * console project's `Main.js` has `function Main()` and no class, and the
 * outline that listed methods alone was an empty panel beside examples/ledger,
 * webhook, serve, http and session. `Function` is the parser's answer for a
 * top-level declaration only; one inside another is a `Scope` and not a place
 * in the file anybody goes to by name.
 */

/* The methods of a source, in the order they are written. */
function methodsOf(source) {
    return Source.Symbols(source).filter((s) => s.Kind === "Method");
}

export class Navigator {

    /** @param {MainForm} ide */
    constructor(ide) {
        this.ide = ide;
    }

    /*
     * F12, on the word the caret is in.  Answers whether it went anywhere, and
     * says so in the log when it did not -- a key that silently does nothing is
     * indistinguishable from a key that is not bound.
     */
    go() {
        const word  = this.ide.wordAtCursor();
        const found = word ? this.find(word) : null;

        if (!found) {
            /* The newline is not the translator's business, so it is added
             * here rather than living inside the msgid. */
            this.ide.log(`${word
                ? Locale.Text("Nothing in this project declares {0}.", word)
                : Locale.Text("Put the cursor on a name first.")}\n`);
            return false;
        }
        return found.control ? this.showControl(found) : this.showCode(found);
    }

    /*
     * Where a name is declared, or `null`.
     *
     * Split out from the gesture because this is where the behaviour is: a test
     * drives it with a string and gets a file and a line, without a caret and
     * without a tab.
     */
    find(word) {
        if (!word || !this.ide.project) return null;

        /* `this.Something` is either a method of the class being edited or a
         * control of the form beside it -- and those are the only two things it
         * can be, which is what makes it the one prefix worth understanding. */
        if (word.startsWith("this.")) {
            const member = word.slice(5).split(".")[0];
            return this.inActiveFile(member) || this.controlNamed(member);
        }

        /* `Ns.Events` and `Events` are the same class; the tail is its name. */
        const tail = word.includes(".") ? word.slice(word.lastIndexOf(".") + 1)
                                        : word;

        return this.imported(tail) || this.classNamed(tail) || this.inActiveFile(tail);
    }

    /*
     * A name the open file imports, followed to the file it names: an import is
     * the file saying where the name comes from, which wins over any class of
     * the same name elsewhere -- that is what the import was written for.
     *
     * A path (`./Csv.js`) is a file of the project, resolved against the
     * importing file's folder; it lands on the declaration of the name it
     * imports, or on the `export` that publishes it under another one. A
     * library (`"markdown"`) is not followed: its files are not the project's
     * to open.
     */
    imported(name) {
        const file = this.ide.activeFile;
        if (!file || !Path.IsExtension(file, "js")) return null;

        const binding = Source.Symbols(this.sourceOf(file))
                                   .find((s) => s.Kind === "Import" && s.Name === name);
        if (!binding) return null;

        /* A path the runtime accepts: relative to this file, or absolute and
         * inside the project. One that climbs out of the project, or a
         * library's name, is not followed -- a wrong file is worse than none. */
        let from  = binding.From;
        let parts = file.split("/").slice(0, -1);
        const root = this.ide.project + "/";
        if (from.startsWith(root)) {
            from  = from.slice(root.length);
            parts = [];
        } else if (!new Regex(/^\.\.?\//).IsMatch(from)) {
            return null;
        }
        for (const part of from.split("/")) {
            if (part === "..") {
                if (!parts.length) return null;
                parts.pop();
            } else if (part !== "." && part !== "") {
                parts.push(part);
            }
        }
        /* This platform's file when there is one, which is what runs. */
        const target = ProjectFiles.hostFile(parts.join("/"), this.ide.project);
        if (!File.Exists(Path.Join(this.ide.project, target))) return null;

        const syms   = Source.Symbols(this.sourceOf(target));
        const wanted = binding.Parent;
        /* At the top level: a local of the same name inside a function is not
         * what another file can import. */
        const scopes = syms.filter((s) => s.Kind === "Scope");
        const top = (name) => syms.find((s) =>
            (s.Kind === "Class" || s.Kind === "Function" || s.Kind === "Variable") &&
            s.Name === name &&
            !scopes.some((sc) => sc.Line < s.Line && s.Line <= sc.End));
        const declared  = top(wanted);
        const published = syms.find((s) => s.Kind === "Export" && s.Name === wanted);
        /* `export { p as q }` imported as q: the export names p, and p is the
         * declaration worth landing on. */
        const local = published && published.Parent && published.Parent !== wanted
            ? top(published.Parent) : null;
        const at = (wanted === "default" || wanted === "*") ? published
                 : (local || declared || published);
        return { file: target, line: at ? at.Line : 1 };
    }

    /* --- the three lookups ------------------------------------------------- */

    /* A method declared in the file that is open. */
    inActiveFile(name) {
        const file = this.ide.activeFile;
        if (!file || !Path.IsExtension(file, "js")) return null;

        const line = this.symbolLine(this.sourceOf(file), name);
        return line ? { file, line } : null;
    }

    /* A control of the `.form` beside the code being edited. */
    controlNamed(name) {
        const file = this.ide.activeFile;
        if (!file) return null;

        const form = `${file.slice(0, file.length - Path.Extension(file).length)}form`;
        if (!File.Exists(Path.Join(this.ide.project, form))) return null;

        return this.formHolds(form, name) ? { file: form, control: name } : null;
    }

    /*
     * A class of this project, wherever it is declared.
     *
     * **Read every time, and not kept.** An index would have to be thrown away
     * whenever a class is renamed, a file is added or a tab is edited, and
     * getting that wrong sends F12 to a line that no longer declares anything
     * -- a wrong jump, which is the one outcome worse than none. What it costs
     * instead is reading the project's `.js` files, which is what *Find in
     * project* does on every search: 40 files and 20 000 lines for the IDE's own
     * project, once per keypress, and it stops at the first declaration.
     *
     * The files are `Classes`'s listing, so a folder the project invented is
     * covered without this class knowing how a project is laid out -- the same
     * reason every other reader of the tree goes through that one.
     *
     * The first declaration wins: two classes of one name is a project that
     * will not run, and `warnDuplicateClasses` is what says so.
     */
    classNamed(name) {
        for (const file of this.ide.classes.files) {
            if (!Path.IsExtension(file, "js")) continue;
            if (!this.ide.classes.isActiveSource(file)) continue;

            const source = this.sourceOf(file);
            const found  = Source.Symbols(source)
                                      .find((s) => s.Kind === "Class" &&
                                                   s.Name === name);
            if (found) return { file, line: found.Line };
        }
        return null;
    }

    /* --- reading ----------------------------------------------------------- */

    /*
     * What a file of the project says **now**: the tab when one is open on it,
     * the file otherwise.  A method written a moment ago and not yet saved is
     * still a method, which is the same bargain `FormFiles.siblingSource` makes
     * and for the same reason.
     */
    sourceOf(name) {
        const state = this.ide.openTabs.get(name);
        if (state && state.editor) return state.editor.Text;

        const path = Path.Join(this.ide.project, name);
        return File.Exists(path) ? File.Load(path) : "";
    }

    /* The line a method is declared on, or 0. */
    symbolLine(source, name) {
        const found = methodsOf(source).find((s) => s.Name === name);
        return found ? found.Line : 0;
    }

    /* Every method and top-level function a `.js` declares, in the order they
     * are written: what the outline and the go-to-symbol list are made of. */
    symbols(source) {
        return Source.Symbols(source)
            .filter((s) => s.Kind === "Method" || s.Kind === "Function")
            .map((s) => ({ name: s.Name, line: s.Line }));
    }

    /*
     * What a module publishes, each at the line that declares it -- or at its
     * `export`, for a name it re-exports or publishes under another -- in the
     * order they are written: the rows the outline adds for a module. Empty
     * for a script, which publishes everything and so marks nothing.
     */
    exportsOf(source) {
        const syms   = Source.Symbols(source);
        const scopes = syms.filter((s) => s.Kind === "Scope");
        const out    = [];

        for (const e of syms) {
            if (e.Kind !== "Export") continue;
            const local = !e.From && e.Parent
                ? syms.find((s) => (s.Kind === "Class" || s.Kind === "Function" ||
                                    s.Kind === "Variable") && s.Name === e.Parent &&
                                   !scopes.some((sc) => sc.Line < s.Line && s.Line <= sc.End))
                : null;
            out.push({ name: `export ${e.Name}`, line: local ? local.Line : e.Line });
        }
        return out;
    }

    /*
     * Every declaration of every source of the project, in load order and in the
     * order they are written: what *Go to symbol in project* offers.
     *
     * Classes, top-level functions and methods -- the three kinds a name can be
     * declared as. Read on every press and **never kept**, for the reason
     * `classNamed` gives: an index would have to be thrown away whenever a class
     * is renamed, a file is added or a tab is edited, and a jump to a line that
     * no longer declares anything is worse than none. A tab being edited is read
     * live, through `sourceOf`.
     */
    projectSymbols() {
        const out = [];

        for (const file of this.ide.classes.files) {
            if (!Path.IsExtension(file, "js")) continue;
            if (!this.ide.classes.isActiveSource(file)) continue;

            for (const symbol of Source.Symbols(this.sourceOf(file))) {
                if (symbol.Kind !== "Class" &&
                    symbol.Kind !== "Function" &&
                    symbol.Kind !== "Method") continue;

                out.push({ name: symbol.Name, file, line: symbol.Line });
            }
        }
        return out;
    }

    /* Whether a `.form` holds a control of that name, at any depth. */
    formHolds(form, name) {
        let tree;
        try {
            tree = File.LoadJson(Path.Join(this.ide.project, form));
        } catch (e) {
            return false;                      /* unreadable is not an answer */
        }

        const walk = (node) => {
            if (!node) return false;
            if (node.name === name) return true;
            return (node.children || []).some(walk);
        };
        return (tree.children || []).some(walk);
    }

    /* --- going there ------------------------------------------------------- */

    showCode(at) {
        if (!this.ide.openInTab(at.file)) return false;
        if (!this.ide.Editor) return false;

        this.ide.Editor.GotoLine(at.line);
        this.ide.Editor.SetFocus();
        return true;
    }

    /*
     * A control is *selected*, not scrolled to: a `.form` opens in the designer
     * and a designer has no lines. Which is the same answer the project tree
     * gives for a `.form`, and the reason the two halves of a form being one
     * thing is worth anything at all.
     */
    showControl(at) {
        if (!this.ide.openInTab(at.file)) return false;
        if (!this.ide.designing) return false;

        const control = this.ide.designer.allControls()
                            .find((c) => c.Name === at.control);
        if (!control) return false;

        this.ide.designer.select(control);
        return true;
    }
}
