/*
 * What the designer draws *over* the form: the selection outline and its
 * handles, the form's own resize grips, the alignment guides, the border that
 * says how big the window will be, and the rubber band.
 *
 * All of it lives on `Glass`, the transparent layer above `Surface` -- so a
 * control can be outlined without touching the control, and a covered one is
 * still visible.  Nothing here decides anything: the designer works out *where*
 * something goes and asks for it to be drawn, which is what keeps the arithmetic
 * of a drag in one place and the panel-poking in another.
 *
 * One per designer, like the canvas it draws on: the chrome is about the
 * selection of *this* form, and every open form has one.
 */
"use strict";

/* Colours.  `SELECT_COLOR` is the selection's blue and is read from the palette
 * too, which marks the active tool in it: the same colour means the same thing. */
export const SELECT_COLOR  = "#1c71d8";
/* A control that came out bigger than it asked for: amber, not the selection's
 * blue, because it is a statement about the control and not about the choosing. */
const OVERFLOW_COLOR = "#e5a50a";
const GUIDE_COLOR   = "#e01b24";
/* The form's grips are this grey while a control is the selection: they only
 * mark where to drag, and **no line is drawn along the form's edge, selected or
 * not** -- it gets in the way of seeing the application as it will look. They
 * take the selection's blue when the form itself is selected -- always blue,
 * even a darker one, said "selected" about a form that was not. */
const BOUNDS_COLOR  = "#77767b";

const HANDLE = 8;               // side of the little resize square

/* How long after an edit the chrome looks again: the layout a changed text
 * causes lands on a later frame, and no event reports a rectangle that moved
 * rather than one that appeared.  A few passes and no more -- waiting for an
 * allocation is `Allocated`'s, and that one is exact. */
const SETTLE_MS = 30;
/* ...and how many times it looks, each wait twice the one before: a second in
 * all. One look was a bet on the frame coming first, and with the loop held it
 * comes second: the grips then stayed where the form had been. */
const SETTLE_LOOKS = 5;

/* Which edges each handle moves: [left, top, right, bottom].  Read by the
 * designer as well -- a drag on a handle is what the table is for. */
export const HANDLES = {
    nw: [1, 1, 0, 0], n: [0, 1, 0, 0], ne: [0, 1, 1, 0],
    w:  [1, 0, 0, 0],                  e:  [0, 0, 1, 0],
    sw: [1, 0, 0, 1], s: [0, 0, 0, 1], se: [0, 0, 1, 1],
};

/* The form is resized from its far edges: right, bottom, and the corner that
 * is both.  No handles on the near edges -- the form's origin is 0,0 and
 * dragging the top-left would mean moving every control instead. */
const FORM_HANDLES = ["e", "s", "se"];

/* What the pointer says over each one, laid out like the table above it.  A
 * corner and the corner across from it are one arrow -- which is why `Cursor`
 * offers two diagonals and not four. */
const HANDLE_CURSOR = {
    nw: "ResizeTopLeft",    n: "ResizeVertical",   ne: "ResizeTopRight",
    w:  "ResizeHorizontal",                        e:  "ResizeHorizontal",
    sw: "ResizeTopRight",   s: "ResizeVertical",   se: "ResizeTopLeft",
};

export class Chrome {

    /* Four thin bars for the outline and eight little squares for the handles,
     * created once and repositioned on every change. */
    /** @param {Designer} designer */
    constructor(designer) {
        this.designer = designer;
        this.glass    = designer.glass;

        /* The lattice the moves snap to, under everything else the chrome
         * draws.  One `DrawingArea` and not a `Panel` per line: a 4-pixel grid
         * across a form is hundreds of lines, and hundreds of widgets would
         * cost more than the whole designer. */
        this.lattice = new DrawingArea();
        this.lattice.Name = "DesignerGrid";
        this.gridOn = Settings.Get("designer.grid", true);
        this.lattice.Visible = this.gridOn;
        this.lattice.On("Draw", (p, width, height) => this.drawGrid(p, width, height));
        this.glass.Add(this.lattice);

        this.outline = [];
        for (let i = 0; i < 4; i++) this.outline.push(this.bar(SELECT_COLOR));

        this.handles = {};
        for (const id in HANDLES) {
            const h = this.bar(SELECT_COLOR);
            h.Resize(HANDLE, HANDLE);
            h.Cursor = HANDLE_CURSOR[id];
            this.handles[id] = h;
        }

        /*
         * The form's own resize grips, straddling its edge and drawn as nothing
         * else: no border, only the squares to drag.  Grey while a control is the
         * selection, so they do not read as one more selection.
         */
        this.formHandles = {};
        for (const id of FORM_HANDLES) {
            const h = this.bar(BOUNDS_COLOR);
            h.Resize(HANDLE, HANDLE);
            h.Cursor = HANDLE_CURSOR[id];
            this.formHandles[id] = h;
        }

        /* Alignment guides: one vertical and one horizontal, in another colour
         * so they cannot be mistaken for the selection. */
        this.guides = { v: this.bar(GUIDE_COLOR), h: this.bar(GUIDE_COLOR) };

        /* One set of four bars per secondary selection, made on demand. */
        this.extraOutlines = [];
        this.timer = null;

    }

    bar(colour) {
        const panel = new Panel();
        panel.Background = colour;
        panel.Visible    = false;
        this.glass.Add(panel);
        return panel;
    }

    /* The View menu's tick: the lattice is the reader's, and hiding it costs no
     * layout -- the area is already the form's size. */
    setGrid(on) {
        this.gridOn = !!on;
        this.lattice.Visible = this.gridOn;
    }

    /* The lattice: one pass of thin lines at the step `snap()` uses, faint
     * enough to read as paper and not as a control.  The form's own size is the
     * area -- the board around it is not part of the drawing. */
    drawGrid(p, width, height) {
        const step = this.designer.gridStep();
        if (!(step >= 2) || width < step || height < step) return;

        p.Color     = p.Dark ? "rgba(255,255,255,0.07)" : "rgba(0,0,0,0.055)";
        p.LineWidth = 1;

        for (let x = step; x < width; x += step) {
            p.MoveTo(x, 0);
            p.LineTo(x, height);
        }
        for (let y = step; y < height; y += step) {
            p.MoveTo(0, y);
            p.LineTo(width, y);
        }
        p.Stroke();
    }

    /* --- the selection --------------------------------------------------- */

    show(on) {
        for (const bar of this.outline) bar.Visible = on;
        for (const id in this.handles) this.handles[id].Visible = on;
    }

    /*
     * Re-draws it now, once more after the layout an edit causes, and again the
     * moment the control has a rectangle.
     *
     * The outline is drawn from the control's *allocation*, and a control that
     * has just been created has none -- so the ring collapses to nothing while
     * the status bar and the property grid, which read the selection itself,
     * both say it is selected. Pasting is where that showed: the control
     * arrives in a clipboard callback and the bounded retry this used to be
     * could give up before GTK got round to it, after which nothing ever drew
     * it again. **`Allocated` is the frame GTK gives it one**, so that half is
     * exact and has no count or interval to guess at; a control that is 0x0
     * because it sits on a hidden page simply waits, which is better than a
     * retry that gave up on it for good.
     *
     * The delayed passes (`settle`) are the other half and stay: a text that just
     * changed makes a rectangle move a frame later, and nothing raises an event
     * for a size that changed rather than appeared.
     */
    position() {
        this.layout();

        this.settle();

        const primary = this.designer.selected;
        if (primary && typeof primary.Bounds === "function" && this.unsized())
            primary.On("Allocated", () => this.layout());
    }

    /* Looks again until what an edit moved has had time to land. */
    settle(wait = SETTLE_MS, looks = SETTLE_LOOKS) {
        if (this.timer) this.timer.Stop();
        this.timer = Timer.After(wait, () => {
            this.timer = null;
            try { this.layout(); } catch (e) { return; /* the tab went */ }
            /* A size that changed asked again from the start, in there. */
            if (!this.timer && looks > 1) this.settle(wait * 2, looks - 1);
        });
    }

    /* Whether what is selected has no size yet -- which is not the same as
     * nothing being selected, and is the only case worth asking again about. */
    unsized() {
        const primary = this.designer.selected;
        if (!primary) return false;

        const rect = this.designer.rectOf(primary);
        return !rect || rect.w <= 0 || rect.h <= 0;
    }

    /*
     * An outline around every selected control, and handles only when there is
     * one: resizing several at once has no obvious meaning, and offering the
     * handles would suggest it does.
     */
    layout() {
        const d = this.designer;

        /* The lattice is the form's rectangle, not the board's. */
        this.lattice.Move(0, 0);
        this.lattice.Resize(d.surface.Width, d.surface.Height);

        this.layoutBounds();

        const pool = this.outlinePool(Math.max(0, d.selection.length - 1));
        for (const bars of pool) for (const bar of bars) bar.Visible = false;

        const primary = d.selected;
        const rect    = primary && d.rectOf(primary);
        if (!rect) {
            this.show(false);
            return;
        }

        this.frameBars(this.outline, rect);

        /* The outline is what says it on the canvas: amber when the control came
         * out bigger than it asked for. */
        const colour = d.overflow(primary) ? OVERFLOW_COLOR : SELECT_COLOR;
        for (const bar of this.outline) {
            bar.Background = colour;
            bar.Visible    = true;
        }

        const single = d.selection.length === 1;
        const half   = HANDLE / 2;
        const at = {
            nw: [rect.x, rect.y],
            n:  [rect.x + rect.w / 2, rect.y],
            ne: [rect.x + rect.w, rect.y],
            w:  [rect.x, rect.y + rect.h / 2],
            e:  [rect.x + rect.w, rect.y + rect.h / 2],
            sw: [rect.x, rect.y + rect.h],
            s:  [rect.x + rect.w / 2, rect.y + rect.h],
            se: [rect.x + rect.w, rect.y + rect.h],
        };
        for (const id in at) {
            this.handles[id].Move(Math.round(at[id][0] - half),
                                  Math.round(at[id][1] - half));
            this.handles[id].Visible = single;
        }

        /* The secondaries, outline only -- and each says for itself whether it
         * fits, since that is a fact about the control and not about the set. */
        let i = 0;
        for (const control of d.selection) {
            if (control === primary) continue;
            const r = d.rectOf(control);
            if (r) {
                const own = d.overflow(control) ? OVERFLOW_COLOR : SELECT_COLOR;
                for (const bar of pool[i]) bar.Background = own;
                this.frameBars(pool[i], r);
            }
            i++;
        }
    }

    /* Which handle is under the pointer.  Only offered when a single control is
     * selected, which is the same rule `layout` draws by. */
    handleAt(x, y) {
        if (this.designer.selection.length !== 1) return null;
        for (const id in this.handles) {
            const h = this.handles[id];
            if (x >= h.X && x < h.X + HANDLE && y >= h.Y && y < h.Y + HANDLE) {
                return id;
            }
        }
        return null;
    }

    /* One set of four bars per secondary control, created on demand and reused
     * afterwards. */
    outlinePool(count) {
        while (this.extraOutlines.length < count) {
            const bars = [];
            for (let i = 0; i < 4; i++) bars.push(this.bar(SELECT_COLOR));
            this.extraOutlines.push(bars);
        }
        return this.extraOutlines;
    }

    frameBars(bars, r) {
        const at = [
            [r.x, r.y, r.w, 1],             // arriba
            [r.x, r.y + r.h - 1, r.w, 1],   // abajo
            [r.x, r.y, 1, r.h],             // izquierda
            [r.x + r.w - 1, r.y, 1, r.h],   // derecha
        ];
        for (let i = 0; i < 4; i++) {
            bars[i].Move(at[i][0], at[i][1]);
            bars[i].Resize(at[i][2], at[i][3]);
            bars[i].Visible = true;
        }
    }

    /* --- the form's border and its grips ---------------------------------- */

    layoutBounds() {
        const gw = this.glass.Width, gh = this.glass.Height;
        if (!this.designer.root || gw <= 0 || gh <= 0) {
            /* A tab just opened has no allocation, and nothing else asks again:
             * the grips were missing until the first click. `Allocated` is the
             * frame the glass gets one, and it is listened for once. */
            if (this.designer.root && !this.waitingForGlass) {
                this.waitingForGlass = true;
                this.glass.On("Allocated", () => {
                    this.waitingForGlass = false;
                    this.layout();
                });
            }
            for (const id of FORM_HANDLES) this.formHandles[id].Visible = false;
            return;
        }

        /* Only the border and its grips: what falls outside the form is the
         * scroller's background and needs no laying out.
         *
         * The **client** size and not the declared one: a form with menus has a
         * bar above this layer taking part of the window, so the border of the
         * board is where the canvas ends.  Drawn at the declared height, the
         * bottom edge and its two grips would land below the glass and could not
         * be grabbed at all.  What the grip *does* is unaffected -- a drag moves
         * the window's height, and the two differ by a constant. */
        const { w, h } = this.designer.clientSize();
        const colour = this.designer.selected ? BOUNDS_COLOR : SELECT_COLOR;
        for (const id of FORM_HANDLES) this.formHandles[id].Background = colour;
        this.layoutFormHandles(w, h);
    }

    /* Straddling the border, so the grip is grabbable from either side of it. */
    layoutFormHandles(w, h) {
        const half = HANDLE / 2;
        /* Glass starts inside the form's whole inset -- margin, border and
         * padding, which is what `formInset()` answers; the window's edge is
         * outside all three.  And the edge is where the surface *really* ends,
         * not where the declared size says: contents that cannot fit make the
         * window bigger than asked, so a form dragged smaller than what is in it
         * keeps its grips on the corner that is drawn.  Declared size is only
         * the answer before there is an allocation. */
        const i    = this.designer.formInset();
        const real = this.designer.surface.ClientBounds();
        const rw   = real && real.Width  > 0 ? real.Width  + i.r : w - i.l;
        const rh   = real && real.Height > 0 ? real.Height + i.b : h - i.t;
        /* Middles of the window's edges, in Glass's coordinates: the window is
         * the content plus the inset on each side, and starts `inset` before it. */
        const mx = rw / 2 - i.l / 2, my = rh / 2 - i.t / 2;
        const at = { e: [rw, my], s: [mx, rh], se: [rw, rh] };

        /* An allocation that arrives after this layout (the contents refused to
         * shrink) is not announced to anybody: look again until it settles. */
        const key = real ? `${real.Width}x${real.Height}` : "";
        if (key !== this.formEdge) {
            this.formEdge = key;
            this.settle();
        }
        for (const id of FORM_HANDLES) {
            this.formHandles[id].Move(Math.round(at[id][0] - half),
                                      Math.round(at[id][1] - half));
            this.formHandles[id].Visible = true;
        }
    }

    formHandleAt(x, y) {
        for (const id of FORM_HANDLES) {
            const h = this.formHandles[id];
            if (h.Visible && x >= h.X && x < h.X + HANDLE &&
                y >= h.Y && y < h.Y + HANDLE) {
                return id;
            }
        }
        return null;
    }

    /* --- guides ------------------------------------------------------------
     *
     * A line across the board, where the designer worked out that an edge lines
     * up with another control's -- or, in a box, where a dragged control would
     * land.  The same two bars serve both, which is what they are for: saying
     * where something is about to go.
     */
    showGuide(axis, at, span) {
        const g = this.guides[axis];
        if (axis === "v") { g.Move(Math.round(at), 0); g.Resize(1, span); }
        else              { g.Move(0, Math.round(at)); g.Resize(span, 1); }
        g.Visible = true;
    }

    hideGuide(axis) {
        this.guides[axis].Visible = false;
    }

    hideGuides() {
        this.hideBand();                       /* the stack's mark, if there is one */
        this.guides.v.Visible = false;
        this.guides.h.Visible = false;
    }

    /* The boundary a control would be inserted at, drawn across the box. */
    insertionMark(horizontal, at, area) {
        const mark  = horizontal ? this.guides.v : this.guides.h;
        const other = horizontal ? this.guides.h : this.guides.v;

        other.Visible = false;
        if (horizontal) mark.Move(Math.round(at), area.y);
        else            mark.Move(area.x, Math.round(at));
        mark.Resize(horizontal ? 2 : area.w, horizontal ? area.h : 2);
        mark.Visible = true;
    }

    /* --- the rubber band ---------------------------------------------------
     *
     * Drawn with the first spare set of outline bars: a band and a selection
     * never show at the same time, so there is nothing to keep apart.
     */
    showBand(r) {
        this.frameBars(this.outlinePool(1)[0], r);
    }

    /*
     * Where a drop into a stack would land: the outline of the layer it would go
     * on top of.
     *
     * Not a line, which is what every other container gets, because in a stack
     * there is no boundary to draw one at -- every child has the whole of the
     * container, so what the drag chooses is which of them it lands over.
     *
     * Drawn with the band's own bars: a rubber band is a gesture on the surface
     * and this is a drag over one container, so the two are never asked for at
     * once -- and `hideGuides`, which every gesture ends with, takes it down.
     */
    layerMark(r) {
        this.showBand(r);
    }

    hideBand() {
        for (const bar of this.outlinePool(1)[0]) bar.Visible = false;
    }
}
