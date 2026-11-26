/*
 * The application's info, edited by field.
 *
 * The pair to the raw XML tab, and the two are deliberately different roads:
 * this one edits the common fields for somebody who does not know AppStream,
 * and the tab is where translations (`xml:lang`), screenshots, releases and
 * anything else live. Neither loses what the other wrote -- the DOM keeps what
 * it is not asked about, and this form only touches the primary elements.
 *
 * **The id and the name are shown and not edited.** They are `project.btp`'s
 * -- the window's class, the package's name and what a software centre shows
 * are one identity -- and `Metainfo.write` takes them from the record on
 * every save, so the two files cannot drift while this is the writer. Editing
 * them is Project settings, which renames this file to follow.
 *
 * It works on the parsed document and hands it to `Metainfo` to write, the
 * same bargain `PoForm` makes with `Locale`.
 */
"use strict";

export class MetainfoForm extends Form {

    /*
     * The road the menu takes: the project's metainfo, made when there is none
     * -- which needs an id, because the file is named after it.
     */
    static open(ide) {
        if (!ide.project) return null;

        const config = ide.manifest.read();
        if (!config || !config.Id) {
            Message.Info("This project declares no application id, so it has no application info yet. Set one in Project settings, and this dialog writes the file.");
            return null;
        }

        /* A file made here is in the tree at once, not when the dialog is
         * saved: Cancel is an answer about the fields, and the file it leaves
         * behind is a real one the tree would otherwise not show. */
        let path = Metainfo.find(ide.project);
        if (!path) {
            path = Metainfo.create(ide.project, config);
            ide.listFiles();
        }

        return MetainfoForm.edit(ide, path);
    }

    static edit(ide, path) {
        const dlg = new MetainfoForm();

        dlg.ide    = ide;
        dlg.path   = path;
        dlg.config = ide.manifest.read();

        try {
            dlg.doc = Metainfo.load(path);
        } catch (e) {
            Message.Error("Cannot read {0}:\n{1}", File.Name(path), e.message);
            return null;
        }

        dlg.fill(Metainfo.read(dlg.doc));
        dlg.Modal = true;
        dlg.Show();
        dlg.TxtSummary.SetFocus();
        return dlg;
    }

    fill(f) {
        TxtId.Text       = f.Id;
        TxtName.Text     = f.Name;
        TxtSummary.Text  = f.Summary;
        TxtDesc.Text     = f.Description;
        TxtDevId.Text    = f.DeveloperId;
        TxtDevName.Text  = f.DeveloperName;
        TxtMetaLic.Text  = f.MetadataLicense;
        TxtProjLic.Text  = f.ProjectLicense;
        TxtHome.Text     = f.Homepage;
        TxtBug.Text      = f.Bugtracker;
        TxtCats.Text     = f.Categories;

        LblWhere.Text    = Locale.Text("In {0}, as AppStream metadata: what a software centre and an installer read.", File.Name(this.path));
        LblProblem.Text  = "";
    }

    fields() {
        return {
            Summary:         TxtSummary.Text.trim(),
            Description:     TxtDesc.Text.trim(),
            DeveloperId:     TxtDevId.Text.trim(),
            DeveloperName:   TxtDevName.Text.trim(),
            MetadataLicense: TxtMetaLic.Text.trim(),
            ProjectLicense:  TxtProjLic.Text.trim(),
            Homepage:        TxtHome.Text.trim(),
            Bugtracker:      TxtBug.Text.trim(),
            Categories:      TxtCats.Text.trim(),
        };
    }

    /*
     * Refuses in the dialog and not in a modal: a summary is required, and the
     * sentence belongs next to the fields it is about -- which also makes the
     * refusal something a test can drive.
     */
    save() {
        const fields = this.fields();

        if (!fields.Summary) {
            LblProblem.Text = Locale.Text("A summary is required: it is the line a software centre shows under the name.");
            return;
        }

        Metainfo.write(this.doc, fields, this.config);

        /* The file's name follows the id -- a metainfo called something else
         * is one nothing looks for. */
        const wanted = File.Join(File.Directory(this.path),
                                 Metainfo.fileName(this.config.Id));

        const problems = Metainfo.problems(this.doc, wanted, this.config);
        if (problems.length) {
            LblProblem.Text = problems.join("\n");
            return;
        }

        /* Somebody else's file at the name the id wants is not this one's to
         * replace -- the same refusal `Metainfo.rename` makes. */
        if (wanted !== this.path && File.Exists(wanted)) {
            LblProblem.Text = Locale.Text("{0} already exists, so this file was not moved over it.", File.Name(wanted));
            return;
        }

        Metainfo.save(wanted, this.doc);
        if (wanted !== this.path)
            File.Delete(this.path);

        /* An open tab of the file follows it, or saving that tab would write
         * the old file back beside the new one. */
        this.ide.manifest.metainfoMoved(this.path, wanted);
        this.path = wanted;

        /* The tree lists what is on disk, and the file may be new -- made by
         * `open` a moment ago -- or renamed by the id. */
        this.ide.listFiles();

        this.Close();
    }

    dismiss() { this.Close(); }

    /* --- events ------------------------------------------------------------ */

    BtnSave_Click()   { this.save(); }
    BtnCancel_Click() { this.dismiss(); }

}
