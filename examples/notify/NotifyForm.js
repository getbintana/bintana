/*
 * A message over the window that asks nothing, and a spinner over the work.
 *
 * The message is the runtime's `Toast`: `Toast.New("...").Show()` uses the form
 * whose handler is running, the newest replaces the one before it and owns its
 * timer. Nothing here builds that panel.
 *
 * The spinner is this form's `Overlay`: its **first child is the base layer**
 * and gets the whole of the stack; `Busy` floats in the middle. Two things a
 * stack is placed by, and they are the only two:
 *
 *   HAlign / VAlign   where a layer sits -- `Center`/`Center` is a spinner in
 *                     the middle. A layer that says nothing fills the whole
 *                     stack, which is what the base wants and no floater does.
 *   the order         which layer is on top. `Children[0]` is the base;
 *                     `Raise()` and `Lower()` move one, and `Reorder(child, 0)`
 *                     makes a layer *become* the base.
 *
 * X and Y mean nothing in here, and are not saved: a stack is not a drawing
 * surface. That is the one thing to know before drawing one.
 */
class NotifyForm extends Form {

    Form_Open() {
        Toast.New("Loaded 214 contacts").Show();
    }

    BtnSave_Click() {
        Toast.New("Saved {0}", this.TxtName.Text).Show();
    }

    BtnDelete_Click() {
        Toast.New("Contact deleted").Show();
    }

    /*
     * The spinner spins only while it shows -- `Active` is the property, and
     * leaving it on behind a hidden layer is work nobody sees. A timer is not
     * a handler, so the error names the form it belongs to.
     */
    BtnSend_Click() {
        Busy.Visible = true;
        Spn.Active   = true;

        Timer.After(1500, () => {
            Spn.Active   = false;
            Busy.Visible = false;
            Toast.New("The server did not answer").Error().Show(this);
        });
    }
}
