/*
 * The form designer: the canvas, and what a gesture on it means.
 *
 * It edits real controls, not a drawing of controls: Surface holds the actual
 * widgets of the .form, and Glass is a transparent layer on top that keeps the
 * mouse -- which is why clicking a Button selects it instead of pressing it.
 *
 * Events are dispatched to the form that owns the control (MainForm), so the
 * handlers live there and delegate here.
 *
 * What this file is left with is the canvas: what is selected, what a drag or a
 * key does to it, how a control is added and named, the undo history, and
 * reading and writing the `.form`.  The panels around it each have a class of
 * their own, and each drives the widget of the tab's own page (`Workspace`):
 *
 *   Chrome         what is drawn *over* the form -- outline, handles, guides
 *   ControlTree    what the form is made of, as a tree
 *   PropertyGrid   what one property of the selection is worth
 *   Palette        what can be added
 *   Events         what the selection raises, and which handlers are written
 */
"use strict";

/*
 * Which event a double click opens is **asked of the control**, not looked up
 * here.  `EventNames()` answers most-derived first, so its head is the event the
 * control is really about -- `Click` for a Button, `Change` for a TextBox -- and
 * for something that raises none of its own it is Widget's `MouseDown`, which is
 * exactly what the table this replaced used as its fallback.
 *
 * That table was fifteen types written by hand, and five controls were missing
 * from it: `ColorButton`, `FontButton`, `Notebook`, `Switcher` and `RowList` all
 * double-clicked into a mouse handler nobody wanted. Which is the whole argument
 * for the runtime publishing what it knows -- the list could only ever be as
 * current as whoever last added a control remembered to be.
 */

export const GRID = 4;                 // moves snap to this grid
/* How far a control that would land on top of another is shifted -- a paste and
 * a palette press both do it, and the number is the same question both times:
 * far enough to see there are two. */
const PASTE_STEP = 12;
/* The controls whose Text is what the person types, not a caption: a new one
 * starts empty instead of reading its own name (`newControl`). */
const VALUE_TEXT = ["TextBox", "TextEditor", "SourceEditor"];

/*
 * What `arrangeSelection` tells `Arrange` about a control: a view of something
 * takes the room along its box, and a field the room across its row. Class
 * names, because a box cannot tell a list from a label by its rectangle.
 */
const ARRANGE_GROWS  = ["TextEditor", "SourceEditor", "TableView", "TreeView", "ListBox",
                        "RowList", "Scroller", "DrawingArea", "Picture", "Video", "Terminal",
                        "Notebook", "Split", "Switcher", "Flow"];
const ARRANGE_FIELDS = ["TextBox", "ComboBox", "SpinBox", "DecimalBox", "DatePicker", "Slider",
                        "ProgressBar", "LevelBar"];

function topLeft(items) {
    const x = Math.min(...items.map((it) => it.x));
    const y = Math.min(...items.map((it) => it.y));
    return { x, y };
}

/* The node by that name in a `.form` tree, at any depth. */
function findNode(nodes, name) {
    for (const n of nodes || []) {
        if (n.name === name) return n;
        const deeper = findNode(n.children, name);
        if (deeper) return deeper;
    }
    return null;
}

const FORM_MIN         = 40;    // px: a form smaller than this cannot be aimed at
const MIN_SIZE = 12;

/*
 * How many rows a list draws for its design-time item when the node does not
 * say, and the most it will draw when it does.
 *
 * Three, because what a drawn list answers is *how tall a row is and where the
 * next thing starts*, and the second row is what proves the first was a row and
 * not the whole list. Android's editor draws ten; ten of anything here is a
 * scroll, and a list that scrolls in the designer hides the form under it.
 */
/* The mark on a component that draws nothing one can recognise. Square, and
 * small enough to leave the type beside it in a box drawn at a component's own
 * size -- which for the smallest of them is a row 30 tall. */
const STANDIN_ICON = 16;

export const PREVIEW_ROWS = 3;
const PREVIEW_MAX  = 20;

/* A control the IDE cannot build: a component of the project, whose class lives
 * in the project's process and not in this one. */
const STANDIN_BG    = "#d0cfcc";

/* All a stand-in has: the designer places it and names it, and the component
 * itself owns everything else. */
export const STANDIN_PROPS = ["Name", "X", "Y", "Width", "Height"];
/*
 * What surrounds the board.  A `Background` and not a class, which is the
 * exception this project reserves for what a stylesheet cannot say: there is no
 * class in the theme for "the space around a drawing board", and the IDE ships
 * no app.css of its own.  Alpha over whatever is behind, so it darkens the same
 * on a light theme and on a dark one.
 */
const OUTSIDE_COLOR = "rgba(0,0,0,0.13)";

/* How close an edge has to be to snap to another control's. */
const GUIDE_SNAP = 5;

/* How far a press on a tab has to travel before it moves the page container
 * instead of only showing that page. */
const TAB_DRAG = 4;

/* The form properties that change how its surface looks or lays out, which the
 * canvas has to wear for the grid and the drawing to say one thing. */
const FORM_LOOK = ["Spacing", "Homogeneous", "Background",
                   "Foreground", "Font", "FontScale", "Border", "Radius", "Shadow",
                   "Opacity"];

/* What a fresh control answers, asked once of one. */
let lookDefaults = null;
function formLookDefault(key) {
    if (!lookDefaults) {
        const fresh = Widget.New("Panel");
        lookDefaults = {};
        for (const k of FORM_LOOK.concat("Padding")) lookDefaults[k] = fresh[k];
        fresh.Delete();
    }
    return lookDefaults[key];
}

/* A `Padding` as CSS spells it -- one to four sizes -- as the four sides. */
function paddingSides(v) {
    const n = new Regex(/[\s,]+/).Split(String(v === undefined || v === null ? "" : v))
        .filter((x) => x !== "").map((x) => Number.parseFloat(x) || 0);
    if (n.length === 0) return { t: 0, r: 0, b: 0, l: 0 };
    const [t, r = t, b = t, l = r] = n;
    return { t, r, b, l };
}

/* Four sides as a `Padding` string, in CSS's order. */
function sidesText(s) {
    return `${s.t} ${s.r} ${s.b} ${s.l}`;
}

/*
 * A `Border` as CSS spells it -- the width first, a style and a colour after --
 * as the one number that insets.  The runtime's parser takes the first size it
 * finds and calls anything else a style or a colour, and a border with no width
 * is no border at all, which is what `Border: "0"` means.
 */
function borderWidth(v) {
    for (const x of new Regex(/\s+/).Split(String(v === undefined || v === null ? "" : v))) {
        const m = new Regex(/^(\d+)(px)?$/).Match(x);
        if (m) return Number.parseInt(m.Group(1), 10);
    }
    return 0;
}

/* `Padding` refuses more than this a side, and a form's margin, border and
 * padding add up: the canvas shows what it can carry and the grips agree with
 * what is drawn rather than with the sum. */
const INSET_MAX = 1000;

function insetSide(v) {
    return Math.min(INSET_MAX, Math.max(0, v));
}

function snap(v) {
    return Math.round(v / GRID) * GRID;
}

export class Designer {

    /*
     * One designer per open form, each with the canvas of its own tab and the
     * workspace that tab holds -- palette, control tree, property grid and
     * events.  **They are the tab's and not the IDE's**: a widget belongs to
     * one parent, and the panels sit below the strip with the canvas, so each
     * form keeps its own filter, its own tree and its own marked tool, which
     * is what `placeContent`'s repointing is for.
     */
    /**
     * @param {MainForm} ide
     * @param {object} canvas
     * @param {Workspace} workspace
     */
    constructor(ide, canvas, workspace) {
        this.ide      = ide;
        this.workspace = workspace;
        this.surface  = canvas.surface;
        this.glass    = canvas.glass;
        this.view     = canvas.view;      // the Scroller the board sits in
        this.titlebar = canvas.titlebar;  // the decoration, over the board
        this.menubar  = canvas.menubar;   // the form's own bar, under the decoration

        /*
         * What is *outside* the form is the scroller's own background, and the
         * board covers itself with the theme's window colour -- which is what a
         * form is made of, so what is drawn is what will be seen.
         *
         * It used to be two panels on the glass, sized from the glass, moved on
         * every layout.  That worked while the surface stretched to the whole
         * canvas area; once the `Scroller` arrived the board became the size of
         * the *form*, so `glass.Width - form.Width` was zero and the shading was
         * a strip of nothing -- or a sliver, whenever the glass came out a few
         * pixels larger. A colour on the container is the whole of it: it covers
         * whatever is not covered, at any size, and there is nothing to update.
         */
        this.view.Background = OUTSIDE_COLOR;
        this.surface.Style   = "background";

        /* Both are stretched to whatever room the IDE has, which is not the
         * size of the form being drawn.  Anchoring them would show every
         * control resized to that room -- a TextBox declared 380 drawn at 504
         * -- so the canvas would disagree with the coordinates being edited.
         * A drawing board places what is on it exactly as drawn. */
        this.surface.Anchored = false;
        this.glass.Anchored   = false;

        /* What is on the surface is a drawing, bound to the IDE's own form like
         * every control in this window: without this a drawn `Notebook` named
         * `Tabs` that changed page ran the IDE's `Tabs_Switch` and switched the
         * IDE's file tab. The Glass is not inside it -- it is the IDE's. */
        this.surface.Designing = true;

        /* The page each page container opens on, by the page and not by its
         * index -- so reordering or deleting pages while another is shown does
         * not move it. See `showPage`. */
        this.initialPages = new WeakMap();

        this.path     = null;    // .form abierto
        this.root     = null;    // root node as read, to rewrite it
        this.selection = [];     // the last one is the primary (see get selected)
        /* The non-visual objects the form owns.  They are not `surface`
         * children -- there is no rectangle to lay out -- so the designer keeps
         * them in this list and the tree/tray read it. */
        this.parts    = [];
        this.drag     = null;
        this.tabPress = null;    // a press on a tab that may become a drag
        this.band     = null;
        this.version  = 0;       // moves on every touch(): see TabSet.contentOf
        this.undoStack = [];
        this.redoStack = [];
        this.dirty    = false;
        /* The report designer, while it is up: a dialog of its own, and a
         * field so a test (and the next double click) can find it. */
        this.reportDialog = null;

        /* What is drawn over the form -- outline, handles, guides, border -- and
         * the panels it is drawn with.  One per designer, like the canvas. */
        this.chrome = new Chrome(this);

        /* What the form is made of, as a tree: one per designer, and its widget
         * is the tab's own -- see Workspace. */
        this.tree = new ControlTree(this);

        /* And what one property of it is worth: same bargain. */
        this.grid = new PropertyGrid(this);

        /* The palette and the events page, one per form now for the same
         * reason: the buttons are widgets of this tab's page, and which one is
         * marked is this designer's tool. */
        this.palette = new Palette(this);
        this.events  = new Events(this);

        /* The glass layer takes focus when clicked, and that is where it gets
         * the keys: Delete, arrows, Escape. */
        this.glass.Focusable = true;

        /* What Ctrl+Insert adds: the last type used. */
        this.tool = PALETTE[0];
        /*
         * What the project's components are, filled in by the IDE once it knows.
         * The palette is `Palette`'s and is offered this list rather than
         * built from it here: an empty one is never what it should show, and the
         * IDE calls `setComponents` and `adopt` immediately after this.
         */
        this.components = [];
    }

    /* --- the project's components -------------------------------------------
     *
     * A component is a class of the *project*, and the designer runs in the
     * IDE's process without it: everything it can say about one it reads off the
     * list the IDE found and off the source.  What the palette does with the
     * list is `Palette`'s.
     */
    /*
     * The project's components, as the IDE found them: [{name, Width, Height}].
     * They are a tab of the palette like any other -- a component exists to be
     * placed, and one that cannot be placed from the palette does not exist as
     * far as the designer is concerned.
     */
    setComponents(list) {
        const names = (list || []).map((c) => c.name).join(",");
        if (names === this.components.map((c) => c.name).join(",")) return;

        this.components = list || [];
        this.showTool();
    }

    isComponent(type) {
        return this.components.some((c) => c.name === type);
    }

    /*
     * Whether a class is a `Report`, directly or through a project subclass.
     *
     * The chain is the parser's -- `Classes.classBases()` -- and it is the
     * same walk `controlBase` makes for a control. `Report` is a component of
     * `lib/report`, not a runtime widget, so it is not in `Widget.Available`
     * and the answer is a name in the chain, not a probe.
     */
    isReport(type) {
        if (!type) return false;

        for (let name = type, guard = 0; name && guard < 32; guard++) {
            if (name === "Report") return true;
            const info = this.ide.classes.classBases().get(name);
            if (!info || !info.super) return false;
            name = info.super;
        }
        return false;
    }

    /* A real `Report` control -- the library is in this process because the
     * IDE `uses` it -- or the stand-in for a project subclass. */
    isReportControl(control) {
        if (!control) return false;
        if (control.__node) return this.isReport(control.__node.type);
        return typeof Report === "function" && control instanceof Report;
    }

    /* The properties the report designer owns and the grid must not offer as a
     * blob of `[object Object]`: the bands are edited on the page. */
    reportHidden(type, key) {
        return this.isReport(type) && (key === "Sections" || key === "Data");
    }

    /* --- what a component's class says about itself --------------------------
     *
     * The designer cannot ask an instance: a component's class belongs to the
     * project, and the designer runs in the IDE's own process without it.  What
     * it *can* do is read the class -- `Classes` does that once per listing,
     * off the same source it read to decide the class was a component at all --
     * and these three are the designer's share of the answer.
     */

    /*
     * A component's own properties: the accessors its source declares, minus the
     * ones the designer owns and puts in front of them itself.
     */
    componentProps(type) {
        const own = this.ide.classes.componentProperties(type);
        return (own || this.ide.classes.subclassProperties(type))
                   .filter((key) => !STANDIN_PROPS.includes(key));
    }

    /* The values one of its properties accepts, or null where it is free-form.
     * Never asked of the stand-in: a Label has an `Align` too, and it is not
     * this one's. */
    componentOptions(type, prop) {
        return this.ide.classes.componentOptions(type, prop) ||
               this.ide.classes.subclassOptions(type, prop);
    }

    /* Which of its properties hold prose, or null where its class does not say
     * -- which is not the same as saying none of them do. */
    componentTexts(type) {
        return this.ide.classes.componentTextProperties(type) ||
               this.ide.classes.subclassTexts(type);
    }

    /*
     * A class of the project that extends a runtime control, and the runtime
     * class it extends.  The designer does not run the class; it reads the
     * `extends` the parser reports and draws the base -- the same substitution
     * Qt Designer's *promote to* makes, and for the same reason.
     */
    subclassBase(type) {
        return this.ide.classes.controlBase(type);
    }

    subclassProps(type) {
        return this.ide.classes.subclassProperties(type)
                   .filter((key) => !STANDIN_PROPS.includes(key));
    }

    subclassOptions(type, prop) {
        return this.ide.classes.subclassOptions(type, prop);
    }

    subclassTexts(type) {
        return this.ide.classes.subclassTexts(type);
    }

    /* The settable names of the runtime base, one fresh probe per base and not
     * per node.  A property the subclass declares but the base does not have
     * is left in the node and out of the live control. */
    basePropertyNames(base) {
        this.baseProps = this.baseProps || new Map();
        if (this.baseProps.has(base)) return this.baseProps.get(base);

        let names = [];
        try {
            const probe = Widget.New(base);
            names = probe.PropertyNames().filter((key) => {
                const value = probe[key];
                return typeof value !== "function" && value !== undefined;
            });
            probe.Delete();
        } catch (e) {
            names = [];
        }
        this.baseProps.set(base, names);
        return names;
    }

    componentSize(type) {
        const spec = this.components.find((c) => c.name === type);
        return [spec && spec.Width  || COMPONENT_SIZE[0],
                spec && spec.Height || COMPONENT_SIZE[1]];
    }

    /*
     * The palette this form's page holds.  Called on every switch and after
     * every listing, and it is `offer` that decides whether any of that is a
     * rebuild.
     */
    showTool() {
        const palette = this.palette;
        if (!palette) return;

        palette.offer(this.components);
        /* A component that was removed from the project leaves nothing to add. */
        if (!palette.buttons[this.tool]) this.tool = PALETTE[0];
        palette.mark(this.tool);
    }

    /* The form's declared size, which is what the window will measure. */
    formSize() {
        const p = (this.root && this.root.properties) || {};
        return { w: p.Width || 400, h: p.Height || 300 };
    }

    /*
     * What is left of it for the form itself, which is what the canvas draws.
     *
     * `Width` and `Height` are the size of the **window** -- they are handed to
     * `gtk_window_set_default_size` -- and a menu bar is prepended *inside* it,
     * above the surface.  So a form with menus has that much less room than it
     * declares, and until the board showed the bar the designer was drawing it
     * with room its window will not have: a control placed against the bottom
     * edge came out under it.
     *
     * The rule the rest of the file follows from here: **everything says the
     * window's size except this**.  The property grid, the status bar, the form
     * handles and the drag that moves them all read `formSize`; only what the
     * surface is resized to takes the bar off.
     */
    clientSize() {
        const { w, h } = this.formSize();
        return { w, h: Math.max(MIN_SIZE, h - this.menuBarHeight()) };
    }

    /* Nothing when the form has no menus, which is thirty-six of the thirty-nine
     * forms in this tree. */
    menuBarHeight() {
        return this.menubar ? this.menubar.Height : 0;
    }

    /* The canvas, given the room the window will really leave it.  Called
     * wherever that changes: the size was edited, an undo put another one back,
     * or the menus appeared or went away. */
    syncSize() {
        const { w, h } = this.clientSize();
        this.surface.Resize(w, h);
        if (this.chrome) this.chrome.position();
    }

    /* The step `snap()` uses, for the lattice the chrome draws. */
    gridStep() { return GRID; }

    /* View > Design grid, applied to this tab's chrome. */
    setGrid(on) { this.chrome.setGrid(on); }

    formMargin() {
        const p = (this.root && this.root.properties) || {};
        return Math.max(0, Number.parseFloat(p.Margin) || 0);
    }

    /* The width of the form's `Border`, which insets like the padding does. */
    formBorder() {
        const p = (this.root && this.root.properties) || {};
        return borderWidth(p.Border);
    }

    /*
     * The form's `Margin` and `Padding` are both room *inside* its window, so on
     * the canvas they are one padding on the surface and on Glass.  A margin
     * would leave a ring of the board's own colour between the window's edge and
     * what is drawn as the form, and the grips -- which belong on the window's
     * edge -- would look off the corner by exactly that much.
     *
     * The surface's share is the inset *less its border*: `Border` is worn by
     * the surface too, and a CSS border insets the contents like a padding, so
     * counting it twice would push every control inwards.  Glass wears no
     * border -- drawing a translucent one twice would darken it -- so
     * `applyBox` gives it the whole inset instead.
     */
    formBox() {
        const p = (this.root && this.root.properties) || {};
        const b = this.formBorder();
        if (p.Margin === undefined && p.Padding === undefined && b === 0)
            return formLookDefault("Padding");

        const i = this.formInset();
        return sidesText({ t: Math.max(0, i.t - b), r: Math.max(0, i.r - b),
                           b: Math.max(0, i.b - b), l: Math.max(0, i.l - b) });
    }

    applyBox() {
        const box = this.formBox();
        this.surface.Padding = box;

        /* One origin for the two layers: the whole inset, border included.  A
         * form that declares nothing keeps the fresh control's answer on both. */
        const i = this.formInset();
        this.glass.Padding = (i.t || i.r || i.b || i.l) ? sidesText(i) : box;
    }

    /*
     * How far the form's edge is from where its children's coordinates start,
     * on each side: the margin, the border and the padding, in that order, as
     * the runtime puts them.  Glass is laid out from that origin and the form's
     * border and grips are drawn at the *window's* edge.  A sum past what a
     * `Padding` can carry is clamped, so a form the runtime accepts still
     * opens here and the grips agree with what is drawn.
     */
    formInset() {
        const p = (this.root && this.root.properties) || {};
        const m = this.formMargin(), pad = paddingSides(p.Padding), b = this.formBorder();
        return { l: insetSide(m + b + pad.l), t: insetSide(m + b + pad.t),
                 r: insetSide(m + b + pad.r), b: insetSide(m + b + pad.b) };
    }

    /*
     * The control's rectangle in the space where the chrome is placed.
     *
     * Measuring against Surface and drawing inside Glass is correct because the
     * two layers are siblings in the same Overlay and share an origin.
     *
     * Bounds and not X/Width: those report what the control *asked for*, and a
     * control can be drawn bigger than that (a Calendar, a label with too much
     * text). Bounds is the face, border and padding included: until 2026-11-28
     * it was the content box, 17 pixels inside each side of a Button, and the
     * outline and its grips sat that far inside every button on the canvas.
     * Where the *room inside* a container is the question, it is ClientBounds.
     */
    rectOf(control) {
        if (!control || typeof control.Bounds !== "function") return null;
        const at = control.Bounds(this.surface);
        if (!at) return null;
        return { x: at.X, y: at.Y, w: at.Width, h: at.Height };
    }

    /* --- deshacer ---------------------------------------------------------
     *
     * Snapshots of the serialised tree are kept, not a list of inverse actions:
     * Serialize/BuildChildren already exist, and a snapshot cannot fall out of
     * sync the way a badly written inverse action can.  A form being designed
     * has dozens of controls, not millions.
     */

    snapshot() {
        return JSON.stringify({
            /* The form's own too: resizing it has to be undoable like any
             * other edit -- and so are its menus, which live in the node and
             * not on the surface. */
            properties: (this.root && this.root.properties) || {},
            menus: (this.root && this.root.menus) || [],
            actions: (this.root && this.root.actions) || [],
            /* ...and its design values, which a control carries itself. */
            design: (this.root && this.root.design) || {},
            components: this.parts.map((part) => part.Serialize()),
            /* `nodeOf` and not `Serialize`, or an undo turns every stand-in
             * into the plain `Component` it is drawn with.  And told what the
             * surface really is: `true` on a box form wrote each child's
             * *allocated* size as a `Width`/`Height`, and an undo applied it as
             * a minimum the form could no longer be dragged under. */
            children: this.surface.Children.map((c) =>
                this.nodeOf(c, this.isFixed(this.surface))),
            selected: this.selection.map((c) => c.Name),
        });
    }

    /*
     * **The history is bounded by what it holds, not only by how many steps.**
     * 200 is the depth, and a snapshot is the whole form: measured, 34,726
     * characters for a form of 300 controls and 355,298 for one of 3,000, so
     * 200 of the biggest is 68 MB of history -- and with the redo stack beside
     * it, 135 MB. The count said nothing about that. 16 MB is where a stack
     * stops keeping more; the newest is always kept, since the state the form
     * is in has to be somewhere.
     */
    static get undoSteps() { return 200; }

    /*
     * **Undoing back to what is on disk is not an edit.** `dirty` was set by
     * every touch, undo and redo included, so a control added and undone left
     * the tab starred, Save asking to write the file it already had, and --
     * killed then -- a *Recover* offer for nothing (examples/sheets). So the
     * history remembers how deep it was when the form matched the file, and
     * an undo or a redo that lands there is clean again.
     *
     * Assigned from outside, `true` means the file and the surface differ in a
     * way the history does not know (a recovered snapshot, a reload kept
     * dirty), and no depth is clean; `false` means they agree now.
     */
    get dirty() { return this._dirty; }
    set dirty(on) {
        this._dirty     = !!on;
        this.savedDepth = on ? -1 : this.undoStack.length;
    }
    static get undoBytes() { return 16 * 1024 * 1024; }

    /*
     * A QuickJS string is a byte a character unless the form's text is not
     * Latin-1, where it is two: the count is a lower bound, so the bound is a
     * little generous and never a little tight.
     */
    static trimHistory(stack) {
        let chars = 0;
        for (const s of stack) chars += s.length;
        while (stack.length > 1 && chars > Designer.undoBytes)
            chars -= stack.shift().length;
        return stack;
    }

    /* `before` allows pushing a state captured before the action, which is what
     * a drag needs: the useful snapshot is the one from mouseDown. */
    pushUndo(before, merge) {
        /* Any action closes the edit the grid was grouping. */
        this.grid.closeEdit();

        /*
         * **A run of the same gesture is one edit.** A held arrow key pushed a
         * snapshot per repeat, so a few seconds of nudging filled the 200-entry
         * stack and pushed real history out. The first push of a run keeps the
         * state from before it and the rest ride on that; any other action ends
         * the run by pushing without a key.
         */
        if (merge !== undefined && merge === this.undoMerge) return;
        this.undoMerge = merge;

        /* The saved state was ahead, in the redo stack this push throws away:
         * no undo or redo reaches it any more. */
        if (this.savedDepth > this.undoStack.length) this.savedDepth = -1;
        this.undoStack.push(before !== undefined ? before : this.snapshot());
        const deep = this.undoStack.length;
        if (this.undoStack.length > Designer.undoSteps) this.undoStack.shift();
        Designer.trimHistory(this.undoStack);
        /* ...and what was trimmed off the bottom moves the saved depth down. */
        if (this.savedDepth >= 0) {
            this.savedDepth -= deep - this.undoStack.length;
            if (this.savedDepth < 0) this.savedDepth = -1;
        }
        this.redoStack = [];
    }

    restore(json) {
        const snap = JSON.parse(json);

        if (snap.properties && this.root) {
            this.root.properties = snap.properties;
            this.syncSize();
        }
        if (this.root) {
            if (snap.menus && snap.menus.length) this.root.menus = snap.menus;
            else                                 delete this.root.menus;
            if (snap.actions && snap.actions.length) this.root.actions = snap.actions;
            else                                     delete this.root.actions;
            if (snap.design && Dictionary.Keys(snap.design).length) this.root.design = snap.design;
            else                                                    delete this.root.design;
        }
        /* The page each container shows is a view and not part of what was
         * undone: kept, where the container is still there with that page. */
        const views = this.allControls()
            .filter((c) => this.pages(c) && c.Count > 0)
            .map((c) => [c.Name, c.Current]);

        this.buildSurface({ properties: (this.root && this.root.properties) || {},
                            components: snap.components || [],
                            children: snap.children });

        for (const [name, at] of views) {
            const c = this.allControls().find((x) => x.Name === name);
            if (c && this.pages(c) && at < c.Count) this.showPage(c, at);
        }

        /* The controls were rebuilt, so the selection is recovered by name and
         * not by reference -- and if what was undone sits on another page, the
         * selection's reveal brings that page up. */
        const names = snap.selected || [];
        const back  = [...this.allControls(), ...this.allParts()]
                          .filter((c) => names.includes(c.Name));
        this.setSelection(back);
    }

    /*
     * The history as it stands, and putting it back. For a caller that pushes,
     * tries and is refused -- the control port's tools, where the value is the
     * setter's to refuse -- `restore` puts the surface back but not the stacks:
     * the refused edit would stay as a step that undoes nothing, and the redo
     * the push threw away would be gone. `rewind` puts both back, and the
     * dirty mark the form had.
     */
    history() {
        return { undo: this.undoStack.slice(), redo: this.redoStack.slice(),
                 saved: this.savedDepth, merge: this.undoMerge,
                 dirty: this._dirty };
    }

    rewind(history) {
        this.undoStack  = history.undo.slice();
        this.redoStack  = history.redo.slice();
        this.savedDepth = history.saved;
        this.undoMerge  = history.merge;
        this.touch(history.dirty);
    }

    undo() {
        if (this.undoStack.length === 0) return;
        const current = this.snapshot();
        this.restore(this.undoStack.pop());
        this.redoStack.push(current);
        Designer.trimHistory(this.redoStack);
        this.undoMerge = undefined;   /* a nudge after this is a new edit */
        this.touch(this.undoStack.length !== this.savedDepth);
    }

    redo() {
        if (this.redoStack.length === 0) return;
        const current = this.snapshot();
        this.restore(this.redoStack.pop());
        this.undoStack.push(current);
        const deep = this.undoStack.length;
        Designer.trimHistory(this.undoStack);
        if (this.savedDepth >= 0) {
            this.savedDepth -= deep - this.undoStack.length;
            if (this.savedDepth < 0) this.savedDepth = -1;
        }
        this.undoMerge = undefined;
        this.touch(this.undoStack.length !== this.savedDepth);
    }

    /* --- abrir y guardar -------------------------------------------------- */

    /*
     * The surface lays its children out the way the running form will: a form
     * declared Vertical is a box, and a box's children have no coordinates at
     * all.  Without this the designer showed every elastic form piled at the
     * origin -- which is why the IDE could not open its own MainForm.
     *
     * Setting Arrangement swaps the slot, and GTK only allows that while it is
     * empty, so every rebuild goes through here: clear, arrange, fill.
     */
    buildSurface(root) {
        const want = (root.properties || {}).Arrangement || "Fixed";

        this.surface.Clear();
        if (this.surface.Arrangement !== want) this.surface.Arrangement = want;

        this.applyFormLook(root.properties || {});

        for (const node of root.children || []) this.buildNode(this.surface, node);
        this.buildParts(root);
    }

    /*
     * What of the form's own properties the surface has to wear, since it
     * stands in for the form and has no `.form` of its own to say them.  The
     * runtime puts a form's `Spacing` on its slot, which is what the surface
     * is, and styles the rest the way it does any control.  `Margin` and
     * `Padding` are one thing here: see `formBox`.
     *
     * Each is applied after the arrangement (`Spacing` and `Homogeneous` belong
     * to the box it makes) and a missing one is put back to what a fresh control
     * answers, because a rebuild must not keep the last form's colour or gap --
     * `Background` included, or undoing a colour left it painted on the board.
     * The box goes on Glass too: the two layers share an origin, and `Bounds()`
     * answers the *content* box -- inside the border and padding -- so a surface
     * inset alone puts every outline that many pixels off its control.
     */
    applyFormLook(props) {
        for (const key of FORM_LOOK) {
            try {
                this.setLook(key, props[key] === undefined ? formLookDefault(key) : props[key]);
            } catch (e) {
                /* Refused: the canvas wears the fresh control's answer, which
                 * is what a rebuild has to be able to account for. */
                try { this.setLook(key, formLookDefault(key)); } catch (e2) {}
            }
        }
        this.applyBox();
    }

    setLook(key, value) {
        this.surface[key] = value;
    }

    /*
     * One node, and a stand-in when it cannot be built.
     *
     * A project's components are classes of the *project*, and the designer runs
     * in the IDE's process: it has the runtime's widgets and none of the
     * project's.  Refusing to open the form would make a component something one
     * cannot use with the IDE; building a Panel instead would rewrite the
     * component out of the file on the next save.  So the node is kept, shown as
     * itself, and written back as it came.
     */
    buildNode(parent, node) {
        /* A report is a page the designer draws from its `Sections`, even when
         * the library's class is in this process: the surface is `Designing`,
         * and that silences the `Canvas_Draw` a real `Report` would need. The
         * stand-in paints `PaintDesign` itself and carries the node. */
        if (this.isReport(node.type)) return this.reportStandIn(parent, node);

        /*
         * What is left behind when it fails matters as much as the stand-in.
         * `AddNode` parents a control *before* applying its properties, so a
         * value the runtime refuses -- a `Style` that is not a class name, a
         * colour that is not one -- throws with a half-built subtree already in
         * the container.  The stand-in then carries the same node, and the next
         * save writes it twice: the controls built before the throw, and the
         * whole node again.  A form of 38 controls came back with 44.
         *
         * So whatever the attempt added comes out before the stand-in goes in.
         */
        const had = parent.Children.length;

        try {
            /*
             * **One level at a time**, and that is the whole of what keeps a
             * stand-in to the node that needed one. `AddNode` builds the node
             * *and its whole subtree* in one call, so a descendant the IDE
             * cannot instantiate -- a component of the project, or of a library
             * it uses -- threw out of the container being built, and the
             * container became the stand-in with every sibling gone. A form
             * whose component sat two levels down opened as a board with one
             * grey `[Panel]` on it. Built shallow and recursed here, the throw
             * is caught where it happened.
             *
             * `true` is "this is a drawing of an application, not one".  Two
             * things follow from it and both are load-bearing here: prose is left
             * as the file wrote it, so a designer running in Spanish cannot bake
             * a translation into a form it saves; and the node's `design` block
             * is applied over the properties, which is how a label whose text the
             * code fills in has something to be laid out by.
             */
            /* The page shown is held back until the pages exist: applied with
             * the properties it would name a page that is not there yet, and
             * `SetDesign` would take the empty container's -1 for the page
             * the form opens on. */
            const shown = node.design && node.design.Current;
            const base  = this.subclassBase(node.type);
            let   spec  = { ...node, children: [] };
            if (shown !== undefined) {
                const design = {};
                for (const k of Dictionary.Keys(node.design))
                    if (k !== "Current") design[k] = node.design[k];
                spec = { ...spec, design };
            }

            /*
             * **A control subclass is drawn as its base**, with the properties
             * the base really has.  The subclass's own accessors are not on a
             * `ListBox`, and assigning one would throw the whole node into the
             * grey stand-in; they stay in `__node`, where the grid and the
             * serialiser read them.  No line of the project runs.
             */
            if (base) {
                const allowed = new Set(this.basePropertyNames(base));
                const props   = {};
                for (const key of Dictionary.Keys(node.properties || {}))
                    if (allowed.has(key)) props[key] = node.properties[key];
                spec = { ...spec, type: base, properties: props };
            }

            const built = parent.AddNode(spec, true);
            if (base) {
                built.__node = node;
                built.__base = base;
            }
            this.lendAction(built, node);

            /* ...and what a list holds while it is being drawn, which is the
             * other half of the same idea and cannot be a property: see
             * `showItem`. */
            if (node.item) this.showItem(built, node.item);

            for (const child of node.children || []) this.buildNode(built, child);

            /* What the class defers waits for the children, which `AddNode` was
             * not given: applied here, or a `Current` and a `RowList.Index`
             * name what is not there yet, and are lost at the next save. */
            for (const key of Widget.DeferredProperties(spec.type))
                if (Dictionary.Has(spec.properties || {}, key))
                    built[key] = spec.properties[key];

            if (this.pages(built) && built.Count > 0) {
                this.initialPages.set(built, built.Children[Math.max(0, built.Current)]);
                if (shown !== undefined) this.showPage(built, shown);
            }
            return built;
        } catch (e) {
            for (const built of parent.Children.slice(had)) built.Delete();
            return this.standIn(parent, node);
        }
    }

    /*
     * A control bound to a command shows what the command would lend it.
     *
     * In a drawing `Action` is a note and not a binding (`DRAWN_NOT_BUILT` in
     * forms.js): bound, it was looked up among the *IDE's* commands, so a
     * command the IDE has not got made the button a stand-in and one it has
     * pointed the drawn button at the IDE's. Not bound, nothing lends the label,
     * and a button declaring neither `Text` nor `Icon` came out blank. So the
     * designer lends it here, by `bta_action_dress`'s rule -- each of `Text`
     * and `Icon` only where the control has none, and no `Text` beside an icon
     * -- and leaves the same `__declared` note the loader does: declared
     * nothing, applied the command's. So a save writes nothing back, and a
     * `Text` typed in the grid afterwards is newer than the note and wins.
     */
    lendAction(widget, node) {
        const name = (node.properties || {}).Action;
        const act  = name && (this.drawnActions || []).find((a) => a.name === name);
        if (!act) return;

        const notes  = widget.__declared || (widget.__declared = {});
        /* An icon of the control's own, and not one this lent it earlier: the
         * rule is about what the control declared. */
        const icon   = notes.Icon;
        const iconic = !!widget.Icon &&
                       !(icon && icon[0] === "" && icon[1] === widget.Icon);
        const lend   = (key, value) => {
            if (!value || !(key in widget) || widget[key] !== "") return;
            widget[key] = value;
            notes[key]  = ["", widget[key]];
        };
        if (!iconic) lend("Text", act.text);
        lend("Icon", act.icon);
    }

    /*
     * The property grid's edit of a note a drawing does not build
     * (`DRAWN_NOTES`): the note takes the value, and the control is left alone.
     * The serialiser writes the note's first half while the control still holds
     * its second, which it does, since nothing assigns it.
     *
     * A new command takes back what the old one lent -- a `Text` or `Icon` whose
     * note still says *declared nothing, applied this* -- and lends its own, so
     * the drawing does not keep the previous command's label.
     */
    setDrawnNote(widget, key, value) {
        const notes = widget.__declared || (widget.__declared = {});
        notes[key]  = [value, widget[key]];
        if (key !== "Action") return;

        for (const lent of ["Text", "Icon"]) {
            const note = notes[lent];
            if (note && note[0] === "" && widget[lent] === note[1]) {
                widget[lent] = "";
                delete notes[lent];
            }
        }
        this.lendAction(widget, { properties: { Action: value } });
    }

    /* The drawing's commands, for `lendAction` and the grid's `Action` row: the
     * surface is drawn on the IDE's own form, whose actions are the IDE's and
     * not these. Read off the root every time, because `restore` rebuilds the
     * surface from a snapshot that is not the root. */
    get drawnActions() {
        return (this.root && this.root.actions) || [];
    }

    /* The node, shown as itself and carrying itself: what goes back to the file
     * is what came out of it, plus whatever geometry the user gave it. */
    standIn(parent, node) {
        if (this.isReport(node.type)) return this.reportStandIn(parent, node);

        const props = node.properties || {};
        const tree  = this.ide.classes.componentTree(node.type);

        /*
         * **A component is drawn rather than named when its own `.form` can be
         * read**, which is the same drawing a list makes of its `item` and the
         * same reason it is safe: the widget is a `Component`, and the runtime's
         * serialiser has always written a component as a black box. So what is
         * inside cannot reach the file whatever happens here.
         *
         * A `Component` even when there is nothing to draw, and not the `Label`
         * this used to be: then the two cases end in the same place -- a
         * container that says what it is -- instead of one of them being a
         * different widget with a different set of methods on it.
         *
         * What the designer still cannot do is *run* the component's class, so
         * this shows the half that is declared. A component that paints itself
         * -- `Chart`, `Report`: a `DrawingArea` and a thousand lines -- draws the
         * empty box it really is, and one whose class fills its labels in shows
         * whatever its `design` blocks say. Both are the truth about what the
         * file declares, which is the only thing a designer can be honest about.
         */
        const standIn = Widget.New("Component");
        parent.Add(standIn);

        standIn.Name       = node.name || node.type;
        standIn.__node     = node;
        /*
         * The tint stays even when the component is drawn, and it is the only
         * thing left saying *this one is not yours*: the grey `[Stepper]` box
         * used to say it in words, and a drawing cannot. What is inside belongs
         * to another file and nothing here can edit it, so the surface it sits
         * on says so quietly rather than by refusing to show it.
         */
        standIn.Background = STANDIN_BG;

        if (tree) {
            const root = tree.properties || {};
            if (root.Arrangement) standIn.Arrangement = root.Arrangement;
            if (root.Spacing !== undefined) standIn.Spacing = root.Spacing;
            if (root.Margin  !== undefined) standIn.Margin  = root.Margin;

            /* One deep, the same guard `showItem` makes and for the same
             * reason: a component holding itself would draw for ever. */
            if (!this.showingItem) {
                this.showingItem = true;
                try {
                    for (const child of tree.children || [])
                        this.buildNode(standIn, child);
                } finally {
                    this.showingItem = false;
                }
            }
        }

        /*
         * ...and when the drawing says nothing, the component says what it is.
         *
         * Three cases arrive here and they look identical on the canvas: a type
         * this project has no `.form` for, a component whose form is empty, and
         * **the painted half** -- a `Chart` declares one `DrawingArea` and
         * everything one recognises about it is painted by code the designer
         * cannot run. All three would be a tinted rectangle with nothing in it,
         * which says less than the `[Chart]` box this replaced.
         *
         * So the test is what the drawing *shows*, not what it holds: a subtree
         * with no prose anywhere in it has nothing to recognise, whatever it is
         * made of.
         */
        if (!this.showsAnything(standIn)) {
            standIn.Clear();
            standIn.Arrangement = "Horizontal";
            standIn.Spacing     = 6;
            standIn.Margin      = 6;

            /*
             * The desktop's icon first and ours behind it, which is this tree's
             * rule for every icon and the same pair `Palette` and `ControlTree`
             * already name a component with -- so the canvas, the tree and the
             * palette cannot come to disagree about what a component looks like.
             * A desktop that has neither leaves an empty name and the row is
             * just the type, which is where this started.
             */
            const mark = COMPONENT_ICON.find((n) => Application.HasIcon(n)) || "";
            if (mark) {
                const icon = new Image();
                icon.Icon = mark;
                icon.Resize(STANDIN_ICON, STANDIN_ICON);
                standIn.Add(icon);
            }

            const says = new Label();
            says.Text = node.type;
            standIn.Add(says);
        }

        /* The size the node asks for, or the component's own, or the last
         * resort -- which is what a type nothing here knows is left with. */
        const size = this.isComponent(node.type) ? this.componentSize(node.type)
                                                 : [120, 30];
        standIn.Resize(props.Width || size[0], props.Height || size[1]);
        standIn.__built = standIn.SizeRequest();
        if (this.isFixed(parent)) standIn.Move(props.X || 0, props.Y || 0);

        /*
         * Hidden like the control it stands for. A built control is handed its
         * `Visible: false` like any property and drops out of the drawing; a
         * stand-in was handed nothing, so a component the form keeps hidden --
         * bintana-project's `Plan`, a `Report` that only ever prints -- sat on
         * the board under everything that is shown. It stays in the tree, which
         * is where a hidden control is selected from.
         */
        if (props.Visible === false) standIn.Visible = false;

        return standIn;
    }

    /* ------------------------------------------------------------ a report
     *
     * A `Report` is a page painted by code the designer cannot run -- but its
     * *shape* is data (`Sections`), so this one is not a grey box: the same
     * `ReportDocument.PaintDesign` the designer dialog uses draws the bands
     * here. The label under it says what the file holds and how to edit it,
     * and double-clicking the stand-in opens the designer.
     */
    reportStandIn(parent, node) {
        const props = node.properties || {};
        const standIn = Widget.New("Component");

        parent.Add(standIn);
        standIn.Name       = node.name || node.type;
        standIn.__node     = node;
        standIn.Background = STANDIN_BG;
        standIn.Arrangement = "Vertical";
        standIn.Spacing     = 4;
        standIn.Margin      = 4;

        const sheet = new DrawingArea();
        sheet.Name    = "ReportSheet";
        sheet.Expand  = true;
        sheet.On("Draw", (p, w, h) => this.drawReportDesign(p, node, w, h));
        standIn.Add(sheet);

        const info = new Label();
        info.Name  = "ReportInfo";
        info.Text  = this.reportInfo(node);
        info.Style = "dim-label";
        standIn.Add(info);

        const size = this.isComponent(node.type) ? this.componentSize(node.type)
                                                 : [300, 400];
        standIn.Resize(props.Width || size[0], props.Height || size[1]);
        standIn.__built = standIn.SizeRequest();
        if (this.isFixed(parent)) standIn.Move(props.X || 0, props.Y || 0);
        if (props.Visible === false) standIn.Visible = false;
        return standIn;
    }

    /* A fresh document from the node's declared properties; no rows, so every
     * `Field` says its own name and the aggregate says a number. */
    reportDocument(node) {
        const props = node.properties || {};
        const doc   = new ReportDocument();

        doc.Paper       = props.Paper || "A4";
        doc.Orientation = props.Orientation || "Portrait";
        if (props.Margins !== undefined) doc.Margins = props.Margins;
        if (props.Sections) doc.Sections = props.Sections;
        return doc;
    }

    reportInfo(node) {
        const props = node.properties || {};
        let head;
        try {
            const count = this.reportDocument(node).DesignLayout().Bands.length;
            head = `${props.Paper || "A4"} · ${count} band${count === 1 ? "" : "s"} — double click to design`;
        } catch (e) {
            head = "Report — double click to design";
        }

        /* **A report is shown in the window unless it is told not to be**:
         * it is a page preview, as large as a page, and the walkthrough's sat
         * over the table it was meant to print. One that is only printed or
         * saved (`Send`, `SavePdf`) keeps working with `Visible` false, and
         * nothing said so. */
        const tail = props.Visible === false
            ? Locale.Text("Hidden when the program runs: it prints and saves all the same.")
            : Locale.Text("Shown when the program runs. Visible = false keeps it off the window; it still prints and saves.");
        return `${head}\n${tail}`;
    }

    drawReportDesign(p, node, width, height) {
        try {
            this.reportDocument(node).PaintDesign(p, width, height);
        } catch (e) {
            p.Font  = "Sans 10";
            p.Color = "#a00000";
            p.Text(`Report: ${e.message}`, 6, 18);
        }
    }

    /*
     * Open the report designer on the selected stand-in. The dialog works on a
     * copy and answers the whole shape; this puts it back in the node, which is
     * what the form writes -- and what the running `Report` reads.
     */
    designReport() {
        const control = this.selected;
        if (!this.isReportControl(control)) return false;

        /* A project subclass is a stand-in: its shape is the node's. The
         * library's own `Report` is a real control, and its shape is its
         * properties -- the serialiser writes them like any other. */
        const node   = control.__node || null;
        const props  = node ? (node.properties || (node.properties = {})) : null;
        const before = this.snapshot();

        const sections = node ? (props.Sections || {}) : (control.Sections || {});
        const paper    = node ? props.Paper : control.Paper;
        const orient   = node ? props.Orientation : control.Orientation;
        const margins  = node ? props.Margins : control.Margins;

        this.reportDialog = ReportForm.edit(sections, {
            Paper:       paper,
            Orientation: orient,
            Margins:     margins,
            Project:     this.ide.project,
        }, (answer) => {
            if (node) {
                props.Sections    = answer.Sections;
                props.Paper       = answer.Paper;
                props.Orientation = answer.Orientation;
                props.Margins     = answer.Margins;
            } else {
                control.Sections    = answer.Sections;
                control.Paper       = answer.Paper;
                control.Orientation = answer.Orientation;
                control.Margins     = answer.Margins;
            }

            this.pushUndo(before);
            this.touch();
            this.refresh();

            if (node) {
                for (const child of control.Children) {
                    if (child.Name === "ReportSheet") child.Redraw();
                    if (child.Name === "ReportInfo") child.Text = this.reportInfo(node);
                }
            } else {
                const canvas = control.Canvas || control.Children[0];
                if (canvas) canvas.Redraw();
            }
        });
        return true;
    }

    /*
     * Whether anything in this subtree would be read by a person.
     *
     * Prose and nothing else, asked of each control the way the rest of this
     * IDE asks -- `TextProperties()` is what the runtime says holds words. An
     * icon or a drawing is not prose and deliberately does not count: a
     * component that is one `DrawingArea` looks like an empty box until its
     * code runs, and saying so is the honest answer.
     */
    showsAnything(control) {
        for (const c of control.Children || []) {
            for (const key of c.TextProperties())
                if (String(c[key] ?? "").trim()) return true;
            if ("Children" in c && this.showsAnything(c)) return true;
        }
        return false;
    }

    /*
     * A list, drawn with something in it.
     *
     * A list is filled by the program, so in a designer it is an empty box --
     * and a form is laid out *around* one: how tall a row is decides whether
     * what sits under the list collides with it. `item` names a **component**
     * and how many of it to draw, which is Android's `tools:listitem` with the
     * one change this tree's shape forces: pointing at a class rather than at a
     * layout file is what lets the form's own code build the same thing, so the
     * drawing and the program are one widget and not two that drift.
     *
     * Each row is a real `Component` filled from the component's own `.form`,
     * through `buildNode` -- so a component inside the item gets the stand-in it
     * would get anywhere else, and a `.form` that cannot be read draws nothing
     * rather than taking the form down.
     *
     * `SetItem` is what makes the whole thing safe: from then on the runtime's
     * serialiser writes the `item` key and **not** the children, so a save can
     * never turn three drawn rows into three real ones.
     */
    showItem(control, item) {
        if (!control || !("Children" in control)) return false;

        const of = String((item && item.of) || "").trim();
        if (!of) return false;

        const count = Math.min(Math.max(Math.round(Number(item.count) || PREVIEW_ROWS), 1),
                               PREVIEW_MAX);

        /* Marked first and whatever happens next: a container that is showing an
         * item has no children of its own to save, and one that failed to draw
         * the rows still has none. */
        control.SetItem(of, count);

        /* A component that is gone, or whose `.form` cannot be read, draws
         * nothing -- and the list keeps its `item`, so the name survives the
         * save that follows. */
        const root = this.ide.classes.componentTree(of);
        if (!root) return false;

        /*
         * One deep, and said with a counter rather than trusted to the data: a
         * component whose own form holds a list showing *this* component would
         * otherwise draw for ever. Two rows of a row is not a layout question
         * anybody has.
         */
        if (this.showingItem) return false;
        this.showingItem = true;

        try {
            const props = root.properties || {};
            for (let i = 0; i < count; i++) {
                const row = Widget.New("Component");
                control.Add(row);

                if (props.Arrangement) row.Arrangement = props.Arrangement;
                row.Resize(props.Width || 120, props.Height || 30);

                for (const child of root.children || []) this.buildNode(row, child);
            }
        } finally {
            this.showingItem = false;
        }
        return true;
    }

    /*
     * The item a list shows, changed from the grid: the rows go and are drawn
     * again, or go for good when the name is cleared.
     *
     * **Refused on a list that holds controls of its own.** A list whose rows
     * are written down in the `.form` has nothing to preview -- it is already
     * showing what it holds -- and clearing it to draw a drawing would delete
     * somebody's controls. The two states are exclusive by construction, which
     * is also what lets `Item` alone tell the runtime's serialiser that nothing
     * under here is the form's.
     */
    setItem(control, of, count) {
        if (!control || !("Children" in control)) return false;

        if (control.Children.length && !control.Item) {
            Message.Warning("{0} holds controls of its own, so there is nothing to draw an item in.",
                            control.Name);
            return false;
        }

        this.pushUndo();
        control.Clear();
        control.SetItem("", 0);

        if (String(of || "").trim()) this.showItem(control, { of, count });

        this.chrome.position();
        this.grid.fill();
        this.touch();
        return true;
    }

    /*
     * What a container does with a new child, when it is not coordinates.
     *
     * A notebook makes it a page and needs a name for its tab -- which is what
     * the .form could not carry until Tabs existed.  A split has exactly two
     * halves and no third place to put anything, so it is refused before a
     * control is created rather than after, when the runtime would throw.
     *
     * A switcher is the notebook's case exactly: pages, named through `Tabs`,
     * shown one at a time -- so there is no "where the pointer is" to drop onto
     * either.
     */
    /*
     * How this container places a child, which is the only thing every gesture
     * here needs to know: `Coordinates`, `Order`, `Layers`, `Pages`, `Halves`.
     *
     * **Asked of the runtime**, which is the one thing that knows what its slot
     * is. It used to be decided here by class name, and that table is how
     * `Overlay`, `Flow` and `RowList` came to be on the palette while every
     * gesture treated them as boxes: dropping into one raised *this container
     * has no order to give* after the control had already been added. A table of
     * names in the editor is a second list to keep in step, and it was not.
     *
     * No container is `Coordinates`, so the form itself answers for nothing.
     */
    placementOf(container) {
        if (!container || !("Placement" in container)) return "Coordinates";
        return container.Placement || "Coordinates";
    }

    pages(container) {
        return this.placementOf(container) === "Pages";
    }

    /* --- the page one looks at ---------------------------------------------
     *
     * A page container shows one page at a time and the designer edits what is
     * on screen, so looking at another page has to be easy -- and it must not
     * be an edit. **`Current` is the page the application opens on**, chosen
     * on purpose in the grid; **the page shown here is a design value over it**
     * (`design.Current`), which no running application reads. Browsing pages
     * therefore never marks the form dirty, never goes on the undo stack, and
     * never changes where the program starts. (Delphi saves the page that was
     * looked at as `ActivePage`, and the application opens wherever the
     * designer was left: the complaint this split exists to avoid.)
     *
     * **Every road that changes a drawn container's page goes through
     * `showPage`.** The serialiser believes the note `SetDesign` leaves only
     * while the page shown is the one it applied, so a `Current` assigned
     * behind its back would be written down as the initial page.
     */

    /* The index of the page `c` opens on, followed by the page itself so it
     * survives the pages being reordered or deleted around it. */
    initialPage(c) {
        if (this.initialPages.has(c)) {
            const at = c.Children.indexOf(this.initialPages.get(c));
            if (at >= 0) return at;
            /* That page is gone: the first one is where a container opens
             * when nothing is said. */
            const first = c.Children[0];
            if (first) this.initialPages.set(c, first);
            else       this.initialPages.delete(c);
            return first ? 0 : -1;
        }
        /* Not followed yet: the note says, while it is still true, and the page
         * on screen otherwise -- which is what a container nobody navigated
         * shows. */
        const note = c.__declared && c.__declared.Current;
        const at   = note && note[1] === c.Current ? note[0] : c.Current;
        if (c.Children[at]) this.initialPages.set(c, c.Children[at]);
        return at;
    }

    /* Writes down which page is the initial one and which is shown, without
     * moving anything: the note the serialiser reads `properties.Current` from,
     * and the design value `design.Current` comes from -- or neither, when the
     * two are the same page. */
    markPages(c, initial, shown) {
        const notes = c.__declared || (c.__declared = {});
        if (shown === initial || shown < 0 || initial < 0) {
            delete notes.Current;
            if (c.DesignValue("Current") !== undefined) c.SetDesign("Current", "");
            return;
        }
        notes.Current = [initial, shown];
        c.SetDesign("Current", shown);
    }

    /* Shows page `index` of a drawn page container: a design value, not an
     * edit. Showing the initial page drops the design value, so `design.Current`
     * is only in a file while a container was left on another page. */
    showPage(c, index) {
        if (!this.pages(c) || index < 0 || index >= c.Count) return;
        const initial = this.initialPage(c);
        if (c.Current !== index) c.Current = index;
        this.markPages(c, initial, index);
    }

    /* The page the application opens on, chosen in the grid -- an edit, which
     * the caller makes undoable. It is also shown: choosing where the program
     * starts and looking at it are one gesture. */
    setInitialPage(c, index) {
        if (!this.pages(c) || index < 0 || index >= c.Count) return;
        this.initialPages.set(c, c.Children[index]);
        this.showPage(c, index);
    }

    /* The notes again, for every page container in a subtree, just before it is
     * written: a page reordered, deleted or added since the last `showPage`
     * has moved the indices under them. */
    settlePages(control) {
        if (!("Children" in control)) return;
        for (const c of [control, ...this.allControls(control)]) {
            if (this.pages(c) && c.Count > 0)
                this.markPages(c, this.initialPage(c), c.Current);
        }
    }

    /* Every page container around a control shows the page it is on, innermost
     * first -- or picking a control in the tree leaves the canvas on another
     * page, with nothing drawn and nothing to click. */
    reveal(control) {
        let child = control;
        for (let at = this.parentOf(child); at; at = this.parentOf(at)) {
            if (this.pages(at)) {
                const index = at.Children.indexOf(child);
                if (index >= 0 && at.Current !== index) this.showPage(at, index);
            }
            child = at;
        }
    }

    /*
     * **Scrolled into view, when the selection did not come from the pointer**
     * -- the palette and the control tree call it; a press on the canvas is on
     * something already in view, and scrolling under a drag would move the
     * control by the scroll. The canvas is a `Scroller`, and at the IDE's
     * starting size (1100x720) it shows about 360 pixels of a form: a Button
     * the palette put below the fold of a 520-high form, or a control picked
     * in the control tree, was selected out of sight -- the grid filled for it
     * and nothing on the canvas said where it was. The least scroll that shows
     * it, with a margin; one already in view does not move the board. A control
     * the palette has just made has no rectangle yet, and is revealed when it
     * gets one.
     */
    scrollIntoView(control) {
        const view = this.view;
        if (!view || typeof control.Bounds !== "function") return;

        const r = control.Bounds(view);
        if (r.Width <= 0 && r.Height <= 0) {
            control.On("Allocated", () => {
                if (this.selected === control) this.scrollIntoView(control);
            });
            return;
        }

        const MARGIN = 12;
        const room   = view.Bounds();
        const by = (at, size, span) =>
              at < MARGIN               ? at - MARGIN
            : at + size > span - MARGIN ? Math.min(at - MARGIN, at + size - (span - MARGIN))
            : 0;
        const dx = by(r.X, r.Width,  room.Width);
        const dy = by(r.Y, r.Height, room.Height);
        if (dx) view.ScrollX = view.ScrollX + dx;
        if (dy) view.ScrollY = view.ScrollY + dy;
    }

    /* The page container the design bar and the keys work on: the selection
     * itself, or the nearest one around it. */
    pageHost() {
        for (let c = this.selected; c; c = this.parentOf(c)) {
            if (this.pages(c) && !c.__node) return c;
        }
        return null;
    }

    /* The previous or the next page, shown and selected. */
    stepPage(by) {
        const host = this.pageHost();
        if (!host || host.Count === 0) return false;
        const at = Math.min(host.Count - 1, Math.max(0, host.Current + by));
        this.showPage(host, at);
        this.select(host.Children[at]);
        return true;
    }

    /* A new page at the end, shown and selected: a Panel, which is what a page
     * is when nothing else is said. */
    addPage() {
        const host = this.pageHost();
        if (!host) return false;
        this.addControl("Panel", host);
        return true;
    }

    /*
     * With a page container selected, the palette puts a control **on the page
     * on screen** rather than making it a page -- which is what the eye says is
     * being added to. A page that is not a container (a control added as a
     * page) cannot take it, so then it is a page as before; a new page is
     * `addPage`'s, from the design bar or the canvas's menu.
     */
    intoShownPage(target) {
        if (!this.pages(target) || target.__node) return target;
        const page = target.Children[target.Current];
        return page && "Children" in page && !page.__node && !page.Item &&
               this.placementOf(page) !== "Pages" ? page : target;
    }

    /* The page container `control` is a page of, and which page: or null. */
    pageOf(control) {
        const host = control && this.parentOf(control);
        if (!host || !this.pages(host) || host.__node) return null;
        const index = host.Children.indexOf(control);
        return index >= 0 ? { host, index } : null;
    }

    /* The caption of a page's tab, written on its container: `Tabs` is prose,
     * so this is the msgid. An edit -- the caller makes it undoable. */
    setTabOf(page, text) {
        const at = this.pageOf(page);
        if (!at) return;
        const tabs = at.host.Tabs.slice();
        while (tabs.length < at.host.Count) tabs.push("");
        tabs[at.index] = text;
        at.host.Tabs = tabs;
    }

    split(container) {
        return this.placementOf(container) === "Halves";
    }

    /* A stack: every child has the whole of it, so what a drop chooses is which
     * layer it lands over and `HAlign`/`VAlign` place it. */
    layers(container) {
        return this.placementOf(container) === "Layers";
    }

    /*
     * Whether a child of this one can be moved among its siblings at all -- which
     * is what the arrows, the drag and the drop have to know before they reach
     * for `Reorder`.
     *
     * `Coordinates` is a position and not an order; `Single` is one child and one
     * place, so there is nothing to move it to. Everything else answers: a box
     * and a grid by the line, a stack by the layer, a notebook by the page, a
     * split by the half.
     */
    reorders(container) {
        const places = this.placementOf(container);
        return places !== "Coordinates" && places !== "Single";
    }

    /* Says no, and says why, before anything has been added. */
    canTake(container) {
        if (this.placementOf(container) === "Single" && container.Children.length >= 1) {
            /* One literal, like the split's below. */
            Message.Warning("An aspect frame holds one child.\nPut a container in it to hold more.");
            return false;
        }
        if (this.split(container) && container.Children.length >= 2) {
            /* One literal and not two joined: a msgid built by concatenation
             * extracts as its first piece only, which reads like a valid entry
             * and silently never matches. */
            Message.Warning("A split holds exactly two children.\nPut a container in one of its halves to hold more.");
            return false;
        }
        return true;
    }

    /*
     * A page arrives nameless: GTK draws an empty tab and nothing says which is
     * which, so it gets the name it would have been given anyway.
     *
     * A Switcher gets there first -- a button with nothing written on it is not
     * something anybody can aim at, so the runtime names a page as it arrives --
     * and that default is exactly what this would have written.  Replaced too,
     * then: the control's own name says more than its number does.  A name
     * somebody gave it is left alone, which is the whole point of
     * the test being on the value rather than on how the page got here.
     */
    nameTab(book, page) {
        const tabs = book.Tabs;
        const at   = book.Children.indexOf(page);
        if (at < 0) return;

        const numbered = `Page ${at + 1}`;
        if (tabs[at] && tabs[at] !== numbered) return;

        tabs[at]  = page.Name || numbered;
        book.Tabs = tabs;
    }

    /*
     * How far inside its box a control draws, per side.
     *
     * A theme's margins are the difference between the size asked for and the
     * size drawn, halved: GTK centres what is left.  Taken from sizes rather
     * than positions on purpose -- a control moved this frame still reports the
     * position it had in the last one, while its size is already right.
     */
    inset(control) {
        const drawn = this.rectOf(control);
        if (!drawn || drawn.w <= 0) return { x: 0, y: 0 };

        return {
            x: Math.max(0, Math.round((control.Width  - drawn.w) / 2)),
            y: Math.max(0, Math.round((control.Height - drawn.h) / 2)),
        };
    }

    /*
     * What a control asked for against what GTK gave it.
     *
     * Width and Height are a *request*, i.e. a minimum: a control whose content
     * does not fit comes out bigger and nothing says so -- a label declaring 120
     * drew 433 here and stretched its window by 141 pixels.  Only bigger is worth
     * reporting; smaller is the theme's margins, which every button has and
     * nobody needs told about.
     */
    overflow(control) {
        if (!control) return null;

        const drawn = this.rectOf(control);
        if (!drawn) return null;

        const wide = control.Width  > 0 && drawn.w > control.Width + 1;
        const tall = control.Height > 0 && drawn.h > control.Height + 1;

        return wide || tall ? { drawn, wide, tall } : null;
    }

    /* What the status bar says about it, or nothing at all. */
    overflowNote(control) {
        const over = this.overflow(control);
        if (!over) return "";

        const w = over.wide ? over.drawn.w : control.Width;
        const h = over.tall ? over.drawn.h : control.Height;
        return `   does not fit: draws ${w}x${h}`;
    }

    /*
     * A control as a node.  A stand-in writes back the node it came from, with
     * whatever geometry the user gave it: what the designer could not build, it
     * must not silently replace.
     */
    nodeOf(control, parentIsFixed) {
        if (!control.__node) {
            this.settlePages(control);
            return this.standInsBack(control, control.Serialize(parentIsFixed));
        }

        const node  = control.__node;
        const props = { ...(node.properties || {}) };

        /*
         * **In a box a size is written only when somebody asked for one** --
         * the runtime serialiser's rule (`SIZE` in forms.js), which a stand-in
         * did not follow: it wrote the size it was drawn at, which is the
         * component's own `.form` size, so examples/composites' `Suggest` in a
         * vertical panel came out of its first save with `Width: 360`, a floor
         * the form could no longer shrink under. Asked for means the node
         * declared it, or the designer resized it since it was built.
         */
        if (parentIsFixed) {
            props.Width  = control.Width;
            props.Height = control.Height;
            props.X = control.X;
            props.Y = control.Y;
        } else {
            const own  = node.properties || {};
            const req  = control.SizeRequest();
            const was  = control.__built || req;
            if (Dictionary.Has(own, "Width")  || req[0] !== was[0]) props.Width  = req[0];
            if (Dictionary.Has(own, "Height") || req[1] !== was[1]) props.Height = req[1];
        }

        /* The name is the one thing about a stand-in the designer does own:
         * it is what the form's handlers will be named after. */
        return { ...node, name: control.Name, properties: props };
    }

    /*
     * **`Serialize` walks the subtree in the runtime, and the runtime does not
     * know what a stand-in is.** It writes one as the `Component` it really is,
     * with the tint and the arrangement the drawing gave it -- so a `Report`
     * two levels down came back from a save as `"type": "Component"`, and the
     * application lost `Paper`, `PageCount` and the rest. Only the surface's own
     * children went through `nodeOf`, so a component directly on the form was
     * fine and the same one inside a panel was not.
     *
     * The runtime still decides *which* children are written (none for a
     * component or a list drawing its `item`), and this only swaps a stand-in's
     * entry for the node it carries: `node.children` lists `Children` in order,
     * with a notebook's strip widgets after them, marked. The X/Y rule is the
     * runtime's own (`serializeChildren`), so a node with no stand-in in it comes
     * out exactly as `Serialize` wrote it.
     */
    standInsBack(control, node) {
        const kids = node.children;
        if (!kids) return node;

        const fixed = control.Arrangement === "Fixed";
        const back  = (c, n, isFixed) =>
            c.__node ? this.nodeOf(c, isFixed) : this.standInsBack(c, n);

        control.Children.forEach((c, i) => {
            if (i < kids.length) kids[i] = back(c, kids[i], fixed);
        });

        if (control instanceof Notebook) {
            for (const where of ["Start", "End"]) {
                const c  = control.GetAction(where);
                const at = kids.findIndex((n) => n.strip === where);
                if (c && at >= 0) kids[at] = { ...back(c, kids[at], false), strip: where };
            }
        }
        return node;
    }

    /* Which way a container runs.  One word for every container -- a Panel
     * arranged as a row and a Split split across answer the same way. */
    runsHorizontal(container) {
        return container.Arrangement === "Horizontal";
    }

    /* Where X/Y mean something.  Anywhere else the parent decides the position,
     * so dragging a control has to reorder it instead of moving it. */
    isFixed(container) {
        return this.placementOf(container) === "Coordinates";
    }

    /* The topmost child of `box` at a point given in the surface's coordinates
     * -- `PickAt` asks in the container's own, and the two differ for anything
     * that is not the surface itself. */
    pickIn(box, x, y) {
        const local = box === this.surface
            ? [x, y]
            : (box.LocalPoint(x, y, this.surface) || [x, y]);

        return box.PickAt(local[0], local[1]);
    }

    /*
     * Where a control may go without leaving the room its container gives it.
     *
     * The left and top edges were always held at 0, and the far ones were held
     * by nothing -- so with a `Padding` on the form (or on a panel) a control
     * could be dropped, dragged or nudged out past the right and bottom edge of
     * the content box, and the running form clipped or grew around it. 0 is the
     * content box's origin and `Bounds()` is its size, which is also what the
     * surface wears the padding for.
     *
     * A room that has not been laid out (0x0) says nothing, and a control bigger
     * than the room stays at 0: the near edge wins, as it always did.
     */
    keepInside(parent, x, y, w, h) {
        const room = parent ? parent.ClientBounds() : null;
        const fx = room && room.Width  > 0 ? Math.min(x, room.Width  - w) : x;
        const fy = room && room.Height > 0 ? Math.min(y, room.Height - h) : y;

        return [Math.max(0, fx), Math.max(0, fy)];
    }

    /*
     * **A control added to a grid is sized like its neighbour.** The palette's
     * starting size is a *minimum*, and in a homogeneous grid one cell's
     * minimum is every column's: a Button added to the calculator's keypad
     * came with 110x34 and widened all four columns and the window with them,
     * while every key around it declared no size and filled its cell. So when
     * the control before the new one (after it, at the front) declares no
     * size, the new one takes its cell the same way -- its alignments and
     * expansion copied, no Width/Height. A neighbour with a size of its own
     * says the grid is laid out by sizes, and the palette's stands.
     */
    gridNeighbour(target, at) {
        if (!(target instanceof Grid)) return null;
        const kids = target.Children;
        const i    = at === null || at === undefined || at > kids.length ? kids.length : at;
        return kids[i - 1] || kids[i] || null;
    }

    takesCell(widget, like) {
        if (!like) return false;
        /* `SizeRequest` and not `Width`, which reads the allocation when nothing
         * was declared: every key on the canvas answers its cell. */
        const [rw, rh] = like.SizeRequest();
        if (rw > 0 || rh > 0) return false;
        for (const key of ["HAlign", "VAlign", "HExpand", "VExpand"])
            widget[key] = like[key];
        return true;
    }

    /* The size a control is placed with: what it asked for, else what it drew. */
    placedSize(c) {
        const b = c.Bounds();
        return { w: c.Width > 0 ? c.Width : b.Width,
                 h: c.Height > 0 ? c.Height : b.Height };
    }

    /* The container a control sits in, which is not always the surface. */
    parentOf(control, from = this.surface) {
        for (const c of from.Children) {
            if (c === control) return from;
            if ("Children" in c) {
                const deeper = this.parentOf(control, c);
                if (deeper) return deeper;
            }
        }
        return null;
    }

    /* Loads an already-parsed tree, so a tab can be switched without going
     * through disk: the caller is responsible for the in-memory state. */
    loadRoot(root, path) {
        this.path = path;
        this.root = root;

        this.select(null);
        this.undoStack = [];
        this.redoStack = [];
        this.savedDepth = this._dirty ? -1 : 0;
        this.buildSurface(this.root);

        this.syncSize();
    }

    save() {
        if (!this.path) return false;

        File.SaveJson(this.path, this.serializeForm());
        /* **The tab is told what is on disk now, here and not by the caller.**
         * The tab's watch compares the file with the last bytes it knows of,
         * and renaming a control saves from here without going through the
         * tab: the watch then took the IDE's own write for somebody else's,
         * the tab said the file had changed on disk, and Save All refused to
         * write it -- so everything designed after a rename was lost at the
         * next save, with a notice that blamed nobody in particular. */
        if (this.ide.project && Path.Within(this.path, this.ide.project))
            this.ide.tabs.wrote(Path.Relative(this.path, this.ide.project));
        this.root  = this.serializeForm();
        /* A run of one gesture (a nudge, a grid field being typed) ends here:
         * what comes after the save is a step of its own, or undoing it would
         * land on the saved depth with something else on screen. */
        this.undoMerge = undefined;
        this.grid.closeEdit();
        this.dirty = false;
        this.refresh();
        return true;
    }

    /* The current surface as a serializable form tree. The root holds the
     * last load: it stops reflecting the surface the moment the user moves
     * a control, so any per-tab state must rebuild from this instead. */
    /*
     * The file as it will be written.  The designer models the controls and the
     * form's properties; everything *else* the node came in with is carried over
     * untouched -- `menus` above all, which cannot be reconstructed from the
     * surface and which saving used to drop on the floor.
     *
     * Spreading the root first also keeps the key order the file was read in.
     */
    serializeForm() {
        const root = this.root || {};
        const parts = this.parts.map((part) => part.Serialize());

        const out = {
            ...root,
            format: "bintana-form/1",
            class: root.class || Path.Stem(this.path || ""),
            properties: root.properties || {},
        };

        /* The surface is the truth for both lists: a component added, deleted,
         * renamed or edited since the file was read is what is written. */
        delete out.components;
        delete out.children;
        if (parts.length) out.components = parts;
        /* As the runtime's own `serializeChildren` does: a child of a box has
         * no coordinates and only the size it asked for. `true` here saved a
         * `Vertical` form with every top-level child pinned to the size it was
         * drawn at, so the running form could not get smaller either. */
        const fixed = this.isFixed(this.surface);
        out.children = this.surface.Children.map((c) => this.nodeOf(c, fixed));
        return out;
    }

    touch(dirty = true) {
        this._dirty = dirty;
        /* Every edit goes through here, which is what makes it the one place a
         * version can be kept: `TabSet.contentOf` serialises this form and
         * caches it by this number, and it is asked for on every caret move. */
        this.version++;
        this.refresh();
    }

    refresh() {
        const has = this.selection.length > 0;

        /* Both are cheap and both are no-ops when nothing they show changed,
         * which is what lets them hang off the one call every edit and every
         * selection already makes. */
        this.tree.refresh();
        this.tree.sync();
        if (this.workspace.partsTray) this.workspace.partsTray.refresh();

        /*
         * **Three assignments for twelve places**, and the reason to say it that
         * way is what this replaced. Each of these commands appears four times
         * -- the toolbar button, the Edit menu, the canvas menu and the tree
         * menu -- and their availability used to be written here for the buttons
         * and the context menus, and *again* in `MainForm.refresh` for the menu
         * bar, as `design && designer.selected !== null`. Two files, two
         * expressions, one command: whether they agreed was not answerable by
         * reading either.
         *
         * A command greys out in every place it appears from one assignment
         * because that is what an `Action` is for -- and a control bound to one
         * now *refuses* an `Enabled` of its own, so the second place cannot
         * come back.
         */
        this.ide.ActDelCtl.Enabled = has;
        this.ide.ActDesignReport.Enabled =
            this.selection.length === 1 && this.isReportControl(this.selection[0]);
        this.ide.ActRaise.Enabled  = this.canStep(true);
        this.ide.ActLower.Enabled  = this.canStep(false);
        this.ide.ActToFront.Enabled = this.canStep(true);
        this.ide.ActToBack.Enabled  = this.canStep(false);

        /* Renaming is two things with one condition: the canvas's command
         * renames the selection, the tree's renames the row the pointer is on.
         * Both are commands now -- a named item cannot be in a menu that each
         * form's tree carries. */
        this.ide.ActRenameCtl.Enabled = has;
        const host = this.pageHost();
        this.ide.ActAddPage.Enabled   = host !== null;
        this.ide.ActPrevPage.Enabled  = host !== null && host.Current > 0;
        this.ide.ActNextPage.Enabled  = host !== null && host.Current < host.Count - 1;
        this.ide.ActTrRename.Enabled  = has;
        /* Saving is the toolbar's -- one Save for a form and for a .js, enabled
         * by `refresh()` from the same `isDirty()` the menu's Ctrl+S reads.  A
         * second button for it in the design bar answered a question the panel
         * does not ask, and could disagree with the first about whether there
         * was anything to save. */

        /*
         * The decoration over the board, which is what the form will be shown
         * with: its caption if it has one, the class otherwise -- the same order
         * a window title follows, and the class is what a form with no caption is
         * known by -- and its icon, which the window manager shows too.
         *
         * A component is not a window and has no title bar, the same reason the
         * property grid offers it no `Text`.
         */
        const props = (this.root && this.root.properties) || {};

        this.titlebar.Visible = !(this.root && this.isComponent(this.root.class));
        this.titlebar.Text    = props.Text || (this.root && this.root.class) || "";
        this.titlebar.Icon    = props.Icon || "";

        /*
         * And the form's own menu bar, under it.  A component is not a window
         * and has neither -- the same condition, said once.
         *
         * `setSpec` is cheap when nothing changed, which is what lets it hang
         * off a call that also runs on every change of selection; when something
         * did change the bar's height may have, and the canvas is what has to
         * give the room up or take it back.
         */
        if (this.menubar) {
            const menus = this.titlebar.Visible ? this.menus() : [];

            this.menubar.setSpec(menus, (this.root && this.root.actions) || []);

            /*
             * And the canvas, whenever the two disagree -- which covers the bar
             * appearing, going away, and the one case a "did it change?" answer
             * would miss: the height is measured off a real menu bar, and until
             * the IDE's own window has been laid out there is nothing to measure,
             * so the first answer can be the fallback and the second the truth.
             * Comparing costs a subtraction and cannot go stale.
             */
            const want = this.clientSize();
            if (this.surface.Height !== want.h || this.surface.Width !== want.w)
                this.syncSize();
        }
        this.ide.refresh();
    }

    /*
     * Takes the shared side panel over.
     *
     * The palette, the control tree and the property grid all speak about *the*
     * selection, and there is one because there is one active tab -- so the
     * three widgets are the IDE's and the designer being switched to is what
     * fills them in.  `refresh` covers the tree and the buttons; the other two
     * say so here.
     */
    adopt() {
        this.showTool();
        this.refresh();
        this.grid.adopt();
    }

    canUndo() { return this.undoStack.length > 0; }
    canRedo() { return this.redoStack.length > 0; }

    /*
     * Depth, **one place at a time**.  Selecting a control does not move it; a
     * step moves the selected controls one sibling forward or back, and the
     * buttons are the only road to the all-the-way `Raise`/`Lower` now.  A
     * control already at the end of the row or the stack has nowhere to go and
     * is not an edit.
     */
    canStep(toFront) {
        return this.selection.some((control) => {
            if (typeof control.MoveForward !== "function") return false;
            const parent = this.parentOf(control);
            const at = parent && parent.Children ? parent.Children.indexOf(control) : -1;
            if (at < 0) return false;
            return toFront ? at < parent.Children.length - 1 : at > 0;
        });
    }

    restack(toFront) {
        if (!this.selection.length) return;

        const moves = [];
        for (const control of this.selection) {
            if (typeof control.MoveForward !== "function") continue;

            const parent = this.parentOf(control);
            const at = parent && parent.Children ? parent.Children.indexOf(control) : -1;
            if (at < 0) continue;
            if (toFront ? at >= parent.Children.length - 1 : at <= 0) continue;

            moves.push({ control, parent, at });
        }
        if (!moves.length) return;

        this.pushUndo();

        /* From the front backwards when moving forward, and from the back
         * forwards when moving back, so two selected controls do not step over
         * one another.  Different parents are independent. */
        moves.sort((a, b) => {
            if (a.parent !== b.parent) return 0;
            return toFront ? b.at - a.at : a.at - b.at;
        });

        for (const move of moves) {
            if (toFront) move.control.MoveForward();
            else         move.control.MoveBackward();
        }
        this.chrome.position();
        this.touch();
    }

    /*
     * The all-the-way pair the menu carries: `Raise`/`Lower`, which are the
     * runtime's verbs for it.  The selection keeps its relative order -- the
     * forward road raises in order, the backward road lowers in reverse -- and
     * a control already at that end is not an edit.
     */
    restackAll(toFront) {
        if (!this.selection.length) return;

        const moves = [];
        for (const control of this.selection) {
            if (typeof control.Raise !== "function") continue;

            const parent = this.parentOf(control);
            const at = parent && parent.Children ? parent.Children.indexOf(control) : -1;
            if (at < 0) continue;
            if (toFront ? at >= parent.Children.length - 1 : at <= 0) continue;
            moves.push(control);
        }
        if (!moves.length) return;

        this.pushUndo();
        for (const control of toFront ? moves : moves.slice().reverse()) {
            if (toFront) control.Raise();
            else         control.Lower();
        }
        this.chrome.position();
        this.touch();
    }

    /*
     * Even spacing: the outer two stay where they are and the rest share out the
     * gap.  With fewer than three there is nothing to share.
     *
     * It is measured in surface coordinates but applied as a delta on X/Y, which
     * are relative to the container: that way it works the same when the selected
     * controls live in different containers.
     */
    distribute(axis) {
        if (this.selection.length < 3) return;

        const horizontal = axis === "h";
        const items = this.selection
            .map((c) => ({ c, r: this.rectOf(c) }))
            .filter((it) => it.r)
            .sort((a, b) => (horizontal ? a.r.x - b.r.x : a.r.y - b.r.y));

        if (items.length < 3) return;
        this.pushUndo();

        const first = items[0].r, last = items[items.length - 1].r;
        const span  = horizontal ? (last.x + last.w) - first.x
                                 : (last.y + last.h) - first.y;
        const used  = items.reduce((n, it) => n + (horizontal ? it.r.w : it.r.h), 0);
        const gap   = (span - used) / (items.length - 1);

        let at = (horizontal ? first.x + first.w : first.y + first.h);
        for (let i = 1; i < items.length - 1; i++) {
            at += gap;

            const { c, r } = items[i];
            const target = Math.round(at);
            if (horizontal) c.Move(c.X + (target - r.x), c.Y);
            else            c.Move(c.X, c.Y + (target - r.y));

            at += horizontal ? r.w : r.h;
        }

        this.chrome.position();
        this.grid.fill();
        this.touch();
    }

    /* --- de coordenadas a cajas -----------------------------------------------
     *
     * Controls placed by hand, turned into the rows, columns and grids they
     * were a drawing of (`Arrange` reads the rectangles). Two gestures, one
     * command:
     *
     * - **Several siblings selected** in a container that places by coordinate
     *   are wrapped in a new container where they were, and the rest of the
     *   form is left alone -- one region at a time, which is how a `Fixed`
     *   form becomes boxes with a `Fixed` per region.
     * - **Nothing selected, or one `Panel`**, converts that container in place:
     *   the form (or the panel) itself becomes the box.
     *
     * It is done on the `.form` and not on the live controls -- the snapshot
     * the undo keeps, rewritten and restored -- so it is one undo, and every
     * control keeps its name and with it the handlers the `.js` holds.
     */

    /* What is converted, or null: `{ parent, chosen, inPlace }`. */
    arrangeTarget() {
        const sel = this.selection;
        const whole = (c) => c && (c === this.surface || c.constructor.name === "Panel") &&
                             this.isFixed(c) && c.Children.length > 0;
        if (!sel.length)
            return whole(this.surface)
                ? { parent: this.surface, chosen: this.surface.Children.slice(), inPlace: true }
                : null;
        if (sel.length === 1)
            return whole(sel[0]) ? { parent: sel[0], chosen: sel[0].Children.slice(), inPlace: true }
                                 : null;
        const parent = this.parentOf(sel[0]);
        if (!parent || !this.isFixed(parent) || sel.some((c) => this.parentOf(c) !== parent))
            return null;
        return { parent, chosen: sel.slice(), inPlace: false };
    }

    canArrange() {
        return !!this.path && this.arrangeTarget() !== null;
    }

    arrangeSelection() {
        const target = this.arrangeTarget();
        if (!target) return false;
        const { parent, chosen, inPlace } = target;

        /* The slots the drawing gave them, not what is drawn inside: a Button
         * declared 80x32 draws its face 46x24, and the box has to keep the 80
         * for the row to come out as wide as it was. */
        const items = [];
        for (const c of chosen) {
            items.push({ key: c.Name, x: c.X, y: c.Y, w: c.Width, h: c.Height,
                         grows: ARRANGE_GROWS.includes(c.constructor.name),
                         field: ARRANGE_FIELDS.includes(c.constructor.name) });
        }
        if (items.length < (inPlace ? 1 : 2)) return false;

        let frame = null, margin = 0;
        if (inPlace) {
            const at = topLeft(items);
            margin = Math.max(0, Math.min(at.x, at.y));
            const w = parent === this.surface ? this.clientSize().w : parent.Width;
            const h = parent === this.surface ? this.clientSize().h : parent.Height;
            frame = { x: margin, y: margin, w: w - 2 * margin, h: h - 2 * margin };
        }
        const plan = Arrange.plan(items, frame);
        if (!plan || plan.kind === "Fixed") {
            this.ide.log(Locale.Text("Nothing to arrange: those controls overlap, so no row or column can be read from them.\n"));
            return false;
        }

        const snap = JSON.parse(this.snapshot());
        const list = parent === this.surface ? snap.children
                                             : findNode(snap.children, parent.Name).children;
        const byName = {};
        for (const n of list) byName[n.name] = n;

        const claimed = [];
        const build = (p) => {
            if (p.kind === "Leaf") {
                const n = JSON.parse(JSON.stringify(byName[p.key]));
                const props = n.properties || (n.properties = {});
                for (const k of ["X", "Y", "HAlign", "VAlign", "HExpand", "VExpand", "Expand"])
                    delete props[k];
                for (const k in p.props) props[k] = p.props[k];
                return n;
            }
            const name = this.uniqueName(p.kind === "Grid" ? "Grid" : "Panel", claimed);
            claimed.push(name);
            const props = { ...p.props };
            if (p.kind === "Box") {
                props.Arrangement = p.horizontal ? "Horizontal" : "Vertical";
                if (p.spacing) props.Spacing = p.spacing;
            } else if (p.kind === "Grid") {
                props.Columns = p.columns;
                if (p.columnSpacing) props.ColumnSpacing = p.columnSpacing;
                if (p.rowSpacing) props.RowSpacing = p.rowSpacing;
            } else {
                props.Width  = p.rect.w;
                props.Height = p.rect.h;
            }
            const children = p.kind === "Fixed"
                ? p.children.map((c) => {
                      const n = JSON.parse(JSON.stringify(byName[c.key]));
                      n.properties = { ...(n.properties || {}), X: c.x, Y: c.y };
                      return n;
                  })
                : p.children.map(build);
            return { type: p.kind === "Grid" ? "Grid" : "Panel", name, properties: props, children };
        };

        this.pushUndo();
        let made;
        if (inPlace) {
            /* The container itself becomes the box; a grid at the top goes in a
             * column of one, since only a Panel and a form take `Arrangement`. */
            const top = plan.kind === "Box" ? plan
                      : { kind: "Box", horizontal: false, spacing: 0, props: {},
                          children: [{ ...plan, props: { HAlign: "Fill", VAlign: "Start" } }] };
            const box = build(top);
            const props = parent === this.surface ? snap.properties
                                                  : findNode(snap.children, parent.Name).properties;
            props.Arrangement = box.properties.Arrangement;
            if (box.properties.Spacing) props.Spacing = box.properties.Spacing;
            else delete props.Spacing;
            /* A form insets its contents with Margin; a Panel's Margin is room
             * outside it, so its inside is Padding. */
            if (margin) props[parent === this.surface ? "Margin" : "Padding"] = margin;
            list.splice(0, list.length, ...box.children);
            made = parent === this.surface ? [] : [parent.Name];
        } else {
            const wrapper = build(plan);
            wrapper.properties = { ...wrapper.properties, X: plan.rect.x, Y: plan.rect.y,
                                   Width: plan.rect.w, Height: plan.rect.h };
            const at = list.findIndex((n) => items.some((it) => it.key === n.name));
            const kept = list.filter((n) => !items.some((it) => it.key === n.name));
            kept.splice(list.slice(0, at).filter((n) => !items.some((it) => it.key === n.name)).length,
                        0, wrapper);
            list.splice(0, list.length, ...kept);
            made = [wrapper.name];
        }
        snap.selected = made;
        this.restore(JSON.stringify(snap));
        this.touch();

        const left = Arrange.fixedCount(plan);
        this.ide.log((made.length
            ? Locale.Plural("Arranged {0} control into {1}", "Arranged {0} controls into {1}",
                            items.length, made[0])
            : Locale.Plural("Arranged {0} control on the form", "Arranged {0} controls on the form",
                            items.length)) +
            (left ? Locale.Plural("; {0} overlapping one stays placed by coordinate in a panel of its own",
                                  "; {0} overlapping ones stay placed by coordinate in a panel of their own",
                                  left) : "") +
            ".\n");
        return true;
    }

    /* --- alinear ------------------------------------------------------------
     *
     * The whole point of selecting several.  Alignment is against the primary --
     * the last one touched -- which is every designer's convention and the only
     * one that lets the user decide the result.
     */
    align(how) {
        const anchor = this.selected;
        if (!anchor || typeof anchor.Bounds !== "function") return;

        /*
         * The two centre commands are the ones that also make sense with one
         * control: with one, they centre it in the container it lives in; with
         * several, the others are pulled onto the primary's centre line.  The
         * rest are edge or size relations and need somebody to relate to.
         */
        if (how === "centreH" || how === "centreV") {
            const horizontal = how === "centreH";
            const moves = [];

            if (this.selection.length < 2) {
                const one = this.centreMove(anchor, horizontal, !horizontal);
                if (one) moves.push(one);
            } else {
                const cx = anchor.X + anchor.Width / 2;
                const cy = anchor.Y + anchor.Height / 2;

                for (const c of this.selection) {
                    if (c === anchor || typeof c.Move !== "function") continue;

                    const x = horizontal ? Math.max(0, Math.round(cx - c.Width / 2)) : c.X;
                    const y = horizontal ? c.Y : Math.max(0, Math.round(cy - c.Height / 2));
                    if (x !== c.X || y !== c.Y) moves.push({ control: c, x, y });
                }
            }

            if (!moves.length) return;
            this.pushUndo();
            for (const move of moves) move.control.Move(move.x, move.y);
            this.chrome.position();
            this.grid.fill();
            this.touch();
            return;
        }

        if (this.selection.length < 2) return;

        /*
         * Aligned on the edges one can *see*, not on the coordinates: a theme
         * draws a Button's face inside its box (17 px a side here), so aligning
         * declared X left a button and a label visibly out of line -- which is
         * not what anyone means by align.
         *
         * The inset comes from the *size* difference, and sizes do not go stale:
         * a control moved a moment ago still reports last frame's position, so
         * computing from drawn positions would align against where things used
         * to be.
         */
        const at = this.inset(anchor);
        this.pushUndo();

        for (const c of this.selection) {
            if (c === anchor || typeof c.Move !== "function") continue;
            const in_ = this.inset(c);

            switch (how) {
            case "left":
                c.Move(Math.max(0, anchor.X + at.x - in_.x), c.Y);
                break;
            case "right":
                c.Move(Math.max(0, anchor.X + anchor.Width - at.x - (c.Width - in_.x)), c.Y);
                break;
            case "top":
                c.Move(c.X, Math.max(0, anchor.Y + at.y - in_.y));
                break;
            case "bottom":
                c.Move(c.X, Math.max(0, anchor.Y + anchor.Height - at.y - (c.Height - in_.y)));
                break;
            /* Same *drawn* size: two controls with different insets need
             * different requests to come out looking the same. */
            case "width":
                c.Resize(Math.max(MIN_SIZE, anchor.Width - 2 * at.x + 2 * in_.x), c.Height);
                break;
            case "height":
                c.Resize(c.Width, Math.max(MIN_SIZE, anchor.Height - 2 * at.y + 2 * in_.y));
                break;
            }
        }

        this.chrome.position();
        this.grid.fill();
        this.touch();
    }

    /* Where centring one control in its parent would put it, or null when it is
     * already there.  The parent's declared width is the coordinate space the
     * child's X/Y are written in; a `Panel` stretched by a box keeps its drawn
     * size as the design, the same rule the fixed surface uses. */
    centreMove(control, horizontal, vertical) {
        if (typeof control.Move !== "function") return null;

        const parent = this.parentOf(control);
        if (!parent) return null;

        const width  = parent.Width  > 0 ? parent.Width  : parent.ClientBounds().Width;
        const height = parent.Height > 0 ? parent.Height : parent.ClientBounds().Height;
        const x = horizontal ? Math.max(0, Math.round((width  - control.Width)  / 2)) : control.X;
        const y = vertical   ? Math.max(0, Math.round((height - control.Height) / 2)) : control.Y;

        if (x === control.X && y === control.Y) return null;
        return { control, x, y };
    }

    /* Centre every selected control in its own container, both axes. */
    centreIn() {
        if (!this.selection.length) return;

        const moves = [];
        for (const control of this.selection) {
            const move = this.centreMove(control, true, true);
            if (move) moves.push(move);
        }
        if (!moves.length) return;

        this.pushUndo();
        for (const move of moves) move.control.Move(move.x, move.y);
        this.chrome.position();
        this.grid.fill();
        this.touch();
    }

    /* --- seleccion -------------------------------------------------------- */

    /* The layout is asked: that way it lands correctly inside a Panel or a
     * Frame, whose border and label shift the content by whatever the theme
     * decides.
     *
     * ...and then the *room* a control keeps inside its own size is asked for
     * too. A `Separator`'s room is a CSS margin and GTK picks by the border
     * box -- the rule -- so a click on the space around a rule landed on the
     * bar the separator is in, or on nothing at all when the separator sits
     * directly on the surface, and a separator with room could not be selected
     * on the canvas. The search runs from the surface, topmost first, and
     * finds exactly the controls whose rectangle is bigger than what GTK
     * picks by. */
    hitTest(x, y) {
        const picked = this.owner(this.surface.PickAt(x, y));
        return this.roomAt(this.surface, x, y) || picked;
    }

    /*
     * The innermost control *keeping room* whose rectangle contains the point,
     * topmost first, or null.
     *
     * Ordinary controls are never returned: GTK already tested their border
     * box, which is the same rectangle, so a hit inside one would have come
     * back from the pick. Hidden controls are skipped -- a page nobody is
     * looking at keeps the rectangles it had, and a stale one would swallow
     * clicks -- and a page container is walked into along the page it shows,
     * for the same reason.
     */
    roomAt(within, x, y) {
        if (!within || !("Children" in within)) return null;

        let kids = within.Children;

        /* A page container shows one page and the designer edits what is on
         * screen, which is `Current` here (the design value). */
        if (this.pages(within) && within.Current >= 0 && within.Current < kids.length)
            kids = [kids[within.Current]];

        for (let i = kids.length - 1; i >= 0; i--) {
            const kid = kids[i];
            if (kid.Visible === false) continue;

            const deeper = this.roomAt(kid, x, y);
            if (deeper) return deeper;

            if (!this.keepsRoom(kid)) continue;

            const r = this.rectOf(kid);
            if (r && x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h)
                return kid;
        }
        return null;
    }

    /*
     * Whether a control keeps room inside its own size, which is what makes
     * its rectangle bigger than the box GTK picks by.
     *
     * The room is a CSS margin of the control's *own* rule -- a `Separator`'s,
     * when its size across the rule is more than the one-pixel rule -- and
     * `StyleRule()` answers exactly the CSS the widget is wearing. Asking the
     * mechanism itself is what keeps this from being a table of class names
     * that the next control with room would have to be added to; `Margin`, the
     * property, is GTK's and never reaches this rule.
     */
    keepsRoom(control) {
        return new Regex(/(^|[;\s])margin-(left|right|top|bottom):/).IsMatch(control.StyleRule());
    }

    /*
     * The control a hit belongs to.
     *
     * `PickAt` answers with the topmost widget at a point *at any depth*, and
     * inside a list showing an item that widget is part of a drawing rather than
     * of the form -- selecting it would put a component's own label in the
     * property grid. What the pointer means there is the list.
     */
    owner(widget) {
        /*
         * The climb is only to find out *whether* this is inside a preview: what
         * comes back is the widget that was hit, unless one of its ancestors is
         * a list showing an item -- and then it is that list. Returning the
         * ancestor in the ordinary case instead is a control inside a `Panel`
         * selecting the panel, which is what the first version of this did.
         */
        /* **And a component is what was hit, not what it is made of** -- the
         * outermost one, since one can hold another. A click on a `Chart` from
         * `lib/charts` selected the `DrawingArea` it draws in, with that
         * control's grid and its handlers on offer, as if it were the form's. */
        let hit = widget;
        for (let w = widget; w; ) {
            const parent = this.parentOf(w);

            if (!parent || parent === this.surface) return hit;
            if (parent.Item || parent.__node) return parent;
            if (this.isReportControl(parent)) return parent;
            if (parent instanceof Component) hit = parent;
            w = parent;
        }
        return hit;
    }

    /* Every control of the form, at any depth.  Which is what `ControlTree`
     * shows, and how a name coming back from it is resolved to a control. */
    allControls(container = this.surface, out = []) {
        for (const c of container.Children) {
            out.push(c);
            if (this.walksInto(c)) this.allControls(c, out);
        }
        return out;
    }

    /*
     * Whether what is inside `c` is this form's controls.
     *
     * A list showing its design-time item is not walked into: what is in it is
     * a drawing of a component and not this form's controls, so the tree must
     * not list it, a name must not collide with it, and aligning or deleting
     * must not reach it. **Nor is a component**, a project's stand-in (`__node`)
     * or one of a library's built for real: what it holds belongs to its own
     * form. `examples/charts` places four `Chart`s from `lib/charts`, each with
     * a `DrawingArea` named `Canvas` inside, and opening the form threw
     * "the tree already has a 'Canvas'" -- the control tree had walked into
     * them. The container itself is a control like any other, listed above.
     */
    walksInto(c) {
        return "Children" in c && !c.Item && !c.__node && !(c instanceof Component);
    }

    /* --- non-visual parts --------------------------------------------------
     *
     * A `Timer` is declared on the form and has no rectangle, so it is not a
     * child of the surface and not in `allControls`.  The designer keeps the
     * live objects here; the `.form` says them in `components`.
     */
    /** whether `type` is a part the runtime can declare on a form */
    isPart(type) { return FormPart.Types().includes(type); }

    /** the parts the drawn form owns, in declaration order */
    allParts() { return this.parts; }

    /* Builds the `components` list of a node, replacing what was there.  The
     * parts are not attached to a form: the designer is drawing one, and a
     * Timer must not start in the IDE. */
    buildParts(root) {
        for (const part of this.parts) part.__detach();
        this.parts = [];

        const specs = root && root.components;
        if (specs === undefined || specs === null) return;
        if (!Array.isArray(specs))
            throw new TypeError("form: \"components\" is not a list");

        const seen = new Set();
        for (const node of specs) {
            if (!node || typeof node !== "object" || Array.isArray(node))
                throw new TypeError("form: a component is not an object");
            if (typeof node.type !== "string" || !node.type)
                throw new TypeError("form: a component has no type");
            if (typeof node.name !== "string" || !CLASS_NAME.IsMatch(node.name))
                throw new TypeError(`form: '${node.name}' is not a usable component name`);
            if (seen.has(node.name) ||
                this.allControls().some((c) => c.Name === node.name) ||
                node.name in Form.prototype)
                throw new TypeError(`form: a form already has a member named '${node.name}'`);
            seen.add(node.name);

            const part = FormPart.New(node.type);
            part.Name = node.name;
            part.__setDesigning(true);
            part.Apply(node.properties || {});
            this.parts.push(part);
        }
    }

    /* A component added from the palette: no point, because there is nowhere
     * to put it. */
    addPart(type) {
        if (!this.path || !this.isPart(type)) return null;

        this.pushUndo();
        const part = FormPart.New(type);
        part.Name = this.uniqueName(type);
        part.__setDesigning(true);
        this.parts.push(part);

        this.select(part);
        this.touch();
        return part;
    }

    removePart(part) {
        const at = this.parts.indexOf(part);
        if (at < 0) return false;
        part.__detach();
        this.parts.splice(at, 1);
        return true;
    }

    /* Where a new control ends up: inside the selected container, which is what
     * one expects right after drawing a Panel. */
    dropTarget() {
        const s = this.selected;
        return s && "Children" in s ? s : this.surface;
    }

    /* --- seleccion multiple -------------------------------------------------
     *
     * `selected` is the primary: the last one picked.  It is the one the property
     * grid shows and the one that can be resized; the rest come along for moves
     * and for set operations.
     */
    get selected() {
        return this.selection.length ? this.selection[this.selection.length - 1] : null;
    }

    select(widget) {
        this.setSelection(widget ? [widget] : []);
    }

    setSelection(controls) {
        /* If a container is selected, its descendants do not come separately:
         * moving them as well as the parent would shift them twice. */
        this.selection = controls.filter(
            (c) => !controls.some((other) => other !== c && this.contains(other, c)));

        if (this.selected) this.reveal(this.selected);
        this.chrome.position();
        this.grid.fill();
        this.refresh();
    }

    contains(container, control) {
        if (!("Children" in container)) return false;
        for (const child of container.Children) {
            if (child === control || this.contains(child, control)) return true;
        }
        return false;
    }

    toggle(control) {
        const at = this.selection.indexOf(control);
        if (at < 0) this.setSelection([...this.selection, control]);
        else        this.setSelection(this.selection.filter((c) => c !== control));
    }

    /* --- mouse ------------------------------------------------------------ */

    mouseDown(x, y, button, ctrl) {
        this.glass.SetFocus();      /* so the keys arrive here */

        const grabbed = this.chrome.handleAt(x, y);
        if (grabbed) {
            this.beginDrag(grabbed, x, y);
            return;
        }

        /* After a control's handles: with a control against the form's edge the
         * two grips overlap, and the selected control is what the eye is on. */
        const edge = this.chrome.formHandleAt(x, y);
        if (edge) {
            this.beginFormDrag(edge, x, y);
            return;
        }

        const hit = this.hitTest(x, y);

        /*
         * A press on a tab (or a switcher's button) is a page, not the
         * container: the real strip is under the Glass and never sees it, so
         * the container is asked which page is there. Ctrl keeps its meaning
         * everywhere else on the canvas, the container's toggle.
         *
         * **Nothing happens on the press**, because the strip is also where
         * the container is grabbed: a `Switcher`'s buttons span its whole
         * strip and its body is the page, so there is nowhere else to drag it
         * from. A press that moves `TAB_DRAG` pixels selects the container and
         * moves it, on the page it was on (`mouseMove`); one released where it
         * was is a click, and shows and selects the page -- the tab sheet
         * being clicked, as in Delphi (`mouseUp`).
         */
        if (hit && !ctrl && this.pages(hit) && !hit.__node) {
            const b  = hit.Bounds(this.surface);
            const at = b ? hit.PageAt(x - b.X, y - b.Y) : -1;
            if (at >= 0) {
                this.tabPress = { host: hit, at, x, y };
                return;
            }
        }

        if (!hit) {
            /* On the background: dragging draws a selection rectangle. */
            if (!ctrl) this.select(null);
            this.beginBand(x, y);
            return;
        }

        if (ctrl) {
            this.toggle(hit);
            return;                 /* ctrl+clic elige, no arrastra */
        }

        /* Clicking one already selected keeps the set, so several can be dragged
         * at once. */
        if (!this.selection.includes(hit)) this.select(hit);
        this.beginDrag("move", x, y);
    }

    /*
     * Resizing the form by its border.  What changes is the root node's size,
     * not a widget's -- the form is not on the surface, it *is* the surface --
     * so this goes through setFormProperty like the grid's Width row, and the
     * grid follows along as it is dragged.
     */
    beginFormDrag(mode, x, y) {
        const { w, h } = this.formSize();
        this.formDrag = { mode, x0: x, y0: y, startW: w, startH: h,
                          base: this.childGeometry(), before: this.snapshot() };
    }

    dragForm(x, y, noSnap) {
        const d  = this.formDrag;
        const dx = noSnap ? x - d.x0 : snap(x - d.x0);
        const dy = noSnap ? y - d.y0 : snap(y - d.y0);

        const w = d.mode === "s" ? d.startW : Math.max(FORM_MIN, d.startW + dx);
        const h = d.mode === "e" ? d.startH : Math.max(FORM_MIN, d.startH + dy);

        this.setFormProperty("Width", w);
        this.setFormProperty("Height", h);
        this.chrome.layout();
        this.ide.refresh();      /* the status bar reads the size as it changes */
    }

    beginDrag(mode, x, y) {
        const s = this.selected;
        /* Where the cursor grabbed the control, measured now that its real
         * position is allocated.  That distance does not change during the drag,
         * so on release the corner is known without measuring again: just moved,
         * the layout would still report the old position. */
        const corner = s.OriginIn(this.surface) || [s.X, s.Y];

        this.drag = {
            mode,
            x0: x, y0: y,
            startX: s.X, startY: s.Y,
            startW: s.Width, startH: s.Height,
            grabX: x - corner[0], grabY: y - corner[1],
            /* The set moves together, each from where it was. */
            starts: this.selection.map((c) => ({ c, x: c.X, y: c.Y })),
            /* In a box there is nowhere to move to: dragging reorders instead,
             * and this is where the answer to "which container" is settled, once,
             * before anything has moved. */
            box: this.reorders(this.parentOf(s)) ? this.parentOf(s) : null,
            index: null,
            before: this.snapshot(),
        };
    }

    /* --- alignment guides ---------------------------------------------------
     *
     * While a control is dragged, if any of its three lines of interest (leading
     * edge, centre, trailing edge) comes close to the same line of another
     * control, it snaps and the guide is drawn.  It is what turns drawing by hand
     * into something repeatable instead of trial and error.
     *
     * It takes the corner computed from the pointer, not measured with OriginIn:
     * a control just moved reports the previous frame's position.
     */
    guideSnap(control, cornerX, cornerY) {
        /* The size it draws, to line up with the edges the others draw.  Its
         * position is passed in, computed from the pointer: a control moved this
         * frame still reports where it was in the one before. */
        const drawn = control.Bounds(this.surface);
        const w = drawn ? drawn.Width : control.Width;
        const h = drawn ? drawn.Height : control.Height;
        const others = this.allControls()
            .filter((c) => !this.selection.includes(c))
            .map((c) => this.rectOf(c))
            .filter(Boolean);

        const best = { dx: null, dy: null, gx: 0, gy: 0 };

        for (const r of others) {
            /* The same three points on both sides: edges and centre. */
            for (const mine of [cornerX, cornerX + w / 2, cornerX + w]) {
                for (const theirs of [r.x, r.x + r.w / 2, r.x + r.w]) {
                    const d = theirs - mine;
                    if (Math.abs(d) <= GUIDE_SNAP &&
                        (best.dx === null || Math.abs(d) < Math.abs(best.dx))) {
                        best.dx = d;
                        best.gx = theirs;
                    }
                }
            }
            for (const mine of [cornerY, cornerY + h / 2, cornerY + h]) {
                for (const theirs of [r.y, r.y + r.h / 2, r.y + r.h]) {
                    const d = theirs - mine;
                    if (Math.abs(d) <= GUIDE_SNAP &&
                        (best.dy === null || Math.abs(d) < Math.abs(best.dy))) {
                        best.dy = d;
                        best.gy = theirs;
                    }
                }
            }
        }

        /* Across the whole board, so a guide is visibly about the line and not
         * about the two controls that happen to share it. */
        const room    = this.surface.ClientBounds();
        const surface = room.Width > 0 ? { w: room.Width, h: room.Height }
                                       : { w: this.surface.Width, h: this.surface.Height };

        if (best.dx !== null) this.chrome.showGuide("v", best.gx, surface.h);
        else                  this.chrome.hideGuide("v");

        if (best.dy !== null) this.chrome.showGuide("h", best.gy, surface.w);
        else                  this.chrome.hideGuide("h");

        return { dx: best.dx || 0, dy: best.dy || 0 };
    }

    /* --- ordering inside a box ----------------------------------------------
     *
     * A box gives its children no coordinates, so what a drag can say is only
     * *where in the row* the control goes.  The index is read off the middles:
     * past the middle of a child is past that child.
     */
    insertionIndex(box, x, y, ignore) {
        const kids = box.Children;

        /*
         * A stack has no boundary to read: every child has the whole of it, so
         * what a drag chooses is *which layer it lands over*.  The runtime
         * answers that already -- `PickAt` is the topmost child at a point --
         * and one past it is where the new layer goes.
         */
        if (this.layers(box)) {
            const over = this.pickIn(box, x, y);
            const at   = over && over !== ignore ? kids.indexOf(over) : -1;
            return at < 0 ? kids.length : at + 1;
        }

        const horizontal = this.runsHorizontal(box);
        const along      = horizontal ? x : y;

        for (let i = 0; i < kids.length; i++) {
            if (kids[i] === ignore) continue;
            const r = this.rectOf(kids[i]);
            if (!r) continue;
            if (along < (horizontal ? r.x + r.w / 2 : r.y + r.h / 2)) return i;
        }
        return kids.length;
    }

    /* A line across the box at the boundary the control would land on -- the
     * guide bars again, which is what they are for: saying where something is
     * about to go. */
    showInsertion(box, index) {
        const kids = box.Children;
        const area = this.rectOf(box);
        if (!area) return;

        /* In a stack the mark is the layer it will land on top of, because a
         * line between two things that occupy the same rectangle says nothing. */
        if (this.layers(box)) {
            const under = index > 0 ? this.rectOf(kids[index - 1]) : null;
            this.chrome.layerMark(under || area);
            return;
        }

        const horizontal = this.runsHorizontal(box);

        let at;
        if (index < kids.length) {
            const r = this.rectOf(kids[index]);
            at = r ? (horizontal ? r.x : r.y) : (horizontal ? area.x : area.y);
        } else {
            const r = kids.length ? this.rectOf(kids[kids.length - 1]) : null;
            at = r ? (horizontal ? r.x + r.w : r.y + r.h)
                   : (horizontal ? area.x : area.y);
        }

        this.chrome.insertionMark(horizontal, at, area);
    }

    /* --- selection rectangle ---------------------------------------------- */

    beginBand(x, y) {
        this.band = { x0: x, y0: y, x1: x, y1: y };
    }

    bandRect() {
        const b = this.band;
        return {
            x: Math.min(b.x0, b.x1), y: Math.min(b.y0, b.y1),
            w: Math.abs(b.x1 - b.x0), h: Math.abs(b.y1 - b.y0),
        };
    }

    endBand(additive) {
        const r = this.bandRect();
        this.band = null;
        this.chrome.hideBand();

        /* A bare click is not a rectangle. */
        if (r.w < 4 && r.h < 4) return;

        const inside = this.allControls().filter((c) => {
            const cr = this.rectOf(c);
            return cr && cr.x < r.x + r.w && cr.x + cr.w > r.x &&
                         cr.y < r.y + r.h && cr.y + cr.h > r.y;
        });

        this.setSelection(additive ? [...this.selection, ...inside] : inside);
    }

    mouseMove(x, y, noSnap) {
        const t = this.tabPress;
        if (t && Math.max(Math.abs(x - t.x), Math.abs(y - t.y)) >= TAB_DRAG) {
            this.tabPress = null;
            this.select(t.host);
            this.beginDrag("move", t.x, t.y);
        }

        if (this.band) {
            this.band.x1 = x;
            this.band.y1 = y;
            this.chrome.showBand(this.bandRect());
            return;
        }

        if (this.formDrag) {
            this.dragForm(x, y, noSnap);
            return;
        }

        const d = this.drag;
        if (!d || !this.selected) return;

        const dx = snap(x - d.x0);
        const dy = snap(y - d.y0);
        const s  = this.selected;

        if (d.mode === "move" && d.box) {
            /* Its position is the parent's business; what the drag decides is
             * the order.  Nothing is moved until the release: the mark shows
             * where it would land. */
            d.index = this.insertionIndex(d.box, x, y, s);
            this.showInsertion(d.box, d.index);
            return;
        }

        if (d.mode === "move") {
            let ax = dx, ay = dy;

            /* Guides only with one: with several there is no single edge to
             * snap without guessing which. */
            if (this.selection.length === 1 && !noSnap) {
                const corner = this.guideSnap(this.selected,
                                              d.x0 - d.grabX + dx,
                                              d.y0 - d.grabY + dy);
                ax += corner.dx;
                ay += corner.dy;
            } else {
                this.chrome.hideGuides();
            }

            for (const start of d.starts) {
                const size = this.placedSize(start.c);
                const at   = this.keepInside(this.parentOf(start.c),
                                             start.x + ax, start.y + ay,
                                             size.w, size.h);
                start.c.Move(at[0], at[1]);
            }
        } else {
            const [left, top, right, bottom] = HANDLES[d.mode];

            let nx = d.startX + (left ? dx : 0);
            let ny = d.startY + (top ? dy : 0);
            let nw = d.startW + (right ? dx : 0) - (left ? dx : 0);
            let nh = d.startH + (bottom ? dy : 0) - (top ? dy : 0);

            /* When shrinking from the top or the left, the opposite edge does
             * not move: the corner is stopped instead of allowed to cross. */
            if (nw < MIN_SIZE) {
                if (left) nx = d.startX + d.startW - MIN_SIZE;
                nw = MIN_SIZE;
            }
            if (nh < MIN_SIZE) {
                if (top) ny = d.startY + d.startH - MIN_SIZE;
                nh = MIN_SIZE;
            }

            nx = Math.max(0, nx);
            ny = Math.max(0, ny);

            /* A handle on the far side stops at the content box's edge. */
            const room = this.parentOf(s)?.ClientBounds();
            if (room && room.Width  > 0 && right)
                nw = Math.max(MIN_SIZE, Math.min(nw, room.Width  - nx));
            if (room && room.Height > 0 && bottom)
                nh = Math.max(MIN_SIZE, Math.min(nh, room.Height - ny));

            s.Move(nx, ny);
            s.Resize(nw, nh);
        }

        this.chrome.position();
    }

    /* Double click: write what the control does.  On the background, the form's
     * own event. */
    dblClick(x, y) {
        this.drag = null;               // the first click's drag does not count

        const hit = this.hitTest(x, y);
        if (!hit) {
            this.ide.openHandler("Form", "Open");
            return;
        }

        this.select(hit);

        if (this.isReportControl(hit)) {
            this.designReport();
            return;
        }

        this.ide.openHandler(hit.Name, this.defaultEvent(hit));
    }

    /*
     * The event a double click writes for this control, and the one the Form
     * menu marks as its default: the head of the list, which is why that list
     * is most-derived first.
     */
    defaultEvent(control) {
        return this.eventsOf(control)[0] || "MouseDown";
    }

    /*
     * Every event that control raises, for the Form menu to offer.
     *
     * **A stand-in for a component is not asked**, though it would answer: it is
     * a `Label` wearing the component's name, and what came back was the Label's
     * list. That it looked right is luck and not design -- `Label` declares no
     * events of its own today, so the answer fell through to Widget's and a
     * double click on a Stepper wrote `Step_MouseDown`. The day `Label` declares
     * a `Click` it would start writing `Step_Click` instead, silently, for every
     * component in every project.
     *
     * The component's own class answers instead: `static Events` first, then
     * what any widget raises. The other kind of stand-in -- a control the
     * runtime refused to build -- keeps what it had, since Widget's events are
     * every control's and that is all a Label was ever saying.
     */
    eventsOf(control) {
        if (control.__node) {
            const declared = this.ide.classes.componentEvents(control.__node.type);
            if (declared) return declared;
        }
        return "EventNames" in control ? control.EventNames() : [];
    }

    mouseUp(x, y, button, ctrl) {
        const t = this.tabPress;
        this.tabPress = null;
        if (t) {
            if (t.at < t.host.Count) {
                this.showPage(t.host, t.at);
                this.select(t.host.Children[t.at]);
            }
            return;
        }

        if (this.band) {
            this.endBand(ctrl);
            return;
        }

        if (this.formDrag) {
            const d = this.formDrag;
            this.formDrag = null;

            const { w, h } = this.formSize();
            if (w !== d.startW || h !== d.startH) {   /* a click is not a resize */
                this.pushUndo(d.before);
                this.grid.fill();
                this.touch();
            }
            return;
        }

        if (!this.drag) return;

        const d = this.drag;
        this.drag = null;
        this.chrome.hideGuides();

        const s = this.selected;

        if (d.box) {
            if (d.index === null) return;          /* a click, not a drag */

            const kids  = d.box.Children;
            const from  = kids.indexOf(s);
            /* Counted without the control itself, which is how Reorder counts:
             * dragging something forward passes the hole it leaves behind. */
            const to    = from >= 0 && from < d.index ? d.index - 1 : d.index;

            if (to !== from) {
                d.box.Reorder(s, to);
                this.pushUndo(d.before);
                this.chrome.position();
                this.grid.fill();
                this.touch();
            }
            return;
        }

        const moved = s && (s.X !== d.startX || s.Y !== d.startY ||
                            s.Width !== d.startW || s.Height !== d.startH);
        if (!moved) return;

        /* Re-parenting only with one: splitting a set across containers by
         * where each landed would be guesswork. */
        if (d.mode === "move" && this.selection.length === 1) {
            this.dropInto(s, x - d.grabX, y - d.grabY, x, y);
        }

        this.pushUndo(d.before);
        this.grid.fill();
        this.touch();
    }

    /*
     * Dropping a control on another container moves it in there.
     *
     * The coordinates have to be recomputed: X/Y are relative to the container,
     * so keeping them would teleport the control.  The conversion happens
     * *before* the move, while the target still has its layout: freshly
     * allocated it would have none until the next frame.
     */
    dropInto(control, cornerX, cornerY, pointerX, pointerY) {
        const target = this.surface.ContainerAt(pointerX, pointerY, control);
        if (!target) return false;

        /* Already there: nothing to do. */
        if (target.Children.some((c) => c === control)) return false;

        const local = target.LocalPoint(cornerX, cornerY, this.surface);
        if (!local) return false;

        control.Delete();
        target.Add(control);
        const size = this.placedSize(control);
        const at   = this.keepInside(target, snap(local[0]), snap(local[1]),
                                     size.w, size.h);
        control.Move(at[0], at[1]);

        /* Hiding them avoids a flicker at the old position; the chrome puts
         * them back in place on the next frame. */
        this.chrome.show(false);
        this.chrome.position();

        this.ide.log(target.Name ? Locale.Text("{0} moved into {1}\n", control.Name, target.Name)
                                  : Locale.Text("{0} moved into the form\n", control.Name));
        return true;
    }

    /* --- teclado ---------------------------------------------------------
     * Returns true to consume the key; otherwise the arrows would move the focus
     * instead of the control. */
    keyPress(key, ctrl, shift) {
        if (key === "Escape") {
            this.select(null);
            return true;
        }
        /* The pages of the container around the selection, the way a notebook
         * of the desktop's own is walked. */
        if (ctrl && (key === "Page_Up" || key === "Page_Down"))
            return this.stepPage(key === "Page_Up" ? -1 : 1);
        if (!this.selected) return false;

        if (key === "Delete" || key === "BackSpace") {
            this.deleteSelected();
            return true;
        }

        /* A part has no rectangle: there is nowhere to nudge it, and the
         * arrows do not reorder it in the tray. */
        if (typeof this.selected.Move !== "function") return false;

        /* Anywhere but on a surface the arrows reorder: there is no coordinate
         * to nudge, and the keyboard should reach what the mouse can do. In a
         * stack that is one layer up or down, which is the same sentence -- the
         * order *is* the z-order there. */
        const box = this.reorders(this.parentOf(this.selected))
            ? this.parentOf(this.selected) : null;
        if (box) {
            const by = { Left: -1, Up: -1, Right: 1, Down: 1 }[key];
            if (by === undefined) return false;

            const kids = box.Children;
            const at   = kids.indexOf(this.selected) + by;
            if (at < 0 || at >= kids.length) return true;

            /* Taken before and pushed after, which is what `mouseUp` already
             * does: pushing first left a dead undo step behind every nudge that
             * could not happen -- at either end of the list, and on every
             * container that used to refuse the move outright. */
            const before = this.snapshot();
            box.Reorder(this.selected, at);
            this.pushUndo(before);
            this.chrome.position();
            this.touch();
            return true;
        }

        /* With Shift the step is the grid's; on its own, it is fine-grained. */
        const step = shift ? GRID : 1;
        const by   = { Left: [-step, 0], Right: [step, 0],
                       Up: [0, -step],   Down: [0, step] }[key];
        if (!by) return false;

        /* One undo step per run of nudges of the same selection, not per
         * repeat: see `pushUndo`. */
        this.pushUndo(undefined, `nudge:${ctrl ? "size" : "move"}:` +
                                 this.selection.map((c) => c.Name).join(","));

        /* Resizing from the keyboard goes to the primary only; moving, to all. */
        if (ctrl) {
            const s = this.selected;
            const room = this.parentOf(s)?.ClientBounds();
            let nw = Math.max(MIN_SIZE, s.Width + by[0]);
            let nh = Math.max(MIN_SIZE, s.Height + by[1]);

            if (room && room.Width  > 0 && by[0] > 0)
                nw = Math.max(s.Width,  Math.min(nw, room.Width  - s.X));
            if (room && room.Height > 0 && by[1] > 0)
                nh = Math.max(s.Height, Math.min(nh, room.Height - s.Y));

            s.Resize(nw, nh);
        } else {
            for (const c of this.selection) {
                const size = this.placedSize(c);
                const at   = this.keepInside(this.parentOf(c),
                                             c.X + by[0], c.Y + by[1],
                                             size.w, size.h);
                c.Move(at[0], at[1]);
            }
        }

        this.chrome.position();
        this.grid.fill();
        this.touch();
        return true;
    }

    /* --- agregar controles -------------------------------------------------
     *
     * Two roads to the same place.  Pressing the palette button adds the control
     * in the first free spot; dragging it to the form puts it where it is
     * dropped, which is what one wants once one knows where it goes.
     */

    /*
     * A type dropped on the form.  The coordinates arrive in Glass's space,
     * which is Surface's: the two layers of the same Overlay.
     *
     * The control ends up centred on the pointer, because centred on the pointer
     * was the stamp that was being dragged.
     */
    dropControl(type, x, y) {
        if (!this.path) return false;
        if (!PALETTE.includes(type) && !this.isComponent(type)) return false;

        /* A part has no point to be dropped at: the gesture is creation, and
         * the tray is where it lands.  Anywhere on the canvas is a drop that
         * creates one, exactly as VB's component is dropped on the form. */
        if (this.isPart(type)) {
            this.addPart(type);
            return true;
        }

        const [w, h] = this.sizeFor(type);

        /* Inside the container it was dropped on, not always the form: dropping
         * on top of a Panel puts the control in there. */
        const target = this.surface.ContainerAt(x, y) || this.surface;
        if (!this.canTake(target)) return false;

        /*
         * **Where it goes is worked out before anything is created**, and that
         * order is the whole of this method.
         *
         * It used to add the control and *then* ask the container for a place,
         * so a container the editor had misjudged was left holding a child that
         * nothing had selected, with the insertion mark still on screen and the
         * form not even marked as modified -- a drag that read as failed and
         * left something behind. Both halves are answerable up here: the place
         * is a function of the pointer and the children already there, and
         * `canTake` above has already said no if the container cannot take one.
         */
        const kind  = this.placementOf(target);
        const place = kind === "Order" || kind === "Layers"
                    ? this.insertionIndex(target, x, y, null)
                    : null;


        this.pushUndo();
        const like   = this.gridNeighbour(target, place);
        const widget = this.newControl(type, target);
        if (!this.takesCell(widget, like)) widget.Resize(w, h);

        /* The gesture is finished here, before the container is asked for
         * anything else: from this point a refusal is a control in the wrong
         * place -- a whole drop, badly ordered -- and never a control nothing
         * points at. */
        this.chrome.hideGuides();
        this.tool = type;
        this.showTool();
        this.select(widget);
        this.touch();

        if (kind === "Pages") {
            /* A page goes at the end: a notebook shows one at a time, so there
             * is no "where the pointer is" to read. */
            this.nameTab(target, widget);
            this.showPage(target, target.Count - 1);
        } else if (kind === "Halves") {
            /* The runtime put it in whichever half was free. */
        } else if (kind === "Single") {
            /* One place, and `Add` already used it. */
        } else if (kind === "Coordinates") {
            const corner = [x - w / 2, y - h / 2];
            const local  = target === this.surface
                ? corner
                : (target.LocalPoint(corner[0], corner[1], this.surface) || corner);

            const size = this.placedSize(widget);
            const at   = this.keepInside(target, snap(local[0]), snap(local[1]),
                                         size.w, size.h);
            widget.Move(at[0], at[1]);
        } else {
            /* Nothing to drop *onto*: what the pointer chose is the place in
             * the row, or the layer of the stack. `Add` already put it last, so
             * this is the only move there is to make. */
            target.Reorder(widget, place);
        }

        /* The outline follows it to wherever the placement put it. */
        this.chrome.position();
        return true;
    }

    /* The control itself: a unique name, inside the container, showing off its
     * name as text the way VB does.  No position: the caller sets that. */
    sizeFor(type) {
        if (this.isComponent(type)) return this.componentSize(type);
        return DEFAULT_SIZE[type] || [100, 30];
    }

    newControl(type, target) {
        /*
         * A component is the project's class and the designer is the IDE's
         * process: there is nothing here to instantiate.  It gets the same
         * stand-in a component read from a file gets, so both save the same.
         */
        if (this.isComponent(type)) {
            /* Placing it commits the project to loading its class: a form that
             * names a component whose .js is not in "sources" does not open at
             * all, and the error would come out of the running program rather
             * than out of the designer that put it there. */
            const spec = this.components.find((c) => c.name === type);
            /* **A library's component is loaded by `uses`, not by `sources`**,
             * and its path is absolute and outside the project: written into
             * the list it loaded the class twice, and a relative-path list
             * with an absolute path in it is one the runtime joins onto the
             * project directory and cannot read. */
            if (spec && spec.source && !spec.library) this.ide.registerSource(spec.source);

            return this.standIn(target, { type, name: this.uniqueName(type),
                                          properties: {} });
        }

        /* Widget.New and not a global by name: it is the same lookup the .form
         * loader does, and the only one there is now that globalThis is not
         * part of the language. */
        const widget = Widget.New(type);

        widget.Name = this.uniqueName(type);
        target.Add(widget);

        /* Only if its Text is something assignable: a ListBox's is read-only,
         * and a freshly created ComboBox's has to be one of its items, of which
         * it has none yet.
         *
         * **And only if the Text is a caption.** A field's Text is what the
         * person types and what the program reads, so `TextBox1` in a search
         * box was a search for `TextBox1`: a new project's list came up empty
         * on its first run, with the rows in the database, and the placeholder
         * set beside it never showed. A field starts empty, as one does. */
        if (widget.PropertyNames().includes("Text") && !VALUE_TEXT.includes(type)) {
            try { widget.Text = widget.Name; } catch (e) { /* no lo acepta */ }
        }
        this.seedPages(widget);
        this.seedHalves(widget, type);
        return widget;
    }

    /*
     * A split arrives with its two halves, and the divider in the middle of the
     * size the palette gives it. Empty, it was a box with no handle to see or
     * grab: GTK puts the divider where the first half's natural size ends, and
     * an empty half has none, so it sat against the edge. The position is
     * written, so the file says where the divider starts.
     */
    seedHalves(widget, type) {
        if (!this.split(widget) || widget.__node || widget.Children.length > 0) return;
        for (let i = 0; i < 2; i++) {
            const half = Widget.New("Panel");
            half.Name = this.uniqueName("Panel");
            widget.Add(half);
        }
        const [w, h] = this.sizeFor(type);
        widget.Position = Math.round((widget.Arrangement === "Vertical" ? h : w) / 2);
    }

    /*
     * A page container arrives with two empty pages, the first one shown --
     * `TabControl`'s answer in WinForms. Empty, it was a box with no tabs, and
     * the next natural gesture (a button from the palette with the container
     * selected) made the *button* a page instead of putting it on one. Two and
     * not one, because a single page does not look like something that has
     * pages; a page too many is one Delete.
     */
    seedPages(widget) {
        if (!this.pages(widget) || widget.__node || widget.Count > 0) return;
        for (let i = 0; i < 2; i++) {
            const page = Widget.New("Panel");
            page.Name = this.uniqueName("Panel");
            widget.Add(page);
            this.nameTab(widget, page);
        }
        this.initialPages.set(widget, widget.Children[0]);
        this.showPage(widget, 0);
    }

    /* `into` is a container the caller already chose -- `addPage` names the
     * page container itself, which is the one case where a new control is
     * meant to be a page. */
    addControl(type, into = null) {
        if (!this.path) return;
        if (!PALETTE.includes(type) && !this.isComponent(type)) return;

        if (this.isPart(type)) {
            this.addPart(type);
            return;
        }

        const target = into || this.intoShownPage(this.dropTarget());
        if (!this.canTake(target)) return;

        this.pushUndo();

        const like   = this.gridNeighbour(target, null);
        const widget = this.newControl(type, target);

        const [w, h] = this.sizeFor(type);
        if (!this.takesCell(widget, like)) widget.Resize(w, h);

        if (this.pages(target)) {
            this.nameTab(target, widget);
            this.showPage(target, target.Count - 1);
        }

        /* In a box it goes at the end, which is where Add already put it. */
        if (this.isFixed(target)) this.placeFree(target, widget, w, h);

        this.select(widget);
        this.scrollIntoView(widget);
        this.touch();
    }

    /*
     * Where a control from the palette lands on a form laid out by coordinates:
     * **the first place nothing else covers**, down a column from the corner
     * and then the next column over.
     *
     * It used to start at the corner and step diagonally only while another
     * control had *the same corner* -- so a Label, a TextBox and a Button
     * clicked in a row landed at (16,16), (28,28) and (40,40), each half on top
     * of the last. Measured on a fresh project, it is the first thing a person
     * does and the first thing they have to undo: three controls to drag apart
     * before the form shows what they meant. Now the same three are a column,
     * which is the shape most forms start as. When nothing is free -- a form
     * already full -- it goes back to the diagonal, which at least shows that
     * something arrived.
     */
    placeFree(container, widget, w, h) {
        const MARGIN = 16, GAP = 8;
        const others = container.Children.filter((c) => c !== widget && c.Visible)
            .map((c) => {
                let cw = c.Width, ch = c.Height;
                if (!(cw > 0) || !(ch > 0)) {
                    const b = c.Bounds();
                    cw = cw > 0 ? cw : b.Width;
                    ch = ch > 0 ? ch : b.Height;
                }
                return { x: c.X, y: c.Y, w: Math.max(cw, 1), h: Math.max(ch, 1) };
            });
        /* Onto the grid, and never back up it: rounding to the nearest step
         * could put the next control inside the gap it is meant to leave. */
        const up    = (v) => Math.ceil(v / GRID) * GRID;
        const roomW = container.Width  > 0 ? container.Width  : 400;
        const roomH = container.Height > 0 ? container.Height : 300;
        const hits  = (x, y) => others.find((r) =>
            x < r.x + r.w + GAP && r.x < x + w + GAP &&
            y < r.y + r.h + GAP && r.y < y + h + GAP);

        /*
         * **The next column is the next grid step, not past the widest thing
         * in this one.** Jumping past the widest control missed every hole
         * beside a narrow one: on `examples/bound`, a field 440 wide in the
         * first rows sent the search past the right edge, and a TextBox from
         * the palette landed on top of the Name label with room free beside the
         * date picker. A form is a few hundred pixels and a few dozen controls,
         * so trying every step is nothing.
         */
        /*
         * **And a full form gets the place that hides least.** With no hole
         * anywhere the control used to fall back to the corner, moving on only
         * from a control at exactly the same coordinates: examples/sheets, its
         * toolbar at (12,12) and a table filling the rest, took a new Button
         * at (16,16), squarely over *Open...*. Every place the search stops
         * at is one it already weighed, so it keeps the one that covers the
         * least of the others.
         */
        const covered = (x, y) => others.reduce((sum, r) =>
            sum + Math.max(0, Math.min(x + w, r.x + r.w) - Math.max(x, r.x)) *
                  Math.max(0, Math.min(y + h, r.y + r.h) - Math.max(y, r.y)), 0);
        let least = null;

        for (let x = MARGIN; x + w <= roomW - MARGIN || x === MARGIN; x = up(x + 1)) {
            for (let y = MARGIN; y + h <= roomH - MARGIN || y === MARGIN; ) {
                const r = hits(x, y);
                if (!r) {
                    widget.Move(x, y);
                    return;
                }
                const cost = covered(x, y);
                if (!least || cost < least.cost) least = { x, y, cost };
                y = up(r.y + r.h + GAP);
            }
        }

        if (least) {
            widget.Move(least.x, least.y);
            return;
        }
        widget.Move(MARGIN, MARGIN);
        while (this.overlapsAny(container, widget))
            widget.Move(widget.X + PASTE_STEP, widget.Y + PASTE_STEP);
    }

    overlapsAny(container, widget) {
        return container.Children.some((c) =>
            c !== widget &&
            c.X === widget.X && c.Y === widget.Y);
    }

    /*
     * Unique across the whole form, not just among siblings: handlers are
     * Name_Event on the form, so two controls with the same name at different
     * depths would collide in the dispatch.
     *
     * **And unique against the code as well as against the form**, which is the
     * part that is not obvious. Deleting a control leaves its handlers in the
     * `.js` -- deliberately: they are the user's code and nobody asked to lose
     * them -- and this used to count up from 1 over the *live* controls only, so
     * the next Button after deleting `Button1` was `Button1` again and silently
     * inherited whatever `Button1_Click` still did. A fresh control that already
     * does something, with nothing anywhere saying why.
     *
     * So a name whose handlers are still written is taken, exactly as a name on
     * screen is. The evidence lives in the file rather than in a counter here,
     * which is what makes it survive closing the project -- a counter would hand
     * `Button1` back the next morning.
     *
     * Reclaiming the old code deliberately is still there and is a *rename*: it
     * is the gesture that says "this control is that one", and renaming already
     * carries handlers along.
     */
    uniqueName(type, claimed = []) {
        /* After the class, not the namespace: a control's name is a JS
         * identifier -- its handlers are Name_Event methods -- and
         * "Partes.Chip1" is not one. */
        const stem  = type.split(".").pop();

        /* `claimed` is what a paste has already promised to the nodes it has not
         * built yet: they are not in the tree, so asking the tree alone would
         * hand the same name to both halves of one paste. */
        const taken = this.allControls().map((c) => c.Name)
                          .concat(this.allParts().map((p) => p.Name))
                          .concat(claimed);

        /* Read once: `renamedNode` walks a whole pasted subtree through here. */
        const source = this.ide.formFiles.siblingSource();

        let n = 1;
        while (taken.includes(`${stem}${n}`) ||
               FormFiles.handlersIn(source, `${stem}${n}`).length) n++;
        return `${stem}${n}`;
    }

    /* --- copiar y pegar -----------------------------------------------------
     *
     * The clipboard carries **`.form` nodes as text**, which is what makes this
     * work between forms, between tabs and between two IDEs on the same desktop
     * without anything having to be shared: the serialiser already writes a
     * control as a node and `AddNode` already builds one, so a control on the
     * clipboard is the same thing a file holds. It is readable, too -- paste it
     * into a text editor and it is the block that would have been in the file.
     *
     * What does **not** travel is the code. A pasted control gets a fresh name,
     * so its handlers would be `Button7_Click` and nothing wrote one; copying
     * `Button3_Click` into it under a new name would be guessing that the body
     * still means anything where it landed. Renaming carries handlers along
     * because a rename is the *same* control; a paste is a second one.
     */
    static get CLIP_FORMAT() { return "bta-clip/1"; }

    /* The selection as something that can be written down. `nodeOf` is what the
     * save uses, so what goes on the clipboard is exactly what the file would
     * have held -- stand-ins for the project's components included. */
    clipOf(controls) {
        return {
            format: Designer.CLIP_FORMAT,
            nodes: controls.map((c) =>
                this.nodeOf(c, this.isFixed(this.parentOf(c)))),
        };
    }

    /* What a text on the clipboard turns out to be, or nothing at all. Anything
     * that is not ours is not an error: a clipboard holding a paragraph of prose
     * is the ordinary state of a clipboard. */
    clipRead(text) {
        if (!text) return null;
        try {
            const clip = JSON.parse(text);
            if (!clip || clip.format !== Designer.CLIP_FORMAT) return null;
            if (!Array.isArray(clip.nodes) || !clip.nodes.length) return null;
            return clip;
        } catch (e) {
            return null;
        }
    }

    clipNodes(text) {
        const clip = this.clipRead(text);
        return clip ? clip.nodes : [];
    }

    /* A cut says so on the clipboard, with the form it came from: cutting and
     * pasting is *moving* the control, so the paste keeps its name -- and with
     * it the handlers the `.js` still holds for it -- where a copy is a second
     * control and is named afresh. */
    copySelection(cut = false) {
        if (!this.selection.length) return false;
        if (this.selection.some((c) => c instanceof FormPart)) {
            this.ide.log(Locale.Text("Components are not copied yet.\n"));
            return false;
        }
        const clip = this.clipOf(this.selection);
        if (cut) {
            clip.cut  = true;
            clip.from = this.path;
        }
        Clipboard.Copy(JSON.stringify(clip, null, 2));
        return true;
    }

    cutSelection() {
        if (!this.copySelection(true)) return false;
        /* Quiet: the handlers are not orphaned, they are waiting for the paste. */
        this.deleteSelected(true);
        return true;
    }

    /*
     * Pasting is an answer that arrives: the clipboard belongs to whoever owns
     * the selection, and its contents come when that application replies. So
     * this is the one edit in the designer that cannot finish in its own call --
     * and `pasteNodes` is the half that can, which is what `Duplicate` uses.
     */
    paste() {
        if (!this.path) return;
        Clipboard.Paste((text) => {
            const clip = this.clipRead(text);
            if (!clip) {
                /* A gesture that appears to do nothing is worse than one that
                 * says why: Ctrl+V over a clipboard holding something else is
                 * the commonest way to meet this. */
                this.ide.log(Locale.Text("Nothing to paste: the clipboard holds no controls.\n"));
                return;
            }
            this.pasteNodes(clip.nodes, null, clip.cut ? clip.from || "" : null);
        });
    }

    /*
     * Another one of these, **beside it** and not inside it.
     *
     * That is the one place duplicating differs from pasting, and the reason is
     * what each gesture means: pasting into the selected container is how one
     * puts something *in* a Panel, so paste follows the selection; duplicating a
     * Panel that is selected would then drop the copy inside the original, which
     * is nobody's idea of "one more of these". A duplicate is a sibling, so it
     * goes where the thing it came from lives.
     */
    duplicateSelection() {
        if (!this.selection.length) return;
        this.pasteNodes(this.clipOf(this.selection).nodes,
                        this.parentOf(this.selected) || this.surface);
    }

    /*
     * Nodes into the form, named afresh and offset so they do not hide what they
     * came from.
     *
     * Where they land is where a new control would: the selected container if it
     * can take children, the surface otherwise -- the same `dropTarget` the
     * palette uses, so pasting into a Panel is done by selecting the Panel.
     */
    pasteNodes(nodes, into, cutFrom = null) {
        const target = into || this.dropTarget();
        if (!this.canTake(target)) return;

        /* A split with room for one is not room for two: refusing after the
         * first would leave half a paste behind. */
        if (this.split(target) && target.Children.length + nodes.length > 2) {
            Message.Warning("A split holds exactly two children.\nPut a container in one of its halves to hold more.");
            return;
        }

        this.pushUndo();

        const claimed = [];
        const made    = [];

        for (const node of nodes) {
            const control = this.buildNode(target,
                                           this.renamedNode(node, claimed, cutFrom));
            if (!control) continue;

            if (this.pages(target)) {
                this.nameTab(target, control);
                this.showPage(target, target.Count - 1);
            }

            /* In a box there are no coordinates to offset: it went to the end,
             * which is where a new child goes. */
            if (this.isFixed(target)) {
                control.Move(control.X + PASTE_STEP, control.Y + PASTE_STEP);
                while (this.overlapsAny(target, control))
                    control.Move(control.X + PASTE_STEP, control.Y + PASTE_STEP);
            }
            made.push(control);
        }

        if (!made.length) return;

        this.setSelection(made);
        this.touch();
    }

    /*
     * A copy of the node with every name in it fresh, children included.
     *
     * Depth matters: a copied Panel brings its contents, and a name is unique
     * across the *form* rather than among siblings -- handlers are `Name_Event`
     * on the form, so two controls called `Button3` at different depths collide
     * in the dispatch even though nothing on screen looks wrong.
     */
    renamedNode(node, claimed, cutFrom = null) {
        const name = (cutFrom !== null && this.keptName(node.name, claimed, cutFrom))
                  || this.uniqueName(node.type, claimed);
        claimed.push(name);

        return {
            ...node,
            name,
            children: (node.children || []).map((c) =>
                this.renamedNode(c, claimed, cutFrom)),
        };
    }

    /*
     * The name a cut control keeps, or nothing when it cannot.
     *
     * Not when something on the form has it already -- the second paste of one
     * cut is a copy -- and not in *another* form whose `.js` answers for that
     * name: the handlers that stayed behind are in the form it was cut from,
     * and code that happens to share the name here would be captured, which is
     * exactly what `uniqueName` refuses.
     */
    keptName(name, claimed, cutFrom) {
        if (!name || claimed.includes(name)) return null;
        if (this.allControls().some((c) => c.Name === name)) return null;
        if (cutFrom !== this.path &&
            FormFiles.handlersIn(this.ide.formFiles.siblingSource(), name).length)
            return null;
        return name;
    }

    deleteSelected(quiet = false) {
        if (!this.selection.length) return;
        this.pushUndo();

        if (!quiet) this.reportOrphans(this.selection);

        for (const control of this.selection)
            if (control instanceof FormPart) this.removePart(control);
            else                            control.Delete();
        this.select(null);
        this.touch();
    }

    /*
     * What the code still answers for once the control is gone.
     *
     * **The handlers stay**, and that is the decision rather than an oversight:
     * they are the user's code, deleting a control is not asking to lose it, and
     * a designer that quietly edited the `.js` on a Delete would be the worst
     * kind of helpful. Undo brings the control back and finds its handlers where
     * it left them.
     *
     * What it must not be is *silent*. Dead code nobody knows about is how the
     * name got reused and the next control inherited it -- `uniqueName` refuses
     * that now, so the pair is: the code is kept, the name is not handed on, and
     * one line says both. Said in the console and not in a dialog, because
     * deleting is an ordinary gesture and one confirms nothing here.
     *
     * The subtree, not the control: a deleted `Panel` takes its children with
     * it, and their handlers are as orphaned as its own.
     */
    reportOrphans(controls) {
        const source = this.ide.formFiles.siblingSource();
        if (!source) return;

        const left = [];
        const walk = (control) => {
            for (const event of FormFiles.handlersIn(source, control.Name,
                                                         this.eventsOf(control)))
                left.push(`${control.Name}_${event}`);
            if ("Children" in control) for (const kid of control.Children) walk(kid);
        };
        for (const control of controls) walk(control);
        if (!left.length) return;

        const jsName = sibling(this.ide.activeFile, "js");
        this.ide.log(Locale.Plural("{1} is still in {2}; that name will not be given to another control.\n",
                                 "{1} are still in {2}; those names will not be given to another control.\n",
                                 left.length, left.join(", "), jsName));
    }

    /* --- menus --------------------------------------------------------------
     *
     * Not on the surface and not widgets: what is edited is the spec the .form
     * carries, which is also what gets saved.  The designer only has to make it
     * an edit like any other -- undoable, and dirtying the form -- **until it
     * renames an item**, which is `setActions`' bargain: `MnuOld_Click` becomes
     * `MnuNew_Click` in the `.js`, so the form is saved and the history
     * cleared. Left behind, the item answered nobody and nothing said so.
     */
    menus() {
        return (this.root && this.root.menus) || [];
    }

    setMenus(spec, renames = []) {
        if (!this.root || this.renamesAnswered(renames, ["Click"])) return false;
        this.pushUndo();

        if (spec && spec.length) this.root.menus = spec;
        else                     delete this.root.menus;

        this.touch();
        if (renames.length) this.moveRenamed(renames, ["Click"]);
        return true;
    }

    /* Whether a rename lands on a name the code already answers for, which it
     * says: two methods of one name in a class is the silent kind. */
    renamesAnswered(renames, events) {
        for (const [, to] of renames) {
            const answered = FormFiles.handlersIn(this.ide.formFiles.siblingSource(),
                                                      to, events);
            if (answered.length) {
                Message.Error("The code already has handlers for {0}: {1}.\nRename or delete them first.",
                              to, answered.map((e) => `${to}_${e}`).join(", "));
                return true;
            }
        }
        const file = this.ide.formFiles.foreignCode(this.path, renames.map(([from]) => from));
        return !!file && TabSet.refuseForeign(this.ide.project, [file]);
    }

    /* The handlers after their names, and the form saved with them. */
    moveRenamed(renames, events) {
        let moved = 0;
        for (const [from, name] of renames) {
            moved += this.ide.renameHandlers(this.path, from, name, events) || 0;
        }
        this.undoStack = [];
        this.redoStack = [];
        this.save();
        this.ide.log(renames.map(([a, b]) => `Renamed ${a} to ${b}`).join(", ") +
                     (moved ? ` (${moved} in the code)\n` : "\n"));
    }

    /* --- the form's commands ----------------------------------------------- */

    actions() {
        return (this.root && this.root.actions) || [];
    }

    /*
     * Every place in the drawing that names a command, by the command: a
     * control's `Action` (a note on a built control, a property in a stand-in's
     * node), a menu item `{ action }` in the form's bar or in a control's own
     * `Menu`/`HeaderMenu`. `visit(where, name, rename)` is called for each, and
     * `rename(to)` changes that one place.
     */
    eachActionUse(visit) {
        const inMenu = (items, where) => {
            for (const item of items || []) {
                if (item && item.action) {
                    visit(where, item.action, (to) => { item.action = to; });
                }
                if (item && Array.isArray(item.children)) inMenu(item.children, where);
            }
        };
        /* A stand-in carries its subtree as nodes, which nothing built. */
        const inNode = (node) => {
            const p = node.properties || {};
            const where = node.name || node.type;
            if (p.Action) visit(where, p.Action, (to) => { p.Action = to; });
            inMenu(p.Menu, where);
            inMenu(p.HeaderMenu, where);
            for (const child of node.children || []) inNode(child);
        };

        inMenu(this.root && this.root.menus, Locale.Text("the menu bar"));

        for (const c of this.allControls()) {
            if (c.__node) { inNode(c.__node); continue; }

            const name = c.Declared("Action");
            if (name) visit(c.Name, name, (to) => this.setDrawnNote(c, "Action", to));
            inMenu(c.Declared("Menu"), c.Name);
            inMenu(c.Declared("HeaderMenu"), c.Name);
        }
    }

    /* What the command editor needs to know about the rest of the form: what
     * points at each command, and every other name on it -- a command is
     * published on the form beside the controls and the menu items. */
    actionContext() {
        const uses = {};
        this.eachActionUse((where, name) => {
            (uses[name] = uses[name] || []).includes(where) || uses[name].push(where);
        });

        const taken = this.allControls().map((c) => c.Name).filter(Boolean);
        const items = (list) => {
            for (const item of list || []) {
                if (item && item.name) taken.push(item.name);
                if (item && Array.isArray(item.children)) items(item.children);
            }
        };
        items(this.root && this.root.menus);
        return { uses, taken };
    }

    /*
     * The command editor's answer: the spec, and `[old, new]` for what it
     * renamed.
     *
     * A rename is the control rename's bargain and for the same reason: a
     * command's name is the prefix of its handler, so `ActOld_Execute` moves to
     * `ActNew_Execute` in the `.js`, and that is not undoable -- the form is saved
     * and the history cleared. A name the code already answers for is refused
     * first, since two methods of one name in a class is the silent kind. What
     * points at the command -- controls, the menu bar, a control's own menu --
     * follows it, or the next load refuses the form.
     *
     * The surface is rebuilt either way, because a command's text and icon are
     * lent to every control pointing at it that declared none.
     */
    setActions(spec, renames = []) {
        const events = ["Execute"];
        if (!this.root || this.renamesAnswered(renames, events)) return false;

        this.pushUndo();

        if (spec && spec.length) this.root.actions = spec;
        else                     delete this.root.actions;

        const to = new Map(renames);
        if (to.size) {
            this.eachActionUse((where, name, rename) => {
                if (to.has(name)) rename(to.get(name));
            });
        }

        this.restore(this.snapshot());

        if (to.size) this.moveRenamed(renames, events);

        this.grid.fill();
        this.touch();
        return true;
    }

    /* --- renaming a control -----------------------------------------------
     *
     * Renaming a control has to carry its handlers along: if Button1 becomes
     * BtnSave and Button1_Click stays as it is, the button stops responding and
     * nothing says so.
     *
     * That is why this is not an undoable edit.  The .js is rewritten on disk,
     * and undo only reverts the widget tree: it would put the old name back in
     * the .form while leaving the code with the new one, which is exactly the
     * silent breakage this is here to avoid.  The form is saved and the history
     * cleared, since from here on it no longer describes a valid state.
     */
    renameControl(newName) {
        const control = this.selected;
        const oldName = control ? control.Name : null;

        if (!control || newName === oldName) {
            this.grid.sync();
            return false;
        }

        const refused = this.renameRefusal(control, newName);
        if (refused) {
            if (refused.why === "invalid")
                Message.Error("\"{0}\" is not usable as a control name.", newName);
            else if (refused.why === "taken")
                Message.Error("There is already a control named {0}.", newName);
            else if (refused.why === "foreign")
                TabSet.refuseForeign(this.ide.project, [refused.file]);
            else
                Message.Error("The code already has handlers for {0}: {1}.\nRename or delete them first.",
                              newName, refused.handlers.join(", "));
            this.grid.sync();
            return false;
        }

        return this.applyRename(control, newName);
    }

    /*
     * Why `control` may not be called `newName`, or `null` when it may: the
     * questions the grid's rename asks, answered as data so a caller with no
     * dialog -- the control port -- can say them in its own words. `why` is
     * `"invalid"`, `"taken"`, `"answered"` (with `handlers`, the methods
     * already named for it) or `"foreign"` (with `file`, the code that says the
     * old name and is not UTF-8).
     */
    renameRefusal(control, newName) {
        /* `CLASS_NAME` is `Classes.js`'s, and this is the same question: a
         * control's name is the prefix of its handlers, so it has to be an
         * identifier the runtime can spell -- ASCII, which is narrower than the
         * engine's own idea of one. This was a second copy of that pattern
         * written as a regexp literal, where the tree writes `Regex`. */
        if (!CLASS_NAME.IsMatch(newName)) return { why: "invalid" };
        if (this.allControls().some((c) => c !== control && c.Name === newName) ||
            this.allParts().some((p) => p !== control && p.Name === newName))
            return { why: "taken" };

        /* A name the code still answers for is not free either -- the rule
         * `uniqueName` learned. Renaming onto it would carry this control's
         * handlers over methods already there, and two methods of one name in a
         * class is the silent kind: the later one wins. */
        const answered = FormFiles.handlersIn(this.ide.formFiles.siblingSource(),
                                              newName, this.eventsOf(control));
        if (answered.length)
            return { why: "answered", handlers: answered.map((e) => `${newName}_${e}`) };

        const file = this.ide.formFiles.foreignCode(this.path, [control.Name]);
        if (file) return { why: "foreign", file };
        return null;
    }

    /* The rename itself, once `renameRefusal` said nothing: the handlers move
     * in the code, the form is saved and the history cleared (see above). */
    applyRename(control, newName) {
        const oldName = control.Name;
        const events  = this.eventsOf(control);
        const names   = [...this.allControls(), ...this.allParts()]
                            .map((c) => c.Name).filter(Boolean);
        const moved = this.ide.renameHandlers(this.path, oldName, newName, events, names);
        control.Name = newName;

        /* **The version moves with the name.** `TabSet.contentOf` serialises
         * this designer once per version and the code's live check reads that
         * serialisation; a rename that changed the tree without bumping it left
         * the check reading the old control, so the handler it had just moved
         * was reported as one no control answers. `touch` first, so `save` is
         * still what clears `dirty`. */
        this.touch();
        this.undoStack = [];
        this.redoStack = [];
        this.save();

        this.grid.fill();
        this.refresh();
        this.ide.log(moved ? Locale.Text("Renamed {0} to {1} ({2} in the code)\n", oldName, newName, moved)
                           : Locale.Text("Renamed {0} to {1}\n", oldName, newName));
        return true;
    }

    /*
     * Resizing the form moves and stretches what was anchored to its far edges,
     * and *writes the new coordinates*.
     *
     * It has to write them.  An anchor is measured against the form's declared
     * size, so the moment that changes the old numbers stop describing what the
     * runtime would draw -- a control left at X=210 in a form grown to 420 is
     * no longer against the right edge, whatever its HAlign says.  Moving it on
     * screen and leaving the .form alone would show one thing and save another.
     *
     * This is the arithmetic of bta_fixed.c applied to the coordinates instead
     * of to the allocation, floors included: MinWidth/MinHeight when declared,
     * and the designer's own minimum when not, so a control can never be
     * squeezed down to something there is no way to grab again.
     */
    adaptChildren(container, dw, dh, base) {
        /* No early return on a zero delta: the numbers are computed *from* the
         * baseline, not stepped from the last frame, so a drag that comes back
         * to where it started has to be applied to be undone -- with a floor in
         * play, whatever bottomed out on the way in would otherwise stay
         * bottomed out. */
        for (const c of container.Children) {
            const was = base[c.Name] || { x: c.X, y: c.Y, w: c.Width, h: c.Height };

            const h = this.adaptAxis(c.HAlign, was.x, was.w, dw, c.MinWidth);
            const v = this.adaptAxis(c.VAlign, was.y, was.h, dh, c.MinHeight);

            c.Move(h.at, v.at);
            c.Resize(h.size, v.size);

            /* A container that grew passes its own growth down: what is inside
             * it is anchored to *it*, not to the form. Only a fixed one -- in a
             * box the coordinates are the parent's business. */
            if ("Children" in c && this.isFixed(c)) {
                this.adaptChildren(c, h.size - was.w, v.size - was.h, base);
            }
        }
    }

    /*
     * The geometry the next adaptation measures from.  It matters that this can
     * be captured once and reused: a floor makes shrinking lossy, so a drag
     * that measured each frame from the last one would not come back where it
     * started once anything had bottomed out.  Measured from where the border
     * was grabbed, dragging in and out again is exact.
     */
    childGeometry(container = this.surface, into = {}) {
        for (const c of container.Children) {
            into[c.Name] = { x: c.X, y: c.Y, w: c.Width, h: c.Height };
            if ("Children" in c && this.isFixed(c)) this.childGeometry(c, into);
        }
        return into;
    }

    adaptAxis(align, at, size, slack, min) {
        let out = { at, size };

        if (align === "End")         out.at   = at + slack;
        else if (align === "Center") out.at   = at + Math.round(slack / 2);
        else if (align === "Fill")   out.size = size + slack;

        out.size = Math.max(out.size, min > 0 ? min : MIN_SIZE);
        return out;
    }

    /*
     * Some of the form's properties the surface has to answer to, since it is
     * what stands in for the form on screen: its size, how it lays children
     * out, and its colours.  Saying one thing in the grid and showing another
     * on the canvas is the failure worth avoiding here.
     */
    setFormProperty(key, value) {
        const was = this.formSize();
        /* Arrangement swaps the slot and refuses once there are children, so
         * the tree comes off and goes back on.  Serialised *before* the change,
         * because whether a child writes X/Y depends on the old answer. */
        const rebuilding = key === "Arrangement";
        const kids = rebuilding
            ? this.surface.Children.map((c) => this.nodeOf(c, this.isFixed(this.surface)))
            : null;
        /* The parts too: `buildSurface` replaces them with what it is given,
         * and given nothing it left the form with no Timer and no Connection. */
        const parts = rebuilding ? this.parts.map((part) => part.Serialize()) : null;

        this.root.properties = this.root.properties || {};
        this.root.properties[key] = value;

        if (key === "Width" || key === "Height") {
            const { w, h } = this.formSize();
            this.syncSize();

            /* Mid-drag the baseline is the one taken when the border was
             * grabbed; from the grid, one change is one step and what is on the
             * surface now is the baseline.
             *
             * **Only on a surface of coordinates**, the rule `adaptChildren`
             * already keeps for a nested container. In a box there are no
             * anchors to follow: a child that says no alignment (`Auto`) kept
             * the size it had been *allocated*, and `Resize` turned that into a
             * request -- a minimum -- so a `Vertical` form could never be dragged
             * smaller than it opened, and the child saved a `Width`/`Height` it
             * had never declared (examples/notify, 2026-11-27). */
            const d = this.formDrag;
            if (!this.isFixed(this.surface)) { /* the box lays its children out */ }
            else if (d) this.adaptChildren(this.surface, w - d.startW, h - d.startH, d.base);
            else        this.adaptChildren(this.surface, w - was.w, h - was.h,
                                           this.childGeometry());
        } else if (rebuilding) {
            this.select(null);
            this.buildSurface({ properties: this.root.properties,
                                components: parts, children: kids });
        } else if (key === "Margin" || key === "Padding") {
            this.applyBox();
            if (this.chrome) this.chrome.layout();
        } else if (key === "Border") {
            /* The border insets what the padding leaves, so both layers' box
             * is re-applied with it. */
            try {
                this.setLook("Border", value === undefined || value === null || value === ""
                                      ? formLookDefault("Border") : value);
            } catch (e) {
                /* Refused: a border the canvas cannot account for is none. */
                this.setLook("Border", formLookDefault("Border"));
            }
            this.applyBox();
            if (this.chrome) this.chrome.layout();
        } else if (FORM_LOOK.includes(key)) {
            try {
                this.setLook(key, value === undefined || value === null || value === ""
                                  ? formLookDefault(key) : value);
            } catch (e) { /* refused: the grid reports it, the canvas keeps what it had */ }
        }
    }

    /*
     * The same, for the form's own design values.
     *
     * A form is not on the surface -- it *is* the surface -- so its properties
     * live in the root node rather than on a widget, and its design block does
     * too.  Nothing is applied here: a window title has nowhere to be shown in
     * the designer, which is exactly the case a design value is least about.
     */
    setFormDesign(key, value) {
        this.root.design = this.root.design || {};

        if (value === undefined || value === "") delete this.root.design[key];
        else                                     this.root.design[key] = value;

        /* An empty block writes no key, the way an empty `menus` does not. */
        let any = false;
        for (const k in this.root.design) any = k !== undefined;
        if (!any) delete this.root.design;
    }
}
