/*
 * The desk, as it was left.
 *
 * Two different memories, and telling them apart is the whole design of this
 * file. **The window is the person's**: how big it is and where the four
 * dividers sit are answers about one screen and one pair of eyes, and they are
 * the same answers in every project. **What is open is the project's**: the tabs
 * and the line each one was on are about the work, and the next project has its
 * own. So one entry for the window, one per project, and nothing that mixes the
 * two.
 *
 * **It is kept in `Settings`, not beside the project.** Delphi writes a `.dsk`
 * next to the `.dpr` and Lazarus a `.lps` next to the `.lpi`, and the first
 * thing every one of their users does is put it in `.gitignore` -- because a
 * project is a thing you hand to somebody else, and where *my* divider is is not
 * part of it. Nothing here ever writes in the project directory. `Recovery`
 * settled the same question the same way for the same reason, and this is the
 * cheaper half of it: what it protects is a minute of rearranging, not work.
 *
 * **And the map is pruned to the recent list**, which is the only bound worth
 * having: the IDE remembers a session for exactly the projects it offers to
 * reopen, so a directory that has fallen off the menu takes its session with it
 * and the file cannot grow without end. `loadRecent` already drops a project
 * that is gone; this follows it rather than keeping a second opinion about which
 * projects exist.
 *
 * **What is not here**: the selection in a designer, the scroll of an editor,
 * the undo history. Those belong to a tab that is being *kept*, which is what
 * makes `TabSet` able to give them back across a switch for free -- across a
 * restart there is no tab to keep them in, and writing them down would be
 * inventing a second, staler notion of what the widget holds. The line is the
 * exception because it is the one of them a person can name: *I was at line
 * 400*.
 */
"use strict";

/* The window, and the projects. Dotted like `tree.view` and `recovery.seconds`:
 * a settings file is something a person opens, and a prefix is how the entries
 * of one subject stay together in it. */
const WINDOW_KEY   = "session.window";
const PROJECTS_KEY = "session.projects";

/*
 * The dividers, by name, and the list is read in **this** direction on purpose:
 * what the settings file holds is what each divider is worth, never which
 * control to touch. A hand-edited file -- or one left by a future version that
 * had five of them -- can then say nothing that reaches a widget this version
 * did not mean to move.
 *
 * `PageSplit`, `CenterSplit`, `SideSplit` and `EditSplit` are the per-tab
 * workspace's (`Workspace`): there is one set per open file, so what is
 * remembered is the width the person dragged, not a widget -- see `divider`.
 */
const DIVIDERS = ["Split1", "RightSplit", "ChangesSplit", "PageSplit", "CenterSplit",
                  "SideSplit", "EditSplit"];

/*
 * Under this is not a window, it is a mistake in a file: the IDE's own minimum
 * is larger still and GTK enforces that itself, so this only has to catch a
 * number that could never have come from a resize.
 *
 * `MIN_WINDOW` and not `MIN_SIZE`, which `Designer` has too. It was a
 * redeclaration while every file shared one scope; both are modules now, so a
 * top-level `const` is its own file's, and the specific name stays because it
 * says more.
 */
const MIN_WINDOW = 200;

/*
 * The dividers whose **second** half is the one that keeps its size -- the
 * canvas and its property panel, the editor and its outline, the editor and the
 * console -- so what a person chose is how much room *that half* has, and the
 * first half takes whatever the window gives.
 *
 * `Position` is the first half's size, which is the wrong number to keep: a
 * `Position` set before the first allocation is what that allocation honours, so
 * a window that opens bigger than the one the number was measured in (maximised,
 * or a remembered size) kept the old width for the canvas and gave the panel the
 * rest. These are saved as a second number, `ends`, beside `dividers` -- which
 * stays what it was -- and put back on the split's first real rectangle.
 */
const END_FIXED = ["CenterSplit", "EditSplit", "RightSplit", "ChangesSplit"];

/* The console's height when nobody has chosen one: what `MainForm.form` draws it
 * with (a 648 split at 464, less its handle). */
const CONSOLE_H = 190;

/* And the commit box's, which is the message box, its button and the line under
 * the list -- what the side panel opens with, room for the line included. */
const COMMIT_H = 140;

/* How long a split is along the axis it divides. */
function extentOf(split) {
    const box = split.Bounds();
    return split.Arrangement === "Vertical" ? box.Height : box.Width;
}

export class Session {

    /** @param {MainForm} ide */
    constructor(ide) {
        this.ide = ide;

        /*
         * The last size seen while the window was **not** maximised, which is
         * the number that has to be written down.
         *
         * A maximised window reports the screen, so remembering that and
         * restoring it un-maximised gives back a window with no frame left to
         * grab -- the bug every toolkit's users know and nobody can name. The
         * cure is the one GNOME's own applications use: track the size the
         * ordinary way, ignore the frames where the window is maximised, and
         * write the flag down beside it.
         */
        this.size = null;

        /* What the project panel is doing, once one of its buttons has said:
         * `null` until then, and the file's own answer is what stands.  See
         * `noteSide`. */
        this.sideLive = null;
    }

    /* --- the window ------------------------------------------------------ */

    /* What was written down, or null -- and checked rather than trusted, for
     * the reason `Recovery.seconds` gives: a settings file is a file, and one
     * edited by hand is one of the ways this is written. */
    window() {
        const saved = Settings.Get(WINDOW_KEY, null);
        return saved && typeof saved === "object" && !Array.isArray(saved)
            ? saved : null;
    }

    /*
     * The window, before it is shown.
     *
     * `Form_Open` runs *before* `gtk_window_present`, so a size set here is the
     * size the window is mapped at and never a resize the user watches happen --
     * which is the same moment the `.form`'s own `Width` and `Height` take
     * effect, and why this can simply take their place.
     *
     * **There is no position.** GTK4 has no way to place its own window and
     * Wayland has no way to let it, so a remembered X and Y would be a setting
     * that lies: written every time, read every time, obeyed by nothing. The
     * size is the part the toolkit can still promise.
     */
    restoreWindow() {
        const saved = this.window();
        if (!saved) return false;

        const ide = this.ide;

        if (this.sane(saved.width) && this.sane(saved.height)) {
            /* Before `Maximized` and not instead of it: this is the size
             * un-maximising has to give back. */
            ide.Resize(saved.width, saved.height);
            this.size = { width: saved.width, height: saved.height };
        }
        if (saved.maximized === true) ide.Maximized = true;

        const at = saved.dividers && typeof saved.dividers === "object"
            ? saved.dividers : {};
        for (const name of DIVIDERS) {
            const where = Number(at[name]);
            if (ide[name] && Number.isFinite(where) && where > 0)
                ide[name].Position = Math.round(where);
        }
        /* The console keeps its height and the editor takes the rest. With a
         * divider saved by a version that did not keep `ends` there is nothing
         * to say how tall the console was, so it stays where it was left; with
         * none at all it is the height the form is drawn with. */
        if (ide.RightSplit)
            this.settle(ide.RightSplit, "RightSplit",
                        Number(at.RightSplit) > 0 ? 0 : CONSOLE_H);
        /* The list and the message box, which is the same bargain one column
         * over: the box keeps the height it was dragged to and the list takes
         * the rest. */
        if (ide.ChangesSplit)
            this.settle(ide.ChangesSplit, "ChangesSplit",
                        Number(at.ChangesSplit) > 0 ? 0 : COMMIT_H);
        return true;
    }

    sane(n) {
        return Number.isFinite(Number(n)) && Number(n) >= MIN_WINDOW;
    }

    /*
     * Where one divider sits, for a page that is being built right now.
     *
     * The per-tab workspace is new every time a file opens, so its splits have
     * no widget at the moment `restoreWindow` runs -- there is nothing open
     * yet. The live value of the page on screen is the freshest answer (a drag
     * on one form is a preference about the window, and the next form should
     * inherit it), and the saved value is the answer when nothing is open.
     */
    divider(name, fallback) {
        const live = this.ide[name];
        if (live && live.Position > 0) return live.Position;

        const saved = this.window();
        const at    = saved && saved.dividers;
        const where = Number(at && at[name]);
        return Number.isFinite(where) && where > 0 ? Math.round(where) : fallback;
    }

    /*
     * How much room the second half of one of `END_FIXED` has: the live page's
     * if there is one, else the saved one, else nothing -- the caller's own.
     */
    endOf(name) {
        const live = this.ide[name];
        if (live) {
            const size = extentOf(live);
            if (size > 0 && live.Position > 0 && size > live.Position)
                return size - live.Position;
        }
        const saved = this.window();
        const end   = Number(saved && saved.ends && saved.ends[name]);
        return Number.isFinite(end) && end > 0 ? Math.round(end) : 0;
    }

    /*
     * Gives the second half its room once the split has a size: on its first
     * real rectangle, because anything earlier is worked out against nothing.
     * `fallback` is what it gets when nobody ever chose -- 0 is *leave it*.
     */
    settle(split, name, fallback = 0) {
        const end = this.endOf(name) || fallback;
        if (!end) return;

        split.On("Allocated", () => {
            const size = extentOf(split);
            if (size > end + MIN_WINDOW / 2) split.Position = size - end;
        });
    }

    /*
     * The project panel: folded to its strip or out, and the width it had
     * while it was out.
     *
     * A folded panel has no divider to read -- the half is the strip's, and
     * the divider says the strip's width -- so the width it comes back to is
     * kept beside the fold instead of being read off a widget.  It is
     * furniture of the window like the dividers and not of the project, and it
     * is checked rather than trusted for the same reason they are: this is a
     * file a person can edit.
     */
    side() {
        const saved = this.window();
        const side  = saved && saved.side && typeof saved.side === "object"
                      ? saved.side : null;
        const width = Number(side && side.width);
        return {
            hidden: !!(side && side.hidden),
            width:  Number.isFinite(width) && width > 0 ? Math.round(width) : 0,
        };
    }

    /* What the panel is doing now, for `saveWindow`: said by the button that
     * folded or unfolded it, and the file's own answer stands until one of
     * them runs. */
    noteSide(hidden, width) {
        const n = Number(width);
        this.sideLive = { hidden: !!hidden,
                          width:  Number.isFinite(n) && n > 0 ? Math.round(n) : 0 };
    }

    /*
     * What the View menu left showing: the bottom panel and the toolbar, each
     * `true` unless the file says otherwise -- a file this version has not
     * written yet is a first run, and a first run shows everything.  The
     * project panel is **not** here: it is `side` above, which keeps the width
     * it comes back to, and one fact in two keys is how the two come to
     * disagree.
     *
     * Checked rather than trusted, like everything else read out of this file:
     * a hand-edited `"console": 0` shows the panel rather than hiding it.
     */
    view() {
        const saved = this.window();
        const view  = saved && saved.view && typeof saved.view === "object"
                      ? saved.view : {};
        return { console: view.console !== false,
                 toolbar: view.toolbar !== false };
    }

    /*
     * Every resize, which is what `Form_Resize` is for and all this costs: two
     * numbers, compared and kept. Nothing is written here -- a `Settings.Set`
     * per frame of a drag is a file rewritten a hundred times to record a
     * gesture that is not over.
     */
    noteSize(width, height) {
        if (this.ide.Maximized || this.ide.FullScreen) return;
        if (!this.sane(width) || !this.sane(height)) return;

        this.size = { width, height };
    }

    /* The window and its furniture, written down. */
    saveWindow() {
        const ide = this.ide;
        const dividers = {};

        for (const name of DIVIDERS)
            if (ide[name]) dividers[name] = ide[name].Position;

        /* What a page not on screen cannot say is kept from the last time. */
        const before = this.window();
        const kept   = before && before.ends && typeof before.ends === "object"
                       ? before.ends : {};
        const ends   = {};
        /* The names this version means, and nothing a file happens to hold --
         * and no `Object.assign`, which is not in this language. */
        for (const name of END_FIXED) {
            const last = Number(kept[name]);
            if (Number.isFinite(last) && last > 0) ends[name] = last;
            if (!ide[name]) continue;

            /*
             * **A half that is put away cannot say how much room it is worth.**
             * `Position` still holds where the divider was the last time both
             * halves were there, while the split is allocated whole -- so
             * `size - Position` grows with the window and the half does not.
             * What the file already says stands, which is how a console hidden
             * before the window was resized comes back the height it was.
             */
            const halves = ide[name].Children;
            const end    = halves[halves.length - 1];
            if (end && !end.Visible) continue;

            const size = extentOf(ide[name]);
            if (size > ide[name].Position) ends[name] = size - ide[name].Position;
        }

        const saved = { maximized: !!ide.Maximized, dividers, ends,
                        /* What the View menu left showing.  The folded project
                         * panel is `side` and not repeated here: it carries the
                         * width it comes back to. */
                        view: { console: !!ide.ConsoleBox.Visible,
                                toolbar: !!ide.ToolBar.Visible } };
        /* The folded project panel, if there is one: the divider above says
         * the strip's width while it is folded, so the width to come back to
         * is this pair and not that number. */
        const side = this.sideLive || this.side();
        if (side.hidden || side.width > 0) saved.side = side;
        if (this.size) {
            saved.width  = this.size.width;
            saved.height = this.size.height;
        }
        return Settings.Set(WINDOW_KEY, saved);
    }

    /* --- what was open --------------------------------------------------- */

    /* The whole map, checked the same way -- an array or a string where an
     * object should be is an empty memory and not an error to report. */
    projects() {
        const saved = Settings.Get(PROJECTS_KEY, null);
        return saved && typeof saved === "object" && !Array.isArray(saved)
            ? saved : {};
    }

    /* A project's breakpoints and watches, as `Debugger.snapshot` wrote them,
     * or null. */
    debugOf(dir) {
        const one = this.projects()[dir];
        return one && one.debug && typeof one.debug === "object" ? one.debug : null;
    }

    /* What is remembered for one project, or null. */
    tabsOf(dir) {
        const one = this.projects()[dir];
        return one && Array.isArray(one.files) && one.files.length ? one : null;
    }

    /*
     * The open tabs of the project that is open now.
     *
     * The position comes from the tab's **own editor**, which is where it is:
     * every code tab holds its editor for as long as it is open, so this is
     * the live caret of all of them and not only of the one on screen. Both
     * numbers are saved -- `Line` and `Column` -- because a caret put back on
     * its line and left at the first column is half a caret, and `Select` is
     * what puts both. A design tab has no line and is written down without
     * one.
     */
    saveTabs() {
        const ide = this.ide;
        if (!ide.project) return false;

        const files = [];
        for (const name of ide.tabs.tabOrder) {
            const state  = ide.tabs.openTabs.get(name);
            /* A view is not a file, and reopening one by name would ask for a
             * file the project does not have. The git tab is opened from its
             * menu, not from what was open last time. */
            if (state && state.synthetic) continue;

            const line   = state && state.editor ? state.editor.Line : 0;
            const column = state && state.editor ? state.editor.Column : 0;

            files.push(line > 1 || column > 1 ? { name, line, column } : { name });
        }

        const all = this.projects();

        /* The breakpoints and watches are the project's too: kept with its tabs,
         * in the person's settings and never in the project, for the reason at
         * the head of this file -- where *I* stop is not part of what is handed
         * to somebody else. */
        const debug = ide.debugger_ ? ide.debugger_.snapshot() : null;
        const kept  = debug && (debug.breakpoints.length || debug.watches.length) ? debug : null;

        /* Nothing open and nothing kept is nothing to restore, so the entry
         * goes rather than being kept as an empty one: the map holds sessions,
         * and a session with nothing in it is not one. */
        if (files.length || kept) {
            const one = { files, active: ide.activeFile || "" };
            if (kept) one.debug = kept;
            all[ide.project] = one;
        } else {
            delete all[ide.project];
        }

        return Settings.Set(PROJECTS_KEY, this.pruned(all));
    }

    /* Only the projects the recent menu still offers. See the head of this
     * file: the recent list is what decides which projects the IDE remembers,
     * and one list deciding it is one list to be wrong. */
    pruned(all) {
        const keep = new Set(this.ide.recent);
        const out  = {};

        for (const dir in all)
            if (keep.has(dir)) out[dir] = all[dir];
        return out;
    }

    /*
     * ...and back, when that project opens again. What comes back is how many
     * tabs it reopened, which is what a test reads and what the log says.
     *
     * A file that is gone since is skipped **silently**: `TabSet.open` puts up a
     * dialog for a file that is not there, which is right when a person asked
     * for it by name and wrong six times over when it is a session reopening
     * what a `git checkout` has taken away. Checking first is what keeps the two
     * answers apart.
     *
     * Nothing here is ever dirty. What was unsaved is `Recovery`'s, it is
     * offered right after this, and it lands in these same tabs -- which is why
     * this runs first: the recovered text goes into a tab that is already open
     * and already showing the right file.
     */
    restoreTabs(dir) {
        const saved = this.tabsOf(dir);
        if (!saved) return 0;

        const tabs = this.ide.tabs;
        let done = 0;

        for (const one of saved.files) {
            const name = one && typeof one.name === "string" ? one.name : "";
            if (!name || !File.Exists(File.Join(dir, name))) continue;

            /*
             * One file that cannot be opened must not take the project with it.
             * A `.form` that is no longer valid JSON throws where it is read,
             * and before there was a session that could only happen to somebody
             * who had just clicked on it; now it happens while a project opens,
             * with the tree already built and the recovery offer still to come.
             * Said once in the log and stepped over -- the same bargain
             * `Settings` itself makes, where a file that cannot be read counts
             * as empty rather than stopping the program from starting.
             */
            try {
                if (!tabs.open(name)) continue;

                const state  = tabs.openTabs.get(name);
                const line   = Number(one.line) || 1;
                const column = Number(one.column) || 1;

                if (state && state.editor && (line > 1 || column > 1))
                    state.editor.Select(line, column);

                done++;
            } catch (e) {
                this.ide.log(Locale.Text("Session: {0}: {1}\n", name, e.message));
            }
        }

        /* Last, so the tab that was in front is in front however many opened
         * after it -- and only if it is one of the ones that made it back. */
        if (saved.active && tabs.openTabs.has(saved.active))
            tabs.switchTo(saved.active);

        return done;
    }

    /*
     * Both halves, at the moments a session actually ends: quitting, and opening
     * another project. Not on a timer -- what is at stake is the furniture, and
     * `Recovery` is the net under the work.
     */
    save() {
        this.saveTabs();
        this.saveWindow();
    }
}
