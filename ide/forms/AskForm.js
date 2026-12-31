/*
 * A dialog that asks for a piece of text.
 *
 * The runtime has no primitive for this, and needed none: it is a Bintana form
 * like any other.  GTK4's own dialogs are asynchronous anyway, so the answer
 * arrives by callback and nothing blocks.
 */
"use strict";

export class AskForm extends Form {

    /*
     * AskForm.prompt("New form", "Name:", "Form2", (name) => ...)
     */
    static prompt(title, label, initial, onAccept) {
        const dlg = new AskForm();

        dlg.Text            = title;
        dlg.LblPrompt.Text  = label;
        dlg.TxtValue.Text   = initial || "";
        dlg.onAccept        = onAccept;
        dlg.Modal           = true;

        dlg.Show();
        dlg.TxtValue.SetFocus();
        return dlg;
    }

    /*
     * Only the name selected, after the folder it is offered in.
     *
     * Focusing a field selects all of it, so typing a name over
     * `forms/Form2` replaced the folder too: a new project's second form,
     * named by typing, landed beside `project.btp` while the first sat in
     * `forms/`. A name is what one means to type; the folder stays unless it
     * is taken away on purpose, which is still how a class goes to the root.
     */
    selectName() {
        const text = TxtValue.Text;
        const at   = text.lastIndexOf("/") + 1;
        if (at > 0) TxtValue.Select(at, text.length - at);
        return this;
    }

    accept() {
        const value = TxtValue.Text.trim();
        if (!value) return;          // with no text there is nothing to accept

        this.dismiss();
        /* After closing: whoever answers often opens another dialog. */
        if (this.onAccept) this.onAccept(value);
    }

    dismiss() { this.Close(); }

    /*
     * Enter and Escape are declared in the .form now -- `BtnOk` is `Default`,
     * `BtnCancel` is `Cancel`, and `TxtValue` is `ActivatesDefault`, so Enter in
     * the field presses OK instead of raising `Activate`. What used to be here
     * was a `TxtValue_Activate` calling `accept()` and a `Form_KeyPress`
     * checking for `"Escape"`, the second of which was in seven dialogs
     * character for character.
     */
    BtnOk_Click()      { this.accept(); }
    BtnCancel_Click()  { this.dismiss(); }

}
