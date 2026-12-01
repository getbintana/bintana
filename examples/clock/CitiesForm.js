/*
 * Which cities the clock shows: every zone the time zone database lists on
 * the left, the clock's own on the right.
 *
 * `Zone.List()` is the places a person picks -- some four hundred, sorted --
 * and `Zone.Info(id)` says where each one is: its country's English name and
 * the table's note on what it covers. The search runs over the city, the
 * country and the note with `Locale.Contains`, so `sao paulo` finds
 * `America/Sao_Paulo` and `brasil` finds nothing while `brazil` does.
 *
 * Local time is the empty id, always first and never taken out: a desk clock
 * that cannot show the desk's own time is a puzzle.
 */
"use strict";

class CitiesForm extends Form {

    /* CitiesForm.Ask(chosen, onKeep): `chosen` is the clock's list of ids;
     * `onKeep(list)` runs with the new one when the person keeps it. */
    static Ask(chosen, onKeep) {
        const dlg = new CitiesForm();
        dlg.mine   = chosen.slice();
        dlg.onKeep = onKeep;
        dlg.all    = Zone.List().map((id) => {
            const info = Zone.Info(id);
            return { id, label: `${ClockForm.city(id)}, ${info.CountryName}`,
                     search: `${id.split("_").join(" ")} ${info.CountryName} ${info.Comment}` };
        });
        dlg.LblVersion.Text = Locale.Text("time zone database {0}", Zone.Version || "?");
        dlg.Modal = true;
        dlg.refill();
        dlg.showMine();
        dlg.Show();
        dlg.TxtFind.SetFocus();
        return dlg;
    }

    refill() {
        const needle = TxtFind.Text.trim();
        this.shown = this.all.filter((z) => !needle || Locale.Contains(z.search, needle));
        LstAll.Items = this.shown.map((z) => z.label);
    }

    showMine() {
        LstMine.Items = this.mine.map((id) => id ? ClockForm.city(id)
                                                  : Locale.Text("Here ({0})", ClockForm.city(Zone.Local)));
    }

    TxtFind_Change() { this.refill(); }
    LstAll_Activate() { this.BtnAdd_Click(); }
    LstMine_Activate() { this.BtnRemove_Click(); }

    BtnAdd_Click() {
        const z = this.shown[LstAll.Index];
        if (!z || this.mine.includes(z.id)) return;
        this.mine.push(z.id);
        this.showMine();
    }

    BtnRemove_Click() {
        if (LstMine.Index <= 0) return;           /* here stays */
        this.mine.splice(LstMine.Index, 1);
        this.showMine();
    }

    BtnOk_Click() {
        this.Close();
        if (this.onKeep) this.onKeep(this.mine);
    }

    BtnCancel_Click() { this.Close(); }
}
