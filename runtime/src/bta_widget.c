/*
 * The widget <-> JS bridge.
 *
 * All widget classes share one JSClassID and one finalizer; what makes a
 * Button a Button is its prototype, which bta_widgets_init() chains from the
 * class table.  Every JS widget object keeps a BtaWidget in its opaque slot.
 */
#include "bta.h"
/* The parameters every method and event declares beside itself, generated from
 * those comments by `tools/extract_signatures.cmake`. */
#include "bta_signatures.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifdef G_OS_WIN32
#include <gdk/win32/gdkwin32.h>
#endif

JSClassID bta_widget_class_id;

/* ------------------------------------------------------------- unwrapping */

BtaWidget *bta_widget_of(JSValueConst v)
{
    return JS_GetOpaque(v, bta_widget_class_id);
}

BtaWidget *bta_this(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = JS_GetOpaque(this_val, bta_widget_class_id);
    if (!w)
        JS_ThrowTypeError(ctx, "not a widget");
    return w;
}

/* Below, with Bounds: the `Allocated` event a control can ask to hear. */
static void bta_widget_when_allocated(BtaWidget *w);
/* Below, with bta_widget_watch: drop a watch that unhooked itself. */
static void widget_unwatch(BtaWidget *w, gpointer object);

void bta_widget_bind(BtaWidget *w, JSValueConst form, const char *name)
{
    if (!w)
        return;
    JS_FreeValue(w->ctx, w->form);
    w->form = JS_DupValue(w->ctx, form);

    /* Copy before freeing: callers legitimately pass w->name itself, to rebind
     * a control to a different form without renaming it. */
    char *copy = g_strdup(name);
    g_free(w->name);
    w->name = copy;

    /*
     * A control whose form answers `Allocated` hears it the first time GTK
     * gives it a rectangle.  Asked here because bind is the one moment every
     * named control passes through, and the `.form` loader binds before the
     * control is attached -- so this is always too early for an allocation,
     * which is the case the event exists for.  See bta_widget_when_allocated.
     */
    if (bta_has_handler(w, "Allocated"))
        bta_widget_when_allocated(w);
}

/*
 * What every way of adding a child has to do, whatever the container: keep a
 * JS reference to the child, and bind it to the form.
 *
 * Neither is bookkeeping.  The wrapper *owns* the BtaWidget, so a child that
 * only GTK holds gets collected while GTK still shows it -- and the next mouse
 * motion over it reads freed memory.  The binding is what makes its events
 * dispatch as Name_Click at all.
 */
/* Below, with HAlign: where a control sits is one subject, and this is the half
 * of it that only GTK can carry out. */
static void widget_apply_align(BtaWidget *w);

/* Defined below, beside `Direction`: a child that arrives under an explicit
 * direction has to hear it, or a `GtkBox` built later never mirrors. */
static void direction_apply(GtkWidget *widget, GtkTextDirection inherited);

void bta_widget_adopt(JSContext *ctx, JSValueConst parent_val, BtaWidget *parent,
                      JSValueConst child_val, BtaWidget *child)
{
    if (!parent || !child)
        return;
    JSValue *slot = bta_widget_note(parent, BTA_NOTE_CHILDREN);
    if (!JS_IsArray(*slot)) {
        JS_FreeValue(ctx, *slot);
        *slot = JS_NewArray(ctx);
    }
    JSValue kids = *slot;

    JSValue  lenv = JS_GetPropertyStr(ctx, kids, "length");
    uint32_t len  = 0;
    JS_ToUint32(ctx, &len, lenv);
    JS_FreeValue(ctx, lenv);

    JS_SetPropertyUint32(ctx, kids, len, JS_DupValue(ctx, child_val));

    JSValueConst form = parent->is_form ? parent_val : parent->form;
    if (JS_IsUndefined(child->form))
        bta_widget_bind(child, form, child->name);
    bta_widget_bind_tree(child, form);

    /* It has a parent now, and what HAlign/VAlign do depends on which kind it
     * is. Said here because this is the one place every way of adding a child
     * goes through -- a page appended to a notebook never sees relayout. */
    widget_apply_align(child);

    /* The parent's direction is explicit on its own widget, and a container
     * built after this child arrived -- a panel's `Arrangement` swapping in a
     * GtkBox -- only mirrors if the direction reached the child as a change. */
    direction_apply(child->gtk, gtk_widget_get_direction(parent->gtk));
    bta_widget_relayout(child);

    /* ...and a `Separator` computes the room its size means here too, for the
     * roads that arrive without `bta_container_attach` (a page appended to a
     * notebook or a switcher): the alignment above is the pick's business, and
     * this is the paint's. */
    if (GTK_IS_SEPARATOR(child->gtk))
        bta_separator_room(child);
}

/*
 * The inverse of adopting: drop the parent's reference to a child.
 *
 * Every way of *removing* a child has to do this, or a designer that creates and
 * deletes controls -- or an IDE that opens and closes tabs -- piles wrappers up
 * forever.  Silent, since a child that was never adopted is not an error.
 */
void bta_widget_release(JSContext *ctx, JSValueConst parent_val,
                        JSValueConst child_val)
{
    JSValue kids = JS_GetPropertyStr(ctx, parent_val, "__children");
    if (!JS_IsArray(kids)) {
        JS_FreeValue(ctx, kids);
        return;
    }

    JSValue fn  = JS_GetPropertyStr(ctx, kids, "indexOf");
    JSValue arg = JS_DupValue(ctx, child_val);
    JSValue at  = JS_Call(ctx, fn, kids, 1, (JSValueConst *)&arg);
    int32_t idx = -1;

    JS_ToInt32(ctx, &idx, at);

    if (idx >= 0) {
        JSValue splice  = JS_GetPropertyStr(ctx, kids, "splice");
        JSValue args[2] = { JS_NewInt32(ctx, idx), JS_NewInt32(ctx, 1) };

        JS_FreeValue(ctx, JS_Call(ctx, splice, kids, 2, (JSValueConst *)args));
        JS_FreeValue(ctx, args[0]);
        JS_FreeValue(ctx, args[1]);
        JS_FreeValue(ctx, splice);
    }

    JS_FreeValue(ctx, at);
    JS_FreeValue(ctx, arg);
    JS_FreeValue(ctx, fn);
    JS_FreeValue(ctx, kids);
}

/*
 * Binding cascades down a subtree that was built before it was attached: a row
 * assembled out of controls and only then added to a list has children whose
 * form is still unset, and an unbound control dispatches no events at all.
 * Controls that already belong to a form keep it -- this only fills in blanks.
 */
void bta_widget_bind_tree(BtaWidget *w, JSValueConst form)
{
    if (!w || !w->slot)
        return;

    for (GtkWidget *c = bta_slot_first_child(w->slot);
         c; c = gtk_widget_get_next_sibling(c)) {

        BtaWidget *cw = bta_slot_child(c);
        if (!cw)
            continue;
        if (JS_IsUndefined(cw->form))
            bta_widget_bind(cw, form, cw->name);
        bta_widget_bind_tree(cw, form);
    }
}

/*
 * The first control under `w` carrying `Default` or `Cancel`, depth first.
 *
 * Depth first and not the slot's own children only: a dialog's buttons are as
 * likely to be in a row inside a panel as loose on the surface, and *which
 * container they happen to be in* is not what the declaration is about. Tree
 * order is what makes two of them a decidable question -- see `form_show`.
 */
BtaWidget *bta_widget_flagged(BtaWidget *w, bool cancel)
{
    if (!w || !w->slot)
        return NULL;

    for (GtkWidget *c = bta_slot_first_child(w->slot);
         c; c = gtk_widget_get_next_sibling(c)) {

        BtaWidget *cw = bta_slot_child(c);
        if (!cw)
            continue;
        if (cancel ? cw->is_cancel : cw->is_default)
            return cw;

        BtaWidget *deeper = bta_widget_flagged(cw, cancel);
        if (deeper)
            return deeper;
    }
    return NULL;
}

/* --------------------------------------------------------------- geometry */

#ifdef G_OS_WIN32
/*
 * A shown window's content box, asked of Win32 directly. `SetWindowPos`
 * counts the whole window and a form's `Width` and `Height` are its content,
 * so the title bar and border -- the difference between the two rectangles,
 * measured on this window -- are added back, in physical pixels.
 * `SWP_NOACTIVATE` keeps it from stealing the focus.
 */
static void win32_set_content_size(GtkWidget *window, int width, int height)
{
    GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(window));
    HWND        hwnd    = surface ? gdk_win32_surface_get_handle(surface) : NULL;

    if (!hwnd)
        return;

    RECT wr, cr;
    int  scale = gdk_surface_get_scale_factor(surface);

    GetWindowRect(hwnd, &wr);
    GetClientRect(hwnd, &cr);
    SetWindowPos(hwnd, NULL, 0, 0,
                 width * scale + (wr.right - wr.left) - (cr.right - cr.left),
                 height * scale + (wr.bottom - wr.top) - (cr.bottom - cr.top),
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

/*
 * **A window the user cannot drag is still one the program can size.** GDK
 * holds a non-resizable surface to its size in the Win32 size messages, and
 * takes new limits only when the next frame presents -- so `SetWindowPos`
 * was refused silently (a shown `Resizable = false` form stayed at 320x200
 * where a resizable one went to 410x270), and lifting `Resizable` around the
 * call changed nothing (2026-11-12). Over frames it works: lift it, let a
 * frame present that, size the window, let a frame present the size, put it
 * back -- and the size holds. On Linux `set_default_size` alone does it.
 * One pending record per window, so a second `Resize` inside those frames
 * only changes the size the first one will ask for.
 */
#define FIXED_RESIZE_KEY "bta-fixed-resize"

typedef struct {
    int width, height;
    int frame;
} FixedResize;

static gboolean fixed_resize_tick(GtkWidget *window, GdkFrameClock *clock,
                                  gpointer data)
{
    FixedResize *r = data;

    (void)clock;
    /* The first tick runs before that frame lays out, so the lifted limits
     * are presented by it and are in force from the second. */
    if (++r->frame == 2)
        win32_set_content_size(window, r->width, r->height);
    if (r->frame < 3)
        return G_SOURCE_CONTINUE;
    gtk_window_set_resizable(GTK_WINDOW(window), FALSE);
    g_object_set_data(G_OBJECT(window), FIXED_RESIZE_KEY, NULL);
    return G_SOURCE_REMOVE;
}

static void win32_resize_shown(GtkWidget *window, int width, int height)
{
    FixedResize *pending = g_object_get_data(G_OBJECT(window), FIXED_RESIZE_KEY);

    if (pending) {
        pending->width  = width;
        pending->height = height;
        return;
    }
    if (gtk_window_get_resizable(GTK_WINDOW(window))) {
        win32_set_content_size(window, width, height);
        return;
    }

    FixedResize *r = g_new0(FixedResize, 1);

    r->width  = width;
    r->height = height;
    /* The record lives as long as the tick: the tick's destroy frees it, and
     * that runs when the window goes too. */
    g_object_set_data(G_OBJECT(window), FIXED_RESIZE_KEY, r);
    gtk_window_set_resizable(GTK_WINDOW(window), TRUE);
    gtk_widget_add_tick_callback(window, fixed_resize_tick, r, g_free);
}
#else
/*
 * **A configure for an earlier size overwrites the one just asked for.**
 *
 * On Linux a shown form's `Resize` is `gtk_window_set_default_size`, which GTK
 * honours on the next layout -- but GTK also writes a configure's size *back*
 * into the default size (`surface_size_changed`), because that is how a
 * person's own resize is remembered.  So a configure still in flight for the
 * size before the request -- a form growing to fit what it holds, which is laid
 * out in two passes, or two `Resize` calls a frame apart -- lands after it and
 * replaces it, and the next layout computes the old size again.  GTK 4 removed
 * `gtk_window_resize` and has no way to ask a second time.
 *
 * So the request is repeated over the next frames: until the window has it, or
 * until the retries run out.  Bounded on purpose -- a person resizing by hand
 * has the window at once, and the retry only says the same number again for a
 * moment.  `docs/issues/ISSUE-resize-lost-in-flight.md` is the report;
 * `tests/widgets`' `testAnchorsPushed` asks for a size while the second pass is
 * still in flight, which is the window where this was lost.
 */
#define RESIZE_RETRY_KEY "bta-resize-retry"

/* Ten frames: the configure that loses the race is one the previous layout has
 * already sent, so it lands within a frame or two; the rest is margin for a
 * busy machine. */
#define RESIZE_RETRY_FRAMES 10

typedef struct {
    int width, height;                  /* what the program asked; -1 is unasked */
    int left;
} ResizeRetry;

static gboolean resize_retry_tick(GtkWidget *window, GdkFrameClock *clock,
                                  gpointer data)
{
    ResizeRetry *r = data;

    (void)clock;
    /* The allocation is the content box, which is what `Resize` means. */
    bool there = (r->width  <= 0 || gtk_widget_get_width(window)  == r->width)
              && (r->height <= 0 || gtk_widget_get_height(window) == r->height);
    if (there || --r->left <= 0) {
        /* Cleared before the tick goes: the record is freed by the tick's own
         * destroy notify, and this key carries none -- a second `Resize` is
         * the only thing that finds it. */
        g_object_set_data(G_OBJECT(window), RESIZE_RETRY_KEY, NULL);
        return G_SOURCE_REMOVE;
    }
    gtk_window_set_default_size(GTK_WINDOW(window), r->width, r->height);
    return G_SOURCE_CONTINUE;
}

static void resize_retry_arm(GtkWidget *window, int width, int height)
{
    ResizeRetry *pending = g_object_get_data(G_OBJECT(window), RESIZE_RETRY_KEY);

    /* A second request inside those frames only changes the size the first one
     * is asking for, the way the Win32 path does. */
    if (pending) {
        pending->width  = width;
        pending->height = height;
        pending->left   = RESIZE_RETRY_FRAMES;
        return;
    }

    ResizeRetry *r = g_new0(ResizeRetry, 1);

    r->width  = width;
    r->height = height;
    r->left   = RESIZE_RETRY_FRAMES;
    g_object_set_data(G_OBJECT(window), RESIZE_RETRY_KEY, r);
    gtk_widget_add_tick_callback(window, resize_retry_tick, r, g_free);
}
#endif

void bta_widget_relayout(BtaWidget *w)
{
    if (!w || !w->gtk)
        return;

    if (w->is_form) {
        /* A form's box is the window itself, not a slot in some parent. */
        if (w->w > 0 || w->h > 0) {
            gtk_window_set_default_size(GTK_WINDOW(w->gtk),
                                        w->w > 0 ? w->w : -1,
                                        w->h > 0 ? w->h : -1);
            /* **`set_default_size` only affects the first show.** GTK has no
             * `gtk_window_resize` in GTK4, and on Windows the default-size
             * property is ignored once the surface exists: measured with this
             * very test, a 400x300 form resized to 400x480 kept its 300.  The
             * Win32 surface still has its HWND, so ask the window directly. */
            if (gtk_widget_get_mapped(w->gtk)) {
#ifdef G_OS_WIN32
                win32_resize_shown(w->gtk,
                                   w->w > 0 ? w->w : gtk_widget_get_width(w->gtk),
                                   w->h > 0 ? w->h : gtk_widget_get_height(w->gtk));
#else
                /* Here the default size *is* the road, and it is the configure
                 * in flight that undoes it: see `resize_retry_arm`. */
                resize_retry_arm(w->gtk, w->w, w->h);
#endif
            }
        }
        return;
    }

    /*
     * A stretched control asks GTK for its *floor*, not for the size it was
     * drawn at: its width is derived from the container's, so the number in
     * the .form is where the anchor's gaps were measured from and not a
     * minimum. Requesting the drawn size instead is what stopped a window
     * from ever being made smaller than the form was designed.
     *
     * On an axis that is not stretched the two are the same thing, and the
     * request is the drawn size as it always was.
     */
    int req_w = w->halign == BTA_ALIGN_FILL ? w->min_w : w->w;
    int req_h = w->valign == BTA_ALIGN_FILL ? w->min_h : w->h;


    gtk_widget_set_size_request(w->gtk, req_w > 0 ? req_w : -1,
                                        req_h > 0 ? req_h : -1);

    /* Which of the two placings applies is the parent's to say, and a control
     * changes parents: re-asked here, where every move already lands. */
    widget_apply_align(w);

    /* ...and a class whose size is read as something other than a size
     * recomputes what it derives, here for the same reason: a `Separator`'s
     * room is whatever its across size has beyond the rule. */
    if (GTK_IS_SEPARATOR(w->gtk))
        bta_separator_room(w);

    /* The surface reads x/y off the widget itself, so moving one is only a
     * matter of telling it to lay out again. */
    GtkWidget *parent = gtk_widget_get_parent(w->gtk);
    if (parent && BTA_IS_FIXED(parent))
        gtk_widget_queue_allocate(parent);
}

/* ---------------------------------------------------------------- events */

/*
 * **Two roads to a handler, and the control's own is the first.**
 *
 * `On(event, fn)` puts a function on the control itself; the `.form`
 * convention puts `<name>_<event>` on the form.  A control carrying both is a
 * mistake rather than a layering -- two handlers for one event, and only one of
 * them can answer a `Paginate` -- so these are not merged: the one installed on
 * the control answers and the named one is not called.
 *
 * **The pair is refused at every act that completes it**, and there are three:
 * `On` throws when the form already answers that event by name, the `Name`
 * setter throws when the control already carries a handler the new name would
 * answer, and `bta_widget_adopt_refused` throws when a control arrives at a
 * form carrying both.  The third is the one that is easy to miss, because the
 * other two ask about `w->form` and a control built in code has not got one
 * until it is adopted -- so named-then-`On`-then-`Add` passed both and made the
 * pair in silence.  Its note says why it cannot live in `bta_widget_adopt`.
 *
 * **So this line is what is left over, and only one thing reaches it**: a
 * `<name>_<event>` assigned onto the form afterwards, which is not something
 * the runtime can watch -- a form is an ordinary JavaScript object, and there
 * is no fourth act to hook.  That much is inherent rather than unfinished, and
 * it is why this fallback stays rather than becoming an assertion.
 *
 * **`this` differs between the two roads, deliberately.**  A named handler is
 * found *on* the form and is called as its method, the way any property lookup
 * ends.  A function handed to `On` was found nowhere -- it is an argument -- so
 * it is called with `this` undefined, which is what every other callback this
 * runtime is handed gets (`Timer`, `Lock.Hold`, `Http`, `Exec`, `Dialog`).
 * Every project source is evaluated with `JS_EVAL_FLAG_STRICT`, so a non-arrow
 * function that reads `this` throws where it is written rather than finding the
 * global object.
 */
/*
 * **Is this control part of a drawing?** -- inside a container whose
 * `Designing` is on, at any depth, and not counting the container itself.
 *
 * A form designer builds the form it draws out of real controls, in its own
 * window, so every one of them is bound to the *designer's* form: a drawn
 * `Notebook` named `Tabs` that switched page ran the IDE's own `Tabs_Switch`
 * and moved the IDE to another file. Nothing about the drawing can tell the
 * two forms apart by name, so the drawing says what it is and the dispatch
 * asks.
 *
 * **Only the named road is closed.** A handler installed with `On` was put on
 * the control by whoever built the drawing -- the designer listens to a drawn
 * control's `Allocated` that way -- and nobody else can have put one there.
 *
 * Asked by walking up GTK's parents, so it holds however a control got in
 * (`AddNode`, `Add`, a paste) and costs nothing on the common path: the
 * dispatch asks only once it has found a named handler to call.
 */
bool bta_widget_drawn(BtaWidget *w)
{
    if (!w || !w->gtk)
        return false;
    for (GtkWidget *c = gtk_widget_get_parent(w->gtk); c;
         c = gtk_widget_get_parent(c)) {
        BtaWidget *cw = g_object_get_data(G_OBJECT(c), BTA_WIDGET_QUARK);
        if (cw && cw != w && cw->designing)
            return true;
    }
    return false;
}

/*
 * **The form whose handler is running**, which no argument names.
 *
 * `Message` and a Toast need a window, and a toast needs the form's own host:
 * the active window is not the form that opened a dialog in `Form_Open` (it is
 * shown after the handler), and a handler in a background window is not the
 * active one. The dispatch knows both -- `w` is the form itself for its own
 * events and the control for a control's -- so it says so for the length of
 * the call and no longer. A handler may close the form; the pointer is not
 * dereferenced after `JS_Call`.
 *
 * A component is not a window: its own events answer with the form that hosts
 * it, which is where a toast would have to live.
 */
static BtaWidget *current_form = NULL;

BtaWidget *bta_current_form(void)
{
    return current_form;
}

static BtaWidget *emit_form_of(BtaWidget *w)
{
    int guard = 0;

    while (w && !w->is_form && guard++ < 64) {
        if (JS_IsUndefined(w->form))
            return NULL;
        BtaWidget *up = bta_widget_of(w->form);
        if (!up || up == w)
            return NULL;
        w = up;
    }
    return w && w->is_form ? w : NULL;
}

static JSValue emit_on(JSContext *ctx, BtaWidget *w, JSValueConst form,
                       const char *name, const char *event,
                       int argc, JSValueConst *argv, bool *threw)
{
    if (threw)
        *threw = false;

    JSValue      fn   = JS_UNDEFINED;
    JSValueConst self = JS_UNDEFINED;

    if (w && JS_IsObject(w->handlers))
        fn = JS_GetPropertyStr(ctx, w->handlers, event);

    if (!JS_IsFunction(ctx, fn)) {
        JS_FreeValue(ctx, fn);

        if (!name || JS_IsUndefined(form))
            return JS_UNDEFINED;

        /*
         * **A value the `.form` declared is not an event of the program's.**
         * The loader assigns through the real setters, and GTK answers some
         * of them with its own signal -- a `ComboBox` given `Items` and
         * `Index` raised `Select` twice, a `TextBox` given `Text` raised
         * `Change`, a `Notebook` given `Current` raised `Switch` -- all
         * before `Form_Open` and with the controls declared later not yet on
         * the form. The 19 handlers in the IDE, the libraries and the
         * examples that heard one all guarded against it (`if (!this.CmbZoom)
         * return`) and none wanted it -- measured over the suite and every
         * example -- so the
         * by-name road is closed while the form's `.form` is applied: what
         * VB6 and Qt's `connectSlotsByName` do by connecting afterwards.
         *
         * **By name only.** A handler put on with `On` is the control's own
         * wiring -- a component listening to the controls inside it -- and a
         * component's setter applied by its host's `.form` still needs it.
         * After the load an assignment from code raises the event as before.
         */
        BtaWidget *owner = bta_widget_of(form);
        if (owner && owner->loading)
            return JS_UNDEFINED;

        char *key = g_strdup_printf("%s_%s", name, event);
        fn   = JS_GetPropertyStr(ctx, form, key);
        self = form;
        g_free(key);

        /* A drawing answers to nobody by name: see bta_widget_drawn. */
        if (JS_IsFunction(ctx, fn) && bta_widget_drawn(w)) {
            JS_FreeValue(ctx, fn);
            return JS_UNDEFINED;
        }
    }

    JSValue result = JS_UNDEFINED;
    if (JS_IsFunction(ctx, fn)) {
        int64_t prof = bta_profile_begin();

        /*
         * **Nothing borrowed survives the handler.** `name` is the control's
         * or the menu item's own string, and a handler that renames the
         * control or rebuilds the menu (`this.Menu = [...]` from an item's
         * `Click` -- the ordinary way a menu changes) frees it; `form` is the
         * item's reference. So the name the label needs is copied before the
         * call, and the form is held across it.
         */
        char   *said   = prof && name && *name ? g_strdup(name) : NULL;
        JSValue holder = JS_DupValue(ctx, self);

        BtaWidget *owner = w ? emit_form_of(w) : NULL;
        if (!owner && JS_IsObject(form))
            owner = emit_form_of(bta_widget_of(form));

        BtaWidget *was = current_form;
        if (owner)
            current_form = owner;

        result = JS_Call(ctx, fn, holder, argc, argv);

        current_form = was;

        /* Read before the label below: the profiler's own string work is not
         * part of what the handler took. */
        int64_t done = prof ? g_get_monotonic_time() : 0;

        /*
         * Every event whose handler ran is a span, named by the pair the
         * dispatch looked up. **Only when a handler is there**, which is the
         * common case's opposite: a pointer over a twelve-deep tree raises
         * twelve dispatches and measured one handler in 3850, so nothing is
         * built -- no mark, no label -- for the other 3849. The label is built
         * under the active check for the same reason; an idle run pays a load.
         */
        if (prof) {
            char *label = said ? g_strdup_printf("%s_%s", said, event)
                               : g_strdup(event);
            bta_profile_end_at(prof, done, "Event", label, "");
            g_free(label);
        }
        g_free(said);
        JS_FreeValue(ctx, holder);

        if (JS_IsException(result)) {
            bta_dump_error(ctx);
            JS_FreeValue(ctx, result);
            result = JS_UNDEFINED;
            if (threw)
                *threw = true;
        }
        bta_drain_jobs(JS_GetRuntime(ctx));
    }
    JS_FreeValue(ctx, fn);
    return result;
}

/*
 * **Would this control answer that event by name as well?**
 *
 * Asked where the *second* handler is written -- `On`, and the rename that can
 * create the same pair afterwards -- so the ambiguity is refused at the line
 * that makes it rather than resolved by a rule nobody can see.
 *
 * **Both the form and the name are passed rather than read off `w`**, because
 * two of the three doors ask about something the control has not got yet: the
 * rename asks about the name it is *about to* take, and the adoption about the
 * form it is *about to* be bound to.
 */
static bool named_handler_exists(JSContext *ctx, JSValueConst form,
                                 const char *name, const char *event)
{
    if (!name || !*name || JS_IsUndefined(form))
        return false;

    char   *key = g_strdup_printf("%s_%s", name, event);
    JSValue fn  = JS_GetPropertyStr(ctx, form, key);
    bool    had = JS_IsFunction(ctx, fn);

    /* A form is an ordinary object and the lookup can throw -- an accessor of
     * its own, or OOM.  Both callers are guards that answer yes or no and have
     * nowhere to report it, so it is consumed here: left pending it would land
     * on whoever asked the context next, half a program away. */
    if (JS_IsException(fn))
        JS_FreeValue(ctx, JS_GetException(ctx));

    JS_FreeValue(ctx, fn);
    g_free(key);
    return had;
}

/*
 * The same question asked of every handler a control carries: which of them
 * `name` on `form` would answer too, or NULL for none.  The caller frees it.
 *
 * Two doors need this -- the rename and the adoption -- and `On` needs only the
 * single-event form above, since it is installing one.
 */
static char *pair_with_named(JSContext *ctx, BtaWidget *w,
                             JSValueConst form, const char *name)
{
    JSPropertyEnum *tab = NULL;
    uint32_t        len = 0;
    char           *bad = NULL;

    if (!JS_IsObject(w->handlers) || JS_IsUndefined(form))
        return NULL;

    if (JS_GetOwnPropertyNames(ctx, &tab, &len, w->handlers,
                               JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) != 0) {
        /* It throws rather than answering, and both callers are guards with
         * nowhere to report it: consumed, or it surfaces at whatever asks the
         * context next. */
        JS_FreeValue(ctx, JS_GetException(ctx));
        return NULL;
    }

    for (uint32_t i = 0; i < len; i++) {
        const char *event = JS_AtomToCString(ctx, tab[i].atom);

        if (!event)
            JS_FreeValue(ctx, JS_GetException(ctx));
        else if (!bad && named_handler_exists(ctx, form, name, event))
            bad = g_strdup(event);
        JS_FreeCString(ctx, event);
        JS_FreeAtom(ctx, tab[i].atom);
    }
    js_free(ctx, tab);
    return bad;
}

/*
 * **The third door, and the one that has to be asked before anything moves.**
 *
 * `On` and the `Name` setter both ask about `w->form`, and a control built in
 * code has not got one until it is adopted -- so a control that is *named* and
 * *given a handler* before `Add` passes both and arrives at a form that answers
 * its name.  Measured before this existed: `Add` then `On` was refused, `On`
 * then `Name` was refused, and `Name` + `On` then `Add` was not, and the pair it
 * made was silent.
 *
 * **It cannot live in `bta_widget_adopt`**, which is where the binding happens
 * and is the choke point every container goes through: adopt runs *after* the
 * child is already in GTK -- after `bta_container_attach`, after
 * `gtk_notebook_append_page`, after `gtk_stack_add_child` -- so refusing there
 * would leave a half-attached control, which is the `AddNode` trap this tree
 * already carries.  So it is a question, asked first, by the five verbs that
 * bring an unbound control in: `Container.Add`, `Notebook.Append` (twice, for
 * the page and its tab), `Notebook.SetAction`, `Notebook.SetTabLabel` and
 * `Switcher.Append`.  A sixth one that forgets reopens the hole, which is the
 * cost of adopt not being able to carry this itself.
 *
 * The `.form` loader is not among them and needs nothing: it binds before it
 * attaches, and a control it has just built carries no handlers anyway.
 */
bool bta_widget_adopt_refused(JSContext *ctx, JSValueConst parent_val,
                              BtaWidget *parent, BtaWidget *child)
{
    if (!parent || !child)
        return false;
    /* Already bound: its own two doors were asked when it had a form. */
    if (!JS_IsUndefined(child->form))
        return false;

    /* Into a drawing, nothing answers by name, so no pair can be made. */
    if (parent->designing || bta_widget_drawn(parent))
        return false;

    JSValueConst form = parent->is_form ? parent_val : parent->form;
    char        *bad  = pair_with_named(ctx, child, form, child->name);

    if (!bad)
        return false;

    JS_ThrowTypeError(ctx,
        "Add: this control has a handler of its own for '%s', and %s_%s on the "
        "form it is being added to would answer it too", bad,
        child->name, bad);
    g_free(bad);
    return true;
}

/*
 * Everything a verb that brings a control into a container asks **before GTK
 * holds it**, in the order where a refusal leaves nothing moved.
 *
 * - **Not into itself.** `a.Add(inner); inner.Add(a)` hung the process: GTK
 *   was handed a cycle and walked it forever. Refused when the child is the
 *   container or any container around it.
 * - **The handler pair** -- `bta_widget_adopt_refused`, above.
 * - **Out of where it was.** A control already in a container was attached a
 *   second time: `gtk_widget_set_parent` refused with a `Gtk-CRITICAL`, the
 *   control stayed where it was, and `bta_widget_adopt` still put it in the new
 *   container's children -- two parents holding one control. `Add` means
 *   *move*, as a VB or Delphi `Parent` does; the `Remove()` then `Add()` that
 *   used to be the only way still works and is the same thing in two steps.
 *   The caller's argument keeps the wrapper alive across the detach, which
 *   releases the old container's reference.
 *
 * The six verbs are `Container.Add`, `Notebook.Append` (the page and its tab),
 * `Notebook.SetAction`, `Notebook.SetTabLabel` and `Switcher.Append`; a seventh
 * that does not ask reopens all three holes.
 */
bool bta_widget_bring_in(JSContext *ctx, JSValueConst parent_val,
                         BtaWidget *parent, BtaWidget *child, bool move)
{
    if (!parent || !child)
        return true;

    GtkWidget *into = parent->slot ? parent->slot : parent->gtk;
    if (child->gtk == parent->gtk || child->gtk == into ||
        gtk_widget_is_ancestor(into, child->gtk)) {
        JS_ThrowTypeError(ctx, "Add: a control cannot be put inside itself, or "
                               "inside something it contains");
        return false;
    }

    if (bta_widget_adopt_refused(ctx, parent_val, parent, child))
        return false;

    /* `move` false is the question alone, for a verb that brings two controls
     * in and must not move the first when the second is refused. */
    if (move && gtk_widget_get_parent(child->gtk) && !bta_container_detach(ctx, child))
        return false;
    return true;
}

JSValue bta_emit_on(JSContext *ctx, JSValueConst form, const char *name,
                    const char *event, int argc, JSValueConst *argv)
{
    /* NULL: a menu item and an action are not widgets and have no note of
     * their own, so this road is the named one and only the named one. */
    return emit_on(ctx, NULL, form, name, event, argc, argv, NULL);
}

/*
 * The same emit, and whether the handler threw.
 *
 * Every other caller is right to ignore it: an event is a notification, the
 * throw has already been reported, and there is nobody to hand it to. An
 * **exporter** is the exception -- `Save` and `SavePdf` write a file out of a
 * frame, and a frame whose handler died halfway is a file of whatever had been
 * drawn by then, reported as a success. That was true here until this existed.
 */
/*
 * **What `Form.Bind` does with an event, before the program hears it.**
 *
 * The write-back used to be installed with `On`, and `On` replaces: a program
 * with an `On("LostFocus")` of its own either lost what the person typed or
 * never ran, by which of the two came last, and one with a `<name>_LostFocus`
 * on the form had its `Bind` refused. The runtime's own listener is not one of
 * the program's handlers, so it has a slot of its own and there is no pair.
 *
 * It answers nothing: the program's handler is the one an event that asks a
 * question reads. A record's setter is the program's code and may take the
 * control away, so **the caller holds the wrapper across this**.
 */
static void emit_bound(JSContext *ctx, BtaWidget *w, const char *event)
{
    JSValue fn = JS_GetPropertyStr(ctx, w->bound, event);

    if (JS_IsFunction(ctx, fn)) {
        BtaWidget *was   = current_form;
        BtaWidget *owner = emit_form_of(w);

        if (owner)
            current_form = owner;
        JSValue r = JS_Call(ctx, fn, JS_UNDEFINED, 0, NULL);
        current_form = was;

        if (JS_IsException(r))
            bta_dump_error(ctx);
        JS_FreeValue(ctx, r);
        bta_drain_jobs(JS_GetRuntime(ctx));
    }
    JS_FreeValue(ctx, fn);
}

/* A control's event: the binding's half when it has one, then the program's. */
static JSValue emit_widget(JSContext *ctx, BtaWidget *w, const char *event,
                           int argc, JSValueConst *argv, bool *threw)
{
    if (!JS_IsObject(w->bound))
        return emit_on(ctx, w, w->form, w->name, event, argc, argv, threw);

    JSValue self = JS_DupValue(ctx, w->self);

    emit_bound(ctx, w, event);
    JSValue r = emit_on(ctx, w, w->form, w->name, event, argc, argv, threw);
    JS_FreeValue(ctx, self);
    return r;
}

bool bta_emit_ok(BtaWidget *w, const char *event, int argc, JSValueConst *argv)
{
    if (!w)
        return true;

    /* **The context before the call.** A handler may drop the control it was
     * raised on -- a Video removing itself from its own `Error` handler is the
     * case that found this -- and then `w` is freed when the event returns;
     * reading `w->ctx` after it is a use-after-free. */
    JSContext *ctx = w->ctx;
    bool       threw = false;

    JS_FreeValue(ctx,
                 emit_widget(ctx, w, event, argc, argv, &threw));
    return !threw;
}

/*
 * An event that is **asked a question**, rather than told something.
 *
 * Almost every event here is a notification: the handler's answer is nothing
 * and its throw has already been reported, which is what `bta_emit` and
 * `bta_emit_ok` are for. `Paginate` is not one -- the runtime needs the number
 * back, and a handler that failed to work it out must stop the print rather
 * than let it go out short. So this hands back both: the value, owned by the
 * caller, and whether the handler threw.
 *
 * The exception has been reported and consumed by then, the same as every other
 * event; `threw` is what lets the caller raise one of its own to fail with,
 * which is the bargain `bta_emit_ok` already makes for an exporter.
 */
JSValue bta_emit_answer(BtaWidget *w, const char *event, int argc,
                        JSValueConst *argv, bool *threw)
{
    if (!w) {
        if (threw)
            *threw = false;
        return JS_UNDEFINED;
    }
    /* The same copy as `bta_emit_ok`: the handler may free `w`. */
    JSContext *ctx = w->ctx;

    return emit_widget(ctx, w, event, argc, argv, threw);
}

/*
 * **Is there a handler for this event at all?**
 *
 * Asked by the one caller that has a *second* event to fall back on: a page
 * being drawn onto paper raises `DrawPage`, and a control whose form never
 * declared one raises `Draw` instead -- the screen's handler, which is the
 * right answer for a drawing that is one page. Every other event is a
 * notification and a form that ignores it is simply a form that ignores it,
 * which is why this is not a general question.
 */
bool bta_has_handler(BtaWidget *w, const char *event)
{
    if (!w)
        return false;

    /* The control's own first, exactly as the dispatch reads it -- or a
     * `DrawPage` installed with `On` would fall back to `Draw`. */
    if (JS_IsObject(w->handlers)) {
        JSValue own = JS_GetPropertyStr(w->ctx, w->handlers, event);
        bool    had = JS_IsFunction(w->ctx, own);

        JS_FreeValue(w->ctx, own);
        if (had)
            return true;
    }

    if (!w->name || JS_IsUndefined(w->form) || bta_widget_drawn(w))
        return false;

    char   *key = g_strdup_printf("%s_%s", w->name, event);
    JSValue fn  = JS_GetPropertyStr(w->ctx, w->form, key);
    bool    has = JS_IsFunction(w->ctx, fn);

    g_free(key);
    JS_FreeValue(w->ctx, fn);
    return has;
}

void bta_emit(BtaWidget *w, const char *event, int argc, JSValueConst *argv)
{
    if (!w)
        return;

    /* Read the context first: `bta_emit_answer` can free the control. */
    JSContext *ctx = w->ctx;
    JSValue    r   = bta_emit_answer(w, event, argc, argv, NULL);

    JS_FreeValue(ctx, r);
}

/* ------------------------------------------------- base Widget properties */

static JSValue w_get_name(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return w->name ? JS_NewString(ctx, w->name) : JS_NewString(ctx, "");
}

static JSValue w_set_name(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *s = bta_to_text(ctx, val, "Name");
    if (!s)
        return JS_EXCEPTION;

    /*
     * The second of the three doors into the pair `On` refuses: a control
     * carrying handlers of its own, renamed onto a name its form already answers
     * for.  Asked of every event it holds, against the name it is about to take,
     * and before anything is written -- a refused rename leaves the name it had.
     *
     * **This is not a total check and cannot be.**  A form is an ordinary object
     * and nothing can watch `this.Btn_Click = fn` being assigned onto it after
     * the fact, so what is refused is the pair the *runtime* is handed.
     */
    char *bad = bta_widget_drawn(w) ? NULL : pair_with_named(ctx, w, w->form, s);

    if (bad) {
        JSValue e = JS_ThrowTypeError(ctx,
            "Name: this control has a handler of its own for '%s', and "
            "%s_%s on its form would answer it too", bad, s, bad);

        g_free(bad);
        JS_FreeCString(ctx, s);
        return e;
    }

    g_free(w->name);
    w->name = g_strdup(s);
    JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}

/* X/Y/Width/Height share one accessor pair, selected by magic. */
enum { GEOM_X, GEOM_Y, GEOM_W, GEOM_H, GEOM_MIN_W, GEOM_MIN_H };

static JSValue w_get_geom(JSContext *ctx, JSValueConst this_val, int magic)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    switch (magic) {
    case GEOM_X:     return JS_NewInt32(ctx, w->x);
    case GEOM_Y:     return JS_NewInt32(ctx, w->y);
    case GEOM_MIN_W: return JS_NewInt32(ctx, w->min_w);
    case GEOM_MIN_H: return JS_NewInt32(ctx, w->min_h);
    case GEOM_W: return JS_NewInt32(ctx, w->w > 0 ? w->w : gtk_widget_get_width(w->gtk));
    default:     return JS_NewInt32(ctx, w->h > 0 ? w->h : gtk_widget_get_height(w->gtk));
    }
}

/*
 * **A geometry has a range, and it is the display's.** `bta_to_int` takes any
 * `int32`, which was two failures a long way from the assignment: a `Width` of
 * two billion grew the window past what X can hold and the process died of
 * `BadAlloc`; an `X` near `INT32_MAX` with `HAlign: "End"` overflowed the
 * surface's `offset + size` arithmetic -- undefined in C, measured as a
 * `Bounds().X` of `-2147483648`. 32767 is what X11 and every GDK backend
 * hold as a coordinate; a size is not negative (bar -1, *not asked*), a
 * coordinate may be (a control drawn partly off its surface is ordinary).
 */
#define BTA_GEOM_MAX 32767

static bool geom_in_range(JSContext *ctx, const char *name, int32_t n, bool size)
{
    /* -1 is a size nobody asked for -- what a control starts with, and what
     * `Resize(w)` carries over for the height it was not given. */
    int32_t lo = size ? -1 : -BTA_GEOM_MAX;

    if (n < lo || n > BTA_GEOM_MAX) {
        JS_ThrowRangeError(ctx, "%s: %d is outside %d..%d", name, n, lo, BTA_GEOM_MAX);
        return false;
    }
    return true;
}

static JSValue w_set_geom(JSContext *ctx, JSValueConst this_val,
                          JSValueConst val, int magic)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    /* In the order the enum above declares them, so the message names the
     * property the caller wrote. */
    static const char *const NAMES[] = { "X", "Y", "Width", "Height",
                                         "MinWidth", "MinHeight" };
    int32_t n;
    if (!bta_to_int(ctx, val,
                    magic >= 0 && magic < (int)G_N_ELEMENTS(NAMES) ? NAMES[magic]
                                                                   : "geometry",
                    &n))
        return JS_EXCEPTION;
    if (!geom_in_range(ctx, magic >= 0 && magic < (int)G_N_ELEMENTS(NAMES)
                                ? NAMES[magic] : "geometry",
                       n, magic != GEOM_X && magic != GEOM_Y))
        return JS_EXCEPTION;

    switch (magic) {
    case GEOM_X:     w->x = n;     break;
    case GEOM_Y:     w->y = n;     break;
    case GEOM_W:     w->w = n;     break;
    case GEOM_MIN_W: w->min_w = n; break;
    case GEOM_MIN_H: w->min_h = n; break;
    default:         w->h = n;     break;
    }
    bta_widget_relayout(w);
    return JS_UNDEFINED;
}

/*
 * `Width` and `Height` as a class of its own answers them.
 *
 * The storing, the range and the relayout are the base accessors' -- one
 * spelling of *what a size request means here*. A class whose own accessor
 * means something else (a `Separator`'s room) delegates through these instead
 * of keeping a second copy of the rules. See the Separator in bta_controls.c.
 */
JSValue bta_widget_get_geom(JSContext *ctx, JSValueConst this_val, bool height)
{
    return w_get_geom(ctx, this_val, height ? GEOM_H : GEOM_W);
}

JSValue bta_widget_set_geom(JSContext *ctx, JSValueConst this_val,
                            JSValueConst val, bool height)
{
    return w_set_geom(ctx, this_val, val, height ? GEOM_H : GEOM_W);
}

enum { FLAG_VISIBLE, FLAG_ENABLED, FLAG_FOCUSABLE };

/*
 * **A control's focusable state is not always the outside widget's**, which is
 * the same *contains* rather than *is* that `Focused` reports.  A `TextBox`'s
 * focus sits on the `GtkText` inside its entry and an editor's on the view
 * inside its scroller, and in GTK4 the outside of either is not focusable at
 * all -- so the getter reading `gtk` alone answered **false** for the
 * commonest control in the set, while `w_set_flag` reached `inner` and the
 * editable's delegate and the behaviour was right.  A property that reads back
 * wrong and works is found by whoever asks it a question: the designer's
 * tab-order dialog asked *which children can Tab reach*.
 *
 * True if any of the three is focusable, which is the question Tab asks.
 */
static bool widget_focusable(BtaWidget *w)
{
    if (gtk_widget_get_focusable(w->gtk))
        return true;
    if (w->inner && w->inner != w->gtk && gtk_widget_get_focusable(w->inner))
        return true;
    if (GTK_IS_EDITABLE(w->gtk)) {
        GtkEditable *d = gtk_editable_get_delegate(GTK_EDITABLE(w->gtk));
        if (d && gtk_widget_get_focusable(GTK_WIDGET(d)))
            return true;
    }
    return false;
}

static JSValue w_get_flag(JSContext *ctx, JSValueConst this_val, int magic)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    switch (magic) {
    case FLAG_VISIBLE:   return JS_NewBool(ctx, gtk_widget_get_visible(w->gtk));
    case FLAG_ENABLED:   return JS_NewBool(ctx, gtk_widget_get_sensitive(w->gtk));
    default:             return JS_NewBool(ctx, widget_focusable(w));
    }
}

/*
 * `Action` -- the command this control points at, or `""`.
 *
 * Binding is GTK's own: a `GtkActionable` control given an action name follows
 * that action's enabled state without anything of ours propagating it, which is
 * the whole reason this is one property and not a subscription. What the runtime
 * adds is the two refusals -- a name that is not a command of this form, and a
 * control that cannot be actionable at all -- because both are mistakes that
 * would otherwise turn into a control that quietly does nothing when pressed.
 *
 * `Text` and `Icon` come from the action **only when the control declared
 * neither**, so a toolbar button stays icon-only while the menu shows the
 * label, and so a form written before this existed binds without being
 * relaid-out.
 */
static JSValue w_get_action(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    /* The name and not the path: `form.` is how GTK spells it and not something
     * a program said. */
    const char *dot = w->action ? strchr(w->action, '.') : NULL;
    return JS_NewString(ctx, dot ? dot + 1 : (w->action ? w->action : ""));
}

static JSValue w_set_action(JSContext *ctx, JSValueConst this_val,
                            JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *name = JS_ToCString(ctx, val);
    if (!name)
        return JS_EXCEPTION;

    if (!GTK_IS_ACTIONABLE(w->gtk)) {
        JSValue e = JS_ThrowTypeError(ctx, "%s cannot point at a command: only "
                                           "a control that is pressed can",
                                      w->name ? w->name : "this control");
        JS_FreeCString(ctx, name);
        return e;
    }

    /* "" unbinds, which is what a designer clearing the row means. */
    if (!*name) {
        gtk_actionable_set_action_name(GTK_ACTIONABLE(w->gtk), NULL);
        g_free(w->action);
        w->action = NULL;
        JS_FreeCString(ctx, name);
        return JS_UNDEFINED;
    }

    BtaWidget *form = bta_widget_of(w->form);

    if (!bta_action_exists(form, name)) {
        JSValue e = JS_ThrowRangeError(ctx, "'%s' is not one of this form's "
                                            "actions -- a control bound to a "
                                            "command that is not there does "
                                            "nothing when it is pressed", name);
        JS_FreeCString(ctx, name);
        return e;
    }

    g_free(w->action);
    w->action = g_strdup_printf("%s.%s", BTA_ACTION_GROUP, name);
    gtk_actionable_set_action_name(GTK_ACTIONABLE(w->gtk), w->action);

    bta_action_dress(ctx, form, name, this_val);
    JS_FreeCString(ctx, name);
    return JS_UNDEFINED;
}

static JSValue w_set_flag(JSContext *ctx, JSValueConst this_val,
                          JSValueConst val, int magic)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int b = JS_ToBool(ctx, val);
    if (b < 0)
        return JS_EXCEPTION;

    switch (magic) {
    case FLAG_VISIBLE: gtk_widget_set_visible(w->gtk, b);   break;
    case FLAG_ENABLED:
        /*
         * **Refused when a command governs it.** The bug an `Action` exists to
         * prevent is two places computing whether one command is available, and
         * this is where that would be written: a bound control that still took
         * an `Enabled` would let the divergence back in, silently. Reading still
         * works and answers what the action says.
         */
        if (w->action) {
            /* Named the way the program spells it: `form.` is GTK's and not
             * something anybody wrote. */
            const char *dot = strchr(w->action, '.');

            return JS_ThrowTypeError(ctx, "%s takes its Enabled from the "
                                          "command %s; set it there",
                                     w->name ? w->name : "this control",
                                     dot ? dot + 1 : w->action);
        }
        gtk_widget_set_sensitive(w->gtk, b);
        break;
    default:
        /*
         * **The focus of a control is not always on the widget the parent lays
         * out**, which is the same fact `Focused` reports by asking *contains*
         * rather than `has_focus`: a TextBox's focus sits on the `GtkText` inside
         * its entry and an editor's on the view inside its scroller. So
         * setting this on `gtk` alone did nothing at all on either --
         * `gtk_widget_child_focus` walked straight past the unfocusable outside
         * and into the focusable inside, and `Focusable = false` on the commonest
         * control in the widget set was a property that read back correctly and
         * meant nothing. Found by a tab-order test expecting Tab to skip a
         * TextBox.
         */
        gtk_widget_set_focusable(w->gtk, b);
        if (w->inner && w->inner != w->gtk)
            gtk_widget_set_focusable(w->inner, b);
        /* An entry keeps its text widget as an internal child rather than as
         * ours, and `GtkEditable` is how GTK hands it over. */
        if (GTK_IS_EDITABLE(w->gtk)) {
            GtkEditable *d = gtk_editable_get_delegate(GTK_EDITABLE(w->gtk));
            if (d)
                gtk_widget_set_focusable(GTK_WIDGET(d), b);
        }
        break;
    }
    return JS_UNDEFINED;
}

/*
 * Expand decides who absorbs the slack when an elastic container is resized.
 * It is meaningless on a fixed surface, where there are no cells to share out
 * -- that is what HAlign/VAlign below are for. Each kind of container has the
 * one that means something in it.
 */
enum { EXPAND_BOTH, EXPAND_H, EXPAND_V };

static JSValue w_get_expand(JSContext *ctx, JSValueConst this_val, int magic)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    bool h = gtk_widget_get_hexpand(w->gtk);
    bool v = gtk_widget_get_vexpand(w->gtk);
    return JS_NewBool(ctx, magic == EXPAND_H ? h : (magic == EXPAND_V ? v : (h && v)));
}

static JSValue w_set_expand(JSContext *ctx, JSValueConst this_val,
                            JSValueConst val, int magic)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int b = JS_ToBool(ctx, val);
    if (b < 0)
        return JS_EXCEPTION;

    if (magic != EXPAND_V)
        gtk_widget_set_hexpand(w->gtk, b);
    if (magic != EXPAND_H)
        gtk_widget_set_vexpand(w->gtk, b);
    return JS_UNDEFINED;
}

/*
 * HAlign/VAlign: where a control sits, and what it does with the room it did
 * not ask for.
 *
 * On a drawing surface that is the anchor rule -- what happens to the control
 * when the surface is resized. In a box it is where the child sits in its cell,
 * which is what GTK's own halign/valign say. The four values are GTK's for
 * exactly that reason: one vocabulary for elastic containers and RAD ones
 * instead of two, and the same four cases WinForms writes as a combination of
 * Anchor edges -- kept as a single value on purpose, since a property with one
 * value out of a list is already a drop-down in the designer's grid and a flag
 * set would not be.
 *
 * `Auto` is the default and the fifth word, because the two containers disagree
 * about what "nothing was asked for" means: a drawn control stays where it was
 * drawn, and a child of a box fills its cell. Naming the disagreement is what
 * lets the other four mean the same thing in both -- and what keeps every form
 * that predates this from moving or from serialising an answer it never gave.
 */
static const char *const ALIGN_NAMES[] = { "Auto", "Start", "End", "Center", "Fill" };

/* GTK's word for ours, for a child of anything that is not a drawing surface. */
static GtkAlign align_gtk(BtaAlign a)
{
    switch (a) {
    case BTA_ALIGN_START:  return GTK_ALIGN_START;
    case BTA_ALIGN_END:    return GTK_ALIGN_END;
    case BTA_ALIGN_CENTER: return GTK_ALIGN_CENTER;
    case BTA_ALIGN_FILL:   return GTK_ALIGN_FILL;
    case BTA_ALIGN_AUTO:   break;
    }
    /* What a box does with a child that never said: give it the whole cell. */
    return GTK_ALIGN_FILL;
}

/*
 * Hands the alignment to GTK -- but only where GTK is the one placing the
 * child.
 *
 * A `BtaFixed` allocates an exact rectangle it worked out itself, and GTK would
 * then align the widget *inside* that rectangle: a control drawn 200 wide with
 * HAlign Start would come back its natural width, which is neither what the
 * .form says nor what the anchor means. So a child of a surface is left FILL and
 * the surface goes on doing the arithmetic; everywhere else -- a box, a split, a
 * page -- the four words are handed straight to GTK, which is what makes them
 * mean anything there at all.
 */
static void widget_apply_align(BtaWidget *w)
{
    if (!w || !w->gtk || w->is_form)
        return;

    GtkWidget *parent = gtk_widget_get_parent(w->gtk);
    /* Asked of the arrangement and not of the widget's type: a Panel arranged
     * Horizontal is the same BtaFixed it was, and reading the type here would
     * force FILL on every child of every box -- which is to say, take HAlign and
     * VAlign away from the containers where they are the only way to place a
     * control at all. */
    bool       drawn  = parent && bta_surface_is_fixed(parent);

    gtk_widget_set_halign(w->gtk, drawn ? GTK_ALIGN_FILL : align_gtk(w->halign));
    gtk_widget_set_valign(w->gtk, drawn ? GTK_ALIGN_FILL : align_gtk(w->valign));

    /*
     * ...except for a `Separator`, whose axis *across* the rule is not the
     * container's to fill: the size there means room, and a box fills a child
     * across itself -- a horizontal rule in a horizontal bar came out the bar's
     * whole height, a band of border colour. Centered, the box gives it what it
     * asks for: one pixel when nothing is declared, the room when it is. Asked
     * here because this is where the two axes are decided, and every road that
     * changes them -- a `.form` property, `Add`, a move, a re-arrangement --
     * ends here. On a surface GTK's must stay `Fill` (above), and the room is
     * what insets the rule there.
     */
    if (!drawn && GTK_IS_SEPARATOR(w->gtk)) {
        if (gtk_orientable_get_orientation(GTK_ORIENTABLE(w->gtk))
                == GTK_ORIENTATION_VERTICAL)
            gtk_widget_set_halign(w->gtk, GTK_ALIGN_CENTER);
        else
            gtk_widget_set_valign(w->gtk, GTK_ALIGN_CENTER);
    }

    /*
     * ...and the **parent** has to lay out again, because the parent's layout is
     * what carries an alignment out -- ours reads it off the child's `BtaWidget`
     * and a `GtkOverlay` reads GTK's own. `gtk_widget_set_halign` queues an
     * allocate on the *child*, which only re-allocates it into the rectangle it
     * already had, so the new alignment is stored and never applied.
     *
     * Measured, on a layer of an overlay: told `Center` in the `.form` and then
     * `Start` from code, it stayed at (185, 91) until something else made the
     * overlay lay out -- hiding it and showing it again, which is how it was
     * found, moved it to (0, 0). Anything a person changes in the property grid
     * is exactly this sequence.
     */
    if (parent)
        gtk_widget_queue_allocate(parent);
}

/* ------------------------------------------------------------------ Shortcut
 *
 * The keys that press this control, declared where the control is.
 *
 *     { "type": "Button", "name": "Btn7",
 *       "properties": { "Text": "7", "Shortcut": ["7", "KP_7"] } }
 *
 * A menu item has had `shortcut` since menus existed, and this is the same word
 * one widget further out -- because the question is the same one: **which key
 * means this command**.  Without it, a window whose buttons are also keys has to
 * carry a table of key names and a `KeyPress` that dispatches it, which is the
 * command written twice in two vocabularies.  The calculator example was thirty
 * lines of exactly that.
 *
 * A list because one accelerator is routinely not enough: a keypad `7` and a
 * row `7` are two keys meaning one thing, and desktops grab bare function keys
 * out from under an application.  Same reason a menu item takes a list.
 *
 * **It activates the control**, which is what each kind already means by being
 * pressed: a `Button` clicks, a `CheckButton` and a `ToggleButton` toggle, a
 * `TextBox` reports its `Activate`.  A control with nothing to activate -- a
 * `Label` -- accepts the property and does nothing with it, the same way
 * `Focusable` does.
 *
 * The action is GTK's own `activate`, deliberately, and not a callback of ours:
 * a callback would be a pointer to this wrapper held by a controller that
 * outlives it, which is the second crash class in architecture.md.  Activating
 * goes through the widget's existing "clicked" handler, which the finaliser's
 * sweep already disconnects.
 */
static void widget_clear_shortcuts(BtaWidget *w)
{
    if (w->shortcut_ctl) {
        gtk_widget_remove_controller(w->gtk, w->shortcut_ctl);
        w->shortcut_ctl = NULL;
    }
    g_clear_pointer(&w->shortcuts, g_strfreev);
}

static JSValue w_get_shortcut(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    guint n = w->shortcuts ? g_strv_length(w->shortcuts) : 0;

    /* What was written comes back in the shape it was written in, so a `.form`
     * round-trips: `""` for none, one accelerator as text, several as a list. */
    if (n == 0)
        return JS_NewString(ctx, "");
    if (n == 1)
        return JS_NewString(ctx, w->shortcuts[0]);

    JSValue out = JS_NewArray(ctx);
    for (guint i = 0; i < n; i++)
        JS_SetPropertyUint32(ctx, out, i, JS_NewString(ctx, w->shortcuts[i]));
    return out;
}

bool bta_accels_read(JSContext *ctx, JSValueConst val, const char *who,
                     GPtrArray *want, GPtrArray *keys)
{
    if (JS_IsString(val)) {
        const char *s = JS_ToCString(ctx, val);
        if (s && *s)
            g_ptr_array_add(want, g_strdup(s));
        JS_FreeCString(ctx, s);
    } else if (JS_IsArray(val)) {
        JSValue  lenv = JS_GetPropertyStr(ctx, val, "length");
        uint32_t n    = 0;
        JS_ToUint32(ctx, &n, lenv);
        JS_FreeValue(ctx, lenv);

        for (uint32_t i = 0; i < n; i++) {
            JSValue     e = JS_GetPropertyUint32(ctx, val, i);
            const char *s = JS_ToCString(ctx, e);

            JS_FreeValue(ctx, e);
            if (!s)
                return false;
            if (*s)
                g_ptr_array_add(want, g_strdup(s));
            JS_FreeCString(ctx, s);
        }
    } else if (!JS_IsNull(val) && !JS_IsUndefined(val)) {
        JS_ThrowTypeError(ctx, "%s takes an accelerator or a list of them", who);
        return false;
    }

    for (guint i = 0; i < want->len; i++) {
        guint           keyval = 0;
        GdkModifierType mods   = 0;

        if (!gtk_accelerator_parse(want->pdata[i], &keyval, &mods) || keyval == 0) {
            JS_ThrowRangeError(ctx,
                "%s: '%s' is not an accelerator -- \"7\", \"KP_7\" and "
                "\"<Control>s\" are", who, (char *)want->pdata[i]);
            return false;
        }
        g_ptr_array_add(keys, GUINT_TO_POINTER(keyval));
        g_ptr_array_add(keys, GUINT_TO_POINTER((guint)mods));
    }
    return true;
}

static JSValue w_set_shortcut(JSContext *ctx, JSValueConst this_val,
                              JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    /* Parsed before anything is torn down, so a bad one leaves the control with
     * the keys it had rather than with none -- the same bargain every setter
     * here makes about refusing before acting. */
    GPtrArray *want = g_ptr_array_new_with_free_func(g_free);
    GPtrArray *keys = g_ptr_array_new();

    if (!bta_accels_read(ctx, val, "Shortcut", want, keys)) {
        g_ptr_array_unref(keys);
        g_ptr_array_unref(want);
        return JS_EXCEPTION;
    }

    widget_clear_shortcuts(w);

    if (want->len > 0) {
        /*
         * Global scope, which is what makes a key work while the focus is
         * somewhere else entirely: GTK hands a global shortcut to the root and
         * the root offers it to every controller under it.  A local one would
         * only fire while this very widget had the focus, which for a button
         * nobody focuses is never.
         */
        GtkShortcutController *c =
            GTK_SHORTCUT_CONTROLLER(gtk_shortcut_controller_new());

        gtk_shortcut_controller_set_scope(c, GTK_SHORTCUT_SCOPE_GLOBAL);
        for (guint i = 0; i < keys->len; i += 2) {
            gtk_shortcut_controller_add_shortcut(c, gtk_shortcut_new(
                gtk_keyval_trigger_new(GPOINTER_TO_UINT(keys->pdata[i]),
                                       GPOINTER_TO_UINT(keys->pdata[i + 1])),
                g_object_ref(gtk_activate_action_get())));
        }
        w->shortcut_ctl = GTK_EVENT_CONTROLLER(c);
        gtk_widget_add_controller(w->gtk, w->shortcut_ctl);

        g_ptr_array_add(want, NULL);
        w->shortcuts = (char **)g_ptr_array_free(want, FALSE);
        want = NULL;
    }
    g_ptr_array_unref(keys);
    if (want)
        g_ptr_array_unref(want);
    return JS_UNDEFINED;
}

enum { ALIGN_H, ALIGN_V };

static JSValue w_get_align(JSContext *ctx, JSValueConst this_val, int magic)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewString(ctx, ALIGN_NAMES[magic == ALIGN_H ? w->halign : w->valign]);
}

static JSValue w_set_align(JSContext *ctx, JSValueConst this_val,
                           JSValueConst val, int magic)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *s = JS_ToCString(ctx, val);
    if (!s)
        return JS_EXCEPTION;

    BtaAlign chosen = BTA_ALIGN_AUTO;
    bool     found  = false;
    for (unsigned i = 0; i < G_N_ELEMENTS(ALIGN_NAMES) && !found; i++)
        if (!g_ascii_strcasecmp(s, ALIGN_NAMES[i])) {
            chosen = (BtaAlign)i;
            found  = true;
        }

    if (!found) {
        JSValue e = JS_ThrowRangeError(ctx,
            "%s must be Auto, Start, End, Center or Fill, not '%s'",
            magic == ALIGN_H ? "HAlign" : "VAlign", s);
        JS_FreeCString(ctx, s);
        return e;
    }
    JS_FreeCString(ctx, s);

    if (magic == ALIGN_H)
        w->halign = chosen;
    else
        w->valign = chosen;

    bta_widget_relayout(w);
    return JS_UNDEFINED;
}

/*
 * Which way this control reads: `LeftToRight`, `RightToLeft`, or `""` to
 * inherit the parent's.  GTK carries it down to every child, which is what
 * makes a box mirror its order and a label put `Start` on the right; the
 * `Fixed` surface reads it too, because its coordinates are ours and do not
 * mirror by themselves.
 *
 * The stored value is ours and not `gtk_widget_get_direction`'s: that answers
 * the inherited direction, and a form would then write down `LeftToRight` just
 * because its parent -- the desktop -- was that way.
 */
static void direction_apply(GtkWidget *widget, GtkTextDirection inherited)
{
    BtaWidget *bw = g_object_get_data(G_OBJECT(widget), BTA_WIDGET_QUARK);
    GtkTextDirection dir = inherited;

    /* A child that said its own direction keeps it; everything else follows
     * the one being set.  An explicit direction on every internal widget is
     * also what makes a GtkBox re-pack: it mirrors when it hears
     * `direction-changed`, and a child added under a silent parent never
     * hears one. */
    if (bw && bw->direction == 1)
        dir = GTK_TEXT_DIR_LTR;
    else if (bw && bw->direction == 2)
        dir = GTK_TEXT_DIR_RTL;

    gtk_widget_set_direction(widget, dir);
    for (GtkWidget *c = gtk_widget_get_first_child(widget); c;
         c = gtk_widget_get_next_sibling(c))
        direction_apply(c, dir);
}

static JSValue w_get_direction(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    switch (w->direction) {
    case 1:  return JS_NewString(ctx, "LeftToRight");
    case 2:  return JS_NewString(ctx, "RightToLeft");
    default: return JS_NewString(ctx, "");
    }
}

static JSValue w_set_direction(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *s = JS_ToCString(ctx, val);
    if (!s)
        return JS_EXCEPTION;

    GtkTextDirection dir;
    int             stored;

    if (!*s || !g_ascii_strcasecmp(s, "Auto")) {
        dir    = GTK_TEXT_DIR_NONE;
        stored = 0;
    } else if (!g_ascii_strcasecmp(s, "LeftToRight")) {
        dir    = GTK_TEXT_DIR_LTR;
        stored = 1;
    } else if (!g_ascii_strcasecmp(s, "RightToLeft")) {
        dir    = GTK_TEXT_DIR_RTL;
        stored = 2;
    } else {
        JSValue e = JS_ThrowRangeError(ctx,
            "Direction must be LeftToRight, RightToLeft or '', not '%s'", s);
        JS_FreeCString(ctx, s);
        return e;
    }
    JS_FreeCString(ctx, s);

    w->direction = stored;
    direction_apply(w->gtk, dir);
    bta_widget_relayout(w);
    return JS_UNDEFINED;
}

/*
 * Menu: this widget's context menu, declared exactly as a form's menu bar is.
 *
 *   Canvas.Menu = [{ name: "MnuDel", text: "Delete" },
 *                  { separator: true },
 *                  { name: "MnuTop", text: "Bring to front" }];
 *
 * The items are exposed on the form by name and dispatch as MnuDel_Click(),
 * so a handler cannot tell whether it was chosen from a bar or from a right
 * click -- and a `.form` can declare one as an ordinary property, because the
 * loader applies properties as plain assignments.
 *
 * The spec is kept as written: a GMenu cannot be walked back into one, and
 * without it the serialiser would drop a menu it could not reconstruct. That
 * is the same reason a form keeps __menus.
 */
static JSValue w_get_menu(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_DupValue(ctx, w->menu);
}

static JSValue w_set_menu(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    if (!JS_IsArray(val) && !JS_IsNull(val) && !JS_IsUndefined(val))
        return JS_ThrowTypeError(ctx, "Menu takes an array of items, or null");

    /* The items name handlers on the form, so a widget with no form yet has
     * nowhere to dispatch to -- which is the .form loader's order of business,
     * not an error: it binds the control and then applies the properties.
     * Built in code, the order is the program's, and it is told which one. */
    if (JS_IsArray(val) && !JS_IsObject(w->form))
        return JS_ThrowTypeError(ctx,
            "Menu names handlers on the form: add %s to a form before "
            "assigning it", w->name ? w->name : "the control");

    if (bta_menu_popup_build(ctx, w->form, w, val) < 0)
        return JS_EXCEPTION;

    JS_FreeValue(ctx, w->menu);
    w->menu = JS_IsArray(val) ? JS_DupValue(ctx, val) : JS_UNDEFINED;
    return JS_UNDEFINED;
}

/* Defined with the mouse handlers, which is the other caller. */
static gboolean popup_nearest(BtaWidget *w, double x, double y);

static JSValue w_popup_menu(JSContext *ctx, JSValueConst this_val,
                            int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    double x = 0, y = 0;
    if (argc > 0 && !bta_to_number(ctx, argv[0], "PopupMenu", &x))
        return JS_EXCEPTION;
    if (argc > 1 && !bta_to_number(ctx, argv[1], "PopupMenu", &y))
        return JS_EXCEPTION;

    /* The same walk a right click does, so "open the menu for this point"
     * means one thing however it was asked for. */
    popup_nearest(w, x, y);
    return JS_UNDEFINED;
}

/*
 * Which widget a margin goes on -- and on a **form** it is the surface and not
 * the window.
 *
 * A margin on a toplevel insets the window's *content* inside its own surface,
 * and the window's background is painted on the content: what is left is a band
 * of the window that nothing draws at all. On a compositor that band is
 * **transparent** -- the desktop shows through the right and bottom edges of the
 * window -- and it looked, reasonably enough, like a bug in whatever the form
 * happened to contain. Two examples here declared `Margin: 8` on the form and
 * both showed it; measured, a 300x200 window came out with its content 284x184
 * and sixteen pixels of nothing.
 *
 * `Margin` on a form now means *inset what is inside it*, which is what anybody
 * writing it meant, and the window paints its whole self. It lands on the
 * surface, so a menu bar -- which is a sibling of the surface and not inside it
 * -- keeps spanning the window, which is also right.
 */
static GtkWidget *margin_target(BtaWidget *w)
{
    return w->is_form && w->slot ? w->slot : w->gtk;
}

static JSValue w_get_margin(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewInt32(ctx, gtk_widget_get_margin_start(margin_target(w)));
}

static JSValue w_set_margin(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int32_t n;
    if (!bta_to_int(ctx, val, "Margin", &n))
        return JS_EXCEPTION;

    GtkWidget *on = margin_target(w);

    gtk_widget_set_margin_start(on, n);
    gtk_widget_set_margin_end(on, n);
    gtk_widget_set_margin_top(on, n);
    gtk_widget_set_margin_bottom(on, n);
    return JS_UNDEFINED;
}

/* ------------------------------------------------------- Style, and colours
 *
 * How an application is dressed, in the order the cascade reads it:
 *
 *   the desktop's theme                    what a control looks like by default
 *   <project>/app.css      APPLICATION     the application's own classes
 *   Background/Font/...    APPLICATION+1   this one control, this once
 *
 * `Style` names classes from the middle layer -- the application's, or one of
 * the theme's own (`suggested-action`, `title-1`, `dim-label`) -- and is the
 * normal way to say what a control should look like: written once in the
 * stylesheet, worn by every control that needs it.  The three properties below
 * dress one control by hand, and sit above the sheet so that they still win
 * where they are used; they are meant for what a class cannot say, which is a
 * colour computed while the program runs.  The designer's own selection bars
 * are exactly that case.
 */

/*
 * A class name, as CSS spells one: letters, digits, '-' and '_', not starting
 * with a digit.  Anything else is refused rather than kept -- unlike a font
 * family or an icon name, nothing downstream could ever resolve it, so a typo
 * is only ever a typo, and one that shows up as "the style did nothing".
 */
static bool style_name_ok(const char *s)
{
    if (!*s || g_ascii_isdigit(*s))
        return false;
    for (const char *p = s; *p; p++)
        if (!g_ascii_isalnum(*p) && *p != '-' && *p != '_')
            return false;
    return true;
}

/* The names in a Style string, empties dropped.  Commas are accepted beside
 * spaces because both readings are natural and neither can mean anything else. */
static char **style_split(const char *s)
{
    char **all = g_strsplit_set(s, " \t\r\n,", -1);
    char **out = g_new0(char *, g_strv_length(all) + 1);
    int    n   = 0;

    for (char **p = all; *p; p++)
        if (**p)
            out[n++] = g_strdup(*p);
    g_strfreev(all);
    return out;
}

static JSValue w_get_style(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewString(ctx, w->style ? w->style : "");
}

static JSValue w_set_style(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *s = bta_to_text(ctx, val, "Style");
    if (!s)
        return JS_EXCEPTION;

    char **names = style_split(s);
    JS_FreeCString(ctx, s);

    /* Checked before anything is touched: half an assignment would leave the
     * control wearing the classes up to the bad one and reporting all of them. */
    for (char **p = names; *p; p++) {
        if (!style_name_ok(*p)) {
            JSValue e = JS_ThrowRangeError(ctx, "'%s' is not a style class name", *p);
            g_strfreev(names);
            return e;
        }
    }

    /* Only what Style put there comes off: a control's own classes are GTK's
     * (a Button is `button`), and the per-widget colour class is ours. */
    if (w->style) {
        char **had = style_split(w->style);
        for (char **p = had; *p; p++)
            gtk_widget_remove_css_class(w->gtk, *p);
        g_strfreev(had);
        g_clear_pointer(&w->style, g_free);
    }

    for (char **p = names; *p; p++)
        gtk_widget_add_css_class(w->gtk, *p);

    if (*names)
        w->style = g_strjoinv(" ", names);
    g_strfreev(names);
    return JS_UNDEFINED;
}

/*
 * Background, Foreground and the other appearance properties go through a CSS
 * class unique to the widget (`bta-s<n>`) and **a style provider of the
 * widget's own** holding the one rule for it. Colours are parsed and
 * re-serialised rather than pasted in, so a value can never escape into the
 * rule as extra rules.
 *
 * **It used to be one stylesheet for the whole display**, every styled
 * widget's rule in one string, reloaded whole at each change -- and that was
 * the slowest thing in the IDE. Loading a sheet is O(rules) and restyles every
 * widget on the display; a rule only left it when the JavaScript collector
 * finalised its widget, and a closed form waits for the cycle collector,
 * which in a big heap seldom runs. Measured on 2026-12-01 (Debug build,
 * `tests/ide`'s `exampleforms`, 67 example forms opened in the designer):
 * the sheet grew from 9 rules to 2896 and never shrank, was reloaded 5816
 * times, and those reloads were 78 s of the phase's 92 -- 355 s in a whole
 * run, where the phases before had left more behind. A hold around
 * `bta_form_build` had already taken the quadratic out of one form's load
 * (2.4 s for two hundred styled controls); it could not take it out of a
 * session.
 *
 * A provider per widget is O(1) per change, restyles only that widget, and
 * goes when the widget goes. **Its API is deprecated since GTK 4.10** with
 * "use style classes instead", which is what a class *name* is; a *value* the
 * program chose at run time has no other per-widget road, the same position
 * as `GtkEntryCompletion`. The selector stays the class, not `*`: a widget's
 * internal CSS nodes ask their parent for a provider, so `*` would paint a
 * Scale's slider and trough with the Scale's background.
 *
 * Synchronous, like the sheet was, and for the same reason: the style is read
 * back -- a `DrawingArea` takes its ink from its control's style context and
 * `Save()` draws in the same turn, so a deferred load answers with the
 * theme's colour.
 */
static guint style_serial;

/*
 * The CSS this widget's own appearance comes to.
 *
 * Split out of `bta_widget_style_apply` so it can be *asked for* as well as
 * applied: the IDE's class editor sets these same properties on a control and
 * writes what comes back into the project's `app.css`, which means the units,
 * the colour normalising and Pango's three traps are written in one place and
 * read from it -- rather than a second, JavaScript, spelling of the same rules
 * that would drift the first time one of them was fixed.
 */
static void widget_style_write(BtaWidget *w, GString *body);

static char *widget_style_body(BtaWidget *w)
{
    GString *body = g_string_new(NULL);

    widget_style_write(w, body);
    return g_string_free(body, FALSE);
}

void bta_widget_style_apply(BtaWidget *w)
{
    GString *body = g_string_new(NULL);
    widget_style_write(w, body);

    /*
     * **A rule that comes out the same is not loaded again**, and nothing is
     * made for a widget that has never had one. The commonest assignment is
     * the value a control already has: the IDE's designer gives its
     * selection outline and its eight grips their colour on every relayout
     * -- every click and every step of a drag.
     */
    if (g_strcmp0(w->style_body, body->str) == 0 ||
        (!w->style_body && body->len == 0)) {
        g_string_free(body, TRUE);
        return;
    }

    if (!w->style_class) {
        w->style_class = g_strdup_printf("bta-s%u", ++style_serial);
        gtk_widget_add_css_class(w->gtk, w->style_class);
    }
    if (!w->style_provider) {
        w->style_provider = gtk_css_provider_new();
        /* One above the application's stylesheet, which is loaded at
         * PRIORITY_APPLICATION: a colour set on a control by hand is the
         * exception, and an exception that lost to the sheet would be no
         * use. */
        G_GNUC_BEGIN_IGNORE_DEPRECATIONS
        gtk_style_context_add_provider(gtk_widget_get_style_context(w->gtk),
                                       GTK_STYLE_PROVIDER(w->style_provider),
                                       GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
        G_GNUC_END_IGNORE_DEPRECATIONS
    }

    char *css = g_strdup_printf(".%s { %s }\n", w->style_class, body->str);
    /* `load_from_string` is 4.12 and the floor is 4.10; `load_from_data` is the
     * same call with a length, and is what the older GTK has. */
#if GTK_CHECK_VERSION(4, 12, 0)
    gtk_css_provider_load_from_string(w->style_provider, css);
#else
    gtk_css_provider_load_from_data(w->style_provider, css, -1);
#endif
    g_free(css);

    g_free(w->style_body);
    w->style_body = g_string_free(body, FALSE);
}

static void widget_style_write(BtaWidget *w, GString *body)
{
    if (w->background) {
        /* A theme paints a button with a gradient, which is a background-image
         * and would sit on top of any colour set here: asking for a solid
         * colour has to mean the colour is what shows. */
        g_string_append_printf(body, "background-color: %s; background-image: none; ",
                               w->background);
    }
    if (w->foreground)
        g_string_append_printf(body, "color: %s; ", w->foreground);

    if (w->radius) {
        /* Built here from integers, so the units are added on the way out and
         * what is stored stays the plain list the property reports. */
        char **parts = g_strsplit(w->radius, " ", -1);

        g_string_append(body, "border-radius:");
        for (char **p = parts; *p; p++)
            g_string_append_printf(body, " %spx", *p);
        g_string_append(body, "; ");
        g_strfreev(parts);
    }

    if (w->padding) {
        char **parts = g_strsplit(w->padding, " ", -1);

        g_string_append(body, "padding:");
        for (char **p = parts; *p; p++)
            g_string_append_printf(body, " %spx", *p);
        g_string_append(body, "; ");
        g_strfreev(parts);
    }

    /* The room a class computed for itself: a `Separator`'s rule inset in the
     * size it declares. See `room_before`/`room_after`. */
    if (w->room_before || w->room_after)
        g_string_append_printf(body, "margin-%s: %dpx; margin-%s: %dpx; ",
                               w->room_vertical ? "left"  : "top",
                               w->room_before,
                               w->room_vertical ? "right" : "bottom",
                               w->room_after);

    if (w->shadow) {
        /* Four sizes and a colour, in that order and nothing else: built here,
         * so the units go on the way out like the radius's do. */
        char **parts = g_strsplit(w->shadow, " ", 5);

        if (g_strv_length(parts) == 5)
            g_string_append_printf(body, "box-shadow: %spx %spx %spx %spx %s; ",
                                   parts[0], parts[1], parts[2], parts[3], parts[4]);
        g_strfreev(parts);
    }

    if (w->border) {
        char **parts = g_strsplit(w->border, " ", 3);

        if (g_strv_length(parts) == 3)
            g_string_append_printf(body, "border: %spx %s %s; ",
                                   parts[0], parts[1], parts[2]);
        g_strfreev(parts);
    }

    if (w->font_scale != 1.0) {
        /*
         * Per cent, so it is a factor of whatever font is in force -- the
         * desktop's, or the one a class further up asked for. The locale writes
         * a comma for a decimal point and CSS does not parse one.
         *
         * **1 writes nothing**, and that is not only tidiness: `font-size: 100%`
         * is a declaration like any other, so on a control also wearing
         * `.title-1` it would win and undo it. The same reason `font-weight: 400`
         * is not written.
         */
        char buf[G_ASCII_DTOSTR_BUF_SIZE];

        g_ascii_formatd(buf, sizeof buf, "%g", w->font_scale * 100.0);
        g_string_append_printf(body, "font-size: %s%%; ", buf);
    }

    if (w->opacity < 1.0) {
        char buf[G_ASCII_DTOSTR_BUF_SIZE];

        g_ascii_formatd(buf, sizeof buf, "%g", w->opacity);
        g_string_append_printf(body, "opacity: %s; ", buf);
    }

    if (w->font) {
        /*
         * Written out property by property rather than as a shorthand: every
         * piece comes from the parsed description, so nothing of what was
         * assigned reaches the stylesheet as text -- the same care the colours
         * take, and for the same reason.
         */
        PangoFontDescription *d = pango_font_description_from_string(w->font);
        PangoFontMask         have = pango_font_description_get_set_fields(d);

        if ((have & PANGO_FONT_MASK_FAMILY) && pango_font_description_get_family(d))
            g_string_append_printf(body, "font-family: \"%s\"; ",
                                   pango_font_description_get_family(d));
        if (have & PANGO_FONT_MASK_SIZE) {
            /*
             * Three things this has to get right, and each was wrong once:
             *
             *  - the size is fractional. Integer division made "Cantarell 11.5"
             *    draw at 11 while the property still said 11.5.
             *  - a description can be *absolute*, and then the number is device
             *    units, not points. "Cantarell 12px" written out as 12pt draws
             *    a third too large.
             *  - the decimal separator is the locale's, and GTK calls
             *    setlocale() at startup. On this machine %g writes "11,5",
             *    which CSS does not parse. g_ascii_formatd always writes ".".
             */
            double size = pango_font_description_get_size(d) / (double)PANGO_SCALE;
            char   buf[G_ASCII_DTOSTR_BUF_SIZE];

            g_ascii_formatd(buf, sizeof buf, "%g", size);
            g_string_append_printf(body, "font-size: %s%s; ", buf,
                pango_font_description_get_size_is_absolute(d) ? "px" : "pt");
        }
        /*
         * **Only when they are not the default**, and that is not tidiness.
         *
         * `pango_font_description_from_string` marks weight and style as *set*
         * whatever the text said, so `Font = "12"` came out as
         * `font-size: 12pt; font-weight: 400; font-style: normal` -- two
         * declarations nobody asked for, and in a class they are worse than
         * noise: they override whatever the theme or another class said. GTK's
         * own headings are `font-weight: 800; font-size: 200%` and nothing else,
         * which is exactly why they compose.
         *
         * What is lost is saying *regular* over something bold, which reads the
         * same as saying nothing and is a rule to write by hand.
         */
        int weight = (int)pango_font_description_get_weight(d);
        if ((have & PANGO_FONT_MASK_WEIGHT) && weight != PANGO_WEIGHT_NORMAL)
            g_string_append_printf(body, "font-weight: %d; ", weight);

        if ((have & PANGO_FONT_MASK_STYLE) &&
            pango_font_description_get_style(d) != PANGO_STYLE_NORMAL)
            g_string_append(body, "font-style: italic; ");

        pango_font_description_free(d);
    }
}

/*
 * Font: the same bargain the colours make, in Pango's spelling.
 *
 * "Cantarell Bold 12" -- a family, an optional size and whatever else Pango
 * understands. It is parsed and written back out, so what is stored is Pango's
 * own spelling of it and never the string as typed: a .form cannot smuggle
 * anything into the stylesheet through here.
 *
 * What it does *not* do is judge. Pango takes almost anything -- "," comes back
 * as "Normal" -- so a family nobody has is kept and falls back at render time,
 * exactly as an unknown Icon name is kept. `""`, or a run of spaces, is none:
 * whatever the theme says.
 */
static JSValue w_get_font(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewString(ctx, w->font ? w->font : "");
}

static JSValue w_set_font(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *s = bta_to_text(ctx, val, "Font");
    if (!s)
        return JS_EXCEPTION;

    /* Blank means none, the same as "": a run of spaces describes no font, and
     * treating it as an error would be pedantry rather than help. */
    const char *trimmed = s;
    while (*trimmed == ' ' || *trimmed == '\t') trimmed++;

    char *parsed = NULL;
    if (*trimmed) {
        PangoFontDescription *d = pango_font_description_from_string(trimmed);
        if (d) {
            parsed = pango_font_description_to_string(d);
            pango_font_description_free(d);
        }
    }
    JS_FreeCString(ctx, s);

    g_free(w->font);
    w->font = parsed;

    bta_widget_style_apply(w);
    return JS_UNDEFINED;
}

/*
 * One to four sizes in pixels, in CSS's order and with CSS's meaning: the shape
 * `Radius` and `Padding` both take.
 *
 * Numbers and nothing else, parsed and written back out, so a value can no more
 * escape into the stylesheet here than a colour can. Nothing at all -- `""`, or a
 * run of spaces -- is NULL, which is the property saying nothing and leaving the
 * theme to.
 *
 * Returns false and leaves *out untouched when the text is not that, so the
 * caller can refuse without having changed anything.
 */
static bool sizes_parse(JSContext *ctx, JSValueConst val, char **out)
{
    /* A number is the ordinary case and reads as one from JS, so it is taken
     * without a detour through text. */
    char *text = NULL;
    if (JS_IsNumber(val)) {
        double n = 0;
        if (JS_ToFloat64(ctx, &n, val) < 0)
            return false;
        text = g_strdup_printf("%d", (int)n);
    } else {
        const char *s = JS_ToCString(ctx, val);
        if (!s)
            return false;
        text = g_strdup(s);
        JS_FreeCString(ctx, s);
    }

    char **parts = g_strsplit_set(text, " \t", -1);
    g_free(text);

    int  size[4] = { 0, 0, 0, 0 };
    int  n       = 0;
    bool ok      = true;

    for (char **p = parts; *p && ok; p++) {
        if (!**p)
            continue;                   /* a run of spaces is not a value */
        if (n == 4) { ok = false; break; }

        char *end = NULL;
        long  v   = strtol(*p, &end, 10);

        /* "8px" is how CSS spells it and how anyone would write it; the unit is
         * the only one there is here, so it is accepted and dropped. */
        if (end == *p || (*end && g_strcmp0(end, "px")) || v < 0 || v > 1000)
            ok = false;
        else
            size[n++] = (int)v;
    }
    g_strfreev(parts);

    if (!ok)
        return false;

    if (n == 0)      *out = NULL;
    else if (n == 1) *out = g_strdup_printf("%d", size[0]);
    else if (n == 2) *out = g_strdup_printf("%d %d", size[0], size[1]);
    else if (n == 3) *out = g_strdup_printf("%d %d %d", size[0], size[1], size[2]);
    else             *out = g_strdup_printf("%d %d %d %d",
                                            size[0], size[1], size[2], size[3]);
    return true;
}

/*
 * Radius: rounded corners, through the same per-widget stylesheet as the
 * colours and the font, and for the same reason -- there is no class in a theme
 * for "this rectangle is rounded by this much".
 *
 * One number rounds all four corners, four round them one at a time in CSS's
 * order (top-left, top-right, bottom-right, bottom-left); two and three follow
 * CSS as well. That is what a window wants: its top corners are rounded and its
 * bottom ones are not, which one number cannot say.
 *
 * `""` is square again, and so is a radius of zero -- there is only one way for
 * a corner to be square, so neither is worth writing to a .form.
 */
static JSValue w_get_radius(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewString(ctx, w->radius ? w->radius : "");
}

static JSValue w_set_radius(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    char *radius = NULL;
    if (!sizes_parse(ctx, val, &radius))
        return JS_ThrowRangeError(ctx, "Radius takes one to four sizes in pixels");

    /* Every corner zero is the same as no radius at all. */
    if (radius && !strpbrk(radius, "123456789"))
        g_clear_pointer(&radius, g_free);

    g_free(w->radius);
    w->radius = radius;

    bta_widget_style_apply(w);
    return JS_UNDEFINED;
}

/*
 * Padding: the room a control keeps *inside* its own edge, which is the half of
 * spacing `Margin` does not cover -- margin pushes the neighbours away, padding
 * pushes the contents in.
 *
 * GTK has no widget-level padding at all: it is a CSS property and nothing else,
 * so this goes through the per-widget stylesheet like the colours. That is also
 * what makes it the answer to a theme one cannot select into. GTK's own window
 * buttons are `padding: 0` inside a `windowcontrols` node, and nothing an
 * application builds is that node -- so a title bar drawn by hand comes out
 * taller than the desktop's until it can say the same thing.
 *
 * **Zero is not nothing here**, unlike `Radius`: `0` is a control asking for no
 * padding *against* a theme that gives it some, and `""` is the control saying
 * nothing and taking whatever the theme says.
 */
static JSValue w_get_padding(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewString(ctx, w->padding ? w->padding : "");
}

static JSValue w_set_padding(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    char *padding = NULL;
    if (!sizes_parse(ctx, val, &padding))
        return JS_ThrowRangeError(ctx, "Padding takes one to four sizes in pixels");

    g_free(w->padding);
    w->padding = padding;

    bta_widget_style_apply(w);
    return JS_UNDEFINED;
}

/*
 * Shadow: what the control casts on whatever is behind it.
 *
 * CSS's own shorthand, minus what nobody needs here: `"x y blur spread colour"`,
 * where the offsets may be negative, the blur and the spread may not, and the
 * colour is optional and defaults to a translucent black. One shadow, not a
 * list, and never `inset` -- a control that is lit from inside is a border.
 *
 * The colour goes through GdkRGBA exactly as `Background` does and is written
 * back out from the parsed value, so nothing reaches the stylesheet as text.
 *
 * What asked for it is a window that is not one: the designer draws a form with
 * the decoration it will be shown with, and a window on a desk is *above* the
 * desk. GTK says so in `window.csd { box-shadow: 0 3px 9px 1px rgba(0,0,0,0.5) }`
 * -- a rule on a node no application can build, which is the same corner
 * `Radius` and `Padding` are here to get out of.
 */
static JSValue w_get_shadow(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewString(ctx, w->shadow ? w->shadow : "");
}

static JSValue w_set_shadow(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *s = bta_to_text(ctx, val, "Shadow");
    if (!s)
        return JS_EXCEPTION;

    char **parts = g_strsplit_set(s, " \t", -1);
    JS_FreeCString(ctx, s);

    int      offset[4] = { 0, 0, 0, 0 };   /* x, y, blur, spread */
    int      n         = 0;
    bool     ok        = true;
    GdkRGBA  colour    = { 0, 0, 0, 0.5 }; /* what a shadow is, unless it is told */
    GString *rest      = g_string_new(NULL);

    for (char **p = parts; *p && ok; p++) {
        if (!**p)
            continue;                      /* a run of spaces is not a value */

        char *end = NULL;
        long  v   = strtol(*p, &end, 10);
        bool  num = end != *p && (!*end || !g_strcmp0(end, "px"));

        /* Numbers first and the colour after, which is the order CSS writes
         * them in: once something is not a number, the rest is the colour. */
        if (num && !rest->len) {
            if (n == 4 || (n >= 2 && v < 0))
                ok = false;                /* a blur cannot be negative */
            else
                offset[n++] = (int)v;
        } else {
            if (rest->len)
                g_string_append_c(rest, ' ');
            g_string_append(rest, *p);
        }
    }
    g_strfreev(parts);

    bool tinted = rest->len > 0;
    if (ok && tinted)
        ok = gdk_rgba_parse(&colour, rest->str);
    g_string_free(rest, TRUE);

    /* A shadow falls somewhere, so it needs at least where: a colour on its own
     * is not one, and neither is a single number.  Nothing at all is none. */
    if (ok && (n || tinted) && n < 2)
        ok = false;

    if (!ok)
        return JS_ThrowRangeError(ctx,
                                  "Shadow takes 'x y blur spread' and a colour");

    g_clear_pointer(&w->shadow, g_free);
    if (n) {
        char *rgba = gdk_rgba_to_string(&colour);

        w->shadow = g_strdup_printf("%d %d %d %d %s",
                                    offset[0], offset[1], offset[2], offset[3],
                                    rgba);
        g_free(rgba);
    }

    bta_widget_style_apply(w);
    return JS_UNDEFINED;
}

enum { COLOR_BG, COLOR_FG };

/* What was written, beside the parsed spelling the style sheet is made from:
 * a getter answering `gdk_rgba_to_string`'s `rgb(224,27,36)` for a `#e01b24`
 * made every saved form rewrite every colour it had (examples/i18n). */
#define COLOR_WRITTEN_KEY(magic) ((magic) == COLOR_BG ? "bta-bg-written" : "bta-fg-written")

static JSValue w_get_color(JSContext *ctx, JSValueConst this_val, int magic)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *c = magic == COLOR_BG ? w->background : w->foreground;
    const char *written = c ? g_object_get_data(G_OBJECT(w->gtk), COLOR_WRITTEN_KEY(magic)) : NULL;
    return JS_NewString(ctx, written ? written : c ? c : "");
}

static JSValue w_set_color(JSContext *ctx, JSValueConst this_val,
                           JSValueConst val, int magic)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *s = bta_to_text(ctx, val, magic == COLOR_BG ? "Background" : "Foreground");
    if (!s)
        return JS_EXCEPTION;

    char *parsed = NULL;
    if (*s) {
        GdkRGBA rgba;
        if (!gdk_rgba_parse(&rgba, s)) {
            JSValue e = JS_ThrowRangeError(ctx, "'%s' is not a colour", s);
            JS_FreeCString(ctx, s);
            return e;
        }
        parsed = gdk_rgba_to_string(&rgba);
    }
    g_object_set_data_full(G_OBJECT(w->gtk), COLOR_WRITTEN_KEY(magic),
                           *s ? g_strdup(s) : NULL, g_free);
    JS_FreeCString(ctx, s);

    char **slot = magic == COLOR_BG ? &w->background : &w->foreground;
    g_free(*slot);
    *slot = parsed;

    bta_widget_style_apply(w);
    return JS_UNDEFINED;
}

/*
 * What was asked for, as opposed to what GTK gave: -1 on an axis nobody
 * declared, which is GTK's own word for "whatever it comes to naturally" and
 * the value the widget starts life with.
 *
 * `Width` and `Height` cannot answer this. They fall back to the allocation when
 * nothing was declared, which is what makes them worth reading and useless to
 * write down: inside a box a size is a *request*, i.e. a floor, so saving what a
 * control happened to measure today is saving a minimum it can never go under
 * tomorrow. The serialiser asks here instead. See collectProperties in rad.js.
 */
static JSValue w_size_request(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    JSValue out = JS_NewArray(ctx);
    JS_SetPropertyUint32(ctx, out, 0, JS_NewInt32(ctx, w->w));
    JS_SetPropertyUint32(ctx, out, 1, JS_NewInt32(ctx, w->h));
    return out;
}

/* ---------------------------------------------------- base Widget methods */

static JSValue w_show(JSContext *ctx, JSValueConst this_val,
                      int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    gtk_widget_set_visible(w->gtk, TRUE);
    return JS_UNDEFINED;
}

static JSValue w_hide(JSContext *ctx, JSValueConst this_val,
                      int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    gtk_widget_set_visible(w->gtk, FALSE);
    return JS_UNDEFINED;
}

static JSValue w_move(JSContext *ctx, JSValueConst this_val,
                      int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int32_t x = w->x, y = w->y;
    if (argc > 0 && !bta_to_int(ctx, argv[0], "Move", &x))
        return JS_EXCEPTION;
    if (argc > 1 && !bta_to_int(ctx, argv[1], "Move", &y))
        return JS_EXCEPTION;
    if (!geom_in_range(ctx, "Move", x, false) || !geom_in_range(ctx, "Move", y, false))
        return JS_EXCEPTION;

    w->x = x;
    w->y = y;
    bta_widget_relayout(w);
    return JS_UNDEFINED;
}

static JSValue w_resize(JSContext *ctx, JSValueConst this_val,
                        int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int32_t width = w->w, height = w->h;
    if (argc > 0 && !bta_to_int(ctx, argv[0], "Resize", &width))
        return JS_EXCEPTION;
    if (argc > 1 && !bta_to_int(ctx, argv[1], "Resize", &height))
        return JS_EXCEPTION;
    if (!geom_in_range(ctx, "Resize", width, true) ||
        !geom_in_range(ctx, "Resize", height, true))
        return JS_EXCEPTION;

    w->w = width;
    w->h = height;
    bta_widget_relayout(w);
    return JS_UNDEFINED;
}

static JSValue w_set_focus(JSContext *ctx, JSValueConst this_val,
                           int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    if (w->inner)
        bta_list_view_focus_selected(w->inner);
    gtk_widget_grab_focus(w->inner ? w->inner : w->gtk);
    return JS_UNDEFINED;
}

/* The controller behind `Focused` and the two focus events, kept on the widget so
 * either can reach it. */
#define FOCUS_KEY "bta-focus-controller"

/*
 * Whether the focus is in this control.  Read-only: where the focus is is a fact
 * about the moment and not part of a design, and a setter would have the
 * serialiser write it into the `.form` -- `SetFocus()` is how it moves.
 *
 * Asked of the controller and not of `gtk_widget_has_focus`, which answers about
 * the widget itself: a TextBox's focus sits on the GtkText inside its entry, so
 * the honest answer to "does this control have the focus" is *contains*.
 */
static JSValue w_get_focused(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    /* A form is focused while its window is the active one, whatever holds the
     * focus inside it. Disabling the control that had the focus leaves the
     * window with none, and `contains_focus` then said `false` for the window
     * in front: examples/backup disables Back up while it runs, and sent its
     * "done" toast to the person looking at it. Asked first and not instead,
     * because the active flag needs a window system that says so. */
    if (GTK_IS_WINDOW(w->gtk) && gtk_window_is_active(GTK_WINDOW(w->gtk)))
        return JS_TRUE;

    GtkEventControllerFocus *focus = g_object_get_data(G_OBJECT(w->gtk), FOCUS_KEY);
    return JS_NewBool(ctx, focus &&
                           gtk_event_controller_focus_contains_focus(focus));
}

/*
 * Stacking order.  Children paint in list order, so a control dragged under
 * another one simply disappears -- unacceptable in a designer.
 *
 * On a fixed surface it is a bare sibling reorder: the surface keeps no
 * per-child layout data to lose, so nothing has to be taken out and put back
 * the way GtkFixed once forced.
 *
 * **A slot that keeps bookkeeping of its own goes through `Reorder` instead**,
 * with the index worked out here, because a sibling move there is not the whole
 * of the order and saying it twice is how the two drift apart. Three of them:
 * an `Overlay`, whose bottom layer is a property and not merely a position --
 * `Raise` on the base used to leave it filling while painting over its own
 * floaters -- and a `Flow` and a `RowList`, whose wrappers GTK keeps in a
 * sequence the sibling list does not move. In a stack the bottom is the layer
 * that fills, so `Lower` there means *become the base*.
 */
enum { STACK_RAISE, STACK_LOWER, STACK_FORWARD, STACK_BACKWARD };

static JSValue w_restack(JSContext *ctx, JSValueConst this_val,
                         int argc, JSValueConst *argv, int magic)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    GtkWidget *holder = bta_child_holder(w->gtk);
    GtkWidget *slot   = gtk_widget_get_parent(holder);
    if (!slot)
        return JS_UNDEFINED;

    /* A notebook page's GTK parent is the notebook's internal stack, not the
     * notebook, and `Reorder` wants the notebook: ask for the ancestor. */
    GtkWidget *book = gtk_widget_get_ancestor(holder, GTK_TYPE_NOTEBOOK);
    if (book && gtk_notebook_page_num(GTK_NOTEBOOK(book), holder) >= 0)
        slot = book;

    if (GTK_IS_NOTEBOOK(slot)) {
        BtaWidget *own  = g_object_get_data(G_OBJECT(slot), BTA_WIDGET_QUARK);
        int        n    = gtk_notebook_get_n_pages(GTK_NOTEBOOK(slot));
        int        at   = gtk_notebook_page_num(GTK_NOTEBOOK(slot), holder);

        if (!own || n < 2 || at < 0)
            return JS_UNDEFINED;

        int to;
        switch (magic) {
        case STACK_RAISE:    to = n - 1; break;
        case STACK_LOWER:    to = 0;     break;
        case STACK_FORWARD:  to = at + 1; break;
        default:             to = at - 1; break;
        }

        if (to < 0 || to >= n || to == at)
            return JS_UNDEFINED;

        return bta_container_reorder(ctx, own, w, to)
             ? JS_UNDEFINED : JS_EXCEPTION;
    }

    if (GTK_IS_OVERLAY(slot) || GTK_IS_FLOW_BOX(slot) || GTK_IS_LIST_BOX(slot) ||
        GTK_IS_STACK(slot)) {
        BtaWidget *own = g_object_get_data(G_OBJECT(slot), BTA_WIDGET_QUARK);
        int        n   = bta_container_count(slot);

        if (!own || n < 2)
            return JS_UNDEFINED;

        int at = 0;
        for (GtkWidget *c = bta_slot_first_child(slot); c;
             c = gtk_widget_get_next_sibling(c)) {
            if (c == holder || bta_slot_child(c) == w)
                break;
            at++;
        }

        int to;
        switch (magic) {
        case STACK_RAISE:    to = n - 1; break;
        case STACK_LOWER:    to = 0;     break;
        case STACK_FORWARD:  to = at + 1; break;
        default:             to = at - 1; break;
        }

        if (to < 0 || to >= n || to == at)
            return JS_UNDEFINED;

        return bta_container_reorder(ctx, own, w, to)
             ? JS_UNDEFINED : JS_EXCEPTION;
    }

    /* A split has two halves and an aspect frame one child: there is no next
     * place to step to, and Raise/Lower have the same answer. */
    if (GTK_IS_PANED(slot) || GTK_IS_ASPECT_FRAME(slot))
        return JS_UNDEFINED;

    if (magic == STACK_RAISE || magic == STACK_LOWER) {
        if (magic == STACK_RAISE) {
            GtkWidget *last = gtk_widget_get_last_child(slot);
            if (last && last != w->gtk)
                gtk_widget_insert_after(w->gtk, slot, last);
        } else {
            GtkWidget *first = gtk_widget_get_first_child(slot);
            if (first && first != w->gtk)
                gtk_widget_insert_before(w->gtk, slot, first);
        }
        return JS_UNDEFINED;
    }

    GtkWidget *target = magic == STACK_FORWARD
                            ? gtk_widget_get_next_sibling(holder)
                            : gtk_widget_get_prev_sibling(holder);
    if (!target)
        return JS_UNDEFINED;

    if (magic == STACK_FORWARD)
        gtk_widget_insert_after(w->gtk, slot, target);
    else
        gtk_widget_insert_before(w->gtk, slot, target);

    if (GTK_IS_GRID(slot))
        bta_grid_reflow(slot);

    return JS_UNDEFINED;
}

/*
 * Where this widget's top-left sits inside `container`, as [x, y].
 *
 * X/Y are relative to the immediate parent, so a control nested two levels
 * down cannot be drawn on an overlay without asking the layout where it
 * actually ended up. Null when the two are not in the same window.
 *
 * **The corner of the border box, the same one `Bounds()` answers** -- the
 * face's corner, which is also where `X`/`Y` put it in a `Fixed`.
 * `compute_point(0,0)` is the content box's corner, inside the CSS border
 * and padding: the designer took the grabbed corner from here and the
 * other controls' edges from `Bounds()`, so a dragged Button snapped to
 * guides 17 pixels off and was dropped into a container that far in.
 */
static JSValue w_origin_in(JSContext *ctx, JSValueConst this_val,
                           int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    BtaWidget *ref = argc > 0 ? bta_widget_of(argv[0]) : NULL;
    if (!ref)
        return JS_ThrowTypeError(ctx, "OriginIn(container) expects a widget");

    graphene_rect_t r;
    if (!gtk_widget_compute_bounds(w->gtk, ref->gtk, &r))
        return JS_NULL;

    JSValue arr = JS_NewArray(ctx);
    JS_SetPropertyUint32(ctx, arr, 0, JS_NewInt32(ctx, (int)r.origin.x));
    JS_SetPropertyUint32(ctx, arr, 1, JS_NewInt32(ctx, (int)r.origin.y));
    return arr;
}

static JSValue w_delete(JSContext *ctx, JSValueConst this_val,
                        int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    if (w->is_form)
        return JS_ThrowTypeError(ctx, "use Close() on a form, not Delete()");

    return bta_container_detach(ctx, w) ? JS_UNDEFINED : JS_EXCEPTION;
}

/* Detach from the current parent without destroying the widget. Needed
 * for re-parenting in GTK 4, where a container refuses
 * a widget that already has a parent. */
static JSValue w_remove(JSContext *ctx, JSValueConst this_val,
                        int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return bta_container_detach(ctx, w) ? JS_UNDEFINED : JS_EXCEPTION;
}

/* ------------------------------------------------------------------------
 * What a class written in JS declares about itself.
 *
 * The three walks below look a prototype up in the class table, and a class of
 * the *project* is not in it -- it is a `class Stepper extends Component`, built
 * at load time by the loader.  Its properties were discoverable anyway, because
 * an accessor is a thing that is *there*: `settableProperties` in rad.js walks
 * the same chain and finds them.  Its events, the values its properties accept
 * and which of its strings hold prose are **declarations**, and it had nowhere
 * to put them: a Stepper answered with Widget's mouse events however much it
 * emitted, and `EventNames()[0]` -- which is the event a double click writes --
 * was `MouseDown` for every component ever written.
 *
 * So the class states them, where `Record` already states its `Fields`:
 *
 *     class Stepper extends Component {
 *         static Events         = ["Change"];
 *         static Options        = { Step: ["1", "5", "10"] };
 *         static TextProperties = ["Caption"];
 *     }
 *
 * Read inside the walk that is already happening rather than bolted onto the
 * answer afterwards, which is what keeps three things true for free: the order
 * (a class's own before what it inherits, which is the whole of why
 * `EventNames()[0]` means anything), the difference between accumulating and
 * first-match, and a JS class that extends another JS class -- which a walk
 * starting again from the top would have to rediscover.
 * ---------------------------------------------------------------------- */

/*
 * An **own** property, or undefined.
 *
 * Own, because a class constructor inherits its parent's statics: reading
 * through would have `class Chip extends Stepper {}` report Stepper's `Change`
 * at Chip's step of the walk, and again at Stepper's.  The same reason
 * `Widget.TypeName` reads `__type` as an own property.
 *
 * An absent property and an object that will not answer for one are the same
 * answer here, so both come back undefined.
 */
static JSValue own_property(JSContext *ctx, JSValueConst obj, const char *name)
{
    /* **A thing that is not an object has no own properties, and asking
     * `JS_GetOwnProperty` would throw** -- leaving the exception pending while
     * this function answers `undefined`, which is how `signature_at`'s
     * `Signatures` lookup (a class with no `static Signatures`, which is most
     * of them) corrupted the context for whoever asked next. `Timer` was the
     * one that showed it: `Widget.Members("Timer")` in the IDE after a run. */
    if (!JS_IsObject(obj))
        return JS_UNDEFINED;

    JSAtom               atom = JS_NewAtom(ctx, name);
    JSPropertyDescriptor desc;
    int                  found = JS_GetOwnProperty(ctx, &desc, obj, atom);
    JS_FreeAtom(ctx, atom);

    if (found != 1)
        return JS_UNDEFINED;

    /* A declaration is a value and never an accessor: reading one would mean
     * running the project's code to answer a question about its shape. */
    JS_FreeValue(ctx, desc.getter);
    JS_FreeValue(ctx, desc.setter);
    return desc.value;
}

/* The class this prototype belongs to, or undefined for one that has none. */
static JSValue class_of_proto(JSContext *ctx, JSValueConst proto)
{
    return own_property(ctx, proto, "constructor");
}

/*
 * A name goes in once: a subclass may name what its parent already did, and the
 * answer is a set rather than a tally.  Takes ownership of `name`.
 */
static void list_add(GPtrArray **out, char *name)
{
    if (!*out)
        *out = g_ptr_array_new();

    for (guint k = 0; k < (*out)->len; k++) {
        if (g_str_equal((*out)->pdata[k], name)) {
            g_free(name);
            return;
        }
    }
    g_ptr_array_add(*out, name);
}

/*
 * The strings of a `static <name> = [...]` on this prototype's class, appended.
 *
 * Only strings, and only from a real array: a list a class computes is not a
 * declaration, and a half-read one would be published as if it were whole.
 */
static void class_static_list(JSContext *ctx, JSValueConst proto,
                              const char *name, GPtrArray **out)
{
    JSValue ctor = class_of_proto(ctx, proto);
    if (!JS_IsObject(ctor)) {
        JS_FreeValue(ctx, ctor);
        return;
    }

    JSValue declared = own_property(ctx, ctor, name);
    JS_FreeValue(ctx, ctor);

    int64_t len = 0;
    if (JS_IsArray(declared) && JS_GetLength(ctx, declared, &len) == 0) {
        for (int64_t i = 0; i < len; i++) {
            JSValue item = JS_GetPropertyUint32(ctx, declared, (uint32_t)i);

            if (JS_IsString(item)) {
                const char *text = JS_ToCString(ctx, item);
                if (text && *text)
                    list_add(out, g_strdup(text));
                JS_FreeCString(ctx, text);
            }
            JS_FreeValue(ctx, item);
        }
    }
    JS_FreeValue(ctx, declared);
}

/*
 * The values this prototype's class declares for one property -- `static
 * Options = { Step: ["1", "5", "10"] }` -- or null where it declares none,
 * which is what lets the walk go on to the parent.
 *
 * Copied rather than handed back, for the reason the C side returns a literal:
 * what a class declares is not something a property editor should be able to
 * edit out from under it.
 */
static JSValue class_static_options(JSContext *ctx, JSValueConst proto,
                                    const char *prop)
{
    JSValue ctor = class_of_proto(ctx, proto);
    if (!JS_IsObject(ctor)) {
        JS_FreeValue(ctx, ctor);
        return JS_NULL;
    }

    JSValue options = own_property(ctx, ctor, "Options");
    JS_FreeValue(ctx, ctor);

    if (!JS_IsObject(options) || JS_IsArray(options)) {
        JS_FreeValue(ctx, options);
        return JS_NULL;
    }

    /* Own again, so `PropertyOptions("constructor")` cannot come back with
     * Object.prototype's. */
    JSValue values = own_property(ctx, options, prop);
    JS_FreeValue(ctx, options);

    int64_t len = 0;
    if (!JS_IsArray(values) || JS_GetLength(ctx, values, &len) != 0) {
        JS_FreeValue(ctx, values);
        return JS_NULL;
    }

    JSValue  out = JS_NewArray(ctx);
    uint32_t k   = 0;
    for (int64_t i = 0; i < len; i++) {
        JSValue item = JS_GetPropertyUint32(ctx, values, (uint32_t)i);

        if (JS_IsString(item))
            JS_SetPropertyUint32(ctx, out, k++, item);
        else
            JS_FreeValue(ctx, item);
    }
    JS_FreeValue(ctx, values);

    /* A list nothing can be picked from is not an answer: an empty drop-down is
     * worse than the text field it would replace. */
    if (k == 0) {
        JS_FreeValue(ctx, out);
        return JS_NULL;
    }
    return out;
}

/*
 * The values a property accepts, or null when it is free-form.
 *
 * The list is declared in C next to the property (BtaClass.options), which is
 * what lets a property editor offer a drop-down without knowing that
 * Alignment or Arrangement exist -- the same bargain as PropertyNames().
 * Looked up along the prototype chain, so a subclass inherits its parent's --
 * and a class the table does not hold is asked for its own `static Options`.
 */
static JSValue options_of_proto(JSContext *ctx, JSValueConst start,
                                const char *prop)
{
    int       n;
    BtaClass *table  = bta_class_table(&n);
    JSValue   result = JS_NULL;

    JSValue proto = JS_DupValue(ctx, start);
    while (JS_IsObject(proto) && JS_IsNull(result)) {
        /* Whether the table speaks for this class at all, which is a different
         * question from whether it had anything to say about `prop`: a Button
         * is in the table and enumerates nothing, and it is not for that reason
         * a class of the project. */
        bool known = false;

        for (int i = 0; i < n; i++) {
            if (!JS_IsStrictEqual(ctx, table[i].proto, proto))
                continue;

            known = true;
            const char *values = table[i].options ? table[i].options(prop) : NULL;
            if (values) {
                char **parts = g_strsplit(values, ",", -1);
                result = JS_NewArray(ctx);
                for (uint32_t k = 0; parts[k]; k++)
                    JS_SetPropertyUint32(ctx, result, k, JS_NewString(ctx, parts[k]));
                g_strfreev(parts);
            }
            break;
        }

        if (!known)
            result = class_static_options(ctx, proto, prop);

        JSValue parent = JS_GetPrototype(ctx, proto);
        JS_FreeValue(ctx, proto);
        proto = parent;
    }
    JS_FreeValue(ctx, proto);
    return result;
}

static JSValue w_property_options(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv)
{
    const char *prop = argc > 0 ? JS_ToCString(ctx, argv[0]) : NULL;
    if (!prop)
        return JS_ThrowTypeError(ctx, "PropertyOptions(name) expects a name");

    JSValue proto  = JS_GetPrototype(ctx, this_val);
    JSValue result = options_of_proto(ctx, proto, prop);

    JS_FreeValue(ctx, proto);
    JS_FreeCString(ctx, prop);
    return result;
}

/*
 * The member that holds a class's value -- see `BtaClass.value_member`.
 *
 * A class of the project says its own with `static ValueMember`, the same
 * bargain `static Options` makes; a class the runtime holds says it in the
 * row beside its own.  Looked up along the prototype chain, so a subclass
 * inherits its parent's -- which is what a `ComboBox` does with `Text`.
 */
static JSValue class_static_value_info(JSContext *ctx, JSValueConst proto)
{
    JSValue ctor = class_of_proto(ctx, proto);
    if (!JS_IsObject(ctor)) {
        JS_FreeValue(ctx, ctor);
        return JS_NULL;
    }

    JSValue info = own_property(ctx, ctor, "ValueInfo");
    JS_FreeValue(ctx, ctor);

    if (!JS_IsObject(info)) {
        JS_FreeValue(ctx, info);
        return JS_NULL;
    }
    return info;
}

static JSValue value_info_of_proto(JSContext *ctx, JSValueConst start)
{
    int       n;
    BtaClass *table  = bta_class_table(&n);
    JSValue   result = JS_NULL;

    JSValue proto = JS_DupValue(ctx, start);
    while (JS_IsObject(proto) && JS_IsNull(result)) {
        bool known = false;

        for (int i = 0; i < n; i++) {
            if (!JS_IsStrictEqual(ctx, table[i].proto, proto))
                continue;

            known = true;
            if (table[i].value_member) {
                result = JS_NewObject(ctx);
                JS_SetPropertyStr(ctx, result, "Member",
                                  JS_NewString(ctx, table[i].value_member));
                JS_SetPropertyStr(ctx, result, "Done",
                                  table[i].value_done
                                      ? JS_NewString(ctx, table[i].value_done)
                                      : JS_NewString(ctx, ""));
                JS_SetPropertyStr(ctx, result, "Choices",
                                  table[i].choice_member
                                      ? JS_NewString(ctx, table[i].choice_member)
                                      : JS_NewString(ctx, ""));
            }
            break;
        }

        if (!known)
            result = class_static_value_info(ctx, proto);

        JSValue parent = JS_GetPrototype(ctx, proto);
        JS_FreeValue(ctx, proto);
        proto = parent;
    }
    JS_FreeValue(ctx, proto);
    return result;
}

/*
 * The properties of this object's class, and of every class it inherits from,
 * that hold text a person reads.  NULL when there are none.
 *
 * Accumulated along the chain rather than stopping at the first class that
 * answers, which is where this differs from PropertyOptions: a Button's are its
 * own `Text` *plus* Widget's `Tooltip`, and both have to come back.
 */
/*
 * The comma separated list a class declares, gathered along the prototype chain
 * and de-duplicated: `texts` and `events` are the same walk over two fields, and
 * the accumulating part is why they cannot be first-match like `options`.
 *
 * Order is **most derived first**, which is what makes `EventNames()[0]` the
 * event a control is really about: a Button's own `Click` comes before the
 * `MouseDown` it inherits from Widget.
 */
typedef enum { CLASS_LIST_TEXTS, CLASS_LIST_EVENTS } ClassList;

/*
 * The same walk, started at a prototype rather than at a control.
 *
 * This is where the class-level questions come in: `Widget.EventNames("Button")`
 * has no control to ask, and the answer an instance would give is the one its
 * class prototype holds -- so the whole difference between the two entry points
 * is one `JS_GetPrototype`, and there is only one walk.
 */
static char **class_list_of_proto(JSContext *ctx, JSValueConst start,
                                  ClassList which)
{
    int       n;
    BtaClass *table = bta_class_table(&n);
    GPtrArray *out  = NULL;

    /* The static that says the same thing, for a class the table cannot hold. */
    const char *declares = which == CLASS_LIST_TEXTS ? "TextProperties" : "Events";

    JSValue proto = JS_DupValue(ctx, start);
    while (JS_IsObject(proto)) {
        bool known = false;

        for (int i = 0; i < n; i++) {
            if (!JS_IsStrictEqual(ctx, table[i].proto, proto))
                continue;

            known = true;
            const char *declared = which == CLASS_LIST_TEXTS
                                       ? table[i].texts : table[i].events;
            if (!declared)
                break;

            char **parts = g_strsplit(declared, ",", -1);
            for (uint32_t j = 0; parts[j]; j++)
                list_add(&out, parts[j]);
            g_free(parts);          /* the strings themselves are kept or freed above */
            break;
        }

        /* A class of the project, at its own step of the walk -- so what it
         * declares lands ahead of everything it inherits, which is the order
         * this whole answer is for. */
        if (!known)
            class_static_list(ctx, proto, declares, &out);

        JSValue parent = JS_GetPrototype(ctx, proto);
        JS_FreeValue(ctx, proto);
        proto = parent;
    }
    JS_FreeValue(ctx, proto);

    if (!out)
        return NULL;
    g_ptr_array_add(out, NULL);
    return (char **)g_ptr_array_free(out, FALSE);
}

static char **class_list_of(JSContext *ctx, JSValueConst obj, ClassList which)
{
    JSValue proto = JS_GetPrototype(ctx, obj);
    char  **out   = class_list_of_proto(ctx, proto, which);

    JS_FreeValue(ctx, proto);
    return out;
}

static char **text_props_of(JSContext *ctx, JSValueConst obj)
{
    return class_list_of(ctx, obj, CLASS_LIST_TEXTS);
}

/*
 * Whether `prop` holds prose, and *where* in it.
 *
 * A declaration is usually a bare property name (`"Text"`, `"Items"`). It may
 * also name a member: `TableView` declares `"Columns.Text"`, because a column
 * carries a heading, a width and an alignment and only the first is prose.
 * Translating `Right` would be the permissive mistake this whole declaration
 * exists to prevent, and the only way to avoid it is for the class to say which
 * member -- never to guess from the name, which is the rule that keeps
 * `SourceEditor.Text` out of the catalogue.
 *
 * `field` comes back newly allocated, or NULL when the property is prose whole.
 */
bool bta_widget_text_prop_field(JSContext *ctx, JSValueConst obj,
                                const char *prop, char **field)
{
    if (field)
        *field = NULL;

    char **names = text_props_of(ctx, obj);
    if (!names)
        return false;

    bool hit = false;
    for (uint32_t i = 0; names[i] && !hit; i++) {
        const char *dot = strchr(names[i], '.');

        if (!dot) {
            hit = g_str_equal(names[i], prop);
        } else if (!strncmp(names[i], prop, dot - names[i]) &&
                   prop[dot - names[i]] == '\0') {
            hit = true;
            if (field)
                *field = g_strdup(dot + 1);
        }
    }

    g_strfreev(names);
    return hit;
}

bool bta_widget_text_prop(JSContext *ctx, JSValueConst obj, const char *prop)
{
    return bta_widget_text_prop_field(ctx, obj, prop, NULL);
}

/* A list of names as the array every one of these answers with. Takes the list. */
static JSValue names_to_array(JSContext *ctx, char **names)
{
    JSValue out = JS_NewArray(ctx);

    for (uint32_t i = 0; names && names[i]; i++)
        JS_SetPropertyUint32(ctx, out, i, JS_NewString(ctx, names[i]));

    g_strfreev(names);
    return out;
}

/*
 * TextProperties(): which of this control's properties hold prose.
 *
 * Declared in C next to the property (BtaClass.texts), so the three things that
 * need the answer -- the .form loader looking a string up in the catalogue, a
 * property editor offering a sample value for it, an extractor collecting it --
 * all ask instead of keeping a list of their own that can drift from the widget
 * set.  The same bargain as PropertyNames() and PropertyOptions().
 *
 * Not every string is prose, which is why this cannot be a rule about the name:
 * `SourceEditor.Text` is source code and `Terminal.Text` is a screen of output.
 *
 * A class of the project says it as `static TextProperties = [...]`, which is
 * the same declaration on the side of the line where there is no C to put it.
 */
static JSValue w_text_properties(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv)
{
    return names_to_array(ctx, text_props_of(ctx, this_val));
}

/*
 * EventNames(): which events this control raises, most derived first.
 *
 * The runtime dispatches by name -- `bta_emit(w, "Click", ...)` looks up
 * `<name>_Click` on the form -- so which events exist was knowable only by
 * reading the C. Which meant the IDE kept its own list: `DEFAULT_EVENT`, fifteen
 * types by hand, with `|| "MouseDown"` for whatever was not in it. Five controls
 * were not.
 *
 * **The first is the default**, because a class declares its own before it
 * inherits Widget's: a Button answers `["Click", "MouseDown", ...]`, and the one
 * a double click should write is the one at the front. That ordering is the
 * whole reason this can replace a table rather than merely supplement it.
 *
 * The same bargain as `PropertyNames()` and `TextProperties()`: one declaration
 * next to the class, and whoever needs the answer asks.
 *
 * A component written in JS declares its own as `static Events = [...]`, and it
 * lands ahead of what it inherits for the same reason a C class's does -- the
 * static is read at that class's step of the same walk. Before it could, a
 * component answered `MouseDown` first however much it emitted, which is the
 * one thing this function exists to prevent.
 */
/*
 * CssNode(): the CSS node a stylesheet has to name to reach this control.
 *
 * `Style` puts a class on `w->gtk`, and **that node decides which of the theme's
 * rules can match it at all**: `button.suggested-action` reaches a `Button` and
 * never a `ColorButton`, whose node is `colorbutton`; `.boxed-list > row` reaches
 * neither, because a `RowList` is a `scrolledwindow` with the list three nodes
 * further in. A class whose node does not match is accepted, saved into the
 * `.form` and does nothing, which is the quietest failure this runtime has.
 * **The cases that are ours to fix are fixed in the runtime's own sheet**
 * (`runtime/css/base.css`, loaded under every `app.css`): a control drawn as a
 * button -- a `ComboBox`, a `DatePicker`, a `ColorButton`, a `FontButton` -- is
 * where `flat` reaches, because the theme writes it for the `button` inside and
 * this answers the wrapper.
 *
 * Asked of GTK rather than declared, so it cannot drift from what the widget is:
 * a build function that swaps the outer widget changes this answer, and that is
 * a **breaking change for anyone's `app.css`** with nothing else to notice it.
 * `tests/widgets` asserts the whole table for exactly that reason -- three of
 * these moved in one afternoon (`Panel` from `box` to `fixed`, `ColorButton` from
 * `box` to `colorbutton`) while every test stayed green.
 *
 * A method and not a property, like `EventNames` and `TextProperties`: it is a
 * fact about the class rather than a value of the instance, and nothing can
 * assign it.
 */
static JSValue w_css_node(JSContext *ctx, JSValueConst this_val,
                          int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *name = gtk_widget_class_get_css_name(GTK_WIDGET_GET_CLASS(w->gtk));
    return JS_NewString(ctx, name ? name : "");
}

static JSValue w_event_names(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv)
{
    return names_to_array(ctx, class_list_of(ctx, this_val, CLASS_LIST_EVENTS));
}

/* ------------------------------------------------------------------------
 * What a class has, with no control to ask.
 *
 * Every caller with this question is holding a **name**: a `.form` says
 * `"type": "Button"`, the IDE reads its controls out of one, the extractor
 * walks them. So the entry points take the name, resolve it exactly the way
 * `Widget.New` does -- the runtime's table first, then the project's own
 * classes and its libraries -- and walk the class prototype where the instance
 * walks started one step higher. One walk each, so a class and a control
 * cannot disagree about what they answer.
 * ---------------------------------------------------------------------- */

/*
 * The prototype a class-level question starts from, or an exception.
 *
 * A name the table does not hold may still be a class of the project, which is
 * the same resolution `Widget.New` does. A class that is not a widget is
 * refused the way `Widget.New` refuses it -- walked and not assumed, so
 * `Widget.PropertyNames("Util")` on an ordinary class says so.
 */
static JSValue lookup_beside_sources(JSContext *ctx, const char *name,
                                     char **sources);

/* `sources`: the caller is describing another program (`{ Sources }`), so a
 * name outside the class table resolves against the runtime only -- see
 * `lookup_beside_sources`.  NULL is the running program's own lookup. */
static JSValue class_proto_in(JSContext *ctx, const char *type, char **sources)
{
    BtaClass *cls = bta_class_find(type);
    if (cls)
        return JS_DupValue(ctx, cls->proto);

    /* `MenuItem` and `Action` have no global constructor: a `.form`'s loader
     * makes their instances. They still have a class to ask -- see
     * `bta_menu_class_value` -- and that is what lets a check answer for a
     * menu item or a command with no window. */
    JSValue menu = bta_menu_class_value(ctx, type);
    if (!JS_IsUndefined(menu)) {
        JSValue proto = JS_GetPropertyStr(ctx, menu, "prototype");

        JS_FreeValue(ctx, menu);
        return proto;
    }

    JSValue klass = lookup_beside_sources(ctx, type, sources);
    if (JS_IsException(klass))
        return klass;

    JSValue proto = JS_GetPropertyStr(ctx, klass, "prototype");
    JS_FreeValue(ctx, klass);

    if (!JS_IsObject(proto)) {
        JS_FreeValue(ctx, proto);
        return JS_ThrowTypeError(ctx, "'%s' is not a widget class", type);
    }

    BtaClass *root   = bta_class_find("Widget");
    bool      widget = false;

    JSValue p = JS_DupValue(ctx, proto);
    while (JS_IsObject(p)) {
        if (JS_IsStrictEqual(ctx, p, root->proto)) {
            widget = true;
            break;
        }
        JSValue parent = JS_GetPrototype(ctx, p);
        JS_FreeValue(ctx, p);
        p = parent;
    }
    JS_FreeValue(ctx, p);

    if (!widget) {
        JS_FreeValue(ctx, proto);
        return JS_ThrowTypeError(ctx, "'%s' is not a widget class", type);
    }
    return proto;
}

/* The type a class-level question was asked about, resolved -- against the
 * runtime only when the caller handed `Sources` (`class_proto_in`). */
static JSValue class_proto_arg_in(JSContext *ctx, int argc, JSValueConst *argv,
                                  const char *who, char **sources)
{
    const char *type = argc > 0 ? JS_ToCString(ctx, argv[0]) : NULL;
    if (!type)
        return JS_ThrowTypeError(ctx, "%s(type) expects a type name", who);

    JSValue proto = class_proto_in(ctx, type, sources);
    JS_FreeCString(ctx, type);
    return proto;
}

static JSValue class_proto_arg(JSContext *ctx, int argc, JSValueConst *argv,
                               const char *who)
{
    return class_proto_arg_in(ctx, argc, argv, who, NULL);
}

/*
 * `Object.prototype`, kept: it is where a shape walk stops. `settableProperties`
 * in `rad.js` captured the same object before the hatches closed, and the two
 * walks have to agree about the boundary. Filled in by `bta_widgets_init`,
 * dropped by `bta_widgets_cleanup`.
 */
static JSValue bta_object_proto = JS_UNDEFINED;

/*
 * The methods of a class: the own function-valued data properties along the
 * prototype chain, most derived first and de-duplicated.
 *
 * Nothing declares these. `JS_CFUNC_DEF` defines a method as an ordinary data
 * property whose value is a function, and a class written in JS defines one the
 * same way, so the answer is a fact about the prototype rather than a list
 * somebody keeps. **The walk stops before `Object.prototype`**, like
 * `PropertyNames()`: `toString` is inherited by everything and is nobody's
 * method. (`Widget.Member` is the other question and does not stop -- `in`
 * answered about it too.)
 */
static char **methods_of_proto(JSContext *ctx, JSValueConst start)
{
    GPtrArray *out   = NULL;
    JSValue    proto = JS_DupValue(ctx, start);

    while (JS_IsObject(proto) && !JS_IsStrictEqual(ctx, proto, bta_object_proto)) {
        JSPropertyEnum *tab = NULL;
        uint32_t        len = 0;

        if (JS_GetOwnPropertyNames(ctx, &tab, &len, proto,
                                   JS_GPN_STRING_MASK) == 0) {
            for (uint32_t i = 0; i < len; i++) {
                JSPropertyDescriptor d;

                if (JS_GetOwnProperty(ctx, &d, proto, tab[i].atom) == 1) {
                    if (JS_IsFunction(ctx, d.value)) {
                        const char *name = JS_AtomToCString(ctx, tab[i].atom);

                        /* The class's own `constructor`, which `JS_SetConstructor`
                         * leaves on every prototype: a member, and not a method
                         * of the control. */
                        if (name && *name && !g_str_equal(name, "constructor"))
                            list_add(&out, g_strdup(name));
                        JS_FreeCString(ctx, name);
                    }
                    JS_FreeValue(ctx, d.value);
                    JS_FreeValue(ctx, d.getter);
                    JS_FreeValue(ctx, d.setter);
                }
            }
            JS_FreePropertyEnum(ctx, tab, len);
        }

        JSValue parent = JS_GetPrototype(ctx, proto);
        JS_FreeValue(ctx, proto);
        proto = parent;
    }
    JS_FreeValue(ctx, proto);

    if (!out)
        return NULL;
    g_ptr_array_add(out, NULL);
    return (char **)g_ptr_array_free(out, FALSE);
}

/*
 * What kind of member `name` is on this class, or `""` for one it has not got.
 *
 * The question `in` answers about a control, with the half the loader needs
 * added: an accessor with no setter is `ReadOnly`, which is the name that makes
 * a `.form` refuse to load rather than shadow. The walk goes all the way up,
 * `Object.prototype` included, because that is where `in` went.
 */
static JSValue member_of_proto(JSContext *ctx, JSValueConst start,
                               const char *name)
{
    JSAtom  atom   = JS_NewAtom(ctx, name);
    JSValue result = JS_NewString(ctx, "");
    JSValue p      = JS_DupValue(ctx, start);

    while (JS_IsObject(p)) {
        JSPropertyDescriptor d;
        int                  found = JS_GetOwnProperty(ctx, &d, p, atom);

        if (found < 0) {
            JS_FreeValue(ctx, result);
            result = JS_EXCEPTION;
            break;
        }
        if (found == 1) {
            const char *kind = "Property";

            /* A renamed property's refusal is not a member: `""`, as for a
             * name the class never had (bta_retire_properties). */
            if (bta_is_retired_accessor(ctx, d.getter, d.setter))
                kind = "";
            else if (JS_IsFunction(ctx, d.getter) || JS_IsFunction(ctx, d.setter)) {
                if (!JS_IsFunction(ctx, d.setter))
                    kind = "ReadOnly";
            } else if (JS_IsFunction(ctx, d.value)) {
                kind = "Method";
            }

            JS_FreeValue(ctx, result);
            result = JS_NewString(ctx, kind);
            JS_FreeValue(ctx, d.value);
            JS_FreeValue(ctx, d.getter);
            JS_FreeValue(ctx, d.setter);
            break;
        }

        JSValue parent = JS_GetPrototype(ctx, p);
        JS_FreeValue(ctx, p);
        p = parent;
    }
    JS_FreeValue(ctx, p);
    JS_FreeAtom(ctx, atom);
    return result;
}

/*
 * The parameters a method or event declares, or NULL.
 *
 * Read out of the table the build generates from the one-line comments beside
 * the C entries, so there is no second declaration anywhere: `Widget.Signature`
 * publishes what the method already says about itself. `event` tells the two
 * apart, because a name can be both -- `Button.Click` is a method and an event.
 */
static const char *signature_for(const char *owner, const char *member,
                                 bool event)
{
    for (size_t i = 0; i < G_N_ELEMENTS(bta_signatures); i++) {
        if (bta_signatures[i].kind == (event ? BTA_SIG_EVENT : BTA_SIG_METHOD) &&
            g_str_equal(bta_signatures[i].owner, owner) &&
            g_str_equal(bta_signatures[i].member, member))
            return bta_signatures[i].signature;
    }
    return NULL;
}

/* What a member declares it answers -- `-> Bytes`, `-> string[]`, a shape in
 * braces -- or NULL. The same table as its parameters, so a claim about a
 * call and its arguments are written on one line and cannot come apart. */
/* The declaration of one member. A member installed in two places -- the
 * two branches of an optional dependency, the main thread and a worker --
 * has two entries, and the one that says more is the one that answers. */
static const BtaSignature *entry_for(const char *owner, const char *member,
                                     BtaSigKind kind)
{
    const BtaSignature *found = NULL;

    for (size_t i = 0; i < G_N_ELEMENTS(bta_signatures); i++) {
        const BtaSignature *e = &bta_signatures[i];
        if (e->kind != kind || !g_str_equal(e->owner, owner) ||
            !g_str_equal(e->member, member))
            continue;
        if (!found || (!*found->doc && *e->doc))
            found = e;
    }
    return found;
}

/*
 * What one prototype declares about `member` -- a method's parameters out of
 * the generated table, or a class of the project's own `static Signatures`.
 */
static JSValue signature_at(JSContext *ctx, JSValueConst proto,
                            const char *member, bool event)
{
    int       n;
    BtaClass *table = bta_class_table(&n);

    for (int i = 0; i < n; i++) {
        if (!JS_IsStrictEqual(ctx, table[i].proto, proto))
            continue;

        const char *decl = signature_for(table[i].name, member, event);
        if (decl)
            return JS_NewString(ctx, decl);
        break;                     /* the table speaks for this class */
    }

    /* A class of the project, whose parameters only its own class can state:
     * JavaScript has no reflection for an argument's name. */
    JSValue ctor = class_of_proto(ctx, proto);
    if (!JS_IsObject(ctor)) {
        JS_FreeValue(ctx, ctor);
        return JS_NULL;
    }

    JSValue sigs = own_property(ctx, ctor, "Signatures");
    JSValue v    = own_property(ctx, sigs, member);
    JS_FreeValue(ctx, sigs);
    JS_FreeValue(ctx, ctor);

    if (!JS_IsString(v)) {
        JS_FreeValue(ctx, v);
        return JS_NULL;
    }
    return v;
}

/*
 * Signature(type, name): the parameters of a **method**, or null.
 *
 * The walk stops at the **first class that declares the member**, which is what
 * keeps an override honest: `Form.Serialize` is `()` where `Widget.Serialize`
 * is `(parentIsFixed)`, and a lookup that only knew the name would answer the
 * ancestor's. A name that is no member of any class is not a method and this
 * answers null -- an event is asked about with `Widget.EventSignature`, because
 * a name can be both and `ListBox.Select` is.
 */
static JSValue signature_of_proto(JSContext *ctx, JSValueConst start,
                                  const char *member)
{
    JSAtom  atom  = JS_NewAtom(ctx, member);
    JSValue proto = JS_DupValue(ctx, start);
    JSValue found = JS_NULL;

    while (JS_IsObject(proto) && JS_IsNull(found)) {
        JSPropertyDescriptor d;
        int                  own = JS_GetOwnProperty(ctx, &d, proto, atom);

        if (own < 0) {
            found = JS_EXCEPTION;
            break;
        }
        if (own == 1) {
            JS_FreeValue(ctx, d.value);
            JS_FreeValue(ctx, d.getter);
            JS_FreeValue(ctx, d.setter);
            found = signature_at(ctx, proto, member, false);
            break;
        }

        JSValue parent = JS_GetPrototype(ctx, proto);
        JS_FreeValue(ctx, proto);
        proto = parent;
    }
    JS_FreeValue(ctx, proto);
    JS_FreeAtom(ctx, atom);

    /* **And then the class's own declaration, which is where a static's
     * parameters live.** A static is a property of the *constructor*, so the
     * walk above -- which is over prototypes, and is the right walk for an
     * instance method -- never finds it: `Confirm.Ask` answered null with
     * `static Signatures = { Ask: "(message, [onConfirm], [options])" }` right
     * there in the class. `signature_at` reads `ctor.Signatures`, and it also
     * reads the generated table, so asking it *last* keeps the rule that
     * stands: the walk answers first, and the class's own answer is what is
     * left over.
     *
     * Which is also what makes `static Signatures` usable at all. A class of
     * rad.js or a library declares its own arity that way, and before this the
     * mechanism worked for `Form.Serialize` and for nothing else -- a class
     * whose members are mostly statics, which is what a library class is. */
    if (JS_IsNull(found))
        found = signature_at(ctx, start, member, false);

    return found;
}

/*
 * EventSignature(type, name): the parameters of an **event**, or null.
 *
 * An event is emitted and not defined, so there is no member to stop at: the
 * walk looks at every class of the chain and answers with the first that
 * declares one. `ListBox.Select` is the case this exists for -- the same name
 * is a method that selects a row and the event that says the selection moved,
 * and only the caller knows which it is asking about.
 */
static JSValue event_signature_of_proto(JSContext *ctx, JSValueConst start,
                                        const char *member)
{
    JSValue proto = JS_DupValue(ctx, start);
    JSValue found = JS_NULL;

    while (JS_IsObject(proto) && JS_IsNull(found)) {
        found = signature_at(ctx, proto, member, true);

        JSValue parent = JS_GetPrototype(ctx, proto);
        JS_FreeValue(ctx, proto);
        proto = parent;
    }
    JS_FreeValue(ctx, proto);
    return found;
}

/*
 * PropertyNames(type): the settable properties of a class.
 *
 * The walk is `rad.js`'s -- the serialiser discovers what to save with the same
 * one -- so this does not reimplement it: it hands the walk the class prototype
 * as the receiver. The empty object is that receiver and never leaves this
 * function; what it walks is the prototype chain, exactly as a control's call
 * would.
 */
#ifdef BTA_META_ONLY
/* `g_ptr_array_sort` hands the comparator the *address* of each element, so a
 * cast of `g_strcmp0` compares two pointers as if they were strings and the
 * answer is whatever the addresses happen to be.  This is the one-line
 * correction; the real prelude sorts with `Array.prototype.sort`. */
static gint meta_str_cmp(gconstpointer a, gconstpointer b)
{
    return g_strcmp0(*(const char *const *)a, *(const char *const *)b);
}

/*
 * The metadata host has no `forms.js`, and `PropertyNames` is the one answer
 * that lives there: the serialiser's walk, written once for the widget it
 * serialises.  This is the same walk over the same prototypes -- a name is
 * settable when its most derived declaration is a getter *and* a setter, a
 * `__` note is not a property, and the order is sorted -- with the one
 * simplification the host can afford: no per-prototype cache, because a script
 * asks a handful of times and never edits a prototype.
 */
static JSValue meta_property_names(JSContext *ctx, JSValueConst start)
{
    GPtrArray  *out  = g_ptr_array_new_with_free_func(g_free);
    GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    JSValue     proto = JS_DupValue(ctx, start);

    while (JS_IsObject(proto) && !JS_IsStrictEqual(ctx, proto, bta_object_proto)) {
        JSPropertyEnum *tab = NULL;
        uint32_t        len = 0;

        if (JS_GetOwnPropertyNames(ctx, &tab, &len, proto,
                                   JS_GPN_STRING_MASK) == 0) {
            for (uint32_t i = 0; i < len; i++) {
                JSPropertyDescriptor d;
                const char *name = JS_AtomToCString(ctx, tab[i].atom);

                if (!name || !*name || g_str_equal(name, "constructor") ||
                    g_str_has_prefix(name, "__")) {
                    if (name) JS_FreeCString(ctx, name);
                    continue;
                }
                if (g_hash_table_contains(seen, name)) {
                    JS_FreeCString(ctx, name);
                    continue;
                }
                g_hash_table_add(seen, g_strdup(name));

                if (JS_GetOwnProperty(ctx, &d, proto, tab[i].atom) == 1) {
                    if (JS_IsFunction(ctx, d.getter) &&
                        JS_IsFunction(ctx, d.setter) &&
                        !bta_is_retired_accessor(ctx, d.getter, d.setter) &&
                        !g_str_equal(name, "Caption"))
                        g_ptr_array_add(out, g_strdup(name));
                    JS_FreeValue(ctx, d.value);
                    JS_FreeValue(ctx, d.getter);
                    JS_FreeValue(ctx, d.setter);
                }
                JS_FreeCString(ctx, name);
            }
            JS_FreePropertyEnum(ctx, tab, len);
        }

        JSValue parent = JS_GetPrototype(ctx, proto);
        JS_FreeValue(ctx, proto);
        proto = parent;
    }
    JS_FreeValue(ctx, proto);
    g_hash_table_destroy(seen);

    g_ptr_array_sort(out, meta_str_cmp);

    JSValue names = JS_NewArray(ctx);
    for (guint i = 0; i < out->len; i++)
        JS_SetPropertyUint32(ctx, names, i,
                             JS_NewString(ctx, g_ptr_array_index(out, i)));
    g_ptr_array_free(out, TRUE);
    return names;
}
#endif

static JSValue w_property_names_by_type(JSContext *ctx, JSValueConst this_val,
                                        int argc, JSValueConst *argv)
{
    JSValue proto = class_proto_arg(ctx, argc, argv, "PropertyNames");
    if (JS_IsException(proto))
        return proto;

#ifdef BTA_META_ONLY
    /*
     * `forms.js` declares the real walk on `Widget.prototype`; use it when the
     * prelude loaded. The C walk below is the fallback for a host that did not
     * get the prelude, and it is the one that lacks `DataField`.
     */
    JSValue fn = JS_GetPropertyStr(ctx, proto, "PropertyNames");

    if (JS_IsException(fn)) {
        JS_FreeValue(ctx, JS_GetException(ctx));
        fn = JS_UNDEFINED;
    }
    if (JS_IsFunction(ctx, fn)) {
        JSValue anchor = JS_NewObjectProto(ctx, proto);
        JSValue out    = JS_Call(ctx, fn, anchor, 0, NULL);

        JS_FreeValue(ctx, anchor);
        JS_FreeValue(ctx, fn);
        JS_FreeValue(ctx, proto);
        return out;
    }
    JS_FreeValue(ctx, fn);

    JSValue names = meta_property_names(ctx, proto);
    JS_FreeValue(ctx, proto);
    return names;
#else
    JSValue anchor = JS_NewObjectProto(ctx, proto);
    if (JS_IsException(anchor)) {
        JS_FreeValue(ctx, proto);
        return anchor;
    }

    JSValue fn  = JS_GetPropertyStr(ctx, proto, "PropertyNames");
    JSValue out = JS_Call(ctx, fn, anchor, 0, NULL);

    JS_FreeValue(ctx, fn);
    JS_FreeValue(ctx, anchor);
    JS_FreeValue(ctx, proto);
    return out;
#endif
}

/*
 * DeferredProperties(type): the properties a `.form` applies **after the
 * class's children are built**.
 *
 * The one answer both loaders share -- `bta_form.c` for the file a form is
 * built from, and `forms.js`'s `AddNode` for a node a designer builds -- so a
 * class does not have to state its order twice, and a setter does not have to
 * keep a pending value. `ListBox.Index` and `ComboBox.Index` are the callers,
 * and `RowList.Index`: a selection needs rows, and `Items` is applied before
 * the children -- which are a row list's rows.
 *
 * A name that is no class of this runtime answers `[]` rather than throwing:
 * a project's class has no row here.  Both loaders then ask the classes it
 * extends, nearest first, so `MyList extends ListBox` defers what `ListBox`
 * does (`deferring_class` in bta_form.c, `deferredProperties` in forms.js).
 */
static JSValue w_deferred_properties_by_type(JSContext *ctx, JSValueConst this_val,
                                             int argc, JSValueConst *argv)
{
    if (argc < 1 || !JS_IsString(argv[0]))
        return JS_ThrowTypeError(ctx,
            "DeferredProperties(type) expects a class name");

    const char *type = JS_ToCString(ctx, argv[0]);
    if (!type)
        return JS_EXCEPTION;

    BtaClass *cls = bta_class_find(type);
    JS_FreeCString(ctx, type);

    JSValue out = JS_NewArray(ctx);
    if (JS_IsException(out) || !cls || !cls->deferred || !*cls->deferred)
        return out;

    uint32_t    n = 0;
    const char *p = cls->deferred;

    while (*p) {
        const char *comma = strchr(p, ',');
        size_t      len   = comma ? (size_t)(comma - p) : strlen(p);

        while (len && g_ascii_isspace(*p)) {
            p++;
            len--;
        }
        while (len && g_ascii_isspace(p[len - 1]))
            len--;

        if (len)
            JS_SetPropertyUint32(ctx, out, n++, JS_NewStringLen(ctx, p, len));
        if (!comma)
            break;
        p = comma + 1;
    }
    return out;
}

static JSValue w_methods_by_type(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv)
{
    JSValue proto = class_proto_arg(ctx, argc, argv, "Methods");
    if (JS_IsException(proto))
        return proto;

    char **names = methods_of_proto(ctx, proto);
    JS_FreeValue(ctx, proto);
    return names_to_array(ctx, names);
}

/* One entry of `Members`, the shape the IDE's completion wants: a name, what kind of thing it is, and **how many arguments it
 * takes**.
 *
 * **The count is discovered and not declared, and that is the whole point of
 * it.** A person writing a library should not have to spell the arity of fifty
 * methods for an editor to catch `Ask()`. `Function.length` is the engine's own
 * answer -- the number of parameters before the first default or rest -- and it
 * is right for the overwhelmingly common declaration, which is what makes it
 * worth having over nothing.
 *
 * **And it is a lower bound the moment a parameter has a default**, because that
 * is the specification's rule and not a shortcut:
 *
 *     (a, b, c)        -> 3
 *     (a, b = 1, c)    -> 1
 *     (a, ...rest)     -> 1
 *
 * so `Params` is a count and never a claim that the list is complete. `-1` means
 * nobody knows, which is a property and a static accessor.
 *
 * **The names are not on the function object.** ECMAScript discards a
 * parameter's name at parse time; for a member read out of a source the parser
 * reports them (`Signature`), and a built member has only the count. */
static void take_params(JSContext *ctx, JSValue out, GPtrArray *names,
                        uint32_t *n, const char *name, const char *kind,
                        int params);

/* `take` with a signature, and a count derived from it when there is no
 * `Function.length` to read -- which is the case for a member declared in a
 * source rather than built.  The count is the names before the first `[x]` or
 * `...x`, which is `Function.length`'s own rule, so a method the parser read
 * gives the same number the function object would have and the two paths meet
 * on it. */
static void take_params_sig(JSContext *ctx, JSValue out, GPtrArray *names,
                             uint32_t *n, const char *name, const char *kind,
                             int params, const char *sig);

static void take_sig(JSContext *ctx, JSValue out, GPtrArray *names, uint32_t *n,
                     const char *name, const char *kind, const char *params)
{
    int count = -1;

    if (params && *params) {
        /* Between the parentheses, one parameter per comma-separated entry,
         * stopping at the first that is optional or a rest: `(a, [b], ...c)`
         * is 1, as `Function.length` says of `(a, b = 1, ...c)`.  The first
         * version counted every entry, so the same method answered 3 read and
         * 1 built. */
        const char *open  = strchr(params, '(');
        const char *close = strrchr(params, ')');
        if (open && close && close > open) {
            const char *q = open + 1;
            count = 0;
            while (q < close) {
                while (q < close && *q == ' ') q++;
                /* `[x]` or `...x`: an optional or a rest ends the count. */
                if (q >= close || *q == '[' || *q == '.')
                    break;
                count++;
                while (q < close && *q != ',') q++;
                if (q < close) q++;          /* past the comma */
            }
        }
    }
    take_params_sig(ctx, out, names, n, name, kind, count,
                    (params && *params) ? params : NULL);
}

static void take(JSContext *ctx, JSValue out, GPtrArray *names, uint32_t *n,
                 const char *name, const char *kind)
{
    take_params(ctx, out, names, n, name, kind, -1);
}

/* `take` with the count read off a function value, or -1 when there is none,
 * and the declared parameter list when the C beside the member wrote one. */
static void take_fn_sig(JSContext *ctx, JSValue out, GPtrArray *names,
                        uint32_t *n, const char *name, const char *kind,
                        JSValueConst fn, const char *sig);

/* The parameter list of a function written in JavaScript, read out of its own
 * source by the parser -- or NULL for a native one, whose source is
 * `[native code]` and whose parameters only the comment beside its C entry can
 * name.
 *
 * **The engine keeps the source of every function it compiled**, `rad.js`'s
 * and `forms.js`'s included, so `File.LoadJson` and `Timer.After` carry their
 * own parameter names and nobody has to write them twice.  What is taken out
 * of the source is only the text between the first bracket and its partner --
 * or the lone name before an `=>` -- and the *spelling* is the parser's: it is
 * compiled as `function __p(<that text>) {}` and `bta_symbols` answers, so a
 * default is `[name]` and a rest `...name` exactly as for a class in a file.
 * Strings and nested brackets in a default value are skipped while matching. */
static char *source_signature(JSContext *ctx, JSValueConst fn)
{
    JSValue     text = JS_ToString(ctx, fn);
    const char *src  = JS_IsException(text) ? NULL : JS_ToCString(ctx, text);
    char       *out  = NULL;

    JS_FreeValue(ctx, text);
    if (!src) {
        JS_FreeValue(ctx, JS_GetException(ctx));
        return NULL;
    }
    if (strstr(src, "[native code]")) {
        JS_FreeCString(ctx, src);
        return NULL;
    }

    const char *p = src;
    while (*p == ' ' || *p == '\t' || *p == '\n') p++;
    const char *from = NULL, *to = NULL;

    /* `x => ...`: one bare name, and the arrow is what says so. */
    const char *q = p;
    while (g_ascii_isalnum(*q) || *q == '_' || *q == '$') q++;
    const char *after = q;
    while (*after == ' ') after++;
    if (q > p && after[0] == '=' && after[1] == '>') {
        from = p;
        to   = q;
    } else {
        const char *open = strchr(p, '(');
        if (open) {
            int  depth = 0;
            char quote = 0;
            for (const char *c = open; *c; c++) {
                if (quote) {
                    if (*c == '\\' && c[1]) c++;
                    else if (*c == quote) quote = 0;
                    continue;
                }
                if (*c == '"' || *c == '\'' || *c == '`') { quote = *c; continue; }
                if (*c == '(') depth++;
                else if (*c == ')' && --depth == 0) {
                    from = open + 1;
                    to   = c;
                    break;
                }
            }
        }
    }

    if (from && to && to >= from) {
        char   *wrapped = g_strdup_printf("function __p(%.*s) {}",
                                          (int) (to - from), from);
        JSValue list    = bta_symbols(ctx, wrapped);
        JSValue first   = JS_GetPropertyUint32(ctx, list, 0);
        JSValue params  = JS_IsObject(first)
                          ? JS_GetPropertyStr(ctx, first, "Params") : JS_UNDEFINED;
        const char *ps  = JS_IsString(params) ? JS_ToCString(ctx, params) : NULL;

        /* A function of no parameters reports "" at the top level, which is
         * `()` to a member. */
        if (ps)
            out = g_strdup(*ps ? ps : "()");
        if (ps) JS_FreeCString(ctx, ps);
        JS_FreeValue(ctx, params);
        JS_FreeValue(ctx, first);
        JS_FreeValue(ctx, list);
        g_free(wrapped);
    }
    JS_FreeCString(ctx, src);
    return out;
}

static void take_fn_sig(JSContext *ctx, JSValue out, GPtrArray *names,
                        uint32_t *n, const char *name, const char *kind,
                        JSValueConst fn, const char *sig)
{
    int params = -1;

    if (JS_IsFunction(ctx, fn)) {
        JSValue len = JS_GetPropertyStr(ctx, fn, "length");
        int32_t    l;
        if (JS_ToInt32(ctx, &l, len) == 0 && l >= 0)
            params = l;
        else
            JS_FreeValue(ctx, JS_GetException(ctx));
        JS_FreeValue(ctx, len);
    }
    /* Declared first, then read out of the function's own source. */
    char *read = (!sig && JS_IsFunction(ctx, fn)) ? source_signature(ctx, fn) : NULL;
    take_params_sig(ctx, out, names, n, name, kind, params, sig ? sig : read);
    g_free(read);
}

/* What the C beside a member declared about its parameters, for a member found
 * on `at` while answering about `type`.  A prototype in the class table answers
 * under its own class's name -- which is how `Button` finds `Widget.Bounds` --
 * and anything else under the name that was asked about: `File`, whose members
 * sit on the object itself, and `Bytes`, whose instance methods sit on a
 * prototype the extractor named after its constructor.  NULL when nothing was
 * declared, which is the popup's `(...)`. */
static char *declared_signature(JSContext *ctx, JSValueConst at,
                                const char *type, const char *member)
{
    /* The class table's own comment, or a class's `static Signatures` --
     * `signature_at` is the answer `Widget.Signature` gives, so the two verbs
     * cannot disagree about one member. */
    JSValue v = signature_at(ctx, at, member, false);
    if (JS_IsString(v)) {
        const char *c   = JS_ToCString(ctx, v);
        char       *out = c ? g_strdup(c) : NULL;
        if (c) JS_FreeCString(ctx, c);
        JS_FreeValue(ctx, v);
        return out;
    }
    JS_FreeValue(ctx, v);
    const char *t = type ? signature_for(type, member, false) : NULL;
    return t ? g_strdup(t) : NULL;
}

static void take_params_sig(JSContext *ctx, JSValue out, GPtrArray *names,
                            uint32_t *n, const char *name, const char *kind,
                            int params, const char *sig)
{
    for (guint i = 0; i < names->len; i++)
        if (g_str_equal(g_ptr_array_index(names, i), name)) return;

    g_ptr_array_add(names, g_strdup(name));
    JSValue item = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, item, "Name", JS_NewString(ctx, name));
    JS_SetPropertyStr(ctx, item, "Kind", JS_NewString(ctx, kind));
    JS_SetPropertyStr(ctx, item, "Params", JS_NewInt32(ctx, params));
    /* **The declared spelling, when there is one.** `Params` is the count and
     * always available for a member that was built; this is the *names*, and it
     * only exists for a member the parser read or a class that declared it --
     * which is the whole of a library class's public surface, and the reason a
     * completion for one can say `Ask(message, [options])` rather than a count. */
    JS_SetPropertyStr(ctx, item, "Signature",
                      JS_NewString(ctx, sig ? sig : ""));
    /* What it answers and what it is for, when those are declared;
     * `mark_decl` fills them in. */
    JS_SetPropertyStr(ctx, item, "Returns", JS_NewString(ctx, ""));
    JS_SetPropertyStr(ctx, item, "Doc", JS_NewString(ctx, ""));
    /* Whether it is written in C, which decides where its description lives:
     * beside the C entry, or in a JSDoc comment the parser reads. */
    JS_SetPropertyStr(ctx, item, "Native", JS_FALSE);
    JS_SetPropertyUint32(ctx, out, (*n)++, item);
}

static void take_params(JSContext *ctx, JSValue out, GPtrArray *names,
                        uint32_t *n, const char *name, const char *kind,
                        int params)
{
    take_params_sig(ctx, out, names, n, name, kind, params, NULL);
}

/* Whether a function value is one of the runtime's own: its source is
 * `[native code]`, which is the engine's own answer for a C function. */
static bool fn_is_native(JSContext *ctx, JSValueConst fn)
{
    if (!JS_IsFunction(ctx, fn))
        return false;
    JSValue     t = JS_ToString(ctx, fn);
    const char *c = JS_IsException(t) ? NULL : JS_ToCString(ctx, t);
    bool        native = c && strstr(c, "[native code]");
    if (c) JS_FreeCString(ctx, c);
    else JS_FreeValue(ctx, JS_GetException(ctx));
    JS_FreeValue(ctx, t);
    return native;
}

static void mark_native(JSContext *ctx, JSValue out, uint32_t was, uint32_t now,
                        bool native)
{
    if (now <= was || !native)
        return;
    JSValue item = JS_GetPropertyUint32(ctx, out, now - 1);
    JS_SetPropertyStr(ctx, item, "Native", JS_TRUE);
    JS_FreeValue(ctx, item);
}

/* The `Returns` and the `Doc` of the member just taken, when one was taken -- a
 * name already listed is skipped by `take`, and must not have its declaration
 * overwritten by a later class's. */
static void mark_decl(JSContext *ctx, JSValue out, uint32_t was, uint32_t now,
                      const BtaSignature *e)
{
    if (now <= was || !e)
        return;
    JSValue item = JS_GetPropertyUint32(ctx, out, now - 1);
    if (*e->returns)
        JS_SetPropertyStr(ctx, item, "Returns", JS_NewString(ctx, e->returns));
    if (*e->doc) {
        char *text = NULL, *options = NULL;
        bta_doc_take_options(e->doc, &text, &options);
        if (text && *text)
            JS_SetPropertyStr(ctx, item, "Doc", JS_NewString(ctx, text));
        if (options && *options)
            JS_SetPropertyStr(ctx, item, "Options", bta_options_array(ctx, options));
        g_free(text);
        g_free(options);
    }
    JS_FreeValue(ctx, item);
}

/* The same for a member written in JavaScript: what its JSDoc comment says. */
static void mark_jsdoc(JSContext *ctx, JSValue out, uint32_t was, uint32_t now,
                       const char *doc, const char *returns, const char *options)
{
    if (now <= was || ((!doc || !*doc) && (!returns || !*returns) &&
                       (!options || !*options)))
        return;
    JSValue item = JS_GetPropertyUint32(ctx, out, now - 1);
    if (returns && *returns)
        JS_SetPropertyStr(ctx, item, "Returns", JS_NewString(ctx, returns));
    if (doc && *doc)
        JS_SetPropertyStr(ctx, item, "Doc", JS_NewString(ctx, doc));
    if (options && *options)
        JS_SetPropertyStr(ctx, item, "Options", bta_options_array(ctx, options));
    JS_FreeValue(ctx, item);
}

/* What a member found on `at` declares, asked the way `declared_signature`
 * asks: under its own class's name when `at` is in the class table, else under
 * the name that was asked about. */
static const BtaSignature *declared_entry(JSContext *ctx, JSValueConst at,
                                          const char *type, const char *member,
                                          BtaSigKind kind)
{
    int       n;
    BtaClass *table = bta_class_table(&n);

    for (int i = 0; i < n; i++)
        if (JS_IsStrictEqual(ctx, table[i].proto, at))
            return entry_for(table[i].name, member, kind);
    return type ? entry_for(type, member, kind) : NULL;
}

/* **A type no global holds**, answered from the generated table alone: a
 * `type HttpClient` comment above a prototype's table lists every entry of it,
 * so a connection, a client or an XML node can be asked what it has without an
 * object to walk. Merged after a live walk too, so a class that *is* global
 * (`Connection`) also gains the members its drivers add. Answers how many. */
static uint32_t take_catalog(JSContext *ctx, const char *type, JSValue out,
                             GPtrArray *names, uint32_t *n)
{
    uint32_t found = 0;

    for (size_t i = 0; i < G_N_ELEMENTS(bta_signatures); i++) {
        const BtaSignature *e = &bta_signatures[i];
        if (e->kind == BTA_SIG_EVENT || !g_str_equal(e->owner, type))
            continue;
        uint32_t was = *n;
        /* The shape the C gave the entry, when the extractor saw it: a built
         * class answers its function's length and `ReadOnly` for a getter
         * with no setter, and a class this build leaves out (`Multipart` and
         * `WebSocket` without libsoup) has to answer the same, or api.json is
         * one thing on one build and another on the next. */
        if (e->kind == BTA_SIG_PROPERTY)
            take(ctx, out, names, n, e->member, e->readonly ? "ReadOnly" : "Property");
        else if (e->arity >= 0)
            take_params_sig(ctx, out, names, n, e->member, "Method", e->arity,
                            *e->signature ? e->signature : NULL);
        else
            take_sig(ctx, out, names, n, e->member, "Method",
                     *e->signature ? e->signature : NULL);
        mark_decl(ctx, out, was, *n, e);
        mark_native(ctx, out, was, *n, true);
        found++;
    }
    return found;
}

/*
 * `Widget.Members(type)`: the public members of **any** class a name resolves to,
 * each with its kind -- `Property`, `ReadOnly`, `Method` or `Static` -- **and
 * `Params`, the number of arguments it takes, read off the function value
 * rather than declared by anybody.** `Widget.Signature` is the better answer
 * where it exists, because it has the parameter *names*; `Params` is the answer
 * that needs no hand-written declaration, which is what makes it the one a
 * library gets for free. `Style`, `Icon` and a property answer `-1`.
 *
 * **It exists because the three verbs above refuse, and that refusal is right.**
 * `PropertyNames`, `Methods` and `EventNames` answer about a *widget*, and a
 * property grid, a palette and a serialiser all need that boundary to hold:
 * `Widget.PropertyNames("Util")` on an ordinary class has to say so, or the grid
 * offers a shape it cannot read. Measured, and both halves of that are
 * load-bearing.
 *
 * What the refusal left with **no way to be asked** is the question a completion
 * engine actually has, which is not *what does a control have* but *what does
 * this name have*: `Timer.After` on a class in
 * rad.js, `Package.Write` on a library class, `QrCode.Encode` on a value class --
 * none of them a widget, all of them public, and none of them reachable. The
 * IDE offered `Timer.` and got **zero** entries for it. The answer is here and
 * not in the IDE because what a class has is the runtime's to say, and a
 * second reader in JavaScript would be a second answer.
 *
 * The name resolves the way `Widget.New` resolves it -- `bta_lookup_global` --
 * so a class of the project and a class of a loaded library both answer.
 *
 * **The walk, and why the boundary is where it is.** Along the prototype chain,
 * stopping at `Object.prototype` as every other walk here does: a function-valued
 * *data* property is a `Method`, an accessor is a `Property` and a getter with no
 * setter a `ReadOnly` -- the name `Widget.Member` gives it and the one that
 * makes a `.form` refuse to load rather than shadow. Up the **constructor** -- a
 * static is a property of the class and not of its prototype -- a function or an
 * accessor is a `Static`, and **only when the name begins with a capital**,
 * because a lower-case one is the class talking to itself: this repository's own
 * convention, and the one `Widget.Methods` already applies.
 */
static void prelude_mark(JSContext *ctx, JSValue out, uint32_t was,
                         uint32_t now, const char *owner, const char *member,
                         bool is_static);

/* The name of the class whose prototype `at` is, or NULL: what a member found
 * there is looked up under in the prelude's index. */
static char *proto_owner(JSContext *ctx, JSValueConst at)
{
    JSValue ctor = JS_GetPropertyStr(ctx, at, "constructor");
    JSValue nm   = JS_IsFunction(ctx, ctor) ? JS_GetPropertyStr(ctx, ctor, "name")
                                            : JS_UNDEFINED;
    char   *out  = NULL;
    if (JS_IsException(ctor) || JS_IsException(nm))
        JS_FreeValue(ctx, JS_GetException(ctx));
    else if (JS_IsString(nm)) {
        const char *c = JS_ToCString(ctx, nm);
        if (c && *c) out = g_strdup(c);
        if (c) JS_FreeCString(ctx, c);
    }
    JS_FreeValue(ctx, nm);
    JS_FreeValue(ctx, ctor);
    return out;
}

static void take_members_of_resolved(JSContext *ctx, JSValueConst klass,
                                     const char *type, bool all, bool own_only,
                                     JSValue out, GPtrArray *names, uint32_t *n)
{
    JSValue proto    = JS_GetPropertyStr(ctx, klass, "prototype");
    bool    is_class = JS_IsObject(proto);

    /* The array is filled in place and the names kept beside it: a `JSValue` is
     * a struct and not a pointer, so a `GPtrArray` of them would be storing a
     * truncated value -- and the names are what the de-duplication needs, which
     * is the one case that is easy to get wrong (a static whose name the
     * instance already has). */

    /* The instance members -- the prototype's own chain for a class, and the
     * object's own keys for a global that is a bag of functions. */
    {
        JSValue at = is_class ? JS_DupValue(ctx, proto) : JS_DupValue(ctx, klass);
        while (JS_IsObject(at) &&
               (is_class ? !JS_IsStrictEqual(ctx, at, bta_object_proto) : true)) {
            char *owner = is_class ? proto_owner(ctx, at) : NULL;
            JSPropertyEnum *tab = NULL;
            uint32_t len = 0;
            if (JS_GetOwnPropertyNames(ctx, &tab, &len, at,
                                       JS_GPN_STRING_MASK) == 0) {
                for (uint32_t i = 0; i < len; i++) {
                    JSPropertyDescriptor d;
                    /* A property whose read throws -- a lazily built builtin -- is
                     * skipped with its exception consumed, not left for whoever asks
                     * next. */
                    int got = JS_GetOwnProperty(ctx, &d, at, tab[i].atom);
                    if (got < 0) JS_FreeValue(ctx, JS_GetException(ctx));
                    if (got != 1) continue;
                    const char *nm = JS_AtomToCString(ctx, tab[i].atom);
                    /* The convention, and it is the same one the statics get:
                     * a capital initial is public, a lower-case one is the class
                     * talking to itself. It is what keeps rad.js's own helpers
                     * (`fire`, `ticking`) and the runtime's bookkeeping
                     * (`__children`, `__menus`) out of a list whose whole
                     * purpose is what a caller may write. */
                    /* A renamed property's refusal is no member: it is
                     * never offered, listed or documented. */
                    if (nm && *nm && (all || g_ascii_isupper(nm[0])) &&
                        !g_str_equal(nm, "constructor") &&
                        !bta_is_retired_accessor(ctx, d.getter, d.setter)) {
                        uint32_t was = *n;
                        if (JS_IsFunction(ctx, d.value)) {
                            char *sig = declared_signature(ctx, at, type, nm);
                            take_fn_sig(ctx, out, names, n, nm, "Method",
                                        d.value, sig);
                            g_free(sig);
                            mark_decl(ctx, out, was, *n,
                                      declared_entry(ctx, at, type, nm,
                                                     BTA_SIG_METHOD));
                            mark_native(ctx, out, was, *n,
                                        fn_is_native(ctx, d.value));
                            if (!fn_is_native(ctx, d.value))
                                prelude_mark(ctx, out, was, *n,
                                             is_class ? owner : type, nm, !is_class);
                        }
                        /* A getter with no setter is `ReadOnly`, the word
                         * `Widget.Member` gives the same name -- one class, one
                         * answer, whichever verb is asked. */
                        else if (JS_IsFunction(ctx, d.getter) &&
                                 !JS_IsFunction(ctx, d.setter))
                            take(ctx, out, names, n, nm, "ReadOnly");
                        else if (JS_IsFunction(ctx, d.setter))
                            take(ctx, out, names, n, nm, "Property");
                        if (!JS_IsFunction(ctx, d.value))
                            mark_decl(ctx, out, was, *n,
                                      declared_entry(ctx, at, type, nm,
                                                     BTA_SIG_PROPERTY));
                        if (!JS_IsFunction(ctx, d.value))
                            mark_native(ctx, out, was, *n,
                                        fn_is_native(ctx, d.getter) ||
                                        fn_is_native(ctx, d.setter));
                        if (!JS_IsFunction(ctx, d.value) &&
                            !fn_is_native(ctx, d.getter) &&
                            !fn_is_native(ctx, d.setter))
                            prelude_mark(ctx, out, was, *n,
                                         is_class ? owner : type, nm, !is_class);
                    }
                    if (nm) JS_FreeCString(ctx, nm);
                    JS_FreeValue(ctx, d.value);
                    JS_FreeValue(ctx, d.getter);
                    JS_FreeValue(ctx, d.setter);
                }
                JS_FreePropertyEnum(ctx, tab, len);
            }
            g_free(owner);
            /* **What the class itself declares** is one step of the chain, and
             * the statics below are its own by construction.  A page of the
             * reference documents exactly this, since what it inherits is
             * documented where it is declared. */
            if (own_only)
                break;
            JSValue parent = JS_GetPrototype(ctx, at);
            JS_FreeValue(ctx, at);
            at = parent;
        }
        JS_FreeValue(ctx, at);
    }

    /* The statics, off the constructor, capitals only -- and there is no
     * constructor on a global that is a bag of functions. */
    if (is_class) {
        JSPropertyEnum *tab = NULL;
        uint32_t len = 0;
        if (JS_GetOwnPropertyNames(ctx, &tab, &len, klass,
                                   JS_GPN_STRING_MASK) == 0) {
            for (uint32_t i = 0; i < len; i++) {
                JSPropertyDescriptor d;
                /* A property whose read throws -- a lazily built builtin -- is
                 * skipped with its exception consumed, not left for whoever asks
                 * next. */
                int got = JS_GetOwnProperty(ctx, &d, klass, tab[i].atom);
                if (got < 0) JS_FreeValue(ctx, JS_GetException(ctx));
                if (got != 1) continue;
                const char *nm = JS_AtomToCString(ctx, tab[i].atom);
                if (nm && *nm && (all || g_ascii_isupper(nm[0])) &&
                    !g_str_equal(nm, "prototype") && !g_str_equal(nm, "name") &&
                    !g_str_equal(nm, "length")) {
                    /* A static answers under the class's own name: the
                     * extractor names `Widget.New` after the constructor the
                     * statics are set on. */
                    uint32_t was = *n;
                    if (JS_IsFunction(ctx, d.value))
                        take_fn_sig(ctx, out, names, n, nm, "Static", d.value,
                                    type ? signature_for(type, nm, false) : NULL);
                    else if (JS_IsFunction(ctx, d.getter) ||
                             JS_IsFunction(ctx, d.setter))
                        take(ctx, out, names, n, nm, "Static");
                    mark_decl(ctx, out, was, *n,
                              type ? entry_for(type, nm,
                                               JS_IsFunction(ctx, d.value)
                                               ? BTA_SIG_METHOD : BTA_SIG_PROPERTY)
                                   : NULL);
                    mark_native(ctx, out, was, *n,
                                fn_is_native(ctx, d.value) ||
                                fn_is_native(ctx, d.getter));
                    if (type && !fn_is_native(ctx, d.value) &&
                        !fn_is_native(ctx, d.getter))
                        prelude_mark(ctx, out, was, *n, type, nm, true);
                }
                if (nm) JS_FreeCString(ctx, nm);
                JS_FreeValue(ctx, d.value);
                JS_FreeValue(ctx, d.getter);
                JS_FreeValue(ctx, d.setter);
            }
            JS_FreePropertyEnum(ctx, tab, len);
        }
    }

    JS_FreeValue(ctx, proto);
}

/* An array's length, read the one way.  A `char **` that answers NULL is an
 * empty list and not a failure, so a caller does not have to ask twice. */
static uint32_t array_length(JSContext *ctx, JSValueConst arr)
{
    JSValue  lenv = JS_GetPropertyStr(ctx, arr, "length");
    uint32_t l = 0;

    if (JS_ToUint32(ctx, &l, lenv) != 0)
        l = 0;
    JS_FreeValue(ctx, lenv);
    return l;
}

static char **out_empty(void)
{
    return g_new0(char *, 1);
}

/* What a set of sources declares: class name -> its base class and its own
 * public members.  The key is the reason there is a struct rather than two
 * tables: a class and its base have to travel together, because the walk below
 * follows one to the other. */
/* One declared member: its name, **what kind of thing it is**, and its
 * parameter list.  The kind is not decoration: a getter and a plain function
 * reach the parser as a method of the same name, and `Name: T` and `Name(): T`
 * are different declarations. */
typedef struct {
    char *name;
    char *kind;
    char *params;
    char *doc;       /* what its JSDoc comment says, or NULL */
    char *returns;   /* the type after its `@returns`, or NULL */
    char *options;   /* the keys its `@options` names, "A, B", or NULL */
} DeclMember;

static void decl_member_free(gpointer data)
{
    DeclMember *m = data;
    g_free(m->name);
    g_free(m->kind);
    g_free(m->params);
    g_free(m->doc);
    g_free(m->returns);
    g_free(m->options);
    g_free(m);
}

/*
 * One event a source declares.  There is no `static` field behind it: an event
 * is raised and not defined, so the raise is the declaration -- see the scan
 * below -- and `static Events` is read only for the order.
 */
typedef struct {
    char *name;
    char *params;   /* `"(series, at, value)"`, from the comment, or NULL */
    char *doc;      /* the description after the signature line, or NULL */
} DeclEvent;

static void decl_event_free(gpointer data)
{
    DeclEvent *e = data;
    g_free(e->name);
    g_free(e->params);
    g_free(e->doc);
    g_free(e);
}

typedef struct {
    char      *name;      /* its own, so a walk can ask what this entry is *for* */
    char      *base;
    GPtrArray *members;   /* DeclMember *, capitals only, the runtime's convention */
    GPtrArray *events;    /* DeclEvent *, own events in the order they are offered */
} DeclClass;

static void decl_class_free(gpointer data)
{
    DeclClass *d = data;
    g_free(d->name);
    g_free(d->base);
    g_ptr_array_free(d->members, TRUE);
    g_ptr_array_free(d->events, TRUE);
    g_free(d);
}

static DeclClass *decl_class_get(GHashTable *index, const char *name)
{
    DeclClass *d = g_hash_table_lookup(index, name);
    if (d)
        return d;
    d = g_new0(DeclClass, 1);
    d->name    = g_strdup(name);
    d->members = g_ptr_array_new_with_free_func(decl_member_free);
    d->events  = g_ptr_array_new_with_free_func(decl_event_free);
    g_hash_table_insert(index, g_strdup(name), d);
    return d;
}

/* One of the list-of-texts options read, or refused.  **Every entry is
 * converted before any of it is parsed**, which is the rule every other verb
 * that fills something follows: a refusal leaves the answer not built rather
 * than half of it. */
static char **texts_arg(JSContext *ctx, JSValueConst options, const char *who,
                        const char *key, bool *refused)
{
    JSValue   arr;
    uint32_t  len, i, n = 0;
    char    **out;

    *refused = false;
    if (JS_IsUndefined(options) || JS_IsNull(options))
        return NULL;

    arr = JS_GetPropertyStr(ctx, options, key);
    if (JS_IsException(arr)) {
        *refused = true;
        return NULL;
    }
    if (JS_IsUndefined(arr) || JS_IsNull(arr)) {
        JS_FreeValue(ctx, arr);
        return NULL;
    }
    if (!JS_IsArray(arr)) {
        JS_FreeValue(ctx, arr);
        JS_ThrowTypeError(ctx, "%s: %s must be an array of source texts", who, key);
        *refused = true;
        return NULL;
    }

    len = array_length(ctx, arr);
    if (len == 0) {
        JS_FreeValue(ctx, arr);
        return out_empty();
    }

    out = g_new0(char *, len + 1);
    for (i = 0; i < len; i++) {
        JSValue  item = JS_GetPropertyUint32(ctx, arr, i);
        /* **A source is text and a non-string is refused**, which is this
         * file's rule about conversions and not a new one: `JS_ToCString`
         * converts anything, so `Sources: [5]` would become the source `"5"`
         * and `Sources: [SomeClass]` the text `"function SomeClass()..."` --
         * both parsing to nothing and both answering "this class declares
         * nothing" as though the caller had said so. */
        const char *text = NULL;
        if (!JS_IsString(item))
            JS_ThrowTypeError(ctx, "%s: %s[%u] is not a source text", who, key, i);
        else
            text = JS_ToCString(ctx, item);
        JS_FreeValue(ctx, item);
        if (!text) {
            guint k;
            for (k = 0; k < n; k++) g_free(out[k]);
            g_free(out);
            JS_FreeValue(ctx, arr);
            *refused = true;
            return NULL;
        }
        out[n++] = g_strdup(text);
        JS_FreeCString(ctx, text);
    }
    JS_FreeValue(ctx, arr);
    return out;
}

/* The `{ Forms: [...] }` option, and the children it names.
 *
 * **A child of a `.form` is an own property of the *instance*, and that is the
 * whole reason it is invisible.** The loader assigns each node by name onto the
 * form it is building, so `Confirm.BtnAccept` exists at runtime -- the library's
 * own code does `dlg.BtnAccept.Text = ...` -- and the walk every one of these
 * verbs does is over the **prototype chain**, where an own property is not. So
 * the name was missing from the completion, and from the generated declarations,
 * which is a name that does not exist as far as an editor is concerned.
 *
 * **The `.form` is the only place that knows them**, and reading it needs no
 * display: `JS_ParseJSON` and a walk of `children`, which is what the loader
 * itself does with the same file. Nothing is built, nothing is realised, and the
 * answer is a name and nothing else.
 *
 * **Only the name, and only the immediate child.** A child's own members are a
 * hop away -- `Confirm.BtnAccept.Text` -- and a completion after one dot offers
 * `BtnAccept`, not `Text`; flattening the subtree would answer a question
 * nobody asked. The child *type* is read and not used, which is worth saying
 * because it is the thing a reader expects to see consumed: the node's type is
 * the control's, and a control's members are `Widget.Members(control)`'s job,
 * not this one's.
 */
static GPtrArray *form_children_of(JSContext *ctx, const char *form_text,
                                   const char *class_name)
{
    JSValue     root, kids, cls;
    GPtrArray  *out = g_ptr_array_new();
    uint32_t    len = 0, i;

    root = JS_ParseJSON(ctx, form_text, strlen(form_text), "<form>");
    if (JS_IsException(root)) {
        /* A `.form` that does not parse is the loader's complaint, not this
         * verb's, and a completion must not refuse a class over a file the
         * designer has half typed. */
        JS_FreeValue(ctx, JS_GetException(ctx));
        g_ptr_array_free(out, TRUE);
        return NULL;
    }
    if (!JS_IsObject(root)) {
        JS_FreeValue(ctx, root);
        return NULL;
    }

    /* **The pairing is the form's own `class`, and not the file's name.** A
     * `.form` may be named after something else -- a component declared in a
     * file called `Widgets.js` has `Widgets.form` -- so the name of the file is
     * not an answer, and the key is what the loader itself reads. */
    cls = JS_GetPropertyStr(ctx, root, "class");
    {
        const char *c = JS_ToCString(ctx, cls);
        bool match = c && g_str_equal(c, class_name);
        if (c) JS_FreeCString(ctx, c);
        JS_FreeValue(ctx, cls);
        if (!match) {
            JS_FreeValue(ctx, root);
            return NULL;
        }
    }

    kids = JS_GetPropertyStr(ctx, root, "children");
    if (JS_IsException(kids)) {
        JS_FreeValue(ctx, JS_GetException(ctx));
        JS_FreeValue(ctx, root);
        return NULL;
    }
    len = array_length(ctx, kids);

    for (i = 0; i < len; i++) {
        JSValue  node  = JS_GetPropertyUint32(ctx, kids, i);
        JSValue  nv    = JS_GetPropertyStr(ctx, node, "name");
        const char *nm = JS_ToCString(ctx, nv);
        JS_FreeValue(ctx, nv);
        /* **The same convention the other two readers apply, and it is the one
         * that has been wrong twice in this file**: a lower-case name is the
         * class talking to itself, so a child called `row` is not a member a
         * caller may write and is not offered. */
        if (nm && *nm && g_ascii_isupper(nm[0]))
            g_ptr_array_add(out, g_strdup(nm));
        if (nm) JS_FreeCString(ctx, nm);
        JS_FreeValue(ctx, node);
    }

    JS_FreeValue(ctx, kids);
    JS_FreeValue(ctx, root);
    return out;
}

/* A symbol's `Options` (from `Source.Symbols`) as "A, B", or NULL. */
static char *symbol_options(JSContext *ctx, JSValueConst sym)
{
    JSValue  ov = JS_GetPropertyStr(ctx, sym, "Options");
    GString *out = NULL;
    uint32_t len = 0;
    if (JS_IsArray(ov)) {
        JSValue lv = JS_GetPropertyStr(ctx, ov, "length");
        JS_ToUint32(ctx, &len, lv);
        JS_FreeValue(ctx, lv);
    }
    for (uint32_t i = 0; i < len; i++) {
        JSValue     v = JS_GetPropertyUint32(ctx, ov, i);
        const char *c = JS_ToCString(ctx, v);
        if (c && *c) {
            if (!out) out = g_string_new(NULL);
            else g_string_append(out, ", ");
            g_string_append(out, c);
        }
        if (c) JS_FreeCString(ctx, c);
        JS_FreeValue(ctx, v);
    }
    JS_FreeValue(ctx, ov);
    return out ? g_string_free(out, false) : NULL;
}

/* One member the parser reported, in the vocabulary a loaded class answers
 * with.  **An accessor is two reports and one member**: `get X` alone is
 * `ReadOnly`, a `set X` beside it makes it a `Property`, which is what
 * `take_members_of_resolved` says of the same class once it is loaded.  A
 * property carries no parameter list -- the parser hands a getter `()`, and a
 * `Signature` on a property would read as a method.  An accessor of the class
 * itself is a `Static` with nothing known about arguments, the answer the
 * loaded walk gives a static accessor. */
static void decl_add_member(DeclClass *d, const char *name, const char *kind,
                            const char *params, const char *doc,
                            const char *returns, const char *options)
{
    bool getter = g_str_equal(kind, "Getter");
    bool setter = g_str_equal(kind, "Setter");
    bool accessor = getter || setter;
    bool static_accessor = g_str_equal(kind, "StaticGetter") ||
                           g_str_equal(kind, "StaticSetter");

    for (guint i = 0; i < d->members->len; i++) {
        DeclMember *m = g_ptr_array_index(d->members, i);
        if (!g_str_equal(m->name, name))
            continue;
        /* The other half of an accessor already listed -- and its
         * documentation, when the half that came first had none. */
        if (accessor && (g_str_equal(m->kind, "ReadOnly") ||
                         g_str_equal(m->kind, "Property"))) {
            g_free(m->kind);
            m->kind = g_strdup("Property");
        }
        if (!m->doc && doc && *doc) m->doc = g_strdup(doc);
        if (!m->returns && returns && *returns) m->returns = g_strdup(returns);
        if (!m->options && options && *options) m->options = g_strdup(options);
        return;
    }

    DeclMember *m = g_new0(DeclMember, 1);
    m->name   = g_strdup(name);
    m->kind   = g_strdup(getter ? "ReadOnly"
                         : setter ? "Property"
                         : (static_accessor || g_str_equal(kind, "Static"))
                           ? "Static" : "Method");
    m->params = g_strdup((accessor || static_accessor || !params) ? "" : params);
    m->doc     = doc && *doc ? g_strdup(doc) : NULL;
    m->returns = returns && *returns ? g_strdup(returns) : NULL;
    m->options = options && *options ? g_strdup(options) : NULL;
    g_ptr_array_add(d->members, m);
}

/* ------------------------------------------------------------------------
 * The events a source declares.
 *
 * An event is raised and not defined, so the raise is the declaration that
 * cannot be forgotten: `this.Emit("Select", ...)`.  A class this process never
 * runs is read from its sources, and this is where `Widget.EventNames`,
 * `EventSignature` and `EventDoc` get their answer for it -- the same bargain
 * `extract_signatures.cmake` makes with the C side: a signature comment, in
 * the same spelling, on the line above the call:
 *
 *     Name(params)
 *       what it is for
 *     this.Emit("Name", ...)
 *
 * **`static Events` is not required and is not what names are read from**: an
 * event exists because something emits it.  The static keeps its own job --
 * the order, and which event a double click writes -- and where it is there,
 * its order is the one offered, with anything else the class raises appended
 * in source order.
 * ---------------------------------------------------------------------- */

typedef struct {
    int   line;      /* 1-based, as the parser reports lines */
    char *name;
} DeclPos;

static void decl_pos_free(gpointer data)
{
    DeclPos *p = data;
    g_free(p->name);
    g_free(p);
}

/* A block comment the scan walked past, kept whole so the comments directly
 * above a declaration can be read back when it arrives. */
typedef struct {
    char *text;      /* what was between the delimiters */
    int   begin;
    int   end;       /* one past the closing delimiter */
} DeclComment;

static void decl_comment_free(gpointer data)
{
    DeclComment *c = data;
    g_free(c->text);
    g_free(c);
}

/* Which class a line is inside: the last one declared at or above it.  A class
 * body is contiguous, so this is exact -- and it is why the scan is given the
 * classes the same source was parsed for. */
static const char *decl_owner_at(GPtrArray *classes, int line)
{
    const char *found = NULL;

    for (guint i = 0; i < classes->len; i++) {
        DeclPos *p = g_ptr_array_index(classes, i);
        if (p->line > line)
            break;
        found = p->name;
    }
    return found;
}

/* Whether a comment is the one over a call: nothing between them but
 * whitespace, and no blank line.  A `//` in the gap is not whitespace and ends
 * the adjacency, which is what keeps a comment about something else from
 * silently becoming the event's description. */
static bool decl_gap_adjacent(const char *text, int from, int to)
{
    int newlines = 0;

    for (int i = from; i < to; i++) {
        if (text[i] == '\n') {
            if (++newlines > 1)
                return false;
        } else if (!g_ascii_isspace(text[i])) {
            return false;
        }
    }
    return from <= to;
}

/* The run of comments a declaration carries: each one adjacent to the next and
 * the last adjacent to the declaration.  A blank line ends the run, which is
 * what lets an unrelated note sit above without being read as a signature. */
static GPtrArray *decl_comment_run(GPtrArray *comments, const char *text,
                                   int at)
{
    GPtrArray *run = g_ptr_array_new();
    int        to  = at;

    for (int i = (int) comments->len - 1; i >= 0; i--) {
        DeclComment *c = g_ptr_array_index(comments, i);
        if (!decl_gap_adjacent(text, c->end, to))
            break;
        g_ptr_array_add(run, c);
        to = c->begin;
    }
    /* Back into source order. */
    for (guint i = 0, j = run->len ? run->len - 1 : 0; i < j; i++, j--) {
        gpointer a = g_ptr_array_index(run, i);
        g_ptr_array_index(run, i) = g_ptr_array_index(run, j);
        g_ptr_array_index(run, j) = a;
    }
    return run;
}

static bool decl_names_has(GPtrArray *names, const char *name)
{
    for (guint i = 0; names && i < names->len; i++)
        if (g_str_equal(g_ptr_array_index(names, i), name))
            return true;
    return false;
}

/*
 * Whether a `/` opens a regular expression rather than dividing.
 *
 * **This scanner has to know, and the reason is a pattern holding a quote.** A
 * markdown table's fence pattern is `/^ {0,3}(```+|~~~+)...\s*([^`]*)$/`, and
 * reading its first backtick as a template literal puts the rest of the file
 * inside a string: `Scroll` was not raised, the declared order was not read,
 * and the file's own events came back in the wrong order with no descriptions.
 * The test is the one every lexer uses -- an expression cannot end where the
 * previous significant character is, so a `=` or a `(` before the slash means
 * a pattern and a letter means division.
 */
static bool decl_regex_starts(const char *text, int at)
{
    static const char *const words[] = {
        "return", "typeof", "case", "in", "of", "new", "delete", "void",
        "do", "else", "instanceof", "yield", "throw", NULL
    };
    int j = at - 1;

    while (j >= 0 && g_ascii_isspace(text[j])) j--;
    if (j < 0)
        return true;
    if (strchr("(,=:[!&|?{};+-*%<>^~", text[j]))
        return true;

    for (int i = 0; words[i]; i++) {
        int wl = (int) strlen(words[i]);
        if (j + 1 < wl || strncmp(text + j + 1 - wl, words[i], wl))
            continue;
        int p = j - wl;
        if (p < 0 || (!g_ascii_isalnum(text[p]) && text[p] != '_' &&
                      text[p] != '$'))
            return true;
    }
    return false;
}

/* Past a regular expression, or `at + 1` when this is not one after all -- an
 * unterminated one on its line is a division. */
static int decl_skip_regex(const char *text, int len, int at)
{
    int  i        = at + 1;
    bool in_class = false;

    while (i < len) {
        char c = text[i];

        if (c == '\n')
            return at + 1;
        if (c == '\\' && i + 1 < len) {
            i += 2;
            continue;
        }
        if (c == '[')
            in_class = true;
        else if (c == ']')
            in_class = false;
        else if (c == '/' && !in_class) {
            i++;
            while (i < len && g_ascii_isalpha(text[i])) i++;
            return i;
        }
        i++;
    }
    return at + 1;
}

/* The name of an `Emit("...")` whose word ends at `at`, or NULL when what
 * follows is not a literal: a name built at run time is not a declaration this
 * can see, and a call inside a comment or a string never reaches here (the
 * scan skips both). */
static char *decl_emit_name(const char *text, int len, int at)
{
    int i = at;

    while (i < len && g_ascii_isspace(text[i])) i++;
    if (i >= len || text[i] != '(') return NULL;
    i++;
    while (i < len && g_ascii_isspace(text[i])) i++;
    if (i >= len || (text[i] != '"' && text[i] != '\'')) return NULL;

    char quote = text[i++];
    int  start = i;
    while (i < len && text[i] != quote && text[i] != '\n') i++;
    if (i >= len || text[i] != quote || i == start) return NULL;
    return g_strndup(text + start, i - start);
}

/*
 * A signature comment, as the C side spells it: `Name(params)` on its first
 * non-blank line, the description after it.  Wrapped lines are one paragraph
 * and a blank line is a paragraph break -- the shape the extractor keeps, so a
 * description reads the same on either side of the line.
 *
 * **A comment that does not open with a name and a parameter list yields
 * nothing**, and it is the list of declared events that decides whether the
 * name is one -- so a note about anything else can sit beside the block
 * without being read as a signature.  The `*` a JSDoc comment opens with, and
 * the one each continuation line carries, is dropped before a line is looked
 * at.
 */
static void decl_comment_parse(const char *comment, char **name,
                               char **params, char **doc)
{
    char    **lines = g_strsplit(comment, "\n", -1);
    GString  *text  = g_string_new(NULL);
    char     *found = NULL;

    *name   = NULL;
    *params = NULL;
    *doc    = NULL;

    for (int i = 0; lines[i]; i++) {
        char *line = lines[i];

        while (g_ascii_isspace(*line)) line++;
        if (*line == '*') {
            line++;
            while (g_ascii_isspace(*line)) line++;
        }
        g_strchomp(line);

        if (!found) {
            const char *open = strchr(line, '(');
            if (!*line)
                continue;                    /* `/ **` and the blank lines */
            if (!open || open == line) {
                g_string_free(text, TRUE);
                g_strfreev(lines);
                return;                      /* not a signature comment */
            }
            const char *close = strrchr(open, ')');
            if (!close) {
                g_string_free(text, TRUE);
                g_strfreev(lines);
                return;
            }
            found   = g_strndup(line, open - line);
            *params = g_strndup(open, close - open + 1);
            continue;
        }

        if (!*line)
            g_string_append_c(text, '\n');
        else if (text->len == 0 || text->str[text->len - 1] == '\n')
            g_string_append(text, line);
        else {
            g_string_append_c(text, ' ');
            g_string_append(text, line);
        }
    }

    if (found) {
        *name = found;
        g_strchomp(text->str);       /* the blank line before the closing mark */
        if (text->len)
            *doc = g_strdup(text->str);
    } else {
        g_free(*params);
        *params = NULL;
    }
    g_string_free(text, TRUE);
    g_strfreev(lines);
}

/* The names `static Events = [...]` lists, in that order, or NULL.  Only
 * string entries: an array built some other way has no order to offer, and the
 * raises name the events anyway. */
static GPtrArray *decl_static_events(const char *text, int len, int at)
{
    int i = at;

    while (i < len && g_ascii_isspace(text[i])) i++;
    if (i + 6 > len || strncmp(text + i, "Events", 6)) return NULL;
    i += 6;
    while (i < len && g_ascii_isspace(text[i])) i++;
    if (i >= len || text[i] != '=') return NULL;
    i++;
    while (i < len && g_ascii_isspace(text[i])) i++;
    if (i >= len || text[i] != '[') return NULL;
    i++;

    GPtrArray *out = g_ptr_array_new_with_free_func(g_free);

    while (i < len) {
        while (i < len && g_ascii_isspace(text[i])) i++;
        if (i < len && text[i] == ']')
            break;
        if (i >= len || (text[i] != '"' && text[i] != '\'')) {
            g_ptr_array_free(out, TRUE);
            return NULL;
        }
        char quote = text[i++];
        int  start = i;
        while (i < len && text[i] != quote && text[i] != '\n') i++;
        if (i >= len || text[i] != quote) {
            g_ptr_array_free(out, TRUE);
            return NULL;
        }
        g_ptr_array_add(out, g_strndup(text + start, i - start));
        i++;
        while (i < len && (g_ascii_isspace(text[i]) || text[i] == ',')) i++;
    }
    return out;
}

static void decl_event_array_free(gpointer data)
{
    g_ptr_array_free(data, TRUE);
}

/* One class's raises, in source order: a hash by name would lose the order,
 * and the order is half of what `EventNames` answers. */
static GPtrArray *decl_events_for(GHashTable *found, const char *owner)
{
    GPtrArray *arr = g_hash_table_lookup(found, owner);

    if (arr)
        return arr;
    arr = g_ptr_array_new_with_free_func(decl_event_free);
    g_hash_table_insert(found, g_strdup(owner), arr);
    return arr;
}

static DeclEvent *decl_event_named(GPtrArray *arr, const char *name)
{
    for (guint i = 0; arr && i < arr->len; i++) {
        DeclEvent *e = g_ptr_array_index(arr, i);
        if (g_str_equal(e->name, name))
            return e;
    }
    return NULL;
}

/* **The first raise that carries a comment is the description**, so one
 * documented raise is enough however many there are; a later comment fills
 * what an earlier raise left unsaid, and never overwrites it. */
static void decl_event_take(GHashTable *found, const char *owner,
                            const char *name, const char *params,
                            const char *doc)
{
    GPtrArray *arr = decl_events_for(found, owner);
    DeclEvent *e   = decl_event_named(arr, name);

    if (!e) {
        e = g_new0(DeclEvent, 1);
        e->name = g_strdup(name);
        g_ptr_array_add(arr, e);
    }
    if (!e->params && params && *params) e->params = g_strdup(params);
    if (!e->doc && doc && *doc)          e->doc    = g_strdup(doc);
}

/* The order one class offers its events in: what `static Events` lists, then
 * whatever else it raises, in source order.  Every element of `emits` ends up
 * in `d->events`, so the caller may free the array without its elements. */
static void decl_events_apply(DeclClass *d, GPtrArray *emits, GPtrArray *names)
{
    GPtrArray *taken = g_ptr_array_new();

    for (guint i = 0; names && i < names->len; i++) {
        const char *name = g_ptr_array_index(names, i);
        DeclEvent  *e    = decl_event_named(emits, name);
        if (e)
            g_ptr_array_add(taken, e);
        else {
            e = g_new0(DeclEvent, 1);
            e->name = g_strdup(name);
        }
        g_ptr_array_add(d->events, e);
    }
    for (guint i = 0; emits && i < emits->len; i++) {
        DeclEvent *e = g_ptr_array_index(emits, i);
        if (!g_ptr_array_find(taken, e, NULL))
            g_ptr_array_add(d->events, e);
    }
    g_ptr_array_free(taken, TRUE);
}

/*
 * One source, read for what its classes raise.
 *
 * `classes` are the class name and line the parser reported for this same
 * text, so an `Emit` can be attributed to the body it sits in.  Every `Emit`
 * and every `static Events` is read outside comments and strings, which is why
 * this is a walk rather than a regular expression: a string holding the word
 * `Emit(` is not an event.
 */
static void decl_events_scan(GHashTable *index, const char *text,
                             GPtrArray *classes)
{
    GHashTable *found    = g_hash_table_new_full(g_str_hash, g_str_equal,
                                                 g_free, NULL);
    GHashTable *declared = g_hash_table_new_full(g_str_hash, g_str_equal,
                                                 g_free, decl_event_array_free);
    GPtrArray  *comments = g_ptr_array_new_with_free_func(decl_comment_free);
    int         line     = 1;
    int         len      = (int) strlen(text);

    for (int i = 0; i < len; ) {
        char c = text[i];

        if (c == '\n') {
            line++;
            i++;
            continue;
        }
        if (c == '/' && i + 1 < len && text[i + 1] == '/') {
            while (i < len && text[i] != '\n') i++;
            continue;
        }
        if (c == '/' && i + 1 < len && text[i + 1] == '*') {
            DeclComment *cm = g_new0(DeclComment, 1);
            GString     *s  = g_string_new(NULL);

            cm->begin = i;
            i += 2;
            while (i < len && !(text[i] == '*' && i + 1 < len &&
                                text[i + 1] == '/')) {
                if (text[i] == '\n') line++;
                g_string_append_c(s, text[i++]);
            }
            if (i < len) i += 2;
            cm->text = g_string_free(s, FALSE);
            cm->end  = i;
            g_ptr_array_add(comments, cm);
            continue;
        }
        if (c == '/' && decl_regex_starts(text, i)) {
            int after = decl_skip_regex(text, len, i);
            if (after > i + 1) {
                i = after;
                continue;
            }
        }
        if (c == '"' || c == '\'' || c == '`') {
            char quote = c;
            i++;
            while (i < len && text[i] != quote) {
                if (text[i] == '\\' && i + 1 < len) {
                    if (text[i + 1] == '\n') line++;
                    i += 2;
                    continue;
                }
                if (text[i] == '\n') line++;
                i++;
            }
            if (i < len) i++;
            continue;
        }
        if (g_ascii_isalpha(c) || c == '_' || c == '$') {
            int  w      = i;
            bool prev   = w > 0 && (g_ascii_isalnum(text[w - 1]) ||
                                    text[w - 1] == '_' || text[w - 1] == '$');
            while (i < len && (g_ascii_isalnum(text[i]) || text[i] == '_' ||
                               text[i] == '$'))
                i++;
            int wl = i - w;

            if (!prev && wl == 4 && !memcmp(text + w, "Emit", 4)) {
                char *name = decl_emit_name(text, len, i);
                if (name) {
                    const char *owner = decl_owner_at(classes, line);
                    if (owner)
                        decl_event_take(found, owner, name, NULL, NULL);
                    g_free(name);
                }
            } else if (!prev && wl == 6 && !memcmp(text + w, "static", 6)) {
                GPtrArray *names = decl_static_events(text, len, i);
                if (names) {
                    const char *owner = decl_owner_at(classes, line);
                    if (owner) {
                        /* **The comments directly above the list are the
                         * events' signatures**, which is where the C side
                         * writes them too -- above the row that declares the
                         * events, and not above a call that raises one: a
                         * raise sits inside a method, three tokens after the
                         * comment's end. */
                        GPtrArray *run = decl_comment_run(comments, text, w);

                        for (guint j = 0; j < run->len; j++) {
                            DeclComment *cm     = g_ptr_array_index(run, j);
                            char        *cname  = NULL;
                            char        *params = NULL;
                            char        *doc    = NULL;

                            decl_comment_parse(cm->text, &cname, &params, &doc);
                            if (cname && decl_names_has(names, cname))
                                decl_event_take(found, owner, cname, params, doc);
                            g_free(cname);
                            g_free(params);
                            g_free(doc);
                        }
                        g_ptr_array_free(run, TRUE);

                        if (!g_hash_table_contains(declared, owner))
                            g_hash_table_insert(declared, g_strdup(owner), names);
                        else
                            g_ptr_array_free(names, TRUE);
                    } else {
                        g_ptr_array_free(names, TRUE);
                    }
                }
            }
            continue;
        }
        i++;
    }
    g_ptr_array_free(comments, TRUE);

    /* The classes that raised something. */
    GHashTableIter it;
    gpointer       key, val;

    g_hash_table_iter_init(&it, found);
    while (g_hash_table_iter_next(&it, &key, &val)) {
        GPtrArray *emits = val;
        DeclClass *d     = g_hash_table_lookup(index, key);
        GPtrArray *names = g_hash_table_lookup(declared, key);

        if (d) {
            /* The elements moved to the class, so the array it came in is
             * emptied of its ownership and freed with the table. */
            decl_events_apply(d, emits, names);
            g_ptr_array_set_free_func(emits, NULL);
        }
    }

    /* And the classes that only listed theirs. */
    g_hash_table_iter_init(&it, declared);
    while (g_hash_table_iter_next(&it, &key, &val)) {
        if (g_hash_table_contains(found, key))
            continue;
        DeclClass *d = g_hash_table_lookup(index, key);
        if (d)
            decl_events_apply(d, NULL, val);
    }

    g_hash_table_destroy(found);
    g_hash_table_destroy(declared);
}

static GHashTable *decl_index_build(JSContext *ctx, char **sources, int count)
{
    GHashTable *index = g_hash_table_new_full(g_str_hash, g_str_equal,
                                              g_free, decl_class_free);

    for (int i = 0; i < count; i++) {
        JSValue   list      = bta_symbols(ctx, sources[i]);
        uint32_t  len       = array_length(ctx, list);
        uint32_t  k;
        /* Where each class starts, so the event scan can attribute a raise to
         * the body it is in.  It is the parser's own answer and not a second
         * reading of the text. */
        GPtrArray *positions = g_ptr_array_new_with_free_func(decl_pos_free);

        for (k = 0; k < len; k++) {
            JSValue  sym = JS_GetPropertyUint32(ctx, list, k);
            JSValue  nm  = JS_GetPropertyStr(ctx, sym, "Name");
            const char *name = JS_ToCString(ctx, nm);
            JS_FreeValue(ctx, nm);
            if (!name) { JS_FreeValue(ctx, JS_GetException(ctx)); JS_FreeValue(ctx, sym); continue; }

            JSValue  kindv = JS_GetPropertyStr(ctx, sym, "Kind");
            const char *kind = JS_ToCString(ctx, kindv);
            JS_FreeValue(ctx, kindv);
            if (!kind) { JS_FreeValue(ctx, JS_GetException(ctx)); JS_FreeCString(ctx, name); JS_FreeValue(ctx, sym); continue; }

            if (g_str_equal(kind, "Class")) {
                JSValue  supv = JS_GetPropertyStr(ctx, sym, "Super");
                const char *sup = JS_ToCString(ctx, supv);
                JS_FreeValue(ctx, supv);
                if (sup) {
                    DeclClass *d = decl_class_get(index, name);
                    if (*sup && !d->base) d->base = g_strdup(sup);
                    JS_FreeCString(ctx, sup);
                } else {
                    JS_FreeValue(ctx, JS_GetException(ctx));
                }

                JSValue  lv = JS_GetPropertyStr(ctx, sym, "Line");
                int32_t  ln = 0;
                if (JS_ToInt32(ctx, &ln, lv))
                    ln = 0;
                JS_FreeValue(ctx, lv);
                DeclPos *p = g_new0(DeclPos, 1);
                p->line = ln;
                p->name = g_strdup(name);
                g_ptr_array_add(positions, p);
            } else if (g_str_equal(kind, "Method") ||
                       g_str_equal(kind, "Static") ||
                       g_str_equal(kind, "Getter") ||
                       g_str_equal(kind, "Setter") ||
                       g_str_equal(kind, "StaticGetter") ||
                       g_str_equal(kind, "StaticSetter")) {
                /* A member's `Parent` is the class it was declared in, so a base
                 * class's members land on that class and are offered to the class
                 * that extends it.
                 *
                 * **The four kinds are one answer to four questions**, and they
                 * were one answer until the parser learned to tell them apart: a
                 * `get X` is a property, a `static Y()` is a property of the
                 * class and not of an instance, and a member list that cannot say
                 * which is offering a caller something it cannot write. */
                JSValue  pv = JS_GetPropertyStr(ctx, sym, "Parent");
                const char *parent = JS_ToCString(ctx, pv);
                JS_FreeValue(ctx, pv);
                JSValue  qv = JS_GetPropertyStr(ctx, sym, "Params");
                const char *params = JS_ToCString(ctx, qv);
                JS_FreeValue(ctx, qv);
                JSValue  dv = JS_GetPropertyStr(ctx, sym, "Doc");
                const char *doc = JS_ToCString(ctx, dv);
                JS_FreeValue(ctx, dv);
                JSValue  rv = JS_GetPropertyStr(ctx, sym, "Returns");
                const char *ret = JS_ToCString(ctx, rv);
                JS_FreeValue(ctx, rv);
                char *opts = symbol_options(ctx, sym);
                if (parent && *parent) {
                    /* **The runtime's own convention, and the source walk is
                     * bound by it like the class-table one is.** A lower-case
                     * name is the class talking to itself, and a class that is
                     * loaded does not list it either -- so a class answered from
                     * its source must not, or the same class would have a
                     * different surface depending on which reader found it. */
                    if (g_ascii_isupper(name[0]))
                        decl_add_member(decl_class_get(index, parent),
                                        name, kind, params, doc, ret, opts);
                }
                g_free(opts);
                if (doc) JS_FreeCString(ctx, doc);
                if (ret) JS_FreeCString(ctx, ret);
                if (params) JS_FreeCString(ctx, params);
                if (parent) JS_FreeCString(ctx, parent);
            } else if (g_str_equal(kind, "Assigned")) {
                /* `Cls.prototype.Name = function` is a method of `Cls`, and
                 * `Cls.Name = function` one of its statics: how a class is
                 * added to from outside its body -- and `GLOBAL.Bag = { Name()
                 * {} }` reports `GLOBAL.Bag.Name`, a static of `Bag`. The
                 * owner is the segment before the member, so whatever the
                 * target was reached through does not matter. */
                JSValue  qv = JS_GetPropertyStr(ctx, sym, "Params");
                const char *params = JS_ToCString(ctx, qv);
                JS_FreeValue(ctx, qv);
                JSValue  dv = JS_GetPropertyStr(ctx, sym, "Doc");
                const char *doc = JS_ToCString(ctx, dv);
                JS_FreeValue(ctx, dv);
                JSValue  rv = JS_GetPropertyStr(ctx, sym, "Returns");
                const char *ret = JS_ToCString(ctx, rv);
                JS_FreeValue(ctx, rv);
                char *opts = symbol_options(ctx, sym);
                char **parts = g_strsplit(name, ".", -1);
                guint  np    = g_strv_length(parts);
                const char *last = np ? parts[np - 1] : "";
                if (np >= 3 && g_str_equal(parts[np - 2], "prototype") &&
                    g_ascii_isupper(last[0]))
                    decl_add_member(decl_class_get(index, parts[np - 3]), last,
                                    "Method", params, doc, ret, opts);
                else if (np >= 2 && g_ascii_isupper(last[0]) &&
                         !g_str_equal(parts[np - 2], "prototype"))
                    decl_add_member(decl_class_get(index, parts[np - 2]), last,
                                    "Static", params, doc, ret, opts);
                g_strfreev(parts);
                g_free(opts);
                if (doc) JS_FreeCString(ctx, doc);
                if (ret) JS_FreeCString(ctx, ret);
                if (params) JS_FreeCString(ctx, params);
            }
            JS_FreeCString(ctx, kind);
            JS_FreeCString(ctx, name);
            JS_FreeValue(ctx, sym);
        }
        JS_FreeValue(ctx, list);

        decl_events_scan(index, sources[i], positions);
        g_ptr_array_free(positions, TRUE);
    }
    return index;
}

/* **The prelude documents itself the way a project does**: rad.js and
 * forms.js are JavaScript, so what `Timer.After`, `Settings.Get` or
 * `Widget.prototype.Dump` is for is the JSDoc comment above it, read by the
 * same parser and the same index a class in a project's file is read with.
 * Built on the first question and kept, since the two sources are baked into
 * the binary and cannot change while it runs. */
static GHashTable *prelude_index;

/*
 * **Which class each mixin was copied into**, read off the prelude's own
 * `mixIn(From, Into, ...)` calls: mixin name -> space-separated targets,
 * padded with spaces so a target is looked for as ` Name `.
 *
 * The lookup below used to take the first class the prelude declares and
 * never installs that had the member -- in a hash table's order. Two such
 * classes with one member name (`BoundMembers.Record`, copied into `Form`, and
 * `ModelPart.Record`, a part's) made `Form.Record`'s description whichever came
 * first, and adding unrelated classes to `rad.js` turned the answer over:
 * `api.json` said a form's `Record` was "the `.record` class this model maps".
 * The calls say where each mixin went, so the answer is read and not guessed.
 */
static GHashTable *prelude_mixins;

/*
 * **And which class each part is**: `formPartTypes.Model = ModelPart;` -- part
 * name -> the class that implements it. A part's name (`Model`, `Connection`)
 * is what a `.form` and `Widget.Members` say; its class is a non-global
 * declaration of another name, which the lookup used to reach only by taking
 * the first non-global class that had the member.
 */
static GHashTable *prelude_parts;

static void parts_scan(GHashTable *into, const char *src)
{
    static const char lead[] = "formPartTypes.";

    for (const char *at = src; (at = strstr(at, lead)) != NULL; at += sizeof lead - 1) {
        const char *p = at + sizeof lead - 1, *name = p;

        while (g_ascii_isalnum(*p) || *p == '_') p++;
        if (p == name)
            continue;
        const char *q = p;
        while (*q == ' ') q++;
        if (*q != '=' || q[1] == '=')
            continue;
        q++;
        while (*q == ' ') q++;
        const char *cls = q;
        while (g_ascii_isalnum(*q) || *q == '_') q++;
        if (q == cls || *q == '.')         /* `GLOBAL.Timer`: a global answers itself */
            continue;
        g_hash_table_replace(into, g_strndup(name, (gsize)(p - name)),
                             g_strndup(cls, (gsize)(q - cls)));
    }
}

static void mixins_scan(GHashTable *into, const char *src)
{
    for (const char *at = src; (at = strstr(at, "mixIn(")) != NULL; at += 6) {
        /* The call, not the function's own declaration `function mixIn(`. */
        if (at > src && (g_ascii_isalnum(at[-1]) || at[-1] == '_'))
            continue;
        if (at >= src + 9 && !strncmp(at - 9, "function ", 9))
            continue;

        const char *p = at + 6;
        const char *close = strchr(p, ')');
        if (!close)
            break;

        char  *args  = g_strndup(p, (gsize)(close - p));
        char **parts = g_strsplit(args, ",", -1);
        char  *from  = parts[0] ? g_strstrip(g_strdup(parts[0])) : NULL;

        if (from && *from && !strpbrk(from, " ."))   /* a name, not `...into` */
        {
            GString *targets = g_string_new(" ");
            for (int i = 1; parts[i]; i++) {
                char *t = g_strstrip(g_strdup(parts[i]));
                if (*t)
                    g_string_append_printf(targets, "%s ", t);
                g_free(t);
            }
            g_hash_table_replace(into, from, g_string_free(targets, FALSE));
            from = NULL;
        }
        g_free(from);
        g_strfreev(parts);
        g_free(args);
    }
}

static DeclMember *decl_find(DeclClass *d, const char *member, bool is_static)
{
    for (guint i = 0; i < d->members->len; i++) {
        DeclMember *m = g_ptr_array_index(d->members, i);
        if (g_str_equal(m->name, member) &&
            g_str_equal(m->kind, "Static") == is_static)
            return m;
    }
    return NULL;
}

static void prelude_mark(JSContext *ctx, JSValue out, uint32_t was,
                         uint32_t now, const char *owner, const char *member,
                         bool is_static)
{
    if (now <= was || !owner || !member)
        return;
    if (!prelude_index) {
        const char *rad, *forms;
        bta_prelude_sources(&rad, &forms);
        char *srcs[] = { (char *)rad, (char *)forms };
        prelude_index = decl_index_build(ctx, srcs, 2);
        prelude_mixins = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
        mixins_scan(prelude_mixins, rad);
        mixins_scan(prelude_mixins, forms);
        prelude_parts = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
        parts_scan(prelude_parts, rad);
        parts_scan(prelude_parts, forms);
    }
    DeclClass *d = g_hash_table_lookup(prelude_index, owner);

    /* A part answers from the class that implements it. */
    if (!d) {
        const char *impl = g_hash_table_lookup(prelude_parts, owner);
        if (impl)
            d = g_hash_table_lookup(prelude_index, impl);
    }
    DeclMember *m = d ? decl_find(d, member, is_static) : NULL;

    /* A mixin copied into this very class, first; then any mixin. **Nothing
     * after that guesses**: the lookup used to end by taking the first class
     * the prelude declares and never installs that had the member, in a hash
     * table's order -- which is how `Form.Record` came to read as a model's.
     * Every name that reached a description that way is a mixin (read off
     * `mixIn`) or a part (read off `formPartTypes`), and api.json came out the
     * same without it. */
    if (!m && !is_static) {
        char          *want = g_strdup_printf(" %s ", owner);
        GHashTableIter it;
        gpointer       key, val;

        for (int pass = 0; pass < 2 && !m; pass++) {
            g_hash_table_iter_init(&it, prelude_mixins);
            while (!m && g_hash_table_iter_next(&it, &key, &val)) {
                if (pass == 0 && !strstr(val, want))
                    continue;
                DeclClass *mx = g_hash_table_lookup(prelude_index, key);
                if (mx)
                    m = decl_find(mx, member, false);
            }
        }
        g_free(want);
    }

    if (m)
        mark_jsdoc(ctx, out, was, now, m->doc, m->returns, m->options);
}


/* The children of one class, from whichever of the `Forms` declares it.  **Its
 * own function and not a step in the chain**, because a child is an own
 * property of the *instance* and a form class is invisible to a prototype walk
 * whether it is loaded or only declared: `Confirm.BtnAccept` was missing from
 * the answer in both cases, which is the whole bug and not two of them. */
static void take_form_children(JSContext *ctx, char **forms,
                              const char *class_name, JSValue out,
                              GPtrArray *names, uint32_t *n)
{
    int count = (int) g_strv_length(forms);

    for (int f = 0; f < count; f++) {
        GPtrArray *kids = form_children_of(ctx, forms[f], class_name);

        if (!kids)
            continue;
        for (guint i = 0; i < kids->len; i++) {
            take(ctx, out, names, n, g_ptr_array_index(kids, i), "Property");
            g_free(g_ptr_array_index(kids, i));
        }
        g_ptr_array_free(kids, TRUE);
        break;      /* the first form that pairs with the class is the one */
    }
}

/*
 * A name a caller's `Sources` do not declare, resolved against **the runtime
 * only** -- never against the program this process is running.
 *
 * `bta_lookup_global` is the right lookup for the running program: a bare
 * name is evaluated, the lexical scope first. For an editor it is the wrong
 * one, because the running program is the editor: the IDE asked about
 * `AskForm.` and `Markdown.` in a project that has neither and was answered
 * with the IDE's own form and the IDE's own library, 119 and 124 members.
 * Here a bare name is a property of the global object that was there before
 * the program's first file (`bta_module_runtime_owns`), and a qualified one
 * walks down from such a property. A name that is not throws the same
 * `TypeError` a name that resolves to nothing does, which every caller
 * already consumes.
 */
static JSValue lookup_beside_sources(JSContext *ctx, const char *name,
                                     char **sources)
{
    if (!sources)
        return bta_lookup_global(ctx, name);

    const char *dot  = strchr(name, '.');
    char       *head = dot ? g_strndup(name, (gsize)(dot - name)) : g_strdup(name);
    bool        ours = bta_module_runtime_owns(ctx, head);
    JSValue     v    = JS_UNDEFINED;

    if (ours && !dot) {
        JSValue global = JS_GetGlobalObject(ctx);
        v = JS_GetPropertyStr(ctx, global, head);
        JS_FreeValue(ctx, global);
    } else if (ours) {
        v = bta_lookup_global(ctx, name);   /* a qualified name walks the object */
    }
    g_free(head);

    if (JS_IsException(v))
        return v;
    if (JS_IsUndefined(v) || JS_IsNull(v)) {
        JS_FreeValue(ctx, v);
        return JS_ThrowTypeError(ctx, "'%s' is not one of the runtime's names",
                                 name);
    }
    return v;
}

/*
 * `Widget.Members(type, [options])`, with one option and one reason for it.
 *
 * **`{ Sources: [text, ...] }` is what a caller hands over when the class is a
 * lexical binding in a file this process never runs** -- a library's class, read
 * by an editor that must not execute the project it is editing. Without it
 * `bta_lookup_global` refuses and there is no answer at all, which is what an
 * editor was living with: `Confirm.` offered 2 names out of 68.
 *
 * **The order is the project's own declarations first, and that is not
 * arbitrary.** A library may declare a class whose name the runtime also has --
 * `Dialog` is one, and it is a global object full of static functions -- and in
 * a program that uses that library, `Dialog.` means the library's class. Asking
 * the class table first answered about a different class than the one being
 * written. The project's shadowing the runtime is the same rule the runtime's own
 * library search follows.
 *
 * **The walk is a chain, and the chain is the whole answer**: the class's own
 * declarations, then its base's, and so on. A base that is *not* among the
 * sources ends the walk in the class table, which is where the answer is better
 * than any parser could produce -- `Form` and everything above it, a hundred
 * names. That is the ordinary case for a form class, and the two readers meet
 * exactly there.
 *
 * **The source half answers in the loaded half's vocabulary**: the parser tells
 * a `static`, a getter, a setter and a static accessor apart, and
 * `decl_add_member` turns them into `Static`, `ReadOnly`, `Property` and
 * `Method` exactly as `take_members_of_resolved` would for the same class once
 * it is loaded -- the property the tests hold, since two readers that disagree
 * are two answers.
 *
 * **And a name the sources do not declare is the runtime's or nobody's.**
 * `Sources` says the class belongs to *another* program, so the fallback must
 * not answer out of the one running: see `lookup_beside_sources`.
 */
static JSValue w_members_by_type(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv)
{
    /*
     * **A class itself answers too**, not only a name that resolves to one.
     * A class nothing holds by name has members all the same: the prelude's
     * parts (`FormPart.New("Connection").constructor` is `ConnectionPart`) were
     * global only because rad.js leaked every name it declared, and once it
     * kept them to itself `Members("ConnectionPart")` had nothing to resolve.
     * Given a function, it is the class; its `name` is still what the
     * descriptions are catalogued under. No `Sources` walk and no menu class:
     * both are ways of *finding* a class, and this one has been found.
     */
    JSValue given = JS_UNDEFINED;
    const char *type;
    if (argc > 0 && JS_IsFunction(ctx, argv[0])) {
        given = JS_DupValue(ctx, argv[0]);
        JSValue nm = JS_GetPropertyStr(ctx, argv[0], "name");
        type = JS_ToCString(ctx, nm);
        JS_FreeValue(ctx, nm);
        if (type && !*type) {
            JS_FreeCString(ctx, type);
            JS_FreeValue(ctx, given);
            return JS_ThrowTypeError(ctx, "Members(class) expects a class with a name");
        }
    } else {
        type = argc > 0 ? JS_ToCString(ctx, argv[0]) : NULL;
    }
    if (!type) {
        JS_FreeValue(ctx, given);
        return JS_ThrowTypeError(ctx, "Members(type) expects a type name or a class");
    }
    if (argc > 1 && !bta_options_refuse(ctx, argv[1], "Widget", "Members")) {
        JS_FreeCString(ctx, type);
        JS_FreeValue(ctx, given);
        return JS_EXCEPTION;
    }

    JSValue    out   = JS_NewArray(ctx);
    GPtrArray *names = g_ptr_array_new();
    uint32_t   n     = 0;

    char      **sources = NULL;
    char      **forms   = NULL;
    GHashTable *index   = NULL;
    bool        refused = false;

    /* Read and refused *before* anything is built, which is the rule every
     * verb that fills something follows: a bad option leaves no answer rather
     * than half of one.  `Forms` after `Sources` for the same reason and not
     * because it does not matter: a bad `Sources` must not have built an index
     * by the time the bad `Forms` is noticed. */
    /* `All`: the lower-case names too. The convention that hides them is
     * this repository's, and a builtin does not follow it -- what a string or
     * an array has is `split` and `includes`, which a completion after
     * `File.Load(p).` wants to offer. */
    bool all = false;
    /* `Own`: only what the class **itself** declares, and not what it
     * inherits.  The question a reference page is written around -- what it
     * inherits is documented where it is declared -- and the one `Members`
     * could not answer before. */
    bool own_only = false;
    if (argc > 1) {
        sources = texts_arg(ctx, argv[1], "Members", "Sources", &refused);
        if (!refused) forms = texts_arg(ctx, argv[1], "Members", "Forms", &refused);
        if (!refused && JS_IsObject(argv[1])) {
            JSValue a = JS_GetPropertyStr(ctx, argv[1], "All");
            all = JS_ToBool(ctx, a) > 0;
            JS_FreeValue(ctx, a);
            JSValue o = JS_GetPropertyStr(ctx, argv[1], "Own");
            own_only = JS_ToBool(ctx, o) > 0;
            JS_FreeValue(ctx, o);
        }
    }
    if (refused) {
        JS_FreeCString(ctx, type);
        JS_FreeValue(ctx, given);
        g_strfreev(sources);
        JS_FreeValue(ctx, out);
        g_ptr_array_free(names, TRUE);
        return JS_EXCEPTION;
    }

    /* The two classes with no global constructor answer from the synthetic
     * class `bta_menu_class_value` builds.  With `Sources` the source walk is
     * the one that knows the class being written, and this does not apply. */
    if (!sources && JS_IsUndefined(given)) {
        JSValue menu = bta_menu_class_value(ctx, type);

        if (!JS_IsUndefined(menu)) {
            take_members_of_resolved(ctx, menu, type, all, own_only,
                                     out, names, &n);
            JS_FreeValue(ctx, menu);
            JS_FreeCString(ctx, type);
            g_strfreev(forms);
            for (guint i = 0; i < names->len; i++)
                g_free(g_ptr_array_index(names, i));
            g_ptr_array_free(names, TRUE);
            return out;
        }
    }
    if (sources && JS_IsUndefined(given)) {
        index = decl_index_build(ctx, sources, g_strv_length(sources));
        DeclClass *own = g_hash_table_lookup(index, type);
        if (own) {
            int guard = 0;
            for (DeclClass *d = own; d && guard < 64; guard++) {
                for (guint i = 0; i < d->members->len; i++) {
                    DeclMember *m = g_ptr_array_index(d->members, i);
                    uint32_t was = n;
                    take_sig(ctx, out, names, &n, m->name, m->kind, m->params);
                    mark_jsdoc(ctx, out, was, n, m->doc, m->returns, m->options);
                }

                /* A form class's own children, ahead of the base chain: they
                 * are the class's instance properties, and that is the layer a
                 * caller meets them in. */
                if (forms && !own_only)
                    take_form_children(ctx, forms, d->name, out, names, &n);

                if (own_only || !d->base)
                    break;
                if (g_hash_table_contains(index, d->base)) {
                    d = g_hash_table_lookup(index, d->base);
                    continue;
                }
                /* The end of the sources is not the end of the answer. */
                JSValue up = lookup_beside_sources(ctx, d->base, sources);
                if (!JS_IsException(up)) {
                    take_members_of_resolved(ctx, up, d->base, all, false,
                                             out, names, &n);
                    JS_FreeValue(ctx, up);
                } else {
                    /* **Consumed, not dropped.** An exception left pending under
                     * the one thrown below is an error somebody else reports. */
                    JS_FreeValue(ctx, JS_GetException(ctx));
                }
                break;
            }
        }
    }

    /* The class table answers for whatever the sources did not: a widget, a
     * class of rad.js, a global that is a bag of functions. The resolution
     * without the guard -- `class_proto_in` refuses a class that is not a
     * widget, and this question does not care. */
    if (!JS_IsUndefined(given) || !sources || !g_hash_table_contains(index, type)) {
        JSValue klass = !JS_IsUndefined(given) ? JS_DupValue(ctx, given)
                                               : lookup_beside_sources(ctx, type, sources);
        /* **A qualified name nothing holds resolves to `undefined`**, where a
         * bare one throws: `Gadgets.Stepper` in a process that never ran the
         * file declaring `Gadgets` walked to nothing and answered `[]` -- a
         * class with no members, which `bintana check`'s `formBase` took for a
         * class, and `Widget.Member` then refused. Nothing is not a class. */
        if (JS_IsUndefined(klass) || JS_IsNull(klass))
            klass = JS_ThrowReferenceError(ctx, "%s is not defined", type);
        if (!JS_IsException(klass)) {
            take_members_of_resolved(ctx, klass, type, all, own_only,
                                     out, names, &n);
            /* **And here too, and the first version did not**: a loaded form
             * class has children the prototype walk cannot see either, so
             * asking for a library's class with the libraries loaded got the
             * same missing name as asking with only its source. The bug was one
             * bug, not two, and the condition it was under
             * was the clue: the children were only read when `Sources` was also
             * given, and nothing about them needs it. */
            if (forms && !own_only)
                take_form_children(ctx, forms, type, out, names, &n);
            take_catalog(ctx, type, out, names, &n);
            JS_FreeValue(ctx, klass);
        } else if (JS_FreeValue(ctx, JS_GetException(ctx)),
                   take_catalog(ctx, type, out, names, &n) > 0) {
            /* A type no global holds, answered from its table. */
        } else {
            if (sources)
                JS_ThrowTypeError(ctx, "Members: '%s' is not a class, and no "
                                  "source among Sources declares it", type);
            else
                JS_ThrowTypeError(ctx, "Members: '%s' is not a class", type);
            JS_FreeCString(ctx, type);
            JS_FreeValue(ctx, given);
            if (index) g_hash_table_destroy(index);
            g_strfreev(sources);
            g_strfreev(forms);
            JS_FreeValue(ctx, out);
            /* The names a source walk already took are owned strings, and this
             * road left them behind while the one below freed them. */
            for (guint i = 0; i < names->len; i++)
                g_free(g_ptr_array_index(names, i));
            g_ptr_array_free(names, TRUE);
            return JS_EXCEPTION;
        }
    }

    JS_FreeCString(ctx, type);
    JS_FreeValue(ctx, given);
    if (index) g_hash_table_destroy(index);
    g_strfreev(sources);
    g_strfreev(forms);

    for (guint i = 0; i < names->len; i++)
        g_free(g_ptr_array_index(names, i));
    g_ptr_array_free(names, TRUE);
    return out;
}

/*
 * `{ Sources }` on a class-level verb, and the class they declare.
 *
 * **The three event verbs resolve a name the way `Widget.Members` does**: a
 * class among the sources is the one being written and answers first, and a
 * name the sources do not declare falls back to the runtime's own lookup --
 * so `EventNames("Chart", {Sources})` describes the class in the file while
 * `EventNames("Button")` is the control.  The index outlives the answer, so
 * the caller owns it.
 */
static DeclClass *decl_class_from_options(JSContext *ctx, JSValueConst options,
                                          const char *type, const char *who,
                                          GHashTable **index_out,
                                          char ***sources_out, bool *refused)
{
    *index_out   = NULL;
    *sources_out = NULL;
    *refused     = false;

    if (!bta_options_refuse(ctx, options, "Widget", who)) {
        *refused = true;
        return NULL;
    }
    if (!JS_IsObject(options))
        return NULL;

    char **sources = texts_arg(ctx, options, who, "Sources", refused);
    if (*refused || !sources)
        return NULL;

    GHashTable *index = decl_index_build(ctx, sources, g_strv_length(sources));
    *index_out   = index;
    *sources_out = sources;
    return g_hash_table_lookup(index, type);
}

static JSValue w_event_names_by_type(JSContext *ctx, JSValueConst this_val,
                                     int argc, JSValueConst *argv)
{
    const char *type = argc > 0 ? JS_ToCString(ctx, argv[0]) : NULL;
    if (!type)
        return JS_ThrowTypeError(ctx, "EventNames(type) expects a type name");

    GHashTable *index   = NULL;
    char      **sources = NULL;
    bool        refused = false;
    DeclClass  *d       = decl_class_from_options(ctx, argc > 1 ? argv[1]
                                                                 : JS_UNDEFINED,
                                                  type, "EventNames",
                                                  &index, &sources, &refused);
    JSValue out;

    if (refused)
        out = JS_EXCEPTION;
    else if (d) {
        /* A class read out of its sources answers with **its own** events:
         * what it declares and raises is its surface, and the events it
         * inherits are declared where they are emitted. */
        out = JS_NewArray(ctx);
        for (guint i = 0; i < d->events->len; i++)
            JS_SetPropertyUint32(ctx, out, i,
                JS_NewString(ctx,
                    ((DeclEvent *) g_ptr_array_index(d->events, i))->name));
    } else {
        JSValue proto = class_proto_arg_in(ctx, argc, argv, "EventNames", sources);
        if (JS_IsException(proto))
            out = proto;
        else {
            char **names = class_list_of_proto(ctx, proto, CLASS_LIST_EVENTS);
            JS_FreeValue(ctx, proto);
            out = names_to_array(ctx, names);
        }
    }

    if (index) g_hash_table_destroy(index);
    g_strfreev(sources);
    JS_FreeCString(ctx, type);
    return out;
}

static JSValue w_text_properties_by_type(JSContext *ctx, JSValueConst this_val,
                                         int argc, JSValueConst *argv)
{
    JSValue proto = class_proto_arg(ctx, argc, argv, "TextProperties");
    if (JS_IsException(proto))
        return proto;

    char **names = class_list_of_proto(ctx, proto, CLASS_LIST_TEXTS);
    JS_FreeValue(ctx, proto);
    return names_to_array(ctx, names);
}

static JSValue w_property_options_by_type(JSContext *ctx, JSValueConst this_val,
                                          int argc, JSValueConst *argv)
{
    const char *prop = argc > 1 ? JS_ToCString(ctx, argv[1]) : NULL;
    if (!prop)
        return JS_ThrowTypeError(ctx,
                                 "PropertyOptions(type, name) expects a property name");

    JSValue proto = class_proto_arg(ctx, argc, argv, "PropertyOptions");
    if (JS_IsException(proto)) {
        JS_FreeCString(ctx, prop);
        return proto;
    }

    JSValue out = options_of_proto(ctx, proto, prop);
    JS_FreeValue(ctx, proto);
    JS_FreeCString(ctx, prop);
    return out;
}

static JSValue w_member_by_type(JSContext *ctx, JSValueConst this_val,
                                int argc, JSValueConst *argv)
{
    const char *name = argc > 1 ? JS_ToCString(ctx, argv[1]) : NULL;
    if (!name)
        return JS_ThrowTypeError(ctx, "Member(type, name) expects a member name");

    JSValue proto = class_proto_arg(ctx, argc, argv, "Member");
    if (JS_IsException(proto)) {
        JS_FreeCString(ctx, name);
        return proto;
    }

    JSValue out = member_of_proto(ctx, proto, name);
    JS_FreeValue(ctx, proto);
    JS_FreeCString(ctx, name);
    return out;
}

static JSValue w_value_info_by_type(JSContext *ctx, JSValueConst this_val,
                                    int argc, JSValueConst *argv)
{
    JSValue proto = class_proto_arg(ctx, argc, argv, "ValueInfo");
    if (JS_IsException(proto))
        return proto;

    JSValue out = value_info_of_proto(ctx, proto);
    JS_FreeValue(ctx, proto);

    if (JS_IsNull(out)) {
        out = JS_NewObject(ctx);
        JS_SetPropertyStr(ctx, out, "Member", JS_NewString(ctx, ""));
        JS_SetPropertyStr(ctx, out, "Done", JS_NewString(ctx, ""));
        JS_SetPropertyStr(ctx, out, "Choices", JS_NewString(ctx, ""));
    }
    return out;
}

static JSValue w_signature_by_type(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv)
{
    const char *name = argc > 1 ? JS_ToCString(ctx, argv[1]) : NULL;
    if (!name)
        return JS_ThrowTypeError(ctx,
                                 "Signature(type, name) expects a member name");

    JSValue proto = class_proto_arg(ctx, argc, argv, "Signature");
    if (JS_IsException(proto)) {
        JS_FreeCString(ctx, name);
        return proto;
    }

    JSValue out = signature_of_proto(ctx, proto, name);
    JS_FreeValue(ctx, proto);
    JS_FreeCString(ctx, name);
    return out;
}

static JSValue w_event_signature_by_type(JSContext *ctx, JSValueConst this_val,
                                         int argc, JSValueConst *argv)
{
    const char *name = argc > 1 ? JS_ToCString(ctx, argv[1]) : NULL;
    if (!name)
        return JS_ThrowTypeError(ctx,
                                 "EventSignature(type, name) expects an event name");

    const char *type = argc > 0 ? JS_ToCString(ctx, argv[0]) : NULL;
    if (!type) {
        JS_FreeCString(ctx, name);
        return JS_ThrowTypeError(ctx,
                                 "EventSignature(type, name) expects an event name");
    }

    GHashTable *index   = NULL;
    char      **sources = NULL;
    bool        refused = false;
    DeclClass  *d       = decl_class_from_options(ctx, argc > 2 ? argv[2]
                                                                 : JS_UNDEFINED,
                                                  type, "EventSignature",
                                                  &index, &sources, &refused);
    JSValue out = JS_EXCEPTION;

    if (!refused) {
        if (d) {
            DeclEvent *e = decl_event_named(d->events, name);
            out = (e && e->params) ? JS_NewString(ctx, e->params) : JS_NULL;
        } else {
            JSValue proto = class_proto_arg_in(ctx, argc, argv, "EventSignature", sources);
            if (JS_IsException(proto))
                out = proto;
            else {
                out = event_signature_of_proto(ctx, proto, name);
                JS_FreeValue(ctx, proto);
            }
        }
    }

    if (index) g_hash_table_destroy(index);
    g_strfreev(sources);
    JS_FreeCString(ctx, type);
    JS_FreeCString(ctx, name);
    return out;
}

/*
 * EventDoc(type, name): what an event is for, or null -- the description
 * written in the comment above the class row that declares it, walked up the
 * chain like `EventSignature`, since an event is emitted and not defined. The
 * members' own descriptions come with `Widget.Members`; an event is not a
 * member, so it is asked here.
 */
static JSValue w_event_doc_by_type(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv)
{
    const char *name = argc > 1 ? JS_ToCString(ctx, argv[1]) : NULL;
    if (!name)
        return JS_ThrowTypeError(ctx, "EventDoc(type, name) expects an event name");

    const char *type = argc > 0 ? JS_ToCString(ctx, argv[0]) : NULL;
    if (!type) {
        JS_FreeCString(ctx, name);
        return JS_ThrowTypeError(ctx, "EventDoc(type, name) expects an event name");
    }

    GHashTable *index   = NULL;
    char      **sources = NULL;
    bool        refused = false;
    DeclClass  *d       = decl_class_from_options(ctx, argc > 2 ? argv[2]
                                                                : JS_UNDEFINED,
                                                  type, "EventDoc",
                                                  &index, &sources, &refused);
    JSValue out = JS_EXCEPTION;

    if (!refused) {
        if (d) {
            DeclEvent *e = decl_event_named(d->events, name);
            out = (e && e->doc) ? JS_NewString(ctx, e->doc) : JS_NULL;
        } else {
            JSValue proto = class_proto_arg_in(ctx, argc, argv, "EventDoc", sources);
            if (JS_IsException(proto))
                out = proto;
            else {
                int       n;
                BtaClass *table = bta_class_table(&n);
                JSValue   at    = JS_DupValue(ctx, proto);

                out = JS_NULL;
                while (JS_IsObject(at) && JS_IsNull(out)) {
                    for (int i = 0; i < n; i++) {
                        if (!JS_IsStrictEqual(ctx, table[i].proto, at))
                            continue;
                        const BtaSignature *e =
                            entry_for(table[i].name, name, BTA_SIG_EVENT);
                        if (e && *e->doc)
                            out = JS_NewString(ctx, e->doc);
                        break;
                    }
                    JSValue parent = JS_GetPrototype(ctx, at);
                    JS_FreeValue(ctx, at);
                    at = parent;
                }
                JS_FreeValue(ctx, at);
                JS_FreeValue(ctx, proto);
            }
        }
    }

    if (index) g_hash_table_destroy(index);
    g_strfreev(sources);
    JS_FreeCString(ctx, type);
    JS_FreeCString(ctx, name);
    return out;
}

/*
 * The rectangle GTK really gave the widget, in `ref`'s coordinates -- one
 * builder, so `Bounds()` and the `Allocated` event cannot disagree about the
 * numbers they are telling.  `ref` is the window for `Bounds()` with no
 * argument, the named container for `Bounds(container)`, and the root when the
 * event carries the box.
 */
static JSValue widget_box(JSContext *ctx, BtaWidget *w, GtkWidget *ref)
{
    /*
     * **The border box: the face the control draws and the one a click
     * lands on.** `gtk_widget_get_width` and `compute_point(0,0)` are the
     * *content* box, inside the CSS border and padding -- a 110x34 Button
     * answered 76x24, 17 pixels in from each side of the face it drew, and
     * the designer's outline and grips sat that far inside every button.
     * `gtk_widget_compute_bounds` is GTK's own border rectangle (what
     * `gtk_widget_contains` picks by), in `ref`'s coordinates.
     *
     * **Except for a widget GTK has never allocated**, which answers 0x0 as
     * it always did -- "has it a rectangle yet" is what a caller waits on
     * (an anchor before the window is up, a control on a page never shown).
     * The border box of one is its CSS border and padding around nothing:
     * a Button there came out 34 wide.
     */
    graphene_rect_t r;
    if (gtk_widget_get_width(w->gtk) <= 0 && gtk_widget_get_height(w->gtk) <= 0) {
        graphene_point_t at = GRAPHENE_POINT_INIT(0.0f, 0.0f);
        if (ref && !gtk_widget_compute_point(w->gtk, ref,
                                             &GRAPHENE_POINT_INIT(0.0f, 0.0f), &at))
            at.x = at.y = 0.0f;
        graphene_rect_init(&r, at.x, at.y, 0.0f, 0.0f);
    } else if (!ref || !gtk_widget_compute_bounds(w->gtk, ref, &r)) {
        /* Unrelated widgets have no common point; (0,0) is the honest
         * answer, and the size is still real. */
        graphene_rect_t own;
        if (!gtk_widget_compute_bounds(w->gtk, w->gtk, &own))
            graphene_rect_init(&own, 0.0f, 0.0f,
                               (float)gtk_widget_get_width(w->gtk),
                               (float)gtk_widget_get_height(w->gtk));
        graphene_rect_init(&r, 0.0f, 0.0f, own.size.width, own.size.height);
    }

    graphene_point_t out = GRAPHENE_POINT_INIT(r.origin.x, r.origin.y);
    int width  = (int)r.size.width;
    int height = (int)r.size.height;

    /*
     * A control that keeps room inside its own size is answered with it: what
     * the layout gave a `Separator` is the room plus its rule, and GTK reports
     * only what is painted. `Bounds()` is the allocation and said so, so the
     * room it declared is added back -- which is also what the designer needs
     * to select and resize it by the space it takes rather than by the one
     * pixel the rule draws.
     */
    if (w->room_before || w->room_after) {
        if (w->room_vertical) {
            out.x -= w->room_before;
            width += w->room_before + w->room_after;
        } else {
            out.y -= w->room_before;
            height += w->room_before + w->room_after;
        }
    }

    JSValue o = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, o, "X",      JS_NewInt32(ctx, (int)out.x));
    JS_SetPropertyStr(ctx, o, "Y",      JS_NewInt32(ctx, (int)out.y));
    JS_SetPropertyStr(ctx, o, "Width",  JS_NewInt32(ctx, width));
    JS_SetPropertyStr(ctx, o, "Height", JS_NewInt32(ctx, height));
    return o;
}

/*
 * What GTK actually gave the widget, as opposed to what it was asked for.
 *
 * Width and Height report the *request*, which is a minimum -- so a control
 * whose text does not fit renders wider and nothing says so.  That difference
 * has been invisible from JS, and the only way to catch it was to look at a
 * screenshot; this makes it a number, which a test can assert.
 *
 * Bounds() answers in the window's coordinates, which is also what a click
 * driven from outside needs; Bounds(container) answers in that container's.
 */
static JSValue w_bounds(JSContext *ctx, JSValueConst this_val,
                        int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    GtkWidget *ref = NULL;
    if (argc > 0 && !JS_IsUndefined(argv[0])) {
        BtaWidget *r = bta_widget_of(argv[0]);
        if (!r)
            return JS_ThrowTypeError(ctx, "Bounds(container) expects a widget");
        ref = r->gtk;
    } else {
        GtkRoot *root = gtk_widget_get_root(w->gtk);
        ref = root ? GTK_WIDGET(root) : NULL;
    }

    return widget_box(ctx, w, ref);
}

/*
 * The room inside, as opposed to the face: the content box of the place a
 * container's children go (`w->slot`, the control itself for a leaf), which is
 * the space their `X`/`Y` are written in -- inside the CSS border and padding,
 * and below a frame's label or a form's menu bar. `Bounds()` and this are
 * WinForms' `Bounds` and `ClientRectangle`.
 *
 * It is what `Bounds()` used to answer by accident, and the designer needs
 * both: the face to draw an outline on, and the room to keep a dragged
 * control inside. Never allocated is 0x0, like `Bounds()`.
 */
static JSValue w_client_bounds(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    GtkWidget *ref = NULL;
    if (argc > 0 && !JS_IsUndefined(argv[0])) {
        BtaWidget *r = bta_widget_of(argv[0]);
        if (!r)
            return JS_ThrowTypeError(ctx, "ClientBounds(container) expects a widget");
        ref = r->gtk;
    } else {
        GtkRoot *root = gtk_widget_get_root(w->gtk);
        ref = root ? GTK_WIDGET(root) : NULL;
    }

    GtkWidget       *room = w->slot ? w->slot : w->gtk;
    graphene_point_t out  = GRAPHENE_POINT_INIT(0.0f, 0.0f);
    if (ref && !gtk_widget_compute_point(room, ref,
                                         &GRAPHENE_POINT_INIT(0.0f, 0.0f), &out))
        out.x = out.y = 0.0f;

    JSValue o = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, o, "X",      JS_NewInt32(ctx, (int)out.x));
    JS_SetPropertyStr(ctx, o, "Y",      JS_NewInt32(ctx, (int)out.y));
    JS_SetPropertyStr(ctx, o, "Width",  JS_NewInt32(ctx, gtk_widget_get_width(room)));
    JS_SetPropertyStr(ctx, o, "Height", JS_NewInt32(ctx, gtk_widget_get_height(room)));
    return o;
}

/* The control's content as a PNG, at the pixels GTK gave the content box --
 * inside its border and padding, the same room ClientBounds reports.
 *
 * A widget that is not in a mapped window has no renderer to draw with, and
 * one that was never allocated has no size; both refuse rather than answer an
 * empty image. The same snapshot a capture tool would make, without a screen
 * capture and without a platform to differ on: a test can ask a control for
 * its pixels on Xvfb, Wayland or Windows alike.
 */
static JSValue w_capture(JSContext *ctx, JSValueConst this_val,
                         int argc, JSValueConst *argv)
{
    (void)argc;
    (void)argv;

    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    if (!gtk_widget_get_mapped(w->gtk) || !gtk_widget_get_realized(w->gtk))
        return JS_ThrowPlainError(ctx, "Capture: the control is not on screen");

    int width  = gtk_widget_get_width(w->gtk);
    int height = gtk_widget_get_height(w->gtk);

    if (width <= 0 || height <= 0)
        return JS_ThrowPlainError(ctx, "Capture: the control has no size yet");

    GtkNative   *native   = gtk_widget_get_native(w->gtk);
    GskRenderer *renderer = native ? gtk_native_get_renderer(native) : NULL;

    if (!renderer)
        return JS_ThrowPlainError(ctx, "Capture: the window has no renderer");

    GdkPaintable *paintable = gtk_widget_paintable_new(w->gtk);
    GtkSnapshot  *snapshot  = gtk_snapshot_new();

    gdk_paintable_snapshot(paintable, snapshot, width, height);

    GskRenderNode *node = gtk_snapshot_free_to_node(snapshot);
    GdkTexture    *tex  = node ? gsk_renderer_render_texture(renderer, node, NULL)
                               : NULL;

    if (node)
        gsk_render_node_unref(node);
    g_object_unref(paintable);

    if (!tex)
        return JS_ThrowPlainError(ctx, "Capture: the control could not be drawn");

    GBytes      *png  = gdk_texture_save_to_png_bytes(tex);
    JSValue      out  = JS_EXCEPTION;
    const void  *data = NULL;
    size_t       len  = 0;

    g_object_unref(tex);
    if (!png)
        return JS_ThrowPlainError(ctx, "Capture: the PNG could not be written");

    data = g_bytes_get_data(png, &len);
    out  = bta_bytes_new(ctx, data, len);
    g_bytes_unref(png);
    return out;
}

/*
 * ------------------------------------------------------------- Allocated
 *
 * `Allocated(box)` -- the first time GTK has given the widget a rectangle.
 * The box is `Bounds()`'s, in the window's coordinates.
 *
 * **The hook is the toplevel surface's `layout`, and it was measured rather
 * than picked.**  GTK4 has no `size-allocate` signal, and there is no
 * `GtkWidget:width` property to notify on either -- measured,
 * `g_object_class_find_property(class, "width")` is NULL and `notify::width`
 * never fires.  `realize` and `map` do, and both arrive with the allocation
 * still 0x0: the same too-early moment `Form_Open` has, which is what the
 * event exists to replace.  A tick callback would work and is the wrong tool:
 * measured at 33 frames in 700 ms, it keeps the frame clock running for a
 * widget that may never be shown -- which a hidden page can do forever.  The
 * surface `layout` fires with the allocation already made, on the frame it was
 * made on, and it is the signal the form's own `Resize` already rides.
 *
 * **Once, and never for a widget that already had one.**  A control that has
 * been on screen for an hour has missed the moment, the same bargain `map` and
 * `realize` make; a caller that has to work in either case asks `Bounds()`
 * first.  A widget on a hidden page hears it when the page is shown, because
 * that is when it gets one.  **Nothing is held from C** -- no JSValue, no job,
 * no timer -- so this is not the tenth async job shape AGENTS.md warns about:
 * the handler lives where every other handler lives, and unhooking it (by
 * function **and** data -- see `alloc_connect`) is the whole cleanup.
 */
static gboolean on_alloc_layout(GdkSurface *surface, int cw, int ch, gpointer data)
{
    BtaWidget *w = data;

    if (w->alloc_fired || !w->gtk)
        return G_SOURCE_CONTINUE;

    if (gtk_widget_get_width(w->gtk) <= 0 || gtk_widget_get_height(w->gtk) <= 0)
        return G_SOURCE_CONTINUE;

    w->alloc_fired = true;

    GtkRoot *root = gtk_widget_get_root(w->gtk);
    JSValue  box  = widget_box(w->ctx, w, root ? GTK_WIDGET(root) : NULL);

    bta_emit(w, "Allocated", 1, &box);
    JS_FreeValue(w->ctx, box);

    /*
     * Done: unhook **this** handler and let the surface go with it.  Not
     * `bta_widget_forget`, which goes by data -- a form's `Resize` shares this
     * surface and this widget as data, and taking it down here would make the
     * window stop reporting its own size the moment it reported its first one.
     */
    g_signal_handlers_disconnect_by_func(surface, G_CALLBACK(on_alloc_layout), w);
    widget_unwatch(w, surface);
    return G_SOURCE_CONTINUE;
}

/* The surface a widget's allocation will be reported on.  A widget not in a
 * window yet has none, and the hook then is its own `realize` -- which is where
 * the window's surface appears, and which GTK emits for a child added to a
 * window that is already up (measured). */
static void alloc_connect(BtaWidget *w)
{
    GtkRoot    *root = gtk_widget_get_root(w->gtk);
    GdkSurface *s;

    if (!root)
        return;

    s = gtk_native_get_surface(GTK_NATIVE(root));
    /*
     * Asked by **function and data**, and each half is load-bearing: data alone
     * matches the form's own `Resize` -- same surface, same widget -- so the
     * form never got an `Allocated` at all; the function alone matches the
     * *next* widget's handler, so only the first control to realize ever heard
     * one.  Two handlers, one data, two different questions.
     */
    if (!s || g_signal_handler_find(s, G_SIGNAL_MATCH_FUNC | G_SIGNAL_MATCH_DATA,
                                    0, 0, NULL,
                                    (gpointer) on_alloc_layout, w) != 0)
        return;

    /* A window closed and shown again is realized again with a **new** surface,
     * so the one before it would sit in the watch list until the widget died,
     * one dead surface per opening -- the same cleanup on_form_realized does.
     * **A different one**: for a form the surface found here is the current one,
     * put there moments ago by that same realize, and forgetting it goes by data
     * -- which would unhook the form's `Resize` along with everything else. */
    for (guint i = 0; w->watched && i < w->watched->len; i++) {
        if (GDK_IS_SURFACE(w->watched->pdata[i]) && w->watched->pdata[i] != s) {
            bta_widget_forget(w, w->watched->pdata[i]);
            break;
        }
    }

    g_signal_connect(s, "layout", G_CALLBACK(on_alloc_layout), w);
    bta_widget_watch(w, s);
}

static void on_alloc_realize(GtkWidget *widget, gpointer data)
{
    BtaWidget *w = data;
    if (!w->alloc_fired)
        alloc_connect(w);
}

static void bta_widget_when_allocated(BtaWidget *w)
{
    if (!w || !w->gtk || w->alloc_fired || w->alloc_watching)
        return;

    w->alloc_watching = true;

    if (gtk_widget_get_realized(w->gtk))
        alloc_connect(w);
    else
        g_signal_connect(w->gtk, "realize", G_CALLBACK(on_alloc_realize), w);
}

/*
 * Emit("Changed", ...): raise an event as if the widget itself had done it.
 *
 * It is what a component says to whoever is holding it -- `this.Emit("Changed",
 * value)` inside the component arrives as `Thing1_Changed(value)` on the form,
 * exactly like a Button's Click.  Named Emit and not Raise because Raise is
 * already the z-order one.
 */
static JSValue w_emit(JSContext *ctx, JSValueConst this_val,
                      int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *event = argc > 0 ? JS_ToCString(ctx, argv[0]) : NULL;
    if (!event)
        return JS_ThrowTypeError(ctx, "Emit(event, ...) expects an event name");

    JSValue r = bta_emit_answer(w, event, argc - 1,
                                argc > 1 ? (JSValueConst *)(argv + 1) : NULL, NULL);
    JS_FreeCString(ctx, event);
    return r;
}

/*
 * **On("Click", fn): a handler on *this control*, rather than a name on a form.**
 *
 * The `.form` convention -- `<name>_<event>`, looked up on the form -- is the
 * right shape for a control a designer drew and named.  It is the wrong shape
 * for one built in code, and the IDE is where that shows: a palette has a
 * button per widget type, a property grid an editor per property, and the count
 * is not known until the data is read.  There is no name a designer chose, so
 * one gets invented for the sole purpose of building a property out of it --
 * and that property is a **global on the form**, which outlives the control it
 * was named for.  Building the same palette twice then leaks the old handlers
 * unless something deletes them by hand.
 *
 * It also reaches the one case the convention cannot.  A `Component` added from
 * code keeps *itself* as its event target -- only the `.form` loader rebinds one
 * to its host -- so `this.Emit("Changed", v)` inside a card built with
 * `new TaskCard()` looks for `Form_Changed` on the card and the host never hears
 * it.  `Emit` reads this note like every other event, so the host's
 * `card.On("Changed", ...)` answers: no rebinding, and no change to what `Add`
 * means.
 *
 * **Installing again replaces**, so rebuilding a palette needs no bookkeeping,
 * and `On(event, null)` removes.  There is no `Off`: it would be the same
 * sentence said twice -- the argument this runtime already makes about
 * `TabStop` -- and it would need the function back to identify it, which is the
 * one thing a closure does not hand you.  It is the shape Delphi's
 * `OnClick := nil`, Android's `setOnClickListener(null)` and the DOM's
 * `onclick = null` all have, and the reason it is that family and not GTK's
 * accumulating `g_signal_connect` is that **the events here return values**:
 * `Paginate` answers a number and `KeyPress` answers whether the key was eaten,
 * so two handlers would need an accumulator policy to decide between two
 * answers.  Every toolkit that accumulates either has void signals or has that
 * policy; this one has neither and needs neither.
 *
 * **The event name is checked against `EventNames()`.**  The list already
 * exists, the designer already offers events out of it, and the alternative is
 * `addEventListener`'s -- a handler for `"Clik"` that never fires and never says
 * so.  A component of the project declares its own with `static Events = [...]`
 * and is read by the same walk, so this costs a declaration that the IDE
 * already wanted.
 */
static JSValue w_on(JSContext *ctx, JSValueConst this_val,
                    int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *event = argc > 0 ? JS_ToCString(ctx, argv[0]) : NULL;
    if (!event)
        return JS_ThrowTypeError(ctx, "On(event, fn) expects an event name");

    JSValueConst fn       = argc > 1 ? argv[1] : JS_UNDEFINED;
    bool         clearing = JS_IsUndefined(fn) || JS_IsNull(fn);
    bool         allocating = !clearing && g_str_equal(event, "Allocated");

    if (!clearing && !JS_IsFunction(ctx, fn)) {
        JS_FreeCString(ctx, event);
        return JS_ThrowTypeError(ctx,
            "On(event, fn) expects a function, or null to remove one");
    }

    char **names = class_list_of(ctx, this_val, CLASS_LIST_EVENTS);
    bool   known = false;

    for (uint32_t i = 0; names && names[i] && !known; i++)
        known = g_str_equal(names[i], event);

    if (!known) {
        /* Naming what it *does* raise, because the answer is in hand and the
         * question is nearly always a misspelling of one of them. */
        char   *had = names ? g_strjoinv(", ", names) : NULL;
        JSValue e   = JS_ThrowTypeError(ctx, "On: there is no '%s' event here; "
                                             "this one raises %s", event,
                                        had && *had ? had : "none");
        g_free(had);
        g_strfreev(names);
        JS_FreeCString(ctx, event);
        return e;
    }
    g_strfreev(names);

    /*
     * **And that nothing already answers it by name.**  A control carrying a
     * handler of its own *and* a `<name>_<event>` on its form is an ambiguity
     * rather than a layering: eight events here are asked a question, so of two
     * answers only one could ever be used, and picking one silences the other
     * without saying so.  Refused where the second one is written.
     *
     * `On(event, null)` is exempt: taking a handler away cannot make a pair.
     */
    if (!clearing && !bta_widget_drawn(w) &&
        named_handler_exists(ctx, w->form, w->name, event)) {
        JSValue e = JS_ThrowTypeError(ctx,
            "On: %s already answers '%s' through %s_%s on its form, and a "
            "control has one handler for one event", w->name, event,
            w->name, event);

        JS_FreeCString(ctx, event);
        return e;
    }

    JSValue *slot = bta_widget_note(w, BTA_NOTE_HANDLERS);

    if (!JS_IsObject(*slot)) {
        if (clearing) {                 /* nothing installed: nothing to remove */
            JS_FreeCString(ctx, event);
            return JS_DupValue(ctx, this_val);
        }
        JS_FreeValue(ctx, *slot);
        /*
         * A null prototype, so a lookup here answers about what was installed
         * and nothing else.  `JS_GetPropertyStr` walks the chain, and this
         * repository has already been bitten once by an ordinary bag inheriting
         * `Object.prototype` -- `Settings.Has("toString")` answered true.  No
         * event is spelt `constructor` today; the note costs nothing to make
         * unable to answer for one.
         */
        *slot = JS_NewObjectProto(ctx, JS_NULL);
    }

    if (clearing) {
        JSAtom key = JS_NewAtom(ctx, event);

        JS_DeleteProperty(ctx, *slot, key, 0);
        JS_FreeAtom(ctx, key);
    } else {
        JS_SetPropertyStr(ctx, *slot, event, JS_DupValue(ctx, fn));
    }

    JS_FreeCString(ctx, event);

    /* A handler installed here is a control that may be on screen already, and
     * an event that has already happened is not one to raise later. */
    if (allocating)
        bta_widget_when_allocated(w);

    /* The control back, so a control built in code can be dressed in one
     * expression: `panel.Add(new Button().On("Click", fn))`. */
    return JS_DupValue(ctx, this_val);
}

/* ---------------------------------------------------------------- tooltip */

static JSValue w_get_tooltip(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    /* `const char *`: GTK lends it, and it is not ours to free. */
    const char *text = gtk_widget_get_tooltip_text(w->gtk);
    return JS_NewString(ctx, text ? text : "");
}

static JSValue w_set_tooltip(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *text = bta_to_text(ctx, val, "Tooltip");
    if (!text)
        return JS_EXCEPTION;

    /*
     * **The same text is not set again.** GTK answers every set with a tooltip
     * query that picks the widget under the pointer, which brings the styles of
     * the whole window up to date to do it -- 44 of the restyle samples of a
     * designer session were that, the IDE refreshing a tooltip it already had
     * (docs/agents/profiling.md).
     */
    const char *had = gtk_widget_get_tooltip_text(w->gtk);
    if (g_strcmp0(had, *text ? text : NULL) == 0) {
        JS_FreeCString(ctx, text);
        return JS_UNDEFINED;
    }

    /* Empty means none, not an empty tooltip: an always-blank popup would be
     * worse than no popup. */
    gtk_widget_set_tooltip_text(w->gtk, *text ? text : NULL);
    JS_FreeCString(ctx, text);
    /* An icon-only button is named by its tooltip: see `bta_a11y_refresh`. */
    bta_a11y_refresh(w);
    return JS_UNDEFINED;
}

/* ---------------------------------------------------------- accessibility
 *
 * What an assistive technology (Orca on Linux) says about a control.
 *
 * GTK names what it can: a button with words is named by them.  What it cannot
 * name is the rest -- a button that is only an icon, a text field beside a
 * caption, a picture -- and the runtime had no word for any of it, so an
 * application could not meet the accessibility a public body or a bank asks for.
 * Two properties on every control say it, and `Label.For` (bta_controls.c) is
 * the relation a caption has to the field it captions.
 *
 * **Where it is put is not only `w->gtk`.**  The screen reader reads the widget
 * that has the *focus*, and that is often inside the outer one: a `TextBox`'s
 * is the `GtkText` within its `GtkEntry`, a `ComboBox`'s the toggle within its
 * `GtkDropDown`.  So every change is applied to the outer widget and to the
 * focusable ones a few levels down.  Three levels and no more: a `TableView`'s
 * cells are widgets too, and naming ten thousand of them would be the cost of
 * naming one control.
 */
#define A11Y_NAME_KEY  "bta-a11y-name"
#define A11Y_DESC_KEY  "bta-a11y-desc"
#define A11Y_DEPTH     3
/* How long a tooltip may be and still be what an icon-only button is called: a
 * sentence of advice read out on every visit to the button would be worse than
 * the silence it fixes.  Longer than this and the author says `AccessibleName`. */
#define A11Y_TOOLTIP_MAX 60

/*
 * **The walk stops at another control.**  A container's widgets a few levels
 * down are its children's, and a `Panel` named "Address" used to name every
 * button and field inside it "Address" -- and a `Tooltip` put on it afterwards
 * reset the names its children had been given.  A widget tagged with a
 * `BtaWidget` other than the one the walk started from is somebody else's, and
 * neither it nor what is under it is touched.  (A control's own slot carries its
 * own tag, so a container still reaches its slot.)
 */
static void a11y_walk_in(GtkWidget *wd, int depth, gpointer owner,
                         void (*fn)(GtkWidget *, gpointer), gpointer data)
{
    if (depth == 0 || gtk_widget_get_focusable(wd))
        fn(wd, data);
    if (depth >= A11Y_DEPTH)
        return;
    for (GtkWidget *c = gtk_widget_get_first_child(wd); c;
         c = gtk_widget_get_next_sibling(c)) {
        gpointer tag = g_object_get_data(G_OBJECT(c), BTA_WIDGET_QUARK);

        if (tag && tag != owner)
            continue;
        a11y_walk_in(c, depth + 1, owner, fn, data);
    }
}

void bta_a11y_walk(GtkWidget *wd, int depth, void (*fn)(GtkWidget *, gpointer),
                   gpointer data)
{
    a11y_walk_in(wd, depth, g_object_get_data(G_OBJECT(wd), BTA_WIDGET_QUARK), fn, data);
}

/*
 * **Only a label the runtime put there is taken away.**  GTK names some of the
 * widgets inside its own controls itself -- a spin button's two buttons are
 * "Increase" and "Decrease" -- and a reset on every focusable widget inside a
 * control, which is what a `Tooltip` with no name to give used to do, erased
 * those.  So each label set here is marked, and a reset clears only marked ones.
 */
#define A11Y_OURS_KEY "bta-a11y-label-ours"

static void a11y_label_cb(GtkWidget *t, gpointer data)
{
    const char *s = data;

    if (s && *s) {
        gtk_accessible_update_property(GTK_ACCESSIBLE(t), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                       s, -1);
        g_object_set_data(G_OBJECT(t), A11Y_OURS_KEY, GINT_TO_POINTER(1));
    } else if (g_object_get_data(G_OBJECT(t), A11Y_OURS_KEY)) {
        gtk_accessible_reset_property(GTK_ACCESSIBLE(t), GTK_ACCESSIBLE_PROPERTY_LABEL);
        g_object_set_data(G_OBJECT(t), A11Y_OURS_KEY, NULL);
    }
}

static void a11y_description_cb(GtkWidget *t, gpointer data)
{
    const char *s = data;

    /* As the label: only a description of ours is taken away. */
    if (s && *s) {
        gtk_accessible_update_property(GTK_ACCESSIBLE(t),
                                       GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, s, -1);
        g_object_set_data(G_OBJECT(t), "bta-a11y-desc-ours", GINT_TO_POINTER(1));
    } else if (g_object_get_data(G_OBJECT(t), "bta-a11y-desc-ours")) {
        gtk_accessible_reset_property(GTK_ACCESSIBLE(t),
                                      GTK_ACCESSIBLE_PROPERTY_DESCRIPTION);
        g_object_set_data(G_OBJECT(t), "bta-a11y-desc-ours", NULL);
    }
}

/* Whether anything with words is drawn inside: what a button that is only an
 * icon lacks, and the one case where the tooltip is worth borrowing. */
static bool a11y_has_words(GtkWidget *wd)
{
    if (GTK_IS_LABEL(wd)) {
        const char *t = gtk_label_get_text(GTK_LABEL(wd));

        return t && *t;
    }
    for (GtkWidget *c = gtk_widget_get_first_child(wd); c;
         c = gtk_widget_get_next_sibling(c))
        if (a11y_has_words(c))
            return true;
    return false;
}

/*
 * What the control is called, put on the widgets that carry it: what the author
 * said, or -- for a button that is only an icon -- its tooltip when that is short.
 * Called by everything that can change the answer: the name, the tooltip, and the
 * button's own face (`button_rebuild`), since a button given words afterwards is
 * named by them and must stop being named by a tooltip.
 */
void bta_a11y_refresh(BtaWidget *w)
{
    const char *given = g_object_get_data(G_OBJECT(w->gtk), A11Y_NAME_KEY);
    const char *name  = given && *given ? given : NULL;

    if (!name && GTK_IS_BUTTON(w->gtk) && !a11y_has_words(w->gtk)) {
        /* Lent by GTK (`const char *`), and so not freed here: a version that
         * freed it answered with the same address, dangling, on the next call
         * and aborted with a double free. */
        const char *tip = gtk_widget_get_tooltip_text(w->gtk);

        if (tip && *tip && g_utf8_strlen(tip, -1) <= A11Y_TOOLTIP_MAX)
            name = tip;
    }
    bta_a11y_walk(w->gtk, 0, a11y_label_cb, (gpointer)name);
}

enum { A11Y_NAME, A11Y_DESCRIPTION };

#define A11Y_HIDDEN_KEY "bta-a11y-hidden"

/*
 * `AccessibleHidden` -- decorative: **assistive technologies skip it**.
 *
 * A logo, a divider and a drawing say nothing a person needs read to them, and
 * a screen reader that stops on each of them is noise.  GTK's own word for it is
 * the *hidden* state (`GTK_ACCESSIBLE_STATE_HIDDEN`), which is on the control and
 * covers what is inside it; it is not `Visible`, which hides it from everyone.
 * It is also the one honest way to say *nothing is missing here* to the IDE's
 * accessibility check, since what the check asks for is a name and a control
 * that is not to be read has no use for one.
 *
 * **GTK keeps the same state itself, and rewrites it.**  Measured: `HIDDEN` is
 * *true* while a widget is not mapped and *false* once it is, set by GTK as the
 * window maps and unmaps -- so a decorative mark made while the control is on
 * screen is overwritten the next time its page is left and come back to, and the
 * logo is read out again.  **The mark is put back after every `map`, and not
 * in the handler**: GTK writes its own value *after* the `map` signal has been
 * emitted (measured -- a `connect_after` handler saw `false` written over its
 * `true`), so the handler only queues an idle that does it.  The idle holds a
 * weak reference and nothing of ours: a control deleted in the meantime is just
 * gone.  A control not yet on screen answers `Hidden` true in `AccessibleInfo()`
 * whatever it was told, which is true: nothing can read it.
 */
static gboolean a11y_reassert_idle(gpointer data)
{
    GWeakRef  *ref = data;
    GtkWidget *wd  = g_weak_ref_get(ref);

    if (wd) {
        if (g_object_get_data(G_OBJECT(wd), A11Y_HIDDEN_KEY))
            gtk_accessible_update_state(GTK_ACCESSIBLE(wd), GTK_ACCESSIBLE_STATE_HIDDEN,
                                        TRUE, -1);
        g_object_unref(wd);
    }
    g_weak_ref_clear(ref);
    g_free(ref);
    return G_SOURCE_REMOVE;
}

static void on_a11y_mapped(GtkWidget *wd, gpointer data)
{
    if (!g_object_get_data(G_OBJECT(wd), A11Y_HIDDEN_KEY))
        return;

    GWeakRef *ref = g_new0(GWeakRef, 1);

    /* **At high priority**, not the default idle's: GTK's own write happens
     * before the signal returns, so any idle is late enough -- and a default
     * one waits behind every redraw and every other source.  Measured in the
     * full `tests/widgets` run: the mark came back **264 ms** after the map,
     * which is a quarter of a second of a screen reader reading the logo, and
     * what failed a test that waited 60. */
    g_weak_ref_init(ref, wd);
    g_idle_add_full(G_PRIORITY_HIGH, a11y_reassert_idle, ref, NULL);
}

static JSValue w_get_a11y_hidden(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewBool(ctx, g_object_get_data(G_OBJECT(w->gtk), A11Y_HIDDEN_KEY) != NULL);
}

static JSValue w_set_a11y_hidden(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int b = JS_ToBool(ctx, val);
    if (b < 0)
        return JS_EXCEPTION;

    /* The handler goes on the first time anything is said, and stays: it does
     * nothing while the mark is off. */
    if (!g_object_get_data(G_OBJECT(w->gtk), "bta-a11y-hidden-on")) {
        g_object_set_data(G_OBJECT(w->gtk), "bta-a11y-hidden-on", GINT_TO_POINTER(1));
        g_signal_connect(w->gtk, "map", G_CALLBACK(on_a11y_mapped), NULL);
    }

    g_object_set_data(G_OBJECT(w->gtk), A11Y_HIDDEN_KEY, b ? GINT_TO_POINTER(1) : NULL);
    if (b)
        gtk_accessible_update_state(GTK_ACCESSIBLE(w->gtk), GTK_ACCESSIBLE_STATE_HIDDEN, TRUE, -1);
    else if (gtk_widget_get_mapped(w->gtk))
        gtk_accessible_update_state(GTK_ACCESSIBLE(w->gtk), GTK_ACCESSIBLE_STATE_HIDDEN, FALSE, -1);
    /* Not mapped: GTK's own `true` for *not on screen* stands, and it sets the
     * state itself when the control is mapped. */
    return JS_UNDEFINED;
}

static JSValue w_get_a11y(JSContext *ctx, JSValueConst this_val, int magic)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *s = g_object_get_data(G_OBJECT(w->gtk),
                                      magic == A11Y_NAME ? A11Y_NAME_KEY : A11Y_DESC_KEY);

    return JS_NewString(ctx, s ? s : "");
}

static JSValue w_set_a11y(JSContext *ctx, JSValueConst this_val, JSValueConst val,
                          int magic)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *text = bta_to_text(ctx, val, magic == A11Y_NAME
                                   ? "AccessibleName" : "AccessibleDescription");
    if (!text)
        return JS_EXCEPTION;

    /* Empty is *nothing said*, which for a name hands the question back to the
     * default (the tooltip) and for a description takes it away. */
    g_object_set_data_full(G_OBJECT(w->gtk),
                           magic == A11Y_NAME ? A11Y_NAME_KEY : A11Y_DESC_KEY,
                           *text ? g_strdup(text) : NULL, g_free);
    if (magic == A11Y_NAME)
        bta_a11y_refresh(w);
    else
        bta_a11y_walk(w->gtk, 0, a11y_description_cb, (gpointer)(*text ? text : NULL));
    JS_FreeCString(ctx, text);
    return JS_UNDEFINED;
}

/*
 * `AccessibleInfo()` -- what the assistive technologies are told about this
 * control, **read back from GTK** and not from what was assigned.
 *
 * The difference is the point of it: `AccessibleName` reads back what it was
 * given, and a derived name (an icon-only button's tooltip) or a caption's
 * `For` has no assignment to read.  This asks GTK's accessibility tree, so it
 * is also how a test, or the IDE, can tell a control is named.  GTK offers no
 * reader for a property's value; it offers `gtk_test_accessible_check_property`,
 * which answers NULL when the value is the one given and **the value it has**
 * when not -- so asking with a value nothing has reads it.  That is the whole of
 * the trick, and it is measured: with a context (the default, and
 * `GTK_A11Y=test`) it answers, and with `GTK_A11Y=none` there is no context and
 * the call asserts, so that case is answered with nothing before it is asked.
 */
static char *a11y_read(GtkAccessible *a, GtkAccessibleProperty p)
{
    if (!gtk_test_accessible_has_property(a, p))
        return NULL;
    return gtk_test_accessible_check_property(a, p, "\x01never-a-value", -1);
}

/* Whether GTK keeps an accessibility context for it -- none under
 * `GTK_A11Y=none`, where the test readers assert.  **The getter hands back a
 * reference** (transfer full since 4.10), which a bare truth test leaked once
 * per widget visited on every `AccessibleInfo()`. */
static bool a11y_has_context(GtkAccessible *a)
{
    GtkATContext *c = gtk_accessible_get_at_context(a);

    if (!c)
        return false;
    g_object_unref(c);
    return true;
}

typedef struct { GtkWidget *found; } A11yPick;

/* The first widget of the control that carries anything: the one the focus
 * will be on, which is what is read. */
static void a11y_pick_cb(GtkWidget *t, gpointer data)
{
    A11yPick     *pick = data;
    GtkAccessible *a   = GTK_ACCESSIBLE(t);

    if (!pick->found && a11y_has_context(a) &&
        (gtk_test_accessible_has_property(a, GTK_ACCESSIBLE_PROPERTY_LABEL) ||
         gtk_test_accessible_has_property(a, GTK_ACCESSIBLE_PROPERTY_DESCRIPTION) ||
         gtk_test_accessible_has_relation(a, GTK_ACCESSIBLE_RELATION_LABELLED_BY)))
        pick->found = t;
}

static JSValue w_accessible_info(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    JSValue out = JS_NewObject(ctx);

    /* The role is the widget's own: it is not something an author sets. */
    GtkAccessibleRole role = gtk_accessible_get_accessible_role(GTK_ACCESSIBLE(w->gtk));
    GEnumClass       *kind = g_type_class_ref(GTK_TYPE_ACCESSIBLE_ROLE);
    GEnumValue       *nick = g_enum_get_value(kind, role);

    JS_SetPropertyStr(ctx, out, "Role", JS_NewString(ctx, nick ? nick->value_nick : ""));
    g_type_class_unref(kind);

    char    *label = NULL, *desc = NULL;
    gboolean named = false;
    A11yPick pick  = { NULL };

    bta_a11y_walk(w->gtk, 0, a11y_pick_cb, &pick);
    if (pick.found) {
        GtkAccessible *a = GTK_ACCESSIBLE(pick.found);

        label = a11y_read(a, GTK_ACCESSIBLE_PROPERTY_LABEL);
        desc  = a11y_read(a, GTK_ACCESSIBLE_PROPERTY_DESCRIPTION);
        named = gtk_test_accessible_has_relation(a, GTK_ACCESSIBLE_RELATION_LABELLED_BY);
    }
    JS_SetPropertyStr(ctx, out, "Label",       JS_NewString(ctx, label ? label : ""));
    JS_SetPropertyStr(ctx, out, "Description", JS_NewString(ctx, desc ? desc : ""));
    JS_SetPropertyStr(ctx, out, "LabelledBy",  JS_NewBool(ctx, named));

    /* On the control itself, which is where the state is put. */
    GtkAccessible *root = GTK_ACCESSIBLE(w->gtk);
    /* The state's *value*: `has_state` is true for a widget that is on screen too,
     * with the value false.  Asking whether it is not false reads it. */
    gboolean hidden = false;
    if (a11y_has_context(root) &&
        gtk_test_accessible_has_state(root, GTK_ACCESSIBLE_STATE_HIDDEN)) {
        char *v = gtk_test_accessible_check_state(root, GTK_ACCESSIBLE_STATE_HIDDEN, FALSE, -1);

        hidden = v != NULL;
        g_free(v);
    }
    JS_SetPropertyStr(ctx, out, "Hidden", JS_NewBool(ctx, hidden));
    g_free(label);
    g_free(desc);
    return out;
}

/* ----------------------------------------------------------------- cursor
 *
 * What the pointer looks like over this widget.
 *
 * **It cannot go through the stylesheet**, which is where `Opacity`, `Radius`
 * and the colours go: GTK's CSS has no `cursor` property -- `button { cursor:
 * pointer }` is answered with *No property named "cursor"* -- so a widget
 * property is the only road. The mirror of `Opacity`, which is in CSS
 * precisely because CSS has it.
 *
 * **The list is closed and checked here, because nothing downstream ever
 * checks it.** `gdk_cursor_new_from_name` is documented to answer NULL for a
 * name no theme knows and does not: it hands back a live cursor carrying the
 * name, which is resolved -- or quietly replaced by the arrow -- when it
 * reaches a surface. So a typo would be a property that reads back correctly
 * and does nothing, which is the failure `Style` refuses a non-identifier to
 * avoid.
 *
 * The names are ours rather than CSS's, which is the one place this runtime
 * translates a vocabulary it could have passed through. The reason is that
 * this one is closed *and* abbreviated -- `ew-resize`, `nesw-resize` -- unlike
 * an icon name, a font family or a `Shortcut`, which are open and readable and
 * do pass through. Two of the rows are what the translation is worth:
 *
 * - **`Move` is `all-resize` and not `move`**, because Adwaita links `move` to
 *   `default`: the value that says "this can be dragged" would have drawn a
 *   plain arrow.
 * - **`ResizeColumn` is `col-resize`**, CSS's own meaning-based name. The
 *   toolkits that name it by orientation disagree with each other about which
 *   one it is: Delphi's `crHSplit` and WinForms' `HSplit` are opposite things.
 *
 * The eight one-headed arrows (`n-resize`, `se-resize`, …) are deliberately
 * not offered. They are X11's vocabulary for a window manager resizing a
 * window by an edge; not one of VB6, Delphi, WinForms, WPF or Qt has them, and
 * what an application resizes -- a splitter, a corner, a designer's handle --
 * is two-headed. Leaving them out is also what frees `ResizeTopLeft` to be a
 * corner rather than a pair of axes spelled out.
 */
static const struct { const char *name; const char *css; } CURSOR_NAMES[] = {
    /* Nothing said: the widget inherits whatever its parent has, which is what
     * every widget starts with. First, so it is the head of the drop-down. */
    { "Auto",             NULL },
    /* And not `Default`, which beside `Auto` reads as the same answer. Qt's
     * word for the same thing, and the arrow really is a decision: a widget
     * inside one that set a cursor may want the plain pointer back. */
    { "Arrow",            "default" },
    { "Hand",             "pointer" },
    { "Grab",             "grab" },
    { "Grabbing",         "grabbing" },
    { "Text",             "text" },
    { "VerticalText",     "vertical-text" },
    /* The pair every toolkit has: blocked, against working but usable. */
    { "Wait",             "wait" },
    { "Progress",         "progress" },
    { "Help",             "help" },
    { "Crosshair",        "crosshair" },
    { "Cell",             "cell" },
    { "ContextMenu",      "context-menu" },
    { "Move",             "all-resize" },
    { "Scroll",           "all-scroll" },
    { "Copy",             "copy" },
    { "Link",             "alias" },
    { "NoDrop",           "no-drop" },
    { "NotAllowed",       "not-allowed" },
    { "ZoomIn",           "zoom-in" },
    { "ZoomOut",          "zoom-out" },
    { "None",             "none" },
    /* An edge is an axis and a corner is a corner. The same arrow serves the
     * opposite corner, which is why there are two and not four. */
    { "ResizeHorizontal", "ew-resize" },
    { "ResizeVertical",   "ns-resize" },
    { "ResizeTopLeft",    "nwse-resize" },
    { "ResizeTopRight",   "nesw-resize" },
    { "ResizeColumn",     "col-resize" },
    { "ResizeRow",        "row-resize" },
};

/*
 * The names, comma separated, for the class row's `options`.
 *
 * Built from the table rather than written beside it, so the drop-down and
 * what the setter accepts cannot drift -- the same bargain `SourceEditor`
 * makes by asking GtkSourceView which languages it has.
 */
const char *bta_widget_cursor_options(void)
{
    static char *list = NULL;

    if (!list) {
        GString *s = g_string_new(NULL);
        for (unsigned i = 0; i < G_N_ELEMENTS(CURSOR_NAMES); i++)
            g_string_append_printf(s, i ? ",%s" : "%s", CURSOR_NAMES[i].name);
        list = g_string_free(s, FALSE);
    }
    return list;
}

/*
 * The cursor a part had before this property ever touched it, put back when
 * the property returns to `Auto`.
 *
 * Without it `Auto` would mean *no cursor at all* rather than *nothing said*,
 * and the difference is visible: a `LinkButton` carries `pointer` from GTK and
 * the `GtkText` inside a `TextBox` carries `text`, so setting a cursor and
 * clearing it again would leave a link with no hand and an entry with no
 * I-beam -- permanently, and only for whoever touched the property.
 *
 * Two keys because NULL is a real answer: most widgets had no cursor, and
 * "had none" has to be told apart from "never asked".
 */
#define CURSOR_KEPT "bta-cursor-kept"
#define CURSOR_HELD "bta-cursor-held"

static void cursor_apply_part(GtkWidget *part, const char *css)
{
    if (!part)
        return;

    if (!g_object_get_data(G_OBJECT(part), CURSOR_HELD)) {
        GdkCursor *had = gtk_widget_get_cursor(part);
        if (had)
            g_object_set_data_full(G_OBJECT(part), CURSOR_KEPT,
                                   g_object_ref(had), g_object_unref);
        g_object_set_data(G_OBJECT(part), CURSOR_HELD, GINT_TO_POINTER(1));
    }

    if (css)
        gtk_widget_set_cursor_from_name(part, css);
    else
        gtk_widget_set_cursor(part, g_object_get_data(G_OBJECT(part), CURSOR_KEPT));
}

/*
 * On `gtk`, on `inner`, and on the entry's delegate -- which is `Focusable`'s
 * rule, and for the same reason turned around.
 *
 * A cursor set on an ancestor reaches a descendant only while the descendant
 * has none of its own, and the commonest controls have one: the `GtkText`
 * inside a `TextBox` and a `SpinBox` and the `GtkTextView` inside an `Editor`
 * all carry `text`. Set on `gtk` alone, `TextBox.Cursor = "Wait"` would read
 * back correctly and never be seen over the text -- exactly the shape of the
 * bug a tab-order test found in `Focusable`.
 */
static void cursor_apply(BtaWidget *w, const char *css)
{
    cursor_apply_part(w->gtk, css);
    if (w->inner && w->inner != w->gtk)
        cursor_apply_part(w->inner, css);
    if (GTK_IS_EDITABLE(w->gtk)) {
        GtkEditable *d = gtk_editable_get_delegate(GTK_EDITABLE(w->gtk));
        if (d)
            cursor_apply_part(GTK_WIDGET(d), css);
    }
}

static JSValue w_get_cursor(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    GdkCursor  *cursor = gtk_widget_get_cursor(w->gtk);
    const char *css    = cursor ? gdk_cursor_get_name(cursor) : NULL;

    /*
     * A name this table does not hold answers `Auto`, and not the name itself:
     * a widget can only have got one from GTK, and handing it back would put a
     * value in the `.form` that the loader's own setter refuses.
     */
    if (css)
        for (unsigned i = 1; i < G_N_ELEMENTS(CURSOR_NAMES); i++)
            if (!strcmp(css, CURSOR_NAMES[i].css))
                return JS_NewString(ctx, CURSOR_NAMES[i].name);

    return JS_NewString(ctx, CURSOR_NAMES[0].name);
}

static JSValue w_set_cursor(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *name = JS_ToCString(ctx, val);
    if (!name)
        return JS_EXCEPTION;

    int found = -1;
    for (unsigned i = 0; i < G_N_ELEMENTS(CURSOR_NAMES); i++)
        if (!g_ascii_strcasecmp(name, CURSOR_NAMES[i].name))
            found = (int)i;

    if (found < 0) {
        /* The list is twenty-eight names long, so the message points at it
         * rather than reciting it: a RangeError nobody can read is what the
         * property grid would show the user. */
        JSValue e = JS_ThrowRangeError(ctx,
            "Cursor: '%s' is not a cursor name -- PropertyOptions(\"Cursor\") lists them",
            name);
        JS_FreeCString(ctx, name);
        return e;
    }
    JS_FreeCString(ctx, name);

    cursor_apply(w, CURSOR_NAMES[found].css);
    return JS_UNDEFINED;
}

/* ----------------------------------------------------------- drag and drop
 *
 * Two properties and six events.  A widget with DragData can be dragged and
 * hands that string over, hearing DragBegin when the drag starts and DragEnd
 * when it is over -- dropped or refused; a widget with AcceptDrop receives it
 * as Name_Drop(data, x, y), with x and y relative to itself -- the same
 * coordinates MouseDown reports, so a drop can land where the pointer is.
 * While the pointer is over the target it also hears DragEnter and DragOver
 * with that same point, and DragLeave when it goes, so the target can show
 * where the drop would land before it happens.
 *
 * A string is the whole payload on purpose.  It is what crosses the gap
 * between two widgets that know nothing about each other -- the IDE's palette
 * hands the designer the name of a class -- and it needs no type registered
 * anywhere.
 */
#define DRAG_DATA_KEY   "bta-drag-data"
#define DRAG_SOURCE_KEY "bta-drag-source"
#define DROP_TARGET_KEY "bta-drop-target"

static GdkContentProvider *on_drag_prepare(GtkDragSource *src, double x, double y,
                                           gpointer user_data)
{
    BtaWidget  *w    = user_data;
    const char *data = g_object_get_data(G_OBJECT(w->gtk), DRAG_DATA_KEY);

    /* Returning NULL is what cancels a drag, so clearing DragData really does
     * turn dragging off again. */
    if (!data || !*data)
        return NULL;
    return gdk_content_provider_new_typed(G_TYPE_STRING, data);
}

/* The drag carries a picture of the widget itself, held where it was grabbed:
 * what is being dragged is then never in doubt. The drag has started, so the
 * source hears about it too -- a card that greys itself while it travels. */
static void on_drag_begin(GtkDragSource *src, GdkDrag *drag, gpointer user_data)
{
    BtaWidget    *w     = user_data;
    GdkPaintable *ghost = gtk_widget_paintable_new(w->gtk);

    gtk_drag_source_set_icon(src, ghost,
                             gtk_widget_get_width(w->gtk) / 2,
                             gtk_widget_get_height(w->gtk) / 2);
    g_object_unref(ghost);

    if (!bta_crossings_raise(w))
        return;
    bta_emit(w, "DragBegin", 0, NULL);
}

/* What GTK says while it walks the widgets, kept until it has done: see
 * `crossing_queue`. */
typedef enum {
    CROSS_GOT, CROSS_LOST, CROSS_ENTER, CROSS_LEAVE, CROSS_ROWS_LEFT,
    CROSS_DRAG_ENTER, CROSS_DRAG_LEAVE
} CrossKind;

static void crossing_queue(BtaWidget *w, CrossKind kind, double x, double y,
                           const char *data);

/* The drag is over: dropped or refused. `drag-end` is the signal GTK finishes
 * every drag with -- undoing `prepare`/`drag-begin` is its documented purpose
 * -- so it is the only half of the source's pair that is connected: a
 * `drag-cancel` of its own would answer twice for one failed gesture. */
static void on_drag_end(GtkDragSource *src, GdkDrag *drag, gboolean delete_data,
                        gpointer user_data)
{
    if (!bta_crossings_raise(user_data))
        return;
    bta_emit((BtaWidget *)user_data, "DragEnd", 0, NULL);
}

static JSValue w_get_drag_data(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *data = g_object_get_data(G_OBJECT(w->gtk), DRAG_DATA_KEY);
    return JS_NewString(ctx, data ? data : "");
}

static JSValue w_set_drag_data(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *data = bta_to_text(ctx, val, "DragData");
    if (!data)
        return JS_EXCEPTION;

    g_object_set_data_full(G_OBJECT(w->gtk), DRAG_DATA_KEY, g_strdup(data), g_free);
    JS_FreeCString(ctx, data);

    /* The source asks for the payload when the drag starts, so re-assigning
     * DragData -- a palette that changes what it offers -- rebuilds nothing.
     * One source per widget, installed the first time. */
    if (!g_object_get_data(G_OBJECT(w->gtk), DRAG_SOURCE_KEY)) {
        GtkDragSource *src = gtk_drag_source_new();

        gtk_drag_source_set_actions(src, GDK_ACTION_COPY);
        /* Capture, not bubble: a Button's own gesture claims the press, and a
         * source that only sees what is left over never reaches the drag
         * threshold -- the control would be draggable everywhere except on the
         * controls one actually drags from.  Claiming the sequence here is also
         * what stops the click from firing at the end of a drag. */
        gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(src),
                                                   GTK_PHASE_CAPTURE);
        g_signal_connect(src, "prepare",    G_CALLBACK(on_drag_prepare), w);
        g_signal_connect(src, "drag-begin", G_CALLBACK(on_drag_begin),   w);
        g_signal_connect(src, "drag-end",   G_CALLBACK(on_drag_end),     w);

        /* The controller owns itself once added; this is only a marker. */
        gtk_widget_add_controller(w->gtk, GTK_EVENT_CONTROLLER(src));
        g_object_set_data(G_OBJECT(w->gtk), DRAG_SOURCE_KEY, src);
    }
    return JS_UNDEFINED;
}

static gboolean on_drop(GtkDropTarget *target, const GValue *value,
                        double x, double y, gpointer user_data)
{
    BtaWidget  *w   = user_data;
    JSContext  *ctx = w->ctx;

    if (!G_VALUE_HOLDS_STRING(value))
        return FALSE;

    const char *data = g_value_get_string(value);
    JSValue     argv[3] = {
        JS_NewString(ctx, data ? data : ""),
        JS_NewFloat64(ctx, x),
        JS_NewFloat64(ctx, y),
    };

    if (bta_crossings_raise(w))
        bta_emit(w, "Drop", 3, argv);

    for (int i = 0; i < 3; i++)
        JS_FreeValue(ctx, argv[i]);
    return TRUE;
}

/*
 * What the dragged string is while the pointer is still travelling.
 *
 * `enter` and `motion` carry only the point, so the data is read off the
 * target itself: with `preload` on, GTK loads it on hover and
 * `gtk_drop_target_get_value` hands it back synchronously -- the same GValue
 * `drop` arrives with, one gesture earlier. Still NULL on a very early enter
 * is not an error, only a drag whose data has not arrived yet, so that answers
 * "" rather than holding the event back.
 */
static const char *drop_hover_string(GtkDropTarget *target)
{
    const GValue *v = gtk_drop_target_get_value(target);

    if (v && G_VALUE_HOLDS_STRING(v) && g_value_get_string(v))
        return g_value_get_string(v);
    return "";
}

/*
 * The drag over the target, move by move. Asked as a question and not told as
 * a notification: a handler returning **false** refuses the drop at that
 * point -- the motion answers *no action*, the cursor shows it, and Drop
 * never fires -- while anything else accepts it. No handler is an accept,
 * which is what every target written before this did.
 */
static GdkDragAction on_drag_motion(GtkDropTarget *target, double x, double y,
                                    gpointer user_data)
{
    BtaWidget *w    = user_data;
    JSContext *ctx  = w->ctx;

    /* the `DragEnter` that brought it here */
    if (!bta_crossings_raise(w))
        return 0;

    JSValue argv[3] = {
        JS_NewString(ctx, drop_hover_string(target)),
        JS_NewFloat64(ctx, x),
        JS_NewFloat64(ctx, y),
    };
    JSValue r = bta_emit_answer(w, "DragOver", 3, argv, NULL);

    /* Strictly false refuses: a handler that answers nothing returns undefined,
     * and `JS_ToBool` would read that as a refusal of every drag anywhere.
     * KeyPress and MouseWheel can afford the loose read because their handlers
     * consume by returning true; here the refusing answer is the falsy one, so
     * only an explicit `false` counts. */
    bool rejected = JS_IsStrictEqual(ctx, r, JS_FALSE) == 1;

    JS_FreeValue(ctx, r);
    for (int i = 0; i < 3; i++)
        JS_FreeValue(ctx, argv[i]);

    /*
     * `0` and not `GDK_ACTION_NONE`: that enumerator only exists since GTK
     * 4.20, while the floor this runtime declares is 4.10 -- the CI's Ubuntu
     * 24.04 has 4.14 and refuses it, and this machine's 4.22 accepts it. No
     * action is the zero of the flags type either way.
     */
    return rejected ? 0 : GDK_ACTION_COPY;
}

/* GTK is walking the widgets here, so the event waits (`crossing_queue`). It
 * accepts without having asked: a `motion` at the same point follows in the
 * same event and sets the action again, so what `DragEnter` answered was never
 * the answer. */
static GdkDragAction on_drag_enter(GtkDropTarget *target, double x, double y,
                                   gpointer user_data)
{
    crossing_queue(user_data, CROSS_DRAG_ENTER, x, y, drop_hover_string(target));
    return GDK_ACTION_COPY;
}

/* Its main purpose is to undo what DragEnter did, as GTK's own documentation
 * puts it: the highlight goes off, the insertion line hides. */
static void on_drag_leave(GtkDropTarget *target, gpointer user_data)
{
    (void)target;
    crossing_queue(user_data, CROSS_DRAG_LEAVE, 0, 0, NULL);
}

/* ------------------------------------------------------- files from outside
 *
 * The gesture every user tries first: a file dragged off the desktop or the file
 * manager onto the window. `AcceptDrop` never saw it -- it carries the
 * application's own `DragData` string, and the desktop offers `text/uri-list` --
 * so the drop bounced and the only road in was `Dialog.OpenFile`.
 *
 * **A second property rather than a mode on the first.** `AcceptDrop` is a
 * boolean in every form and every serialised file already; turning it into an
 * enumeration would change what `AcceptDrop === true` means for the sake of a
 * different kind of drop. They are also genuinely independent: a palette accepts
 * its own drags and no files, an attachment list accepts files and no drags, and
 * a canvas may want both.
 */
#define DROP_FILES_KEY "bta-drop-files"

static gboolean on_file_drop(GtkDropTarget *target, const GValue *value,
                             double x, double y, gpointer user_data)
{
    BtaWidget *w   = user_data;
    JSContext *ctx = w->ctx;
    GSList    *files = NULL;
    GSList     one  = { NULL, NULL };

    if (G_VALUE_HOLDS(value, GDK_TYPE_FILE_LIST)) {
        files = g_value_get_boxed(value);
    } else if (G_VALUE_HOLDS(value, G_TYPE_FILE)) {
        /* One file arrives as itself rather than as a list of one. */
        one.data = g_value_get_object(value);
        files    = &one;
    } else {
        return FALSE;
    }

    JSValue paths = JS_NewArray(ctx);
    uint32_t n    = 0;

    for (GSList *l = files; l; l = l->next) {
        /*
         * **Only what has a path arrives.** A file on a remote share
         * (`sftp://`, a phone over MTP) is a real `GFile` with no local path,
         * and handing its URI over as if it were one would fail in whatever
         * `File.Load` the handler wrote -- one line later, and looking like a
         * bug in the program. It is dropped here and said out loud in the
         * documentation instead.
         */
        char *path = l->data ? g_file_get_path(G_FILE(l->data)) : NULL;
        if (!path)
            continue;

        JS_SetPropertyUint32(ctx, paths, n++, JS_NewString(ctx, path));
        g_free(path);
    }

    /* Nothing local in the drop is not a drop: a handler called with an empty
     * list would have to check for it, and every one of them would forget. */
    if (n == 0) {
        JS_FreeValue(ctx, paths);
        return FALSE;
    }

    JSValueConst argv[3] = { paths, JS_NewFloat64(ctx, x), JS_NewFloat64(ctx, y) };
    if (bta_crossings_raise(w))
        bta_emit(w, "FileDrop", 3, argv);
    JS_FreeValue(ctx, paths);
    return TRUE;
}

static JSValue w_get_accept_files(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewBool(ctx, g_object_get_data(G_OBJECT(w->gtk), DROP_FILES_KEY) != NULL);
}

static JSValue w_set_accept_files(JSContext *ctx, JSValueConst this_val,
                                  JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int on = JS_ToBool(ctx, val);
    if (on < 0)
        return JS_EXCEPTION;

    GtkDropTarget *target = g_object_get_data(G_OBJECT(w->gtk), DROP_FILES_KEY);

    if (on && !target) {
        target = gtk_drop_target_new(G_TYPE_INVALID, GDK_ACTION_COPY);

        /* Both, because the desktop offers whichever it feels like: several
         * files come as a list, one file often comes as itself. */
        GType types[] = { GDK_TYPE_FILE_LIST, G_TYPE_FILE };
        gtk_drop_target_set_gtypes(target, types, G_N_ELEMENTS(types));

        g_signal_connect(target, "drop", G_CALLBACK(on_file_drop), w);
        gtk_widget_add_controller(w->gtk, GTK_EVENT_CONTROLLER(target));
        g_object_set_data(G_OBJECT(w->gtk), DROP_FILES_KEY, target);
    } else if (!on && target) {
        gtk_widget_remove_controller(w->gtk, GTK_EVENT_CONTROLLER(target));
        g_object_set_data(G_OBJECT(w->gtk), DROP_FILES_KEY, NULL);
    }
    return JS_UNDEFINED;
}

static JSValue w_get_accept_drop(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewBool(ctx, g_object_get_data(G_OBJECT(w->gtk), DROP_TARGET_KEY) != NULL);
}

static JSValue w_set_accept_drop(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int on = JS_ToBool(ctx, val);
    if (on < 0)
        return JS_EXCEPTION;

    GtkDropTarget *target = g_object_get_data(G_OBJECT(w->gtk), DROP_TARGET_KEY);

    if (on && !target) {
        target = gtk_drop_target_new(G_TYPE_STRING, GDK_ACTION_COPY);
        /* Preload so enter/motion can read the string off the target itself
         * (see drop_hover_string): without it the value only exists at drop. */
        gtk_drop_target_set_preload(target, TRUE);
        g_signal_connect(target, "enter",  G_CALLBACK(on_drag_enter),  w);
        g_signal_connect(target, "motion", G_CALLBACK(on_drag_motion), w);
        g_signal_connect(target, "leave",  G_CALLBACK(on_drag_leave),  w);
        g_signal_connect(target, "drop", G_CALLBACK(on_drop), w);
        gtk_widget_add_controller(w->gtk, GTK_EVENT_CONTROLLER(target));
        g_object_set_data(G_OBJECT(w->gtk), DROP_TARGET_KEY, target);
    } else if (!on && target) {
        gtk_widget_remove_controller(w->gtk, GTK_EVENT_CONTROLLER(target));
        g_object_set_data(G_OBJECT(w->gtk), DROP_TARGET_KEY, NULL);
    }
    return JS_UNDEFINED;
}

/* ---------------------------------------------------------------- gestures */

/*
 * `Gestures`: what two fingers and a flick say, for a control that asked.
 *
 * `Transform(phase, dx, dy, scale, angle, x, y)` is **one stream** for pan, zoom
 * and rotate -- two fingers read three ways -- and not three events: a map or a
 * drawing wants them together, and GTK's own two-point drag, grouped beside zoom
 * and rotate, begins and ends in the same instant because the others claim the
 * sequence.  So it is made from the zoom and rotate gestures, grouped, and from
 * the centre between the fingers.
 *
 * **Every number is a change since `Begin`, and the baseline is the first update,
 * not what GTK says at the start**: measured, GTK's rotate reports about 90
 * degrees and its zoom 0.95 for two fingers that have not moved yet (it takes
 * the second finger's position before it is known), so a consumer that read the
 * absolute values would start every gesture with a jump.
 *
 * Off by default and a property, because six more controllers on every widget
 * is a cost the IDE would pay for nothing.
 */
#define GESTURES_KEY "bta-gestures"

typedef struct {
    BtaWidget  *w;
    GtkGesture *zoom, *rotate, *swipes[3];     /* a flick with 1, 3 and 4 fingers */
    GtkEventController *pad;                   /* a touchpad's own swipe events */
    struct { guint32 t; double dx, dy; } samples[16];
    int         nsamples;
    gboolean    pending;                /* recognised, the baseline not yet taken */
    gboolean    begun;
    double      cx0, cy0, scale0, prev, angle;   /* angle: radians, unwrapped */
    double      cx, cy, scale;                    /* the last, for End */
} GestureState;

static void transform_emit(BtaWidget *w, const char *phase, double dx, double dy,
                           double scale, double angle_rad, double x, double y)
{
    JSContext *ctx = w->ctx;
    JSValue    argv[7] = {
        JS_NewString(ctx, phase),
        JS_NewFloat64(ctx, dx), JS_NewFloat64(ctx, dy),
        JS_NewFloat64(ctx, scale),
        JS_NewFloat64(ctx, angle_rad * 180.0 / G_PI),
        JS_NewFloat64(ctx, x), JS_NewFloat64(ctx, y),
    };

    bta_emit(w, "Transform", 7, argv);
    for (int i = 0; i < 7; i++)
        JS_FreeValue(ctx, argv[i]);
}

static void gestures_update(GtkGesture *g, GdkEventSequence *seq, gpointer data)
{
    GestureState *st = data;
    double cx, cy;

    if (!gtk_gesture_get_bounding_box_center(g, &cx, &cy))
        return;

    double s = gtk_gesture_zoom_get_scale_delta(GTK_GESTURE_ZOOM(st->zoom));
    double a = gtk_gesture_rotate_get_angle_delta(GTK_GESTURE_ROTATE(st->rotate));

    if (st->pending) {
        st->pending = FALSE;
        st->begun   = TRUE;
        st->cx0 = cx;
        st->cy0 = cy;
        st->scale0 = s > 0 ? s : 1;
        st->prev   = a;
        st->angle  = 0;
        st->cx = cx; st->cy = cy; st->scale = 1;
        /* Two fingers on a control that listens are for it: a parent's scroller
         * or a click must not also take them. */
        gtk_gesture_set_state(g, GTK_EVENT_SEQUENCE_CLAIMED);
        gtk_gesture_set_state(st->rotate, GTK_EVENT_SEQUENCE_CLAIMED);
        transform_emit(st->w, "Begin", 0, 0, 1, 0, cx, cy);
        return;
    }
    if (!st->begun)
        return;

    /* The change since the last sample, wrapped: GTK's angle jumps at +-pi. */
    double step = a - st->prev;
    while (step >  G_PI) step -= 2 * G_PI;
    while (step < -G_PI) step += 2 * G_PI;
    st->prev   = a;
    st->angle += step;
    st->cx = cx; st->cy = cy;
    st->scale = s / st->scale0;

    transform_emit(st->w, "Update", cx - st->cx0, cy - st->cy0, st->scale, st->angle, cx, cy);
}

typedef struct { GWeakRef widget; double dx, dy, scale, angle, x, y; } TransformEndJob;

/* From an idle, as `MouseCancel` is: a gesture ends when its widget is hidden
 * or disposed, and no JavaScript runs inside a signal that does either. */
static gboolean transform_end_idle(gpointer data)
{
    TransformEndJob *job = data;
    GtkWidget       *wd  = g_weak_ref_get(&job->widget);

    if (wd) {
        BtaWidget *w = g_object_get_data(G_OBJECT(wd), BTA_WIDGET_QUARK);
        if (w)
            transform_emit(w, "End", job->dx, job->dy, job->scale, job->angle, job->x, job->y);
        g_object_unref(wd);
    }
    g_weak_ref_clear(&job->widget);
    g_free(job);
    return G_SOURCE_REMOVE;
}

static void gestures_end(GtkGesture *g, GdkEventSequence *seq, gpointer data)
{
    GestureState *st = data;

    st->pending = FALSE;
    if (!st->begun)
        return;
    st->begun = FALSE;

    TransformEndJob *job = g_new0(TransformEndJob, 1);
    job->dx = st->cx - st->cx0;
    job->dy = st->cy - st->cy0;
    job->scale = st->scale;
    job->angle = st->angle;
    job->x = st->cx;
    job->y = st->cy;
    g_weak_ref_init(&job->widget, st->w->gtk);
    g_idle_add_full(G_PRIORITY_HIGH, transform_end_idle, job, NULL);
}

static void gestures_begin(GtkGesture *g, GdkEventSequence *seq, gpointer data)
{
    GestureState *st = data;

    st->pending = TRUE;
    st->begun   = FALSE;
}

/* Below this a finger that lifted was not flicking: GTK reports a swipe at the
 * end of *every* press, a tap and a click included, with a velocity of nothing
 * (measured: one per tap, long press and pinch), and a touchpad's slow swipe
 * ends at rest. */
#define SWIPE_MIN_SPEED 100.0

static void swipe_emit(BtaWidget *w, double vx, double vy, int fingers)
{
    if (hypot(vx, vy) < SWIPE_MIN_SPEED)
        return;

    JSContext *ctx = w->ctx;
    JSValue    argv[3] = { JS_NewFloat64(ctx, vx), JS_NewFloat64(ctx, vy),
                           JS_NewInt32(ctx, fingers) };

    bta_emit(w, "Swipe", 3, argv);
    for (int i = 0; i < 3; i++)
        JS_FreeValue(ctx, argv[i]);
}

static void gestures_swiped(GtkGestureSwipe *g, double vx, double vy, gpointer data)
{
    GestureState *st = data;

    swipe_emit(st->w, vx, vy, GPOINTER_TO_INT(g_object_get_data(G_OBJECT(g), "bta-fingers")));
}

/*
 * A touchpad's three- and four-finger swipe is an event of its own
 * (`GDK_TOUCHPAD_SWIPE`, with the finger count) that no gesture collects, and it
 * carries deltas and no velocity.  The velocity a flick needs is made here from
 * the last 100 ms of them, so the same `Swipe` says it for a finger on glass and
 * for fingers on a pad.  **X11 has only begin, update and end**: there is no
 * touchpad *hold* (XI 2.4 does not define one -- measured: three fingers held
 * still raise nothing), so a long press with fingers on a pad is not something
 * this display can say.
 */
static gboolean gestures_pad(GtkEventControllerLegacy *c, GdkEvent *e, gpointer data)
{
    GestureState *st = data;

    if (gdk_event_get_event_type(e) != GDK_TOUCHPAD_SWIPE)
        return FALSE;

    GdkTouchpadGesturePhase phase = gdk_touchpad_event_get_gesture_phase(e);
    /* The event's own stamp: measured, the stamps of a touchpad's swipe are 7 ms
     * apart and monotonic, and a stalled main loop does not bunch them as arrival
     * times would. The zeros a first run answered were most likely real: slow swipes that
     * ended at rest, rounded to nothing by the probe. */
    guint32 now = gdk_event_get_time(e);

    if (phase == GDK_TOUCHPAD_GESTURE_PHASE_BEGIN ||
        phase == GDK_TOUCHPAD_GESTURE_PHASE_CANCEL) {
        st->nsamples = 0;
    } else if (phase == GDK_TOUCHPAD_GESTURE_PHASE_UPDATE) {
        double dx, dy;

        gdk_touchpad_event_get_deltas(e, &dx, &dy);
        if (st->nsamples == 16) {
            memmove(st->samples, st->samples + 1, 15 * sizeof st->samples[0]);
            st->nsamples = 15;
        }
        st->samples[st->nsamples].t  = now;
        st->samples[st->nsamples].dx = dx;
        st->samples[st->nsamples].dy = dy;
        st->nsamples++;
    } else if (phase == GDK_TOUCHPAD_GESTURE_PHASE_END) {
        double  sx = 0, sy = 0;
        guint32 first = now;

        for (int i = 0; i < st->nsamples; i++) {
            if (now - st->samples[i].t > 100)
                continue;
            if (st->samples[i].t < first)
                first = st->samples[i].t;
            sx += st->samples[i].dx;
            sy += st->samples[i].dy;
        }
        double secs = (now - first > 16 ? now - first : 16) / 1000.0;
        int    n    = (int)gdk_touchpad_event_get_n_fingers(e);

        st->nsamples = 0;
        swipe_emit(st->w, sx / secs, sy / secs, n);
    }
    return FALSE;
}

static JSValue w_get_gestures(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewBool(ctx, g_object_get_data(G_OBJECT(w->gtk), GESTURES_KEY) != NULL);
}

static JSValue w_set_gestures(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int on = JS_ToBool(ctx, val);
    if (on < 0)
        return JS_EXCEPTION;

    GtkGesture *zoom = g_object_get_data(G_OBJECT(w->gtk), GESTURES_KEY);

    if (on && !zoom) {
        GestureState *st = g_new0(GestureState, 1);

        st->w      = w;
        st->zoom   = gtk_gesture_zoom_new();
        st->rotate = gtk_gesture_rotate_new();
        gtk_gesture_group(st->zoom, st->rotate);

        /* A flick with one finger, and with three or four. Two are not one of
         * these: two fingers moving are `Transform`'s pan, and the same
         * movement cannot be both. */
        static const int counts[3] = { 1, 3, 4 };

        for (int i = 0; i < 3; i++) {
            st->swipes[i] = g_object_new(GTK_TYPE_GESTURE_SWIPE, "n-points", counts[i], NULL);
            g_object_set_data(G_OBJECT(st->swipes[i]), "bta-fingers", GINT_TO_POINTER(counts[i]));
            g_signal_connect(st->swipes[i], "swipe", G_CALLBACK(gestures_swiped), st);
        }
        st->pad = gtk_event_controller_legacy_new();
        g_signal_connect(st->pad, "event", G_CALLBACK(gestures_pad), st);

        g_signal_connect(st->zoom, "begin",  G_CALLBACK(gestures_begin), st);
        g_signal_connect_after(st->zoom, "update", G_CALLBACK(gestures_update), st);
        g_signal_connect(st->zoom, "end",    G_CALLBACK(gestures_end), st);
        g_signal_connect(st->zoom, "cancel", G_CALLBACK(gestures_end), st);

        /* The state lives as long as the zoom gesture, whose signals are the
         * only thing that reads it; the widget owns all six controllers. */
        g_object_set_data_full(G_OBJECT(st->zoom), "bta-gesture-state", st, g_free);
        gtk_widget_add_controller(w->gtk, GTK_EVENT_CONTROLLER(st->zoom));
        gtk_widget_add_controller(w->gtk, GTK_EVENT_CONTROLLER(st->rotate));
        for (int i = 0; i < 3; i++)
            gtk_widget_add_controller(w->gtk, GTK_EVENT_CONTROLLER(st->swipes[i]));
        gtk_widget_add_controller(w->gtk, st->pad);
        g_object_set_data(G_OBJECT(w->gtk), GESTURES_KEY, st->zoom);
    } else if (!on && zoom) {
        GestureState *st = g_object_get_data(G_OBJECT(zoom), "bta-gesture-state");

        g_object_set_data(G_OBJECT(w->gtk), GESTURES_KEY, NULL);
        /* The state dies with the zoom gesture: the others come out first. */
        gtk_widget_remove_controller(w->gtk, st->pad);
        for (int i = 0; i < 3; i++)
            gtk_widget_remove_controller(w->gtk, GTK_EVENT_CONTROLLER(st->swipes[i]));
        gtk_widget_remove_controller(w->gtk, GTK_EVENT_CONTROLLER(st->rotate));
        gtk_widget_remove_controller(w->gtk, GTK_EVENT_CONTROLLER(zoom));
    }
    return JS_UNDEFINED;
}

/*
 * How many of a Grid's columns this control takes.
 *
 * On the widget and not on the grid, which is the same choice `X`/`Y` are: where
 * a control goes is a fact about the control, so it is designable, serialisable
 * and editable in the grid's own property editor with nothing added anywhere.
 * And meaningless in any other container, exactly as `X` is outside a `Fixed` --
 * ignored there rather than refused, because a control changes containers and a
 * value it kept from its old one is not an error.
 */
static JSValue w_get_span(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewInt32(ctx, w->span > 0 ? w->span : 1);
}

static JSValue w_set_span(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int32_t n;
    if (!bta_to_int(ctx, val, "GridColumnSpan", &n))
        return JS_EXCEPTION;
    if (n < 1)
        return JS_ThrowRangeError(ctx, "GridColumnSpan: %d is not a number of columns", n);

    w->span = n;
    /* The children after it move, so the whole grid is re-flowed rather than
     * this one re-placed. */
    bta_grid_reflow(gtk_widget_get_parent(w->gtk));
    return JS_UNDEFINED;
}

/*
 * Where a Grid puts this control, when the order is not the layout.
 *
 * `Row` and `Column` are the words WPF and Qt use, and they are **not** the
 * words here: `Editor` already answers a read-only `Column` (the cursor's) and
 * `TableView` a `Row(index)` method, so a base property of either name would be
 * shadowed by two subclasses -- the one thing `docs/agents/runtime.md` says a
 * subclass member must not do.  `GridRow`/`GridColumn` are the same fact with
 * a name no control has claimed.
 *
 * -1 is *not placed*: the child flows in the grid's order, which is what every
 * form written before this does.  Both have to be set for the place to count: a
 * row with no column is half a place, and filling the other half in from the
 * order would be a layout nobody wrote.
 */
static JSValue w_get_grid_pos(JSContext *ctx, JSValueConst this_val, int magic)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int v = magic == 0 ? w->grid_row : w->grid_col;
    return JS_NewInt32(ctx, v > 0 ? v - 1 : -1);
}

static JSValue w_set_grid_pos(JSContext *ctx, JSValueConst this_val, JSValueConst val,
                              int magic)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *name = magic == 0 ? "GridRow" : "GridColumn";
    int32_t n;
    if (!bta_to_int(ctx, val, name, &n))
        return JS_EXCEPTION;
    if (n < -1)
        return JS_ThrowRangeError(ctx, magic == 0
                                       ? "GridRow: %d is not a row"
                                       : "GridColumn: %d is not a column", n);

    if (magic == 0) w->grid_row = n < 0 ? 0 : n + 1;
    else            w->grid_col = n < 0 ? 0 : n + 1;

    bta_grid_reflow(gtk_widget_get_parent(w->gtk));
    return JS_UNDEFINED;
}

/*
 * How many rows of a Grid this control takes.  The companion of `GridColumnSpan`,
 * and meaningful with an explicit `GridRow` or in the flow: a cell that runs
 * down two rows keeps the row under it from being filled by the next child.
 */
static JSValue w_get_row_span(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewInt32(ctx, w->row_span > 0 ? w->row_span : 1);
}

static JSValue w_set_row_span(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int32_t n;
    if (!bta_to_int(ctx, val, "GridRowSpan", &n))
        return JS_EXCEPTION;
    if (n < 1)
        return JS_ThrowRangeError(ctx, "GridRowSpan: %d is not a number of rows", n);

    w->row_span = n;
    bta_grid_reflow(gtk_widget_get_parent(w->gtk));
    return JS_UNDEFINED;
}

/*
 * TabIndex -- where Tab stops on this control, among the children of a `Fixed`.
 *
 * **There is no `TabStop` beside it, and that is not an omission**: `Focusable`
 * already is one. A control Tab must skip is a control that cannot take the
 * focus, which is the same sentence, and two words for it would be two states
 * to keep in step.
 *
 * Sparse and never renumbered. VB and Delphi keep a dense sequence by shuffling
 * every sibling whenever one is set, which is both the fiddly part of using them
 * and something this runtime must not do: a control's siblings are its *form's*,
 * and on the designer's canvas that form is the IDE. Ties go to the order the
 * children are in, so declaring nothing is the order things were drawn in.
 */
static JSValue w_get_tab_index(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewInt32(ctx, w->tab_index);
}

static JSValue w_set_tab_index(JSContext *ctx, JSValueConst this_val,
                               JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int32_t n;
    if (!bta_to_int(ctx, val, "TabIndex", &n))
        return JS_EXCEPTION;
    if (n < 0)
        return JS_ThrowRangeError(ctx, "TabIndex: %d is not a place in an order", n);

    /* Nothing to tell GTK: the order is read when Tab is pressed, by the
     * surface these children are on. */
    w->tab_index = n;
    return JS_UNDEFINED;
}

/*
 * Border: "width style colour", the way `Shadow` is a list of plain numbers and
 * a colour -- positional, no units, and normalised on the way in so what the
 * property reports is what the `.form` will carry.
 *
 * It is here because a class wants one and nothing else could give it: the
 * appearance a control can be given by hand covers colours, radius, padding,
 * shadow and font, and a border was the hole in that list. **Which is not an
 * invitation to dress controls one at a time** -- see `Style`, and the note
 * under Colour in docs/widgets.md.
 */
static const char *const BORDER_STYLES[] = {
    "none", "solid", "dashed", "dotted", "double", "groove", "ridge", NULL
};

static JSValue w_get_border(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewString(ctx, w->border ? w->border : "");
}

static JSValue w_set_border(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *s = bta_to_text(ctx, val, "Border");
    if (!s)
        return JS_EXCEPTION;

    char **parts = g_strsplit_set(s, " \t", -1);
    JS_FreeCString(ctx, s);

    long        width  = -1;
    const char *style  = NULL;
    GString    *rest   = g_string_new(NULL);
    bool        ok     = true;

    for (char **p = parts; *p && ok; p++) {
        if (!**p)
            continue;                       /* a run of spaces is not a value */

        char *end = NULL;
        long  v   = strtol(*p, &end, 10);

        if (end != *p && (!*end || !g_strcmp0(end, "px"))) {
            if (width >= 0 || v < 0) ok = false;
            else                     width = v;
            continue;
        }

        /* A word that is a border style is one; anything else is the colour,
         * which is what CSS writes last and what a person types last. */
        bool named = false;
        for (const char *const *k = BORDER_STYLES; *k && !named; k++)
            if (!g_ascii_strcasecmp(*p, *k)) { style = *k; named = true; }

        if (named)
            continue;

        if (rest->len)
            g_string_append_c(rest, ' ');
        g_string_append(rest, *p);
    }
    g_strfreev(parts);

    GdkRGBA colour = { 0, 0, 0, 1 };
    bool    tinted = rest->len > 0;

    if (ok && tinted)
        ok = gdk_rgba_parse(&colour, rest->str);
    g_string_free(rest, TRUE);

    /* A border is a width: a colour on its own is not one, and a style on its
     * own is not either. Nothing at all is none. */
    bool any = width >= 0 || style || tinted;
    if (ok && any && width < 0)
        ok = false;

    if (!ok) {
        return JS_ThrowRangeError(ctx,
            "Border takes a width, a style (solid, dashed, dotted) and a colour");
    }

    g_clear_pointer(&w->border, g_free);
    if (width > 0) {
        char *rgba = gdk_rgba_to_string(&colour);

        w->border = g_strdup_printf("%d %s %s", (int)width,
                                    style ? style : "solid", rgba);
        g_free(rgba);
    }

    bta_widget_style_apply(w);
    return JS_UNDEFINED;
}

/*
 * StyleRule(): the CSS body this control's own appearance comes to.
 *
 * `Background`, `Foreground`, `Font`, `Radius`, `Padding`, `Shadow` and `Border`
 * are the exception to dressing a control -- the rule is a class in `app.css` --
 * and this is what turns one into the other: the IDE's class editor sets them on
 * a control nobody sees, asks for this, and writes `.name { ... }` into the
 * project's stylesheet. So the units, the colour normalising and the three ways
 * a font size reaches CSS wrong are written once, in the code that already had
 * to get them right, and never again in JavaScript.
 *
 * Empty when nothing was set, which is a class with nothing in it and worth
 * saying so rather than writing `{ }` into somebody's file.
 */
static JSValue w_style_rule(JSContext *ctx, JSValueConst this_val,
                            int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    char   *body = widget_style_body(w);
    JSValue out  = JS_NewString(ctx, body ? g_strstrip(body) : "");

    g_free(body);
    return out;
}

/*
 * FontScale and Opacity: the two things the desktop's own type classes are made
 * of, and the two this could not say.
 *
 * Read GTK's Adwaita and every heading is the same shape --
 * `.title-1 { font-weight: 800; font-size: 200% }`, `.heading` 700 and 110%,
 * `.caption` 400 and 90% -- **a weight and a size in per cent, and never a
 * family**. That is what makes them compose and what makes them follow the
 * desktop: a class that named a family would freeze it, and one that named
 * 20pt would ignore whoever runs at a different text scale. `.dim-label` is not
 * even a colour: it is `opacity: 0.55`.
 *
 * `Font` cannot say either of those. A Pango description has no notion of "one
 * and a half times whatever is in force", and no notion of dimming at all -- so
 * a class built here could only ever be a *whole font*, which is the thing the
 * theme carefully does not do.
 *
 * Numbers rather than strings, being numbers: `FontScale = 1.1` is 110%, and
 * `Opacity = 0.55` is what dim is. `0` and `1` are "nothing said", so neither
 * reaches the stylesheet until it is asked for.
 */
static JSValue w_get_scale(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewFloat64(ctx, w->font_scale);
}

static JSValue w_set_scale(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    double     v;

    if (!w || !bta_to_number(ctx, val, "FontScale", &v))
        return JS_EXCEPTION;

    /* A scale of nothing is not a size, and one of twenty is a mistake with a
     * number in it: the theme's largest is 2.4. **1 is the way back** -- the
     * same size as whatever is in force, which is what "nothing said" means
     * here and is why it is the default.
     *
     * The range check is not the type check: NaN fails both comparisons, so
     * before `bta_to_number` a scale of "abc" arrived here and got through. */
    if (v <= 0 || v > 10)
        return JS_ThrowRangeError(ctx,
            "FontScale: %g is not a factor -- 1 is the size in force", v);

    w->font_scale = v;
    bta_widget_style_apply(w);
    return JS_UNDEFINED;
}

static JSValue w_get_opacity(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewFloat64(ctx, w->opacity);
}

static JSValue w_set_opacity(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    double     v;

    if (!w || !bta_to_number(ctx, val, "Opacity", &v))
        return JS_EXCEPTION;

    if (v < 0 || v > 1)
        return JS_ThrowRangeError(ctx, "Opacity: %g is not between 0 and 1", v);

    /*
     * Through the stylesheet and not `gtk_widget_set_opacity`, which is the
     * other way GTK offers: what this is *for* is a class -- `.dim-label` is
     * `opacity: 0.55` and nothing else -- and a class is CSS. A widget property
     * could not be composed into one.
     */
    w->opacity = v;
    bta_widget_style_apply(w);
    return JS_UNDEFINED;
}

/* ------------------------------------------------------------------- theme
 *
 * Light or dark, which GTK will not answer directly.
 *
 * **The two settings that look like the answer are not.** `gtk-theme-name`
 * reads `"Default"` on a desktop running Adwaita, and
 * `gtk-application-prefer-dark-theme` is `false` under `GTK_THEME=Adwaita:dark`
 * -- both measured here -- so either of them as the source of truth is a
 * property that answers *light* on a dark screen. What is true is what is being
 * drawn: `gtk_widget_get_color()` is the ink this widget's text really uses, and
 * if the ink is light the ground is dark. The same derivation `Painter.Dark`
 * has always made, and the same function now, because two spellings of one
 * derivation is one that drifts.
 *
 * **A widget that is in no window has no resolved style**, and answers white in
 * every theme -- so it would report *dark* on the lightest desktop there is.
 * Measured, and the reason for the fallback: a control that has not been added
 * to anything yet asks the application's first window instead, which is the
 * answer it will have the moment it is added. A form is always its own root, so
 * `this.Dark` in `Form_Open` needs none of this -- nor does a control on it,
 * even before the window is presented (also measured).
 *
 * **The fallback is one function and every reader of the ink goes through it**,
 * which is the whole of what `bta_style_root` is. `Widget.Dark` had it and
 * `Painter.Foreground` did not, so a `Chart` built for a document and saved with
 * `Save()` drew its title, legend and labels **white on transparent** while the
 * slices and bars came out right -- a chart without words rather than an error,
 * and `Save` is precisely the call that needs no window. A control *inside* a
 * window that is merely hidden was measured drawing correctly, so the condition
 * is *in no window* and not *in no shown window*.
 *
 * **A project with no window at all has no theme to ask** -- a console project
 * never initialises GTK, so there is no `GtkSettings`, no CSS provider and no
 * application window to borrow one from, and the answer is white. That is not a
 * hole in the fallback: a document drawn there is a document with *no* theme in
 * it, and `lib/report` already says what that means by pinning its own ink
 * (`INK = "#000000"`) -- "a report is a document that will be printed, and a
 * theme's ink on white paper is the invisible drawing".
 */
GtkWidget *bta_style_root(GtkWidget *at)
{
    BtaApp *app;
    GList  *wins;

    if (!at || gtk_widget_get_root(at))
        return at;

    app  = bta_current_app();
    wins = app && app->gapp ? gtk_application_get_windows(app->gapp) : NULL;
    return wins ? GTK_WIDGET(wins->data) : at;
}

/* The class `ink_undimmed` puts on a node of its own, and a colour no rule but its
 * writes. */
#define INHERITED_CLASS "bta-inherited-ink"

static void inherited_ink_rule(void)
{
    static bool there;
    GdkDisplay *display = gdk_display_get_default();

    if (there || !display)
        return;
    there = true;

    GtkCssProvider *provider = gtk_css_provider_new();
    const char     *css      = "." INHERITED_CLASS " { color: #ff00ff; }";
#if GTK_CHECK_VERSION(4, 12, 0)
    gtk_css_provider_load_from_string(provider, css);
#else
    gtk_css_provider_load_from_data(provider, css, -1);
#endif
    /* The lowest there is: any rule that gives the control an ink wins. */
    gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(provider), 1);
    g_object_unref(provider);
}

/*
 * **The ink `at` would have enabled and in the active window.**  The theme writes
 * a disabled control, and one in a window that is not the active one, in a grey
 * halfway between ink and ground -- 0.57 for a button under the default theme,
 * light or dark -- so the state read as a ground: a disabled button was dark on a
 * light desktop, and so was every button of a window Windows had hidden, which
 * makes it inactive.  The other states stay, since a selected row is drawn on a
 * ground of its own.
 *
 * `save` gives the context a node of its own to change; the widget's is not
 * touched and nothing is raised.  GTK 4 deprecates it and has no other way to
 * ask.  **That node inherits from the widget's**, dimmed as it is, so an ink no
 * rule gives (a `Label`'s) has to be told from one the control has (a `.osd`
 * panel's): the class's rule loses to every other and shows only in the first
 * case, where the answer is the container's.
 */
static void ink_undimmed(GtkWidget *at, GdkRGBA *ink)
{
    const GtkStateFlags dimmed = GTK_STATE_FLAG_INSENSITIVE | GTK_STATE_FLAG_BACKDROP;

    inherited_ink_rule();
    for (; at; at = gtk_widget_get_parent(at)) {
        GtkStateFlags state = gtk_widget_get_state_flags(at);

        gtk_widget_get_color(at, ink);
        if (!(state & dimmed))
            return;

        GdkRGBA clean;
        G_GNUC_BEGIN_IGNORE_DEPRECATIONS
        GtkStyleContext *style = gtk_widget_get_style_context(at);
        gtk_style_context_save(style);
        gtk_style_context_add_class(style, INHERITED_CLASS);
        gtk_style_context_set_state(style, state & ~dimmed);
        gtk_style_context_get_color(style, &clean);
        gtk_style_context_restore(style);
        G_GNUC_END_IGNORE_DEPRECATIONS

        if (clean.red != 1 || clean.green != 0 || clean.blue != 1) {
            *ink = clean;
            return;
        }
    }
}

bool bta_widget_dark(GtkWidget *at)
{
    at = bta_style_root(at);
    if (!at)
        return false;

    GdkRGBA ink = { 0, 0, 0, 1 };
    ink_undimmed(at, &ink);

    /* Rec. 601 luma, which is what everything else uses for this question. */
    return 0.299 * ink.red + 0.587 * ink.green + 0.114 * ink.blue > 0.5;
}

static JSValue w_get_dark(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewBool(ctx, bta_widget_dark(w->gtk));
}

/*
 * Bring a row into view inside the scrolled window that holds it.
 *
 * `GtkListBox` has no `scroll_to` in GTK4, so this is the arithmetic every
 * scrolled window does: where the row is against the visible page, and the
 * adjustment moved by exactly the difference. It is what the list and column
 * views do internally, and what their 4.12 `scroll_to` wraps -- the four lists
 * share one `Reveal`, and the two that have the function use it.
 *
 * Nothing happens for a row that is already visible, which is the whole point
 * of *minimum scrolling*: a `Reveal` after every selection must not move the
 * view under somebody who is reading it.
 */
void bta_widget_reveal(GtkWidget *target)
{
    GtkWidget *scroll = gtk_widget_get_ancestor(target, GTK_TYPE_SCROLLED_WINDOW);
    if (!scroll)
        return;

    graphene_rect_t r;
    if (!gtk_widget_compute_bounds(target, scroll, &r))
        return;

    GtkAdjustment *v    = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroll));
    double         page = gtk_adjustment_get_page_size(v);
    double         y    = r.origin.y;

    if (y < 0)
        gtk_adjustment_set_value(v, gtk_adjustment_get_value(v) + y);
    else if (y + r.size.height > page)
        gtk_adjustment_set_value(v, gtk_adjustment_get_value(v) + y + r.size.height - page);
}

/* ------------------------------------------------- the runtime's own notes
 *
 * Six things the runtime knows about a widget that the application does not:
 * what the `.form` declared before a translation stood in for it, what a
 * container holds, a form's menus and commands as they were read, a table's
 * declared columns, and a drawing area's painter.
 *
 * **They used to be own properties of the wrapper** -- `__declared`,
 * `__children`, `__menus`, `__actions`, `__columns`, `__painter` -- each defined
 * with the enumerable bit off so that `Dictionary.Keys`, `for...in` and the
 * serialiser would not report them. That was enough for everything that looks
 * and not enough for the thing that does not: a widget's own properties are
 * supposed to *be* its properties, and a mode that refuses a name the class does
 * not have cannot tell one of these from a misspelling. Most of them are created
 * later than the widget besides -- `__columns` when an application assigns
 * `Columns`, `__painter` on the first frame -- so pre-creating them is not open
 * either. The whole argument is `docs/notes/strict-checks.md`.
 *
 * So they live on the struct, reported by `widget_gc_mark` and released by the
 * finalizer, which is what `w->form` and `w->menu` have always done. The four
 * that JavaScript reads keep their old names as **accessors on
 * `Widget.prototype`**, defined below rather than in `widget_props`: an accessor
 * on the prototype is not an own property of anything, so nothing about the
 * widget has changed except where the value sits -- and `rad.js` goes on writing
 * `widget.__declared` exactly as it did.
 */
JSValue *bta_widget_note(BtaWidget *w, BtaNote which)
{
    switch (which) {
    case BTA_NOTE_DECLARED: return &w->declared;
    case BTA_NOTE_CHILDREN: return &w->children;
    case BTA_NOTE_MENUS:    return &w->menus;
    case BTA_NOTE_ACTIONS:  return &w->actions_spec;
    case BTA_NOTE_COLUMNS:  return &w->columns;
    case BTA_NOTE_PAINTER:  return &w->painter;
    case BTA_NOTE_HANDLERS: return &w->handlers;
    case BTA_NOTE_DECIMAL:  return &w->decimal;
    }
    g_assert_not_reached();
}

/*
 * `JS_GetOpaque` and not `bta_this`, which throws: these answer for the runtime
 * and not for an application, and the callers read them the way the own
 * properties they replace were read -- `if (!JS_IsArray(kids)) return`. A throw
 * there would be a pending exception nobody looks at, surfacing somewhere else.
 * Nothing is not a widget here, and if something ever is, the answer is that it
 * has no notes.
 */
static JSValue note_get(JSContext *ctx, JSValueConst this_val, int magic)
{
    BtaWidget *w = JS_GetOpaque(this_val, bta_widget_class_id);
    if (!w)
        return JS_UNDEFINED;

    return JS_DupValue(ctx, *bta_widget_note(w, (BtaNote)magic));
}

static JSValue note_set(JSContext *ctx, JSValueConst this_val, JSValueConst val,
                        int magic)
{
    BtaWidget *w = JS_GetOpaque(this_val, bta_widget_class_id);
    if (!w)
        return JS_UNDEFINED;

    JSValue *slot = bta_widget_note(w, (BtaNote)magic);

    JS_FreeValue(ctx, *slot);
    *slot = JS_DupValue(ctx, val);
    return JS_UNDEFINED;
}

/*
 * The four names JavaScript still knows, put on the root prototype.
 *
 * **This table is not published surface**, which is the one thing to know about
 * it: `tests/api.sh` reads every `JSCFunctionListEntry` in this tree and demands
 * a documented row for each entry, and it skips this one by name and says so
 * where it does -- an exception written down rather than a table hidden from a
 * scanner.
 *
 * `__declared` is the only one with a setter, because `rad.js` leaves the same
 * note the loader does -- a filled-in template, a design value -- and both sides
 * have to reach the same bag. The other three are read from JavaScript and
 * written only here: `Form.Menus`, `Form.Actions` and what `tests/widgets`
 * counts to prove a container really let go of a child.
 */
static const JSCFunctionListEntry widget_notes[] = {
    JS_CGETSET_MAGIC_DEF("__declared", note_get, note_set, BTA_NOTE_DECLARED),
    JS_CGETSET_MAGIC_DEF("__children", note_get, NULL,     BTA_NOTE_CHILDREN),
    JS_CGETSET_MAGIC_DEF("__menus",    note_get, NULL,     BTA_NOTE_MENUS),
    JS_CGETSET_MAGIC_DEF("__actions",  note_get, NULL,     BTA_NOTE_ACTIONS),
};

/* ------------------------------------------------------------ strict checks
 *
 * The flag, and the one line that carries it out. See `bta.h` for what it is
 * for and `docs/notes/strict-checks.md` for why it took the cleanup above to
 * become possible: until those six notes moved onto the struct, sealing a
 * widget would have broken the runtime before it caught anybody's typo.
 */
static bool strict_checks = false;

void bta_strict_want(void) { strict_checks = true; }
bool bta_strict(void)      { return strict_checks; }

void bta_strict_seal(JSContext *ctx, JSValueConst obj)
{
    if (strict_checks)
        JS_PreventExtensions(ctx, obj);
}

/* What rad.js calls after a Record has its fields in place: the same mode, for
 * an object JavaScript builds. The answer is consumed rather than left pending
 * -- a refusal here is the app's to catch, and a dangling exception would
 * surface at whatever the program evaluated next. */
static JSValue js_strict_seal(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv)
{
    (void)this_val;

    if (argc < 1 || !JS_IsObject(argv[0]))
        return JS_ThrowTypeError(ctx, "strictSeal(object) needs an object");
    if (strict_checks && JS_PreventExtensions(ctx, argv[0]) < 0)
        return JS_EXCEPTION;
    return JS_UNDEFINED;
}

void bta_strict_init(JSContext *ctx, JSValueConst global)
{
    JS_SetPropertyStr(ctx, global, "strictSeal",
                      JS_NewCFunction(ctx, js_strict_seal, "strictSeal", 1));
}

/* `Form.Bind`'s listener for one event of one control; again replaces. */
static JSValue js_bind_control(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv)
{
    (void)this_val;
    BtaWidget *w = argc > 0 ? bta_this(ctx, argv[0]) : NULL;

    if (!w)
        return JS_EXCEPTION;
    if (argc < 3 || !JS_IsFunction(ctx, argv[2]))
        return JS_ThrowTypeError(ctx, "bindControl(control, event, fn)");

    const char *event = JS_ToCString(ctx, argv[1]);
    if (!event)
        return JS_EXCEPTION;
    if (!JS_IsObject(w->bound))
        w->bound = JS_NewObjectProto(ctx, JS_NULL);
    int ok = JS_SetPropertyStr(ctx, w->bound, event, JS_DupValue(ctx, argv[2]));

    JS_FreeCString(ctx, event);
    return ok < 0 ? JS_EXCEPTION : JS_UNDEFINED;
}

void bta_bind_hook_install(JSContext *ctx, JSValueConst global)
{
    JS_SetPropertyStr(ctx, global, "bindControl",
                      JS_NewCFunction(ctx, js_bind_control, "bindControl", 3));
}

static const JSCFunctionListEntry widget_props[] = {
    /* Name -> string
     *   how the form reaches it — `BtnSave` in the form's instance methods,
     *   `this.BtnSave` anywhere — and the prefix its handlers carry:
     *   `BtnSave_Click`. A valid JavaScript identifier, unique on the form
     */
    JS_CGETSET_DEF("Name",    w_get_name, w_set_name),
    /* X -> number
     *   the left edge, in the parent's coordinates. **It means something only
     *   inside a container laying out by coordinate**; in a row or a column
     *   the parent decides and this reports where it ended up.
     *   `-32767`..`32767`, like `Y` and `Move`
     */
    JS_CGETSET_MAGIC_DEF("X",       w_get_geom, w_set_geom, GEOM_X),
    /* Y -> number
     *   the top edge, likewise
     */
    JS_CGETSET_MAGIC_DEF("Y",       w_get_geom, w_set_geom, GEOM_Y),
    /* Width -> number
     *   width **requested**: a minimum, not an exact size. Reads the
     *   allocation when nothing was declared. `0`..`32767` (or `-1`, *not
     *   asked*) — a display holds no more, and more was a `BadAlloc` that
     *   killed the process; the same for `Height`, `MinWidth`, `MinHeight`
     *   and `Resize`. Reading it gives what was asked for, falling back to
     *   what GTK allocated when nothing was
     */
    JS_CGETSET_MAGIC_DEF("Width",   w_get_geom, w_set_geom, GEOM_W),
    /* Height -> number
     *   the height, likewise
     */
    JS_CGETSET_MAGIC_DEF("Height",  w_get_geom, w_set_geom, GEOM_H),
    /* The floor a stretched control may not be squeezed below. Only means
     * something on an axis whose HAlign/VAlign is "Fill" -- on any other the
     * drawn size is already the minimum. */
    /* MinWidth -> number
     *   the floor a stretched control may not be squeezed below. Only means
     *   something on an axis whose `HAlign` is `Fill`
     */
    JS_CGETSET_MAGIC_DEF("MinWidth",  w_get_geom, w_set_geom, GEOM_MIN_W),
    /* MinHeight -> number
     *   the same for `VAlign`
     */
    JS_CGETSET_MAGIC_DEF("MinHeight", w_get_geom, w_set_geom, GEOM_MIN_H),
    /* Visible -> boolean
     *   shown or not. `true` by default; a `Form` starts `false` and `Show()`
     *   is what presents it
     */
    JS_CGETSET_MAGIC_DEF("Visible", w_get_flag, w_set_flag, FLAG_VISIBLE),
    /* Enabled -> boolean
     *   answers the mouse and the keyboard. `true` by default, and
     *   **read-only in effect while `Action` is set**: a control that points
     *   at a command takes the command's answer
     */
    JS_CGETSET_MAGIC_DEF("Enabled", w_get_flag, w_set_flag, FLAG_ENABLED),
    /* Action -> string
     *   the **command** this control points at, or `""`. A control that has
     *   one takes its `Enabled` — and its `Text` and `Icon`, when it declared
     *   neither — from the command, and **refuses** to be told an `Enabled`
     *   of its own. Only a control that is pressed can have one; a name that
     *   is not one of the form's `actions` is refused. See
     *   [forms.md](docs/llm/forms.md#actions-one-command-in-several-places)
     */
    JS_CGETSET_DEF("Action", w_get_action, w_set_action),
    /* Focusable -> boolean
     *   can take the keyboard focus. Turn it on for a container that wants
     *   keys — a drawing surface, a board. The answer is the **control's**
     *   and not the outside widget's: a `TextBox` reads `true` while the
     *   entry GTK lays out is not focusable at all, its inner `GtkText` being
     *   where the focus really sits
     */
    JS_CGETSET_MAGIC_DEF("Focusable", w_get_flag, w_set_flag, FLAG_FOCUSABLE),
    /* Focused
     *   whether the focus is **within** it, which is why a `TextBox` answers
     *   `true` while the focus really sits on the entry inside it. **On a
     *   `Form` it is whether the window is the one the user is in**: it
     *   turns `false` when another window is activated and `true` again when
     *   this one is -- measured under a window manager -- and stays `true`
     *   while the window is in front with no control focused (the one that
     *   had the focus disabled), which is what a program asks before
     *   deciding a notification is worth sending
     */
    JS_CGETSET_DEF("Focused", w_get_focused, NULL),
    /* Expand -> boolean
     *   absorbs the slack on both axes — the one word that makes a control
     *   fill the room left over in a row or a column
     */
    JS_CGETSET_MAGIC_DEF("Expand",  w_get_expand, w_set_expand, EXPAND_BOTH),
    /* HExpand -> boolean
     *   the horizontal half of it, when the two answers differ
     */
    JS_CGETSET_MAGIC_DEF("HExpand", w_get_expand, w_set_expand, EXPAND_H),
    /* VExpand -> boolean
     *   absorbs vertical slack
     */
    JS_CGETSET_MAGIC_DEF("VExpand", w_get_expand, w_set_expand, EXPAND_V),
    /* HAlign -> string
     *   `Auto` `Start` `End` `Center` `Fill` — what becomes of it when the
     *   container is not the size the coordinates were drawn for
     */
    JS_CGETSET_MAGIC_DEF("HAlign",  w_get_align,  w_set_align,  ALIGN_H),
    /* VAlign -> string
     *   the same, vertically
     */
    JS_CGETSET_MAGIC_DEF("VAlign",  w_get_align,  w_set_align,  ALIGN_V),
    /* Direction -> string
     *   `LeftToRight` `RightToLeft`, or `""` to inherit the parent's. GTK
     *   carries it to every child, so a box mirrors its order and a label's
     *   `Start` moves to the right; a `Fixed` mirrors its coordinates here
     *   because those are ours
     */
    JS_CGETSET_DEF("Direction", w_get_direction, w_set_direction),
    /* GridColumnSpan -> number
     *   how many columns of a `Grid` it runs under. `1`. Was `ColumnSpan`,
     *   beside a `GridRowSpan` and a `GridColumn` that had the prefix
     */
    JS_CGETSET_DEF("GridColumnSpan", w_get_span, w_set_span),
    /* GridRow -> number
     *   which row of a `Grid` it sits in; `-1` follows the order. `Row` is
     *   already a `TableView` method, so the grid's own word has the prefix
     */
    JS_CGETSET_MAGIC_DEF("GridRow", w_get_grid_pos, w_set_grid_pos, 0),
    /* GridColumn -> number
     *   which column of a `Grid` it sits in; `-1` follows the order. There is
     *   no `Column` for it to take: `Editor` answers one
     */
    JS_CGETSET_MAGIC_DEF("GridColumn", w_get_grid_pos, w_set_grid_pos, 1),
    /* GridRowSpan -> number
     *   how many rows of a `Grid` it runs down. `1`
     */
    JS_CGETSET_DEF("GridRowSpan", w_get_row_span, w_set_row_span),
    /* TabIndex -> number
     *   where Tab reaches it on a surface laid out by coordinate. Sparse,
     *   never renumbered; `0` means *in drawn order*. The IDE edits it as a
     *   list — *Form > Tab order...* — which is the shape a relation needs
     */
    JS_CGETSET_DEF("TabIndex", w_get_tab_index, w_set_tab_index),
    /* Margin -> number
     *   room **around** it: one number for all four sides, never a list. On a
     *   `Form` it insets the contents, a window having no outside. Not a
     *   list.
     */
    JS_CGETSET_DEF("Margin", w_get_margin, w_set_margin),
    /* Style -> string
     *   the CSS classes it wears, space separated: `"card title-3"`. **The
     *   first thing to reach for**: the theme draws `suggested-action`,
     *   `destructive-action`, `dim-label`, `title-1`…`title-4`, `heading`,
     *   `card`, `frame`, `boxed-list`, `toolbar`, `flat`, `linked`, `pill`,
     *   `monospace`; the runtime adds `shared-selection`, for a container
     *   whose tables are one grid: their selection is drawn as focused while
     *   any of them has the focus. A name that could not be a class is refused
     */
    JS_CGETSET_DEF("Style", w_get_style, w_set_style),
    /* Background -> string
     *   any CSS colour — a value, not a reference: `"@view_bg_color"` is one
     *   too, and is refused. **For a ground, `Style` is what to reach for**: a
     *   theme paints a surface with a class, and a control that has to be on the
     *   same ground as another one wears the same class. `""` restores the
     *   theme's. The **exception** to `Style`, for when the colour is data — a
     *   status, a category, a swatch. It reads back as it was written
     *   (`"#e01b24"`, `"white"`), so a saved form keeps its spelling
     */
    JS_CGETSET_MAGIC_DEF("Background", w_get_color, w_set_color, COLOR_BG),
    /* Foreground -> string
     *   likewise, for the text
     */
    JS_CGETSET_MAGIC_DEF("Foreground", w_get_color, w_set_color, COLOR_FG),
    /* Font -> string
     *   a Pango description — `"Cantarell Bold 12"` — or a partial one:
     *   `"Bold"`, `"12"`. `""` restores the theme
     */
    JS_CGETSET_DEF("Font", w_get_font, w_set_font),
    /* Radius -> string
     *   rounded corners, one to four sizes in CSS order: `"8"`, `"8 8 0 0"`.
     *   `""` or all zeroes is square
     */
    JS_CGETSET_DEF("Radius", w_get_radius, w_set_radius),
    /* Padding -> string|number
     *   room **inside** it, one to four sizes. `"0"` asks for none, `""`
     *   takes the theme's
     */
    JS_CGETSET_DEF("Padding", w_get_padding, w_set_padding),
    /* Shortcut -> string|string[]
     *   the key that activates it: `"F5"`, `"<Control>s"`, or a list `["7",
     *   "KP_7"]`. **`Return` and `space` never fire**: the window claims them,
     *   for its default button and for the control with the focus
     */
    JS_CGETSET_DEF("Shortcut", w_get_shortcut, w_set_shortcut),
    /* Shadow -> string
     *   `"x y blur [spread] [colour]"`. One shadow, never inset. A colour
     *   alone or a bare number is refused
     */
    JS_CGETSET_DEF("Shadow", w_get_shadow, w_set_shadow),
    /* Border -> string
     *   width, style and colour in one string: `"2 dashed #3584e4"`
     */
    JS_CGETSET_DEF("Border", w_get_border, w_set_border),
    /* FontScale -> number
     *   a multiplier on whatever size is in force: `1.1` is 110%. `1` is
     *   "nothing said"; `0` is refused
     */
    JS_CGETSET_DEF("FontScale", w_get_scale, w_set_scale),
    /* Opacity -> number
     *   `0`…`1`, where `1` is *nothing said*
     */
    JS_CGETSET_DEF("Opacity", w_get_opacity, w_set_opacity),
    /* Read-only, so the serialiser skips it: it is the desktop's answer and
     * never a form's declaration. */
    /* Dark
     *   whether it is drawn on a dark ground, derived from the ink its text
     *   uses. The same answer `Painter.Dark` gives, and a `Form` raises
     *   `ThemeChange` when the desktop moves it. What a drawing chooses its
     *   palette by
     */
    JS_CGETSET_DEF("Dark", w_get_dark, NULL),
    /* Tooltip -> string
     *   plain text, and `""` is none rather than an empty balloon.
     *   **Translated**
     */
    JS_CGETSET_DEF("Tooltip",    w_get_tooltip,     w_set_tooltip),
    /* AccessibleName -> string
     *   what a screen reader calls it, when the words on it are not enough or
     *   there are none: a button that is only an icon, a picture, a field with
     *   no caption beside it. **A button with only an icon and a `Tooltip` of 60
     *   characters or fewer is named by the tooltip** when this is empty, so the
     *   usual case is said once; this is what wins when it is set. `""` is
     *   nothing said. **Translated**
     */
    JS_CGETSET_MAGIC_DEF("AccessibleName", w_get_a11y, w_set_a11y, A11Y_NAME),
    /* AccessibleDescription -> string
     *   what a screen reader adds after the name -- the sentence of advice that
     *   would be too long to be a name. `""` is none. **Translated**
     */
    JS_CGETSET_MAGIC_DEF("AccessibleDescription", w_get_a11y, w_set_a11y, A11Y_DESCRIPTION),
    /* AccessibleHidden -> boolean
     *   decorative: **a screen reader skips it**, and what is inside it. A
     *   logo, a divider, a drawing that says nothing to be read. Not `Visible`,
     *   which takes it away from everyone. It is also what the IDE's
     *   accessibility check takes as *nothing is missing here*. Default `false`
     */
    JS_CGETSET_DEF("AccessibleHidden", w_get_a11y_hidden, w_set_a11y_hidden),
    /* AccessibleInfo()
     *   what the assistive technologies are told, **read back from GTK**:
     *   `{ Role, Label, Description, LabelledBy, Hidden }` -- the role is GTK's name for
     *   the kind of control (`button`, `text-box`), `Label` and `Description`
     *   are what a screen reader says (an icon-only button's tooltip included,
     *   which no assignment shows), and `LabelledBy` is whether a caption's
     *   `For` points at it, and `Hidden` is whether a screen reader skips it --
     *   `AccessibleHidden`, **or the control not being on screen yet**, which GTK
     *   marks the same way.
     *   Read off the control that takes the focus, which is what is read.
     *   Empty where the desktop has no accessibility at all
     *   (`GTK_A11Y=none`)
     */
    JS_CFUNC_DEF("AccessibleInfo", 0, w_accessible_info),
    /* Cursor -> string
     *   what the pointer looks like over it: `Auto` (nothing said) `Arrow`
     *   `Hand` `Grab` `Grabbing` `Text` `VerticalText` `Wait` `Progress`
     *   `Help` `Crosshair` `Cell` `ContextMenu` `Move` `Scroll` `Copy` `Link`
     *   `NoDrop` `NotAllowed` `ZoomIn` `ZoomOut` `None` `ResizeHorizontal`
     *   `ResizeVertical` `ResizeTopLeft` `ResizeTopRight` `ResizeColumn`
     *   `ResizeRow`. Reaches the parts a control is made of, so it is seen
     *   over an entry's text too — but a *child* control with one of its own
     *   wins, which is why `Form.Cursor = "Wait"` is not a busy pointer for
     *   the whole window
     */
    JS_CGETSET_DEF("Cursor",     w_get_cursor,      w_set_cursor),
    /* DragData -> string
     *   the string that travels when this control is dragged. Empty turns
     *   dragging off
     */
    JS_CGETSET_DEF("DragData",   w_get_drag_data,   w_set_drag_data),
    /* AcceptDrop -> boolean
     *   receives a drop from **this application**, which arrives as
     *   `Drop(data, x, y)`
     */
    JS_CGETSET_DEF("AcceptDrop", w_get_accept_drop, w_set_accept_drop),
    /* Gestures -> boolean
     *   listens for two-finger gestures and flicks: `Transform` and `Swipe` are
     *   raised only while it is `true`. Off by default -- it adds six
     *   controllers -- and claims two fingers on this control so a scroller or
     *   a click above does not also take them
     */
    JS_CGETSET_DEF("Gestures", w_get_gestures, w_set_gestures),
    /* AcceptFiles -> boolean
     *   receives files dragged in from **the desktop**, which arrive as
     *   `FileDrop(paths, x, y)`. Independent of `AcceptDrop`: a control may
     *   take one, the other, or both
     */
    JS_CGETSET_DEF("AcceptFiles", w_get_accept_files, w_set_accept_files),
    /* Menu -> object[]|undefined
     *   a context menu, as the same array of items a form's `menus` uses.
     *   Reassigning replaces it. The items name handlers on the form, so a
     *   control built in code is **added before** its `Menu` is assigned —
     *   before that it is refused with a sentence. **An item's name belongs
     *   to one menu**: a second menu declaring it, or a name already taken by
     *   a control or a member of the form, is refused — one command in
     *   several menus is a form `action` with an `{ "action": … }` item in
     *   each. Rebuilding the same menu is fine. A key an item does not have is
     *   refused by name, and the menu it had stays
     *   @options name, text, children, separator, action, shortcut, enabled, check, dynamic, radio
     */
    JS_CGETSET_DEF("Menu",       w_get_menu,        w_set_menu),
    /* PopupMenu(x, y)
     *   opens that menu at a point in this control's own coordinates — how a
     *   button that drops a menu is built
     */
    JS_CFUNC_DEF("PopupMenu", 2, w_popup_menu),
    /* Show()
     *   makes it visible
     */
    JS_CFUNC_DEF("Show",     0, w_show),
    /* Hide()
     *   makes it invisible. A hidden control **keeps its place in the tree**
     *   and its position in a box
     */
    JS_CFUNC_DEF("Hide",     0, w_hide),
    /* Move(x, y)
     *   `X` and `Y` together, because that reads better in a loop
     */
    JS_CFUNC_DEF("Move",     2, w_move),
    /* Resize(width, height)
     *   sets `Width` and `Height` together; on a shown `Form` it is the
     *   window's size, asked again for a few frames so that a configure for an
     *   earlier size cannot undo it
     */
    JS_CFUNC_DEF("Resize",   2, w_resize),
    /* SizeRequest()
     *   `[width, height]` as requested, with `-1` on an axis nobody declared.
     *   What the serialiser asks, so that a measurement never becomes a floor
     */
    JS_CFUNC_DEF("SizeRequest", 0, w_size_request),
    /* SetFocus()
     *   gives it the keyboard focus. In a list it arrives on the row
     *   selected
     */
    JS_CFUNC_DEF("SetFocus", 0, w_set_focus),
    /* Delete()
     *   removes it **and destroys it**. What is in it goes too
     */
    JS_CFUNC_DEF("Delete",   0, w_delete),
    /* Emit(event, ...args)
     *   raises an event that arrives by name on the host form. **What a
     *   component announces itself with**
     */
    JS_CFUNC_DEF("Emit",     1, w_emit),
    /* On(event, fn)
     *   installs **this control's own** handler for an event, for a control
     *   built in code: no name, and nothing left on the form to delete.
     *   Installing again replaces; `On(event, null)` removes; it answers with
     *   the control, so it chains. The handler is called with `this`
     *   undefined; an event name that is not in `EventNames()` throws, and so
     *   does installing one the form already answers by name — a control has
     *   one handler for one event, refused at `On`, at a rename, and at the
     *   `Add` that brings the control to that form. It is also how a
     *   `Component` added from code is heard: its `Emit` finds this before
     *   the `<name>_<event>` road
     */
    JS_CFUNC_DEF("On",       2, w_on),
    /* OriginIn(container)
     *   `[x, y]`: where this widget's corner is in that container's space
     */
    JS_CFUNC_DEF("OriginIn", 1, w_origin_in),
    /* Bounds([container]) -> { X, Y, Width, Height }
     *   `{ X, Y, Width, Height }`: what GTK really allocated -- the face the
     *   control draws, border and padding included -- in window coordinates or
     *   in the coordinates of the container you pass. `{0, 0}` in size until
     *   the control has been laid out
     */
    JS_CFUNC_DEF("Bounds",   1, w_bounds),
    /* ClientBounds([container]) -> { X, Y, Width, Height }
     *   `{ X, Y, Width, Height }`: the room inside -- where a container's
     *   children go, inside its border and padding (and below a form's menu
     *   bar), which is the space their `X`/`Y` are measured in. For a control
     *   with no children, its face less border and padding
     */
    JS_CFUNC_DEF("ClientBounds", 1, w_client_bounds),
    /* Capture() -> Bytes
     *   the control's content as a PNG, at the pixels GTK gave its content box
     *   (inside border and padding, the room `ClientBounds` reports -- not the
     *   desktop around it or a window's decorations). **It must be on screen
     *   and allocated**: a hidden control or one not yet laid out refuses
     *   rather than answering an empty image
     */
    JS_CFUNC_DEF("Capture",  0, w_capture),
    /* PropertyOptions(name) -> string[]
     *   the exact strings that property accepts, or an empty list. What fills
     *   a drop-down in the property grid, and the reason a list of values is
     *   never typed twice
     */
    JS_CFUNC_DEF("PropertyOptions", 1, w_property_options),
    /* TextProperties()
     *   which of this control's properties hold prose, which is what the
     *   catalogue collects and what a designer offers to translate
     */
    JS_CFUNC_DEF("TextProperties", 0, w_text_properties),
    /* EventNames()
     *   the events it raises, **most derived first**: `[0]` is the one a
     *   double click in the designer writes a handler for
     */
    JS_CFUNC_DEF("EventNames",     0, w_event_names),
    /* StyleRule()
     *   the CSS rule this widget's own class currently carries
     */
    JS_CFUNC_DEF("StyleRule",      0, w_style_rule),
    /* CssNode()
     *   the GTK node name it is styled as (`"button"`, `"entry"`)
     */
    JS_CFUNC_DEF("CssNode",        0, w_css_node),
    /* Detach from the current parent without destroying the widget. Needed
     * for re-parenting in GTK 4, where a container refuses
     * a widget that already has a parent. */
    /* Remove()
     *   detaches it from its parent **without destroying it**, so it can be
     *   put somewhere else
     */
    JS_CFUNC_DEF("Remove",   0, w_remove),
    /* Raise()
     *   to the top of the painting order, among its siblings on a surface
     */
    JS_CFUNC_MAGIC_DEF("Raise", 0, w_restack, STACK_RAISE),
    /* Lower()
     *   and to the bottom
     */
    JS_CFUNC_MAGIC_DEF("Lower", 0, w_restack, STACK_LOWER),
    /* MoveForward()
     *   **one place** toward the front, among its siblings -- `Raise` takes it
     *   all the way. A `Fixed`, a box, a grid, a stack, a notebook, a `Flow`
     *   and a `RowList` all answer; a split and an aspect frame have no next
     *   place and do nothing
     */
    JS_CFUNC_MAGIC_DEF("MoveForward", 0, w_restack, STACK_FORWARD),
    /* MoveBackward()
     *   one place toward the back, where `Lower` goes all the way
     */
    JS_CFUNC_MAGIC_DEF("MoveBackward", 0, w_restack, STACK_BACKWARD),
};

const JSCFunctionListEntry *bta_widget_base_props(int *count)
{
    *count = (int)G_N_ELEMENTS(widget_props);
    return widget_props;
}

/* ---------------------------------------------------------------- mouse */

/*
 * Every widget reports MouseDown/MouseUp/MouseMove with coordinates relative
 * to itself.  The controllers sit in the bubble phase, so a control's own
 * behaviour (a Button's click) still happens first and these are additive.
 */
static void emit_mouse(BtaWidget *w, const char *event, double x, double y,
                       int button, GdkModifierType state)
{
    JSContext *ctx = w->ctx;
    JSValue    argv[5] = {
        JS_NewFloat64(ctx, x),
        JS_NewFloat64(ctx, y),
        JS_NewInt32(ctx, button),
        JS_NewBool(ctx, (state & GDK_CONTROL_MASK) != 0),
        JS_NewBool(ctx, (state & GDK_SHIFT_MASK) != 0),
    };

    bta_emit(w, event, 5, argv);

    for (int i = 0; i < 5; i++)
        JS_FreeValue(ctx, argv[i]);
}

/*
 * The menu of the nearest widget that has one, starting here and walking out.
 *
 * A control that handles the press keeps it -- a Button does -- so the event
 * never reaches the container it sits in, and a container's context menu would
 * work everywhere except over its own contents. Walking up from the widget
 * that *did* see the click is what makes "right click anything inside this
 * panel" mean what it says, while a control with a menu of its own still
 * answers first.
 *
 * The point comes along, translated into whichever widget ends up showing the
 * menu, so it still opens where the pointer is.
 */
static gboolean popup_nearest(BtaWidget *w, double x, double y)
{
    if (!w)
        return FALSE;

    for (GtkWidget *at = w->gtk; at; at = gtk_widget_get_parent(at)) {
        BtaWidget *cw = g_object_get_data(G_OBJECT(at), BTA_WIDGET_QUARK);
        if (!cw || !cw->popup)
            continue;

        graphene_point_t p = GRAPHENE_POINT_INIT((float)x, (float)y);
        if (cw != w &&
            !gtk_widget_compute_point(w->gtk, cw->gtk,
                                      &GRAPHENE_POINT_INIT((float)x, (float)y), &p))
            continue;

        bta_menu_popup_show(cw, p.x, p.y);
        return TRUE;
    }
    return FALSE;
}

/*
 * What a press leaves behind for a cancel to read: a `GtkGestureClick` follows
 * one point at a time and, **by design**, cancels its sequence -- `cancel`, and
 * no `released` -- when a second finger arrives or a parent or a drag source
 * claims it.  So `MouseDown` without `MouseUp` is a sequence taken away, and
 * `MouseCancel` is how a program is told.
 */
typedef struct { double x, y; gboolean down; } MouseState;
#define MOUSE_STATE_KEY "bta-mouse-state"
/* When this control's scroll last carried a fraction: a pad's two-finger
 * scroll and a wheel's notch are the same event, and only the stream tells
 * them apart. Per controller, so one control's pad cannot colour another's
 * wheel. */
#define WHEEL_TOUCH_KEY "bta-wheel-touch"

static void mouse_state_note(GtkGesture *g, double x, double y, gboolean down)
{
    MouseState *ms = g_object_get_data(G_OBJECT(g), MOUSE_STATE_KEY);
    if (!ms)
        return;
    ms->x = x;
    ms->y = y;
    ms->down = down;
}

static void on_mouse_pressed(GtkGestureClick *g, int n_press,
                             double x, double y, gpointer user_data)
{
    int button = (int)gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(g));
    GdkModifierType state =
        gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(g));

    if (!bta_crossings_raise(user_data))
        return;
    mouse_state_note(GTK_GESTURE(g), x, y, TRUE);
    emit_mouse(user_data, "MouseDown", x, y, button, state);

    /* GTK reports the first press too, so MouseDown always fires before
     * DblClick -- a handler for both sees the press then the double. */
    if (n_press == 2)
        emit_mouse(user_data, "DblClick", x, y, button, state);

    /* The right button opens the context menu if there is one, *after* the
     * event was reported: additive like the rest, so an application that would
     * rather answer the click itself simply declares no menu. */
    if (button == GDK_BUTTON_SECONDARY)
        popup_nearest(user_data, x, y);
}

static void on_mouse_released(GtkGestureClick *g, int n_press,
                              double x, double y, gpointer user_data)
{
    if (!bta_crossings_raise(user_data))
        return;
    mouse_state_note(GTK_GESTURE(g), x, y, FALSE);
    emit_mouse(user_data, "MouseUp", x, y,
               (int)gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(g)),
               gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(g)));
}

/*
 * LongPress(x, y): a press held still for about half a second, from **any**
 * pointer -- a program that listens asked for it.  What is *not* for any
 * pointer is the context menu: a mouse has a button for it, a finger and a pen
 * do not, so only a long press that began as a touch or with a pen's tool opens
 * the menu of the nearest widget that has one, as the secondary button does.
 * The menu taking it claims the sequence, so the click that would otherwise
 * follow the release is cancelled (`MouseCancel`) and nothing underneath fires.
 */
static void on_long_pressed(GtkGestureLongPress *g, double x, double y, gpointer user_data)
{
    BtaWidget        *w   = user_data;
    GtkWidget        *wd  = w->gtk;
    GdkEventSequence *seq = gtk_gesture_single_get_current_sequence(GTK_GESTURE_SINGLE(g));
    GdkEvent         *ev  = gtk_gesture_get_last_event(GTK_GESTURE(g), seq);
    gboolean          finger = FALSE;

    if (ev) {
        GdkEventType t = gdk_event_get_event_type(ev);
        finger = t == GDK_TOUCH_BEGIN || t == GDK_TOUCH_UPDATE || t == GDK_TOUCH_END ||
                 gdk_event_get_device_tool(ev) != NULL;
    }

    /* The handler can delete what raised it: hold the widget across it. */
    g_object_ref(wd);

    JSContext *ctx = w->ctx;
    JSValue    argv[2] = { JS_NewFloat64(ctx, x), JS_NewFloat64(ctx, y) };

    bta_emit(w, "LongPress", 2, argv);
    JS_FreeValue(ctx, argv[0]);
    JS_FreeValue(ctx, argv[1]);

    if (finger && g_object_get_data(G_OBJECT(wd), BTA_WIDGET_QUARK) == w &&
        popup_nearest(w, x, y))
        gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_CLAIMED);

    g_object_unref(wd);
}

typedef struct { GWeakRef widget; double x, y; } MouseCancelJob;

/* The event is raised from an idle and not from the signal: a gesture is reset
 * when its widget is hidden or disposed, and no JavaScript runs inside a GTK
 * signal that does either.  The job holds a weak reference and nothing of
 * ours; a control gone in the meantime is just gone. */
static gboolean mouse_cancel_idle(gpointer data)
{
    MouseCancelJob *job = data;
    GtkWidget      *wd  = g_weak_ref_get(&job->widget);

    if (wd) {
        BtaWidget *w = g_object_get_data(G_OBJECT(wd), BTA_WIDGET_QUARK);
        if (w) {
            JSContext *ctx = w->ctx;
            JSValue    argv[2] = { JS_NewFloat64(ctx, job->x), JS_NewFloat64(ctx, job->y) };

            bta_emit(w, "MouseCancel", 2, argv);
            JS_FreeValue(ctx, argv[0]);
            JS_FreeValue(ctx, argv[1]);
        }
        g_object_unref(wd);
    }
    g_weak_ref_clear(&job->widget);
    g_free(job);
    return G_SOURCE_REMOVE;
}

static void on_mouse_cancelled(GtkGesture *g, GdkEventSequence *sequence,
                               gpointer user_data)
{
    MouseState *ms = g_object_get_data(G_OBJECT(g), MOUSE_STATE_KEY);
    BtaWidget  *w  = user_data;

    /* A cancel with no press before it is not something to report. */
    if (!ms || !ms->down)
        return;
    ms->down = FALSE;

    MouseCancelJob *job = g_new0(MouseCancelJob, 1);
    double x = ms->x, y = ms->y;

    gtk_gesture_get_point(g, sequence, &x, &y);     /* the last point, when it still has one */
    job->x = x;
    job->y = y;
    g_weak_ref_init(&job->widget, w->gtk);
    g_idle_add_full(G_PRIORITY_HIGH, mouse_cancel_idle, job, NULL);
}

static void on_mouse_motion(GtkEventControllerMotion *c,
                            double x, double y, gpointer user_data)
{
    /* `MouseEnter` before the move that brought it */
    if (!bta_crossings_raise(user_data))
        return;
    emit_mouse(user_data, "MouseMove", x, y, 0,
               gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(c)));
}

/*
 * KeyPress(key, ctrl, shift, alt).  `key` is a name like "Delete", "Left" or
 * "s" -- what a shortcut is written in terms of, not a raw keycode.  A handler
 * that returns true consumes the key, which is how the designer can use the
 * arrows without the focus walking away.
 */
static gboolean on_key_pressed(GtkEventControllerKey *c, guint keyval,
                               guint keycode, GdkModifierType state,
                               gpointer user_data)
{
    BtaWidget *w   = user_data;
    JSContext *ctx = w->ctx;

    const char *name = gdk_keyval_name(keyval);
    JSValue argv[4] = {
        JS_NewString(ctx, name ? name : ""),
        JS_NewBool(ctx, (state & GDK_CONTROL_MASK) != 0),
        JS_NewBool(ctx, (state & GDK_SHIFT_MASK) != 0),
        JS_NewBool(ctx, (state & GDK_ALT_MASK) != 0),
    };

    JSValue r = bta_emit_answer(w, "KeyPress", 4, argv, NULL);
    gboolean handled = JS_ToBool(ctx, r) > 0;

    JS_FreeValue(ctx, r);
    for (int i = 0; i < 4; i++)
        JS_FreeValue(ctx, argv[i]);

    /*
     * Escape presses the form's Cancel button -- **after** the handler, and only
     * if nothing consumed the key. A `Form_KeyPress` that returns true wins,
     * because code written for this form beats a declaration made about it.
     *
     * Nothing happens without a Cancel button, and that is the whole answer:
     * Qt and GTK3 close a dialog on Escape whether it asked to or not, and this
     * runtime deliberately does not -- a window that discards work on a stray
     * keystroke is a decision that has to be made out loud.  What the Cancel
     * button does then goes through `Close()` like any other close, so a
     * `Form_Close` that vetoes (see `on_close_request`) governs Escape too.
     */
    if (!handled && w->is_form && keyval == GDK_KEY_Escape) {
        BtaWidget *btn = bta_widget_flagged(w, true);

        /* Insensitive means the form is saying no right now, and Escape is not
         * a way around what a disabled button already refuses. */
        if (btn && btn->gtk && gtk_widget_get_sensitive(btn->gtk)) {
            g_signal_emit_by_name(btn->gtk, "clicked");
            handled = TRUE;
        }
    }

    return handled ? GDK_EVENT_STOP : GDK_EVENT_PROPAGATE;
}

/*
 * Focus, which an application has to be able to see.
 *
 * A field that checks what was typed does it when the control is *done* being
 * edited, and done is either Enter or the focus moving on -- so without this,
 * "when the user leaves this box" cannot be said at all.  (It is also the one
 * prerequisite docs/plans/data-plan.md names for binding a record to a form.)
 *
 * `enter`/`leave` and not `notify::is-focus`, because the question is about the
 * *control* and not the widget: a TextBox's focus really sits on the GtkText
 * inside the entry, and an editor's on the view inside its scroller.  The
 * controller on the outer widget reports focus arriving at it *or any descendant*,
 * which is what a form is asking about.
 */
/*
 * **What a crossing says is raised when GTK has finished it, not while it
 * walks.**  `enter` and `leave`, of the focus, the pointer and a drag, come from the
 * middle of a walk over the widgets left and entered
 * (`synthesize_focus_change_events`, `gtk_synthesize_crossing_events`), which
 * asks each for its parent as it goes.  A handler that rebuilt what was being
 * entered -- a filter box whose `LostFocus` fills the table just clicked, a
 * `MouseLeave` that does -- took a row out from under it: the walk looked for
 * the common ancestor from a NULL, for ever or into a crash.  So they are
 * queued, and raised in their order at the first safe moment:
 *
 *   - **The focus**: the window's `notify::focus-widget`, the last thing it
 *     does and still inside the call that moved the focus.  That keeps what a
 *     program counts on: `SetFocus()` returns with both raised, and a field's
 *     `LostFocus` comes before the `Select` of the table it was left for.  An
 *     idle would have written the field into the record chosen next.  A window
 *     becoming active or not ends the same walk in `notify::is-active`.
 *   - **The pointer and a drag**: GTK says nothing at the end, so the next thing the same
 *     event raises asks for them first (`bta_crossings_raise`), and an idle
 *     ahead of any other event raises them when there is nothing next.
 */
typedef struct {
    GWeakRef  gtk;       /* the control, which a handler before this may delete */
    CrossKind kind;
    double    x, y;
    char     *data;      /* what is dragged, for `DragEnter` */
} Crossing;

#define FOCUS_WATCH_KEY "bta-focus-watch"

static GQueue crossings = G_QUEUE_INIT;
static guint  crossings_idle;

static void crossing_raise(BtaWidget *w, const Crossing *c)
{
    JSContext *ctx = w->ctx;

    switch (c->kind) {
    case CROSS_GOT:       bta_emit(w, "GotFocus", 0, NULL);   break;
    case CROSS_LOST:      bta_emit(w, "LostFocus", 0, NULL);  break;
    case CROSS_LEAVE:     bta_emit(w, "MouseLeave", 0, NULL); break;
    case CROSS_ROWS_LEFT: bta_table_rows_left(w);             break;
    case CROSS_DRAG_LEAVE: bta_emit(w, "DragLeave", 0, NULL); break;
    case CROSS_DRAG_ENTER: {
        JSValue argv[3] = { JS_NewString(ctx, c->data ? c->data : ""),
                            JS_NewFloat64(ctx, c->x), JS_NewFloat64(ctx, c->y) };

        bta_emit(w, "DragEnter", 3, argv);
        for (int i = 0; i < 3; i++)
            JS_FreeValue(ctx, argv[i]);
        break;
    }
    case CROSS_ENTER: {
        JSValue argv[2] = { JS_NewFloat64(ctx, c->x), JS_NewFloat64(ctx, c->y) };

        bta_emit(w, "MouseEnter", 2, argv);
        JS_FreeValue(ctx, argv[0]);
        JS_FreeValue(ctx, argv[1]);
        break;
    }
    }
}

static void crossings_raise(void)
{
    Crossing *c;

    /* Taken off before it is raised: a handler that moves the focus comes back
     * in here, and raises what was left first. */
    while ((c = g_queue_pop_head(&crossings))) {
        GObject   *g = g_weak_ref_get(&c->gtk);
        BtaWidget *w = g ? g_object_get_data(g, BTA_WIDGET_QUARK) : NULL;

        if (w) {
            JSContext *ctx  = w->ctx;
            JSValue    self = JS_DupValue(ctx, w->self);

            crossing_raise(w, c);
            JS_FreeValue(ctx, self);
        }
        g_clear_object(&g);
        g_weak_ref_clear(&c->gtk);
        g_free(c->data);
        g_free(c);
    }
}

/* For a handler about to raise an event of `w`'s own.  False when one of the
 * waiting ones deleted it, and then `w` is not to be read. */
bool bta_crossings_raise(BtaWidget *w)
{
    GWeakRef ref;

    if (g_queue_is_empty(&crossings))
        return true;
    g_weak_ref_init(&ref, w->gtk);
    crossings_raise();

    GObject *g     = g_weak_ref_get(&ref);
    bool     alive = g && g_object_get_data(g, BTA_WIDGET_QUARK) == (gpointer)w;

    g_clear_object(&g);
    g_weak_ref_clear(&ref);
    return alive;
}

static gboolean crossings_idle_cb(gpointer data)
{
    (void)data;
    crossings_idle = 0;
    crossings_raise();
    return G_SOURCE_REMOVE;
}

static void crossing_queue(BtaWidget *w, CrossKind kind, double x, double y,
                           const char *data)
{
    Crossing *c = g_new0(Crossing, 1);

    g_weak_ref_init(&c->gtk, w->gtk);
    c->kind = kind;
    c->x    = x;
    c->y    = y;
    c->data = g_strdup(data);
    g_queue_push_tail(&crossings, c);
    /* Ahead of GDK's own events, so nothing the person does next overtakes it. */
    if (!crossings_idle)
        crossings_idle = g_idle_add_full(G_PRIORITY_HIGH, crossings_idle_cb, NULL, NULL);
}

void bta_crossing_rows_left(BtaWidget *w)
{
    crossing_queue(w, CROSS_ROWS_LEFT, 0, 0, NULL);
}

static void on_window_focus_moved(GObject *window, GParamSpec *pspec, gpointer data)
{
    (void)window; (void)pspec; (void)data;
    crossings_raise();
}

static void focus_queue(BtaWidget *w, CrossKind kind)
{
    GtkRoot *root = gtk_widget_get_root(w->gtk);

    crossing_queue(w, kind, 0, 0, NULL);
    /* The window is known only now: a control is made before it is in one. */
    if (GTK_IS_WINDOW(root) && !g_object_get_data(G_OBJECT(root), FOCUS_WATCH_KEY)) {
        g_object_set_data(G_OBJECT(root), FOCUS_WATCH_KEY, GINT_TO_POINTER(1));
        g_signal_connect(root, "notify::focus-widget",
                         G_CALLBACK(on_window_focus_moved), NULL);
        g_signal_connect(root, "notify::is-active",
                         G_CALLBACK(on_window_focus_moved), NULL);
    }
}

static void on_focus_enter(GtkEventControllerFocus *c, gpointer user_data)
{
    (void)c;
    focus_queue(user_data, CROSS_GOT);
}

static void on_focus_leave(GtkEventControllerFocus *c, gpointer user_data)
{
    (void)c;
    focus_queue(user_data, CROSS_LOST);
}

/*
 * The pointer arriving and leaving.
 *
 * `MouseMove` says where the pointer is; these say *whether* it is here at all,
 * which is the question a control that highlights itself is asking and cannot
 * answer from motion alone -- there is no motion event for having left.
 */
static void on_mouse_enter(GtkEventControllerMotion *c, double x, double y,
                           gpointer user_data)
{
    (void)c;
    crossing_queue(user_data, CROSS_ENTER, x, y, NULL);
}

static void on_mouse_leave(GtkEventControllerMotion *c, gpointer user_data)
{
    (void)c;
    crossing_queue(user_data, CROSS_LEAVE, 0, 0, NULL);
}

/*
 * The wheel. `dx`/`dy` are how far it turned, in the units GTK reports -- one
 * notch is 1.0 on a wheel and a fraction on a touchpad, which is the difference
 * a handler is entitled to see rather than have rounded away for it.
 *
 * Returning true consumes it, as `KeyPress` does: a control that scrolls itself
 * has to be able to stop the scroller it sits in from scrolling too.
 */
static gboolean on_mouse_scroll(GtkEventControllerScroll *c, double dx, double dy,
                                gpointer user_data)
{
    BtaWidget *w = user_data;

    /*
     * Fingers or a wheel: a touchpad's two-finger scroll is the same event as a
     * wheel's notch and means something else -- *move the content*, where a notch
     * is *a step*.  GTK 4 does not say which: the event's device is the master
     * pointer (a pad's scroll answered `mouse`, measured) and its unit is `wheel`
     * for both.  What does tell them apart is the number: a wheel turns whole
     * notches and a pad reports fractions, a pad's stream is dense (7 ms), and a
     * whole number inside one is still the pad.  So it is *inferred*, from a
     * fraction now or one in the last 200 ms -- **on this control's own
     * controller**, since a pad scroll here must not make the next wheel notch
     * over another control read as fingers.
     */
    gint64  *last_fraction = g_object_get_data(G_OBJECT(c), WHEEL_TOUCH_KEY);
    gint64   now  = g_get_monotonic_time();
    gboolean frac = fabs(dx - round(dx)) > 0.001 || fabs(dy - round(dy)) > 0.001;

    if (frac && last_fraction)
        *last_fraction = now;
    gboolean touch = frac ||
        (last_fraction && *last_fraction && now - *last_fraction < 200000);

    JSValue argv[3] = { JS_NewFloat64(w->ctx, dx), JS_NewFloat64(w->ctx, dy),
                        JS_NewBool(w->ctx, touch) };
    JSValue r = bta_emit_answer(w, "MouseWheel", 3, argv, NULL);

    gboolean handled = JS_ToBool(w->ctx, r) > 0;
    JS_FreeValue(w->ctx, r);
    for (int i = 0; i < 3; i++)
        JS_FreeValue(w->ctx, argv[i]);
    return handled ? GDK_EVENT_STOP : GDK_EVENT_PROPAGATE;
}

/*
 * The key going up.
 *
 * The other half of `KeyPress`, and the half a control that does something *for
 * as long as a key is held* needs -- the arrows nudging a selection, a modifier
 * changing what a drag means. Nothing is consumable here: a release that could
 * be swallowed would leave whoever was watching for it holding a key forever.
 */
static void on_key_released(GtkEventControllerKey *c, guint keyval, guint keycode,
                            GdkModifierType state, gpointer user_data)
{
    BtaWidget  *w    = user_data;
    JSContext  *ctx  = w->ctx;
    const char *name = gdk_keyval_name(keyval);

    JSValue argv[4] = {
        JS_NewString(ctx, name ? name : ""),
        JS_NewBool(ctx, (state & GDK_CONTROL_MASK) != 0),
        JS_NewBool(ctx, (state & GDK_SHIFT_MASK) != 0),
        JS_NewBool(ctx, (state & GDK_ALT_MASK) != 0),
    };
    JSValue r = bta_emit_answer(w, "KeyRelease", 4, argv, NULL);

    JS_FreeValue(ctx, r);
    for (int i = 0; i < 4; i++)
        JS_FreeValue(ctx, argv[i]);
}

/* The key controller behind `KeyPress`, kept on the widget so a control that
 * types text (`DrawingArea.InputMethod`) can put an input method in front of it. */
#define KEYS_KEY "bta-key-controller"

GtkEventController *bta_widget_keys(BtaWidget *w)
{
    return w && w->gtk ? g_object_get_data(G_OBJECT(w->gtk), KEYS_KEY) : NULL;
}

/* Named for the mouse and long since about more than it: this is where every
 * controller a widget gets by default is installed. */
static void attach_mouse(BtaWidget *w)
{
    GtkGesture *click = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click), 0);   /* any button */
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(click),
                                               GTK_PHASE_BUBBLE);
    g_signal_connect(click, "pressed",  G_CALLBACK(on_mouse_pressed),  w);
    g_signal_connect(click, "released", G_CALLBACK(on_mouse_released), w);
    g_signal_connect(click, "cancel",   G_CALLBACK(on_mouse_cancelled), w);
    /* A second finger does not cancel the click, it *ends* it: measured with a
     * virtual touch screen, `end` arrives and neither `released` nor `cancel`
     * does.  After the class handler, which is what raises `released` on a
     * click that did finish, so only a press still marked down is reported. */
    g_signal_connect_after(click, "end", G_CALLBACK(on_mouse_cancelled), w);
    g_object_set_data_full(G_OBJECT(click), MOUSE_STATE_KEY, g_new0(MouseState, 1), g_free);
    gtk_widget_add_controller(w->gtk, GTK_EVENT_CONTROLLER(click));

    GtkGesture *hold = gtk_gesture_long_press_new();
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(hold), GTK_PHASE_BUBBLE);
    g_signal_connect(hold, "pressed", G_CALLBACK(on_long_pressed), w);
    gtk_widget_add_controller(w->gtk, GTK_EVENT_CONTROLLER(hold));

    GtkEventController *motion = gtk_event_controller_motion_new();
    gtk_event_controller_set_propagation_phase(motion, GTK_PHASE_BUBBLE);
    g_signal_connect(motion, "motion", G_CALLBACK(on_mouse_motion), w);
    g_signal_connect(motion, "enter",  G_CALLBACK(on_mouse_enter),  w);
    g_signal_connect(motion, "leave",  G_CALLBACK(on_mouse_leave),  w);
    gtk_widget_add_controller(w->gtk, motion);

    /* Both axes, because a touchpad reports both and a handler that only ever
     * hears about one would be a scroll that works on a mouse. */
    GtkEventController *scroll =
        gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_BOTH_AXES);
    gtk_event_controller_set_propagation_phase(scroll, GTK_PHASE_BUBBLE);
    g_signal_connect(scroll, "scroll", G_CALLBACK(on_mouse_scroll), w);
    g_object_set_data_full(G_OBJECT(scroll), WHEEL_TOUCH_KEY,
                           g_new0(gint64, 1), g_free);
    gtk_widget_add_controller(w->gtk, scroll);

    /* Bubble, so whatever has focus gets first refusal: typing in a text box
     * must not reach the form's shortcuts. */
    GtkEventController *keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_BUBBLE);
    g_signal_connect(keys, "key-pressed",  G_CALLBACK(on_key_pressed),  w);
    g_signal_connect(keys, "key-released", G_CALLBACK(on_key_released), w);
    gtk_widget_add_controller(w->gtk, keys);
    g_object_set_data(G_OBJECT(w->gtk), KEYS_KEY, keys);

    /* Held as well as added, because `Focused` asks the controller: whether the
     * focus is *within* a widget is a question only it can answer, and GTK's
     * has_focus() is about the widget itself -- which for a TextBox is never the
     * one holding it. */
    GtkEventController *focus = gtk_event_controller_focus_new();
    g_signal_connect(focus, "enter", G_CALLBACK(on_focus_enter), w);
    g_signal_connect(focus, "leave", G_CALLBACK(on_focus_leave), w);
    gtk_widget_add_controller(w->gtk, focus);
    g_object_set_data(G_OBJECT(w->gtk), FOCUS_KEY, focus);
}

/* -------------------------------------------------------------- packing */

BtaWidget *bta_slot_child(GtkWidget *child)
{
    BtaWidget *w = g_object_get_data(G_OBJECT(child), BTA_WIDGET_QUARK);
    if (w)
        return w;

    /* GtkListBox and GtkFlowBox both wrap whatever is appended in a holder of
     * their own, so what the slot reports is that holder and the widget is its
     * child. */
    if (GTK_IS_LIST_BOX_ROW(child)) {
        GtkWidget *inner = gtk_list_box_row_get_child(GTK_LIST_BOX_ROW(child));
        if (inner)
            return g_object_get_data(G_OBJECT(inner), BTA_WIDGET_QUARK);
    }
    if (GTK_IS_FLOW_BOX_CHILD(child)) {
        GtkWidget *inner = gtk_flow_box_child_get_child(GTK_FLOW_BOX_CHILD(child));
        if (inner)
            return g_object_get_data(G_OBJECT(inner), BTA_WIDGET_QUARK);
    }
    return NULL;
}

GtkWidget *bta_child_holder(GtkWidget *child)
{
    GtkWidget *p = child ? gtk_widget_get_parent(child) : NULL;

    return (p && (GTK_IS_LIST_BOX_ROW(p) || GTK_IS_FLOW_BOX_CHILD(p))) ? p : child;
}

GtkWidget *bta_slot_first_child(GtkWidget *slot)
{
    if (!slot)
        return NULL;

    return gtk_widget_get_first_child(slot);
}

int bta_container_count(GtkWidget *slot)
{
    int n = 0;

    for (GtkWidget *c = bta_slot_first_child(slot); c;
         c = gtk_widget_get_next_sibling(c))
        if (bta_slot_child(c))
            n++;
    return n;
}

/* See bta.h. The state hangs from the GTK widget, which is held across the
 * emit: the handler may delete the control. */
typedef struct {
    int    depth;       /* handlers of this event running now */
    int    in_signal;   /* ...and how many of them GTK called */
    bool   echo;        /* GTK owes one repeat, for what was said already */
    gint64 last;        /* the value last said */
} ChangeState;

static ChangeState *change_state(BtaWidget *w)
{
    ChangeState *st = g_object_get_data(G_OBJECT(w->gtk), "bta-change");

    if (!st) {
        st = g_new0(ChangeState, 1);
        g_object_set_data_full(G_OBJECT(w->gtk), "bta-change", st, g_free);
    }
    return st;
}

static void change_raise(BtaWidget *w, const char *event, gint64 now,
                         int argc, int arg)
{
    JSValue argv = JS_NewInt32(w->ctx, arg);      /* a number: nothing to free */

    GtkWidget   *held = g_object_ref(w->gtk);
    ChangeState *st   = change_state(w);

    st->last = now;
    st->depth++;
    bta_emit(w, event, argc, &argv);
    st->depth--;
    g_object_unref(held);
}

static void change_signal(BtaWidget *w, const char *event, gint64 now,
                          int argc, int arg)
{
    GtkWidget   *held = g_object_ref(w->gtk);
    ChangeState *st   = change_state(w);
    bool         echo = st->echo;

    st->echo = false;
    if (!echo || now != st->last) {
        st->in_signal++;
        change_raise(w, event, now, argc, arg);
        st->in_signal--;
    }
    g_object_unref(held);
}

static void change_settle(BtaWidget *w, const char *event, gint64 now,
                          int argc, int arg)
{
    ChangeState *st = g_object_get_data(G_OBJECT(w->gtk), "bta-change");

    if (!st)                      /* it never raised one: it is not inside one */
        return;
    if (!st->depth) {
        st->echo = false;         /* GTK has said all it had to say */
        return;
    }
    if (st->in_signal)
        st->echo = true;
    if (now != st->last)
        change_raise(w, event, now, argc, arg);
}

void bta_change_raise(BtaWidget *w, const char *event, gint64 now)
{
    change_raise(w, event, now, 0, 0);
}

void bta_change_signal(BtaWidget *w, const char *event, gint64 now)
{
    change_signal(w, event, now, 0, 0);
}

void bta_change_settle(BtaWidget *w, const char *event, gint64 now)
{
    change_settle(w, event, now, 0, 0);
}

void bta_change_signal_arg(BtaWidget *w, const char *event, gint64 now, int arg)
{
    change_signal(w, event, now, 1, arg);
}

void bta_change_settle_arg(BtaWidget *w, const char *event, gint64 now, int arg)
{
    change_settle(w, event, now, 1, arg);
}

gint64 bta_change_double(double v)
{
    gint64 bits;

    memcpy(&bits, &v, sizeof bits);
    return bits;
}

/* See bta.h. On the GTK widget, as ChangeState is. */
typedef struct {
    int   held;         /* verbs of ours running now */
    guint last;         /* how many were selected when it was last asked */
    guint idle;         /* an answer owed to `_left` */
} SelectState;

static void select_state_free(gpointer p)
{
    SelectState *st = p;

    if (st->idle)
        g_source_remove(st->idle);
    g_free(st);
}

static SelectState *select_state(BtaWidget *w)
{
    SelectState *st = g_object_get_data(G_OBJECT(w->gtk), "bta-select");

    if (!st) {
        st = g_new0(SelectState, 1);
        g_object_set_data_full(G_OBJECT(w->gtk), "bta-select", st, select_state_free);
    }
    return st;
}

static void select_raise(BtaWidget *w)
{
    JSContext *ctx  = w->ctx;
    JSValue    self = JS_DupValue(ctx, w->self);

    bta_emit(w, "Select", 0, NULL);
    JS_FreeValue(ctx, self);
}

void bta_select_hold(BtaWidget *w, BtaSelectCount count)
{
    SelectState *st = select_state(w);

    if (!st->held++)
        st->last = count(w);
}

void bta_select_settle(BtaWidget *w, BtaSelectCount count)
{
    SelectState *st = select_state(w);

    if (--st->held)
        return;

    guint now = count(w);
    bool  moved = now != st->last;

    st->last = now;
    if (moved)
        select_raise(w);
}

void bta_select_quiet(BtaWidget *w, BtaSelectCount count)
{
    select_state(w)->last = count(w);
}

void bta_select_signal(BtaWidget *w, BtaSelectCount count)
{
    SelectState *st = select_state(w);

    if (st->held)
        return;
    st->last = count(w);
    select_raise(w);
}

typedef struct {
    GtkWidget     *gtk;         /* borrowed: the source goes with its state */
    BtaSelectCount count;
} SelectLeft;

static gboolean select_left_cb(gpointer p)
{
    SelectLeft  *l  = p;
    BtaWidget   *w  = g_object_get_data(G_OBJECT(l->gtk), BTA_WIDGET_QUARK);
    SelectState *st = g_object_get_data(G_OBJECT(l->gtk), "bta-select");

    st->idle = 0;
    if (w && !st->held) {
        guint now   = l->count(w);
        bool  moved = now != st->last;

        st->last = now;
        if (moved)
            select_raise(w);
    }
    return G_SOURCE_REMOVE;
}

void bta_select_left(BtaWidget *w, BtaSelectCount count)
{
    SelectState *st = select_state(w);

    if (st->held || st->idle || !st->last)
        return;

    SelectLeft *l = g_new0(SelectLeft, 1);

    l->gtk   = w->gtk;
    l->count = count;
    st->idle = g_idle_add_full(G_PRIORITY_DEFAULT, select_left_cb, l, g_free);
}

/* A ListBox's and a RowList's: the same GtkListBox in both. */
guint bta_list_box_selected(BtaWidget *w)
{
    GList *rows = gtk_list_box_get_selected_rows(GTK_LIST_BOX(w->inner));
    guint  n    = g_list_length(rows);

    g_list_free(rows);
    return n;
}

bool bta_container_attach(JSContext *ctx, BtaWidget *parent, BtaWidget *child)
{
    GtkWidget *slot = parent->slot;

    if (!slot) {
        JS_ThrowTypeError(ctx, "%s is not a container",
                          parent->name ? parent->name : "widget");
        return false;
    }
    if (child->is_form) {
        JS_ThrowTypeError(ctx, "a form cannot be added to a container");
        return false;
    }

    /*
     * **The `GTK_IS_BOX` and `GTK_IS_FRAME` arms here and in detach are ahead of
     * the program**, and a reader should know it rather than go looking for the
     * container that uses them: no container assigns such a slot today. A
     * `Panel`, `Form`, `Frame`, `Expander` or `Scroller` slot is a `BtaFixed`,
     * and everything else is its own GTK type with an arm of its own. Left as
     * they are -- the day one is used the branch is already right -- but they
     * are unreached, so a change to them is untested by construction.
     */
    if (BTA_IS_FIXED(slot)) {
        /* No coordinates to hand over: the surface reads them off the child. */
        gtk_widget_set_parent(child->gtk, slot);
    } else if (GTK_IS_BOX(slot)) {
        gtk_box_append(GTK_BOX(slot), child->gtk);
    } else if (GTK_IS_PANED(slot)) {
        GtkPaned *p = GTK_PANED(slot);
        if (!gtk_paned_get_start_child(p))
            gtk_paned_set_start_child(p, child->gtk);
        else if (!gtk_paned_get_end_child(p))
            gtk_paned_set_end_child(p, child->gtk);
        else {
            JS_ThrowRangeError(ctx, "%s holds exactly two children",
                               parent->name ? parent->name : "a split");
            return false;
        }
    } else if (GTK_IS_OVERLAY(slot)) {
        /* First child is the base layer, the rest stack on top of it. */
        if (!gtk_overlay_get_child(GTK_OVERLAY(slot)))
            gtk_overlay_set_child(GTK_OVERLAY(slot), child->gtk);
        else
            gtk_overlay_add_overlay(GTK_OVERLAY(slot), child->gtk);
    } else if (GTK_IS_ASPECT_FRAME(slot)) {
        /* One child, which is given the whole rectangle the proportion works
         * out -- so an `Overlay` in here is the picture's rectangle and nothing
         * inside it has to be measured. A second child is refused where it is
         * asked for, the way a split refuses a third: the alternative is GTK
         * dropping the first one without a word. */
        if (gtk_aspect_frame_get_child(GTK_ASPECT_FRAME(slot))) {
            JS_ThrowRangeError(ctx, "%s holds one child",
                               parent->name ? parent->name : "an aspect frame");
            return false;
        }
        gtk_aspect_frame_set_child(GTK_ASPECT_FRAME(slot), child->gtk);
    } else if (GTK_IS_LIST_BOX(slot)) {
        /* Appended, not put: GTK wraps it in a row, which is what gives the
         * highlight and the keyboard navigation. */
        gtk_list_box_append(GTK_LIST_BOX(slot), child->gtk);
        bta_list_row_added(slot, gtk_widget_get_parent(child->gtk));
    } else if (GTK_IS_GRID(slot)) {
        /* Placed at the end and then re-flowed: a grid's order *is* its layout,
         * so where a child goes follows from how many came before it. */
        gtk_grid_attach(GTK_GRID(slot), child->gtk, 0, 0, 1, 1);
    } else if (GTK_IS_FLOW_BOX(slot)) {
        /* Same bargain, and the wrapper is what lets the flow measure a child
         * without the child knowing it is in one. */
        gtk_flow_box_append(GTK_FLOW_BOX(slot), child->gtk);
    } else if (GTK_IS_NOTEBOOK(slot)) {
        /* Pages added by the .form loader (a child widget, not a JS call)
         * are appended without a tab label: it can be set later via
         * SetTabLabel, or the default label can be used. */
        bta_notebook_hold(slot);
        gtk_notebook_append_page(GTK_NOTEBOOK(slot), child->gtk, NULL);
        bta_notebook_page_added(slot, child->gtk);
    } else if (GTK_IS_STACK(slot)) {
        /* A Switcher's pages, same as the notebook's above: what the loader
         * hands over is a page, and the name on its button comes from the Tabs
         * the .form promised -- or a default, so no button comes out blank. */
        gtk_stack_add_child(GTK_STACK(slot), child->gtk);
        bta_switcher_page_added(slot, child->gtk);
    } else {
        JS_ThrowPlainError(ctx, "unsupported container slot");
        return false;
    }

    /* A radio's set is its container, so arriving in one joins it. */
    bta_radio_regroup(slot, child->gtk);
    bta_grid_reflow(slot);

    /* The loader takes this road and never adopts, so the parent's direction
     * is said here as well: a `Panel` whose `Arrangement` swaps in a GtkBox
     * after this point only mirrors if it already knows. */
    direction_apply(child->gtk, gtk_widget_get_direction(parent->gtk));

    /* ...and a `Separator` asks what its own size means here, where every way
     * of adding a child arrives -- the loader's included, which is the one that
     * never adopts. Which axis its room is on, and whether the container may
     * stretch it at all, are facts about where it just arrived. */
    if (GTK_IS_SEPARATOR(child->gtk))
        bta_separator_room(child);

    /* Last, since a page that arrived may be the first one shown and `Switch`
     * is the program's: after this nothing here may be what it was. */
    if (GTK_IS_NOTEBOOK(slot))
        bta_notebook_settle(slot);
    else if (GTK_IS_STACK(slot))
        bta_switcher_settle(parent);
    return true;
}

bool bta_container_detach(JSContext *ctx, BtaWidget *child)
{
    /* A control a popover is showing is in no container of the program's: the
     * popover lets go of it, and there is nothing left to take out. */
    if (bta_popover_take(child))
        return true;

    GtkWidget *slot = gtk_widget_get_parent(child->gtk);
    if (!slot)
        return true;   /* already detached */

    /* The focus goes to another row before this one leaves. Asked again after:
     * that is a `LostFocus` of the program's, which may have taken it out. */
    if (GTK_IS_LIST_BOX_ROW(slot) && GTK_IS_LIST_BOX(gtk_widget_get_parent(slot))) {
        JSValue held = JS_DupValue(ctx, child->self);

        g_object_ref(slot);
        bta_list_box_row_leaving(GTK_LIST_BOX(gtk_widget_get_parent(slot)), slot);

        bool there = child->gtk && gtk_widget_get_parent(child->gtk) == slot &&
                     gtk_widget_get_parent(slot);

        g_object_unref(slot);
        if (!there) {
            JS_FreeValue(ctx, held);
            return true;
        }
        JS_FreeValue(ctx, held);
    }

    /*
     * **A widget on its way out must not still be the window's default button.**
     * GTK4 keeps an unowned pointer to it and takes the `.default` CSS class off
     * it when it is replaced -- so once the widget is freed that is a
     * `gtk_widget_remove_css_class` on memory nobody owns. It shows up as three
     * GTK-CRITICALs at the *next* thing that touches the window, which reads
     * like a bug in whatever that was.
     *
     * The whole subtree and not just this widget: detaching the panel a default
     * button sits in leaves the pointer exactly as dangling as detaching the
     * button. Said here because this is the one place every removal goes
     * through, which is the same reason `widget_apply_align` is said in attach.
     */
    GtkRoot *root = gtk_widget_get_root(child->gtk);
    if (root && GTK_IS_WINDOW(root)) {
        GtkWidget *def = gtk_window_get_default_widget(GTK_WINDOW(root));
        if (def && (def == child->gtk || gtk_widget_is_ancestor(def, child->gtk)))
            gtk_window_set_default_widget(GTK_WINDOW(root), NULL);
    }

    GtkWidget *heir = NULL;     /* the switcher page that takes over */
    BtaWidget *list = NULL;     /* the RowList whose selection may change */

    /* Is it a notebook page?  Asked before anything else, because a page's GTK
     * parent is an internal stack and none of the branches below would match it.
     * The page_num check is what tells a page from something merely inside one. */
    GtkWidget *page_of    = gtk_widget_get_ancestor(child->gtk, GTK_TYPE_NOTEBOOK);
    gint       page_index = page_of
        ? gtk_notebook_page_num(GTK_NOTEBOOK(page_of), child->gtk) : -1;

    /* In a RowList the child sits in a row of its own, and the row is what the
     * list box holds: taking the child out has to take its row with it, or the
     * list keeps an empty row where the control used to be.  Our own reference
     * is what keeps the child alive once the row lets go of it. */
    if (GTK_IS_LIST_BOX_ROW(slot)) {
        GtkWidget *row = slot;
        slot = gtk_widget_get_parent(row);
        list = GTK_IS_LIST_BOX(slot)
             ? g_object_get_data(G_OBJECT(slot), BTA_WIDGET_QUARK) : NULL;
        if (list)
            bta_select_hold(list, bta_list_box_selected);

        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), NULL);
        if (GTK_IS_LIST_BOX(slot))
            gtk_list_box_remove(GTK_LIST_BOX(slot), row);
    } else if (GTK_IS_FLOW_BOX_CHILD(slot)) {
        /* The same as a RowList's row: taking the child out has to take its
         * wrapper with it, or the flow keeps a hole where the control was. */
        GtkWidget *cell = slot;
        slot = gtk_widget_get_parent(cell);

        gtk_flow_box_child_set_child(GTK_FLOW_BOX_CHILD(cell), NULL);
        if (GTK_IS_FLOW_BOX(slot))
            gtk_flow_box_remove(GTK_FLOW_BOX(slot), cell);
    } else if (BTA_IS_FIXED(slot))
        gtk_widget_unparent(child->gtk);
    else if (GTK_IS_BOX(slot))
        gtk_box_remove(GTK_BOX(slot), child->gtk);
    else if (page_of && page_index >= 0) {
        /* Not the notebook's own child: GTK keeps pages in a stack of its own, so
         * the parent above is that stack and the notebook is further up. */
        slot = page_of;
        bta_notebook_hold(slot);
        gtk_notebook_remove_page(GTK_NOTEBOOK(page_of), page_index);
    }
    else if (GTK_IS_STACK(slot)) {
        /* Unparenting would leave the GtkStackPage behind, and with it a button
         * on the strip for a page that is no longer there. */
        heir = bta_switcher_heir(slot, child->gtk);
        gtk_stack_remove(GTK_STACK(slot), child->gtk);
    }
    else if (GTK_IS_GRID(slot))
        /* A grid holds a position per child, so unparenting would leave the
         * attach behind; `bta_grid_reflow` below then re-places everyone that
         * stayed, which is what makes a hole close up rather than persist.
         *
         * Missing until an application went looking for it: without this branch
         * `Grid.Clear()`, a grid child's `Delete()` and `Remove()` all fell
         * through to the refusal below, so a grid could be filled once and never
         * rebuilt -- and a month view, a schedule and a timetable are exactly
         * the shapes that rebuild one. */
        gtk_grid_remove(GTK_GRID(slot), child->gtk);
    else if (GTK_IS_PANED(slot)) {
        /*
         * Cleared through the half that named it, and **not** unparented. GTK
         * keeps a pointer per half, and unparenting the widget leaves that
         * pointer set -- so the paned went on believing it was full and the next
         * `Add` was refused with *holds exactly two children*, on a split whose
         * `Children` read empty. It mirrors the attach above, which is the only
         * shape that cannot drift from it.
         *
         * Latent for as long as nothing refilled a cleared split, which is why
         * fixing `bta_container_clear` is what found it.
         */
        GtkPaned *p = GTK_PANED(slot);

        if (gtk_paned_get_start_child(p) == child->gtk)
            gtk_paned_set_start_child(p, NULL);
        else if (gtk_paned_get_end_child(p) == child->gtk)
            gtk_paned_set_end_child(p, NULL);
        else
            gtk_widget_unparent(child->gtk);
    }
    else if (GTK_IS_OVERLAY(slot)) {
        /* The same, and the same reason: the base layer is a property and the
         * ones above it are a list, so which call takes a child out depends on
         * which of the two it was. Unparenting the base left `overlay->child`
         * pointing at it, and the next `Add` tripped
         * `gtk_overlay_add_overlay: assertion 'widget != overlay->child'`. */
        GtkOverlay *o = GTK_OVERLAY(slot);

        if (gtk_overlay_get_child(o) == child->gtk) {
            gtk_overlay_set_child(o, NULL);

            /*
             * ...and the layer above it becomes the base, because attach makes
             * the first child one: an overlay left with floaters and no base has
             * nothing that fills, and `Children[0]` stops being the base --
             * which is the whole of what an index means in a stack.
             *
             * Not while the overlay itself is going: GTK unparents everything in
             * dispose, and promoting a child in the middle of that would hand
             * `set_child` a widget on its way out.
             */
            GtkWidget *next = gtk_widget_get_first_child(slot);

            if (next && !gtk_widget_in_destruction(slot)) {
                g_object_ref(next);
                gtk_overlay_remove_overlay(o, next);
                gtk_overlay_set_child(o, next);
                g_object_unref(next);
            }
        } else
            gtk_overlay_remove_overlay(o, child->gtk);
    }
    else if (GTK_IS_ASPECT_FRAME(slot))
        /* Through the property, not unparented: GTK keeps its own pointer, and
         * the container would go on believing it was full -- the fault a cleared
         * `Split` and a cleared `Overlay` both had, and the reason every branch
         * here mirrors its attach exactly. */
        gtk_aspect_frame_set_child(GTK_ASPECT_FRAME(slot), NULL);
    else if (GTK_IS_FRAME(slot))
        gtk_widget_unparent(child->gtk);
    else {
        JS_ThrowPlainError(ctx, "cannot remove from this container");
        return false;
    }

    /* ...and leaving one leaves its set, which the ones staying have to be told
     * about: GTK's group is a chain, and the link that left was in it. */
    bta_radio_regroup(slot, child->gtk);
    bta_grid_reflow(slot);

    BtaWidget *parent = g_object_get_data(G_OBJECT(slot), BTA_WIDGET_QUARK);
    if (parent)
        bta_widget_release(ctx, parent->self, child->self);
    if (list)
        bta_select_settle(list, bta_list_box_selected);
    else if (page_of && page_index >= 0)
        bta_notebook_settle(page_of);
    else if (parent && GTK_IS_STACK(slot) && parent->slot == slot) {
        /* Shown last, with the page already gone and let go of: `Switch` is the
         * program's, and it may let go of the switcher too. */
        JSValue held = JS_DupValue(ctx, parent->self);

        if (heir)
            gtk_stack_set_visible_child(GTK_STACK(slot), heir);
        bta_switcher_settle(parent);
        JS_FreeValue(ctx, held);
    }
    return true;
}

/* ----------------------------------------------------------- the order */

bool bta_container_order(GtkWidget *slot)
{
    return slot && (bta_surface_is_box(slot) || GTK_IS_NOTEBOOK(slot) ||
                    GTK_IS_PANED(slot)       || GTK_IS_STACK(slot)    ||
                    GTK_IS_GRID(slot)        || GTK_IS_OVERLAY(slot)  ||
                    GTK_IS_FLOW_BOX(slot)    || GTK_IS_LIST_BOX(slot));
}

/*
 * Moving a child among its siblings, per kind of slot -- the mirror of the
 * attach and detach above, and here for the same reason: this is where the
 * knowledge of what a slot does with a child already lives.
 *
 * Three callers: `Reorder(child, index)`, `Raise`/`Lower` (which are this with
 * the index worked out), and the designer's drag. Written once because an index
 * has to mean the same thing whichever of the three asked -- `Raise` on an
 * overlay's base used to move it to last sibling while `overlay->child` still
 * pointed at it, so it went on filling and painted over its own floaters.
 *
 * `index` counts the siblings **without** the one being moved, which is what
 * makes "put it back where it was" the index it came from.
 */
bool bta_container_reorder(JSContext *ctx, BtaWidget *parent, BtaWidget *child,
                           int index)
{
    GtkWidget *slot = parent->slot;

    if (!bta_container_order(slot)) {
        JS_ThrowTypeError(ctx, "this container has no order to give");
        return false;
    }

    /* A notebook keeps its pages in a stack of its own, so a page's parent is
     * not the notebook -- ask the notebook instead. */
    if (GTK_IS_NOTEBOOK(slot)) {
        GtkNotebook *nb   = GTK_NOTEBOOK(slot);
        gint         page = gtk_notebook_page_num(nb, child->gtk);

        if (page < 0) {
            JS_ThrowTypeError(ctx, "%s is not a page of this notebook",
                              child->name ? child->name : "the widget");
            return false;
        }
        gtk_notebook_reorder_child(nb, child->gtk, index);
        return true;
    }

    /* Asked through the holder: in a Flow or a RowList the child's GTK parent
     * is the cell or row GTK wrapped it in, and the slot holds that. */
    GtkWidget *holder = bta_child_holder(child->gtk);

    if (!holder || gtk_widget_get_parent(holder) != slot) {
        JS_ThrowTypeError(ctx, "%s is not a child of this container",
                          child->name ? child->name : "the widget");
        return false;
    }

    /* A stack cannot be reordered in place -- GTK offers nothing to say it --
     * so the switcher takes its pages out and puts them back. */
    if (GTK_IS_STACK(slot)) {
        if (!bta_switcher_reorder(parent, child->gtk, index)) {
            JS_ThrowTypeError(ctx, "%s is not a page of this switcher",
                              child->name ? child->name : "the widget");
            return false;
        }
        return true;
    }

    /*
     * A split has two halves and no third place to go: ordering one is putting
     * it in the half the index names, and whatever was there takes the other.
     */
    if (GTK_IS_PANED(slot)) {
        GtkPaned  *paned = GTK_PANED(slot);
        GtkWidget *start = gtk_paned_get_start_child(paned);
        GtkWidget *end   = gtk_paned_get_end_child(paned);
        bool       first = index <= 0;

        if ((first && child->gtk == start) || (!first && child->gtk == end))
            return true;                            /* already there */

        /*
         * Both are unparented before either is re-parented: GTK 4 refuses a
         * widget that still has one.
         *
         * **Guarded, because a split with one half is ordinary** -- it is what
         * a Split looks like after the first child is dropped, and reordering
         * the remaining one is documented API.  `g_object_ref(NULL)` is two
         * GLib-GObject-CRITICALs and carries on, so the move came out right and
         * nothing said anything; under `G_DEBUG=fatal-criticals` it aborts.
         */
        if (start)
            g_object_ref(start);
        if (end)
            g_object_ref(end);
        gtk_paned_set_start_child(paned, NULL);
        gtk_paned_set_end_child(paned, NULL);
        gtk_paned_set_start_child(paned, first ? child->gtk : (start == child->gtk ? end : start));
        gtk_paned_set_end_child(paned, first ? (start == child->gtk ? end : start) : child->gtk);
        if (start)
            g_object_unref(start);
        if (end)
            g_object_unref(end);
        return true;
    }

    /*
     * A Flow and a RowList wrap every child in a cell of its own and keep those
     * wrappers in a sequence of GTK's, so the sibling order is **not** the
     * order: moving one with gtk_widget_insert_after would leave that sequence
     * -- indices, the keyboard walk, headers, the filter -- pointing at the old
     * places. It goes out through the box's own remove and back in at the
     * position asked for, which is the one call that keeps both in step.
     */
    if (GTK_IS_LIST_BOX(slot) || GTK_IS_FLOW_BOX(slot)) {
        int        n   = bta_container_count(slot);
        BtaWidget *own = g_object_get_data(G_OBJECT(slot), BTA_WIDGET_QUARK);
        bool       was = GTK_IS_LIST_BOX_ROW(holder) &&
                         gtk_list_box_row_is_selected(GTK_LIST_BOX_ROW(holder));

        if (index < 0)
            index = 0;
        if (index >= n)
            index = n - 1;                          /* the last place there is */

        /* Blocked for the duration: the remove says the selection is gone and
         * the insert says a row arrived, so a move that ends where it began
         * would report a `Select` nobody made. The bargain
         * `bta_switcher_reorder` makes, one level down. */
        if (own)
            g_signal_handlers_block_matched(slot, G_SIGNAL_MATCH_DATA,
                                            0, 0, NULL, NULL, own);

        /* The wrapper is referenced across the two calls because the box holds
         * the only reference to it: gtk_list_box_remove ends in
         * gtk_widget_unparent(row), and a row finalised between them would take
         * the control's parent with it -- a control that still exists, still
         * answers, and is in no list. */
        g_object_ref(holder);

        if (GTK_IS_LIST_BOX(slot)) {
            /*
             * Unselected **before** the remove. `gtk_list_box_remove` clears the
             * box's own pointer but leaves the row's `selected` flag set, and
             * `gtk_list_box_select_row` returns early on a row that already
             * claims to be selected -- so the row would come back drawing
             * selected while `Index` answered -1, with nothing but a click to
             * get out of it.
             */
            if (was)
                gtk_list_box_unselect_row(GTK_LIST_BOX(slot),
                                          GTK_LIST_BOX_ROW(holder));

            gtk_list_box_remove(GTK_LIST_BOX(slot), holder);
            gtk_list_box_insert(GTK_LIST_BOX(slot), holder, index);

            if (was)
                gtk_list_box_select_row(GTK_LIST_BOX(slot),
                                        GTK_LIST_BOX_ROW(holder));
        } else {
            /* A Flow selects nothing (`GTK_SELECTION_NONE` at build), so there
             * is no selection to put back -- the shape is the same anyway, or
             * the two would drift. */
            gtk_flow_box_remove(GTK_FLOW_BOX(slot), holder);
            gtk_flow_box_insert(GTK_FLOW_BOX(slot), holder, index);
        }

        g_object_unref(holder);

        if (own)
            g_signal_handlers_unblock_matched(slot, G_SIGNAL_MATCH_DATA,
                                              0, 0, NULL, NULL, own);
        return true;
    }

    /*
     * An Overlay is a stack and index 0 is the bottom of it -- which is the
     * **base layer**, the child GTK hands the whole allocation to. So ordering a
     * child to 0 says *be the one that fills*, the same bargain the split above
     * makes with its halves, and `Children[0]` is the base at every moment.
     *
     * Only that question is settled here. GTK keeps no positional bookkeeping
     * for an overlay -- its layout tells the base apart by comparing against
     * `gtk_overlay_get_child()` and by nothing else -- so the paint order is the
     * ordinary sibling reorder at the end of this function.
     */
    if (GTK_IS_OVERLAY(slot)) {
        GtkOverlay *o    = GTK_OVERLAY(slot);
        GtkWidget  *base = gtk_overlay_get_child(o);

        if (index <= 0 && child->gtk != base) {
            /* Both referenced across the swap: `set_child` refuses a widget
             * that still has a parent, and it unparents whoever was base --
             * which is the last reference GTK holds on it. */
            g_object_ref(child->gtk);
            if (base)
                g_object_ref(base);

            gtk_overlay_remove_overlay(o, child->gtk);
            gtk_overlay_set_child(o, child->gtk);   /* GTK puts a base first */

            if (base) {
                gtk_overlay_add_overlay(o, base);   /* appended, then placed */
                gtk_widget_insert_after(base, slot, child->gtk);
                g_object_unref(base);
            }
            g_object_unref(child->gtk);
            return true;
        }

        if (index > 0 && child->gtk == base) {
            /* Leaving the bottom: the layer above becomes the base, because a
             * stack holding anything has exactly one child that fills. */
            GtkWidget *next = gtk_widget_get_next_sibling(child->gtk);

            if (!next)
                return true;                  /* the only child: nowhere to go */

            g_object_ref(child->gtk);
            g_object_ref(next);
            gtk_overlay_remove_overlay(o, next);
            gtk_overlay_set_child(o, next);          /* unparents the old base */
            gtk_overlay_add_overlay(o, child->gtk);
            g_object_unref(next);
            g_object_unref(child->gtk);
            /* ...and on to the walk below, which puts it where it was asked
             * for: `after` has to be read off the list as it is now. */
        }
    }

    /* The sibling to sit after: index 0 is "first", i.e. after nobody. */
    GtkWidget *after = NULL;
    int        at    = 0;

    for (GtkWidget *c = gtk_widget_get_first_child(slot); c && at < index;
         c = gtk_widget_get_next_sibling(c)) {
        if (c == child->gtk)
            continue;           /* it is moving: it does not count on the way */
        after = c;
        at++;
    }

    /*
     * A grid's order *is* its layout, so moving one child moves every child
     * after it -- which is what re-flowing does. The sibling order is GTK's own
     * and moving it there is one call; where each one then sits follows.
     */
    if (GTK_IS_GRID(slot)) {
        gtk_widget_insert_after(child->gtk, slot, after);
        bta_grid_reflow(slot);
        return true;
    }

    /* One call, and the box layout reads the sibling order it finds. */
    gtk_widget_insert_after(child->gtk, slot, after);
    return true;
}

/* --------------------------------------------------------- class table */

static GArray *class_rows;   /* BtaClass, in registration order */

void bta_register_classes(const BtaClass *rows, int n)
{
    g_array_append_vals(class_rows, rows, n);
}

BtaClass *bta_class_table(int *count)
{
    if (!class_rows) {
        class_rows = g_array_new(FALSE, FALSE, sizeof(BtaClass));

        /* Order is load-bearing: every parent must already be registered. */
        bta_core_register();
        bta_layout_register();
        bta_notebook_register();
        bta_switcher_register();
        bta_paint_register();
        /* Before the source editor, which extends its `Editor`. */
        bta_text_register();
        bta_editor_register();
        bta_terminal_register();
        bta_tree_register();
        bta_table_register();
        /* The runtime parts with widget classes -- `Video`, from the media
         * part or the refusing half that stands in for it. Chosen here, while
         * the table is assembled, because a row cannot be added later: the
         * table is an array the rest of the runtime holds pointers into. */
#ifdef BTA_META_ONLY
        {
            const BtaPart *media = bta_media_part();

            if (media->register_classes)
                media->register_classes();
        }
#else
        bta_parts_use(bta_media_part());
        bta_parts_register();
#endif
    }
    *count = (int)class_rows->len;
    return (BtaClass *)class_rows->data;
}

/*
 * **A control's methods cannot be assigned over.** Every control is one
 * object with one table of names, so a method a program or a `.form` assigns
 * to does not fail: it puts an own value on the instance and the verb is gone
 * from that control -- `TreeView.Expand(key)` worked until a `.form` said
 * `Expand: true`, and `ListBox.Remove(index)` hid the `Remove()` every control
 * has. The renames that followed (`ExpandNode`, `RemoveRow`) fixed those two;
 * this makes the next one loud. Each public method -- a capital, the
 * runtime's convention -- on each class's prototype is made not writable, so
 * an assignment throws `TypeError` there and then, naming the method, in the
 * strict code every project runs as.
 *
 * Defining is still allowed: a subclass declares its own `Show()` with
 * `class`, which defines on its own prototype and never assigns. Run after
 * forms.js, whose `mixIn` defines its accessors onto these prototypes.
 */
void bta_seal_methods(JSContext *ctx)
{
    int       n;
    BtaClass *table = bta_class_table(&n);

    for (int i = 0; i < n; i++) {
        JSValue          proto = table[i].proto;
        JSPropertyEnum  *names = NULL;
        uint32_t         len   = 0;

        if (!JS_IsObject(proto) ||
            JS_GetOwnPropertyNames(ctx, &names, &len, proto, JS_GPN_STRING_MASK) < 0)
            continue;
        for (uint32_t k = 0; k < len; k++) {
            JSPropertyDescriptor d;
            const char *name = JS_AtomToCString(ctx, names[k].atom);
            bool        cap  = name && g_ascii_isupper(name[0]);

            JS_FreeCString(ctx, name);
            if (!cap || JS_GetOwnProperty(ctx, &d, proto, names[k].atom) <= 0)
                continue;
            if (!(d.flags & JS_PROP_GETSET) && (d.flags & JS_PROP_WRITABLE) &&
                JS_IsFunction(ctx, d.value))
                JS_DefineProperty(ctx, proto, names[k].atom, JS_UNDEFINED,
                                  JS_UNDEFINED, JS_UNDEFINED, JS_PROP_HAS_WRITABLE);
            JS_FreeValue(ctx, d.value);
            JS_FreeValue(ctx, d.getter);
            JS_FreeValue(ctx, d.setter);
        }
        JS_FreePropertyEnum(ctx, names, len);
    }
}

BtaClass *bta_class_find(const char *name)
{
    int       n;
    BtaClass *table = bta_class_table(&n);

    for (int i = 0; i < n; i++)
        if (!strcmp(table[i].name, name))
            return &table[i];
    return NULL;
}

/*
 * Says which member of a class holds its value (see `BtaClass.value_member`).
 *
 * Called by the module that owns the class, **beside the rows that declare
 * it**, so the two cannot drift -- and refusing a name that is not a class, so
 * a class renamed without this is caught here and not by a binding that finds
 * no value where one was promised.
 */
void bta_class_value(const char *cls, const char *member, const char *done)
{
    BtaClass *c = bta_class_find(cls);
    if (!c) {
        g_warning("bta_class_value: there is no class named '%s'", cls);
        return;
    }
    c->value_member = member;
    c->value_done   = done;
}

void bta_class_choices(const char *cls, const char *member)
{
    BtaClass *c = bta_class_find(cls);
    if (!c) {
        g_warning("bta_class_choices: there is no class named '%s'", cls);
        return;
    }
    c->choice_member = member;
}

/*
 * What a palette has to have in order to offer a control: the class's own
 * answer, which is a constant of the build for most of them and a question put
 * to the machine for the few that declare a probe.  One function so the class
 * table, the instance accessor and any future caller cannot disagree about
 * which of the two it is.
 */
bool bta_class_runnable(const BtaClass *cls)
{
    if (!cls)
        return false;
    return cls->probe ? cls->probe() : cls->available;
}

/* ------------------------------------------------------- class lifecycle */

/*
 * Nothing on the GTK side may still be able to call into a widget the
 * interpreter has finalised.
 *
 * A container routinely holds the last reference to the GtkWidget, so the
 * widget outlives its wrapper -- and GTK emits signals while tearing *itself*
 * down: a notebook removing a page emits switch-page, a list box emits
 * row-selected.  At shutdown that happens with siblings already freed, and the
 * handler reads a BtaWidget that is gone.  (It is why closing the IDE from its
 * window crashed while quitting from the menu did not: only the window's
 * destruction runs that dispose chain.)
 *
 * Every handler installed here carries the BtaWidget as its data, so unhooking
 * by data covers them all: on the three widgets a control can be made of, plus
 * their event controllers, where the mouse, the keyboard and drag and drop are.
 */
void bta_widget_watch(BtaWidget *w, gpointer object)
{
    if (!w || !object)
        return;

    if (!w->watched)
        w->watched = g_ptr_array_new_with_free_func(g_object_unref);

    /* Held, so the pointer is certainly still valid when we unhook it. */
    g_ptr_array_add(w->watched, g_object_ref(object));
}

void bta_widget_forget(BtaWidget *w, gpointer object)
{
    if (!w || !w->watched)
        return;

    for (guint i = 0; i < w->watched->len; i++) {
        if (w->watched->pdata[i] == object) {
            g_signal_handlers_disconnect_by_data(object, w);
            g_ptr_array_remove_index_fast(w->watched, i);
            return;
        }
    }
}

/*
 * The other half, for a connection that unhooked itself: drop the reference
 * without touching any handler.
 *
 * `bta_widget_forget` disconnects **by data**, which is right when a whole
 * surface is being replaced and wrong when one of several handlers on it is
 * done -- and a `Form` has two: `Resize` and `Allocated` ride the same surface
 * with the same widget as data, so forgetting the second by data takes the
 * first with it and the window goes deaf to its own geometry.
 */
static void widget_unwatch(BtaWidget *w, gpointer object)
{
    if (!w || !w->watched)
        return;

    for (guint i = 0; i < w->watched->len; i++) {
        if (w->watched->pdata[i] == object) {
            g_ptr_array_remove_index_fast(w->watched, i);
            return;
        }
    }
}

static void widget_disconnect_all(BtaWidget *w)
{
    GtkWidget *parts[] = { w->gtk, w->inner, w->slot };

    for (guint i = 0; w->watched && i < w->watched->len; i++)
        g_signal_handlers_disconnect_by_data(w->watched->pdata[i], w);

    for (int i = 0; i < 3; i++) {
        GtkWidget *part = parts[i];
        if (!part)
            continue;
        /* The three are often the same widget; unhooking twice is harmless but
         * observing controllers twice is pointless work. */
        if ((i > 0 && part == parts[0]) || (i > 1 && part == parts[1]))
            continue;

        g_signal_handlers_disconnect_by_data(part, w);

        GListModel *controllers = gtk_widget_observe_controllers(part);
        guint       n           = g_list_model_get_n_items(controllers);

        for (guint k = 0; k < n; k++) {
            GObject *controller = g_list_model_get_item(controllers, k);
            g_signal_handlers_disconnect_by_data(controller, w);
            g_object_unref(controller);
        }
        g_object_unref(controllers);
    }
}

/*
 * ...and neither may anything *under* it.
 *
 * Unhooking a widget as it is finalised is only half of the promise above: the
 * one reference that keeps a window alive is the wrapper's, so disposing it
 * from here tears the whole tree down -- and GTK dispatches while it does.
 * `gtk_window_dispose` moves the focus off whatever had it, which synthesises a
 * crossing event, which emits `focus-leave` on a child that is still hooked up
 * and whose wrapper has not been finalised yet.  That handler then looks
 * `BtnClose_LostFocus` up on `w->form` -- the object the collector is freeing in
 * this very cycle -- and reads a shape that is already gone.
 *
 * A cycle is freed in no particular order, so it cannot be arranged for the
 * children to go first; what can be arranged is that none of them can still
 * speak.  A child's wrapper holds a strong reference to its form, so a form
 * being freed means every control on it is being freed in the same cycle: there
 * is no live subscriber left to protect, only handlers that have to be quiet
 * while GTK takes the tree apart.
 *
 * Found by an About dialog, which is the smallest thing that has a button with
 * the focus and outlives everything else: the IDE kept it to be able to reach
 * it, so it was still there at teardown and the crash was in `JS_FreeRuntime`.
 */
static void widget_disconnect_tree(GtkWidget *root)
{
    for (GtkWidget *child = gtk_widget_get_first_child(root); child;
         child = gtk_widget_get_next_sibling(child)) {
        BtaWidget *cw = g_object_get_data(G_OBJECT(child), BTA_WIDGET_QUARK);

        if (cw)
            widget_disconnect_all(cw);
        widget_disconnect_tree(child);
    }
}

static void widget_finalizer(JSRuntime *rt, JSValue val)
{
    BtaWidget *w = JS_GetOpaque(val, bta_widget_class_id);
    if (!w)
        return;

    if (w->gtk)
        widget_disconnect_all(w);

    JS_FreeValueRT(rt, w->form);

    /* The widget's style context holds the provider too, and lets it go with
     * the widget; this is our reference. */
    g_clear_object(&w->style_provider);
    g_free(w->style_body);
    g_free(w->style_class);
    g_free(w->style);
    g_free(w->background);
    g_free(w->foreground);
    g_free(w->font);
    g_free(w->radius);
    g_free(w->padding);
    g_free(w->shadow);
    g_free(w->border);
    /* The controller belongs to the widget and goes with it; these are ours. */
    g_strfreev(w->shortcuts);

    if (w->watched)
        g_ptr_array_unref(w->watched);

    /* The popover is a child of w->gtk that nothing else will unparent, and
     * GTK complains loudly about finalising a widget that still has one. */
    bta_menu_popup_free(w);
    JS_FreeValueRT(rt, w->menu);
    JS_FreeValueRT(rt, w->header_menu);

    /* The seven notes; every one of them is marked above. */
    JS_FreeValueRT(rt, w->declared);
    JS_FreeValueRT(rt, w->children);
    JS_FreeValueRT(rt, w->menus);
    JS_FreeValueRT(rt, w->actions_spec);
    JS_FreeValueRT(rt, w->columns);
    JS_FreeValueRT(rt, w->painter);
    JS_FreeValueRT(rt, w->handlers);
    JS_FreeValueRT(rt, w->bound);
    JS_FreeValueRT(rt, w->decimal);

    /* The window owns the stage that owns this; our reference is only what
     * lets a pending timer ask whether the form is still there. */
    g_clear_object(&w->toast_box);

    if (w->gtk) {
        /*
         * The container may still hold a ref: leave no dangling back-pointer.
         * On the slot too, which carries the same tag -- a child's GTK parent
         * is its owner's slot -- and which outlives this wrapper exactly as
         * `w->gtk` does.  Anything walking the GTK tree afterwards, this
         * finalizer included, would otherwise find a pointer to freed memory
         * and have no way of telling.
         */
        g_object_set_data(G_OBJECT(w->gtk), BTA_WIDGET_QUARK, NULL);
        if (w->slot && w->slot != w->gtk)
            g_object_set_data(G_OBJECT(w->slot), BTA_WIDGET_QUARK, NULL);

        /* This unref is what disposes a window, and a dispose dispatches: see
         * widget_disconnect_tree. */
        widget_disconnect_tree(w->gtk);
        g_object_unref(w->gtk);
    }
    /* The action group holds every action of the form, and every action holds a
     * reference to the form's JS object -- so this is the unref that lets the
     * whole command graph go. */
    if (w->actions)
        g_object_unref(w->actions);
    g_free(w->action);
    g_free(w->name);
    g_free(w);
}

/* Controls point back at their form, so the graph has cycles; reporting the
 * edge lets QuickJS's cycle collector free forms that go out of scope. */
/*
 * Every JSValue this struct holds, reported to the collector.
 *
 * This is the line the `bta_table.c` comment did not know about, and the reason
 * six notes could come off the wrapper and onto the struct: a value held in C is
 * a strong reference the collector cannot see *unless something says so*, and
 * this is where it is said. Anything added above and forgotten here is a cycle
 * that never collects; anything freed in the finalizer and not marked here is
 * `Assertion list_empty(&rt->gc_obj_list) failed` at teardown, which
 * `tests/asan.sh` runs on every project.
 */
static void widget_gc_mark(JSRuntime *rt, JSValueConst val, JS_MarkFunc *mark_func)
{
    BtaWidget *w = JS_GetOpaque(val, bta_widget_class_id);
    if (w) {
        JS_MarkValue(rt, w->form, mark_func);
        JS_MarkValue(rt, w->menu, mark_func);
        JS_MarkValue(rt, w->header_menu, mark_func);
        JS_MarkValue(rt, w->declared, mark_func);
        JS_MarkValue(rt, w->children, mark_func);
        JS_MarkValue(rt, w->menus, mark_func);
        JS_MarkValue(rt, w->actions_spec, mark_func);
        JS_MarkValue(rt, w->columns, mark_func);
        JS_MarkValue(rt, w->painter, mark_func);
        JS_MarkValue(rt, w->decimal, mark_func);
        JS_MarkValue(rt, w->handlers, mark_func);
        JS_MarkValue(rt, w->bound, mark_func);
    }
}

#ifndef BTA_META_ONLY
/* The metadata host creates no class and no control, so this table has no
 * referent there; compiling it out keeps `-Wunused-const-variable` quiet
 * without an attribute. */
static const JSClassDef widget_class_def = {
    "Widget",
    .finalizer = widget_finalizer,
    .gc_mark   = widget_gc_mark,
};
#endif

/*
 * The name this class goes by, which is what locates its .form: qualified when
 * it lives in a namespace, bare when it does not.
 *
 * A constructor cannot answer this itself -- `Widgets.Stepper = class Stepper`
 * has a .name of "Stepper", the assignment came after the class expression was
 * named -- so rad.js works it out from the namespaces it registered.  A runtime
 * whose rad.js has not been evaluated yet falls back to the bare name, which is
 * what every project without namespaces gets anyway.
 *
 * Returns NULL only with an exception pending; an unnamed class gives "".
 */
static char *class_name_of(JSContext *ctx, JSValueConst ctor)
{
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue widget = JS_GetPropertyStr(ctx, global, "Widget");
    JS_FreeValue(ctx, global);

    JSValue fn  = JS_GetPropertyStr(ctx, widget, "TypeName");
    char   *out = NULL;
    bool    bad = false;

    if (JS_IsFunction(ctx, fn)) {
        JSValue r = JS_Call(ctx, fn, widget, 1, &ctor);
        if (JS_IsException(r)) {
            bad = true;
        } else {
            const char *s = JS_ToCString(ctx, r);
            if (s)
                out = g_strdup(s);
            else
                bad = true;
            JS_FreeCString(ctx, s);
        }
        JS_FreeValue(ctx, r);
    }
    JS_FreeValue(ctx, fn);
    JS_FreeValue(ctx, widget);

    if (bad)
        return NULL;
    if (out)
        return out;

    JSValue     nv = JS_GetPropertyStr(ctx, ctor, "name");
    const char *s  = JS_ToCString(ctx, nv);
    out = g_strdup(s ? s : "");
    JS_FreeCString(ctx, s);
    JS_FreeValue(ctx, nv);
    return out;
}

static JSValue bta_ctor(JSContext *ctx, JSValueConst new_target,
                        int argc, JSValueConst *argv, int magic)
{
    int       n;
    BtaClass *table = bta_class_table(&n);
    BtaClass *cls   = &table[magic];

    if (!cls->build)
        return JS_ThrowTypeError(ctx, "%s is abstract and cannot be instantiated",
                                 cls->name);

    /*
     * **A console project has no GTK, and a widget without GTK is a core dump.**
     * A project declaring `main` never calls `gtk_init`, so the first
     * `new Panel()` reaches `gtk_css_static_style_get_default()` with nothing
     * initialised and the process dies with no message at all -- which is how
     * this was found, while testing something else entirely.
     *
     * A console project is the shape `tests/api`, `tests/icons` and
     * `tests/styles` are, and it is exactly the shape that has no business making
     * widgets. So it is told, with the name of the class it asked for.
     */
    if (!gtk_is_initialized())
        return JS_ThrowTypeError(ctx, "%s: a project with a `main` has no "
                                      "display, so it cannot make widgets",
                                 cls->name);

    /*
     * **A worker thread has GTK initialised and still cannot make widgets.**
     * `gtk_is_initialized` is process-wide, so the check above passes there.
     *
     * Today nothing reaches this line from a worker -- `bta_widgets_init`
     * does not run in one (it keeps each class's proto and ctor in a
     * process-global table the main thread owns) and `forms.js` is not
     * evaluated there either, so `Button` is not a name a worker has.  This
     * stays as the *last* guard rather than the only one: the day a class is
     * registered per runtime, the failure it prevents is a crash in GTK from
     * the wrong thread, which is not the kind of thing to find out then.
     * A task computes and answers; what is drawn stays on the main thread,
     * where the answer arrives as `Done`.
     */
    if (bta_task_is_worker(ctx))
        return JS_ThrowTypeError(ctx, "%s: a task runs off the main thread, "
                                      "so it cannot make widgets",
                                 cls->name);

    /* Honour subclassing: `class Form1 extends Form` must get Form1.prototype. */
    JSValue proto = JS_GetPropertyStr(ctx, new_target, "prototype");
    if (JS_IsException(proto))
        return proto;

    JSValue obj = JS_NewObjectProtoClass(ctx, proto, bta_widget_class_id);
    JS_FreeValue(ctx, proto);
    if (JS_IsException(obj))
        return obj;

    BtaWidget *w = g_new0(BtaWidget, 1);
    w->ctx     = ctx;
    w->form    = JS_UNDEFINED;
    w->self    = obj;          /* borrowed; see the note in bta.h */
    w->held    = JS_UNDEFINED; /* forms: nothing shown yet; see form_hold */
    w->is_form = cls->is_form;
    w->w = w->h = -1;
    w->anchored = true;        /* g_new0 would have said otherwise */
    /* 1 is "nothing said" for both: the size in force, and no dimming. Said
     * here because g_new0 would have made them 0, which for a scale is not a
     * size and for an opacity is invisible. */
    w->opacity    = 1.0;
    w->font_scale = 1.0;
    w->span     = 1;           /* one column, likewise */
    w->menu     = JS_UNDEFINED;
    w->header_menu = JS_UNDEFINED;
    /* The runtime's notes about this widget: nothing said yet, and `g_new0`
     * does not spell that -- JS_UNDEFINED is not all-zero on every build. */
    w->declared = JS_UNDEFINED;
    w->children = JS_UNDEFINED;
    w->menus    = JS_UNDEFINED;
    w->actions_spec = JS_UNDEFINED;
    w->columns  = JS_UNDEFINED;
    w->painter  = JS_UNDEFINED;
    w->handlers = JS_UNDEFINED;
    w->bound    = JS_UNDEFINED;
    JS_SetOpaque(obj, w);

    cls->build(w);
    if (!w->gtk) {
        JS_FreeValue(ctx, obj);
        return JS_ThrowPlainError(ctx, "%s: build produced no widget", cls->name);
    }
    if (!w->inner)
        w->inner = w->gtk;
    g_object_ref_sink(w->gtk);

    g_object_set_data(G_OBJECT(w->gtk), BTA_WIDGET_QUARK, w);
    /* Also tag the slot: a child's GTK parent is its owner's slot, not the
     * owner's own widget, and Delete() has to find its way back up. */
    if (w->slot && w->slot != w->gtk)
        g_object_set_data(G_OBJECT(w->slot), BTA_WIDGET_QUARK, w);

    attach_mouse(w);

    /*
     * A form loads its own .form, and so does a component -- which is what makes
     * a component a form that is not a window.  The base Component itself has no
     * file of its own; only a subclass named after one does.
     */
    bool component = !strcmp(cls->name, "Component");

    if (cls->is_form || component) {
        /* Its own children dispatch to it: it is their event target.  A host
         * that later adds it renames and rebinds it, which is what makes its
         * *own* events arrive as Thing1_Click on the host. */
        w->form = JS_DupValue(ctx, obj);

        char *cn = class_name_of(ctx, new_target);
        if (!cn) {
            JS_FreeValue(ctx, obj);
            return JS_EXCEPTION;
        }

        /* Gambas dispatches a form's own events as Form_Open, Form_Close, ...
         * whatever the class is called; the class name only locates the
         * .form file. */
        w->name = g_strdup("Form");

        /* `new Component()` on its own is an empty container, not an error: it
         * is the base, and there is no Component.form to look for. */
        if (component && !strcmp(cn, "Component")) {
            g_free(cn);
            return obj;
        }

        if (*cn) {
            int rc = bta_form_build(ctx, obj, cn);
            g_free(cn);
            if (rc < 0) {
                JS_FreeValue(ctx, obj);
                return JS_EXCEPTION;
            }
        } else {
            g_free(cn);
        }
    }
    return obj;
}

/*
 * Widget.Types(): every class the runtime offers, in registration order.
 *
 * `Widget.New(type)` answers about a name one already has in mind; this is the
 * other question -- what is there at all -- which is the same pair
 * `Application.HasIcon` and `Application.Icons` are.  Anything that has to reason
 * about the whole widget set rather than one control needs it: the IDE's
 * extractor asks each class which of its properties hold prose, and could not
 * otherwise know which names to look for in a line of code.
 *
 * Registration order and not sorted: it is the order the table declares, which
 * runs from the root class outwards, and a caller that wants them alphabetical
 * can say so.
 */
static JSValue w_types(JSContext *ctx, JSValueConst this_val,
                       int argc, JSValueConst *argv)
{
    int       n;
    BtaClass *table = bta_class_table(&n);
    JSValue   out   = JS_NewArray(ctx);

    for (int i = 0; i < n; i++)
        JS_SetPropertyUint32(ctx, out, (uint32_t)i, JS_NewString(ctx, table[i].name));

    return out;
}

/*
 * Widget.Available(type): whether this machine can run one.
 *
 * The third of the questions a palette asks about a class it has only the name
 * of.  `Widget.Types()` says what classes there are and `Widget.New` makes one;
 * neither answers the one that matters before a control is offered, which is
 * whether the engine behind it is there.  `Terminal` without VTE is the case
 * the class table's `available` was added for: the class exists, a `.form`
 * naming one loads, every property answers -- and `Run` refuses, which is far
 * too late for a palette.  `Video` is the case that showed a build-time flag is
 * not always the question, since GStreamer can be linked in and the machine's
 * registry still lack the sink: a class may declare a `probe` instead, and
 * `bta_class_runnable` is what answers with whichever of the two it has.
 *
 * A name the table does not have is one of the project's own classes, and there
 * the question is only whether it resolves: a component is JavaScript, and
 * JavaScript this runtime can always run. A name that is nothing at all is
 * false rather than a throw -- what a caller does with the answer is skip the
 * button, and having to wrap that in a try is the wrong shape.
 */
static JSValue w_available(JSContext *ctx, JSValueConst this_val,
                           int argc, JSValueConst *argv)
{
    const char *type = argc > 0 ? JS_ToCString(ctx, argv[0]) : NULL;
    if (!type)
        return JS_ThrowTypeError(ctx, "Widget.Available(type) expects a type name");

    BtaClass *cls = bta_class_find(type);
    if (cls) {
        JS_FreeCString(ctx, type);
        return JS_NewBool(ctx, bta_class_runnable(cls));
    }

    JSValue klass = bta_lookup_global(ctx, type);
    JS_FreeCString(ctx, type);

    /* A lookup that threw is not a question anybody asked: swallow it, the way
     * the answer swallows a name that is simply not there. */
    if (JS_IsException(klass)) {
        JS_FreeValue(ctx, JS_GetException(ctx));
        return JS_FALSE;
    }

    bool is_class = JS_IsFunction(ctx, klass);
    JS_FreeValue(ctx, klass);
    return JS_NewBool(ctx, is_class);
}

static JSValue w_new_by_type(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv)
{
    const char *type = argc > 0 ? JS_ToCString(ctx, argv[0]) : NULL;
    if (!type)
        return JS_ThrowTypeError(ctx, "Widget.New(type) expects a type name");

    JSValue obj = bta_widget_new(ctx, type);
    JS_FreeCString(ctx, type);
    return obj;
}

JSValue bta_widget_new(JSContext *ctx, const char *type)
{
    BtaClass *cls = bta_class_find(type);

    /*
     * Not a class of the runtime's: it may be one of the project's, which is
     * how a component appears in a .form as an ordinary "type".  Anything that
     * constructs into a widget will do -- what it has to be is checked by the
     * caller, which knows whether it wanted a container or a control.
     */
    if (!cls) {
        JSValue klass = bta_lookup_global(ctx, type);
        if (JS_IsException(klass))
            return klass;
        if (!JS_IsFunction(ctx, klass)) {
            JS_FreeValue(ctx, klass);
            return JS_ThrowReferenceError(ctx, "unknown widget type '%s'", type);
        }

        JSValue obj = JS_CallConstructor(ctx, klass, 0, NULL);
        JS_FreeValue(ctx, klass);

        if (!JS_IsException(obj) && !bta_widget_of(obj)) {
            JS_FreeValue(ctx, obj);
            return JS_ThrowTypeError(ctx, "'%s' is not a widget", type);
        }
        return obj;
    }

    if (JS_IsUndefined(cls->ctor))
        return JS_ThrowPlainError(ctx, "widget class '%s' not initialised", type);
    return JS_CallConstructor(ctx, cls->ctor, 0, NULL);
}

void bta_widgets_init(JSContext *ctx, JSValue global)
{
    JSRuntime *rt = JS_GetRuntime(ctx);

#ifndef BTA_META_ONLY
    JS_NewClassID(rt, &bta_widget_class_id);
    JS_NewClass(rt, bta_widget_class_id, &widget_class_def);
#else
    /* No widget can be built here: the metadata host has no toolkit and no
     * finalizer, and every constructor is the stub below. */
    (void)rt;
#endif

    /* The boundary the shape walks stop at, before the hatches take the way to
     * ask for it again. */
    JSValue object = JS_GetPropertyStr(ctx, global, "Object");
    bta_object_proto = JS_GetPropertyStr(ctx, object, "prototype");
    JS_FreeValue(ctx, object);

    int       n;
    BtaClass *table = bta_class_table(&n);

    for (int i = 0; i < n; i++) {
        BtaClass *cls = &table[i];

        JSValue proto;
        if (cls->parent) {
            BtaClass *parent = bta_class_find(cls->parent);
            g_assert(parent && !JS_IsUndefined(parent->proto));
            proto = JS_NewObjectProto(ctx, parent->proto);
        } else {
            proto = JS_NewObject(ctx);
        }
        if (cls->props)
            JS_SetPropertyFunctionList(ctx, proto, cls->props, cls->nprops);

#ifdef BTA_META_ONLY
        JSValue ctor = JS_NewCFunctionMagic(ctx, bta_meta_ctor, cls->name, 0,
                                            JS_CFUNC_constructor_magic, i);
#else
        JSValue ctor = JS_NewCFunctionMagic(ctx, bta_ctor, cls->name, 0,
                                            JS_CFUNC_constructor_magic, i);
#endif
        JS_SetConstructor(ctx, ctor, proto);

        cls->proto = proto;
        cls->ctor  = ctor;

        /*
         * Widget.New(type): what the .form loader does to turn a "type" into a
         * widget -- the runtime's classes first, then the project's own, which
         * live in the global lexical scope and are invisible to globalThis.
         * Container.AddNode needs the same resolution, and a component is only
         * usable from a .form because both agree on it.
         */
        if (!cls->parent) {
            /* New(type) -> Widget
             *   makes one. The runtime's classes first, then the project's
             *   own and its libraries' — which is how a component appears in
             *   a `.form` as an ordinary `"type"`. Throws on a name that is
             *   neither
             */
            JS_SetPropertyStr(ctx, ctor, "New",
                              JS_NewCFunction(ctx, w_new_by_type, "New", 1));
            /* ...and what there is to make one of. */
            /* Types() -> string[]
             *   every class the runtime has, in registration order
             */
            JS_SetPropertyStr(ctx, ctor, "Types",
                              JS_NewCFunction(ctx, w_types, "Types", 0));
            /* ...and which of those this build can actually run. */
            /* Available(type)
             *   whether **this machine** can run one. `false` for a name that
             *   is no class at all, so it answers rather than throwing
             */
            JS_SetPropertyStr(ctx, ctor, "Available",
                              JS_NewCFunction(ctx, w_available, "Available", 1));

            /*
             * ...and what a class has, asked with no control built. The five
             * answers a control gives about itself, each one the same walk the
             * instance entry point uses -- a palette, a property grid and an
             * extractor are all holding a name and not a control.
             */
            JS_SetPropertyStr(ctx, ctor, "PropertyNames",
                              JS_NewCFunction(ctx, w_property_names_by_type,
                                              "PropertyNames", 1));
            /* DeferredProperties(type) -> string[]
             *   the properties a `.form` applies **after the class's children
             *   are built**, in the order it declares them. A property can
             *   need the data the children bring: `ListBox.Index` selects a
             *   row, and there are no rows until `Items` has been applied --
             *   while the serialiser writes `Index` first because it sorts.
             *   This is the answer both loaders read (`bta_form.c` for a form
             *   file, `forms.js`'s `AddNode` for a node a designer builds), so
             *   the class states the order once. `[]` for a class with no
             *   deferred property, and for a name this runtime has no class
             *   row for -- a project component, which the JavaScript loader
             *   builds
             */
            JS_SetPropertyStr(ctx, ctor, "DeferredProperties",
                              JS_NewCFunction(ctx, w_deferred_properties_by_type,
                                              "DeferredProperties", 1));
            /* Methods(type)
             *   its methods, **most derived first**, and not its
             *   `constructor`
             */
            JS_SetPropertyStr(ctx, ctor, "Methods",
                              JS_NewCFunction(ctx, w_methods_by_type,
                                              "Methods", 1));
            /* Members(type, [options]) -> { Name, Kind, Params, Signature, Returns, Doc, Native }[]
             *   **every** public member of anything the name resolves to --
             *   or of the class itself, given instead of a name: one no global
             *   holds, such as a part's (`FormPart.New("Model").constructor`) --
             *   each `{ Name, Kind, Params, Signature, Returns, Doc, Native, Options }`,
             *   **`Doc` what the member is for** — the description written
             *   beside it in the C, or the JSDoc comment above it in
             *   JavaScript (rad.js, forms.js, a library read through
             *   `Sources`), the text these rows are written from —
             *   **`Options` the keys a member that takes options names
             *   with `@options`** (left out when it takes none), what the
             *   IDE offers inside its `{ }` — and
             *   **`Native` whether it is written in C**, `Kind` one
             *   of `Property`, `ReadOnly`, `Method`, `Static`, **`Returns`
             *   what a method or property declares it answers** — the text
             *   after the arrow in its signature comment, or in a JSDoc
             *   comment's `@returns {T}` (`Bytes`,
             *   `string[]`, `{ X, Y, Width, Height }`), `""` when nothing is
             *   declared —, and **`Params` the number of arguments it takes,
             *   plus `Signature` — the parameter list with the real names:
             *   the comment beside a native member's C entry (a control's
             *   method, a class static, a global's verb), a class's `static
             *   Signatures`, or the parser — over a library's source for a
             *   class this process never ran, and over the member's own
             *   source for a function written in JavaScript (`Timer.After` is
             *   `(delay, tick)`)** — — read off the function value, so a
             *   library is checked without anybody writing its arity down.
             *   `Widget.Signature` is the better answer where it exists,
             *   because it has the names; `-1` means nobody knows, which is
             *   every property and every static accessor. **A getter with no
             *   setter is `ReadOnly`**, the word `Widget.Member` gives the
             *   same name, and a property carries no `Signature`. For a
             *   member read out of a source, `Params` is counted from the
             *   parser's list by `Function.length`'s rule — the names before
             *   the first `[x]` or `...x` — so the same method answers the
             *   same count read or built. **It is the one that answers for a
             *   class that is not a widget** — `Timer`, `QrCode`, `Package` —
             *   where the three above refuse, and it takes a global that is a
             *   bag of functions (`File`, `Locale`, `Printer`) as readily as
             *   a class. A lower-case name is the class talking to itself and
             *   is not listed. **A type no global holds** — `HttpClient`,
             *   `HttpServer`, `HttpRequest`, `Connection`, `XmlDocument`,
             *   `XmlNode`, the prototypes of what a verb hands back — is
             *   answered from its table in the runtime, properties included,
             *   and a global class (`Connection`) gains what its driver adds.
             *   `options` takes **`All: true`**, which lists the lower-case
             *   names too — what a builtin like `String` or `Array` is made
             *   of — and **`Own: true`**, which answers only what the class
             *   **itself** declares: the question a reference page is written
             *   around, since what a class inherits is documented where it is
             *   declared — and **`Sources`, an array of source texts**, and
             *   **`Forms`, an array of `.form` texts**, for a class that is a
             *   lexical binding in a file this process never runs — a
             *   library's class, read by an editor that must not execute the
             *   project it is editing. The sources are read with the same
             *   parser `Source.Symbols` uses, the `extends` chain is
             *   followed, and the walk goes back to the class table at the
             *   first base the sources do not declare — which is `Form`, and
             *   a hundred names. **A class the sources declare wins over a
             *   class of the same name in the runtime**, because in a program
             *   that uses that library the library's is the class being
             *   written. **With `Sources` — even `[]` — a name they do not
             *   declare is the runtime's or nobody's**: it resolves against
             *   what was on the global object before this program's first
             *   file, never against the program running the question, so an
             *   editor written in Bintana is not answered out of its own
             *   classes and libraries. The event verbs follow the same rule.
             *   A form's children are members too, and reading one
             *   needs no display: `JS_ParseJSON` and a walk of `children`,
             *   paired to the class by the form's own `class` key and not by
             *   the file's name. **They are offered for a class that is
             *   loaded as well as one only declared**, because a child is an
             *   *own property of the instance* and no prototype walk sees one
             *   either way. A lower-case child is not a member, a `.form`
             *   that does not parse is the loader's complaint rather than
             *   this verb's, and an entry that is not a string is refused; a
             *   name neither declared nor resolvable names both facts. **The
             *   source half answers in the loaded half's words**: a `static`
             *   is `Static`, a `get X` alone is `ReadOnly`, a getter with a
             *   setter is one `Property`, and a `static get` is a `Static`
             *   with `Params` `-1` — what the same class says once it is
             *   loaded. See *why there is a fifth verb*
             *   @options Sources, Forms, All, Own
             */
            JS_SetPropertyStr(ctx, ctor, "Members",
                              JS_NewCFunction(ctx, w_members_by_type,
                                              "Members", 2));
            /* EventNames(type, [options]) -> string[]
             *   the events that class raises, **most derived first**: `[0]` is
             *   the one a double click in the designer writes a handler for.
             *   `{ Sources: [...] }` answers for a class of a project this
             *   process never ran, and then it is the class's own events --
             *   what it declares and raises
             *   @options Sources
             */
            JS_SetPropertyStr(ctx, ctor, "EventNames",
                              JS_NewCFunction(ctx, w_event_names_by_type,
                                              "EventNames", 2));
            /* EventDoc(type, name, [options]) -> string
             *   what an event is for, or `null`: the description written above
             *   the class row that declares it, walked up the chain like
             *   `EventSignature`, since an event is emitted and not defined.
             *   `{ Sources: [...] }` reads it from the comment above the raise
             *   @options Sources
             */
            JS_SetPropertyStr(ctx, ctor, "EventDoc",
                              JS_NewCFunction(ctx, w_event_doc_by_type,
                                              "EventDoc", 3));
            JS_SetPropertyStr(ctx, ctor, "TextProperties",
                              JS_NewCFunction(ctx, w_text_properties_by_type,
                                              "TextProperties", 1));
            JS_SetPropertyStr(ctx, ctor, "PropertyOptions",
                              JS_NewCFunction(ctx, w_property_options_by_type,
                                              "PropertyOptions", 2));
            /* ValueInfo(type) -> { Member, Done }
             *   the member that holds this class's **value** -- `Text` for a
             *   `TextBox`, `Value` for a `SpinBox`, `Active` for a
             *   `CheckButton` -- and the **event that says the value is done
             *   being edited**, which is not the same for every class: a
             *   `TextBox` is done on `Activate`, a `ComboBox` on `Select`, a
             *   `CheckButton` on `Click`, a `DatePicker` when the day is
             *   picked.  **`Choices` is the member that takes the list of
             *   choices a field declares** -- `Items` for a `ComboBox` -- or
             *   `""` for a control with no list to be given.  The three are
             *   `""` for a class that has no value.
             *
             *   The question a binding to a record's field asks before it
             *   reads or writes one: **the class says which of its members it
             *   is**, and a class of the project says it with `static
             *   ValueInfo`.  The kind of the value is not asked here: it is
             *   what the member holds when it is read, which cannot drift from
             *   the control
             */
            JS_SetPropertyStr(ctx, ctor, "ValueInfo",
                              JS_NewCFunction(ctx, w_value_info_by_type,
                                              "ValueInfo", 1));
            /* Member(type, name)
             *   what the name is on that class: `Property`, `ReadOnly`,
             *   `Method`, or `""` for one it has not got. The question `in`
             *   answers about a control, with the kind the loader needs — a
             *   **`ReadOnly`** name makes a `.form` refuse to load
             */
            JS_SetPropertyStr(ctx, ctor, "Member",
                              JS_NewCFunction(ctx, w_member_by_type,
                                              "Member", 2));
            /* ...and the parameters each of them declares beside itself. */
            /* Signature(type, name)
             *   the parameters a **method** declares: `"([container])"`,
             *   `"(event, fn)"`, `"()"`. `null` where the class declares
             *   none, or where the name is no method
             */
            JS_SetPropertyStr(ctx, ctor, "Signature",
                              JS_NewCFunction(ctx, w_signature_by_type,
                                              "Signature", 2));
            /* EventSignature(type, name, [options])
             *   the same for an **event**: `"(x, y, button, ctrl, shift)"`. A
             *   name that is both — `ListBox.Select` — is answered by each.
             *   `{ Sources: [...] }` reads it from the comment above the raise
             *   @options Sources
             */
            JS_SetPropertyStr(ctx, ctor, "EventSignature",
                              JS_NewCFunction(ctx, w_event_signature_by_type,
                                              "EventSignature", 3));

            /* The runtime's own notes, reachable by the names they had when
             * they were own properties. */
            JS_SetPropertyFunctionList(ctx, proto, widget_notes,
                                       G_N_ELEMENTS(widget_notes));
            /* And the renamed properties' refusals (`ColumnSpan`). */
            bta_retire_properties(ctx, proto, "Widget");
        }

        JS_SetPropertyStr(ctx, global, cls->name, JS_DupValue(ctx, ctor));
    }
}

void bta_widgets_cleanup(JSContext *ctx)
{
    g_clear_pointer(&prelude_index, g_hash_table_destroy);
    int       n;
    BtaClass *table = bta_class_table(&n);


    /* The table is static, so these references outlive the context unless we
     * drop them here; JS_FreeRuntime asserts on anything left alive. */
    for (int i = 0; i < n; i++) {
        JS_FreeValue(ctx, table[i].proto);
        JS_FreeValue(ctx, table[i].ctor);
        table[i].proto = JS_UNDEFINED;
        table[i].ctor  = JS_UNDEFINED;
    }
    JS_FreeValue(ctx, bta_object_proto);
    bta_object_proto = JS_UNDEFINED;
}
