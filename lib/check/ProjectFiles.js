/*
 * The files a project is made of, and the pair a form travels in.
 *
 * This is the half of the IDE's `Classes` that the check needs, with no project
 * tree, no components and no `ide`: a root path, a walk that skips hidden names,
 * and the sibling lookup that says which `.form` belongs to a `.js`.
 *
 * Paths are project-relative and use `/`, the spelling the `.form` loader, the
 * runtime's messages and the findings all use. Nothing here reads or parses a
 * file; `sources()` is the one door that does, and a caller that wants every
 * source reads it once.
 */
"use strict";

/* The file next to this one with another extension, or the path unchanged when
 * it already has it. A form is two files that travel together, so this is the
 * only pairing rule there is. Cut and not joined: `Path.Join` answers with the
 * platform's separator, and on Windows `ui\Base.form` is not in a list that
 * says `ui/Base.form`. */
function sibling(file, ext) {
    const before = file.slice(0, file.length - Path.Name(file).length);
    return `${before}${Path.Stem(file)}.${ext}`;
}

export class ProjectFiles {

    /** @param {string} root the project directory, absolute or relative */
    constructor(root) {
        this.root = String(root || "");
        this.files = [];                 /* relative, `/`-separated */
    }

    /*
     * The platform a `Foo.<platform>.js` file names, or "" for an ordinary
     * file. The runtime's rule (`bta_project.c`): only the running build's
     * variant is loaded, and a plain file is not loaded when its host variant
     * exists beside it.
     */
    static platformOf(file) {
        if (!Path.IsExtension(file, "js")) return "";

        const stem = Path.Stem(file);
        const dot  = stem.lastIndexOf(".");
        if (dot <= 0) return "";

        const tag = stem.slice(dot + 1);
        return ["linux", "windows", "macos"].includes(tag) ? tag : "";
    }

    /* The path with its platform tag removed: `Foo.windows.js` -> `Foo.js`. */
    static logicalPath(file) {
        const tag = ProjectFiles.platformOf(file);
        if (!tag) return file;

        const name   = Path.Name(file);
        const stem   = Path.Stem(file);
        const base   = stem.slice(0, stem.length - tag.length - 1);
        const before = file.slice(0, file.length - name.length);
        return before + base + ".js";
    }

    /* `Foo.<host>.js` beside `Foo.js`, or "" when there is no host or the file
     * is not a plain `.js`. */
    static hostVariant(file) {
        const host = String(Environment.Platform || "");
        if (!host || !Path.IsExtension(file, "js") ||
            ProjectFiles.platformOf(file))
            return "";

        const name   = Path.Name(file);
        const stem   = Path.Stem(file);
        const before = file.slice(0, file.length - name.length);
        return before + stem + "." + host + ".js";
    }

    /* The file this name means here: `Foo.<host>.js` when it is there, and the
     * file itself otherwise -- what `sources` and an `import` load. */
    static hostFile(file, root) {
        const variant = ProjectFiles.hostVariant(file);
        if (!variant) return file;

        const path = Path.IsAbsolute(variant)
                         ? variant
                         : Path.Join(String(root || ""), variant);
        return File.Exists(path) ? variant : file;
    }

    /* Whether the running build loads this file. */
    static isActive(file, root) {
        const tag = ProjectFiles.platformOf(file);

        if (tag) return tag === String(Environment.Platform || "");
        return ProjectFiles.hostFile(file, root) === file;
    }

    /* Walks the project and keeps every file, hidden entries aside. A folder is
     * part of the project; only a leading dot is the repository's own, and a
     * folder with its own `project.btp` is a project of its own -- the
     * `privileged` helper is one -- not a folder of this one. */
    scan() {
        this.files = [];
        if (!this.root) return this.files;
        this.#walk("");
        return this.files;
    }

    #walk(folder) {
        const here = folder ? Path.Join(this.root, folder) : this.root;

        for (const name of Directory.List(here)) {
            if (name.startsWith(".")) continue;

            const rel = folder ? `${folder}/${name}` : name;

            if (File.IsDir(Path.Join(this.root, rel))) {
                /* A directory with its own manifest is a project of its own --
                 * the `privileged` helper is one -- and not a folder of this
                 * project's sources. */
                if (File.Exists(Path.Join(this.root, rel, "project.btp")))
                    continue;
                this.#walk(rel);
            } else {
                this.files.push(rel);
            }
        }
    }

    /* The `.form` a `.js` stands for, or null. The `.form` itself answers for
     * itself, the way `Classes.formOf` does. */
    formOf(file) {
        if (!file || !this.files.includes(file)) return null;
        if (!Path.IsExtension(file, "js") && !Path.IsExtension(file, "form"))
            return null;

        const form = sibling(file, "form");
        return this.files.includes(form) ? form : null;
    }

    /* The files the running build loads, and every `.js` of those as text. */
    isActive(file) {
        return ProjectFiles.isActive(file, this.root);
    }

    activeFiles() {
        return this.files.filter((file) => this.isActive(file));
    }

    /* Every active `.js` of the project, as `{ path, text }`, in the order the
     * walk found them. One read each: ownership and the syntax check share it. */
    sources() {
        const out = [];

        for (const file of this.activeFiles())
            if (Path.IsExtension(file, "js")) {
                let text = "";
                try { text = File.Load(Path.Join(this.root, file)); }
                catch (e) { continue; }     /* a half-written file is not this pass's */
                out.push({ path: file, text });
            }
        return out;
    }
}
