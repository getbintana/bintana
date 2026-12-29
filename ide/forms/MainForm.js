/*
 * Bintana IDE -- written in Bintana, running on the Bintana runtime.
 *
 *   bintana ide                     opens empty
 *   bintana ide examples/hello      opens that project
 *
 * Everything this file needed and did not exist (Arrangement, Split,
 * SourceEditor, File, Dir, Exec, Dialog) was added to the runtime.  That is the
 * rule: the IDE has no privileges, it uses the same API as any application.
 *
 * What is left in *this* file is the window: the project it has open, the recent
 * list, `refresh` -- the one place that decides what is enabled and what the
 * status bar says -- and one line per control event.  A control's event is looked
 * up on the form (`bta_emit` asks `form.BtnWelcomeOpen_Click`), so every handler has to
 * be a method of `MainForm` and cannot live anywhere else; what it can do is
 * hand the work to whoever owns the subject:
 *
 *   Classes       what the project holds, and what each class is called
 *   ProjectTree   ...as the file tree shows it
 *   FormFiles     creating, renaming and deleting a form, and writing its code
 *   TabSet        the open files, each page owning its editor or its canvas
 *   Designer      the form designer (and the three panels beside it)
 *   Finder        the find bar
 *   Runner        running the project, and reading what it printed
 *   Manifest      project.btp, and everything that writes to it
 *
 * The one-line delegations below are that surface: they are what the helpers call
 * each other through, and what `tests/ide` drives by name.
 */
"use strict";

/*
 * A place, as a traceback writes one: `at Boom_Click (/path/Form1.js:42:30)`.
 *
 * One string for the two who need it -- the click, which reads the token under
 * the pointer back, and the scan that finds the frame a failed run died in.
 * It was PCRE2's as well while the pane was a terminal and `LinkPattern` made
 * the text clickable; the pane is an ordinary `TextEditor` now, so it is only
 * ever a JavaScript regex -- see `Runner.linkAt`.
 */
export const SOURCE_LINK = "[\\w./+:\\\\-]+\\.(?:js|form|btp|json):\\d+";

/* What the output pane keeps, in characters. Long enough for a traceback and
 * the output that led to it; short enough that a runaway `Console.WriteLine` is a bounded
 * cost. Half of it goes when it is passed, so the trim is rare. */
const LOG_MAX = 200000;

/* The languages `Format` speaks: the ones whose nesting is delimiters. Markdown
 * and XML are opened in a `SourceEditor` too, and formatting either of them
 * would take the indentation out of prose and tags. */
const FORMAT_LANGUAGES = ["js", "json", "css"];

/*
 * The libraries a new *form* project starts with.
 *
 * **Why a library is a default at all, which is a decision and not a
 * convenience.** The runtime refuses a blocking `MsgBox` because GTK4's dialogs
 * are fire-and-forget, and `docs/llm/issues.md` records the answer as *"a
 * question is a form"*. That is right and it is the wrong thing to meet on the
 * first day: it means **every** application writes a yes/no window and a
 * one-field window by hand before it does anything else, and the tree had three
 * copies of the first and two of the second, all written from the same two
 * examples. `lib/dialog` is those five, merged. A default puts them one call
 * away instead of one file away.
 *
 * **A list and not a special case**, so the second library that earns this is
 * one line here rather than a second mechanism. What earns it is a thing a
 * project cannot do without and that a *project's author* should not have to
 * write; what does not is anything a caller might reasonably do without.
 *
 * **Only for form projects, and that is not tidiness.** A `main` project never
 * calls `gtk_init` -- a project with a `main` has no display, so it cannot make
 * widgets at all -- and both of these classes are `Form` subclasses. A console
 * project carrying `uses: ["dialog"]` would be a manifest that names a library
 * whose every class is a window, and a person reading it would be misled.
 *
 * **It is a default and not a requirement.** The key is an ordinary field on
 * `ProjectFile`, the dialog that edits libraries can drop it, and
 * `examples/clients` shows a project that uses it. Nothing checks that a
 * project wants what it was given.
 */
const NEW_FORM_USES = ["dialog"];

/* The release a new project starts at: the one `Metainfo.create` writes as its
 * first, so the two agree from the start. */
const NEW_VERSION = "0.1.0";

/* The stylesheet a new project starts with: how the application looks, in the
 * one place that answers for it.  A control wears a class from here by setting
 * Style; Background, Foreground and Font on a control are the exception. */
const APP_CSS = `/*
 * <project>/app.css -- the application's own look.
 *
 * A class here is worn by setting Style on a control ("danger", or "card title"
 * for more than one).  The desktop's theme already declares plenty of them --
 * suggested-action, destructive-action, title-1, heading, dim-label, monospace,
 * flat -- so a control can be dressed before anything is written here.
 */

/* .danger {
 *     background-color: #c01c28;
 *     color: #ffffff;
 * }
 *
 * .danger:hover {
 *     background-color: #e01b24;
 * }
 */
`;

/*
 * What a console project starts as.
 *
 * A project that declares `main` opens no window and never touches the display,
 * so it gets neither a form nor an `app.css`: a stylesheet for a program with
 * nothing on screen would be a file that can only ever be wrong. What it gets is
 * the one function the runtime will call, and a line saying what the shape is
 * for -- the same job `Form1` does for a project that draws.
 */
const MAIN_JS = `/*
 * <project>/Main.js -- a console project: no window, no display.
 *
 * The runtime calls Main() once the sources are loaded and the program ends when
 * nothing is left to answer for: no child running, no timer armed, no file
 * watched.  Application.Quit(code) ends it with a status.
 */
"use strict";

function Main() {
    Console.WriteLine("Hello from " + Application.Name);
}
`;

/* The tab strip's action button, in order of preference: the first the desktop
 * really has wins.  See dressTabActions. */
export const TAB_ACTION_ICON = [
    "view-more-symbolic", "open-menu-symbolic",
    "document-properties-symbolic", "pan-down-symbolic",
];

/* The fold button's icon, in order of preference: the first the desktop really
 * has wins.  The preference lives here and not in the `.form` because the file
 * can only name one icon, and the one this window wants
 * (`sidebar-hide-symbolic`) is not in every theme the suite runs against --
 * `tests/ide` walks the declared names, so a file may only carry one that
 * resolves under the fallback theme.  The strip's own buttons carry their
 * lists beside their views (`ProjectTree.sideEntries`, `Changes.sideEntries`),
 * since which picture says *Project*, *Files* or *Changes* is the view's own
 * fact.  See dressSide. */
const SIDE_HIDE_ICON = [
    "sidebar-hide-symbolic", "go-previous-symbolic", "pan-start-symbolic",
];

/* What is asked for the divider when the project panel is folded.  A `Split`'s
 * half cannot be squeezed below what it holds, so this is a request and the
 * strip's own buttons are the answer: 30 asks, a button's minimum of ~36 is
 * what comes back, and that is the right way round -- a theme with fatter
 * buttons gets a fatter strip.  See foldSide. */
const SIDE_STRIP_W = 30;

/*
 * The editor's own view settings, which the View menu carries: dotted like
 * `tree.view` and `side.view`, because a settings file is a file a person
 * opens and a prefix is how the entries of one subject stay together.  There
 * is one editor per code tab and every one of them is born with these, so what
 * is set is the reader's and not one tab's -- see `dressEditor`.
 */
const EDITOR_LINES_KEY = "editor.lineNumbers";
const EDITOR_WRAP_KEY  = "editor.wrap";
const EDITOR_MAP_KEY   = "editor.minimap";
const EDITOR_THEME_KEY = "editor.theme";

/* The designer's lattice is a view setting too, and it is the reader's: one
 * answer for every form tab, written with the window's other view choices. */
const DESIGNER_GRID_KEY = "designer.grid";

/*
 * The syntax themes the runtime offers, asked of the class: the list cannot
 * drift from what `Theme` accepts, and no widget is built to ask.  The ids are
 * *values* and not prose -- nothing translates them, and a catalogue holding
 * `cobalt` would be a catalogue translating a keyword.
 */
const EDITOR_THEMES = Widget.PropertyOptions("SourceEditor", "Theme");

/* How many projects the "Recent projects" menu remembers.  Where they are kept
 * is Settings' business, and Settings is per application, so the IDE's list
 * never collides with any other project's (nor with the tests'). */
/* The file a project opens on when there is no session to restore: the one it
 * was written for a person to read. */
const README = "README.md";

const RECENT_MAX = 8;
const RECENT_KEY = "recent";

/* Where the last *New project* wrote, so the next one starts beside it instead
 * of at home again.  `MainForm` asks it only with no project open; inside one,
 * the project's own parent is the answer. */
const NEW_BASE_KEY = "new.base";

/*
 * What marks an entry of *Write handler*.  Two characters wide either way, so the
 * event names line up in a column -- the same reason `PoForm`'s marks are.
 * Written means choosing it goes there; the rest are a method that does not exist
 * yet, and choosing one writes it.
 */
/* The branch one is standing on, in a list of them.  The same bullet the Form
 * menu marks a written handler with, because it is the same kind of fact: this
 * one, of the ones offered. */
const BRANCH_HERE  = "\u2022 ";
const BRANCH_OTHER = "  ";

const HANDLER_WRITTEN = "\u2022 ";   /* • already in the .js */
const HANDLER_NEW     = "  ";
/*
 * What *Write handler* reads with nothing selected, and what *Recent projects*
 * reads with nothing in it: **the literal goes at the call site**, inside
 * `Locale.Text`, and not into a `const` here.
 *
 * Two reasons, and the second is the one that bites. A `const` is evaluated once
 * at load while the catalogue is chosen per run -- and even wrapped, a
 * `Locale.Text(SOME_CONST)` hands the extractor a *variable*, so nothing is
 * collected and the string is untranslatable exactly as a template literal would
 * be. `RECENT_EMPTY` was that: a bare literal in a const, and "(none yet)" is in
 * no catalogue.
 */

/*
 * The two things the window can be, as pages of `Pages` -- a `Switcher` with no
 * strip, which is a bare stack: one of them on screen and nothing to click
 * between them.
 *
 * Before there was a welcome page, an IDE with no project open was the whole
 * workspace with nothing in it: an empty tree, a dead toolbar, a tab strip of no
 * tabs, and a line in the output pane asking the user to open something. What a
 * window with nothing to show should show is what it can *do*, which is three
 * things -- open one, start one, or go back to one.
 */
const PAGE_WELCOME = 0;
const PAGE_WORK    = 1;


export class MainForm extends Form {

    /*
     * The helpers this window is made of, as fields and not as `Form_Open`.
     *
     * A control's event can arrive before `Form_Open` runs -- a Notebook
     * fires Switch when a page is added -- and a handler that reached for a
     * helper that was not there yet blew up.  Being fields and not `Form_Open`
     * is what fixes that for every event raised after the window exists.  None
     * of them touches a widget to be built, which is what makes that safe.
     *
     * **The load itself raises nothing by name** -- the `.form` is read inside
     * `Form`'s constructor, before these initialisers run, and `SideTabs_Switch`
     * used to arrive there with every field below unset; the runtime keeps the
     * named handlers quiet while a `.form` is applied now (`emit_on`).
     */
    finder    = new Finder(this);        // the find bar
    runner    = new Runner(this);        // running the project, and its output
    manifest  = new Manifest(this);      // project.btp
    launch    = new Launch(this);        // how this project is run, in three places
    classes   = new Classes(this);       // what the project holds, and its names
    binding   = new Binding(this);       // the record shapes a form can edit
    projectTree = new ProjectTree(this); // ...as the file tree shows it
    formFiles = new FormFiles(this);     // creating, renaming, deleting one
    strings   = new Strings(this);       // what the project shows, extracted
    catalogues = new Translations(this); // the .po files, and msgmerge
    exporter  = new Exporter(this);      // the project tree as one .tar
    installer = new Installer(this);     // the project as a Windows setup
    tabs      = new TabSet(this);        // the open files
    completion = new Completion(this);   // what the editor proposes
    callTip    = new CallTip(this);      // the parameters of the call being written
    tooltip    = new Tooltip(this);      // what the name under the pointer is
    recovery  = new Recovery(this);      // the dirty tabs, copied aside
    session   = new Session(this);       // the desk, as it was left
    /* The palette and the events page are one per form now, and these are the
     * words for *the active one*: `TabSet.placeContent` repoints them at the
     * tab on screen and nulls them when there is none, exactly as it does for
     * `ide.Editor` and `ide.designer`.  Declared here so every reader of them
     * is answered either way. */
    palette   = null;
    events    = null;
    /* F12: where a name is declared, by looking it up rather than guessing. */
    navigator = new Navigator(this);
    /* Breakpoints, the stack and the values: what the runtime's `--debug` says,
     * drawn. */
    debugger_ = new Debugger(this);
    /* What git says about the project, and the only thing here that runs one. */
    git       = new Git(this);
    /* The changed files as a page of the side bar, with the message box: the
     * Changes window is for reading a diff, and this is for living in. */
    changes   = new Changes(this);
    /* The commits, as the side panel's third page: the list is chosen there,
     * the diff is read in the Git tab. */
    history   = new History(this);
    /* The git view as a tab of the notebook: the diff the side panel chose.
     * `null` while another tab is on screen, like `Editor` and `designer`. */
    gitTab    = null;
    /* The project's databases, their schema and a console over them: a page of
     * the side bar and a page of the bottom panel. */
    data      = new Data(this);
    /* Everything that is wrong, in one list. It runs no check of its own: what
     * it collects is what the save, the lint and the failed run already found
     * and had nowhere to say. */
    problems  = new Problems(this);
    tests     = new Tests(this);         // the project's own tests, and their answer
    /* And the one thing that puts rows in it on its own: the names a file uses,
     * checked against the form beside it while it is being written. */
    /* The two checks that read a name against the `.form` beside it, shared by
     * the two things that ask: the pause, and the project pass. They come from
     * `lib/check`, and the host is what that library may ask beyond a widget
     * class: the events a project component declares, and who owns an exported
     * name -- the latter read from the completion's own cache, not from disk. */
    names     = new Names({
        componentEvents: (type) => this.classes.componentEvents(type),
        owners: () => this.completion.declaredClasses().owners,
        answers: () => this.completion.declaredClasses().answers,
        libraryOwners: () => this.completion.libraryOwners(),
    });
    live      = new Live(this);
    /* Where a name is used, and moving it everywhere it means the same thing:
     * F12's other half, and the one rename that is not the designer's. */
    refactor  = new Refactor(this);
    /* ...and the pass itself: what is wrong with the project, asked of the whole
     * of it rather than of the file on screen. */
    check     = new Check(this);
    /* ...and its child process, which is what keeps the window live while a
     * large project is checked. The in-process `check` is what the project
     * check's tests and the `bintana check` command run. */
    checkJob  = new CheckJob(this);
    /* What is in the file on screen, beside it: the side panel's other half, for
     * the tabs where there is no selection to speak about. */
    outline   = new Outline(this);

    /*
     * The catalogue the left button last selected, or null.
     *
     * The tree's menu acts on the file that is **open**, because a right click
     * does not move a TreeView's selection and an item aiming at the row it was
     * opened over would act on whichever row was selected last. A catalogue is
     * never open -- no tab holds one -- so it needs a word of its own, and this
     * is it: still *select then ask*, still only ever what the left button
     * pointed at, and it can never be confused with the open file.
     *
     * A class field because `refresh()` reads it, and `refresh()` runs on the
     * welcome page where nothing has selected anything.
     */
    selectedCatalogue = null;

    /* The image the left button last pointed at, for the same reason and with
     * the same shape: a class field because `refresh()` runs on the welcome
     * page, where nothing has ever been selected. */
    selectedImage = null;

    /* And a record's shape, which is the same case one step further: the tree
     * shows it, no tab opens, and a double click hands it to `RecordForm`. */
    selectedRecord = null;

    /* A `.conn` is the same shape again: a file in the tree that is not
     * opened as text, and a double click shows its database in the Data view. */
    selectedConnection = null;

    /* And the one that is neither: something the files view showed and no
     * editor here can hold. */
    selectedOther = null;

    /* Defaults, for the same reason: an event can arrive before Form_Open. */
    project = null;
    recent = [];
    muted = false;
    running = false;
    designing = false;

    /* The project panel, folded to its strip: the width the panel had while
     * open -- while folded the divider says the strip's, and coming back means
     * this number, which `Session` keeps -- and the strip's own buttons, built
     * from `sideViews()` and kept where a test can press one. */
    /* Whether `Form_Open` has dressed the View menu: before it, a page the
     * loader switches to has no menu to tell. */
    viewDressed = false;

    sideHidden  = false;
    sideWidth   = 0;
    sideButtons = [];

    /* The file the window is showing, which every helper reads and only `TabSet`
     * writes.  Null with nothing open, and that is not the same as no project. */
    activeFile = null;

    /* The MCP control port, when the IDE was started with `--control`, and
     * `null` otherwise.  It lives in this process on purpose: the tools are the
     * live designer's, not a watcher's -- see `ControlPort.js`. */
    controlPort = null;

    /* The Agent access window, while it is open: one per IDE, and what
     * `agentChanged` fills again after every call. */
    agentForm = null;

    /* The events *Write handler* is currently offering, in the order its entries
     * are in. A class field because `refresh()` fills it and `refresh()` runs on
     * the welcome page, where nothing has ever been selected. */
    handlerEvents = [];

    /* The bottom panel's terminal, and which page it is -- `null` and `-1` on a
     * build whose `Terminal` cannot run a child, since there is no second page
     * there at all. Declared here and not left to `buildTerminal`, so every
     * reader of them (`ConsoleBox_Switch`, `stopShell`) is answered either way. */
    Shell     = null;
    shellPage = -1;

    Form_Open() {
        /* A click on a task's desktop notification brings the IDE forward,
         * whichever page it was on. The handler is global because the
         * notification service is one per application. */
        Notification.OnActivate = (id, action) => this.Show();

        /* First, because this is the one moment a window's size is not a resize
         * somebody watches happen: `Form_Open` runs before the window is
         * presented, so what is restored here is what it is mapped at. */
        this.session.restoreWindow();

        /* The side bar's History page (the changes page is in the .form) and
         * the bottom panel's Data pages, before either list of views is
         * dressed: how many there are is this module's answer. */
        this.history.install();
        this.data.install();

        this.dressTabActions();
        this.dressViews();
        /* The Problems table's one action: a row with a repair offers it on a
         * secondary click. Built here, when the table is in the form's tree. */
        this.problems.installMenu();
        /* The project panel, folded again if that is how it was left.  The
         * same moment as the window's size, so the window is mapped with the
         * strip already there; the width it comes back to is the one written
         * down beside the fold.  `restoreWindow` above put the divider where
         * the file says, which folded is the strip's -- the width that matters
         * is this one. */
        this.dressSide();
        const side = this.session.side();
        if (side.hidden) this.foldSide(side.width);
        /* And the rest of the window's furniture, the same moment and for the
         * same reason: what the View menu had put away is put away before the
         * window is mapped. */
        const view = this.session.view();
        if (!view.console) this.foldConsole();
        if (!view.toolbar) ToolBar.Visible = false;
        this.buildTerminal();
        /* The menu last, entries before marks: the terminal page is one of the
         * console's, and an entry list is what a mark is on -- a check item is
         * born unticked and a radio unmarked. */
        this.dressViewEntries();
        this.dressViewMenu();
        this.viewDressed = true;
        this.renderTabs();          /* no pages yet: no strip either */
        this.setMode(false);        /* ...and so no editor nor designer either */
        this.loadRecent();
        this.runner.restore();      /* the tick the last session left on */
        /* Before the project opens, so the net is up for whatever the session
         * does -- including a project opened from the welcome page. */
        this.recovery.start();

        /*
         * One positional argument is the project, as it always was; `--control`
         * names the port the MCP control server listens on, and is not
         * mistaken for it (`ControlPort.commandLine` says how).
         */
        const { project: arg, control } = ControlPort.commandLine(Application.Arguments);

        if (arg) {
            /*
             * A `.btp` is what the desktop hands over -- `%f` in the menu
             * entry, which is how a double click opens the project. The file's
             * directory is the project; a directory stays what it always was.
             */
            const path = Path.Absolute(arg);
            if (File.IsDir(path) || !File.Exists(path)) this.openProject(path);
            else this.openProject(Path.Join(path, ".."));
        } else {
            /* The welcome page says the rest; the log keeps the version,
             * which is the one thing it says that a button cannot. */
            this.log(`Bintana ${Runtime.Version}\n`);
            Pages.Current = PAGE_WELCOME;
            this.refresh();
        }

        /* After the project, so the first `ide_state` already sees it. */
        if (control) this.startControl(control);
    }

    /*
     * The control port is an extra, not a reason for the IDE not to open: a
     * build without libsoup, or a port somebody else holds, says so in the log
     * and leaves the window working.
     */
    startControl(target) {
        this.stopControl();
        try {
            this.controlPort = new ControlPort(this);
            this.controlPort.start(target);
        } catch (e) {
            this.controlPort = null;
            this.log(`Control: ${e.message}\n`);
        }
        this.agentChanged();
    }

    /* The port closed: every connection dropped, every held call ended. */
    stopControl() {
        if (!this.controlPort) return;
        this.controlPort.stop();
        this.controlPort = null;
        this.log(Locale.Text("Control: stopped\n"));
        this.agentChanged();
    }

    /* A new token, the old one refused from now on (`ControlPort.renewToken`). */
    renewControlToken() {
        if (this.controlPort) this.controlPort.renewToken();
        else                  new ControlPort(this).renewToken();
        this.agentChanged();
    }

    /* Something about the port changed -- a call, a start, a stop: the Agent
     * access window, if it is open, says so. */
    agentChanged() {
        if (this.agentForm) this.agentForm.fill();
    }

    MnuAgent_Click() { AgentForm.open(this); }

    /* Every resize, and all it does is keep the two numbers: what is written
     * down, and when, is `Session`'s. */
    Form_Resize(width, height) { this.session.noteSize(width, height); }

    /*
     * The tab strip's action menu is declared in MainForm.form, on the notebook
     * itself, with `"strip": "End"` -- so the IDE's own window says what is in
     * its tab strip the same way it says everything else, and the IDE can open
     * and save that file without losing it.  Which is the whole premise.
     */
    /* The button opens what it carries: a click and a right click on it are the
     * same question. */
    TabActions_Click() { TabActions.PopupMenu(0, 0); }

    MnuTabClose_Click()   { this.closeActiveTab(); }
    MnuTabAll_Click()     { return this.closeAllTabs(); }
    MnuTabSaveAll_Click() { this.saveAllDirty(); }

    /* How often the dirty tabs are copied aside, which is the user's and not
     * ours: `Recovery` owns the question and the setting. */
    MnuRecovery_Click() { return this.recovery.ask(); }

    MnuTabOthers_Click() { return this.tabs.closeOthers(this.activeFile); }

    /* ------------------------------------------------------------- project */

    openProject(dir) {
        if (!File.IsDir(dir)) {
            Message.Error("No such directory:\n{0}", dir);
            return;
        }
        /* Absolute from here on: when running, the child starts with the
         * project directory as its cwd, and a relative path would stop
         * resolving from there. */
        dir = Path.Absolute(dir);
        if (!File.Exists(Path.Join(dir, "project.btp")) &&
            !File.Exists(Path.Join(dir, "project.json"))) {
            Message.Warning("{0} has no project.btp.\nIt can still be edited, but it will not be able to run.", Path.Name(dir));
        }

        /* Before the tabs go: what was open in the project being left is that
         * project's session, and `discardAll` is about to make it unanswerable. */
        this.session.saveTabs();
        if (dir !== this.project) PoForm.closeAll();

        this.project = dir;
        /* A filter is about the tree it was typed over, and not remembered. */
        this.projectTree.filter = "";
        TxtFilter.Text     = "";
        this.git.forget();      /* another project is another repository */
        this.tests.forget();    /* and its tests' results are not this one's */
        /* **Nor is the row the last tree had selected.** The new tree is built
         * without a `Select`, so a catalogue picked in examples/flood stayed
         * picked in examples/vector, which has none: the next double click in
         * the tree opened the translation editor on `po/es.po` and said it
         * could not be read, and the status bar offered it until then. */
        this.selectedCatalogue  = null;
        this.selectedImage      = null;
        this.selectedRecord     = null;
        this.selectedConnection = null;
        this.selectedOther      = null;
        /* **The project's own icons draw on its canvas.** The runtime adds the
         * IDE's `icons/` and its libraries' at start, and a designed form
         * naming an icon of its project's -- examples/vector's tools -- drew a
         * blank button. Assigned whole, so the last project's folder goes. */
        const icons = Path.Join(dir, "icons");
        Application.IconFolders = File.IsDir(icons) ? [icons] : [];
        /* And its reports read their pictures from it: a relative `File` in an
         * Image element was looked for in the IDE's folder, so examples/report's
         * logo was missing from the canvas and the report designer alike. */
        ReportDocument.Directory = dir;
        /* Without asking: every door that leads here asked first
         * (`leaveProject`), and asking here would be asking after `project`
         * had already moved. */
        this.tabs.discardAll();
        this.Text = Locale.Text("Bintana IDE -- {0}", Path.Name(dir));

        /* The workspace is what a project looks like; nothing takes the window
         * back to the welcome page, because nothing closes a project. */
        Pages.Current = PAGE_WORK;

        /* Asked once per project opened, before the tree is drawn: every row's
         * indicator and the branch in the bar read the same answer. */
        this.git.refresh();
        this.listFiles();
        this.rememberRecent(dir);
        this.log(Locale.Text("Project: {0}\n", dir));
        this.reportProject();

        /* Its breakpoints and watches first, so each tab that reopens below
         * finds its marks waiting -- and the last project's are forgotten here,
         * which they never used to be. */
        this.debugger_.load(this.session.debugOf(dir));

        /* What was open the last time this project was, reopened before anything
         * is offered: the recovered text below lands in these same tabs. */
        const back = this.session.restoreTabs(dir);
        if (back) this.log(Locale.Plural("Reopened {0} file\n", "Reopened {0} files\n", back));

        /*
         * **A project nobody has worked in here opens on its README**, which is
         * the file it was written to be read from. Only when the session gave
         * nothing back: a project one was in the middle of reopens what was
         * being worked on, and a welcome page in front of that would be the IDE
         * having an opinion about where somebody left off.
         */
        if (!back && File.Exists(Path.Join(dir, README))) this.openInTab(README);

        /* Last, and only here: whatever was left unsaved the last time this
         * project was open is offered once, with the tree and the tabs already
         * in place for the answer to land in. */
        this.recovery.offer(dir);

        /*
         * And what is wrong with it, once the window has something on screen.
         *
         * `schedule` waits until the window is visible and then starts
         * `bintana check --json` as a child (`CheckJob`). A child and not a
         * `Task`: a worker runs `rad.js` and not `forms.js`, so it has no
         * `Widget`, and the check asks `Widget` for every member and event.
         * The window keeps taking clicks while the child reads the project;
         * `CheckJob` drops an answer about a project that changed while it
         * ran.
         */
        this.checkJob.forget();
        this.checkJob.schedule();
    }

    /* --------------------------------------------------------- recent list
     *
     * The list is saved in Application.ConfigDirectory and read back at startup, so it
     * survives closing the IDE -- which is the whole point of having it.
     */

    loadRecent() {
        const saved = Settings.Get(RECENT_KEY, []);

        /* A project that is gone drops off the list silently: the menu offers
         * only what can be opened. */
        this.recent = (Array.isArray(saved) ? saved : [])
            .filter((dir) => typeof dir === "string" && File.IsDir(dir))
            .slice(0, RECENT_MAX);

        this.showRecent();
    }

    /* Most recent first, no duplicates: opening something already on the list
     * moves it to the top instead of repeating it. */
    rememberRecent(dir) {
        this.recent = [dir, ...this.recent.filter((d) => d !== dir)].slice(0, RECENT_MAX);
        this.showRecent();

        /* Failing to write the list down cannot stop the project from opening:
         * what is lost is the memory, not the work. */
        if (!Settings.Set(RECENT_KEY, this.recent)) {
            this.log(Locale.Text("Could not save the recent list.\n"));
        }
    }

    /*
     * *Form -> Write handler*: every event the selected control raises, asked of
     * the control itself (`EventNames()`).  The head of that list is what a
     * double click writes; the rest were reachable only by typing the method name
     * by hand and hoping it was spelled the way the runtime dispatches.
     *
     * One already written is **marked and jumped to** rather than written twice,
     * which is what `openHandler` was already doing -- this only says so before
     * the click instead of after it.
     */
    showHandlers(picked) {
        const control = picked ? this.designer.selected : null;
        const events  = control ? this.designer.eventsOf(control) : [];

        /*
         * **One read of the `.js` and one pass over it for every event.** This
         * runs from `refresh()`, which runs on every keystroke, and asking
         * `hasHandler` per event read the file and compiled a fresh regex each
         * time. What makes the answer right is that `handlersIn` asks the
         * parser now: `\bBtnOk_Click\s*\(` found a *call* and marked an
         * unwritten handler as written.
         */
        const written = control
            ? FormFiles.handlersIn(this.formFiles.siblingSource(), control.Name)
            : [];

        this.MnuHandler.Items = events.length
            ? events.map((e) => (written.includes(e)
                                     ? `${HANDLER_WRITTEN}${e}` : `${HANDLER_NEW}${e}`))
            : [Locale.Text("(select a control)")];
        this.MnuHandler.Enabled = events.length > 0;

        /* What the indices mean, kept beside them: the labels carry a mark, so
         * the entry chosen is not the event's name. */
        this.handlerEvents = events;
    }

    showRecent() {
        const empty = this.recent.length === 0;

        /* The project's name and, dimmer, the folder it lives in: two projects
         * can share a name, and the name alone is not enough to choose. */
        const entries = this.recent.map((d) => `${Path.Name(d)}  —  ${Path.Parent(d)}`);

        this.MnuRecent.Items   = empty ? [Locale.Text("(none yet)")] : entries;
        this.MnuRecent.Enabled = !empty;

        /* The same list, on the welcome page.  One place decides what is in it,
         * so the menu and the page cannot disagree about what was opened last --
         * and the page is where it is worth having, since the menu is two clicks
         * away from a window that has nothing else to offer. */
        WelcomeRecent.Items = empty ? [Locale.Text("(none yet)")] : entries;
        LblWelcomeRecent.Visible = !empty;
        WelcomeRecent.Visible    = !empty;
        WelcomeRecent.Enabled    = !empty;

        /* **With nothing to go back to, the door to suggest is the other one.**
         * A first run is a new project, and a welcome page whose blue button is
         * *Open* asks it to find one first -- leaving the only useful action as
         * the second, grey one.  Once there are recents, opening is what most
         * visits are. */
        BtnWelcomeOpen.Style = empty ? "" : "suggested-action";
        BtnWelcomeNew.Style  = empty ? "suggested-action" : "";

        /* An installation with no examples beside it offers no door to them. */
        const examples = ExampleForm.folder() !== "";
        BtnWelcomeExample.Visible = examples;
        this.MnuOpenExample.Visible    = examples;
    }

    /*
     * The button at the end of the tab strip, which is the only way to reach
     * *Close others* and *Save all*.
     *
     * Its icon is chosen here and not written into the `.form`, because a `.form`
     * can only name one and a name the desktop lacks is dropped in silence: this
     * button came out blank on a machine whose theme is elementary-xfce, which
     * ships `view-more-symbolic` as a file GTK renders to nothing. And if none of
     * them resolve it gets a glyph instead, because a button with neither icon
     * nor text is a blank square nobody can find -- which is the state this was
     * in twice.
     */
    dressTabActions() {
        /* The options button over the project tree wears the same icon. */
        BtnFtOptions.Icon = TAB_ACTION_ICON.find((n) => Application.HasIcon(n)) || "";
        if (!BtnFtOptions.Icon) BtnFtOptions.Text = "\u22ef";

        TabActions.Icon = TAB_ACTION_ICON.find((n) => Application.HasIcon(n)) || "";
        if (!TabActions.Icon) TabActions.Text = "⋯";   /* ⋯ */
    }

    /* ------------------------------------------------------- the file listing
     *
     * What the project holds is `Classes`'s and how the tree shows it is
     * `ProjectTree`'s.  Reading the project again and rebuilding the tree is one
     * gesture, and this is it: everything that changes a file on disk ends here.
     */
    listFiles() {
        this.classes.rescan();
        /* A control renamed, a form created or deleted: what the completion
         * would propose is a different answer now. */
        this.completion.forget();
        this.projectTree.build();

        /* What the project's databases hold is read from the same scan: a
         * `.conn` or a `Connection` part that changed is a schema that
         * changed. */
        if (this.data) this.data.refresh();

        /*
         * And what git says about each row, put on after the rows exist.
         *
         * Here rather than inside the tree, because the tree's job is to say
         * what the project holds and git's is to say what has changed about it:
         * two questions, and only one of them costs a child process. It is a
         * no-op without git or outside a repository.
         */
        this.git.markTree();

        /* What the palette offers changes with the project, so it is set from
         * the same scan that lists its files -- for every form open, since each
         * has a designer of its own and any of them may be switched to. */
        for (const st of this.openTabs.values())
            if (st.designer) st.designer.setComponents(this.components);

        this.refresh();
    }

    /* What the last listing found.  The window is what the rest of the IDE and
     * `tests/ide` ask, and `Classes` is what answers. */
    get files()        { return this.classes.files; }
    get components()   { return this.classes.components; }
    get startupClass() { return this.classes.startupClass; }
    get byKey()        { return this.projectTree.byKey; }

    /* The record shapes the project declares, and the fields of one.  The
     * property grid offers `Record` and `DataField` from here, and
     * `tests/ide` drives it by name. */
    records()          { return this.binding.records(); }
    fieldsOf(name)    { return this.binding.fieldsOf(name); }

    treeIcon(kind)  { return this.projectTree.icon(kind); }

    /* --- the project's classes ----------------------------------------------
     *
     * All of it is `Classes`: what the project has, and what each class is
     * called once a namespace is in play.  These read as the window's own and
     * `tests/ide` drives them by name, which is why they stay in sight here.
     */
    qualifiedName(file) { return this.classes.qualifiedName(file); }
    classNames()        { return this.classes.names(); }
    classExists(name)   { return this.classes.exists(name); }
    formOfClass(name)   { return this.classes.formOfClass(name); }
    componentsInProject() { return this.classes.componentsInProject(); }

    /* A form is two files that travel together; everything else travels alone. */
    pairOf(file)     { return this.classes.pairOf(file); }
    isFormPair(file) { return this.classes.isFormPair(file); }
    formOf(file)     { return this.classes.formOf(file); }

    /* What a new class would be called, and whether it should join a namespace
     * named after its folder. */
    suggestFormName(stem)      { return this.classes.suggestName(stem); }
    namespaceDefault(folder)   { return this.classes.namespaceDefault(folder); }
    namespaceOption(suggested) { return this.classes.namespaceOption(suggested); }
    /* The namespace the classes in a folder are in, read from their code -- never
     * from the folder's name. See the note above `namespaceHere`. */
    namespaceHere(folder)      { return this.classes.namespaceHere(folder); }

    /*
     * The folder chooser only lets one pick a folder that already exists, so the
     * directory had to be created outside the IDE.  Now it asks for the name and
     * the base folder, and the IDE creates the folder.
     *
     * **The base is never `Application.Directory`**: with no project open that
     * is the IDE's own folder, which under a package is the place it was
     * installed -- a project written into it is one the user cannot create, or
     * cannot find again.  With no project open the answer is the last folder a
     * project was created in, and home the first time.
     */
    newProject() {
        this.leaveProject(() => NewProjectForm.ask(this.projectsBase(), (info) => {
            Settings.Set(NEW_BASE_KEY, info.base);
            this.startProject(Path.Join(info.base, info.name), info.description,
                              info.console, info.id);
        }));
    }

    /*
     * **Where projects go when nothing says otherwise: `~/Bintana`, not home
     * itself.** Home was the answer, and every example opened was copied loose
     * into it -- `~/notes`, `~/todo`, `~/files` -- beside the person's own
     * folders, and `~/notes` is `~/Notes`, the folder that very example keeps
     * its notes in, on a desktop that does not tell case apart. A folder of
     * its own keeps the copies and the first projects together and out of the
     * way. It is made the first time it is used (`readyBase`), never just for
     * being offered.
     */
    static defaultProjectsBase() {
        return Path.Join(Environment.HomeDirectory, "Bintana");
    }

    /* Whether `base` can take a project: a folder that exists, or the default
     * one, made now. Any other missing folder is refused -- a mistyped path is
     * not a place to create. */
    static readyBase(base) {
        if (File.IsDir(base)) return true;
        if (base !== MainForm.defaultProjectsBase() || File.Exists(base)) return false;
        Directory.Make(base);
        return File.IsDir(base);
    }

    /* Where a new project goes: beside the open one, or the last folder one
     * was created in, or `~/Bintana`. `avoid` is a folder that must not be the
     * answer -- the examples', which a project opened from there would
     * otherwise make the place its copies are written into. */
    projectsBase(avoid) {
        let base = this.project ? Path.Parent(this.project) : "";
        if (base && avoid && Path.Within(Path.Absolute(base), avoid)) base = "";
        if (!base) {
            const saved = Settings.Get(NEW_BASE_KEY, "");
            base = typeof saved === "string" && saved && File.IsDir(saved) &&
                   !(avoid && Path.Within(Path.Absolute(saved), avoid))
                 ? saved : MainForm.defaultProjectsBase();
        }
        return base;
    }

    /*
     * An example, copied and opened: `ExampleForm` says why it is a copy.
     * The copy is written where New project would write, and is a recent
     * project like any other from then on.
     */
    openExample() {
        const folder = ExampleForm.folder();
        if (!folder) return null;

        let dlg = null;
        this.leaveProject(() => {
            dlg = ExampleForm.ask(folder, this.projectsBase(folder), (dir) => {
                this.openProject(dir);
                /* **Its first form on screen**, as a new project's is: an
                 * example opened on *Nothing open* asked the person to know
                 * which of its files is the one to look at. */
                let manifest = {};
                try { manifest = File.LoadJson(Path.Join(dir, "project.btp")) || {}; }
                catch (e) { manifest = {}; }
                const startup = typeof manifest.startup === "string" ? manifest.startup : "";
                const form = startup ? this.classes.formOfClass(startup) : null;
                const first = form || MainForm.mainFile(dir, manifest, this.classes.files);
                if (first) this.openInTab(first);
            });
            this.exampleDialog = dlg;
        });
        return dlg;
    }

    /*
     * **The file a console project starts in**: the source that declares its
     * `main` function, else its first source; "" when it has neither. A project
     * with `main` has no form to put on screen, and examples/ledger opened on
     * *Nothing open* with its one file behind a collapsed tree. **A manifest
     * with no `sources` loads every `.js` it has** -- examples/webhook, http,
     * serve and session -- so those are the sources then; `files` is the
     * project's scan.
     */
    static mainFile(dir, manifest, files = []) {
        const main = typeof manifest.main === "string" ? manifest.main : "";
        const sources = Array.isArray(manifest.sources)
            ? manifest.sources.filter((s) => typeof s === "string")
            : files.filter((f) => Path.IsExtension(f, "js")).sort();
        if (!main || !sources.length) return "";
        const declares = (s) => {
            try { return File.Load(Path.Join(dir, s)).includes(`function ${main}(`); }
            catch (e) { return false; }
        };
        return sources.find(declares) || sources[0];
    }

    /*
     * Every door out of the open project, asked once and before anything moves:
     * Open, a recent project (menu or welcome page), New and Clone. It used to
     * be nobody's -- `openProject` closed every tab with *force*, so opening
     * another project dropped unsaved work in this one without a word. Asked at
     * the door and not inside `openProject`, because by then the new project is
     * being written (`createProject` sets `project` to write its first form)
     * and a "no" would have nowhere to go back to.
     */
    leaveProject(then) {
        /* Leaving is an answer as well: whatever is still dirty once the
         * question is settled was chosen to be discarded, and a snapshot of it
         * would offer that work back the next time this project opens. Here and
         * not in `openProject`, because a new project has already moved
         * `project` by the time it gets there. */
        const go = () => { this.recovery.forget(); then(); };

        /* The translation editor's windows are this project's too. */
        const cats = PoForm.unsavedFiles;
        if (cats.length) {
            const dirty = [...this.dirtyNames(), ...cats];
            return ConfirmForm.ask(Locale.Text("Leave the project"),
                Locale.Plural("{1} has unsaved changes.",
                              "{0} files have unsaved changes:\n{1}",
                              dirty.length, dirty.join(", ")),
                Locale.Text("Discard and continue"), go,
                { Text: Locale.Text("Save all and continue"),
                  Run:  () => {
                      const tabs = this.saveAllDirty();
                      PoForm.saveUnsaved(() => { if (tabs) go(); });
                  } });
        }
        return this.tabs.whenSettled([...this.tabOrder],
                                     Locale.Text("Leave the project"),
                                     Locale.Text("Discard and continue"),
                                     Locale.Text("Save all and continue"), go);
    }

    startProject(path, description, console, id) {
        if (File.Exists(path) && !File.IsDir(path)) {
            Message.Error("{0} already exists and is not a folder.", Path.Name(path));
            return false;
        }

        Directory.Make(path);
        return this.createProject(path, description, console, id);
    }

    createProject(dir, description, console, id) {
        if (File.Exists(Path.Join(dir, "project.btp")) ||
            File.Exists(Path.Join(dir, "project.json"))) {
            Message.Error("{0} is already a project.", Path.Name(dir));
            return false;
        }

        /* Through the record, so a new manifest is one the runtime would open --
         * and with no description the key is simply not written, since a field
         * left at what it starts from is not a decision worth recording. */
        /*
         * **It starts in `forms/`**, the shape a project would be tidied into
         * later anyway -- and starting there is what keeps it from being a
         * special case that only new files follow. The class is still `Form1`:
         * the runtime finds a form by name wherever the file is, and a folder is
         * a namespace only where somebody asked for one.
         */
        if (console) return this.createConsoleProject(dir, description, id);

        const first = inFolder(FORM_DIR, "Form1");

        /* Never without an id: the runtime does not start a project that has
         * none. A caller that brings none gets the proposal the dialog makes. */
        id = id || NewProjectForm.suggestId(Path.Name(dir));
        /* **And a version**, `NEW_VERSION`: the metainfo's first release says
         * 0.1.0 already, and a project that said nothing named its installer
         * `…-0.0-…` and its About box nothing at all. */
        const config = new ProjectFile({
            Name:        Path.Name(dir),
            Id:          id,
            Version:     NEW_VERSION,
            Startup:     "Form1",
            Sources:     [`${first}.js`],
            Uses:        NEW_FORM_USES,
            Description: description || "",
        });

        File.SaveJson(Path.Join(dir, "project.btp"), config);

        /* The metainfo from the start: it is part of what the project *is*,
         * and creating it later is a step nobody remembers. */
        Metainfo.create(dir, config);

        /* A project starts with a stylesheet, empty but for what it is for.
         * The runtime finds app.css by name, so an existing project gets one by
         * dropping the file in -- but a new one should not have to be told that
         * the file may exist: how an application looks is a decision it makes
         * once, in one place, and the place has to be there to be found. */
        File.Save(Path.Join(dir, "app.css"), APP_CSS);

        /* writeForm writes inside this.project, so it has to point there
         * before the project is formally opened -- and it decides whether a
         * class name is free by what the project has, which is the new
         * directory and not the one still open. */
        this.project = Path.Absolute(dir);
        this.classes.rescan();
        if (!this.writeForm(first)) return false;

        this.openProject(dir);
        this.openInTab(`${first}.form`);
        return true;
    }

    /*
     * A project with no window: `main`, one source, and nothing else.
     *
     * No form, and **no app.css** -- how an application looks is a decision a
     * program with nothing on screen does not have to make. The file sits at
     * the root rather than in a folder: `forms/` is where a form goes because a
     * project grows several, and a `main` is one function in one place.
     *
     * **And no `uses`, where a form project gets `NEW_FORM_USES`.** A `main`
     * project never initialises GTK, so it cannot make a widget at all, and
     * every class in `lib/dialog` is a `Form`. A manifest naming it would be
     * describing a window to a program that has no display.
     */
    createConsoleProject(dir, description, id) {
        id = id || NewProjectForm.suggestId(Path.Name(dir));
        const config = new ProjectFile({
            Name:        Path.Name(dir),
            Id:          id,
            Version:     NEW_VERSION,
            Main:        "Main",
            Sources:     ["Main.js"],
            Description: description || "",
        });

        File.SaveJson(Path.Join(dir, "project.btp"), config);
        Metainfo.create(dir, config);
        File.Save(Path.Join(dir, "Main.js"), MAIN_JS);

        this.project = Path.Absolute(dir);
        this.classes.rescan();

        this.openProject(dir);
        this.openInTab("Main.js");
        return true;
    }












    /* --------------------------------------------------------- project.btp */

    /*
     * The manifest is `Manifest`, and every write to it goes through its one
     * funnel.  What stays here is the surface other things reach for: `tests/ide`
     * drives these by name, and the callers below read better saying what they
     * mean than saying `this.manifest` twice a line.
     */
    withConfig(mutate)  { return this.manifest.update(mutate); }
    registerSource(f)   { this.manifest.registerSource(f); }
    renameSource(a, b)  { this.manifest.renameSource(a, b); }
    dropSource(f)       { this.manifest.dropSource(f); }
    renameEntry(a, b)   { return this.manifest.renameEntry(a, b); }
    warnMissingStartup() { this.manifest.warnMissingStartup(); }
    reportProject()     { this.manifest.report(); }
    editProject()       { this.manifest.editSettings(); }
    editLaunch()        { this.launch.edit(); }

    /*
     * Installing the open project as a user application: a menu entry the user
     * owns, under their own data directory, with no root and no package.
     *
     * `Apps` owns the entry and the runtime owns the format; what this does
     * is hand the dialog the manifest it starts on -- a project whose
     * `project.btp` declares a name has it filled in already -- and keep the
     * dialog so `tests/ide` can drive it, the way `editSettings` keeps the
     * project editor.
     *
     * A project.btp that cannot be read is not a reason to refuse: the dialog
     * is where a name is typed, and the entry does not need the manifest at all.
     * It starts empty instead of quoting a file that is broken.
     */
    installAsApp() {
        if (!this.project) {
            Toast.New("Open a project first.").Show(this);
            return;
        }
        this.appEditor = AppForm.edit(this.project, this.manifest.read() || {},
                                      (what) => {
                                          this.refresh();
                                          if (what === "install")
                                              Toast.New("Installed").Show(this);
                                          else if (what === "remove")
                                              Toast.New("Removed").Show(this);
                                      });
    }

    /* Kept while it is open, for the same reason the app editor is: it is what
     * lets a test drive the dialog. */
    editMetainfo() {
        this.metainfoEditor = MetainfoForm.open(this);
    }

    /*
     * The other half of the same door: the entries the IDE installed, with the
     * ones whose project is open nowhere -- which is what left them lost. The
     * list is `Apps.List`, the removal `Apps.Uninstall`, and the dialog asks
     * first; nothing here repeats either.
     */
    installedApps() {
        this.appsBrowser = AppsForm.open(() => this.refresh());
    }

    /* --- creating, renaming and deleting ------------------------------------
     *
     * All of it is `FormFiles`, which knows that a form is two files: what stays
     * here is the surface, since a menu item and `tests/ide` both ask the window.
     */
    newForm()      { this.formFiles.newForm(); }
    newComponent() { this.formFiles.newComponent(); }
    newModule()    { this.formFiles.newModule(); }
    tidyProject()  { this.formFiles.tidyProject(); }
    tidyPlan()     { return this.formFiles.tidyPlan(); }
    tidy(plan)     { return this.formFiles.tidy(plan); }
    createModule(name, useNs) { return this.formFiles.createModule(name, useNs); }
    writeForm(where, kind, useNs) { return this.formFiles.writeForm(where, kind, useNs); }
    createForm(name, kind, useNs) { return this.formFiles.createForm(name, kind, useNs); }

    renameSelectedFile()          { this.formFiles.renameSelectedFile(); }
    renameForm(oldClass, target)  { return this.formFiles.renameForm(oldClass, target); }
    renameFile(oldFile, target)   { return this.formFiles.renameFile(oldFile, target); }
    deleteSelectedFile()          { this.formFiles.deleteSelectedFile(); }
    deleteFiles(targets)          { return this.formFiles.deleteFiles(targets); }

    /* Renaming a control carries its handlers along, and double clicking one
     * writes the handler that is not there yet: both edit the class's source,
     * which is why the designer asks the window for them. */
    renameHandlers(formPath, oldName, newName, events, names) {
        return this.formFiles.renameHandlers(formPath, oldName, newName, events, names);
    }
    openHandler(controlName, eventName) {
        return this.formFiles.openHandler(controlName, eventName);
    }


    /* --- tabs ----------------------------------------------------------------
     *
     * The open files are `TabSet`'s: a page per file, each owning its own editor
     * or its own canvas.  What stays here is the surface the rest of the IDE and
     * `tests/ide` reach for by name, and the notebook's own event -- a control's
     * events are looked up on the form, so `Tabs_Switch` cannot live anywhere
     * else.
     */
    get openTabs() { return this.tabs.openTabs; }
    get tabOrder() { return this.tabs.tabOrder; }

    openInTab(name)      { return this.tabs.open(name); }
    switchToTab(name)    { this.tabs.switchTo(name); }
    closeActiveTab()     { this.tabs.closeActive(); }
    closeAllTabs()       { return this.tabs.closeAll(); }
    closeTabByName(n, f) { this.tabs.closeByName(n, f); }
    renameTab(from, to)  { this.tabs.rename(from, to); }
    cycleTab(direction)  { this.tabs.cycle(direction); }
    renderTabs()         { this.tabs.render(); }
    setMode(designing)   { this.tabs.setMode(designing); }
    save()               { return this.tabs.save(); }
    saveAllDirty()       { return this.tabs.saveAllDirty(); }
    liveDirty(state)     { return this.tabs.liveDirty(state); }

    /* Whether the *active* tab has unsaved changes; `hasDirtyTabs` asks about
     * every one of them, which is what Save all reads. */
    isDirty()      { return this.tabs.isDirty(); }
    hasDirtyTabs() { return this.tabs.hasDirty(); }
    dirtyNames()   { return this.tabs.dirtyNames(); }

    /*
     * --- quitting with unsaved work ---------------------------------------
     *
     * `Form_Close` is *asked*, and returning true keeps the window open: the X,
     * Quit and Ctrl+Q all end up here, so there is one place that decides and no
     * way out of the IDE that skips it.
     *
     * Answering is what the dialog does, and it cannot answer from here --
     * nothing in this runtime blocks -- so the shape is: veto now, and quit from
     * the answer.  `Application.Quit` and not `Close()` on the way out, because
     * quitting the main loop asks nobody: a second trip through this handler
     * would be a second dialog for a question already answered.
     *
     * And neither door calls `Application.Quit` bare, because there is something
     * owed on the way out -- the terminal tab's shell is a child of this
     * process, and the desk is worth having back next time. `leaving()` is that
     * list, and both doors pass through it.
     */
    Form_Close() {
        const asked = this.confirmQuit();
        /* Nothing to ask, so it really closes -- and it closes by *returning*,
         * which is the one way out that never reaches `quit()`. Whatever is
         * owed on the way is owed here too, and `leaving()` is the one list of
         * it; the X button being the commonest way out of any window is what
         * makes this the door to get right. */
        if (!asked) this.leaving();
        return asked;
    }

    /*
     * Everything owed before the window goes.
     *
     * The shell is a child of this process and the desk is worth having back:
     * neither of them is about *why* the window is closing, which is what makes
     * this a list rather than a step in one of the two ways out.
     */
    leaving() {
        this.stopShell();
        /* A preview, a test run and the project check are children of this
         * process, and nobody is left to stop them once the IDE is gone. */
        this.runner.stopPreview();
        this.tests.stop();
        this.checkJob.stop();
        this.session.save();
        /* Nothing unsaved is an answer too. The snapshot used to go only in
         * `quit()` or on a tick that found nothing dirty, so saving and closing
         * with the X inside thirty seconds left the last snapshot behind -- and
         * the next open offered to "recover" text older than what was saved.
         * With dirty tabs the only way here is `quit()`, which forgets anyway. */
        if (!this.hasDirtyTabs()) this.recovery.forget();
    }

    /* ...and the way out that has an answer behind it: the dialog said quit, so
     * the main loop ends here rather than by letting a window close. */
    quit() {
        this.leaving();
        /* The question has been asked and answered by the time anything reaches
         * here -- `confirmQuit` is the only way past a dirty tab -- so keeping
         * the snapshot would be offering to undo a decision the user made. */
        this.recovery.forget();
        Application.Quit(0);
    }

    /*
     * Whether quitting has to wait for an answer.  What comes back is the
     * question that was put up, or null when there was nothing to ask -- truthy
     * either way, which is what both callers read, and a handle on the dialog
     * for whoever is driving the IDE rather than using it.
     */
    confirmQuit() {
        /* The tabs, and the catalogues open in the translation editor: a window
         * of its own, which `Application.Quit` would close without asking. */
        const dirty = [...this.dirtyNames(), ...PoForm.unsavedFiles];
        if (!dirty.length) return null;

        const list = dirty.join(", ");
        return ConfirmForm.ask(
            Locale.Text("Quit"),
            Locale.Plural("{1} has unsaved changes.",
                          "{0} files have unsaved changes:\n{1}",
                          dirty.length, list),
            Locale.Text("Quit without saving"),
            () => this.quit(),
            { Text: Locale.Text("Save all and quit"),
              Run:  () => {
                  /* Both halves are tried before deciding, so a tab that
                   * refused does not leave a catalogue unsaved as well. */
                  const tabs = this.saveAllDirty();
                  PoForm.saveUnsaved(() => { if (tabs) this.quit(); });
              } });
    }

    /* **The page at the index and not `tabOrder[index]`**: a drag can move a tab
     * without the IDE asking, and the notebook is where the answer is the moment
     * it has moved. `reordered` keeps the list in step; this reads the truth. */
    Tabs_Switch(index) {
        const name = this.tabs.nameAt(index);
        if (name) this.tabs.switchTo(name);
    }

    /* The strip's order changed -- a tab dragged along it, or `Reorder` from
     * code.  Both arrive here, through the runtime's `Reordered`. */
    Tabs_Reordered(page, index) {
        this.tabs.reordered();
    }

    /* Opening a file *by name*, which is what the tree's own selection does:
     * the row is marked and the tab follows. */
    openNamed(name) {
        if (!FileTree.Exists(name)) return;
        this.muted = true;
        FileTree.Key = name;
        this.muted = false;
        this.openInTab(name);
    }


    /* -------------------------------------------------------------- correr */

    /* Running the project, and what its output names, are `Runner`'s.  `log`
     * stays here: it is what the whole IDE writes with. */
    run() { this.runner.start(); }

    /*
     * The output pane is a log view and not a console: `Append` writes at the
     * end and scrolls there whatever the cursor was doing, which is what a log
     * pane wants, and `ReadOnly` stops only the user's keyboard.
     *
     * No CRLF translation any more. A terminal is a grid of lines and wanted
     * one; a text buffer takes `\n` as the newline it is.
     *
     * **The pane has a ceiling.** A `Console.WriteLine` in a loop would otherwise grow the
     * buffer for as long as the child runs -- and every click reads the whole
     * text back to find the token under it. Past `LOG_MAX` the oldest half goes
     * in one cut, not a line at a time: replacing the buffer is O(n), and
     * trimming per append would make a runaway child quadratic. The running
     * length is kept here so the check does not read the buffer it guards.
     */
    /*
     * **A finished task answers where the person is.** `notify` is for a task
     * that ended: a Toast in the active window when the IDE has one, a desktop
     * notification when it does not -- another application in front, or the
     * window minimized. `alert` is the same for a failure whose Message or
     * Problems row is already the answer: it adds only the notification, so an
     * error being looked at is not said twice.
     *
     * `BINTANA_TEST` is the suite's: there the Toast is always the answer, and
     * a test that wants the notification path replaces `Notification.Send`.
     */
    notify(text, options) {
        const form = this.activeForm();
        if (form || !this.notificationsAllowed()) {
            Toast.New(text).Show(form || this);
            return;
        }
        this.sendNotification(text, options);
    }

    alert(text, options) {
        if (this.activeForm() || !this.notificationsAllowed()) return;
        this.sendNotification(text, options);
    }

    /* The IDE window the person is in, or null. `Application.ActiveForm()` is
     * the last one focused, and stays so while another application is in front
     * (tests/windowing): asked alone, the IDE never sent a notification at all.
     * Being in front is that form's `Focused`. */
    activeForm() {
        const form = Application.ActiveForm();
        return form && form.Focused ? form : null;
    }
    notificationsAllowed() { return Environment.Get("BINTANA_TEST") === null; }

    sendNotification(text, options) {
        const wanted = options || {};
        const opts   = { Urgency: wanted.Urgency || "Normal" };
        if (this.Icon && Application.HasIcon(this.Icon))
            opts.Icon = this.Icon;

        try {
            /* The name the window wears: its form's `Text` is the msgid
             * "Bintana IDE", and `Application.Name` alone was never looked up,
             * so a Spanish desktop got "Bintana IDE" over a window that said
             * "IDE de Bintana" -- the same mismatch `Message` had. */
            Notification.Send(Locale.Text(Application.Name), text, opts);
        } catch (e) {
            /* No notification service, or no id to send under: the Toast is
             * the only place left, and the Output has the result either way. */
            Toast.New(text).Show(this);
        }
    }

    log(text) {
        LogView.Append(text);
        this.logged = (this.logged || 0) + text.length;

        if (this.logged <= LOG_MAX) return;

        const keep = Math.floor(LOG_MAX / 2);
        const held = LogView.Text;

        LogView.Text = held.slice(held.length - keep);
        this.logged = keep;
    }

    /* Emptying it is a reset of the count too, or the first append after would
     * trim a buffer that is already gone. */
    clearLog() {
        LogView.Clear();
        this.logged = 0;
    }


    /* ------------------------------------------------------------ terminal
     *
     * The bottom panel's second page, and the only place a real `Terminal` is
     * left in the IDE: the output pane above it is a log view, because showing
     * what a child printed needs no pty.  This one does -- it is the platform's
     * actual terminal, for git, a service, a file to move -- and it is why
     * `Terminal` was not removed when the console stopped being one.
     *
     * `Shell` and not `Terminal` for the control's name, because `Terminal` is
     * the class: a field of that name in this file would read as the class in
     * every line that mentioned it.  What the *user* sees is the tab, and the
     * tab says Terminal.
     */

    /* The page exists only where a child can be run in it, which is what
     * `Widget.Available` answers: a build without a terminal backend gets a
     * bottom panel of one page, and no tab promising something that would
     * refuse.
     *
     * Asked of the *class* and not of a control, because there is no control
     * yet -- which is the whole reason `Widget.Available(type)` exists beside
     * the `Available` an instance publishes. Building one to ask would be
     * building the thing the answer says not to build. */
    buildTerminal() {
        if (!Widget.Available("Terminal")) return;

        this.Shell = new Terminal();
        this.Shell.Name = "Shell";

        /* A tab label is a widget and not a string -- `Notebook.Append` takes
         * one or none, which is what lets the IDE colour its own tab strip --
         * so the page arrives nameless and is named next, the way `Palette`
         * builds its groups. */
        const tab = new Label();
        tab.Text = Locale.Text("Terminal");

        this.shellPage = ConsoleBox.Append(this.Shell);
        ConsoleBox.SetTabLabel(this.shellPage, tab);
    }

    /*
     * The shell starts when the page is first *looked at*, not when the IDE
     * opens: a terminal nobody has turned to is a child process nobody asked
     * for, and an IDE that starts one at launch has started one in whatever
     * directory it was launched from.
     *
     * In the project's directory, which is the whole point of it being here --
     * and in the user's own home when there is no project open, because a
     * shell has to start somewhere and the directory the IDE was launched from
     * is nobody's choice.
     */
    ConsoleBox_Switch(index) {
        /* A tab clicked is the bottom panel moving without the menu: its mark
         * follows, before the shell's own business below.  Not before
         * `Form_Open` has dressed the views: the menu it speaks about is not
         * there yet. */
        if (this.viewDressed) {
            this.dressViewMenu();
            this.MnuViewBottom.Value = index;
        }

        if (!this.Shell || index !== this.shellPage) return;
        if (this.Shell.Running) return;

        /* `SHELL` is the Unix answer and `COMSPEC` the Windows one; a build
         * with neither falls back to the path this file has always used. */
        const shell = Environment.Get("SHELL") || Environment.Get("COMSPEC") ||
                      "/bin/sh";
        this.Shell.Run([shell], this.project || Environment.Get("HOME") ||
                                     Environment.Get("USERPROFILE") || "/");
    }

    /* A shell that ended says so where it ended, and the next look at the tab
     * starts another: an empty black pane is not an answer. */
    Shell_Exit(code) {
        this.Shell.Feed(`\r\n[${Locale.Text("the shell ended")}: ${code}]\r\n`);
    }

    /*
     * Asks the child to end on the way out, and on the way back to the page so
     * a dead shell is replaced: SIGTERM to the process group on Linux, the
     * console's interrupt on Windows.
     *
     * **It is not what ends an interactive shell**, and that is worth knowing
     * rather than assuming: bash ignores SIGTERM when it is interactive, and a
     * command prompt ignores Ctrl+C at its own prompt, so `Running` is still
     * true after this. What ends it is the pty or ConPTY being closed -- the
     * kernel hangs up the foreground process group, and ConPTY terminates its
     * attached client -- which is what closing a terminal window has always
     * meant. Measured: no shell is left behind after the IDE quits.
     *
     * So this is for everything that *does* honour an interrupt, and for
     * saying out loud that the child is ours. It deliberately does not follow
     * with a `Kill()`: what is in the terminal may be a build or an editor, and
     * SIGKILL is not the IDE's to send on somebody's behalf.
     */
    stopShell() {
        if (this.Shell && this.Shell.Running) this.Shell.Stop();
    }


    /* ---------------------------------------------------------------- vista */

    /* One single place decides what is enabled and what the status bar says, so
     * no handler can leave the UI in an inconsistent state. */
    refresh() {
        const dirty   = this.isDirty();
        const open    = this.project !== null;
        const design  = this.designing;
        const picked  = design && this.designer.selected !== null;


        /* A disabled item loses its accelerator too, so this is all it takes for
         * Ctrl+S not to fire when there is nothing to save. */
        this.ActSave.Enabled   = dirty;
        this.ActSaveAll.Enabled = this.hasDirtyTabs();
        this.ActReload.Enabled = open;
        this.ActRun.Enabled    = open && !this.running;
        this.MnuProfile.Enabled = open && !this.running;
        this.ActCheck.Enabled  = open;
        /* A command: the toolbar's Stop, the Run menu's and the debug bar's
         * follow this one assignment -- and a test run is a child like the
         * others, even though it is not a program run. */
        this.ActStop.Enabled   = this.running || this.tests.running;
        this.ActNewForm.Enabled = open;
        /* A view is not a file: renaming or deleting the git tab would be two
         * commands about a path that does not exist. */
        this.MnuRename.Enabled  = this.activeFile !== null &&
                                  !this.tabs.isSynthetic(this.activeFile);
        this.MnuDelete.Enabled  = this.MnuRename.Enabled;
        this.MnuCloseTab.Enabled = this.activeFile !== null;
        this.MnuAdd.Enabled    = design;
        this.showHandlers(picked);
        /* The same list the menu above is offering, drawn: it answers "nothing
         * changed" without reading anything, which is what lets it hang off a
         * call that also runs on every pixel of a form resize.  Only a form
         * tab has an events page, so only then is there an `ide.events`. */
        if (this.events) this.events.fill();
        /*
         * `ActDelCtl`, `ActRaise` and `ActLower` are **not** set here any more:
         * they are commands, and `Designer.refresh` owns whether a command that
         * acts on a selection is available. This block used to compute the same
         * thing with a different expression, in a different file.
         */

        /* Aligning needs something to align against: at least two. */
        const many = design && this.designer.selection.length > 1;
        for (const item of [this.ActAlignLeft, this.ActAlignRight,
                            this.ActAlignTop, this.ActAlignBottom,
                            this.ActSameWidth, this.ActSameHeight]) {
            item.Enabled = many;
        }

        /* A centre makes sense with one control too: it goes in the middle of
         * the container it is in. */
        for (const item of [this.ActAlignCentreH, this.ActAlignCentreV,
                            this.ActCentreInForm]) {
            item.Enabled = design && this.designer.selection.length > 0;
        }

        /* Distributing shares the gap between the outer two: it needs three. */
        const spread = design && this.designer.selection.length > 2;
        this.ActSpreadH.Enabled = spread;
        this.ActSpreadV.Enabled = spread;
        /* Several siblings placed by coordinate, one such Panel, or the form. */
        this.ActArrange.Enabled = design && this.designer.canArrange();
        this.ActTabOrder.Enabled = design;
        DesignGroup.Visible = design;
        this.ActUndo.Enabled = design ? this.designer.canUndo()
                                      : !!this.Editor && this.Editor.CanUndo;
        this.ActRedo.Enabled = design ? this.designer.canRedo()
                                      : !!this.Editor && this.Editor.CanRedo;
        /* Formatting is the editor's, not the designer's, and a read-only
         * editor refuses it -- so the item is off there rather than present
         * and failing. It is also off where the reindenter has no rule:
         * markdown and XML open in the same editor. */
        this.ActFormat.Enabled = !design && !!this.Editor &&
                                 !this.Editor.ReadOnly &&
                                 FORMAT_LANGUAGES.includes(this.Editor.Language);

        /* The tree's own menu speaks about the file that is open, so its state is
         * decided here with everything else that does. */
        this.MnuFtStartup.Enabled = this.formOf(this.activeFile) !== null;
        this.MnuPreview.Enabled   = this.formOf(this.activeFile) !== null;
        this.MnuNewTest.Enabled   = !!this.project;
        this.MnuNewConnection.Enabled = !!this.project;
        this.MnuFtConnection.Enabled  = this.selectedConnection !== null;
        this.MnuRunTests.Enabled  = !!this.project;
        this.MnuDebugTests.Enabled = !!this.project && !this.debugger_.running;
        this.MnuFtRename.Enabled  = this.activeFile !== null;
        this.MnuFtDelete.Enabled  = this.activeFile !== null;
        /* Editing is for a translation; starting one is for the template. The
         * two are never both about the same file. */
        const cat = this.selectedCatalogue;
        this.MnuFtTranslate.Enabled       = cat !== null && !Translations.isTemplate(cat);
        this.MnuFtNewTranslation.Enabled  = cat !== null && Translations.isTemplate(cat);
        this.MnuFtTranslateWith.Enabled   = cat !== null;
        this.MnuTranslationNew.Enabled    = open;
        this.MnuFtProject.Enabled = open;
        this.MnuProjectSettings.Enabled = open;
        this.MnuExport.Enabled = open;
        this.MnuPackage.Enabled = open;
        this.MnuAppInstall.Enabled = open;
        this.MnuMetainfo.Enabled = open;
        this.MnuInstaller.Enabled = open;
        /* An NSIS setup is a Windows tree compiled on Windows: anywhere else
         * the item could only write a script with no payload beside it, which
         * nothing compiles. Hidden rather than grey, since there is nothing
         * to wait for here. */
        this.MnuInstaller.Visible = Environment.OS === "Windows";
        this.launch.show();

        /* Searching needs text: a form tab is a tree, and Ctrl+F loses its
         * accelerator along with the item rather than doing nothing on it. */
        const searchable = !!this.Editor;
        this.MnuComplete.Enabled = searchable;
        this.ActFind.Enabled     = searchable;
        this.MnuReplace.Enabled  = searchable;
        this.MnuFindNext.Enabled = searchable;
        this.MnuFindPrev.Enabled = searchable;

        /* The clipboard items are the designer's: with a code tab up they have to
         * be *disabled*, or their accelerators would take Ctrl+C and Ctrl+V away
         * from the editor that is supposed to answer them. Paste is offered
         * whenever a form is being designed, since what the clipboard holds is
         * an answer that only arrives after asking for it. */
        this.MnuCut.Enabled       = picked;
        this.MnuCopy.Enabled      = picked;
        this.MnuDuplicate.Enabled = picked;
        this.MnuPaste.Enabled     = design;

        /* Find in project asks the *files* and not the tab, so what it needs is
         * a project and not an editor -- which is the whole point of it: looking
         * for a name across a project one has just opened is exactly when
         * nothing is up yet. */
        this.MnuFindAll.Enabled = open;

        /* F12 reads the caret, so it wants a code editor and not merely a
         * project: on a form tab there is no word to be on. */
        this.MnuGoto.Enabled = !design && !!this.Editor;
        this.MnuGotoSymbol.Enabled = !design && !!this.Editor;
        /* The project's symbols are not about the tab: a project is what it
         * wants, and the whole point of it is looking for a name in a file
         * nobody has open. */
        this.MnuGotoProjectSymbol.Enabled = open;

        /*
         * Debugging.  *Debug* is *Continue* while it is stopped, so it is
         * available in both states and unavailable only while the program is
         * running freely -- which is when *Pause* is the thing to press.
         */
        const halted = this.debugger_.halted;

        this.ActDebug.Enabled    = open && (!this.running || halted);
        this.ActPause.Enabled    = this.debugger_.running && !halted;
        this.ActStepInto.Enabled = halted;
        this.ActStepOver.Enabled = halted;
        this.ActStepOut.Enabled  = halted;
        /* Run to cursor is a command *during* a session: it sends a breakpoint
         * the runtime takes out when it is reached, so there must be a program
         * to reach it. Stopped or running freely are both uses of it. */
        this.ActRunTo.Enabled    = open && this.debugger_.running;
        /* A breakpoint is set on a line, so it wants a code editor -- and it is
         * set whether or not anything is running, which is the point of it. */
        this.MnuBreakpoint.Enabled = !design && !!this.Editor;
        this.MnuBreakpointProps.Enabled = this.MnuBreakpoint.Enabled;

        /* Asking is only a question a stopped program can answer; keeping one is
         * not, so a watch can be written down before anything runs. */
        TxtImmediate.Enabled = halted;
        BtnWatch.Enabled     = TxtImmediate.Text.trim() !== "";

        /*
         * Git. The whole menu needs the tool and a project; the commands need a
         * repository and *Start a repository here* needs the opposite, which is
         * the one entry that is on when the rest are off.
         */
        const git = open && this.git.available;
        const repo = git && this.git.isRepo;

        this.MnuGitRefresh.Enabled = repo;
        this.MnuGitChanges.Enabled = repo;
        this.MnuGitLog.Enabled     = repo;
        this.MnuGitNewBranch.Enabled = repo;

        /* *Open file* is about the diff on screen, not the repository: with no
         * diff tab there is no file to open. The tab is a view, so it is asked
         * of the state rather than of `ide.gitTab`, which is null when another
         * tab is on screen. */
        const gitView = this.tabs.openTabs.get("git:tab");
        this.MnuGitOpen.Enabled = repo &&
            !!(gitView && gitView.git && gitView.git.currentFile());

        /*
         * The remotes need somewhere to talk to, and only one of them may be in
         * flight: `Git` keeps one job, and a second Fetch while the first is
         * running would be silently dropped rather than queued.
         */
        const talking  = this.git.job !== null;
        const anywhere = repo && !talking && this.git.remoteNames.length > 0;

        this.MnuGitFetch.Enabled = anywhere;
        this.ActGitPull.Enabled  = anywhere;
        /* Push is the one that can create the upstream, so it does not need one
         * to already exist -- only a remote to push to. */
        this.ActGitPush.Enabled  = anywhere;
        /* Clone is the one that does not want a project: it is how somebody
         * with an empty IDE gets one. */
        this.MnuGitClone.Enabled = this.git.available && !talking;
        this.MnuGitInit.Enabled    = git && !repo;

        let status;
        if (!this.project) {
            status = Locale.Text("No project");
        } else if (this.selectedCatalogue) {
            /* Selecting a catalogue opens nothing, so without this the click
             * appears to do nothing at all -- which is worse than either opening
             * it or leaving it alone. The bar is where the gesture is named. */
            status = Locale.Text("{0}   double click to edit", this.selectedCatalogue);
        } else if (this.selectedRecord) {
            status = Locale.Text("{0}   double click to edit its fields",
                                 this.selectedRecord);
        } else if (this.selectedConnection) {
            status = Locale.Text("{0}   double click to show its tables",
                                 this.selectedConnection);
        } else if (!this.activeFile) {
            status = Locale.Plural("{0} file", "{0} files", this.files.length);
        } else {
            const state = this.openTabs.get(this.activeFile);
            const shown = state && state.displayName ? state.displayName
                                                     : this.activeFile;
            status = `${shown}${dirty ? " *" : ""}`;
            /* Said where the file is named, for as long as it is on screen:
             * the log line went by when it was opened. */
            if (this.tabs.isForeign(this.activeFile))
                status += Locale.Text("   read-only: not UTF-8");
            if (this.designing) {
                const sel = this.designer.selected;
                /* With nothing selected the form is what is being edited, so
                 * its size is what the bar should say -- which is also what
                 * makes dragging the border legible while it happens. */
                const size = this.designer.formSize();
                status += sel
                    ? `   ${sel.Name} (${sel.X}, ${sel.Y}) ${sel.Width}x${sel.Height}` +
                      this.designer.overflowNote(sel)
                    : Locale.Text("   form {0}x{1}", size.w, size.h);
            } else {
                if (this.Editor)
                    status += Locale.Text("   Ln {0}, Col {1}", this.Editor.Line, this.Editor.Column);
            }
        }
        /*
         * And what git says, on the end of whatever the bar was already saying.
         *
         * On the end and not in a corner of its own: the bar is one sentence
         * about where you are, and a branch is part of that. It is `""` when
         * there is no repository, so nothing moves for a project without one.
         */
        const where = this.git.summary();
        if (where) status += `   ${where}`;

        /* **`Ellipsize` in the form, and the whole sentence as a tooltip.** A
         * label that asks for its natural width widened the IDE's window on
         * every selection -- 1100 to 1255 pixels over a new project, one
         * button and a click, measured 2026-11-25, the window walking down
         * the screen as it grew -- since this line names the file, the
         * control and its geometry and gets longer as they do. */
        LblStatus.Text = status;
        LblStatus.Tooltip = status;
    }

    /* -------------------------------------------------------------- eventos */

    ActOpen_Execute() {
        this.leaveProject(() =>
            Dialog.OpenFolder("Open a Bintana project", (dir) => this.openProject(dir)));
    }

    /* --- the welcome page -------------------------------------------------
     *
     * The same three commands the toolbar and the menu already carry: this page
     * exists because a window with no project has nowhere else to put them, not
     * because they are different commands here.
     */
    BtnWelcomeOpen_Click()    { this.ActOpen_Execute(); }
    BtnWelcomeNew_Click()     { this.newProject(); }
    BtnWelcomeExample_Click() { this.openExample(); }
    MnuOpenExample_Click()    { this.openExample(); }

    /*
     * A row opens what it names.  The selection is dropped afterwards, or
     * choosing the same project a second time would select what is already
     * selected -- which GTK, rightly, does not report as a change.
     */
    WelcomeRecent_Select() {
        const index = WelcomeRecent.Index;
        const dir   = index >= 0 ? this.recent[index] : null;

        WelcomeRecent.Index = -1;
        if (!dir) return;

        /* Gone since the list was written: it drops off rather than being
         * offered again, which is what loadRecent does at startup. */
        if (!File.IsDir(dir)) {
            this.recent = this.recent.filter((d) => d !== dir);
            this.showRecent();
            Message.Warning("{0}\nis not there any more.", dir);
            return;
        }
        this.leaveProject(() => this.openProject(dir));
    }

    ActReload_Execute() {
        if (this.project) this.listFiles();
    }

    /*
     * A click in the log, which is how a traceback becomes somewhere to go.
     *
     * `MouseUp` and not `Cursor`, which was what this looked like it should be:
     * a click *does* move the insertion cursor in a `ReadOnly` editor and
     * `Cursor` does fire -- but so does every arrow key, so reading the log
     * with the keyboard would open a file per keystroke. `MouseUp` is the
     * pointer's alone. A drag usually produces none at all, GTK's own drag
     * gesture having claimed the sequence, but only usually -- which is why
     * `Runner.followClick` guards on `Selection` as well. Both measured.
     */
    LogView_MouseUp() { this.runner.followClick(); }

    /* A problem is a place, and the only thing to do with a place is go to it.
     * `Activate` and not `Select`: moving through the list with the arrows to
     * read it must not open a file per row, which is the same mistake `Cursor`
     * would have been above. */
    ProblemView_Activate() { this.problems.activated(); }
    ProblemView_Select()   { this.problems.selectionChanged(); }
    TestView_Activate()    { this.tests.activated(); }

    MnuNewTest_Click()  { this.tests.newTest(); }
    MnuRunTests_Click() { this.tests.run(); }
    MnuDebugTests_Click() { this.tests.debug(); }
    MnuProfile_Click()  { this.runner.start(true); }

    /* Both delegate to `Runner`, and these two are here because `tests/ide`
     * drives them by name -- as good a reason as a handler's. */
    errorLocation(text)   { return this.runner.errorLocation(text); }
    findErrorLine()       { return this.runner.findErrorLine(); }
    openSource(path, line) { return this.runner.open(path, line); }

    /* The designer's control tree: the other way to select something, and the
     * only one for a control the canvas cannot offer -- behind another, or in a
     * container too small to aim at. */
    WidgetTree_Select() {
        if (this.designing) this.designer.tree.selectFromKey(this.WidgetTree.Key);
    }

    WidgetTree_Activate() {
        if (this.designing) this.designer.tree.renameFromKey(this.WidgetTree.Key);
    }

    /* The events page: activating a row writes that handler, or goes to it --
     * `openHandler` decides which, exactly as a double click on the canvas does. */
    EventList_Activate() {
        if (this.events) this.events.activated(this.EventList.Index);
    }

    /*
     * The side panel changed page.  What is on the events page was drawn for
     * whatever was selected when it was last on screen, so arriving at it is a
     * reason to look again -- and it is the only moment that is, since `fill()`
     * does nothing at all while the page is hidden.
     */
    SideTabs_Switch() { this.events.shown(); }

    /*
     * The property grid's design-value switch.
     *
     * It needs no guard against the grid's own writes: `setDesignMode` returns at
     * once when the mode already matches, and filling the switch in from
     * `adopt()` can only ever match.  Which is the same rule the rest of this
     * file settled on -- an edit that changes nothing is not an edit -- rather
     * than a flag that has to be up at the right moment.
     */
    PropDesign_Click() {
        if (this.designing && this.designer) {
            this.designer.grid.setDesignMode(this.PropDesign.Active);
        }
    }

    /*
     * The grid's filter box. A view setting and not an edit, so it is kept on
     * the grid and survives selecting another control -- one looks for `Margin`
     * and then walks the form with it still typed.
     */
    TreeFind_Change() {
        if (this.designer) this.designer.tree.setFilter(this.TreeFind.Text);
    }

    PropFind_Change() {
        if (this.designer) this.designer.grid.setFilter(this.PropFind.Text);
    }

    /*
     * Which of the grid's rows the filter lets through, asked of us by GTK.
     *
     * A method here and not a handler on the control itself, unlike the grid's
     * editors: those are built and thrown away, so each carries its own (`On`),
     * while `PropGrid` is declared in this form's `.form` and is always there --
     * which is what makes the name the right place for it. It delegates to
     * whichever designer is showing, exactly as `PropFind_Change` does -- one
     * panel, one selection, whoever's tab is up.
     */
    PropGrid_Filter(control, index) {
        return this.designer ? this.designer.grid.rowVisible(index) : true;
    }

    /* --- the project tree's menu -------------------------------------------
     *
     * Declared on the tree in MainForm.form, like every other context menu here,
     * and dispatching as Name_Click like every other item.  What it carries is
     * what one comes to the tree to do beyond opening a file -- which the left
     * button already does, and is why there is no *Open* on it.
     *
     * Every item acts on the file that is **open**, exactly as the File menu's own
     * Rename and Delete do.  See `setStartupForm` for why that is not merely a
     * matter of consistency.
     */
    MnuFtStartup_Click() { this.manifest.setStartupForm(); }
    MnuFtRename_Click()  { this.renameSelectedFile(); }
    MnuFtDelete_Click()  { this.deleteSelectedFile(); }
    MnuFtProject_Click() { this.editProject(); }
    MnuFtConnection_Click() {
        if (this.selectedConnection) this.editConnection(this.selectedConnection);
    }

    MnuProjectSettings_Click() { this.editProject(); }

    /*
     * Under Project rather than File for the reason Update translations is: it
     * is the whole project's answer, and a File menu acting on the tree instead
     * of on the open file would be two meanings on one menu.
     */
    MnuTidy_Click()   { this.tidyProject(); }
    MnuExport_Click() { this.exporter.run(); }
    MnuPackage_Click() { this.exporter.package(); }
    MnuAppInstall_Click() { this.installAsApp(); }
    MnuAppsInstalled_Click() { this.installedApps(); }
    MnuInstaller_Click() { this.installer.run(); }

    /*
     * The metainfo: the AppStream file a package, an installer and a software
     * centre read.  The dialog writes a minimal one when the project has none,
     * so this is also how a project gets its first -- and the file is in the
     * tree beside `project.btp` from then on, where the raw tab edits it.
     */
    MnuMetainfo_Click() { this.editMetainfo(); }

    /*
     * Extraction: every string the project shows a person, into po/<name>.pot,
     * and msgmerge over whatever catalogues are there.
     *
     * Under Project and not Form because it is the whole project's answer -- a
     * .pot gathered from one open form would be a catalogue with most of the
     * application missing.
     */
    MnuTranslations_Click() {
        if (!this.project) {
            Toast.New("Open a project first.").Show(this);
            return;
        }
        this.catalogues.update();
    }

    FileTree_Select() {
        if (this.muted) return;

        const key  = FileTree.Key;
        const name = this.byKey[key];

        /*
         * **What the last row was is forgotten first, whatever this row is.**
         * Each kind below returns as soon as it is recognised, and a row that is
         * no file at all (a folder, a category) returned before any of them --
         * so after a `.record` and then the *Forms* heading, a double click on
         * the heading opened the record's dialog, and the bar still offered it.
         */
        const wasCatalogue = this.selectedCatalogue;
        const wasRecord    = this.selectedRecord;
        const wasConnection = this.selectedConnection;
        this.selectedCatalogue = null;
        this.selectedImage     = null;
        this.selectedRecord    = null;
        this.selectedConnection = null;
        this.selectedOther     = null;

        if (!name) {
            if (wasCatalogue || wasRecord || wasConnection) this.refresh();
            return;
        }

        /*
         * A catalogue is not opened here, so selecting one must not open a tab
         * -- and must not launch anything either. Selection moves with the arrow
         * keys, and a tree that spawns Poedit once per row walked through is
         * unusable. Double click is what opens it, which is the file manager's
         * gesture and the one hands already make; the status bar says so,
         * because a click that appears to do nothing is worse than either.
         */
        if (Translations.isCatalogue(name)) {
            this.selectedCatalogue = name;
            this.refresh();
            return;
        }

        /* Letting go of one changes the menu and the bar, and selecting the file
         * that is *already* open does nothing else -- so without this the item
         * stays enabled for a catalogue nobody is pointing at any more. */
        if (wasCatalogue || wasRecord || wasConnection) this.refresh();

        /*
         * An image is the catalogue's case exactly: the tree shows it, nothing
         * opens it in a tab -- it is not text and `File.Load` on a PNG is a
         * string full of nothing anybody wants -- and a *double* click hands it
         * to the viewer. Selection may not open one for the reason it may not
         * open a translation editor: the arrow keys walk a tree, and a viewer
         * per row walked through is unusable.
         */
        if (isImageFile(name)) {
            this.selectedImage = name;
            return;
        }

        /*
         * A record's shape is the third of the family. It is a document -- the
         * file *is* the shape -- so nothing opens in a tab and a double click
         * hands it to the dialog that edits its fields; selecting one only says
         * so in the bar, for the catalogues' reason: a modal per row walked
         * through with the arrow keys is unusable.
         */
        if (Path.IsExtension(name, "record")) {
            this.selectedRecord = name;
            this.refresh();
            return;
        }

        /*
         * A connection is the same case once more: a `.conn` says where a
         * database is, and the double click hands it to the Data view rather
         * than to a text editor full of JSON.
         */
        if (Path.IsExtension(name, "conn")) {
            this.selectedConnection = name;
            this.refresh();
            return;
        }

        /*
         * The files view shows what the project does not recognise, so a
         * selection there can be a `.tar` or a font. Reading one into an editor
         * would fill it with the bytes of something that is not text -- and
         * *what is text* is not a list of extensions to keep here, it is
         * something the desktop already knows: `File.Info` says the content
         * type. Anything else waits for a double click and goes to whatever
         * opens it.
         */
        if (!this.opensAsText(name)) {
            this.selectedOther = name;
            return;
        }

        if (name === this.activeFile) return;

        /* With tabs, switching loses nothing: the state lives in the active tab
         * and comes back as it was.  The status bar keeps showing `*` so it is
         * not forgotten. */
        this.openInTab(name);
    }

    /*
     * Double click, or Enter, on a file in the tree.
     *
     * Only a catalogue does anything with it: everything else is already open by
     * the time this arrives, since selecting it opened the tab.
     */
    /*
     * Double click, or Enter, opens the catalogue **here**. The IDE owns the
     * file, so its own editor is the default and the external one is a menu item
     * away -- which is also the arrangement that keeps two editors off one file
     * unless somebody asks for it.
     */
    FileTree_Activate() {
        if (this.muted) return;
        if (this.selectedCatalogue)  this.openCatalogue(this.selectedCatalogue);
        else if (this.selectedImage) ImageForm.show(this, this.selectedImage);
        else if (this.selectedRecord) this.editRecord(this.selectedRecord);
        else if (this.selectedConnection) this.data.openFile(this.selectedConnection);
        else if (this.selectedOther) this.openOutside(this.selectedOther);
        /*
         * **A file the click already opened is gone into.** Selecting a row
         * shows its file and leaves the focus in the tree, which is what lets
         * the arrows walk it; double click and Enter did nothing more, so a
         * person who double clicked *code* and started typing was typing into
         * the tree -- its arrows moved the selection and Enter opened
         * project.btp (measured 2026-11-25). Now they put the keys where the
         * file is. **On the next turn**: called from the double
         * click itself, the release that follows handed the focus back to the
         * row, and the typing went to the tree all the same.
         */
        else if (this.byKey[FileTree.Key] === this.activeFile)
            Timer.After(0, () => this.focusWork());
    }

    /* The keys to the file on screen: its editor, or the canvas the designer
     * reads them on. */
    focusWork() {
        if (this.designing && this.designer) this.designer.glass.SetFocus();
        else if (this.Editor) this.Editor.SetFocus();
    }

    /*
     * Whether a file is something an editor can show.
     *
     * The extensions the IDE *edits* are its own business and are declared in
     * `TabSet`; for everything else the question is only "is this text", and the
     * desktop answers it -- a content type of `text/...` is what a file has when
     * a person can read it. A table of extensions here would be wrong the first
     * time somebody used one nobody thought of.
     */
    opensAsText(name) {
        if (!name || !this.project) return false;
        if (editableOf(Path.Extension(name))) return true;

        const info = File.Info(Path.Join(this.project, name));
        return !!(info && !info.IsDir && info.Type.startsWith("text/"));
    }

    /* Handed to whatever the desktop opens that kind of file with -- which is
     * the honest answer for a `.tar` or a font, and better than either refusing
     * or opening it as text it is not. */
    openOutside(name) {
        try {
            Desktop.OpenFile(Path.Join(this.project, name));
            this.log(Locale.Text("Opened {0} outside the IDE\n", name));
        } catch (e) {
            Message.Error("Cannot open {0}:\n{1}", name, e.message);
        }
    }

    /*
     * A record's shape, opened in the dialog that edits it.
     *
     * The document is read as it is on disk -- not through the runtime's
     * `Record`, because the class it describes belongs to the *project* and
     * this process is the IDE's own -- and written back whole on accept.
     * `RecordForm` refuses a file that is not a `bta-record/1` document before
     * touching anything, so nothing is ever rewritten blind.
     */
    editRecord(file) {
        if (TabSet.refuseForeign(this.project, [file])) return;
        const path = Path.Join(this.project, file);
        let doc;

        try {
            doc = File.LoadJson(path);
        } catch (e) {
            Message.Error("Cannot read {0}:\n{1}", file, e.message);
            return;
        }

        try {
            this.recordEditor = RecordForm.edit(doc, (shape) => {
                File.SaveJson(path, shape);
                this.log(Locale.Text("Edited {0}\n", file));
                this.refresh();
            });
        } catch (e) {
            Message.Error("Cannot edit {0}:\n{1}", file, e.message);
        }
    }

    /*
     * A `.conn`, opened in the dialog that edits it -- the tree's menu, since
     * the double click is the Data view's: looking at a database is what a
     * connection is opened for far more often than moving it.
     *
     * Read as the file on disk, and written back whole: the dialog keeps the
     * keys it does not show, and refuses a kind it does not know before
     * touching anything.
     */
    editConnection(file) {
        if (TabSet.refuseForeign(this.project, [file])) return;
        const path = Path.Join(this.project, file);
        let doc;

        try {
            doc = File.LoadJson(path);
        } catch (e) {
            Message.Error("Cannot read {0}:\n{1}", file, e.message);
            return;
        }
        if (!doc || typeof doc !== "object" || Array.isArray(doc)) {
            Message.Error("Cannot edit {0}:\n{1}", file, "a connection is a JSON object");
            return;
        }

        try {
            this.connectionEditor = ConnectionForm.edit(this.project, file, doc,
                (name, edited) => this.saveConnection(name, edited));
        } catch (e) {
            Message.Error("Cannot edit {0}:\n{1}", file, e.message);
        }
    }

    /* A new one, at the top of the project: that is where a form's `Source`
     * looks for `<name>.conn`, so anywhere else would be a file nobody finds. */
    newConnection() {
        if (!this.project) return;
        this.connectionEditor = ConnectionForm.edit(this.project, "", null,
            (name, edited) => this.saveConnection(name, edited));
    }

    saveConnection(file, doc) {
        try {
            File.SaveJson(Path.Join(this.project, file), doc);
        } catch (e) {
            Message.Error("Cannot write {0}:\n{1}", file, e.message);
            return;
        }
        this.log(Locale.Text("Wrote {0}\n", file));
        this.listFiles();
    }

    /*
     * What activating one does, and the two files are not the same thing.
     *
     * A `.pot` is a template: every msgstr in it is empty by definition, so
     * there is nothing in it to edit and opening it in the catalogue editor
     * would only offer to write translations into a file the next extraction
     * overwrites.  What a template is *for* is starting a translation, so that
     * is what it does.
     */
    openCatalogue(file) {
        if (Translations.isTemplate(file)) this.newTranslation(file);
        else                               PoForm.edit(this, file);
    }

    newTranslation(template) {
        this.catalogues.createFrom(template, (made) => {
            this.listFiles();
            this.selectedCatalogue = made;
            PoForm.edit(this, made);
        });
    }

    /* The same from a menu, for the hand that does not think to double click --
     * and so the command has a name somewhere it can be read. */
    MnuFtTranslate_Click() {
        if (this.selectedCatalogue && !Translations.isTemplate(this.selectedCatalogue)) {
            PoForm.edit(this, this.selectedCatalogue);
        }
    }

    MnuFtNewTranslation_Click() { this.startTranslation(); }
    MnuTranslationNew_Click()   { this.startTranslation(); }

    /*
     * Start one, from whichever template there is.  The tree's selection when it
     * is a `.pot`, and otherwise the project's own -- so the command works from
     * the Project menu with nothing selected, which is where somebody looks for
     * it the first time.
     */
    startTranslation() {
        const template = this.selectedCatalogue &&
                         Translations.isTemplate(this.selectedCatalogue)
            ? this.selectedCatalogue : this.catalogues.templateFile();

        if (!template) {
            /* One literal, however long: joining two extracts as the first piece
             * alone, which looks like a valid msgid and never matches. */
            Message.Info("There is no template yet. Run Project > Update translations first: it gathers every string the project shows and writes the .pot a translation starts from.");
            return;
        }
        this.newTranslation(template);
    }

    /* And the other one, for a translator who wants the tool that does fuzzy
     * matching and translation memory -- which this editor deliberately does
     * not. */
    MnuFtTranslateWith_Click() {
        if (this.selectedCatalogue) this.catalogues.open(this.selectedCatalogue);
    }

    MnuTranslationEditor_Click() { this.catalogues.askEditor(); }

    /*
     * Quick open, and the palette, which are one window a character apart --
     * `Ctrl+P` lands on the files and `Ctrl+Shift+P` on the commands. See
     * `QuickForm`.
     *
     * `Ctrl+Shift+P` used to be *Project settings*, which gave it up: a reflex
     * brought from every editor written after Sublime has to land on the thing
     * it means, and project settings is two clicks away in the menu it has
     * always been in, and in the tree's own context menu besides.
     */
    /*
     * The pass over the whole project, which is the half `Live` cannot be:
     * it reads the file on screen, and a control lost to a name collision is
     * lost in a file nobody has open.
     *
     * It runs on its own when a project is opened, so this is *run it again* --
     * the one command a check needs once anybody has fixed something.
     */
    ActCheck_Execute() {
        /* The one run a person asked for: start it now, and let the child
         * report when it has something to say. An unsaved tab can have changed
         * a live name the check reads, which is why this is a fresh run and
         * not the cached answer. */
        this.checkJob.start();
        this.showConsole(this.problems.page);
        this.log(`${Locale.Text("Checking the project...")}\n`);
    }

    /*
     * **Just bring the panel up, without running anything.**
     *
     * `Live` fills the Problems page on every pause and `Check` on every
     * save, and neither of them changes which page of `ConsoleBox` is showing --
     * which is right, because a keystroke must not take the view away from
     * somebody reading the output. The cost is a gutter mark that appears and
     * nothing visible happens: the count is on the tab label, and the tab is at
     * the bottom of the window, and there was no way to ask for that page
     * without also re-running the pass over the project.
     */
    MnuProblems_Click() {
        const page = this.problems.page;
        if (page < 0) return;

        this.showConsole(page);
        ProblemView.SetFocus();
    }

    MnuGotoFile_Click()  { QuickForm.show(this, false); }
    MnuCommands_Click()  { QuickForm.show(this, true); }

    Editor_Change() {
        /* Put off whatever the pause was going to check, whether or not the rest
         * of this returns early: the text changed, so what was about to be read
         * is out of date either way. */
        this.live.typed();

        if (this._loadingEditor) return;
        if (!this.activeFile) return;
        const state = this.openTabs.get(this.activeFile);
        if (!state || state.mode === "design") return;
        this.debugger_.edited();
        if (state.dirty !== this.Editor.Modified) {
            state.dirty = this.Editor.Modified;
            this.renderTabs();
        }
        this.refresh();

        /*
         * **And once more on the next turn, for Undo and Redo.** GTK closes the
         * undo step after it announces the edit, so `CanUndo` read in here is
         * the state before it -- false on every keystroke -- and the Undo item
         * and button stayed grey however much was typed, while Ctrl+Z worked.
         * One pending refresh, however fast the typing.
         */
        if (!this.undoStateQueued) {
            this.undoStateQueued = true;
            Timer.After(0, () => {
                this.undoStateQueued = false;
                if (this.designing || !this.Editor) return;
                this.ActUndo.Enabled = this.Editor.CanUndo;
                this.ActRedo.Enabled = this.Editor.CanRedo;
            });
        }
    }

    /*
     * "The pointer is here" -- the point decides which name it is about, and
     * the dwell is `Tooltip`'s. The leave is its too, and it is not the
     * obvious handler: see the note over `Tooltip.left`.
     */
    Editor_MouseMove(x, y) {
        this.tooltip.hovered(this.Editor, x, y);
    }

    Editor_MouseLeave() {
        this.tooltip.left();
    }

    Editor_Cursor() {
        this.refresh();
        /* A caret that moved is not a pointer that is resting: typing with the
         * pointer over a name puts the tooltip away. */
        this.tooltip.close();
        /* The cursor moving is the question *which argument am I in*, typed or
         * walked into with the arrows. */
        this.callTip.update();
        /* And the outline marks the method the caret is now inside, which is the
         * half of Visual Basic's procedure dropdown that was not the jump. */
        this.outline.follow();
    }

    /* A row of the outline is a place in the file already open, so `Select` is
     * the gesture -- unlike the Problems panel, where a row is a place in
     * another file and walking the list must not open one per row. */
    OutlineList_Select() { this.outline.chosen(); }

    /*
     * --- the document tabs ---------------------------------------------------
     *
     * Both of these dispatch by name, so they arrive from whichever document is
     * on screen -- the same arrangement `Editor_Change` has -- and the tab is
     * looked up rather than the widget asked which one it belongs to.
     */
    DocSource_Click() {
        const doc = this.document;
        if (doc) doc.showSource(doc.toggle.Active);
    }

    /* A link in a document. Answering `true` says the IDE dealt with it; a
     * `#anchor` never arrives here, because the component scrolls to it when
     * nobody claims it. */
    Doc_Link(href, text) {
        return this.document ? this.document.follow(href, text) : false;
    }

    /*
     * A key, before the editor has acted on it -- which `Editor_KeyPress`
     * below never is: it arrives after the view has taken Tab, Enter and every
     * printable key (measured with a real Tab).  A trigger word and Tab becomes
     * its snippet; anything else is the editor's own Tab (an indent, or the next
     * place of a snippet that is open).  With the completion's popup up, Tab
     * still expands: `for` is a word in its own right.
     */
    Editor_KeyPreview(key, ctrl, shift) {
        if (!this.Editor) return false;

        if (key === "Tab" && !ctrl && !shift)
            return Snippets.expand(this.Editor);

        /* Ctrl+Shift+[ closes the block the cursor is in and Ctrl+Shift+] opens
         * the one on its line -- `braceleft` is what `[` is with Shift held on
         * the layouts that have it there, `bracketleft` on those that do not. */
        if (ctrl && shift) {
            if (key === "braceleft" || key === "bracketleft")
                return Folding.foldHere(this.Editor);
            if (key === "braceright" || key === "bracketright")
                return Folding.unfoldHere(this.Editor);
        }
        return false;
    }

    /* --- teclado ----------------------------------------------------------
     * Ctrl+W (close) and Ctrl+Tab / Ctrl+Shift+Tab (cycle) are taken here;
     * anything else is delegated.  Returning true consumes the key. */
    Editor_KeyPress(key, ctrl, shift) {
        if (key === "w" && ctrl && !shift) {
            this.closeActiveTab();
            return true;
        }
        if (key === "Tab" && ctrl) {
            this.cycleTab(shift ? -1 : 1);
            return true;
        }
        /* Escape puts the tooltip and then the parameter hint away: the
         * smaller thing on screen first, and both come back by themselves. */
        if (key === "Escape" && this.tooltip.visible) {
            this.tooltip.close();
            return true;
        }
        if (key === "Escape" && this.callTip.visible) {
            this.callTip.close(true);
            return true;
        }
        /* Escape closes the find bar from the text as well as from the bar: one
         * has just pressed Enter to get here, and the highlight is still on. */
        if (key === "Escape" && this.finder.visible) {
            this.finder.close();
            return true;
        }
        return false;
    }

    /* --- find and replace -------------------------------------------------
     *
     * The bar's own logic is `Finder`.  What stays here is what has to: the
     * runtime looks a control's handler up on the *form*, so `FindText_Change`
     * cannot live anywhere else -- and it does not have to, being one line.
     */
    FindText_Change()   { this.finder.search(); }
    FindText_Activate() { this.finder.step(1); }

    /* Escape from either field, and Enter in the replacement means replace. */
    FindText_KeyPress(key)    { return this.finder.escaped(key); }
    ReplaceText_KeyPress(key) { return this.finder.escaped(key); }
    ReplaceText_Activate()    { this.finder.replaceOne(); }

    ChkFindCase_Click()  { this.finder.search(); }
    ChkFindWord_Click()  { this.finder.search(); }
    ChkFindRegex_Click() { this.finder.search(); }

    BtnFindNext_Click()   { this.finder.step(1); }
    BtnFindPrev_Click()   { this.finder.step(-1); }
    BtnFindClose_Click()  { this.finder.close(); }
    BtnReplace_Click()    { this.finder.replaceOne(); }
    BtnReplaceAll_Click() { this.finder.replaceAll(); }

    /*
     * What the editor proposes, asked of the project rather than of the buffer.
     *
     * Dispatched by name like every other event: each tab's editor is called
     * `Editor`, so one handler answers for all of them -- and only the one on
     * screen can be typed into, which is the one `this.Editor` points at.
     */
    Editor_Complete(word, line, column, before) {
        return this.completion.answer(word, line, column, before);
    }

    /*
     * The side bar's views, in the order both roads offer them: `CmbView` says
     * the names and the folded strip shows the pictures.
     *
     * **Each panel publishes its own rows** -- `ProjectTree.sideEntries` for
     * the tree's two groupings and `Changes.sideEntries` for the git page --
     * and this is the one place that lists them, so another panel is a page of
     * `SideStack` in `MainForm.form` and a row beside the class it belongs to,
     * with nothing here counting them.
     *
     * A row carries:
     *
     *   text   what the chooser shows, the literal inside `Locale.Text` at the
     *          call in the class that declares it, where the extractor finds it
     *   tip    what the strip's button says under the pointer
     *   icons  what its icon is tried from, the first the desktop really has
     *          winning and the IDE's own shipped last
     *   page   which page of `SideStack` shows it -- the tree's two views share
     *          one, and that is why a view is not a page
     *   show   what brings it up, on the panel that owns it
     */
    sideViews() {
        return [...ProjectTree.sideEntries, ...Changes.sideEntries,
                ...History.sideEntries, ...Data.sideEntries];
    }

    /*
     * The chooser and the strip that stands in for it while the panel is
     * folded, both filled from the one list -- so a panel the list gains
     * appears in the two.
     *
     * The names are prose and the value is the **index**: what the chooser
     * shows goes through the catalogue, so comparing the text would mean
     * comparing a translation -- the trap a `ComboBox` of keywords in a `.form`
     * already taught this project once.
     */
    dressViews() {
        const views = this.sideViews();

        CmbView.Items = views.map((v) => v.text);
        CmbView.Index = this.sideView;

        this.buildSideStrip(views);
    }

    /*
     * The strip's buttons, one per view, **built here and not declared in the
     * .form**: how many there are is `sideViews`'s answer, and a .form is
     * loaded once with no way to say "one per row of that list". They are kept
     * in `sideButtons` so a test can press one.
     *
     * The icon is the first of the row's the desktop really has; the IDE's own
     * come last in every list and it ships them, so an empty answer takes the
     * loss of a theme *and* of the icons folder -- and then the button wears
     * the first letter of its own name, because a button with neither icon nor
     * text is a blank square nobody can find.
     */
    buildSideStrip(views) {
        for (let i = 0; i < views.length; i++) {
            const view = views[i];

            const button = new Button();
            button.Style   = "flat";
            button.Tooltip = view.tip;
            button.Icon    = view.icons.find((n) => Application.HasIcon(n)) || "";
            if (!button.Icon) button.Text = view.text.slice(0, 1);

            button.On("Click", () => this.openSide(i));
            SideStrip.Add(button);
            this.sideButtons.push(button);
        }
    }

    /*
     * Which of the side bar's views is up, remembered across runs.
     *
     * The tree's own view is `ProjectTree`'s and stays there -- it is what the
     * tree is built from. What this adds is *which view at all*, which is why
     * the two are not one number: coming back to the changes page and choosing
     * Project again must find the grouping it was left in.
     */
    get sideView() {
        return Settings.Get("side.view", 0);
    }

    /* Escape empties a filter and gives the focus back to what it filters. */
    TxtFilter_KeyPress(key) {
        if (key !== "Escape") return false;
        TxtFilter.Text = "";
        FileTree.SetFocus();
        return true;
    }

    TreeFind_KeyPress(key) {
        if (key !== "Escape") return false;
        this.TreeFind.Text = "";
        this.WidgetTree.SetFocus();
        return true;
    }

    ActFocusFileFilter_Execute() { TxtFilter.SetFocus(); }
    ActFocusTreeFilter_Execute() { if (this.TreeFind) this.TreeFind.SetFocus(); }

    BtnFtOptions_Click() { BtnFtOptions.PopupMenu(0, 0); }

    /* The project tree's options: the same two verbs the control tree has, a way
     * to drop the filter without reaching for the box, and a re-read of the disk. */
    ActFtExpand_Execute()      { FileTree.ExpandAll(); }
    ActFtCollapse_Execute()    { FileTree.CollapseAll(); }
    ActFtClearFilter_Execute() { TxtFilter.Text = ""; }
    ActFtRefresh_Execute()     { if (this.project) this.listFiles(); }

    /* The box over the tree: what is typed is what the tree keeps. */
    TxtFilter_Change() {
        if (this.projectTree) this.projectTree.setFilter(TxtFilter.Text);
    }

    /*
     * Which view of the side bar is showing.
     *
     * The swap is a `Switcher`'s (`SideStack`) and not a `Visible` per child:
     * *one of these shows* is what a stack is, and it keeps the column's floor
     * while swapping because it measures every page.  What is up is asked with
     * `Current` -- a page that is not on screen still reports `Visible: true`
     * and keeps the last rectangle it was given, so neither of those two says
     * anything (measured).
     *
     * The chooser is a view over the list like the strip is: both say *which*
     * and `showSideView` is what the choice means.  Filling `Items` moves the
     * chooser to nothing on the way past, and *nothing* is not a view.
     */
    CmbView_Select() {
        const which = CmbView.Index;
        if (which < 0) return;

        this.showSideView(which);
    }

    /*
     * Bring one of the side bar's views up, which is what both roads call --
     * the chooser when it moves and a strip button when it is pressed.  The
     * page is the row's and the rest is the panel's own `show`: a tree view is
     * a rebuild, the changes page a reload, and neither knows about the other.
     */
    showSideView(which) {
        const view = this.sideViews()[which];
        if (!view) return;

        Settings.Set("side.view", which);
        SideStack.Current = view.page;
        view.show(this);

        /* The chooser and the strip move the view without the menu, so the
         * View menu's mark is brought to it here, where every road ends. */
        this.dressViewMenu();
    }

    /*
     * A button of the folded strip: **the chooser is where *which view* is
     * kept**, so pressing one moves the chooser -- `Select` is what brings the
     * view up, and there is one road into `showSideView` -- and the panel
     * unfolds around it.  A chooser already on that view raises nothing, and
     * then the view is already the one showing: that is the state the fold
     * left.
     */
    openSide(which) {
        CmbView.Index = which;
        this.unfoldSide();
    }

    /* --- the project panel, folded to its strip --------------------------- */

    /* The fold button: the first icon the desktop really has wins --
     * `dressTabActions`' own idiom, and for the same reason: an icon the theme
     * lacks is a blank button.  The strip's buttons dress themselves from
     * their rows when `buildSideStrip` makes them. */
    dressSide() {
        BtnSideHide.Icon = SIDE_HIDE_ICON.find((n) => Application.HasIcon(n)) || "";
        if (!BtnSideHide.Icon) BtnSideHide.Text = "\u00ab";
    }

    BtnSideHide_Click() { this.foldSide(); }

    /*
     * Fold the project panel to its strip, and bring it back.
     *
     * **The half of the `Split` does not go away.**  Hiding the panel whole
     * would hand its room to the work area and GTK would hide the divider with
     * it -- `gtk_paned_size_allocate`, the branch where only one child is
     * visible -- and the strip somebody would be looking for is *inside* the
     * half that just disappeared.  What goes is the content, and the strip is
     * what stays.
     *
     * **And the divider moves only after the content is out.**  A `Split`'s
     * halves cannot be squeezed below what they hold, and the content stops
     * holding anything the moment it is hidden: measured, a position of 30
     * with the tree up clamps to the tree's own minimum, and with the content
     * hidden it lands on the strip's -- the buttons' own.  The order of the two
     * assignments is the whole of the trick, and coming back it is reversed.
     *
     * The width to come back to is not the divider's while folded, so it is
     * kept here and in `Session`: one for this session's unfold, one for the
     * next start's.
     */
    foldSide(openWidth) {
        if (this.sideHidden) return;

        this.sideWidth = openWidth > 0 ? Math.round(openWidth)
                                       : Math.round(Split1.Position);
        SideView.Visible  = false;
        SideStrip.Visible = true;
        Split1.Position    = SIDE_STRIP_W;
        this.sideHidden        = true;
        this.session.noteSide(true, this.sideWidth);
        this.dressViewMenu();
    }

    unfoldSide() {
        if (!this.sideHidden) return;

        SideView.Visible  = true;
        SideStrip.Visible = false;
        /* After the content, for the reason above: a position is clamped to
         * what the half holds, and a strip's worth of pixels is not that. */
        if (this.sideWidth > 0) Split1.Position = this.sideWidth;
        this.sideHidden = false;
        this.session.noteSide(false, this.sideWidth);
        this.dressViewMenu();
    }

    /* --- the View menu: what the window is showing --------------------------
     *
     * The two panels and their own choices, the toolbar, the editor's look,
     * three places to put the keyboard, and the whole screen.  The project
     * panel is the one that also folds from its own button and unfolds from
     * its strip.
     *
     * **A tick here is a view over a widget, never a second copy of it.**  The
     * window is the truth (`sideHidden`, the console's `Visible`, the
     * toolbar's, the chooser's index, the notebook's page, the editor's own
     * properties), and `dressViewMenu` is what brings the items to it after
     * anything that moves one of them.  Assigning a tick raises nothing
     * (`bta_menu.c`: restoring a state at startup must not run the command it
     * stands for), so dressing costs nothing.
     *
     * The bottom panel has **three roads in**: the View menu, *Show problems*,
     * and a project check that has something to say.  They all end in
     * `showConsole`, which is what keeps the tick from disagreeing with the
     * panel.
     *
     * **The panels' own choices are two dynamic radios** -- *Side panel* and
     * *Bottom panel* -- and not items declared one by one, because how many
     * there are is a list's answer: the side bar's views are `sideViews`'s
     * (`ProjectTree.sideEntries` and `Changes.sideEntries`), the console's
     * pages are the notebook's, and a fourth panel would otherwise have to be
     * remembered here.  The editor's settings are one check each and a radio
     * of the runtime's own themes, and they are the *reader's*: one setting
     * for every tab, written down and re-applied to the next one.
     */

    MnuViewProjectPanel_Click(on) { if (on) this.unfoldSide(); else this.foldSide(); }

    /* A radio's index is the same one `openSide` takes from the strip's
     * buttons, which is what "one list, three roads" means. */
    MnuViewSide_Click(index) { this.openSide(index); }

    MnuViewOutput_Click(on) {
        if (on) this.showConsole();
        else    this.foldConsole();
    }

    MnuViewBottom_Click(index) { this.showConsole(index); }

    MnuViewToolbar_Click(on) {
        ToolBar.Visible = on;
        this.dressViewMenu();
    }

    /* The designer's lattice: one setting for every form tab, applied to the
     * ones open now and read by the ones opened later (`Chrome` asks). */
    MnuViewGrid_Click(on) {
        Settings.Set(DESIGNER_GRID_KEY, on);
        for (const state of this.openTabs.values())
            if (state.designer) state.designer.setGrid(on);
    }

    MnuViewLineNumbers_Click(on) {
        Settings.Set(EDITOR_LINES_KEY, on);
        this.tabs.eachEditor((ed) => { ed.ShowLineNumbers = on; });
    }

    MnuViewWrap_Click(on) {
        Settings.Set(EDITOR_WRAP_KEY, on);
        this.tabs.eachEditor((ed) => { ed.Wrap = on; });
    }

    /* The map of the whole file beside the text: off until asked for, since it
     * takes a column of the room. */
    MnuViewMinimap_Click(on) {
        Settings.Set(EDITOR_MAP_KEY, on);
        this.tabs.eachEditor((ed) => { ed.ShowMap = on; });
    }

    /* Every block of the file on screen, closed or open.  What is folded is the
     * view of one editor and not a setting, so nothing is written down. */
    MnuViewFoldAll_Click()   { if (this.Editor) this.Editor.FoldAll(); }
    MnuViewUnfoldAll_Click() { if (this.Editor) this.Editor.UnfoldAll(); }

    /* The label of the entry is the theme's id -- the entries are values, see
     * `EDITOR_THEMES` -- so what is written down is what `Theme` accepts. */
    MnuViewTheme_Click(index, text) {
        if (!EDITOR_THEMES.includes(text)) return;

        Settings.Set(EDITOR_THEME_KEY, text);
        this.tabs.eachEditor((ed) => { ed.Theme = text; });
    }

    /*
     * *Focus ...* is what a View menu in this family is for, and each of the
     * three brings the thing it names into view first: a control nobody can
     * see cannot take the keyboard, and one that quietly does nothing is worse
     * than one that is dim.
     */
    MnuViewFocusEditor_Click() {
        const where = this.Editor || this.Glass;    /* the tab on screen */
        if (where) where.SetFocus();
    }

    MnuViewFocusTree_Click() {
        /* The project panel's own page: *Project*, or the *Files* grouping
         * when that is what the panel was left on. *Changes* is a page of the
         * same panel and not this tree, so it comes up as *Project*. */
        this.openSide(CmbView.Index === 1 ? 1 : 0);
        FileTree.SetFocus();
    }

    MnuViewFocusConsole_Click() {
        this.showConsole();

        const to = this.consoleFocus();
        if (to) to.SetFocus();
    }

    /*
     * Where the focus goes inside the bottom panel: a notebook cannot take it,
     * and a page that is a `Panel` has no face of its own -- the debug page is
     * buttons, a split and a field, and what a stop is about is the stack.  So
     * the pages are named, and one this version has not heard of focuses
     * nothing rather than the wrong thing.
     */
    consoleFocus() {
        const page = ConsoleBox.Children[ConsoleBox.Current];
        if (!page) return null;

        return { LogView: LogView, DebugPage: StackList,
                 ProblemView: ProblemView, Shell: this.Shell,
                 DataConsole: this.data ? this.data.Sql : null }[page.Name] || null;
    }

    /*
     * Full screen is a command and **not** a tick, and the reason was
     * measured: `FullScreen` is a *state of the window* and GTK hands it to the
     * window manager -- mapped, `gtk_window_fullscreen` asks and the compositor
     * answers, so what it reads back right after is not what was asked; under a
     * display with no manager at all (the suite's Xvfb) a mapped window does not
     * change.  A tick a desktop can overrule is a tick that lies, so the item
     * moves what the window says it is now.
     */
    MnuViewFullScreen_Click() { this.FullScreen = !this.FullScreen; }

    /*
     * The items, brought to what the window is doing.  Called once when the
     * window opens -- a check item is born unticked and a radio unmarked -- and
     * after anything that shows, hides or chooses one of them.
     *
     * The panels' marks are the widgets' own answers: the chooser's index and
     * the notebook's page.  The theme's is the chosen id, and with nobody
     * having chosen, what the editor on screen says -- the runtime's own
     * default is a theme too, and marking nothing would say there is none.
     */
    dressViewMenu() {
        this.MnuViewProjectPanel.Value = !this.sideHidden;
        this.MnuViewOutput.Value       = ConsoleBox.Visible;
        this.MnuViewToolbar.Value      = ToolBar.Visible;

        this.MnuViewSide.Value   = CmbView.Index;
        this.MnuViewBottom.Value = ConsoleBox.Current;

        this.MnuViewGrid.Value        = Settings.Get(DESIGNER_GRID_KEY, true);
        this.MnuViewLineNumbers.Value = Settings.Get(EDITOR_LINES_KEY, true);
        this.MnuViewWrap.Value        = Settings.Get(EDITOR_WRAP_KEY, false);
        this.MnuViewMinimap.Value     = Settings.Get(EDITOR_MAP_KEY, false);

        const chosen = Settings.Get(EDITOR_THEME_KEY, "");
        let   theme  = EDITOR_THEMES.indexOf(chosen);
        if (theme < 0 && this.Editor)
            theme = EDITOR_THEMES.indexOf(this.Editor.Theme);

        /* `-1` is *no entry*, which is what a theme the runtime no longer has
         * and no editor to ask both leave. */
        this.MnuViewTheme.Value = theme;
    }

    /*
     * The entries of the three dynamic items, filled from the lists that own
     * them: the side bar's views, the console's pages -- the notebook's own
     * labels, so a page built in code is one of them -- and the runtime's
     * syntax themes.  **Once**, from `Form_Open` and after the terminal page is
     * built, and never again: assigning `Items` is what rebuilds a submenu.
     */
    dressViewEntries() {
        this.MnuViewSide.Items   = this.sideViews().map((v) => v.text);
        this.MnuViewBottom.Items = ConsoleBox.Tabs;
        this.MnuViewTheme.Items  = EDITOR_THEMES;
    }

    /*
     * What a code tab's editor is born wearing: the three settings the View
     * menu carries, applied by the one place that knows them, so the tab that
     * opens next looks like the one on screen.  `TabSet` calls this where the
     * editor is made.
     */
    dressEditor(ed) {
        ed.ShowLineNumbers = Settings.Get(EDITOR_LINES_KEY, true);
        ed.Wrap            = Settings.Get(EDITOR_WRAP_KEY, false);
        ed.ShowMap         = Settings.Get(EDITOR_MAP_KEY, false);

        /* A name the runtime no longer has is left alone: the editor keeps the
         * runtime's own theme and the menu marks what that is. */
        const theme = Settings.Get(EDITOR_THEME_KEY, "");
        if (EDITOR_THEMES.includes(theme)) ed.Theme = theme;
    }

    /*
     * The bottom panel, up on one of its pages or on the one it is on.  **The
     * one road up**, so the tick cannot disagree with the panel whatever asked
     * for it.
     *
     * Nothing here puts the room back: the panel is a plain `Visible`, and a
     * `Split` gives its room to the half that is left and hides its handle
     * while one half is away (`gtk_paned_size_allocate`, the one-child
     * branch).  `RightSplit` grows by its *start* half, so the console keeps
     * the height it had while it was gone -- measured, and the reason there is
     * no height kept here.
     */
    showConsole(page = -1) {
        if (page >= 0) ConsoleBox.Current = page;
        ConsoleBox.Visible = true;
        this.dressViewMenu();
    }

    foldConsole() {
        if (!ConsoleBox.Visible) return;

        ConsoleBox.Visible = false;
        this.dressViewMenu();
    }

    /* --- what happened to the file while it was open -----------------------
     *
     * A bar over the editor rather than a dialog: what it says is *there is a
     * newer version of this*, which is news and not a question -- and a modal
     * over an editor one is typing in would be the wrong shape for news. It is
     * a `Panel` wearing the theme's toolbar class and not a `GtkInfoBar`, which
     * GTK4 deprecated; a bar here is a box with a label and two buttons, which
     * is what that widget was.
     *
     * Shown for the tab on screen only: a file that changed in a tab one is not
     * looking at has nothing to interrupt, and the bar comes up when that tab
     * does.
     */
    showReloadBar() {
        const state = this.tabs.activeState();
        const gone  = state && state.goneFromDisk;
        const newer = state && state.changedOnDisk;

        ReloadBar.Visible = !!(gone || newer);
        if (!ReloadBar.Visible) return;

        LblReload.Text = gone
            ? Locale.Text("{0} is no longer on disk.", this.activeFile)
            : this.isDirty()
                ? Locale.Text("{0} changed on disk, and there are unsaved changes here.",
                              this.activeFile)
                : Locale.Text("{0} changed on disk.", this.activeFile);

        /* Nothing to take from a file that is gone. */
        BtnTakeDisk.Enabled = !gone;
    }

    /*
     * Taking the newer file. It replaces what is in the tab, so with unsaved
     * work it asks first -- the same words the rest of the IDE uses for losing
     * changes, and the same shape: veto now, act from the answer.
     */
    BtnTakeDisk_Click() {
        const name = this.activeFile;
        if (!name) return;

        if (!this.isDirty()) {
            this.tabs.takeFromDisk(name);
            return;
        }
        ConfirmForm.ask(
            Locale.Text("Reload"),
            Locale.Text("{0} changed on disk. Take the newer file and lose what is unsaved here?", name),
            Locale.Text("Reload without saving"),
            () => this.tabs.takeFromDisk(name));
    }

    /* Keeping what is open: the news has been read, and saying it twice for the
     * same change would make the bar something one closes without looking. */
    BtnReloadHide_Click() {
        const state = this.tabs.activeState();
        if (state) {
            state.changedOnDisk = false;
            state.goneFromDisk  = false;
            /* What is there now is what was kept over: only a later change is
             * news again. */
            this.tabs.wrote(state.name);
        }
        ReloadBar.Visible = false;
    }

    /* --- el portapapeles del disenador --------------------------------------
     *
     * **Only while designing**, and that is the whole of how these can carry
     * `Ctrl+C`/`Ctrl+V` at all: a code tab's editor answers those itself, and an
     * accelerator on an item that is *enabled* would take them away from it.
     * A disabled item loses its accelerator with it, which is the same
     * mechanism `Ctrl+F` uses on a form tab -- so `refresh()` deciding these is
     * not decoration, it is what keeps the text editor working.
     */
    MnuCut_Click()       { this.designer.cutSelection(); }
    MnuCopy_Click()      { this.designer.copySelection(); }
    MnuPaste_Click()     { this.designer.paste(); }
    MnuDuplicate_Click() { this.designer.duplicateSelection(); }

    /*
     * Complete now, which is the other half of a completion that also comes up
     * on its own: `Ctrl+Space` is the key every editor has for it, and having
     * the runtime able to ask without an item to ask from was an API with no
     * user. Enabled with a code tab and not otherwise -- the accelerator has to
     * be free for whatever else has the focus.
     */
    MnuComplete_Click() {
        if (this.Editor) this.Editor.ShowCompletion();
    }

    ActFind_Execute()   { this.finder.open(false); }
    MnuReplace_Click()  { this.finder.open(true); }
    MnuFindNext_Click() { this.finder.step(1); }
    MnuFindPrev_Click() { this.finder.step(-1); }

    /*
     * Find in project is a window of its own (`SearchForm`), not a mode of the
     * bar: what it has that a bar cannot hold is a result set. It opens on the
     * selection, the way `Ctrl+F` does, and falls back to whatever the bar was
     * last looking for -- so the two searches start from the same place without
     * being the same search.
     */
    MnuFindAll_Click() {
        const picked = this.Editor ? this.Editor.Selection : "";
        SearchForm.find(this, picked || FindText.Text);
    }

    /* --- disenador -------------------------------------------------------
     * Events go to the form that owns the control, so the handlers live here and
     * delegate to Designer.
     *
     * **And every one of them asks whether there is a designer first**, which
     * five of them did not. `ide.designer` is a name repointed at the active tab
     * and is `null` whenever that tab is not a form -- a code tab, a catalogue,
     * a document, or nothing open at all (`TabSet.placeContent`, whose own
     * comment says it: *"words for 'the active one', and `null` when there is
     * none"*). It reached the pointer anyway: moving the mouse over the form's
     * editor raised `TypeError: cannot read property 'mouseMove' of null` on
     * every motion, because `bta_emit` reports a handler's throw and the
     * program carries on, so nothing stopped it repeating.
     *
     * The question is asked of **`this.designer` and not of `this.designing`**,
     * and the difference is the whole of it: `designing` says the *mode*, and the
     * mode is what the pointer is delivered against, so a glass that is still
     * mapped on a tab that is no longer designing raises this with `designing`
     * false and a designer null. Asking the thing being dereferenced cannot be
     * wrong. `TitleBar_MouseDown` below asked the mode and had the same shape
     * waiting for it; `TabSet` nulls the canvas names with the designer now,
     * which is the other half. */

    Glass_MouseDown(x, y, button, ctrl) {
        if (this.designer) this.designer.mouseDown(x, y, button, ctrl);
    }

    /* The title bar is the form's, so clicking it selects the form -- which is
     * what the control tree's root does, and what a user who clicks the title bar
     * of a window is pointing at.  It is the only thing on the decoration that
     * answers: the buttons on it are a picture of the window's, and a preview
     * that could be minimised would be lying about what it is. */
    TitleBar_MouseDown() { if (this.designer) this.designer.select(null); }
    /* Shift suspends snapping to the guides, to nudge by a single pixel. */
    Glass_MouseMove(x, y, button, ctrl, shift) {
        if (this.designer) this.designer.mouseMove(x, y, shift);
    }
    Glass_MouseUp(x, y, button, ctrl) {
        if (this.designer) this.designer.mouseUp(x, y, button, ctrl);
    }

    Glass_DblClick(x, y) {
        if (this.designer) this.designer.dblClick(x, y);
    }

    /*
     * The two keys above are the window's and not the designer's, and they are
     * answered **before** the designer is asked about -- so they keep working on
     * a code tab, which is where they matter most.
     */
    Glass_KeyPress(key, ctrl, shift) {
        if (key === "w" && ctrl && !shift) {
            this.closeActiveTab();
            return true;
        }
        if (key === "Tab" && ctrl) {
            this.cycleTab(shift ? -1 : 1);
            return true;
        }
        if (!this.designer) return false;
        return this.designer.keyPress(key, ctrl, shift);
    }

    /* Adds another of the last type used: that is what Ctrl+Insert does, since
     * the palette already adds its own when pressed. */
    addFromPalette() {
        if (this.designer) this.designer.addControl(this.designer.tool);
    }

    /* A type dragged from the palette and dropped on the form. */
    Glass_Drop(type, x, y) {
        if (this.designer) this.designer.dropControl(type, x, y);
    }

    /*
     * The designer's context menus, on the canvas and on the control tree.
     * They carry no command of their own: each one is the button or the key
     * that already did it, reached from where the pointer is instead of from
     * across the window.
     *
     * **Which is now what the file says**, since they point at an `action`: the
     * commands they share with the toolbar have no names of their own here at
     * all. There used to be two extra sets -- `MnuCvDel`, `MnuTrDel` -- because
     * a menu item is exposed on the form by name and two widgets cannot both
     * own `MnuDel`. An item that points at a command is not one, so it needs no
     * name.  Renaming is two commands that read the same and are not -- the
     * canvas renames the selection (`ActRenameCtl`) and the tree renames the
     * row the pointer is on (`ActTrRename`); both are commands because each
     * form tab carries its own canvas and its own tree now.
     */
    ActRenameCtl_Execute() { this.renameSelectedControl(); }
    /* The pages of the page container the selection is in, or is: a page at
     * the end, the one before, the one after -- from the design bar, and the
     * first also from the canvas's menu. */
    ActAddPage_Execute()   { if (this.designer) this.designer.addPage(); }
    ActDesignReport_Execute() { if (this.designer) this.designer.designReport(); }
    ActPrevPage_Execute()  { if (this.designer) this.designer.stepPage(-1); }
    ActNextPage_Execute()  { if (this.designer) this.designer.stepPage(1); }
    ActTrRename_Execute() {
        if (this.designer) this.designer.tree.renameFromKey(this.WidgetTree.Key);
    }

    /* These two apply to the tree and not to a selection, so unlike the rest
     * they stay live with nothing selected. A form nested eight deep -- the
     * IDE's own is -- is what they are for. */
    ActTrExpand_Execute()   { if (this.WidgetTree) this.WidgetTree.ExpandAll(); }
    ActTrCollapse_Execute() { if (this.WidgetTree) this.WidgetTree.CollapseAll(); }
    ActTrClearFilter_Execute() { if (this.TreeFind) this.TreeFind.Text = ""; }

    /* The canvas has no key to rename by, so the menu is where it lives.  Named
     * for what it renames, since the file has a rename of its own. */
    renameSelectedControl() {
        const control = this.designer.selected;
        if (control) this.designer.tree.renameFromKey(control.Name);
    }

    /*
     * **Three commands, and each is written once.** Each of these was four
     * handlers -- the toolbar button, the Edit menu, the canvas menu and the
     * tree menu -- and their availability was computed in *two files with two
     * different expressions*: `Designer.refresh` said `selection.length > 0`
     * and `MainForm.refresh` said `design && designer.selected !== null`.
     * Whether those agreed was not answerable by reading either one.
     */
    ActDelCtl_Execute()   { this.designer.deleteSelected(); }
    ActRaise_Execute()    { this.designer.restack(true); }
    ActLower_Execute()    { this.designer.restack(false); }
    ActToFront_Execute()  { this.designer.restackAll(true); }
    ActToBack_Execute()   { this.designer.restackAll(false); }

    /* --- menu ------------------------------------------------------------
     * The items duplicate the toolbar on purpose: the menu is what carries the
     * accelerators, and what shows them. */

    MnuNewProject_Click()   { this.newProject(); }
    ActNewForm_Execute()    { this.newForm(); }
    MnuNewComponent_Click() { this.newComponent(); }
    MnuNewModule_Click()    { this.newModule(); }
    MnuNewConnection_Click() { this.newConnection(); }
    MnuCloseTab_Click()   { this.closeActiveTab(); }
    MnuRename_Click()     { this.renameSelectedFile(); }
    MnuDelete_Click()     { this.deleteSelectedFile(); }

    /* The index comes from the entry chosen; the list may have changed in
     * between (opening another project reorders it), so it is validated. */
    /* The event chosen, by index: the label carries a mark, so it is not the
     * name to dispatch on.  Validated, because the selection may have changed. */
    MnuHandler_Click(index) {
        const event   = (this.handlerEvents || [])[index];
        const control = this.designing ? this.designer.selected : null;
        if (event && control) this.openHandler(control.Name, event);
    }

    /*
     * --- F1 -----------------------------------------------------------------
     *
     * The reference, opened at whatever is being pointed at. Three answers, in
     * the order the question is usually being asked:
     *
     *   a control is selected     its class's page
     *   the editor has the focus  the word the cursor is on -- `File.Load` opens
     *                             `File` and lands on `Load`
     *   neither                   the index
     *
     * Everything about *showing* it is `HelpForm`'s; what is here is only which
     * page, which is the one question this form can answer and that one cannot.
     */
    MnuReference_Click() {
        /* What describes a name when no package is beside this build. */
        HelpForm.source = this.completion;

        const at = this.helpTopic();

        /* A page of the reference package, when it is installed beside this
         * build... */
        if (at && at.page) {
            HelpForm.open(at.page, at.member);
            return;
        }
        /* ...and the same topic built from the runtime when it is not: the
         * members and their descriptions are in the runtime, so the help
         * works with nothing installed but what is running. */
        if (at && at.name) {
            const topic = this.completion.reference(at.name, at.member);
            if (topic) {
                HelpForm.openTopic(topic);
                return;
            }
        }

        const root = HelpForm.root();
        if (root) {
            HelpForm.open(Path.Join(root, "README.md"));
            return;
        }
        /* No package: the index the runtime builds, which is the help that is
         * always there. */
        HelpForm.openIndex();
    }

    /* What F1 is about -- `{ name, member, page }` with the page `""` when the
     * package has none -- or `null` for *the reference itself*. */
    helpTopic() {
        const control = this.designing ? this.designer.selected : null;

        if (control) {
            /* The tree's own answer, which knows a stand-in from a control: a
             * component's name has no page here, and the generated topic is
             * what describes it. */
            const type = this.designer.tree.typeOf(control);
            const grid = this.designer ? this.designer.grid : null;
            return { name: type, member: grid ? grid.currentProperty() : "",
                     page: HelpForm.pageFor(type) };
        }

        const word = this.wordAtCursor();
        if (!word) return null;

        /* A handler is named after the event it answers: `Btn_Click` is `Click`
         * on the control named `Btn`, and that is what F1 should describe. */
        const under = word.indexOf("_");
        if (under > 0 && word.indexOf(".") < 0) {
            const type = this.completion.typeOf(word.slice(0, under));
            if (type)
                return { name: type, member: word, page: HelpForm.pageFor(type) };
        }

        /* `File.Load` is a page and a member; `TableView` is a page. */
        const dot  = word.indexOf(".");
        const name = dot > 0 ? word.slice(0, dot) : word;
        return { name, member: dot > 0 ? word.slice(dot + 1) : "",
                 page: HelpForm.pageFor(name) };
    }

    /* The word the caret is in, as a name: letters, digits and the dot that
     * joins an object to one of its members. `""` where there is no editor or
     * nothing under the cursor. */
    wordAtCursor() {
        const editor = this.Editor;
        if (!editor || !editor.Visible) return "";

        const line = (editor.Text.split("\n")[editor.Line - 1] || "");
        const at   = Math.max(0, Math.min(line.length, editor.Column));

        let from = at, to = at;
        const part = (c) => c !== undefined && new Regex(/[\w.]/).IsMatch(c);

        while (from > 0 && part(line[from - 1])) from--;
        while (to < line.length && part(line[to])) to++;

        return new Regex(/^\.+|\.+$/g).Replace(line.slice(from, to), "");
    }

    /* F12. Everything about *which* definition is `Navigator`'s; what is here
     * is the key, the way `MnuReference_Click` is F1's and nothing more. */
    MnuGoto_Click() { this.navigator.go(); }

    /*
     * Shift+F12, F12's other half: *where else is this name*.
     *
     * The word is taken the way the completion and F12 take it -- the tail of a
     * dotted name, because `this.greet` is a use of `greet` -- and the search
     * and the window are `Refactor`'s and `RefsForm`'s. A key that silently
     * does nothing is indistinguishable from one that is not bound, so no word
     * under the cursor is a line in the log.
     */
    MnuFindRefs_Click() { this.findReferences(); }

    findReferences() {
        const word = this.wordAtCursor();
        const name = word.includes(".") ? word.slice(word.lastIndexOf(".") + 1)
                                        : word;
        if (!name) {
            this.log(`${Locale.Text("Put the cursor on a name first.")}\n`);
            return null;
        }
        return RefsForm.show(this, name);
    }

    /*
     * Shift+F6, and the same question asked to write.
     *
     * The prompt comes first and the list second, which is the opposite of
     * `RefsForm`'s button: here one has decided to rename and wants the field,
     * and what the window shows afterwards is what moved. `renameSymbolPrompt`
     * is kept the way `renamePrompt` is -- so a test can drive the field and
     * the button rather than the callback behind them.
     */
    MnuRenameSymbol_Click() { this.renameSymbol(); }

    renameSymbol() {
        const word = this.wordAtCursor();
        const name = word.includes(".") ? word.slice(word.lastIndexOf(".") + 1)
                                        : word;
        if (!name) {
            this.log(`${Locale.Text("Put the cursor on a name first.")}\n`);
            return null;
        }

        this.renameSymbolPrompt = AskForm.prompt(
            Locale.Text("Rename symbol"), Locale.Text("New name:"), name,
            (newName) => {
                /* The caret says which binding a local means; a name alone
                 * cannot tell `total` in this method from `total` in the next. */
                const where = Path.IsExtension(this.activeFile || "", "js") &&
                              this.Editor
                    ? { file: this.activeFile, at: this.Editor.Offset } : null;
                const done = this.refactor.rename(name, newName, where);
                if (done.Refused) {
                    Message.Error(done.Refused);
                    return;
                }
                this.log(Locale.Plural("{1} -> {2}: {0} reference in {3} files\n",
                                        "{1} -> {2}: {0} references in {3} files\n",
                                        done.Moved, name, newName, done.Files.length));
                RefsForm.show(this, newName);
            });
        return this.renameSymbolPrompt;
    }

    /*
     * --- debugging ----------------------------------------------------------
     *
     * Everything about *what* happens is `Debugger`'s; these are the keys.
     * *Debug* is also *Continue*, the way F5 is in every environment since
     * Visual Basic: what one presses to get going is the same whether it has
     * started or not.
     */
    /* Commands, so the Debug menu, its keys and the buttons over the debug
     * page are one thing each: a person coming from a debugger with a toolbar
     * looks for the buttons, and the menu was the only place they were. */
    ActDebug_Execute()      { this.debugger_.start(); }
    ActPause_Execute()      { this.debugger_.pause(); }
    ActStepInto_Execute()   { this.debugger_.step("into"); }
    ActStepOver_Execute()   { this.debugger_.step("over"); }
    ActStepOut_Execute()    { this.debugger_.step("out"); }
    ActRunTo_Execute()      { this.debugger_.runToCursor(); }
    MnuBreakpoint_Click() { this.debugger_.toggle(); }
    /* The condition and the message of the breakpoint under the caret: one
     * dialog because they are one question, and the runtime has carried both
     * since conditions and logpoints were built. */
    MnuBreakpointProps_Click() { this.debugger_.editBreakpoint(); }

    /* The Breakpoints page: the tick switches one, a double click goes to it,
     * and the bar removes one, switches all, or removes all. */
    BreakView_CellEdit(row, column, text) {
        return column === 0 ? this.debugger_.ticked(row, text) : text;
    }
    BreakView_Activate()    { this.debugger_.goToBreakpoint(BreakView.Index); }
    BtnBpRemove_Click()     { this.debugger_.removeBreakpoint(BreakView.Index); }
    BtnBpToggleAll_Click()  { this.debugger_.toggleAll(); }
    BtnBpClear_Click()      { this.debugger_.removeAll(); }

    /* Stopping where a throw happens, which is **every** throw and not only the
     * ones nobody catches: whether something above will catch it is not a
     * question the engine can answer at the moment it is raised. */
    MnuStopThrow_Click() { this.debugger_.stopOnThrow(this.MnuStopThrow.Value); }

    /* The immediate box: Enter answers, the button keeps the question. */
    TxtImmediate_Activate() {
        this.debugger_.ask(TxtImmediate.Text.trim());
    }

    /*
     * The button's enabled state is `refresh`'s, and `refresh` runs on a tab
     * change or a run state -- not on a keystroke in this box. So a box typed
     * into while stopped left *Watch* grey until something else refreshed the
     * window, and clicking it did nothing. The two lines that follow are the
     * same answer `refresh` gives, at the moment the answer changes.
     */
    TxtImmediate_Change() {
        BtnWatch.Enabled = TxtImmediate.Text.trim() !== "";
    }

    BtnWatch_Click() {
        if (this.debugger_.watch(TxtImmediate.Text.trim())) {
            TxtImmediate.Text = "";
            BtnWatch.Enabled = false;
        }
    }

    /* A row of the values: a watch comes off, a value is changed. */
    LocalList_Activate() { this.debugger_.activated(LocalList.Index); }

    /* A frame of the stack chosen: go to its line, and show *its* values. */
    StackList_Select() { this.debugger_.showFrame(StackList.Index); }

    /*
     * --- git ----------------------------------------------------------------
     *
     * Everything that runs one is `Git`; these are the commands. Asking
     * again is explicit rather than on a timer: a repository changes because
     * somebody did something, and a tree that redrew itself every few seconds
     * would move under the pointer.
     */
    MnuGitRefresh_Click() { this.refreshGit(); }

    /*
     * *Changes* is the side panel's page: the list, the ticks and the commit
     * box already live there. The tab is the history and a chosen file's diff,
     * so opening it for *Changes* would be a second list where one exists.
     */
    MnuGitChanges_Click() { this.showSideByName(Locale.Text("Changes")); }

    /* The side panel is the one place a view is chosen, whichever menu asked:
     * the two Git entries are *show Changes* and *show History*, and the diff
     * is opened by the row chosen in either. */
    showSideByName(name) {
        const at = this.sideViews().findIndex((v) => v.text === name);
        if (at < 0) return;

        CmbView.Index = at;
        this.showSideView(at);
        this.unfoldSide();
    }

    /*
     * A repository where there was none.
     *
     * Asked first, because it writes to the project's directory and a `.git`
     * appearing in a tree somebody did not ask for is the kind of surprise this
     * IDE does not spring. What it does not do is commit anything: what to put
     * in the first commit is the programmer's question, and the Changes window
     * is where it is answered.
     */
    MnuGitInit_Click() {
        ConfirmForm.ask(Locale.Text("Start a repository"),
                        Locale.Text("Create a git repository in {0}?", this.project),
                        Locale.Text("Create"),
                        () => {
                            const r = this.git.run(["init"]);
                            this.log(r.said ? `${r.said}\n` : "");
                            this.git.forget();
                            this.refreshGit();
                            this.listFiles();
                        });
    }

    /*
     * A file was written, so what git says about the project is older than the
     * project is.
     *
     * The tree's `[M]`, the counts in the status bar and the Changes page all
     * come from one `git status`, and without this they answered about the file
     * as it was before the save -- which is the moment somebody is most likely
     * to look at them. It is deliberately **not** `refreshGit`: the branches and
     * the distance from the remote cannot change because a buffer was written,
     * and a save is not the place to spend four child processes.
     */
    afterSave() {
        /* **The snapshot follows the save, not the next tick.** It was left
         * to the autosave timer, so an IDE that died within its thirty
         * seconds of a save offered, on the next open, to "recover" a form
         * older than the file it had just written -- examples/sheets, saved
         * and then killed. `snapshot` writes what is still dirty, or with
         * nothing dirty takes the file away (an unanswered offer excepted). */
        if (this.recovery) this.recovery.snapshot();
        if (!this.git.available || !this.project) return;

        this.git.refreshStatus();
        this.git.markTree();
        this.changes.reload();
        if (this.gitTab) this.gitTab.refresh();
    }

    refreshGit() {
        this.git.refresh();
        this.git.markTree();
        this.changes.reload();
        this.history.reload();
        if (this.gitTab) this.gitTab.reload(true);
        this.showBranches();
        this.refresh();
    }

    /*
     * The branches, in the two menus that list them.
     *
     * Filled **here** and not in `refresh()`, which runs on every keystroke and
     * every selection: asking git costs a child process, and the branches change
     * when somebody does something rather than continuously. It is the same
     * reason `refreshGit` exists at all.
     */
    showBranches() {
        const on   = this.git.isRepo;
        const all  = on ? this.git.branches() : [];
        const here = this.git.branchName;

        /* The current one is marked and stays in the list: a list that dropped
         * it would make *where am I* a question with no answer on screen. */
        this.branchNames = all;
        this.MnuGitBranch.Items = all.length
            ? all.map((n) => (n === here ? `${BRANCH_HERE}${n}` : `${BRANCH_OTHER}${n}`))
            : [Locale.Text("(no branches yet)")];

        /* Deleting is the other list, and the one you are standing on is not in
         * it: git refuses that anyway, and offering it is offering an error. */
        this.dropNames = all.filter((n) => n !== here);
        this.MnuGitDropBranch.Items = this.dropNames.length
            ? this.dropNames.slice()
            : [Locale.Text("(no other branch)")];

        this.MnuGitBranch.Enabled     = on && all.length > 0;
        this.MnuGitDropBranch.Enabled = on && this.dropNames.length > 0;

        /* Where am I, on the toolbar beside Pull and Push: a branch name is not a
         * label until somebody has been asked, so it is set here with the lists. */
        LblBranch.Text    = on && here ? here : "";
        LblBranch.Visible = on && !!here;
    }

    /*
     * Moving to another branch.
     *
     * Saved first -- the Run and Export precedent: never operate on something
     * other than what is on screen, and a checkout with an unsaved buffer is a
     * file whose two versions are both wrong. Asked first as well when git says
     * there is something uncommitted, because a switch can refuse halfway and
     * leave the worktree spread across two branches.
     *
     * What happens to the files afterwards is not this method's problem: each
     * open tab watches its own file and the reload bar is what a file changing
     * underneath already looks like. That is the case those were written for.
     */
    MnuGitBranch_Click(index) {
        const name = (this.branchNames || [])[index];
        if (!name || name === this.git.branchName) return;

        this.saveAllDirty();

        const dirty = this.git.staged + this.git.changed;
        if (!dirty) return this.switchBranch(name);

        this.branchAsk = ConfirmForm.ask(
            Locale.Text("Switch branch"),
            Locale.Plural("There is {0} change here. Switching keeps it, unless the two branches disagree about the same file.",
                          "There are {0} changes here. Switching keeps them, unless the two branches disagree about the same file.",
                          dirty),
            Locale.Text("Switch"),
            () => this.switchBranch(name));
    }

    switchBranch(name) {
        const r = this.git.switchTo(name);

        this.log(r.said ? `${r.said}\n` : "");
        this.refreshGit();
        this.listFiles();
    }

    MnuGitNewBranch_Click() {
        /* Kept the way `columnEditor` is: a modal dialog is a window with no
         * other reference, and a test has to reach the one that is open. */
        this.branchAsk = AskForm.prompt(Locale.Text("New branch"), Locale.Text("Called"), "",
                       (name) => {
                           const r = this.git.newBranch(name.trim());
                           this.log(`${r.said}\n`);
                           this.refreshGit();
                           this.listFiles();
                       });
    }

    /*
     * Deleting one, which git refuses when it would lose commits -- and the
     * refusal is shown rather than worked around. `-D` is not offered: it would
     * be offering to ignore the one check that matters, and somebody who means
     * it has the Terminal tab.
     */
    MnuGitDropBranch_Click(index) {
        const name = (this.dropNames || [])[index];
        if (!name) return;

        this.branchAsk = ConfirmForm.ask(
            Locale.Text("Delete a branch"),
            Locale.Text("Delete {0}? Anything committed only there would be refused rather than lost.", name),
            Locale.Text("Delete"),
            () => {
                const r = this.git.deleteBranch(name);
                this.log(`${r.said}\n`);
                this.refreshGit();
            });
    }

    MnuGitLog_Click() { this.showSideByName(Locale.Text("History")); }

    MnuGitOpen_Click() {
        const state = this.tabs.openTabs.get("git:tab");
        const view  = state && state.git;
        if (view) view.openCurrentFile();
    }

    /*
     * --- the Changes page of the side bar -----------------------------------
     *
     * The handlers are one line each and the decisions are all in
     * `Changes`: this is the wiring between a control and a method, which
     * is what a `.form` and its class are for.
     */
    ChangeTable_Select()   { this.changes.say(); }
    ChangeTable_Activate() { this.changes.show(); }

    /* The tick of a file row, which is staging or unstaging it: the answer is
     * what the cell keeps, so a refused one stays where it was. A branch's tick
     * is locked and never gets here. */
    ChangeTable_CellEdit(row, column, text) { return this.changes.ticked(row, text); }

    TxtCommit_Change() { this.changes.say(); }

    /*
     * The box is a text editor, so Enter writes a line and **the button is the
     * way to commit**. Ctrl+Enter is not offered: a `GtkTextView` consumes
     * Return -- measured, with the plain key and with Ctrl -- so no `KeyPress`
     * handler hears it, and a control's `Shortcut` does not fire while a text
     * view has the focus either, measured with `F5` which nothing consumes.
     * The measurement is in `docs/agents/widgets.md`.
     */
    BtnChCommit_Click() { this.changes.commit(); }

    MnuChDiff_Click()    { this.changes.show(); }
    MnuChOpen_Click()    { this.changes.open(); }
    MnuChDiscard_Click() { this.changes.discard(); }
    MnuChIgnore_Click()  { this.changes.ignore(); }
    MnuChAll_Click()     { this.changes.stageAll(); }


    /*
     * --- the remotes --------------------------------------------------------
     *
     * The three that talk to somebody else's server, and the only git here that
     * is not a question answered in milliseconds. They go through `Exec` into
     * the log pane -- the `Runner` mould -- so the IDE stays usable while they
     * take as long as the network does, and Stop reaches them.
     *
     * **None of them can ask for a password.** A prompt with no terminal to
     * show it is a child waiting forever with nothing on screen saying why, so
     * the environment tells git and ssh to fail instead. What comes back is a
     * line in the log, and the Terminal tab is one click away for somebody who
     * needs to answer like a person.
     */
    MnuGitFetch_Click() { this.git.fetch(() => this.refreshGit()); }

    /*
     * Pull saves first, the way Run and Export and a branch switch do: never
     * operate on something other than what is on screen. `--ff-only`, so a pull
     * that would need a merge stops and says so rather than opening an editor
     * for a commit message inside a child nobody is looking at.
     */
    ActGitPull_Execute() {
        this.saveAllDirty();
        this.git.pull((ok) => {
            this.refreshGit();
            /* The worktree may be another one now, and the open tabs are already
             * watching their own files -- this is the tree catching up. */
            if (ok) this.listFiles();
        });
    }

    ActGitPush_Execute() { return this.git.push(() => this.refreshGit()); }

    /*
     * Cloning, which is the one git command that runs where there is no project.
     *
     * Asked in two steps because it needs two answers -- where from and where to
     * -- and the folder is asked with the desktop's own chooser rather than a
     * path typed into a box. What lands is opened as a project, which is what
     * somebody cloning one wanted; a clone of something that is not a Bintana
     * project opens anyway and says it has no `project.btp`, which is the
     * sentence `openProject` already has.
     */
    MnuGitClone_Click() {
        this.leaveProject(() => {
            this.cloneAsk = AskForm.prompt(
                Locale.Text("Clone a repository"), Locale.Text("From"), "",
                (url) => this.cloneFrom(url.trim()));
        });
    }

    cloneFrom(url) {
        if (!url) return;

        Dialog.OpenFolder(Locale.Text("Clone into"),
                            { Folder: Environment.HomeDirectory },
                            (into) => this.cloneInto(url, into));
    }

    /*
     * The name git would give it, which is what a person expects to find: the
     * last piece of the URL without its `.git`. Worked out here rather than left
     * to git because the IDE has to know what to open afterwards, and refusing a
     * destination that exists is better than letting git refuse it -- the answer
     * arrives before anything runs.
     */
    cloneInto(url, into) {
        const name  = Path.Stem(new Regex(/\/+$/).Replace(url, "", 1));
        const where = Path.Join(into, name);

        if (File.Exists(where)) {
            Message.Error("{0} already exists.", where);
            return;
        }

        this.git.clone(url, where, (ok) => {
            this.refreshGit();
            /* **Asked again**: the question before the URL was about the tabs as
             * they were then, and a clone takes as long as it takes -- what was
             * typed meanwhile was thrown away without a word. */
            if (ok) this.leaveProject(() => this.openProject(where));
        });
        this.refresh();
    }

    /*
     * Ctrl+Shift+O, and Ctrl+L on the same command: the methods of the file as a
     * list, or a line number.  `SymbolForm` filters and hands back a line; which
     * methods there are is `Navigator.symbols`, which is where the one regular
     * expression that knows what a declaration looks like lives.
     */
    MnuGotoSymbol_Click() {
        if (!this.Editor) return;

        const text = this.Editor.Text;

        /* Kept the way `columnEditor` is: a modal dialog is a window with no
         * other reference, and a test has to be able to reach the one that is
         * open. */
        this.symbolPicker =
            SymbolForm.go(this.navigator.symbols(text), text.split("\n").length,
                          (line) => {
                              this.Editor.GotoLine(line);
                              this.Editor.SetFocus();
                          });
    }

    /*
     * Ctrl+T: every declaration the project holds -- classes and top-level
     * functions included, where `Ctrl+Shift+O` is the file on screen. Read on
     * every press and not indexed, which is `Navigator.projectSymbols`'s bargain
     * and the same one F12 makes.
     */
    MnuGotoProjectSymbol_Click() {
        if (!this.project) return;

        this.symbolPicker =
            SymbolForm.goProject(this.navigator.projectSymbols(),
                                 (symbol) => this.navigator.showCode(symbol));
    }

    MnuRecent_Click(index) {
        const dir = this.recent[index];
        if (dir) this.leaveProject(() => this.openProject(dir));
    }


    ActSave_Execute()    { this.save(); }
    ActSaveAll_Execute() { this.saveAllDirty(); }
    MnuQuit_Click()   { if (!this.confirmQuit()) this.quit(); }

    ActRun_Execute()     { this.run(); }
    /* One Stop for both: whichever of the two started a child, this is what
     * ends it -- a second button for "stop the one being debugged" would be a
     * second answer to a question with one. It is a command, so the toolbar,
     * the Run menu and the debug bar are that one Stop. */
    ActStop_Execute()   { this.stopRun(); }

    /* A tick, and the runtime has already moved it: what is left is remembering
     * it. What it does is one argument to `bintana` -- see `Runner`. */
    MnuStrict_Click(on) { this.runner.chose(on); }

    /*
     * Which configuration this project runs with. A radio item, so the runtime
     * has already moved the mark and hands over the entry that was chosen; what
     * is left is writing it down, which is `Launch`'s -- it is yours and
     * per project, not the project's.
     */
    MnuLaunch_Click(index, text) {
        this.launch.choose(text);
        this.refresh();
    }

    MnuLaunchEdit_Click() { this.editLaunch(); }

    stopRun() {
        this.runner.stop();
        this.debugger_.stop();
        this.tests.stop();
        /* A fetch over a slow link is a child like any other, and Stop is the
         * one button that ends whichever of them is going. */
        this.git.stop();
    }

    /* Undo is split by mode, so Ctrl+Z does not steal the text editor's undo
     * when the editor is what is on screen. */
    ActUndo_Execute() {
        if (this.designing) this.designer.undo();
        else                this.Editor.Undo();
        this.refresh();
    }

    ActRedo_Execute() {
        if (this.designing) this.designer.redo();
        else                this.Editor.Redo();
        this.refresh();
    }

    /* The reindenter, over the selection when there is one and the whole file
     * otherwise. The runtime owns the rule; the IDE only offers the gesture. */
    ActFormat_Execute() {
        if (this.Editor && !this.Editor.ReadOnly &&
            FORMAT_LANGUAGES.includes(this.Editor.Language))
            this.Editor.Format();
        this.refresh();
    }

    MnuAdd_Click()   { this.addFromPalette(); }

    /*
     * The form open in the active tab, run the way somebody else will see it:
     * another language, a larger text, the other theme, the other direction.
     * See `PreviewForm`.
     */
    MnuPreview_Click() {
        const form = this.formOf(this.activeFile);
        if (!form) {
            Message.Warning("Open a form to preview it.");
            return;
        }
        const name = this.qualifiedName(form);
        const dir  = Path.Join(this.project, "po");
        const langs = File.Exists(dir)
            ? Directory.List(dir, "*.po").map((f) => new Regex(/\.po$/).Replace(f, "", 1)).sort()
            : [];
        this.previewDialog = PreviewForm.ask(name, langs,
                                             (look) => this.runner.preview(name, look));
    }

    /*
     * The menu bar of the form being designed.  The board shows it -- a preview
     * built out of ordinary widgets, which is `MenuBar` -- but a menu is a
     * model wired to actions and not a tree of widgets to drag, so what reorders
     * and renames is this dialog, on the spec.
     *
     * Reached from the Form menu, from Ctrl+M, and from a double or right click
     * on the bar itself.
     */
    MnuMenus_Click() {
        if (!this.designing) {
            Message.Warning("Open a form's design to edit its menus.");
            return;
        }
        /* Kept so the editor can be reached while it is open -- which is what
         * lets a test drive it, and the IDE close it if the form goes away. */
        this.menuEditor = MenuForm.edit(
            this.designer.menus(),
            (spec, renames) => this.designer.setMenus(spec, renames),
            (name) => this.openHandler(name, "Click"));
    }

    /*
     * The commands of the form being designed -- what a button's and a menu
     * item's `Action` point at, and what the property grid's `Action` row
     * offers. The same shape as the menus: a dialog on the spec, kept while it
     * is open so a test can drive it.
     */
    MnuEditCommands_Click() {
        if (!this.designing) {
            Message.Warning("Open a form's design to edit its commands.");
            return;
        }
        this.actionEditor = ActionForm.edit(
            this.designer.actions(),
            this.designer.actionContext(),
            (spec, renames) => this.designer.setActions(spec, renames),
            (name) => this.openHandler(name, "Execute"));
    }
    /* Aligns against the last control touched, which is the convention. */
    ActAlignLeft_Execute()   { this.designer.align("left"); }
    ActAlignRight_Execute()  { this.designer.align("right"); }
    ActAlignTop_Execute()    { this.designer.align("top"); }
    ActAlignBottom_Execute() { this.designer.align("bottom"); }
    ActAlignCentreH_Execute() { this.designer.align("centreH"); }
    ActAlignCentreV_Execute() { this.designer.align("centreV"); }
    ActCentreInForm_Execute() { this.designer.centreIn(); }
    ActSameWidth_Execute()   { this.designer.align("width"); }
    ActSameHeight_Execute()  { this.designer.align("height"); }

    /* Sharing out the gap needs three: two are already at the ends. */
    ActSpreadH_Execute() { this.designer.distribute("h"); }
    ActSpreadV_Execute() { this.designer.distribute("v"); }
    ActArrange_Execute() { this.designer.arrangeSelection(); }

    /*
     * The order Tab takes the controls of a container in -- Delphi's *Edit >
     * Tab Order...*, in the Form menu because that is the menu about the form
     * being designed.
     *
     * Kept while it is open for the same reason the menu editor and the symbol
     * picker are: so a test can drive the dialog the menu opened rather than
     * the method under it.
     */
    ActTabOrder_Execute() {
        if (!this.designing) {
            Message.Warning("Open a form's design to edit its tab order.");
            return;
        }
        this.tabOrderForm = TabOrderForm.open(this);
    }

    /*
     * The version, and the binary it is running on.  Kept while it is open for
     * the same reason the menu editor is: so a test can drive the dialog the
     * menu opened, rather than the method under it.
     *
     * **The application's about box, not one of the IDE's own**: `AboutBox`
     * in `lib/dialog` is what every program shows, and this was `AboutForm`
     * until the library existed.  The binary is the one thing the IDE asks for
     * that a program usually does not (`BINTANA=/other/bintana` is a habit
     * here, and `bintana ide` is whatever the PATH found).  The prose is passed
     * as literals so the extractor finds it here, and the name is "Bintana"
     * rather than `Application.Name`'s "Bintana IDE", which is the project's.
     */
    MnuAbout_Click() {
        this.about = AboutBox.Show({
            Title: Locale.Text("About Bintana"),
            Name: "Bintana",
            Version: Application.Version
                ? Locale.Text("Version {0}, on Bintana {1}",
                              Application.Version, Runtime.Version)
                : Locale.Text("On Bintana {0}", Runtime.Version),
            Icon: "applications-engineering-symbolic",
            Summary: Locale.Text("A RAD environment in the spirit of Visual Basic and Gambas: QuickJS embedded in a GTK4 runtime. The IDE is written in Bintana and runs on it with no privileges of its own."),
            Copyright: Locale.Text("Copyright © 2026 Matias De lellis — MIT License"),
            Executable: true,
        });
    }
}
