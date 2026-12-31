/*
 * The `.form` a class is built from when it has none of its own.
 *
 * The runtime goes up the parents: a class inherits the methods that use the
 * controls, so it inherits the controls (`form_of_class`, in `bta_form.c`). What
 * reads a project without running it has to go the same way, or it calls every
 * inherited control a name nobody declared.
 */
"use strict";

/* The runtime's own, where the program's chain ends. */
const ROOTS = ["Form", "Component", "Record", "Task", "Object", "Error"];

const HOPS = 32;

/* `<folder>/<Class>`, in the one spelling a path has on this platform. */
const keyOf = (folder, name) => Path.Absolute(Path.Join(folder, name));

/** Which `.form` each class of a program is built from, its parents' included. */
export class Heritage {
    #forms   = new Set();
    #loose   = new Map();   /* class -> a .form no .js beside it owns */
    #parents = new Map();   /* folder/Class -> { Super, Dir, Path, Text } */
    #home    = new Map();   /* class -> its folder/Class */

    /**
     * @param {Array<{path: string, text: string}>} sources every `.js`, by its whole path
     * @param {string[]} forms every `.form`, by its whole path
     */
    constructor(sources, forms) {
        for (const given of forms) {
            const form = Path.Absolute(given);
            this.#forms.add(form);
            const name = Path.Stem(form);
            if (!File.Exists(Path.Join(Path.Parent(form), `${name}.js`)) &&
                !this.#loose.has(name))
                this.#loose.set(name, form);
        }
        for (const { path, text } of sources) {
            let symbols;
            try { symbols = Source.Symbols(text); }
            catch (e) { continue; }            /* the syntax check's finding */

            for (const { Name, Super, From } of Heritage.supers(symbols)) {
                if (!Super) continue;
                const key = keyOf(Path.Parent(path), Name);
                if (this.#parents.has(key)) continue;
                this.#parents.set(key, {
                    Super, Path: path, Text: text,
                    Dir: From ? Path.Parent(keyOf(Path.Parent(path), From)) : "",
                });
                if (!this.#home.has(Name)) this.#home.set(Name, key);
            }
        }
    }

    /**
     * What each class of a file extends, by the name its own file declares:
     * `import { Base as Common }` and `extends Common` is `Base`.
     * @param {object[]} symbols `Source.Symbols` of the file
     * @returns {Array<{Name: string, Super: string, From: string}>} `From` is the
     *   path it was imported from, `""` for a bare name
     */
    static supers(symbols) {
        const from = new Map();
        for (const s of symbols)
            if (s.Kind === "Import" && s.From && s.Parent !== "*") {
                const file = s.From.startsWith("./") || s.From.startsWith("../");
                if (s.Parent !== "default" || file)
                    from.set(s.Name, {
                        Super: s.Parent === "default"
                            ? Path.Stem(ProjectFiles.logicalPath(s.From)) : s.Parent,
                        From: file ? s.From : "",
                    });
            }

        return symbols.filter((s) => s.Kind === "Class" && s.Name).map((s) => ({
            Name: s.Name, Super: s.Super || "", From: "", ...from.get(s.Super),
        }));
    }

    /** Whether a class that extends this may be built from another's `.form`.
     * @param {string} name the class it extends */
    static mayInherit(name) {
        return name !== "" && !ROOTS.includes(name);
    }

    /* The class a file is about and those above it, each with its `.form` or "". */
    *#climb(path) {
        let name = Path.Stem(ProjectFiles.logicalPath(path));
        let key  = keyOf(Path.Parent(path), name);

        for (let hops = 0; hops < HOPS; hops++) {
            const up = this.#parents.get(key);
            yield { Name: name, Class: up,
                    Form: this.#forms.has(`${key}.form`) ? `${key}.form`
                                                         : this.#loose.get(name) || "" };
            if (!up) return;

            /* A bare name is the file's own class, or what one file exports. */
            let next = keyOf(up.Dir || Path.Parent(key), up.Super);
            if (!up.Dir && !this.#parents.has(next) && !this.#forms.has(`${next}.form`))
                next = this.#home.get(up.Super) || next;
            name = up.Super;
            key  = next;
        }
    }

    /**
     * The `.form` the class of a file is built from, its own or the nearest
     * its parents have; `""` when there is none.
     * @param {string} path the `.js`, by its whole path
     */
    formOf(path) {
        for (const at of this.#climb(path)) if (at.Form) return at.Form;
        return "";
    }

    /**
     * The program's classes above a file's, nearest first.
     * @param {string} path the `.js`, by its whole path
     * @returns {Array<{Name: string, Path: string, Text: string, Form: string}>} `Form`
     *   is the one that class is built from, `""` for none
     */
    above(path) {
        const out = [];
        for (const { Name, Class } of [...this.#climb(path)].slice(1))
            if (Class) out.push({ Name, Path: Class.Path, Text: Class.Text,
                                  Form: this.formOf(Class.Path) });
        return out;
    }
}
