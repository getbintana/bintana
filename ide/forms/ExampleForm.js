/*
 * The examples that come with the runtime, offered from the welcome page and
 * the File menu.
 *
 * **What it opens is a copy.** The examples are installed beside the IDE
 * (`<prefix>/share/bintana/examples`), under a prefix nobody writes to, so the
 * first save of an example opened in place failed; and in the source tree they
 * are the repository's own, where a stray drag and a save edit them for real.
 * The copy goes in the folder New project uses, named after the example, and
 * is an ordinary project from then on.
 *
 * **Where they are is asked, not assumed.** The examples sit beside `lib/` in
 * every layout the runtime has -- the tree, an install, the Windows zip -- so
 * the folder is found from where a shipped library is (`Application.
 * LibraryPath`), and from the IDE's own directory before that. With neither,
 * `folder()` answers `""` and the IDE does not offer the command at all.
 *
 * **They are offered in the order they are read**, chapter by chapter, from
 * `examples/tour.json` -- the file `examples/README.md` is written from, so
 * GitHub and the IDE show one tour. Each row says its level; selecting a
 * chapter says what the chapter is about. A folder the tour does not name
 * still opens, under a last chapter of its own, and without a readable tour
 * the list is the folders in alphabetical order with `hello` first, which is
 * what it was before there was one.
 */
"use strict";

export class ExampleForm extends Form {

    /* The examples folder this installation has, or `""`. */
    static folder() {
        const places = [File.Join(File.Directory(Application.Directory), "examples")];
        const lib = Application.LibraryPath("dialog");
        if (lib) places.push(File.Join(File.Directory(File.Directory(lib)), "examples"));

        for (const dir of places)
            if (File.IsDir(dir) && ExampleForm.list(dir).length) return File.Absolute(dir);
        return "";
    }

    /* Every example in `dir`: a folder with a `project.btp`, its name and what
     * it says it is. A manifest that does not read is left out rather than
     * offered broken. */
    static list(dir) {
        const out = [];
        for (const name of Directory.List(dir).sort()) {
            const path = File.Join(dir, name);
            const btp  = File.Join(path, "project.btp");
            if (!File.IsDir(path) || !File.Exists(btp)) continue;

            let config;
            try { config = File.LoadJson(btp); } catch (e) { continue; }
            out.push({ name, path,
                       description: typeof config.description === "string"
                                    ? config.description : "",
                       console: typeof config.main === "string" });
        }
        return out;
    }

    /*
     * ExampleForm.chapters(dir, examples) -> [{ title, about, examples }]
     *
     * The tour as this run reads it: titles, the chapter's text and the level
     * names in the catalogue in use when the tour has them, English
     * otherwise. `examples` is what `list(dir)` found; each one gets its
     * `level`, and a chapter keeps only the examples that are there.
     */
    static chapters(dir, examples) {
        let tour = null;
        try { tour = File.LoadJson(File.Join(dir, "tour.json")); } catch (e) { tour = null; }

        const byName = new Map(examples.map((e) => [e.name, e]));
        if (!tour || !Array.isArray(tour.chapters)) {
            const all = examples.slice();
            const hello = all.findIndex((e) => e.name === "hello");
            if (hello > 0) all.unshift(...all.splice(hello, 1));
            return [{ title: Locale.Text("Examples"), about: "", examples: all }];
        }

        const said = (words) => ExampleForm.said(words);
        const out  = [];
        const used = new Set();
        for (const ch of tour.chapters) {
            const list = [];
            for (const entry of ch.examples || []) {
                const ex = byName.get(entry.name);
                if (!ex || used.has(ex.name)) continue;
                used.add(ex.name);
                const names = tour.levels && tour.levels[entry.level];
                ex.level = names ? said(names) : "";
                list.push(ex);
            }
            if (list.length)
                out.push({ title: said(ch.title), about: said(ch.about), examples: list });
        }
        const rest = examples.filter((e) => !used.has(e.name));
        if (rest.length) out.push({ title: Locale.Text("Other examples"), about: "", examples: rest });
        return out;
    }

    /* `{ en: …, es: … }` in the language of the catalogue in use: `es_AR` asks
     * for `es` when the tour has no `es_AR`, and English answers last. */
    static said(words) {
        if (!words || typeof words !== "object") return typeof words === "string" ? words : "";
        const current = Locale.Current;
        const lang = current.split("_")[0];
        return words[current] || words[lang] || words.en || "";
    }

    /* A folder under `base` that does not exist yet: the example's name, then
     * `-2`, `-3` -- a second copy of `hello` must not land on the first. */
    static freshTarget(base, name) {
        let target = File.Join(base, name);
        for (let n = 2; File.Exists(target); n++) target = File.Join(base, `${name}-${n}`);
        return target;
    }

    /*
     * ExampleForm.ask(folder, base, onOpened)
     *
     * `onOpened(dir)` runs with the copy once it is written. Answers the
     * dialog, which `tests/ide` drives.
     */
    static ask(folder, base, onOpened) {
        const dlg = new ExampleForm();

        dlg.base     = base;
        dlg.onOpened = onOpened;
        dlg.chapters = ExampleForm.chapters(folder, ExampleForm.list(folder));
        /* In the tour's order: the flat list is what `chosen()` and a test
         * look an example up in. */
        dlg.examples = [];
        for (const ch of dlg.chapters) dlg.examples.push(...ch.examples);
        dlg.Modal    = true;

        dlg.fill();
        /* **The one every tutorial starts from is selected**: the first of the
         * first chapter, which is `hello`. */
        if (dlg.examples.length) dlg.TreeExamples.Key = dlg.examples[0].name;
        dlg.describe();

        dlg.Show();
        dlg.TreeExamples.SetFocus();
        return dlg;
    }

    /* A node per chapter, numbered as the README numbers it, and under it a
     * row per example that says its level -- and that it has no window. */
    fill() {
        TreeExamples.Clear();
        this.chapters.forEach((ch, i) => {
            const key = `chapter:${i}`;
            TreeExamples.Add(key, this.chapters.length > 1 ? `${i + 1}. ${ch.title}` : ch.title);
            for (const ex of ch.examples) {
                const row = ex.level ? `${ex.name} · ${ex.level}` : ex.name;
                TreeExamples.Add(ex.name, ex.console ? Locale.Text("{0} (console)", row) : row, key);
            }
        });
    }

    /* The chapter selected, or `null` when the selection is an example. */
    chapter() {
        const key = TreeExamples.Key;
        return key.startsWith("chapter:") ? this.chapters[Number(key.slice(8))] || null : null;
    }

    chosen() {
        const key = TreeExamples.Key;
        return this.examples.find((e) => e.name === key) || null;
    }

    /* Select an example by its folder's name; answers whether there is one. */
    select(name) {
        if (!TreeExamples.Exists(name)) return false;
        TreeExamples.Key = name;
        return true;
    }

    /* What the selected one is, and where its copy will go: said before
     * accepting, as New project says the folder it will create. A chapter
     * says what it is about, and opens nothing. */
    describe() {
        const ex = this.chosen();
        const ch = ex ? null : this.chapter();

        LblExAbout.Text = ex
            ? (ex.description || Locale.Text("No description."))
            : ch ? ch.about : "";
        LblExWhere.Text = ex
            ? Locale.Text("Will copy it to {0}", ExampleForm.freshTarget(this.base, ex.name))
            : "";
        LblExWhere.Tooltip = LblExWhere.Text;
        BtnExOpen.Enabled  = ex !== null;
    }

    accept() {
        const ex = this.chosen();
        if (!ex) return;

        if (!MainForm.readyBase(this.base)) {
            Message.Error("The base folder does not exist:\n{0}", this.base);
            return;
        }
        const target = ExampleForm.freshTarget(this.base, ex.name);
        try {
            Directory.Copy(ex.path, target);
        } catch (e) {
            Message.Error("Could not copy {0} to {1}:\n{2}", ex.name, target, e.message);
            return;
        }

        this.Close();
        if (this.onOpened) this.onOpened(target);
    }

    /* --- events ------------------------------------------------------------ */

    TreeExamples_Select()   { this.describe(); }
    TreeExamples_Activate() { this.accept(); }

    BtnExOpen_Click()   { this.accept(); }
    BtnExCancel_Click() { this.Close(); }
}
