/*
 * The names a file uses, checked while it is being written.
 *
 * **This is not a live syntax check, and refusing to be one is the design.**
 * `TabSet.checkSyntax` runs on save and says why: *half a line is not a syntax
 * error, and an editor that says so while one is still typing it is an editor
 * nobody leaves switched on*. That argument is right and a debounce does not
 * answer it -- one pauses in the middle of an expression all day.
 *
 * What it does answer is a different question. `this.Lbl.Txt = "hola"` is not
 * half-written: it parses, it runs, the label never changes and **nothing says
 * so, ever** -- the assignment lands on the widget as an ordinary JavaScript
 * property and the runtime has no opinion about it. Measured, along with its
 * neighbours: an enum value is refused with a sentence naming the valid ones, a
 * number is refused by type, and a *name* is accepted in silence. The line
 * between them is exact. The runtime validates the value and never the name.
 *
 * So the one thing a caret-side check can be trusted with is names, and the
 * reason is that a name is a **finished fact** about a control the `.form` next
 * door already describes: nothing has to be inferred, parsed or guessed.
 *
 * Two checks, and both are lookups -- `Names` has them, because the project
 * pass runs the same two over files nobody has open:
 *
 *     this.Btn.Txt       Btn is a Button, and a Button has no Txt
 *     Btn_Clik()         Btn is a Button, and a Button does not raise Clik
 *
 * **What is under the caret is never reported.** That is the whole answer to the
 * objection above, and it generalises past this class: a diagnostic about the
 * token the cursor is inside is a diagnostic about something still being typed.
 * `this.Lbl.Te` with the caret at the end is a word half written; the same text
 * with the caret on another line is a mistake.
 *
 * **And a name nothing declares**, which is the same kind of finished fact
 * read from the other side: `helpr()` compiles, and the compiler already knows
 * the name is free in this file (`Source.FreeNames`); whether anything
 * else in the program publishes it is the completion's own cache of every
 * file, open tabs included. `Names.unresolved` asks both, under the same caret
 * rule -- a word half typed is not a misspelling yet.
 *
 * **Nothing here is inferred.** Every lookup is `Completion`'s -- `controls()`,
 * `typeOf()`, `sample()` -- which is the class that already answers *what is
 * this control and what does it really have*, once per form and cached. A
 * second copy of that would be a second answer to drift from the first.
 *
 * Prior art: this is the shape of what Visual Basic did with `Option Explicit`
 * and of what Delphi's compiler does for free, in a language that has no
 * compiler to do it. VS Code's TypeScript service does far more and needs a type
 * system to do it; this needs none, because the `.form` is the type declaration.
 */
"use strict";

/*
 * How long a pause means *stopped typing*.
 *
 * 400 ms is what editors converged on -- long enough that a burst of typing
 * costs one pass and not one per keystroke, short enough that the answer feels
 * like it was there already. The work is regular expressions over one file, so
 * the number is about the *feel* of it and not about the cost.
 */
const LIVE_PAUSE = 400;

export class Live {

    /** @param {MainForm} ide */
    constructor(ide) {
        this.ide   = ide;
        this.timer = null;
    }

    /* --- when it runs -------------------------------------------------------- */

    /*
     * A keystroke. The pass is put off rather than run, and a pass already put
     * off is put off again: what is wanted is the pause, not the keystroke.
     */
    typed() {
        if (this.timer) this.timer.Stop();
        this.timer = Timer.After(LIVE_PAUSE, () => this.pass());
    }

    /*
     * A tab was left. Its rows stay -- that is what a panel is for, and a file
     * with a name that does not exist has the same problem whether it is on
     * screen or not -- but the pending pass is dropped, because by the time it
     * fired it would be reading a different file.
     */
    left() {
        if (this.timer) this.timer.Stop();
        this.timer = null;
    }

    /* Everything this class has said about a file, taken back: what a closed or
     * deleted file has to answer for is nothing. */
    forget(name) {
        this.ide.problems.clear(`names:${name}`);
    }

    /* --- the pass ------------------------------------------------------------ */

    pass() {
        this.timer = null;

        const ide  = this.ide;
        const name = ide.activeFile;
        if (!name || !Path.IsExtension(name, "js")) return;
        if (!ide.Editor) return;

        /* One pause means one pass over the file, however many readers it has.
         * The outline is the other one, and it wants every `.js` -- including
         * the ones with no form beside them, which the check below returns on. */
        ide.outline.refresh();

        /* Read once and handed down. `Text` copies the whole buffer out of GTK
         * -- 5 ms for the largest file in this repository, measured -- and this
         * used to ask for it three times in four lines. */
        const text = ide.Editor.Text;
        const at   = this.caret(ide.Editor, text);

        /* The blocks that can be folded move with the text, and the pause is
         * when the markers are brought up to it. */
        Folding.refresh(ide.Editor, name, text);

        /* `Names`, and not a copy of it: the project pass runs the same
         * three. What belongs to this class is the *moment*: the pause, and the
         * caret rule that goes with it. */
        const controls = ide.completion.controls();
        const form     = ide.builtFrom(name);
        const found = [...ide.names.curated(text, name, at),
                       ...ide.names.ambiguous(text, name, at),
                       ...ide.names.unresolved(text, name, at, controls,
                                               form !== null),
                       ...ide.names.globalUses(text, name, at),
                       ...ide.names.ownHandlers(text, name, at),
                       ...ide.names.shadowing(text, name, at),
                       ...ide.names.twice(text, name, at),
                       ...ide.names.libraryClash(text, name, at)];

        /*
         * **And then the two that need a form beside it, which a module does not
         * have.** This is the order they were asked in and it is not tidiness:
         * the names a language has taken are a fact about the language, so they
         * are said of every `.js` including a module -- and the member and
         * handler checks are facts about the `.form` next door, so a file with
         * none has nothing to check a control against and says nothing rather
         * than guessing.
         */
        if (form)
            found.push(...ide.names.check(text, controls, name, at));

        ide.problems.report(`names:${name}`, found);
        this.mark(ide.Editor, found);
    }

    /* The cursor as an **index** into the text -- the unit a match's `Index`
     * can be compared against, and not the character `Offset` the editor
     * publishes. `Line` and `Column` are 1-based. */
    caret(editor, text) {
        const lines = text.split("\n");
        let at = 0;

        for (let i = 0; i < editor.Line - 1 && i < lines.length; i++)
            at += lines[i].length + 1;

        return at + editor.Column - 1;
    }

    /*
     * The gutter, which is the half of this that is about the file on screen.
     *
     * `Warning` and not `Error`: the file compiles and will run, and what it
     * does is the wrong thing rather than nothing. The save's syntax error keeps
     * `Error` to itself, so a line carrying both says both.
     *
     * The gutter says which line; the `Diagnostic` says which word, and carries
     * the same sentence in its tooltip. `Names` gives both the index a match
     * came from (line) and the column and length the editor counts in.
     */
    mark(editor, found) {
        editor.ClearMarks("Warning");
        editor.ClearDiagnostics("Warning");

        for (const p of found) {
            if (p.line > 0) editor.Mark(p.line, "Warning", p.text);
            if (p.line > 0 && p.column > 0 && p.length > 0)
                editor.Diagnostic(p.line, p.column, p.length, "Warning", p.text);
        }
    }
}
