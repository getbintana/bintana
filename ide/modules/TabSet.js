/*
 * The open files, as tabs.
 *
 * One page of `Tabs` per open file, and **the page owns what is in it**: a code
 * tab has its own `SourceEditor`, a form tab its own canvas and the `Designer`
 * driving it, and both have the workspace around them -- palette, control tree,
 * property grid and outline (`Workspace`), because the strip is above all
 * of it and a widget belongs to one parent.  That is what buys what one shared
 * editor could not: the undo history, the selection, the scroll position, the
 * design tree and the property filter belong to the widget, so they survive a
 * switch without anyone saving and restoring them, and switching a notebook is
 * all the showing and hiding there is.
 *
 * What is still *not* per tab is the find bar and the reload notice: they
 * speak about the active editor and are the same strip over every page.
 * `ide.Editor`, `ide.designer`, `ide.Surface` and the workspace's own names
 * are not controls of `MainForm.form` any more: they are words for "the active
 * one", repointed by `placeContent` and `null` when nothing is open.
 *
 * `ide.activeFile` is read all over the IDE and written only here.
 */
"use strict";

/*
 * How an extension opens, and with which highlighting -- **not whether it is
 * the project's**, which is every file `Classes.scan` finds.
 *
 * The value is the GtkSourceView language a tab for it opens in -- **or `false`,
 * which means it is never opened in a tab here.**  A catalogue is the case: it
 * is text, so a tab would work, and that is
 * exactly the problem.  Poedit saving underneath a stale tab, or `Update
 * translations` rewriting the file while a tab holds the old content, loses a
 * translator's work in the ordinary course of using both -- and the IDE runs
 * `msgmerge` over these files itself.  Two editors over one file is a hazard the
 * IDE would be creating, so it does not offer the second one.
 */
const EDITABLE = {
    js:   "js",
    form: "json",
    btp:  "json",    /* the project's manifest: JSON with its own name */
    json: "json",
    css:  "css",    /* app.css: the classes a control wears through Style */
    /* A README is the one file a project writes for a person to *read*, and the
     * IDE showed it the way it shows a source file, when it showed it at all. It
     * opens as the document it is -- see `Document` -- with the editor a
     * click away, because a tab that could not edit it would be the IDE refusing
     * to let anybody fix a typo in their own project. */
    md:   "markdown",
    /* XML, which in a project means the metainfo: `<id>.metainfo.xml`. It opens
     * as text with GtkSourceView's own XML highlighting, and the structured
     * editor is a menu item of its own -- this raw road is where translations,
     * screenshots and whatever else the form does not model are written. */
    xml:  "xml",
    po:   false,    /* a catalogue: shown, and handed to a translation editor */
    pot:  false,    /* ...and the template it is updated from */

    /* A record's shape -- `Customer.record` -- and the second case of the same
     * rule: shown, and handed to the dialog that edits its fields
     * (`RecordForm`) rather than to a tab. The file *is* the document, and
     * editing its JSON by hand is what the dialog exists to avoid. */
    record: false,

    /* Audio: `SOUND_EXTS` below, and **one list only**, because the tree's
     * `Sounds` category reads the same one. */

    /* Images: shown in the tree and handed to a viewer, for the same reason a
     * catalogue is -- the project owns them and "the IDE cannot show you your
     * own file" is a worse answer than a window that can. Not SVG: a `Picture`
     * reads what `GdkTexture` reads, and a scalable icon is not among them. */
    png:  false,
    jpg:  false,
    jpeg: false,
    webp: false,
    tiff: false,
    tif:  false,
    bmp:  false,
};

/* The audio a project ships: shown, and handed to whatever plays it.  **One
 * list, read twice** -- the table above marks it never-a-tab and `ProjectTree`
 * groups it -- because two copies are a `.wav` the two disagree about.  The
 * formats every desktop's player opens by default; the list grows the day
 * somebody ships one that is not here. */
const SOUND_EXTS = ["wav", "ogg", "opus", "flac", "mp3"];
for (const ext of SOUND_EXTS)
    EDITABLE[ext] = false;

export function isSoundFile(name) {
    return SOUND_EXTS.includes(Path.Extension(name || "").toLowerCase());
}

/* What the table says about an extension, **own keys only**: `EDITABLE[ext]`
 * and `ext in EDITABLE` both walk to `Object.prototype`, so a file called
 * `x.constructor` read as editable and its tab was handed the inherited
 * function as a `Language`. `undefined` for an extension the table does not
 * name. */
export function editableOf(ext) {
    const key = String(ext).toLowerCase();
    return Dictionary.Has(EDITABLE, key) ? EDITABLE[key] : undefined;
}

/* Whether a file of this extension opens in a tab at all. */
export function opensInTab(file) {
    return editableOf(Path.Extension(file)) !== false;
}

/* And whether it opens as a rendered document rather than as its source. */
function isDocument(file) {
    return Path.IsExtension(file, "md");
}

/* How far the board sits from the corner of the room it is drawn in. */
const BOARD_MARGIN = 8;

/*
 * The canvas's context menu.  It used to be declared on `Glass` in the `.form`;
 * the glass is one per tab now, so it is set from here -- and set again on every
 * switch, because a menu exposes its items on the form by name and the names are
 * the same on every tab.
 *
 * **Every entry points at a command** and so carries no name at all. That is
 * not tidiness any more: every form tab has a canvas of its own and this menu
 * is assigned to the active one on each switch, and a named item assigned to a
 * second canvas is a second menu taking the first one's name -- which the
 * runtime refuses now, since the first menu's item went dead when it was
 * allowed. `ActRenameCtl` renames the *selection*; the tree's `ActTrRename`
 * renames the row the pointer is on, a different command, and is a command for
 * the same reason: there is one tree per form tab.
 */
const CANVAS_MENU = [
    { action: "ActRenameCtl" },
    { action: "ActDelCtl" },
    { action: "ActAddPage" },
    { action: "ActDesignReport" },
    { separator: true },
    { action: "ActRaise" },
    { action: "ActLower" },
    { action: "ActToFront" },
    { action: "ActToBack" },
];

export class TabSet {

    /* Which files open here at all, asked from outside: a link in a document
     * points at a file of the project and has to know whether the answer is a
     * tab or the desktop. The table is this module's, so the question is too. */
    static opensInTab(file) { return opensInTab(file); }

    /** @param {MainForm} ide */
    constructor(ide) {
        this.ide       = ide;
        this.openTabs  = new Map();     // name -> the tab's state
        this.tabOrder  = [];            // and the order the strip shows them in
        this.switching = false;
    }

    /* The active tab's state, or null when nothing is open. */
    activeState() {
        return this.ide.activeFile
            ? this.openTabs.get(this.ide.activeFile) || null : null;
    }

    /*
     * Every editor there is, the one on screen and the ones behind it: a view
     * setting is about the reader, so it belongs to all of them at once --
     * switching tabs must not undress the editor that was open a moment ago.
     */
    eachEditor(fn) {
        for (const state of this.openTabs.values())
            if (state.editor) fn(state.editor);
    }

    /*
     * The file a page is showing, or `""`.  A walk of `openTabs` and not a
     * second table: `openTabs` already holds every state and every state holds
     * its own page.
     *
     * **`of` and not `in`**: `openTabs` is a `Map`, and `for...in` visits
     * properties of the object, of which a `Map` has none -- so this answered
     * `""` for every page, and `reordered` below emptied `tabOrder` on every
     * event. That was the whole of the bug that got tab reordering reverted.
     */
    nameOfPage(page) {
        if (!page) return "";
        for (const [name, state] of this.openTabs)
            if (state.view === page) return name;
        return "";
    }

    /*
     * The file at that place in the strip, or `""` -- and **the notebook is the
     * answer, not `tabOrder`**: the list is only as fresh as the last event, and
     * a drag moves a page without asking the IDE.
     */
    nameAt(index) {
        const pages = this.ide.Tabs.Children;
        return index >= 0 && index < pages.length ? this.nameOfPage(pages[index]) : "";
    }

    /*
     * The strip's order changed -- a tab dragged along it, or `Reorder` from
     * code.  Rebuilt from the notebook, in place, because `tabOrder` is a getter
     * onto this array.
     */
    reordered() {
        const fresh = [];
        for (const page of this.ide.Tabs.Children) {
            const name = this.nameOfPage(page);
            if (name) fresh.push(name);
        }
        this.tabOrder.length = 0;
        for (const name of fresh) this.tabOrder.push(name);
    }

    /*
     * Whether a tab has unsaved changes.  The active one is asked of its widgets,
     * which is where the answer is; every other one had it copied out when it
     * left the screen (see `saveActiveState`).
     */
    dirtyOf(name, state) {
        return name === this.ide.activeFile ? this.liveDirty(state) : state.dirty;
    }

    /*
     * Opens a file in a tab.  If it is already open, focuses it; if not, creates
     * the tab and loads it.  Returns true if it resulted in a switch.
     */
    open(name) {
        if (this.openTabs.has(name)) {
            this.switchTo(name);
            return true;
        }

        const state = this.makeState(name);
        if (!state) return false;

        this.watch(name, state);

        /*
         * The page and the workspace in it: the palette and the property panel
         * are the tab's own now, built by `Workspace` -- which is what
         * lets the strip span the window with everything below it, and what
         * gives each form its own filter, its own tree and its own selection
         * state for free.  See Workspace.js for the shape and for what it
         * costs, measured.
         *
         * The box the canvas or the editor goes in is a box and not a surface,
         * even though the rest of this window is drawn in coordinates now.
         * HAlign "Fill" keeps the gaps a control was drawn with, so it needs a
         * design size to keep them from -- and a view is made here, by code,
         * with no idea how big the page will be.  An editor put in one would
         * keep its natural size and leave the rest of the page empty.  A box
         * has no such question: it fills. */
        const workspace = new Workspace(this.ide, state.mode === "design");
        const view      = workspace.page;
        this.ide.Tabs.Append(view);
        /* Only now do these widgets have a form: a `Menu` names handlers on
         * it and an `Action` names one of its commands, and both refuse a
         * widget that has been added to nothing. */
        workspace.bind();

        /*
         * A code tab gets its own editor, made here and destroyed with the page.
         * Which is what buys the thing a single editor could not have: the undo
         * history, the selection and the scroll position are the widget's, so
         * they survive a switch without anyone saving and restoring them.
         *
         * Named "Editor" like every other one, because events dispatch by name
         * and only the tab on screen has any: `Editor_Change` is whichever is
         * showing.  `ide.Editor` is repointed at it -- see placeContent.
         */
        if (state.mode === "edit") {
            const ed = new SourceEditor();
            ed.Name   = "Editor";
            ed.Expand = true;

            /* Line numbers, wrap and the syntax theme are the *reader's*, so
             * the tab is born with what the View menu has chosen and not with
             * a default of its own.  See `MainForm.dressEditor`. */
            this.ide.dressEditor(ed);

            /*
             * The words already in the file, offered as you type. The floor of
             * what an editor owes: no knowledge of the language, so typing a
             * control's name a second time is a keystroke and nothing more is
             * claimed. What knows what the text *means* is the other provider,
             * fed from `Completion.js` through the `Complete` event.
             */
            ed.Completion = true;

            /*
             * ...and what the *project* knows, which is the other half:
             * `MainForm.Editor_Complete` answers with the controls of the form
             * beside this file, the properties and events of their real types,
             * and the members of the runtime's own globals. The title is the
             * application's word for it, so it goes through the catalogue like
             * any other caption.
             */
            ed.CompletionTitle = Locale.Text("This project");

            ed.Language = state.language;
            ed.Text     = state.text;
            ed.Modified = false;
            ed.ReadOnly = !!state.foreign;
            state.editor = ed;

            /* The blocks that can be folded, and the marker beside each: from the
             * text as it was loaded, and kept up to date by `Live`'s pause. */
            Folding.refresh(ed, name, state.text);

            /*
             * The breakpoints this file had.  They belong to the gutter and the
             * gutter belongs to the tab, so closing one would lose them: the
             * debugger keeps the lines of every file it has seen marked, and
             * puts them back on the editor that opens next.
             */
            this.ide.debugger_.restore(name, ed);

            /*
             * A document tab is this tab with a preview in front of it: the
             * editor stays, holding the text, so the modified flag, the save,
             * the reload from disk, the find bar, the session and the recovery
             * are the ones every other code tab has. `Document` adds the bar
             * and the rendered page, and puts the editor in itself -- which is
             * why this branch does not.
             */
            if (isDocument(name)) {
                state.document = new Document(
                    this.ide, workspace.main, ed, Path.Join(this.ide.project, name));
            } else {
                workspace.main.Add(ed);
            }
        } else {
            /*
             * A form tab gets a canvas of its own, and a Designer driving it.
             * The names are the same on every tab -- events dispatch by name and
             * only the page on screen has any, so `Glass_MouseDown` is whichever
             * one is showing; `ide.Surface` and friends are repointed at it by
             * placeContent, exactly as `ide.Editor` is.  The palette, the tree
             * and the property panel are that same bargain, built by the
             * workspace this page holds.
             */
            const scroll   = new Scroller();
            const board    = new Panel();
            const titlebar = new TitleBar();
            const menubar  = new MenuBar(this.ide);
            const canvas   = new Overlay();
            const surface  = new Panel();
            const glass    = new Panel();

            scroll.Name  = "CanvasScroll"; canvas.Name  = "Canvas";
            surface.Name = "Surface";      glass.Name   = "Glass";
            board.Name   = "Board";
            scroll.Expand = true;
            /* **The glass takes the focus on every click** so the keys arrive
             * there, and it is as wide as the form: a view that followed the
             * focus scrolled to the form's far edge at the first click on a
             * form wider than the canvas -- which the default 400 of a new
             * project is, at the IDE's own default size -- and the control
             * clicked went off screen. */
            scroll.FollowFocus = false;

            /* The form is not flush against the corner of the room it is drawn
             * in, and it is drawn with the decoration it will be shown with: the
             * desktop's title bar over the canvas and the form's own menu bar
             * under it, on a board with a margin -- which is what a window on a
             * desk looks like.  The board is a column so the three stack without
             * any of them being told a size, and there are no gaps: a title bar
             * sits *on* the window and a menu bar *in* it (TitleBar.js and
             * MenuBar.js for where the design of each comes from). */
            board.Arrangement = "Vertical";
            board.Margin      = BOARD_MARGIN;
            board.Spacing     = 0;
            board.HAlign      = "Start";
            board.VAlign      = "Start";

            /* The shape and the shadow of the window are the board's, since it
             * is the board that *is* the window -- bar and canvas together. */
            titlebar.decorate(board);

            workspace.main.Add(scroll);
            scroll.Add(board);
            board.Add(titlebar.panel);
            /* Between the decoration and the canvas, which is where the runtime
             * puts the real one: a menu bar is a sibling of the surface, above
             * it, and spans the whole window. */
            board.Add(menubar.panel);
            board.Add(canvas);
            canvas.Add(surface);
            canvas.Add(glass);

            state.canvas   = { scroll, canvas, surface, glass, board, titlebar, menubar };
            state.designer = new Designer(this.ide,
                                          { surface, glass, view: scroll, titlebar,
                                            menubar }, workspace);
            /* The tray is under the canvas and belongs to this designer: it
             * shows the parts the form owns, which have no surface child. */
            const tray = new PartsTray(state.designer);
            workspace.partsTray = tray;
            workspace.main.Add(tray.panel);
            state.partsTray = tray;
            /* The list, not setComponents: it has to be known before the tree is
             * built, because a component becomes a stand-in -- but filling the
             * palette is `adopt`'s job, and the switch that follows does it.
             * Doing both was two rebuilds per file opened. */
            state.designer.components = this.ide.components;
            state.designer.loadRoot(state.root, Path.Join(this.ide.project, name));
            /* Reading a form is not editing it -- but naming what it left
             * nameless is (FormFiles.nameUnnamed). */
            state.designer.dirty = state.dirty;
        }

        const label = new Label();
        label.Text = name;
        this.ide.Tabs.SetTabLabel(this.ide.Tabs.Count - 1, label);

        state.view      = view;
        state.workspace = workspace;
        state.label     = label;
        this.openTabs.set(name, state);
        this.tabOrder.push(name);

        this.switchTo(name);
        return true;
    }

    /*
     * The git view, which is one tab per project and not a file.
     *
     * **A tab and not a window** -- the argument is `GitTab`'s: reading a diff
     * is done on the way to the code, and a window that covers the editor
     * makes every round trip two window operations. The state carries
     * `synthetic: true`, which is the one flag the rest of this class asks
     * before it treats the name as a path: nothing is watched, nothing is
     * saved, and the session does not reopen it.
     *
     * The tab is only the diff: the side panel's Changes and History pages are
     * what choose it, and they call `showWorktree`/`showCommit` after this.
     */
    openGit() {
        const key = "git:tab";

        if (this.openTabs.has(key)) {
            this.switchTo(key);
            return true;
        }

        const gitTab = new GitTab(this.ide);
        this.ide.Tabs.Append(gitTab.page);

        const label = new Label();
        label.Text = Locale.Text("Diff");
        this.ide.Tabs.SetTabLabel(this.ide.Tabs.Count - 1, label);

        const state = { name: key, displayName: Locale.Text("Diff"),
                        mode: "git", synthetic: true, view: gitTab.page,
                        git: gitTab, label, dirty: false };
        this.openTabs.set(key, state);
        this.tabOrder.push(key);
        this.switchTo(key);
        return true;
    }

    /*
     * **A file that is not UTF-8 opens read-only, and is never written from
     * here.** `File.Load` answers text, and text cannot hold a byte that is not
     * one: every invalid sequence becomes U+FFFD. So a Latin-1 `.js` opened and
     * saved came back with every accented letter replaced -- silently, and for
     * good, since the bytes were never in the IDE to be put back.
     *
     * The question is the bytes' and not the text's: `Bytes.ToText()` refuses
     * what is not valid UTF-8, where looking for U+FFFD in the text would call
     * a file that legitimately contains one foreign. Every road that writes a
     * tab asks `state.foreign` -- save, save all, the IDE's own rewrites of a
     * source, a recovery snapshot and its restore -- and the editor is
     * `ReadOnly`, so it never becomes dirty and no question on the way out
     * offers to save it.
     */
    /* The `.js` beside a `.form` as the disk has it, or "" -- what a name
     * given to a nameless control must not already have handlers in. */
    static siblingText(formPath) {
        try {
            return File.Load(`${formPath.slice(0, -".form".length)}.js`);
        } catch (e) {
            return "";
        }
    }

    static notUtf8(path) {
        try {
            File.LoadBytes(path).ToText();
            return false;
        } catch (e) {
            return true;
        }
    }

    /*
     * The first of these files of a project that is not UTF-8, or `""`. **Every
     * road that reads a file, changes it and writes it back asks first**, and
     * asks about all of the files it will write before it writes one:
     * `File.Load` and `File.LoadJson` answer U+FFFD for each byte they cannot
     * read, so writing the text back is the file with its accents gone, and
     * finding out half way is a rename that moved half the project.
     */
    static foreignAmong(project, names) {
        return [...new Set(names)].find((name) => {
            const path = Path.Join(project, name);
            return File.Exists(path) && TabSet.notUtf8(path);
        }) || "";
    }

    /* The same, said: whether the caller has to stop. */
    static refuseForeign(project, names) {
        const name = TabSet.foreignAmong(project, names);
        if (!name) return false;
        Message.Error("{0} is not UTF-8, and writing it would lose its accents, so nothing was changed. Convert the file first.",
                      name);
        return true;
    }

    /* Whether an open tab is one of those, for the status bar. */
    isForeign(name) {
        const state = name ? this.openTabs.get(name) : null;
        return !!(state && state.foreign);
    }

    /* A tab that is a view and not a file -- the git view today. The rest of
     * the IDE asks before it renames, deletes or saves what has no path. */
    isSynthetic(name) {
        const state = name ? this.openTabs.get(name) : null;
        return !!(state && state.synthetic);
    }

    /* A view whose subject changes -- the diff's file and branch -- writes its
     * one line here. `render` reads `displayName` on every switch, so the tab
     * cannot come back with the name it had. */
    retitle(name, text) {
        const state = name ? this.openTabs.get(name) : null;
        if (!state) return;

        state.displayName = text;
        if (state.label) state.label.Text = text;
    }

    warnForeign(name) {
        this.ide.log(Locale.Text("{0} is not UTF-8: it is open read-only and will not be saved from the IDE.",
                                 name) + "\n");
    }

    makeState(name) {
        const path = Path.Join(this.ide.project, name);
        if (!File.Exists(path)) {
            Message.Error("The project has no {0}.", name);
            return null;
        }
        const ext = Path.Extension(name).toLowerCase();

        /* Read-only as text, whatever it is: a designer would serialise it
         * back, which is the write this exists to prevent. */
        if (TabSet.notUtf8(path)) {
            const onDisk = File.Load(path);
            this.warnForeign(name);
            return {
                name, mode: "edit", foreign: true,
                text: onDisk, onDisk,
                language: editableOf(ext) || "",
                line: 1, column: 1,
                dirty: false,
            };
        }

        /*
         * What the file said when it was read, kept whatever the mode is. It is
         * what tells a change made *here* from one made outside: the IDE writes
         * these files itself, so a watch that reported every write would put a
         * notice up after every save. Comparing the bytes is exact and answers
         * the other half too -- somebody rewriting a file with the same content
         * has changed nothing, and saying so would be noise.
         */
        const onDisk = File.Load(path);

        if (ext === "form") {
            const root = File.LoadJson(path);
            /* A control the file left nameless is named now, and the tab is
             * unsaved until the names are written (FormFiles.nameUnnamed). */
            const named = FormFiles.nameUnnamed(root, TabSet.siblingText(path), this.ide.names);
            return { name, mode: "design", root, onDisk, dirty: named > 0 };
        }
        return {
            name, mode: "edit",
            text: onDisk,
            onDisk,
            language: editableOf(ext) || "",
            line: 1, column: 1,
            dirty: false,
        };
    }


    /*
     * Changes the active tab.  The previous one saves its state; the new one
     * loads it into the editor or the designer.  The switch fires the Notebook's
     * switch-page signal, which re-enters here; the `switching` guard
     * cuts that off.
     */
    switchTo(name) {
        /* A hint about a call in one file has nothing to say over another. */
        if (this.ide.callTip) this.ide.callTip.close();
        if (this.ide.activeFile === name) return;
        if (!this.openTabs.has(name)) return;

        /*
         * Switching is not re-entrant.  Loading a tab destroys and rebuilds
         * widgets, and destroying the one that holds the focus makes GTK move
         * the focus -- into another page, which makes the notebook follow it and
         * fire Switch.  Acting on that sent the IDE straight back to the tab it
         * was leaving, mid-load.  While we are the ones deciding, the notebook
         * does not get a vote.
         */
        if (this.switching) return;
        this.switching = true;

        /* A check put off for the tab being left would read the wrong file by
         * the time it fired. What it already reported stays: a name that does
         * not exist is wrong whether or not one is looking at it. */
        this.ide.live.left();

        try {
            this.switchNow(name);
        } finally {
            this.switching = false;
        }

        /*
         * **The notebook is put back where the names say it is, and this is a
         * precaution rather than a repair.**
         *
         * The veto above is right and is not going anywhere: a page change the
         * notebook made *by itself* is cut off, because acting on it sent the IDE
         * straight back to the tab it was leaving. What the veto cannot do is
         * undo it — GTK has already made its page current — so while a switch is
         * in flight there is a window in which the page on screen and
         * `ide.activeFile` are two different answers. `ide.designer`,
         * `ide.Editor` and the side panel are all read off the second, and
         * `ide.Glass` off the notebook, so a disagreement puts the canvas on
         * screen with nothing behind it.
         *
         * **`switchNow` already ends by pointing `Tabs.Current` at the tab it
         * chose**, and this re-asserts it once the veto has been lifted, which
         * is the only moment the disagreement can be undone. In the ordinary case
         * the two are already equal and this costs one comparison.
         *
         * **And it has not been seen to matter.** It is here because the window
         * the veto opens is real and this closes it, not because the bug was
         * reproduced: every tab switch, every strip click, every close of either
         * tab and the tree road between a `.js` and a `.form` were driven with a
         * real pointer and the panel and canvas came back pixel-identical to a
         * healthy reference every time. The test in `tests/ide` asserts the
         * invariant and does **not** go red without this line, which is said
         * here rather than left for the next reader to assume. What it is worth
         * is that the next state that opens the window does not also open a
         * silent one.
         */
        const where = this.tabOrder.indexOf(this.ide.activeFile);
        if (where >= 0 && this.ide.Tabs.Current !== where)
            this.ide.Tabs.Current = where;

        /* And the file arriving is checked without waiting for a keystroke:
         * opening a file is exactly when one wants to know. */
        this.ide.live.typed();

        /* The bar belongs to the tab on screen: a file that changed behind a tab
         * one was not looking at has its say when that tab comes forward. */
        this.ide.showReloadBar();
    }

    switchNow(name) {
        if (this.ide.activeFile) this.saveActiveState();

        /* What goes into the new tab's page is `loadActiveState`'s to decide --
         * it is the one that knows whether this tab is code or a form -- and
         * `placeContent` puts it there.  Which is why `activeFile` moves first:
         * the page it names is where the content is about to go. */
        this.ide.activeFile = name;

        this.loadActiveState(name);

        this.ide.Tabs.Current = this.tabOrder.indexOf(name);

        const state = this.openTabs.get(name);

        /* **A view has no row in the project tree.** `git:tab` is a name the
         * tree never heard of, and the strict setter refuses it -- correctly:
         * asking the tree to point at a file that does not exist is a question
         * with no true answer. Clearing the selection is the honest one. */
        const key = state && state.synthetic ? "" : name;
        if (this.ide.FileTree.Key !== key) {
            this.ide.muted = true;
            this.ide.FileTree.Key = key;
            this.ide.muted = false;
        }

        this.render();
        /* A view that draws somebody else's state -- the git tab -- is asked
         * again when it comes forward: the repository changes while another tab
         * is on screen, and a stale diff is worse than a redraw. */
        if (state && state.git) state.git.shown();
        this.ide.refresh();
    }

    saveActiveState() {
        const state = this.activeState();
        if (!state) return;
        if (state.mode === "design" && state.designer) {
            /* The designer keeps the form open, so this is not what makes the
             * tab survive a switch any more -- it is what keeps `state.root`
             * answerable for anything that reads the tree without the surface. */
            state.root  = state.designer.dirty ? state.designer.serializeForm()
                                               : state.designer.root;
            state.dirty = state.designer.dirty;
        } else if (state.editor) {
            /* Text, caret, undo: all of it is the tab's own editor's and stays
             * there. Only the flag is copied out, because the tab label reads
             * it while another tab is on screen. */
            state.dirty = state.editor.Modified;
        }
    }

    loadActiveState(name) {
        const state = this.openTabs.get(name);
        if (!state) return;

        if (state.mode === "design") {
            this.setMode(true);
            /* Nothing to load: this tab's designer has had the form open all
             * along, with its selection and its undo history.  What changes
             * hands is the shared side panel, which `adopt` fills in. */
            /* ...unless the file was rewritten while the tab was behind
             * another one -- see `setRoot`. Loaded now, when this designer is
             * the one the shared side panel speaks for. */
            if (state.stale && state.designer) {
                state.stale = false;
                state.designer.loadRoot(state.root, Path.Join(this.ide.project, name));
                state.designer.dirty = state.dirty;
            }
            this.ide.designer.setComponents(this.ide.components);
            this.ide.designer.adopt();
        } else {
            /* Nothing to load: the tab's editor has held its text, its caret and
             * its undo history all along.  Reassigning them here is exactly what
             * threw the history away on every switch. */
            this.setMode(false);
        }
    }

    /* Refreshes the tab texts.  With GtkNotebook the label is a widget; these
     * are Labels we can mutate. */
    render() {
        /*
         * A notebook with no pages is not nothing: it is an expanding widget with
         * an empty body, and it took 209px of the work area between the toolbar
         * and a blank editor before anyone opened a file.  With no page there is
         * no tab to click and no tab action to take, so the strip goes away
         * entirely and the editor has the room.
         */
        this.ide.Tabs.Visible = this.ide.Tabs.Count > 0;
        /* ...and what takes its place says so, rather than a blank panel: a
         * project with no file open is a state, and the empty room reads as the
         * IDE having lost something. */
        this.ide.EmptyBox.Visible = !this.ide.Tabs.Visible;

        for (let i = 0; i < this.tabOrder.length; i++) {
            const name  = this.tabOrder[i];
            const state = this.openTabs.get(name);
            if (!state || !state.label) continue;
            const shown = state.displayName || name;
            const text  = this.dirtyOf(name, state) ? `${shown} *` : shown;
            /* In italics while the program running under the debugger has not
             * taken all of what this file now says: it runs an earlier text. */
            const behind = this.ide.debugger_ && this.ide.debugger_.behind(name);
            state.label.Markup  = behind;
            state.label.Text    = behind ? `<i>${Text.EscapeMarkup(text)}</i>` : text;
            state.label.Tooltip = behind
                ? Locale.Text("The running program uses an earlier version of this file; start it again to use this one")
                : "";
        }
    }

    close(index) {
        if (index < 0 || index >= this.tabOrder.length) return;
        const name  = this.tabOrder[index];
        const state = this.openTabs.get(name);
        if (!state) return;

        const doClose = () => this.closeByName(name, /* force */ true);

        if (this.dirtyOf(name, state)) {
            /* The msgid is the catalogue's `Close {0} without saving the
             * changes?`, with the name as a value: a template literal here was
             * already interpolated by the time it reached the dialog, so no
             * catalogue could ever match it. */
            ConfirmForm.ask(Locale.Text("Close tab"),
                            Locale.Text("Close {0} without saving the changes?", name),
                            Locale.Text("Close without saving"), doClose);
        } else {
            doClose();
        }
    }

    /* Removes the tab without asking: used by Ctrl+W after confirming, and by
     * the delete-on-disk paths. */
    closeByName(name, force) {
        const index = this.tabOrder.indexOf(name);
        if (index < 0) return;
        const state = this.openTabs.get(name);
        if (!state) return;
        if (!force && this.dirtyOf(name, state)) {
            this.close(index);
            return;
        }

        const wasActive = this.ide.activeFile === name;
        const next = this.tabOrder[index + 1] || this.tabOrder[index - 1];

        /* A page belongs to the file that opened it and takes what is in it
         * with it: its editor, or its canvas and the designer driving it.
         * Nothing has to be rescued first, which is the point of a page owning
         * its content. */
        this.unwatch(state);          /* nothing to report about a file nobody has open */
        /* And the names it was checked for.  **A source that cannot refresh
         * itself must not leave rows behind**: the live check reads the *active*
         * editor, so a row about a file that is no longer open could never be
         * corrected -- it would sit in the panel being wrong. */
        this.ide.live.forget(name);
        /* What the page did *not* keep to itself: the previewed menu bar hangs
         * its items and their handlers off the IDE's own form, which is the one
         * thing a closed page cannot take with it. */
        if (state.canvas && state.canvas.menubar) state.canvas.menubar.dispose();
        /* The breakpoints of a code tab go with it, and the map is where a
         * closed file keeps them: read before the editor is gone. */
        if (state.editor) this.ide.debugger_.remember(name, state.editor);
        this.ide.Tabs.RemovePage(index);
        this.openTabs.delete(name);
        this.tabOrder.splice(index, 1);

        if (wasActive) {
            if (next) {
                /* Which hands the side panel over to the page that comes
                 * forward. */
                this.switchTo(next);
            } else {
                /* Last file: with no page to be in, setMode below puts the
                 * editor back where the .form declares it, showing nothing. */
                this.ide.activeFile = null;
                /* The tree pointed at the file that is gone: a row selected for
                 * nothing open reads as the file still being there. Muted, since
                 * clearing a selection is not the user choosing a row. */
                this.ide.muted = true;
                this.ide.FileTree.Key = "";
                this.ide.muted = false;
                this.setMode(false);
                this.render();
                this.ide.refresh();
            }
        } else {
            this.render();
            this.ide.refresh();
        }
    }

    closeActive() {
        if (!this.ide.activeFile) return;
        const idx = this.tabOrder.indexOf(this.ide.activeFile);
        if (idx >= 0) this.close(idx);
    }

    closeAll() {
        return this.closeMany([...this.tabOrder]);
    }

    /* Every tab, now and without asking: for leaving a project, whose doors
     * asked already (`MainForm.leaveProject`). */
    discardAll() {
        for (const name of [...this.tabOrder]) this.closeByName(name, true);
    }

    /* Every tab but the one named. */
    closeOthers(keep) {
        return this.closeMany(this.tabOrder.filter((name) => name !== keep));
    }

    /* Closing several tabs is the question closing one already asks -- asked
     * once, naming them. It used to be `closeByName(name, true)` in a loop, and
     * `true` is *force*: Close all and Close others dropped unsaved work with
     * no word at all. */
    closeMany(names, then) {
        return this.whenSettled(names, Locale.Text("Close tabs"),
                         Locale.Text("Close without saving"),
                         Locale.Text("Save and close"), () => {
            for (const name of names) this.closeByName(name, /* force */ true);
            if (then) then();
        });
    }

    /*
     * `then` runs once none of `names` holds unsaved work: at once when none
     * does, and otherwise after the one question -- discard, or save and go on.
     * A save that fails goes on with nothing: the tab is still there and still
     * dirty, and the error said why.
     */
    whenSettled(names, title, discardText, saveText, then) {
        const dirty = names.filter((name) => {
            const state = this.openTabs.get(name);
            return state && this.dirtyOf(name, state);
        });
        if (!dirty.length) { then(); return; }

        return ConfirmForm.ask(title,
            Locale.Plural("{1} has unsaved changes.",
                          "{0} files have unsaved changes:\n{1}",
                          dirty.length, dirty.join(", ")),
            discardText, then,
            { Text: saveText,
              Run:  () => { if (this.saveAllDirty(dirty)) then(); } });
    }

    rename(oldName, newName) {
        const state = this.openTabs.get(oldName);
        if (!state) return;
        this.ide.debugger_.renamed(oldName, newName);
        state.name = newName;
        /* The designer saves to its own `path`, and a tab renamed while it is
         * not on screen is not reloaded until it is: without this, saving it
         * wrote the file it used to be. */
        if (state.designer)
            state.designer.path = Path.Join(this.ide.project, newName);
        /* The watch was on the old path, which is gone: a change to the file
         * the tab now holds would go unnoticed, and the tab would go on
         * answering for a path nothing is at. */
        if (state.watch) {
            this.unwatch(state);
            this.watch(newName, state);
        }
        this.openTabs.delete(oldName);
        this.openTabs.set(newName, state);
        const idx = this.tabOrder.indexOf(oldName);
        if (idx >= 0) this.tabOrder[idx] = newName;
        if (this.ide.activeFile === oldName) {
            this.ide.activeFile = newName;
        }
        this.render();
    }

    cycle(direction) {
        if (this.tabOrder.length <= 1) return;
        const idx = this.tabOrder.indexOf(this.ide.activeFile);
        const next = ((idx < 0 ? 0 : idx) + direction + this.tabOrder.length)
                     % this.tabOrder.length;
        this.switchTo(this.tabOrder[next]);
    }

    /* What is on disk just changed: syncs the tab (if open) with the file.
     * When the tab is the active one, `targetLine` takes the cursor where
     * whoever wrote it meant to go. */
    reloadFromDisk(name, targetLine) {
        const state = this.openTabs.get(name);
        if (!state) return;
        const path = Path.Join(this.ide.project, name);

        /* What was read is what the watch compares against: without it, the
         * file the IDE itself just wrote reads as somebody else's change. */
        try { state.onDisk = File.Load(path); } catch (e) { /* gone */ }

        /* A file that has become UTF-8 since, or stopped being it, changes
         * whether the tab may write -- and a form that stopped being one
         * cannot be drawn, so it is left to be closed and opened again. */
        const foreign = TabSet.notUtf8(path);
        if (foreign && !state.foreign) this.warnForeign(name);

        if (state.mode === "design" && foreign) {
            state.foreign = true;
        } else if (state.mode === "design") {
            state.foreign = false;
            const root  = File.LoadJson(path);
            const named = FormFiles.nameUnnamed(root, TabSet.siblingText(path), this.ide.names);
            this.setRoot(name, root, named > 0);
        } else {
            state.text     = File.Load(path);
            state.line     = targetLine || 1;
            state.column   = 1;
            state.dirty    = false;
            /* The tab's own editor, whether or not it is the one on screen: a
             * file that changed on disk changed for every tab holding it. */
            state.foreign  = foreign;
            if (state.editor) {
                state.editor.ReadOnly = foreign;
                state.editor.Text     = state.text;
                state.editor.Modified = false;
                if (targetLine) state.editor.GotoLine(targetLine);
            }
            /* And the page that is drawn from that text. A tab showing its
             * source is left where it is: what changed is the text it is
             * editing, which the editor above already has. */
            if (state.document && !state.document.editing()) state.document.refresh();
        }
    }

    /*
     * A design tab handed a new tree -- the file reloaded, or a rewrite the IDE
     * made to it, like a class retyped.
     *
     * **A tab behind another one has a designer too, and that designer is what
     * saves.** This used to set `state.root` alone for a tab not on screen, and
     * the tab's own designer kept the old tree, the old class and the old path:
     * `loadActiveState` has nothing to load, by design, so switching to it
     * showed the old form and saving it wrote the old `.form` back -- after a
     * rename, under the name it had left. The tab is marked `stale` instead and
     * its designer loads the tree when it comes on screen, because loading it
     * now would have it drive the side panel, which speaks for the tab that is.
     */
    setRoot(name, root, dirty) {
        const state = this.openTabs.get(name);
        if (!state || state.mode !== "design") return;

        state.root  = root;
        state.dirty = dirty;
        if (!state.designer) return;

        if (this.ide.activeFile === name) {
            state.stale = false;
            state.designer.loadRoot(root, Path.Join(this.ide.project, name));
            state.designer.dirty = dirty;
            state.designer.refresh();
        } else {
            state.stale = true;
            state.designer.dirty = dirty;
        }
    }

    /* The only thing that differs between the in-memory snapshot and reality:
     * the modified flag, which lives in the widget.  A code tab owns its editor
     * so this is true of any tab, not just the one on screen; the designer is
     * still one, so for a design tab it is only true of the active one. */
    liveDirty(state) {
        if (!state) return false;
        if (state.mode === "design") {
            return state.designer ? state.designer.dirty : state.dirty;
        }
        return state.editor ? state.editor.Modified : state.dirty;
    }

    setMode(designing) {
        this.ide.designing = designing;
        this.placeContent();
    }

    /*
     * The active page holds everything, and that is the whole of it: the
     * editor when the tab is code, the canvas and the two panels when it is a
     * form.  Nothing moves and nothing is rebuilt -- switching a notebook is
     * all the showing and hiding there is.
     *
     * **The page used to hold the content alone, with the panels beside the
     * whole notebook** -- so the strip stopped at the editor's edge and the
     * panels stood at full height next to the tabs, which read as belonging to
     * nothing.  The workspace is the tab's now (Workspace.js), and what is
     * left here is the repointing: every name that used to be a control of the
     * `.form` is a word for *the active one*, and `null` when nothing is open.
     */
    placeContent() {
        const state = this.activeState();

        /*
         * Nothing moves: a page owns what is in it, and switching a notebook is
         * all the showing and hiding there is.  What this does is repoint the
         * names -- `ide.Editor`, `ide.designer`, `ide.Surface` -- at the tab
         * on screen.  They are not controls of the `.form` any more; they are
         * words for "the active one", and `null` when there is none.
         */
        this.ide.Editor   = state ? state.editor   || null : null;
        this.ide.designer = state ? state.designer || null : null;
        this.ide.document = state ? state.document || null : null;
        this.ide.gitTab   = state ? state.git      || null : null;

        /*
         * **The canvas names go down with the designer, not only up with one.**
         * This block used to be an `if` with no `else`, so on a code tab
         * `ide.Glass` kept naming the glass of the last form -- a name nothing
         * reads (the events arrive by the glass's own `Name`, not through here)
         * and so nothing could be found wrong with it, which is what makes it a
         * trap rather than a bug: it is a name that says there is a designer on
         * screen when there is not. One question, asked once, and all four
         * answers move together.
         */
        const canvas = state && state.canvas ? state.canvas : null;

        this.ide.CanvasScroll = canvas ? canvas.scroll : null;
        this.ide.Canvas       = canvas ? canvas.canvas : null;
        this.ide.Surface      = canvas ? canvas.surface : null;
        this.ide.Glass        = canvas ? canvas.glass   : null;

        /*
         * And the workspace's own names, the same bargain one level down:
         * palette, control tree, property grid, events and outline are one per
         * page now, and `ide.WidgetTree` is a word for *the active one*. The
         * halves a page has not got are `null`, so a reader can ask without
         * knowing which kind of tab is up.
         *
         * The splits go in the same breath, for `Session`: what it remembers
         * are the widths the person dragged, and the widget they belong to is
         * the active page's.
         */
        const ws = state && state.workspace ? state.workspace : null;

        this.ide.ControlsBox = ws ? ws.controlsBox : null;
        this.ide.SidePanel   = ws ? ws.sidePanel   : null;
        this.ide.SideTabs    = ws ? ws.sideTabs    : null;
        this.ide.PropBox     = ws ? ws.propBox     : null;
        this.ide.PropDesign  = ws ? ws.propDesign  : null;
        this.ide.PropFind    = ws ? ws.propFind    : null;
        this.ide.PropGrid    = ws ? ws.propGrid    : null;
        this.ide.EventList   = ws ? ws.eventList   : null;
        this.ide.OutlineBox  = ws ? ws.outlineBox  : null;
        this.ide.OutlineList = ws ? ws.outlineList : null;
        this.ide.Palette     = ws ? ws.paletteBook : null;
        this.ide.PartsTray   = ws && ws.partsTray ? ws.partsTray.panel : null;
        this.ide.WidgetTree  = ws ? ws.widgetTree  : null;
        this.ide.TreeFind    = ws ? ws.treeFind    : null;
        this.ide.TreeOptions = ws ? ws.treeOptions : null;
        this.ide.BtnDelCtl   = ws ? ws.btnDelCtl   : null;
        this.ide.BtnRaise    = ws ? ws.btnRaise    : null;
        this.ide.BtnLower    = ws ? ws.btnLower    : null;
        this.ide.PageSplit   = ws && ws.design ? ws.page : null;
        this.ide.CenterSplit = ws ? ws.centerSplit : null;
        this.ide.SideSplit   = ws ? ws.sideSplit   : null;
        this.ide.EditSplit   = ws && !ws.design ? ws.page : null;

        /* The two per-designer helpers, which speak through those widgets. */
        this.ide.palette = state && state.designer ? state.designer.palette : null;
        this.ide.events  = state && state.designer ? state.designer.events  : null;

        /* This tab's canvas carries the menu; see CANVAS_MENU. */
        if (this.ide.Glass)
            this.ide.Glass.Menu = CANVAS_MENU;

        /* The panel used to speak about a selection alone, and so was hidden
         * on every code tab -- 280 pixels of nothing beside the one kind of file
         * that has wanted a list of what is in it since Visual Basic. It holds
         * two things now and `Outline` decides which, because which one belongs
         * there is the same question as what is in it. */
        this.ide.outline.place();

        /* And the find bar speaks about an editor, which has just changed hands. */
        this.ide.finder.sync();

        /* The View menu as well, for the same handover: with no theme chosen
         * its mark is what the editor on screen reports, and the editor has
         * just changed. */
        this.ide.dressViewMenu();
    }

    save() {
        const state = this.activeState();
        if (!state) return false;

        /* A view is not a file: the git tab has nothing to write. */
        if (state.synthetic) return true;
        if (!this.liveDirty(state)) return true;   // nothing to save
        if (state.foreign) { this.warnForeign(state.name); return false; }

        if (state.mode === "design") {
            if (!this.ide.designer.save()) return false;
        } else {
            try {
                File.Save(Path.Join(this.ide.project, this.ide.activeFile), this.ide.Editor.Text);
            } catch (e) {
                Message.Error("Could not save {0}:\n{1}", this.ide.activeFile, e.message);
                return false;
            }
            this.ide.Editor.Modified = false;
        }
        state.dirty = false;
        /* What is on disk is what we just wrote, so the watch has nothing to
         * report -- this is the line that keeps a notice off every save. */
        try { state.onDisk = File.Load(Path.Join(this.ide.project, this.ide.activeFile)); }
        catch (e) { /* saved and then removed: the watch will say so */ }
        state.changedOnDisk = false;
        this.ide.log(Locale.Text("Saved {0}\n", this.ide.activeFile));
        this.ide.classes.sourcesChanged();
        this.checkSyntax(this.ide.activeFile, this.ide.Editor);
        /* A program running under the debugger is offered what changed. */
        if (state.mode !== "design")
            this.ide.debugger_.saved(this.ide.activeFile, this.ide.Editor.Text);
        /* A saved `.form` is a different set of controls to propose. */
        this.ide.completion.forget();
        this.render();
        this.ide.afterSave();
        this.ide.refresh();
        return true;
    }

    /*
     * What the file says the moment it lands on disk.
     *
     * `Source.Check` compiles without running, so asking is free of
     * consequence -- and the answer says *where*, which is what puts the
     * complaint in the gutter beside the line rather than in a dialog about a
     * file.  The line is named in the console too, where `SOURCE_LINK` makes it
     * clickable: the mark is for the file one is looking at, the line for the
     * file one is not.
     *
     * **On save and not on every keystroke.** Half a line is not a syntax error,
     * and an editor that says so while one is still typing it is an editor
     * nobody leaves switched on.  Saving is the moment the file becomes
     * something another process would read.
     *
     * It never refuses the save: code that does not compile is exactly what one
     * wants written down before going to look something up.
     */
    checkSyntax(name, editor) {
        if (!editor || !Path.IsExtension(name, "js")) return true;

        /* Only ours: a bookmark or a mark somebody else put there is not this
         * function's to clear. The underline follows the mark: the gutter says
         * which line, the `Diagnostic` says which word and carries the same
         * sentence to the pointer, exactly as `Live` does for a name. */
        editor.ClearMarks("Error");
        editor.ClearDiagnostics("Error");

        /* A form's own file is compiled under its `.form` names, so a bare
         * assignment or `delete` of a control is the compiler's refusal here,
         * where it is typed, and not only when the form loads. */
        const scope = this.ide.formFiles.scopeOfFile(name);
        const bad   = scope
            ? Source.Check(editor.Text, scope.Class, scope.Names)
            : Source.Check(editor.Text);

        /* Its own source, keyed by the file: saving one file says nothing about
         * whether another still compiles, and a collector that let it would
         * clear a complaint nobody answered. */
        this.ide.problems.report(`syntax:${name}`, bad
            ? [{ kind: "Error", file: name, line: bad.Line, text: bad.Message }]
            : []);

        if (!bad) return true;

        if (bad.Line > 0) {
            const column = bad.Column > 0 ? bad.Column : 1;
            const span   = this.errorSpan(editor.Text, bad.Line, column);

            editor.Mark(bad.Line, "Error", bad.Message);
            editor.Diagnostic(bad.Line, column, span, "Error", bad.Message);
        }
        this.ide.log(`${name}:${bad.Line}: ${bad.Message}\n`);
        return false;
    }

    /*
     * How much to underline: `Source.Check` gives the point where the parser
     * stopped, not how big the wrong thing is. The word at that point, or one
     * character when it stopped on punctuation or at the end of the line --
     * which is the `)` it expected and did not find.
     */
    errorSpan(text, line, column) {
        const source = text.split("\n")[line - 1] || "";
        const start  = Math.max(0, column - 1);

        if (start >= source.length) return 1;

        const word = new Regex(/^[A-Za-z0-9_$]+/).Match(source.slice(start));
        return word ? word.Length : 1;
    }

    /* --- what happens to a file while it is open --------------------------
     *
     * An editor open on a file somebody else rewrote had no way to know, and
     * the only cure was remembering to reload by hand. `File.Watch` is the
     * runtime's answer; this is what the IDE does with it.
     *
     * **The IDE writes these files itself**, so the question is never "did it
     * change" but "did somebody else change it". The bytes on disk against the
     * bytes last read answers that exactly, and answers a second question for
     * free: a rewrite with identical content has changed nothing worth a notice.
     */
    watch(name, state) {
        const path = Path.Join(this.ide.project, name);

        state.watch = File.Watch(path, () => {
            const tab = this.openTabs.get(name);
            if (!tab) return;

            /*
             * **The event is a hint; the disk is the answer.** A `"Deleted"`
             * does not mean the file is gone -- it means something happened to
             * that path, and plenty of programs rewrite a file by taking the
             * old one away and putting a new one there. `git restore` is one of
             * them, so discarding a change said *ClientsForm.js is no longer on
             * disk* about a file that was sitting right there, restored.
             *
             * Asking is one `File.Exists`, and it cannot be wrong in the way
             * believing the event can.
             */
            const gone = !File.Exists(path);
            const was  = tab.goneFromDisk;

            tab.goneFromDisk = gone;
            if (gone) {
                this.ide.showReloadBar();
                return;
            }

            let now;
            try { now = File.Load(path); } catch (e) { return; }

            if (now === tab.onDisk) {
                /* Our own save, or a file that came back exactly as it was --
                 * which still has a notice to take down if one went up. */
                if (!was) return;
                tab.changedOnDisk = false;
            } else {
                tab.changedOnDisk = true;
            }
            this.ide.showReloadBar();
        });
    }

    /*
     * The IDE has just written this file itself: what is there now is ours, so
     * the watch has nothing to report about it. Whoever writes a file an open
     * tab shows says so here, or the watch takes the write for somebody else's.
     */
    wrote(name) {
        const state = this.openTabs.get(name);
        if (!state) return;
        try { state.onDisk = File.Load(Path.Join(this.ide.project, name)); }
        catch (e) { return; }
        state.changedOnDisk = false;
    }

    unwatch(state) {
        if (state && state.watch) {
            state.watch.Stop();
            state.watch = null;
        }
    }

    /*
     * Whether the active tab has unsaved work over a file somebody else has
     * written, with the notice put up if it does. The disk is asked and not
     * only the flag: the watch speaks a moment later, and `ide_save` can come
     * in between.
     */
    wouldSaveOver() {
        const state = this.activeState();
        if (!state || state.synthetic || !this.liveDirty(state)) return false;

        if (!state.changedOnDisk) {
            try {
                if (File.Load(Path.Join(this.ide.project, state.name)) === state.onDisk)
                    return false;
            } catch (e) { return false; }   /* gone: there is nothing to lose */
            state.changedOnDisk = true;
        }
        this.ide.showReloadBar();
        return true;
    }

    /*
     * Taking the file as it is now: the tab is rebuilt from disk, which is what
     * `reloadFromDisk` already did for the file the IDE itself rewrote.
     */
    takeFromDisk(name) {
        const state = this.openTabs.get(name);
        if (!state) return;

        state.changedOnDisk = false;
        state.goneFromDisk  = false;
        state.onDisk        = File.Load(Path.Join(this.ide.project, name));
        this.reloadFromDisk(name);
        this.ide.showReloadBar();
    }

    /*
     * A change the IDE makes to a source file by itself -- a control's handlers
     * following its new name, a class renamed with its form -- applied to
     * **both** copies there are: the file, and the open tab's editor.
     *
     * It used to be the file alone, and the tab kept the old text: a dirty tab
     * then saved the old names back over the rename, and even a clean one sat
     * there saying `class Form1` until the next save wrote it. The file is
     * written so the pair on disk agrees (the `.form` beside it has just been
     * saved); the editor gets the same change on top of whatever was typed into
     * it, and stays exactly as dirty as it was. Assigning `Text` costs the tab
     * its undo history, which is the price of not losing its content.
     *
     * `change(text)` answers the new text; answering the same text is no change.
     */
    rewriteSource(name, change) {
        const path  = Path.Join(this.ide.project, name);
        const state = this.openTabs.get(name);

        /* Not a byte of a file that is not UTF-8: the rewrite would be its
         * text, which is the file with its accents gone. Said, not skipped. */
        if ((state && state.foreign) || (File.Exists(path) && TabSet.notUtf8(path))) {
            this.warnForeign(name);
            return;
        }

        if (File.Exists(path)) {
            const disk = File.Load(path);
            const next = change(disk);
            if (next !== disk) File.Save(path, next);
            if (state) state.onDisk = next;
        }

        const editor = state && state.editor;
        if (!editor) return;

        const text = editor.Text;
        const next = change(text);
        if (next === text) return;

        /* A change the file did not take leaves the tab with something to save,
         * whatever it was before. */
        const dirty = this.liveDirty(state) || next !== state.onDisk;
        const line  = editor.Line;

        editor.Text     = next;
        editor.Modified = dirty;
        state.text      = next;
        state.dirty     = dirty;
        editor.GotoLine(line);
        this.render();
    }

    /*
     * Saves every dirty tab, or only those of `only`, and answers whether all
     * of them were saved -- which is what lets "save and close" not close the
     * one that failed. Run and Save All use it: a .form and its .js travel
     * together, and one cannot run with either unsaved.
     *
     * **A file somebody else changed is not written over in passing.** The
     * notice about it is shown for the tab on screen only, so a `git pull`
     * under a tab in the background would be undone by Save All with nothing
     * said. Such a tab is skipped, brought to the front where its notice is,
     * and named; saving it from there, or hiding the notice, is the answer.
     */
    saveAllDirty(only) {
        let   wasActive = this.ide.activeFile;
        let   ok        = true;
        const newer     = [];

        for (const name of [...this.tabOrder]) {
            if (only && !only.includes(name)) continue;
            const state = this.openTabs.get(name);
            if (!state) continue;
            if (!this.dirtyOf(name, state)) continue;
            if (state.foreign) { this.warnForeign(name); ok = false; continue; }
            if (state.changedOnDisk) { newer.push(name); ok = false; continue; }
            this.switchTo(name);
            if (state.mode === "design") {
                if (!this.ide.designer.save()) { ok = false; continue; }
                try { state.onDisk = File.Load(Path.Join(this.ide.project, name)); }
                catch (e) { /* nothing to compare against */ }
                state.changedOnDisk = false;
            } else {
                try {
                    File.Save(Path.Join(this.ide.project, name), state.editor.Text);
                } catch (e) {
                    Message.Error("Could not save {0}:\n{1}", name, e.message);
                    ok = false;
                    continue;
                }
                state.editor.Modified = false;
                state.onDisk = state.editor.Text;   /* ours, not somebody else's */
                state.changedOnDisk = false;
                this.ide.classes.sourcesChanged();
                this.checkSyntax(name, state.editor);
                this.ide.debugger_.saved(name, state.editor.Text);
            }
            state.dirty = false;
        }
        if (newer.length) {
            wasActive = newer[0];
            Message.Warning("{0}", Locale.Plural(
                "{1} changed on disk and was not saved over. Save it from its tab to keep your version, or reload it.",
                "{0} files changed on disk and were not saved over: {1}. Save each from its tab to keep your version, or reload it.",
                newer.length, newer.join(", ")));
        }
        if (wasActive && this.ide.activeFile !== wasActive) this.switchTo(wasActive);
        this.ide.completion.forget();
        this.render();
        this.ide.afterSave();
        this.ide.refresh();
        return ok;
    }

    /* Whether there are unsaved changes, whichever the mode.  This is about the
     * active tab: each tab knows its own, the global question is saveAllDirty's. */
    isDirty() {
        const state = this.activeState();
        return state ? this.liveDirty(state) : false;
    }

    /*
     * Which tabs have unsaved changes.  A dialog that asks about them has to be
     * able to *name* them -- "3 files have unsaved changes" with no list is a
     * question nobody can answer -- and `hasDirty` is the same walk answered
     * yes or no.  One walk, so the two can never disagree about what is dirty.
     */
    dirtyNames() {
        const out = [];
        for (const [name, state] of this.openTabs) {
            if (this.dirtyOf(name, state)) out.push(name);
        }
        return out;
    }

    hasDirty() { return this.dirtyNames().length > 0; }

    /*
     * What one open tab holds *right now*, as something `File.SaveJson` can
     * write. `Recovery` is the caller, and the knowledge of where a tab keeps
     * its content stays here, where the tabs are made.
     *
     * The live widget and not `state`, for the same reason `saveActiveState`
     * exists: the active tab's text is in its editor and its tree is on its
     * surface, and `state` is only caught up when the tab is switched away
     * from -- which is exactly the tab a crash is most likely to take.
     */
    contentOf(name) {
        const state = this.openTabs.get(name);
        if (!state || state.foreign) return null;

        if (state.mode === "design") {
            const designer = state.designer && !state.stale ? state.designer : null;
            if (!designer)
                return { name, mode: "design", root: state.root };

            /*
             * **One serialization per edit.** `Completion.declaredClasses` asks
             * for this on every caret move, and building the whole node tree of
             * a form each time was 0.8 ms of every question -- a capture of the
             * completion phase put 160 of 320 ms there. `Designer.touch` is the
             * one call every edit makes, so its version is what the answer
             * changes on; the designer itself is part of the key because a
             * reload replaces it at version zero.
             */
            if (state.formOf !== designer || state.formAt !== designer.version) {
                state.formOf = designer;
                state.formAt = designer.version;
                state.formCached = designer.serializeForm();
            }
            return { name, mode: "design", root: state.formCached };
        }
        return { name, mode: "edit",
                 text: state.editor ? state.editor.Text : state.text };
    }

    /* Which version of the file a tab's work was started from, as a digest: what
     * `restore` compares to tell a file that moved on since the crash. */
    diskMark(name) {
        const state = this.openTabs.get(name);
        return state && typeof state.onDisk === "string" ? Hash.Sha256(state.onDisk) : "";
    }

    /*
     * ...and back again, into a tab opened for it, left **dirty**: what is on
     * screen is not what is in the file, and the tab has to say so.
     *
     * The mode is checked against the tab's own rather than trusted: a snapshot
     * outlives the project it was taken from, and a `.form` that has since
     * become something else would otherwise be handed a tree to draw.
     *
     * **A file that changed since the snapshot says so**, with the notice a
     * watch would have put up: the work is on top of a version that is not the
     * one on disk any more -- a `git pull` after the crash -- and Save All wrote
     * over the newer one in silence. A snapshot with no mark is an older IDE's.
     */
    restore(snap) {
        if (!snap || !snap.name || !this.open(snap.name)) return false;

        const state = this.openTabs.get(snap.name);
        if (!state || state.mode !== snap.mode || state.foreign) return false;

        if (snap.mode === "design") {
            if (!state.designer) return false;
            state.designer.loadRoot(snap.root,
                                    Path.Join(this.ide.project, snap.name));
            state.designer.dirty = true;
        } else {
            if (!state.editor) return false;
            state.editor.Text     = snap.text;
            state.editor.Modified = true;
        }

        state.dirty = true;
        if (snap.disk && snap.disk !== this.diskMark(snap.name)) {
            state.changedOnDisk = true;
            this.ide.showReloadBar();
        }
        this.render();
        return true;
    }
}
