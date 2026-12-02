/*
 * Exporting a project: the whole directory as one `.tar` beside it, and the
 * build context a Flatpak is built from.
 *
 * Two answers, two menu items: `run` hands the tree to somebody, or keeps a
 * copy of one, without either end needing the IDE to do it. `package` is the
 * step after that -- the metainfo, the desktop entry, the icon, a copy of the
 * project and the manifest, in a folder `flatpak-builder` reads. `lib/package`
 * owns what each one says and every refusal; this is the menu, the chooser and
 * the sentence afterwards.
 *
 * **Plain tar and nothing else**, for the tree. A Bintana project is text
 * -- `.form`, `.js`, `.po`, `.css`, a handful of SVGs -- so what an archive of
 * one is *for* is holding the tree together, and which compressor to use is a
 * question nobody asked. One format is one code path, one filter in the chooser
 * and one sentence here; a menu of them would be three of each and the same
 * file at the end.
 *
 * It is also the first caller of `Dialog.SaveFile`, and reads the way that call
 * was meant to: a name to suggest, a folder to start in, and a filter whose
 * label is the caller's own prose.
 */
"use strict";

export class Exporter {

    /** @param {MainForm} ide */
    constructor(ide) {
        this.ide = ide;
    }

    /*
     * The project's folder name. It is both what the archive is called and the
     * single directory the archive holds -- see `write` for why the second one
     * matters more than the first.
     */
    get name() { return Path.Name(this.ide.project); }

    run() {
        const ide = this.ide;
        if (!ide.project) {
            Toast.New("Open a project first.").Show(ide);
            return;
        }

        /*
         * Asked before trying rather than after failing, so "tar is not
         * installed" is a sentence and not three error lines -- the same bargain
         * `msgmerge` makes in Translations.
         */
        if (!Application.HasCommand("tar")) {
            Message.Error("tar is not installed, so there is nothing to export with.");
            return;
        }

        /* A .form and its .js travel together, and an archive of what is on disk
         * while something is unsaved hands over a project other than the one on
         * screen. The same reason Run saves first. */
        ide.saveAllDirty();

        Dialog.SaveFile(Locale.Text("Export project"), {
            /* Beside the project and not inside it: `write` refuses inside, so
             * starting there would be offering a folder it will not accept. */
            Folder:  Path.Parent(Path.Absolute(ide.project)),
            Name:    `${this.name}.tar`,
            Filters: [[Locale.Text("tar archives"), "*.tar"],
                      [Locale.Text("All files"), "*"]],
        }, (path) => this.write(path));
    }

    /*
     * The Flatpak build context, in a folder the person chooses. The suggested
     * place is beside the project: a build context inside the tree it copies is
     * a folder that is both source and output, and the copy would carry the
     * last build's.
     *
     * The output is one directory named after the project and not `<parent>`
     * itself: a person choosing their projects folder gets
     * `Notes-flatpak/` rather than five packaging files dropped among their
     * projects.
     */
    package() {
        const ide = this.ide;
        if (!ide.project) {
            Toast.New("Open a project first.").Show(ide);
            return;
        }

        /*
         * **The application info comes before the folder.** A package is
         * described by `<id>.metainfo.xml`, and a project has none until
         * Application info is opened -- so the chooser used to come first and
         * the refusal only after a folder was picked. `MetainfoForm.open`
         * writes a minimal file at once, which is the door the sentence opens.
         */
        if (!Metainfo.find(ide.project)) {
            Message.Info("A Flatpak package is described by the project's application info, and this project has none yet. Fill it in and save it, then choose Package for Flatpak again.");
            ide.editMetainfo();
            return;
        }

        /* The package copies what is on disk, so an unsaved form would ship a
         * different program than the one on screen -- the same reason Run and
         * Export save first. */
        ide.saveAllDirty();

        Dialog.OpenFolder(Locale.Text("Package for Flatpak"), {
            Folder: Path.Parent(Path.Absolute(ide.project)),
        }, (dir) => this.writePackage(dir));
    }

    /*
     * The half a test can reach, `write`'s counterpart. Every refusal is
     * `Package.Write`'s and arrives as a sentence: a project with no id, a
     * metainfo that disagrees with `project.btp`, no icon.
     */
    writePackage(chosen) {
        const out = Path.Join(Path.Absolute(chosen), `${this.name}-flatpak`);

        let written;
        try {
            written = Package.Write(Path.Absolute(this.ide.project), out);
        } catch (e) {
            Message.Error("{0}", e.message);
            this.ide.alert(e.message, { Urgency: "High" });
            return null;
        }

        this.ide.log(Locale.Text("Packaged {0}\n", written.Manifest));
        /* The next step, where a command line is copied from: the manifest is
         * a build context, and `flatpak-builder` is what reads it. */
        this.ide.log(`> flatpak-builder ${written.Manifest}\n`);
        this.ide.notify(Locale.Text("Packaged the build context in {0}", out));
        return written;
    }

    /*
     * The half that does the work, and the half a test can reach: the chooser
     * is a separate modal surface nothing can close from JS, so everything worth
     * asserting lives on this side of it.
     */
    write(chosen) {
        const project = Path.Absolute(this.ide.project);
        const parent  = Path.Parent(project);

        /* A name with no extension gets the one the filter promised: an archive
         * not called `.tar` is a file nothing recognises. An extension somebody
         * did choose is theirs and stays -- including a wrong one, which is a
         * choice and not a slip. */
        const out = Path.Extension(chosen) ? chosen : `${chosen}.tar`;
        const abs = Path.Absolute(out);

        /*
         * Writing the archive inside the tree it archives is refused rather than
         * worked around. It would not *fail*: GNU tar notices the file it is
         * writing and skips it, so what comes out is an archive quietly missing
         * something, and every later export packs the earlier ones. Refusing is
         * the only answer that does not leave a growing pile of tars in a source
         * tree.
         */
        if (Path.Within(abs, project)) {
            /* One literal, however long: joined with `+` only the first piece is
             * extracted, and the IDE's own lint says so -- which is how this
             * line was found. */
            Message.Error("Choose a folder outside the project: an archive written inside it would be archiving itself.");
            return;
        }

        /*
         * `-C parent name`, never the project's path: what the archive *holds*
         * has to be one directory named after the project. Handed the path, tar
         * would store the components leading to it, and unpacking it would spill
         * a tree over whoever's current directory -- the difference between an
         * archive somebody can open and one that is a small accident.
         */
        const args = Exporter.tar();
        args.push("-cf", abs, "-C", parent, this.name);

        this.ide.log(`> ${args.join(" ")}\n`);
        Exec.Run(args,
                 (line) => this.ide.log(`${line}\n`),
                 (code) => this.finished(code, abs));
    }

    /*
     * The command line's start for this machine's `tar`: `[tar]`, or
     * `[tar, "--force-local"]` where that tar needs it.
     *
     * **Which tar it is decides, not which system.** A Windows path starts
     * with `C:`, which GNU tar reads as a host to reach over the network unless
     * told `--force-local`. But the `tar` a Windows machine has is the one in
     * `System32`, which is bsdtar: it reads `C:` as a drive and **refuses**
     * `--force-local` as an option it does not know. So Export failed on every
     * Windows without MSYS or Git's shell ahead of it on the `PATH` -- which is
     * every Windows a new user has -- while the suite, which runs under MSYS,
     * saw GNU tar and passed. The tar is asked once, and remembered.
     */
    static tar(command = "tar") {
        if (Environment.OS !== "Windows") return [command];

        Exporter.flavours = Exporter.flavours || new Map();
        if (!Exporter.flavours.has(command)) {
            let gnu = false;
            try {
                const r = Exec.Wait([command, "--version"], { Timeout: 5000 });
                gnu = String(r.Output).includes("GNU tar");
            } catch (e) { /* not there: `run` says so before it gets here */ }
            Exporter.flavours.set(command, gnu);
        }
        return Exporter.flavours.get(command) ? [command, "--force-local"] : [command];
    }

    finished(code, path) {
        if (code !== 0) {
            /* What tar reported is already in the console, which is where a
             * message this short has to point. */
            const said = Locale.Text("tar failed ({0}); the console says what it reported.", code);
            Message.Error(said);
            this.ide.alert(said, { Urgency: "High" });
            return;
        }
        this.ide.log(Locale.Text("Exported {0}\n", Path.Name(path)));
        this.ide.notify(Locale.Text("Exported to {0}", path));
    }
}
