/*
 * A text editor, built the way a desktop application has been built since the
 * first menu bar: menus, a toolbar, keys, and one document that is never lost.
 *
 * ## Commands: one name, three places
 *
 * New, Open, Save, Undo and Find are **actions** (`"actions"` in the `.form`).
 * The File menu, the toolbar button and the key all name the same action, so
 * there is one handler (`ActSave_Execute`) and, more to the point, one
 * `Enabled`: `ActSave.Enabled = Src.Modified` greys the menu item and the
 * button and silences `Ctrl+S` in one assignment. A toolbar button bound to an
 * action would take both its icon and its words from it; the toolbar's
 * declare an `Icon` (and a `Tooltip`), so they stay icons while the menu
 * takes the words -- a control that declares either keeps its own.
 *
 * Quit, the View toggles and the two lists are plain **menu items**: they are
 * in one place only, so an action would be a name with nothing to share.
 *
 *   - `check: true` items tick on and off, and `MnuWrap_Click(on)` is handed
 *     what the item just became;
 *   - `dynamic: true` items have entries the program assigns (`Items`), and
 *     `radio: true` marks one of them (`Value`) -- the recent files, the
 *     languages and the colour schemes.
 *
 * ## The document
 *
 * `SourceEditor` is the text, with highlighting (`Language`), undo, search and
 * the editing keys. `Modified` is its flag: set by typing, cleared by this
 * code after a save, and what the title's `•` and the question on closing
 * are read from.
 *
 * **Undo's state is read a turn later.** `Modified` is already true inside
 * `Src_Change`, so the title is redrawn there; `CanUndo` still answers the
 * state before the keystroke (GTK closes the undo step after it announces
 * the change), so the commands are asked for with `Timer.After(0, …)`.
 *
 * **Nothing is lost.** Every road away from a changed document -- New, Open,
 * a recent file, a file dropped on the window, the window's close button --
 * goes through `leave(then)`, which asks `SaveChanges` first. `Form_Close`
 * returning `true` keeps the window open while it asks.
 *
 * ## What it remembers
 *
 * `Remember: true` in the `.form` brings the window back at the size it was
 * left. The recent files and the View choices -- wrapping, line numbers, the
 * map, the colour scheme and spell check -- are `Settings`, one key each,
 * written the moment they change. Spell check is offered only when
 * `Spell.Available` says this build and this machine have a dictionary.
 *
 *   bintana examples/editor
 *   bintana examples/editor --selftest     # opens, edits, saves, asks; exits 0
 */
"use strict";

/* A file's extension, and the GtkSourceView language it is. Anything else
 * opens as plain text, which is `""`. */
const LANGUAGES = {
    js: "js", mjs: "js", json: "json", btp: "json", form: "json",
    c: "c", h: "c", py: "python3", md: "markdown", css: "css", sh: "sh",
    xml: "xml", html: "html", sql: "sql", yml: "yaml", yaml: "yaml", diff: "diff",
};

const RECENT_MAX = 8;

class EditorForm extends Form {

    Form_Open() {
        this.path   = "";
        this.leaving = false;
        this.test   = Application.Arguments.includes("--selftest");
        this.recent = this.test ? [] : Settings.Get("recent", []);

        /* The test run must not change what a person chose: no settings are
         * written and the window's size is not remembered. */
        if (this.test) this.Remember = false;

        /* The choices this machine has, asked rather than listed: a
         * language GtkSourceView was not installed with is not offered. */
        this.languages = ["", ...Src.PropertyOptions("Language")];
        this.themes    = Src.PropertyOptions("Theme");
        this.MnuLanguage.Items = this.languages.map((l) => l || Locale.Text("Plain text"));
        this.MnuTheme.Items    = this.themes;

        this.view(Settings.Get("wrap", false), Settings.Get("numbers", true),
                  Settings.Get("map", false), Settings.Get("spell", Spell.Available),
                  Settings.Get("theme", "classic"));
        this.showRecent();

        const first = this.recent.find((p) => File.Exists(p)) ||
                      Path.Join(Application.Directory, "welcome.md");
        this.load(first);

        if (this.test) Timer.After(0, () => this.selfTest());
    }

    /* --- File -------------------------------------------------------------- */

    ActNew_Execute() {
        this.leave(() => {
            this.path = "";
            Src.Text = "";
            this.language("");
            this.clean();
        });
    }

    ActOpen_Execute() {
        this.leave(() => Dialog.OpenFile(Locale.Text("Open a file"),
                                         { Folder: this.folder() },
                                         (path) => this.load(path)));
    }

    ActSave_Execute() { this.save(() => {}); }

    ActSaveAs_Execute() { this.saveAs(() => {}); }

    MnuRecent_Click(index) {
        const path = this.recent[index];
        this.leave(() => this.load(path));
    }

    MnuQuit_Click() { this.Close(); }

    /* A file dragged from the file manager onto the window: the first one. */
    Form_FileDrop(paths) {
        this.leave(() => this.load(paths[0]));
    }

    /* `true` keeps the window open: there is a question to ask first. Once
     * it is answered, `leaving` lets the second `Close` through. */
    Form_Close() {
        if (this.leaving || !Src.Modified) return false;
        this.leave(() => {
            this.leaving = true;
            this.Close();
        });
        return true;
    }

    /* --- Edit -------------------------------------------------------------- */

    ActUndo_Execute() { Src.Undo(); this.commands(); }
    ActRedo_Execute() { Src.Redo(); this.commands(); }

    ActFind_Execute() {
        PnlFind.Visible = true;
        TxtFind.Text = Src.Selection || TxtFind.Text;
        TxtFind.SetFocus();
        TxtFind.SelectAll();
        this.search();
    }

    MnuFindNext_Click() {
        if (!TxtFind.Text) { this.ActFind.Execute(); return; }
        Src.FindNext();
        this.counted();
    }

    TxtFind_Change()   { this.search(); }
    TxtFind_Activate() { this.MnuFindNext_Click(); }
    BtnNext_Click()    { this.MnuFindNext_Click(); }
    BtnPrev_Click()    { Src.FindPrevious(); this.counted(); }

    BtnReplace_Click() {
        Src.Replace(TxtReplace.Text);
        Src.FindNext();
        this.counted();
    }

    BtnReplaceAll_Click() {
        const n = Src.ReplaceAll(TxtReplace.Text);
        LblMatches.Text = Locale.Plural("{0} replaced", "{0} replaced", n);
    }

    /* Escape in either field closes the bar and gives the text the keys. */
    TxtFind_KeyPress(key)    { return this.closeOnEscape(key); }
    TxtReplace_KeyPress(key) { return this.closeOnEscape(key); }
    BtnCloseFind_Click()     { this.closeFind(); }

    closeOnEscape(key) {
        if (key !== "Escape") return false;
        this.closeFind();
        return true;
    }

    closeFind() {
        PnlFind.Visible = false;
        Src.Search("");
        Src.SetFocus();
    }

    search() {
        Src.Search(TxtFind.Text);
        this.counted();
    }

    /* *3/12*, or *no matches* -- and nothing at all for nothing typed. */
    counted() {
        if (!TxtFind.Text) { LblMatches.Text = ""; return; }
        LblMatches.Text = Src.Matches
            ? `${Src.MatchIndex}/${Src.Matches}`
            : Locale.Text("no matches");
    }

    /* --- View -------------------------------------------------------------- */

    MnuWrap_Click(on)    { Src.Wrap = on;            this.keep("wrap", on); }
    MnuNumbers_Click(on) { Src.ShowLineNumbers = on; this.keep("numbers", on); }
    MnuMap_Click(on)     { Src.ShowMap = on;         this.keep("map", on); }

    /* `Spell.Available` is false without libspelling or a dictionary; the
     * item is then disabled and the editor stays unchecked. */
    MnuSpell_Click(on) {
        Src.SpellCheck = on && Spell.Available;
        this.keep("spell", Src.SpellCheck);
    }

    MnuLanguage_Click(index) { this.language(this.languages[index]); }

    MnuTheme_Click(index) {
        Src.Theme = this.themes[index];
        this.keep("theme", Src.Theme);
    }

    /* The saved choices, applied to the editor and shown in the menu.
     * Assigning a `check` or `radio` item's `Value` raises no `Click`, so
     * restoring a choice does not run the command again. */
    view(wrap, numbers, map, spell, theme) {
        Src.Wrap = this.MnuWrap.Value = wrap;
        Src.ShowLineNumbers = this.MnuNumbers.Value = numbers;
        Src.ShowMap = this.MnuMap.Value = map;
        this.MnuSpell.Enabled = Spell.Available;
        Src.SpellCheck = this.MnuSpell.Value = !!(spell && Spell.Available);
        if (this.themes.includes(theme)) Src.Theme = theme;
        this.MnuTheme.Value = this.themes.indexOf(Src.Theme);
    }

    language(id) {
        Src.Language = this.languages.includes(id) ? id : "";
        this.MnuLanguage.Value = this.languages.indexOf(Src.Language);
        LblLanguage.Text = Src.Language || Locale.Text("Plain text");
    }

    /* --- the editor's own events ------------------------------------------- */

    Src_Change() {
        this.title();
        Timer.After(0, () => this.commands());
    }

    Src_Cursor() {
        LblPosition.Text = Locale.Text("Ln {0}, Col {1}", Src.Line, Src.Column);
    }

    /* --- the document ------------------------------------------------------ */

    load(path) {
        let text;
        try {
            text = File.Load(path);
        } catch (e) {
            Message.Error("Could not open {0}:\n{1}", path, e.message);
            return false;
        }
        this.path = path;
        Src.Text = text;
        this.language(LANGUAGES[Path.Extension(path).toLowerCase()] || "");
        Src.GotoLine(1);
        this.clean();
        this.remember(path);
        return true;
    }

    /* `then` runs once the document is on disk; a cancelled *Save as* never
     * runs it, so whatever was waiting on the save does not happen either. */
    save(then) {
        if (!this.path) { this.saveAs(then); return; }
        try {
            File.Save(this.path, Src.Text);
        } catch (e) {
            Message.Error("Could not save {0}:\n{1}", this.path, e.message);
            return;
        }
        this.clean();
        this.remember(this.path);
        then();
    }

    saveAs(then) {
        Dialog.SaveFile(Locale.Text("Save as"),
                        { Folder: this.folder(), Name: this.name() },
                        (path) => {
                            this.path = path;
                            this.language(LANGUAGES[Path.Extension(path).toLowerCase()] || "");
                            this.save(then);
                        });
    }

    /* Every road away from the document comes through here: straight on when
     * nothing changed, after a question when something did. */
    leave(then) {
        if (!Src.Modified) { then(); return; }
        this.asking = SaveChanges.Ask(this.name(),
                                      () => this.save(then),
                                      () => then());
    }

    /* Saved or freshly opened: the flag down, and everything that reads it. */
    clean() {
        Src.Modified = false;
        this.title();
        this.commands();
    }

    title() {
        const dirty = Src.Modified ? "• " : "";
        this.Text = `${dirty}${this.name()} — ${Locale.Text("Editor")}`;
        LblFile.Text = this.path || Locale.Text("Not saved yet");
        LblFile.Tooltip = LblFile.Text;
    }

    /* What each command can do now. `Enabled` on an action is the menu item,
     * the button and the key at once. */
    commands() {
        this.ActSave.Enabled = Src.Modified;
        this.ActUndo.Enabled = Src.CanUndo;
        this.ActRedo.Enabled = Src.CanRedo;
    }

    name() { return this.path ? Path.Name(this.path) : Locale.Text("Untitled"); }

    folder() { return this.path ? Path.Parent(this.path) : Application.Directory; }

    /* --- what it remembers ------------------------------------------------- */

    /* The newest first, each path once, eight at most. */
    remember(path) {
        const abs = Path.Absolute(path);
        this.recent = [abs, ...this.recent.filter((p) => p !== abs)].slice(0, RECENT_MAX);
        this.keep("recent", this.recent);
        this.showRecent();
    }

    showRecent() {
        this.MnuRecent.Items = this.recent.map((p) => Path.Name(p));
        this.MnuRecent.Enabled = this.recent.length > 0;
    }

    keep(key, value) {
        if (!this.test) Settings.Set(key, value);
    }

    /* --- --selftest -------------------------------------------------------- */

    /*
     * The program driven as a person would drive it, through the same
     * handlers: open a copy of the welcome file, type, save, search, replace,
     * change it again and close -- which must ask, and which *Don't save*
     * answers. Prints `editor: ok` and exits 0, or names what was wrong.
     */
    selfTest() {
        /* A throw in a timer below would otherwise leave the window up and
         * the run waiting: an error is an answer, and it ends the run. */
        Application.OnError = (message) => {
            Logger.Error(`editor: ${message}`);
            Application.Quit(1);
        };
        const wrong = [];
        const check = (what, ok) => { if (!ok) wrong.push(what); };
        const copy  = Path.Join(Environment.TempDirectory, `editor-selftest-${Environment.ProcessId}.md`);

        File.Save(copy, File.Load(Path.Join(Application.Directory, "welcome.md")));
        check("it opens", this.load(copy));
        check("as Markdown", Src.Language === "markdown" || !this.languages.includes("markdown"));
        check("and clean, so Save is off", !Src.Modified && !this.ActSave.Enabled);
        check("spell check is offered only with a dictionary",
              this.MnuSpell.Enabled === Spell.Available);
        check("and the editor's switch follows the menu",
              Src.SpellCheck === (this.MnuSpell.Value && Spell.Available));

        Src.GotoLine(1);
        Src.Insert("Hello. ");
        check("typing marks it changed", Src.Modified);
        check("and the title says so at once", this.Text.startsWith("• "));

        Timer.After(0, () => {
            check("and turns Save on", this.ActSave.Enabled);
            check("undo is offered a turn later", this.ActUndo.Enabled);

            this.ActSave.Execute();
            check("Save writes the file", File.Load(copy).startsWith("Hello. # Welcome"));
            check("and clears the flag", !Src.Modified && !this.ActSave.Enabled);

            this.ActFind.Execute();
            TxtFind.Text = "file";
            /* Four: the search ignores case unless asked, so *File* counts. */
            check(`Find counts the matches (${Src.Matches})`, Src.Matches === 4);
            TxtReplace.Text = "document";
            this.BtnReplaceAll_Click();
            check("Replace all replaces them", !Src.Text.includes("file") &&
                                               Src.Text.includes("document"));
            this.closeFind();

            check("the recent list has it", this.recent[0] === Path.Absolute(copy) &&
                                            this.MnuRecent.Items[0] === Path.Name(copy));

            this.Close();
            check("closing a changed document asks first", !!this.asking && this.Visible);
            if (this.asking) this.asking.BtnDiscard.Click();

            Timer.After(0, () => {
                check("and Don't save closes it", !this.Visible);
                check("without writing the change", !File.Load(copy).includes("document"));
                File.Delete(copy);
                Console.WriteLine(wrong.length ? `editor: wrong: ${wrong.join("; ")}` : "editor: ok");
                Application.Quit(wrong.length ? 1 : 0);
            });
        });
    }
}
