/*
 * A second component, in a folder of its own: where a file sits says nothing
 * about what its class is called.  It declares none of the statics `Stepper`
 * does.
 */
class Counter extends Component {

    get Value() { return this._value || 0; }

    set Value(v) {
        /* Counts by tens, so a test can tell whose setter ran. */
        this._value = Number(v) || 0;
        Shown.Text = `${this._value}0`;
        this.Emit("Change", this._value);
    }

    Bump_Click() { Bump.Text = "bumped"; this.Value = this.Value + 1; }
}
