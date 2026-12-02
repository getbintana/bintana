/*
 * What the name under the pointer is, once the pointer rests on it.
 *
 * The completion popup answers *what can I write here* and the call hint *what
 * goes in this call*; this answers the third question, which is asked with the
 * pointer and not with the keyboard: **what is this**. It is the half a person
 * reaches for on a name that is already written and whose description they
 * have forgotten.
 *
 * **It is a dwell and not a popup per pixel.** `MouseMove` arrives for every
 * pixel, so the answer is armed 400 ms after the pointer stops and disarmed by
 * any movement, a leave, a click or a key -- which is what keeps a tooltip
 * from following the hand around a file. `Editor.PositionAt` says which
 * character is under the point, and `Completion.topic` says what it is;
 * nothing here parses anything.
 *
 * **`Autohide` is off, unlike most popovers**, because an autohide one takes
 * the keyboard: the pointer may be resting over a name while the person goes
 * on typing, and the whole point is that the editor keeps the keys.
 *
 * **While a program is stopped, the question is the value and not the name.**
 * The expression under the pointer -- `total`, `client.address.city`,
 * `this.Ok.Text` -- is asked of the debugger where the selected frame stands
 * (`Debugger.peek`), and the tooltip shows `name = value` when the answer
 * comes. One that cannot be answered there (a keyword, a name out of scope)
 * falls back to what it is, the tooltip of a program that is not running.
 * The answer is asynchronous, so the pointer may have moved: an answer for a
 * word that is no longer the one wanted is dropped.
 */
export class Tooltip {
    constructor(ide) {
        this.ide   = ide;
        this.label = null;
        this.timer = null;
        this.at    = "";
    }

    get visible() { return !!(this.label && Popover.IsOpen(this.label)); }

    /* The pointer moved over `ed`: what was open goes away and the dwell
     * starts over. */
    hovered(ed, x, y) {
        this.close();
        if (!ed)
            return;
        this.timer = Timer.After(400, () => {
            this.timer = null;
            this.show(ed, x, y);
        });
    }

    /*
     * The pointer left the editor, and there are two of these.
     *
     * **The one that matters is the real one**: hover a word, walk out
     * quickly, and the dwell is still armed with the last point it saw --
     * without this it fires a moment later and a tooltip appears at the edge
     * for a pointer that is somewhere else. `close` stops the timer.
     *
     * **The other one is the popover's own opening.** It maps under the
     * pointer for an instant while GTK places it, the editor is sent a
     * `leave` for that instant, and a handler that closed on it killed the
     * tooltip in its own frame -- `Visible` true, 168 characters of label,
     * and nothing on screen. A real leave never arrives with the popover up:
     * any movement back over the editor closes it through `hovered` first.
     */
    left() {
        if (this.visible)
            return;
        this.close();
    }

    stop() {
        if (this.timer) {
            this.timer.Stop();
            this.timer = null;
        }
    }

    /* The identifier under that position, or `""`. The line is cut by code
     * points because `Column` counts characters, as an emoji being one. */
    wordUnder(ed, at) {
        const line  = (ed.Text.split("\n")[at.Line - 1] || "");
        const chars = Array.from(line);
        let   from  = Math.max(0, Math.min(chars.length, at.Column - 1));
        let   to    = from;
        const part  = (c) => new Regex(/[\w.]/).IsMatch(c);

        while (from > 0 && part(chars[from - 1])) from--;
        while (to < chars.length && part(chars[to])) to++;

        return new Regex(/^\.+|\.+$/g).Replace(chars.slice(from, to).join(""), "");
    }

    show(ed, x, y) {
        let at = null;
        try { at = ed.PositionAt(x, y); } catch (e) { at = null; }
        if (!at)
            return this.close();

        const word = this.wordUnder(ed, at);
        const dbg  = this.ide.debugger_;

        if (word && dbg && dbg.halted) {
            this.peekWord = word;
            dbg.peek(word, (msg) => {
                if (this.peekWord !== word) return;        /* the pointer moved on */
                this.peekWord = "";
                if (!msg.failed)
                    return this.open(ed, x, y, word, this.valueMarkup(word, msg.value));
                this.describe(ed, x, y, word);
            });
            return;
        }
        this.describe(ed, x, y, word);
    }

    /* What a name is, from the completion's reference: the tooltip of a
     * program that is not stopped, and of a word the stopped one cannot
     * answer. */
    describe(ed, x, y, word) {
        const info = word ? this.ide.completion.topic(word) : null;
        if (!info)
            return this.close();
        this.open(ed, x, y, word, this.markup(info));
    }

    /* `name = value`, the value as the runtime rendered it -- one level of an
     * object, a quoted string -- cut where a tooltip stops being one. */
    valueMarkup(word, value) {
        const text = String(value);
        const cut  = text.length > 600 ? `${text.slice(0, 600)}…` : text;
        return `<b>${Text.EscapeMarkup(word)}</b> = <tt>${Text.EscapeMarkup(cut)}</tt>`;
    }

    open(ed, x, y, word, markup) {
        if (!this.label) {
            this.label = new Label();
            this.label.Markup = true;
            this.label.Wrap   = true;
            this.label.Width  = 360;
        }
        this.label.Text = markup;
        this.at = word;
        try {
            Popover.Show(this.label, ed, {
                Rect: { X: x, Y: y, Width: 1, Height: 1 },
                Position: "Top", Autohide: false,
            });
        } catch (e) {
            /* Not on screen -- a tab being switched, a window going: nothing
             * to point at and nothing to report. */
            this.close();
        }
    }

    /* The title and the signature in bold, the description as the words it
     * says -- the reference's own markdown is characters to this control, and
     * a tooltip that reads `**which is not a selection**` is worse than none. */
    markup(info) {
        const head = `<b>${Text.EscapeMarkup(info.Title)}</b>` +
                     (info.Signature ? ` ${Text.EscapeMarkup(info.Signature)}` : "");
        const linked = new Regex(/\[([^\]]*)\]\([^)]*\)/).Replace(info.Doc || "", "$1");
        const doc    = new Regex(/\*\*|`/).Replace(linked, "");
        if (!doc)
            return head;
        const lines = doc.split("\n").map((l) => Text.EscapeMarkup(l.trim())).filter((l) => l);
        return `${head}\n${lines.join("<br/>")}`;
    }

    close() {
        this.stop();
        this.at = "";
        if (this.peekWord) {
            this.peekWord = "";
            if (this.ide.debugger_) this.ide.debugger_.unpeek();
        }
        if (this.label && Popover.IsOpen(this.label))
            Popover.Close(this.label);
    }
}
