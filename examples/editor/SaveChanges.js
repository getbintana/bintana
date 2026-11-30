/*
 * *Save the changes?* -- three answers, so a form of its own.
 *
 * `Confirm` in `lib/dialog` asks a yes-or-no question, and this one has three
 * answers: save, throw the changes away, or go back to editing. A question
 * with answers of its own is a form like any other -- a `.form` drawn in the
 * designer, `Modal`, and a callback per answer -- and not a primitive the
 * runtime would have to grow.
 *
 * `Cancel: true` on *Cancel* makes Escape and the window's own close button
 * answer it; `Default: true` on *Save* makes Enter answer that. Both are
 * declared in the `.form`, so no key is compared by hand here.
 */
"use strict";

class SaveChanges extends Form {

    /*
     * SaveChanges.Ask(name, onSave, onDiscard)
     *
     * Asks about the document called `name`. `onSave` or `onDiscard` runs
     * after the window has closed -- either may open another window, and one
     * that opens while this is still up opens over a question already
     * answered. *Cancel* runs nothing: the person goes back to the text.
     */
    static Ask(name, onSave, onDiscard) {
        const dlg = new SaveChanges();

        dlg.LblQuestion.Text = Locale.Text("Save the changes to {0}?", name);
        dlg.answers = { save: onSave, discard: onDiscard };
        dlg.Modal   = true;
        dlg.Show();
        dlg.BtnSave.SetFocus();
        return dlg;
    }

    BtnSave_Click()    { this.close("save"); }
    BtnDiscard_Click() { this.close("discard"); }
    BtnCancel_Click()  { this.Close(); }

    close(answer) {
        this.Close();
        const run = this.answers[answer];
        if (run) run();
    }
}
