/*
 * A shortcut, pressed instead of typed: the field that takes `<Control>s`
 * wanted GTK's spelling of it, which nobody knows by heart.
 *
 * It takes no key of its own but three, all of them bare: Enter accepts, Escape
 * cancels and Tab goes to the buttons. Everything else is the answer, and
 * those three -- or one the desktop keeps, which never arrives -- are written in
 * the field, which stays editable behind this.
 */
"use strict";

/* A modifier on its own is a combination half pressed. */
const HALF_PRESSED = new Regex(/^((Control|Shift|Alt|Super|Meta|Hyper)_[LR]|(Caps|Num|Scroll|Shift)_Lock|ISO_(Level|Next|Prev|Group).*|Mode_switch|Multi_key)$/);
/* A symbol or a digit: GDK writes those in lower case, and `Delete`, `F5` and
 * `KP_7` with a capital. */
const SYMBOL = new Regex(/^([0-9]|[a-z].+)$/);

export class ShortcutForm extends Form {

    /*
     * ShortcutForm.press("<Control>s", (keys) => ...)
     *
     * `now` is what the field holds -- nothing, one or a list -- and the answer
     * is always a list: the new one after those there were, or alone when the
     * person said not to keep them.
     */
    static press(now, onAccept) {
        const dlg = new ShortcutForm();

        dlg.had      = (Array.isArray(now) ? now : [now]).filter(Boolean);
        dlg.key      = "";
        dlg.onAccept = onAccept;

        dlg.ChkKeep.Visible = dlg.had.length > 0;
        dlg.ChkKeep.Text    = Locale.Text("Keep {0} as well",
                                          dlg.had.map(ShortcutForm.said).join(", "));
        dlg.Modal = true;
        dlg.Show();
        dlg.KeyBox.SetFocus();
        return dlg;
    }

    /*
     * A key press as GTK writes a shortcut, `""` for half a one.
     *
     * **Shift is left out of a symbol**, since it is how this keyboard gets to
     * it: Ctrl and `+` is `<Control>plus`, which another layout, where `+` has a
     * key of its own, can press too. A letter keeps it and is written in lower
     * case, whatever Caps Lock says.
     */
    static spec(key, ctrl, shift, alt) {
        if (!key || HALF_PRESSED.IsMatch(key)) return "";
        if (key === "ISO_Left_Tab") key = "Tab";
        if (key.length === 1) key = key.toLowerCase();
        if (key !== "space" && SYMBOL.IsMatch(key)) shift = false;

        return (ctrl ? "<Control>" : "") + (alt ? "<Alt>" : "") +
               (shift ? "<Shift>" : "") + key;
    }

    /* `<Control><Shift>p` as a person reads it. GTK's spelling is for GTK. */
    static said(shortcut) {
        const said = shortcut.replaceAll("<Control>", "Ctrl+")
                             .replaceAll("<Primary>", "Ctrl+")
                             .replaceAll("<Shift>", "Shift+")
                             .replaceAll("<Alt>", "Alt+");

        /* The key itself is written lowercase in the spec -- `<Control>r` -- and
         * read uppercase everywhere a person sees it. */
        const cut = said.lastIndexOf("+");
        return said.slice(0, cut + 1) +
               new Regex(/^[a-z]$/).Replace(said.slice(cut + 1), (c) => c.Value.toUpperCase(), 1);
    }

    /* Which of these are not a shortcut. A scratch button is asked, whose
     * `Shortcut` is read by the same reader as a menu's and a command's. */
    static bad(shortcut) {
        const probe = new Button();
        return (Array.isArray(shortcut) ? shortcut : [shortcut || ""]).filter((key) => {
            try { probe.Shortcut = key; return false; } catch (e) { return true; }
        });
    }

    KeyBox_KeyPress(key, ctrl, shift, alt) {
        if (!ctrl && !alt) {
            if (key === "Tab" || key === "ISO_Left_Tab") return false;
            if (!shift && key === "Escape") return false;     /* the Cancel button's */
            if (!shift && (key === "Return" || key === "KP_Enter")) {
                if (BtnOk.Enabled) this.BtnOk_Click();
                return true;
            }
        }

        const spec = ShortcutForm.spec(key, ctrl, shift, alt);
        if (!spec || ShortcutForm.bad(spec).length) return true;

        this.key      = spec;
        LblKeys.Text  = ShortcutForm.said(spec);
        LblSpec.Text  = spec;
        BtnOk.Enabled = true;
        return true;
    }

    KeyBox_MouseDown() { KeyBox.SetFocus(); }

    BtnOk_Click() {
        const had = ChkKeep.Active ? this.had.filter((k) => k !== this.key) : [];

        this.Close();
        /* After closing: whoever answers may open another dialog. */
        if (this.onAccept) this.onAccept([...had, this.key]);
    }

    BtnCancel_Click() { this.Close(); }
}
