/*
 * A list of strings, one per line: a `ComboBox`'s or a `ListBox`'s `Items`
 * edited the way VB's *List* property was, and not as JSON.
 *
 * The grid shows an array as JSON because that is the value, and somebody
 * will want to paste one; but adding a size to examples/flood's combo meant
 * typing `,"Huge (22×22)"` inside the brackets of a one-line field, and a
 * missing quote answered "Unexpected end of JSON input". What comes back
 * from here is written into that field and applied as if it had been typed,
 * so the setter, the validation and the undo entry are the grid's own.
 *
 * **Enter is a new line, not OK**: in a list that is what Enter means, so
 * OK is a click (or Tab to it), and Escape is Cancel.
 */
"use strict";

export class ListForm extends Form {

    /*
     * ListForm.edit("Items", ["Small", "Medium"], (items) => ...)
     */
    static edit(title, items, onAccept) {
        const dlg = new ListForm();

        dlg.Text          = title;
        dlg.TxtItems.Text = (items || []).map(String).join("\n");
        dlg.onAccept      = onAccept;
        dlg.Modal         = true;
        dlg.Show();
        dlg.TxtItems.SetFocus();
        return dlg;
    }

    /** the lines of `text` as a list: blank ones left out, the rest as typed */
    static lines(text) {
        return String(text).split("\n")
            .map((line) => line.endsWith("\r") ? line.slice(0, -1) : line)
            .filter((line) => line.trim() !== "");
    }

    BtnOk_Click() {
        const items = ListForm.lines(TxtItems.Text);

        this.Close();
        /* After closing: whoever answers may open another dialog. */
        if (this.onAccept) this.onAccept(items);
    }

    BtnCancel_Click() { this.Close(); }
}
