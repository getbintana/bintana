/*
 * Notebook -- a tabbed container.
 *
 * Each page has a child widget and a tab label.  The child is what the
 * notebook shows when that page is current; the label is what the user
 * clicks on.  In the IDE the children are 0x0 dummies (the editor and
 * designer live below the strip) and the labels are the visible tabs.
 *
 * GtkNotebook handles scrolling and Ctrl+Tab for switching, and both are turned
 * on here.  **Drag-to-reorder is on too, and it takes three pieces rather than
 * the one line it looks like**: GTK 4 spells it *per page*
 * (`gtk_notebook_set_tab_reorderable`), so every page is told as it arrives --
 * on both roads in; `page-reordered` is the only report that the order changed,
 * and it is published as `Reordered`; and anything keeping a list of pages
 * beside the notebook has to follow that event, or it answers with the wrong
 * page from the next click on.  See `docs/widgets.md`.
 */
#include "bta.h"

/*
 * **`Switch` is raised when GTK is done, and never from `switch-page`.**
 *
 * That signal arrives half way: before the page has changed, and from inside
 * the insertion or the removal that made it change. A handler that read
 * `Current` got the page being left, one that assigned it was overruled, and
 * one that took a page out freed what GTK was about to touch -- a segfault.
 * Connecting after GTK's own handler cures the first two and moves the third:
 * a removal is still not finished then.
 *
 * So the signal only says that it is due. A verb of ours holds the notebook
 * and settles it on its way out, which keeps `nb.Current = 1` raising before
 * it returns; what the user does with the mouse or the keyboard is held by
 * nobody, and an idle raises it.
 *
 * The index is asked at that moment and not carried: GTK counts the page it is
 * about to remove, so what it said was one too many as soon as it was gone.
 */
#define SWITCH_STATE_KEY "bta-notebook-switch"

typedef struct {
    int   held;
    bool  due;
    guint idle;
} SwitchState;

static void switch_state_free(gpointer p)
{
    SwitchState *st = p;

    if (st->idle)
        g_source_remove(st->idle);
    g_free(st);
}

static SwitchState *switch_state(GtkWidget *notebook)
{
    SwitchState *st = g_object_get_data(G_OBJECT(notebook), SWITCH_STATE_KEY);

    if (!st) {
        st = g_new0(SwitchState, 1);
        g_object_set_data_full(G_OBJECT(notebook), SWITCH_STATE_KEY, st,
                               switch_state_free);
    }
    return st;
}

static void switch_raise(GtkWidget *notebook)
{
    SwitchState *st = switch_state(notebook);
    BtaWidget   *w  = g_object_get_data(G_OBJECT(notebook), BTA_WIDGET_QUARK);
    int          at = gtk_notebook_get_current_page(GTK_NOTEBOOK(notebook));

    if (!st->due || st->held)
        return;
    st->due = false;                  /* first: the handler may switch again */
    if (!w || at < 0)
        return;

    JSContext *ctx = w->ctx;
    JSValue    arg = JS_NewInt32(ctx, at);

    bta_emit(w, "Switch", 1, &arg);
    JS_FreeValue(ctx, arg);
}

static gboolean switch_idle(gpointer p)
{
    GtkWidget *notebook = p;

    switch_state(notebook)->idle = 0;
    g_object_ref(notebook);
    switch_raise(notebook);
    g_object_unref(notebook);
    return G_SOURCE_REMOVE;
}

void bta_notebook_hold(GtkWidget *notebook)
{
    if (!notebook)
        return;
    g_object_ref(notebook);           /* until settle: a handler may let go of it */
    switch_state(notebook)->held++;
}

void bta_notebook_settle(GtkWidget *notebook)
{
    if (!notebook)
        return;
    switch_state(notebook)->held--;
    switch_raise(notebook);
    g_object_unref(notebook);
}

static void on_switch_page(GtkNotebook *nb, GtkWidget *page, guint index,
                           gpointer user_data)
{
    (void)page; (void)index; (void)user_data;
    SwitchState *st = switch_state(GTK_WIDGET(nb));

    st->due = true;
    /* Before the next frame, so a page is not painted ahead of its handler. */
    if (!st->held && !st->idle)
        st->idle = g_idle_add_full(G_PRIORITY_HIGH, switch_idle, nb, NULL);
}

/*
 * A tab can be dragged along the strip.  GTK 4 spells that **per page**
 * (`gtk_notebook_set_tab_reorderable`), not per notebook as GTK 3 did, so every
 * page is told as it arrives -- and there are two roads in: `notebook_append`,
 * which `Append` takes, and `bta_notebook_page_added`, which the `.form`
 * loader, `Add` and the designer all go through.
 *
 * **The notebook is passed in and not asked of the page.** A notebook's GTK
 * children are its header and its internal `GtkStack`, not its pages, so
 * `gtk_widget_get_parent` of a page is that stack, and the cast is a CRITICAL
 * and a silent no-op.
 */
static void tab_make_movable(GtkWidget *notebook, GtkWidget *page)
{
    gtk_notebook_set_tab_reorderable(GTK_NOTEBOOK(notebook), page, TRUE);
}

/*
 * page-reordered, which is GTK's own answer to *the pages changed order*.  Both
 * roads that move a page -- the drag and `gtk_notebook_reorder_child`, which is
 * what `Reorder` is -- report here, so one handler covers both.
 */
static void on_page_reordered(GtkNotebook *nb, GtkWidget *page, guint position,
                              gpointer user_data)
{
    (void)nb;
    BtaWidget *w   = user_data;
    JSContext *ctx = w->ctx;

    BtaWidget *pw = g_object_get_data(G_OBJECT(page), BTA_WIDGET_QUARK);
    if (!pw)
        return;

    JSValue args[2] = { JS_DupValue(ctx, pw->self),
                        JS_NewInt32(ctx, (int32_t)position) };
    bta_emit(w, "Reordered", 2, args);
    JS_FreeValue(ctx, args[0]);
    JS_FreeValue(ctx, args[1]);
}

static void build_notebook(BtaWidget *w)
{
    w->gtk = gtk_notebook_new();
    /* The notebook accepts pages via gtk_notebook_append_page; the slot
     * must be the GtkNotebook itself so bta_container_attach works when
     * the .form loader hands us children. */
    w->slot = w->gtk;
    /* A project routinely holds more tabs than fit: scrolling is required,
     * and it also gives Ctrl+Tab a way to move between them. */
    gtk_notebook_set_scrollable(GTK_NOTEBOOK(w->gtk), TRUE);
    g_signal_connect(w->gtk, "switch-page",
                     G_CALLBACK(on_switch_page), w);
    g_signal_connect(w->gtk, "page-reordered",
                     G_CALLBACK(on_page_reordered), w);
}

static void current_pending_arrived(GtkWidget *notebook);

static JSValue notebook_append(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "Append(child, [label])");

    BtaWidget *child = bta_widget_of(argv[0]);
    if (!child || !child->gtk)
        return JS_ThrowTypeError(ctx, "Append: child is not a widget");

    BtaWidget *labelw = NULL;
    if (argc >= 2 && !JS_IsUndefined(argv[1])) {
        labelw = bta_widget_of(argv[1]);
        if (!labelw || !labelw->gtk)
            return JS_ThrowTypeError(ctx, "Append: label is not a widget");
    }

    /* Both asked, and only then both moved, before the page is in GTK: a label
     * refused must not leave the page already taken out of where it was. See
     * bta_widget_bring_in. */
    if (!bta_widget_bring_in(ctx, this_val, w, child, false) ||
        (labelw && !bta_widget_bring_in(ctx, this_val, w, labelw, false)))
        return JS_EXCEPTION;
    if (!bta_widget_bring_in(ctx, this_val, w, child, true) ||
        (labelw && !bta_widget_bring_in(ctx, this_val, w, labelw, true)))
        return JS_EXCEPTION;

    bta_notebook_hold(w->gtk);
    gint index = gtk_notebook_append_page(GTK_NOTEBOOK(w->gtk), child->gtk,
                                         labelw ? labelw->gtk : NULL);
    tab_make_movable(w->gtk, child->gtk);

    /* A page goes through GtkNotebook and not through the slot, so the adoption
     * that Add() does has to happen here too -- otherwise the page and its tab
     * are alive for GTK and collectable for the interpreter. */
    bta_widget_adopt(ctx, this_val, w, argv[0], child);
    if (labelw)
        bta_widget_adopt(ctx, this_val, w, argv[1], labelw);

    current_pending_arrived(w->gtk);
    bta_notebook_settle(w->gtk);
    return JS_NewInt32(ctx, index);
}

static JSValue notebook_remove(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "RemovePage(index) needs a page index");

    int32_t index;
    if (!bta_to_int(ctx, argv[0], "RemovePage", &index))
        return JS_EXCEPTION;

    GtkNotebook *nb   = GTK_NOTEBOOK(w->gtk);
    GtkWidget   *page = gtk_notebook_get_nth_page(nb, index);
    if (!page)
        return JS_ThrowRangeError(ctx, "RemovePage: there is no page %d", index);

    BtaWidget *child = g_object_get_data(G_OBJECT(page), BTA_WIDGET_QUARK);
    GtkWidget *label = gtk_notebook_get_tab_label(nb, page);
    BtaWidget *tab   = label ? g_object_get_data(G_OBJECT(label), BTA_WIDGET_QUARK)
                             : NULL;

    /*
     * **Through the container**, `Switcher.RemovePage`'s road: taking a page out is
     * where the parent's reference to it is dropped, and it is also what clears
     * a default button inside the subtree -- GTK keeps an unowned pointer to it
     * -- and what rebuilds a radio chain the page was part of. Doing it by hand
     * here left all of that behind.
     */
    GtkWidget *book = w->gtk;

    bta_notebook_hold(book);
    if (child && !bta_container_detach(ctx, child)) {
        bta_notebook_settle(book);
        return JS_EXCEPTION;
    }
    if (!child)
        gtk_notebook_remove_page(nb, index);

    /* The tab label is ours too and goes with the page -- after the swap, like
     * every other label this file lets go of. */
    if (tab)
        bta_widget_release(ctx, this_val, tab->self);
    bta_notebook_settle(book);
    return JS_UNDEFINED;
}

/*
 * SetAction(control, ["Start" | "End"]) -- a widget in the tab strip itself.
 *
 * The strip has room at either end that nothing else can reach: a "new tab"
 * button, a menu of what to do with the whole set.  GTK has always offered it;
 * a page is not that, so nothing here could say it.
 *
 * It is emphatically **not a page**: Count and Children go on counting pages,
 * which is what they mean.  What it does need is the same adoption a page gets
 * -- the JS wrapper owns the BtaWidget, so a control only GTK holds is
 * collected while GTK still shows it, and the next motion over it reads freed
 * memory.  Passing null takes it out again.
 */
/* Which end an argument names, or -1. Shared by the setter and the getter. */
static int action_pack(JSContext *ctx, JSValueConst val, GtkPackType *out)
{
    if (!JS_IsString(val)) {
        *out = GTK_PACK_END;
        return 0;
    }

    const char *s = JS_ToCString(ctx, val);
    if (!s)
        return -1;

    bool start = !g_ascii_strcasecmp(s, "Start");
    bool end   = !g_ascii_strcasecmp(s, "End");
    JS_FreeCString(ctx, s);

    if (!start && !end)
        return -1;

    *out = start ? GTK_PACK_START : GTK_PACK_END;
    return 0;
}

/*
 * GetAction(["Start" | "End"]) -- what is in the strip, or null.
 *
 * Without it a strip widget could be put there and never found again: it is not
 * a page, so nothing that walks pages sees it, and the serialiser would drop it
 * on the first save.  This is what lets the JS half write it back -- the same
 * job Tabs does for the tab names, which the generic walk cannot see either.
 */
static JSValue notebook_get_action(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    GtkPackType pack = GTK_PACK_END;
    if (argc > 0 && action_pack(ctx, argv[0], &pack) < 0)
        return JS_ThrowRangeError(ctx, "GetAction(where) takes Start or End");

    GtkWidget *at = gtk_notebook_get_action_widget(GTK_NOTEBOOK(w->slot), pack);
    BtaWidget *cw = at ? g_object_get_data(G_OBJECT(at), BTA_WIDGET_QUARK) : NULL;

    return cw ? JS_DupValue(ctx, cw->self) : JS_NULL;
}

static JSValue notebook_set_action(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    GtkPackType pack = GTK_PACK_END;
    if (argc > 1 && action_pack(ctx, argv[1], &pack) < 0)
        return JS_ThrowRangeError(ctx,
            "SetAction(control, where) puts it at the Start or the End");

    /* Validated before anything is taken out, so a bad call leaves the strip
     * as it was rather than half changed. */
    bool       clearing = argc < 1 || JS_IsNull(argv[0]) || JS_IsUndefined(argv[0]);
    BtaWidget *child    = clearing ? NULL : bta_widget_of(argv[0]);

    if (!clearing && !child)
        return JS_ThrowTypeError(ctx, "SetAction(control) expects a widget");
    if (child && child->is_form)
        return JS_ThrowTypeError(ctx, "a form cannot go in a tab strip");

    GtkNotebook *nb  = GTK_NOTEBOOK(w->slot);
    GtkWidget   *old = gtk_notebook_get_action_widget(nb, pack);

    /* The one it already has: nothing to move, and asking would try to take it
     * out of this very strip. */
    if (child && old == child->gtk)
        return JS_UNDEFINED;
    if (child && !bta_widget_bring_in(ctx, this_val, w, child, true))
        return JS_EXCEPTION;

    gtk_notebook_set_action_widget(nb, child ? child->gtk : NULL, pack);

    /* Let go after the swap: until GTK has dropped it, releasing our reference
     * could collect a wrapper the notebook is still showing. */
    if (old) {
        BtaWidget *ow = g_object_get_data(G_OBJECT(old), BTA_WIDGET_QUARK);
        if (ow)
            bta_widget_release(ctx, this_val, ow->self);
    }
    if (child)
        bta_widget_adopt(ctx, this_val, w, argv[0], child);

    return JS_UNDEFINED;
}

static JSValue notebook_get_count(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewInt32(ctx, gtk_notebook_get_n_pages(GTK_NOTEBOOK(w->gtk)));
}

static JSValue notebook_get_current(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewInt32(ctx, gtk_notebook_get_current_page(GTK_NOTEBOOK(w->gtk)));
}

/*
 * Current is **remembered** when it names a page that is not there yet, and
 * applied when that page arrives -- `Tabs`' bargain, for the same reason.
 *
 * The `.form` loader applies a node's properties before it builds its
 * children, so a notebook declaring `Current: 1` was told so with no pages,
 * GTK dropped it, and the declaration did nothing: the application opened on
 * the first page, and a form opened in a designer and saved lost its initial
 * page, since the getter then answered the default. An assignment the pages
 * can satisfy applies at once and forgets anything pending; a negative one
 * keeps GTK's meaning, the last page.
 */
#define CURRENT_PENDING_KEY "bta-notebook-current"

static void current_pending_set(GtkWidget *notebook, int index)
{
    g_object_set_data(G_OBJECT(notebook), CURRENT_PENDING_KEY,
                      index >= 0 ? GINT_TO_POINTER(index + 1) : NULL);
}

/* A page arrived: is it the one a `Current` was waiting for? Every road a page
 * comes in by asks -- the slot's (`bta_notebook_page_added`) and `Append`'s,
 * which reaches GTK without it. */
static void current_pending_arrived(GtkWidget *notebook)
{
    int want = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(notebook),
                                                 CURRENT_PENDING_KEY)) - 1;
    if (want < 0 || want >= gtk_notebook_get_n_pages(GTK_NOTEBOOK(notebook)))
        return;
    current_pending_set(notebook, -1);
    gtk_notebook_set_current_page(GTK_NOTEBOOK(notebook), want);
}

static JSValue notebook_set_current(JSContext *ctx, JSValueConst this_val,
                                    JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    int32_t index;
    if (!bta_to_int(ctx, val, "Current", &index))
        return JS_EXCEPTION;

    if (index >= gtk_notebook_get_n_pages(GTK_NOTEBOOK(w->gtk))) {
        current_pending_set(w->gtk, index);
        return JS_UNDEFINED;
    }
    current_pending_set(w->gtk, -1);
    bta_notebook_hold(w->gtk);
    gtk_notebook_set_current_page(GTK_NOTEBOOK(w->gtk), index);
    bta_notebook_settle(w->gtk);
    return JS_UNDEFINED;
}

/*
 * PageAt(x, y): which tab is under a point.
 *
 * A tab is the label *and the box around it*: GTK puts each label in a tab
 * widget of its own with padding, so a press on that padding is a press on the
 * tab, and asking only whether the hit is inside the label missed it. The tab
 * widget is the label's parent, which is the one fact of GTK's structure this
 * reads -- there is no accessor for it.
 */
static JSValue notebook_page_at(JSContext *ctx, JSValueConst this_val,
                                int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    if (argc < 2)
        return JS_ThrowTypeError(ctx, "PageAt(x, y) needs a point");

    double x, y;
    if (!bta_to_number(ctx, argv[0], "PageAt", &x) ||
        !bta_to_number(ctx, argv[1], "PageAt", &y))
        return JS_EXCEPTION;

    GtkNotebook *nb = GTK_NOTEBOOK(w->gtk);
    if (!gtk_notebook_get_show_tabs(nb))
        return JS_NewInt32(ctx, -1);

    GtkWidget *hit = gtk_widget_pick(w->gtk, x, y,
                                     GTK_PICK_NON_TARGETABLE | GTK_PICK_INSENSITIVE);
    if (!hit)
        return JS_NewInt32(ctx, -1);

    int n = gtk_notebook_get_n_pages(nb);
    for (int i = 0; i < n; i++) {
        GtkWidget *label = gtk_notebook_get_tab_label(nb, gtk_notebook_get_nth_page(nb, i));
        GtkWidget *tab   = label ? gtk_widget_get_parent(label) : NULL;

        if (tab && (hit == tab || gtk_widget_is_ancestor(hit, tab)))
            return JS_NewInt32(ctx, i);
    }
    return JS_NewInt32(ctx, -1);
}

static JSValue notebook_set_tab_label(JSContext *ctx, JSValueConst this_val,
                                      int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    if (argc < 2)
        return JS_ThrowTypeError(ctx, "SetTabLabel(index, label)");

    int32_t index;
    if (!bta_to_int(ctx, argv[0], "SetTabLabel", &index))
        return JS_EXCEPTION;

    BtaWidget *labelw = bta_widget_of(argv[1]);
    if (!labelw || !labelw->gtk)
        return JS_ThrowTypeError(ctx, "SetTabLabel: label is not a widget");

    GtkWidget *page = gtk_notebook_get_nth_page(GTK_NOTEBOOK(w->gtk), index);
    if (!page)
        return JS_ThrowRangeError(ctx, "no page at index %d", index);

    GtkWidget *old = gtk_notebook_get_tab_label(GTK_NOTEBOOK(w->gtk), page);
    BtaWidget *prev = old ? g_object_get_data(G_OBJECT(old), BTA_WIDGET_QUARK) : NULL;

    /* The label it already has: adopting it again would put a second copy in
     * the children, and asking would try to take it out of this very tab. */
    if (prev == labelw)
        return JS_UNDEFINED;

    /* Asked, swapped, and only then the old one let go -- `SetAction`'s order.
     * Releasing first left a refused call with the old label still on screen and
     * its wrapper collectable: freed memory on the next pointer motion. */
    if (!bta_widget_bring_in(ctx, this_val, w, labelw, true))
        return JS_EXCEPTION;

    gtk_notebook_set_tab_label(GTK_NOTEBOOK(w->gtk), page, labelw->gtk);
    bta_widget_adopt(ctx, this_val, w, argv[1], labelw);
    if (prev)
        bta_widget_release(ctx, this_val, prev->self);
    return JS_UNDEFINED;
}

/*
 * Tabs: the strip as an array of strings.
 *
 * SetTabLabel takes a widget, which is what the IDE needs to colour its tabs --
 * but a widget is not something a .form can carry, so a designed notebook had
 * nameless tabs and no way to name them.  As an array of plain strings this is
 * an ordinary property: it round-trips through the file and the designer's grid
 * edits it like any other list.
 *
 * Reading answers what the labels say, whatever they are made of; writing
 * replaces them with plain labels, which is the only thing a string can mean.
 *
 * The list is also *remembered*, because the .form loader applies properties
 * before it builds children: a notebook is told its tab names while it still has
 * no pages.  Each page then takes its name as it arrives, which is what makes
 * the file order-independent.
 */
#define TABS_PENDING_KEY "bta-notebook-tabs"

/* The name page `index` was promised, if any. */
static const char *tab_pending(GtkWidget *notebook, int index)
{
    char **names = g_object_get_data(G_OBJECT(notebook), TABS_PENDING_KEY);
    if (!names)
        return NULL;

    for (int i = 0; names[i]; i++)
        if (i == index)
            return names[i];
    return NULL;
}

void bta_notebook_page_added(GtkWidget *notebook, GtkWidget *page)
{
    GtkNotebook *nb    = GTK_NOTEBOOK(notebook);
    gint         index = gtk_notebook_page_num(nb, page);
    const char  *name  = index >= 0 ? tab_pending(notebook, index) : NULL;

    if (name)
        gtk_notebook_set_tab_label(nb, page, gtk_label_new(name));

    tab_make_movable(notebook, page);
    current_pending_arrived(notebook);
}
static JSValue notebook_get_tabs(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    GtkNotebook *nb  = GTK_NOTEBOOK(w->gtk);
    JSValue      arr = JS_NewArray(ctx);
    int          n   = gtk_notebook_get_n_pages(nb);

    for (int i = 0; i < n; i++) {
        GtkWidget  *page  = gtk_notebook_get_nth_page(nb, i);
        GtkWidget  *label = gtk_notebook_get_tab_label(nb, page);
        const char *text  = label && GTK_IS_LABEL(label)
                                ? gtk_label_get_text(GTK_LABEL(label)) : "";

        JS_SetPropertyUint32(ctx, arr, (uint32_t)i, JS_NewString(ctx, text));
    }
    return arr;
}

static JSValue notebook_set_tabs(JSContext *ctx, JSValueConst this_val,
                                 JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    if (!JS_IsArray(val))
        return JS_ThrowTypeError(ctx, "Tabs expects an array of labels");

    JSValue  lenv = JS_GetPropertyStr(ctx, val, "length");
    uint32_t n    = 0;
    int      rc   = JS_ToUint32(ctx, &n, lenv);
    JS_FreeValue(ctx, lenv);
    if (rc < 0)
        return JS_EXCEPTION;

    GtkNotebook *nb    = GTK_NOTEBOOK(w->gtk);
    int          pages = gtk_notebook_get_n_pages(nb);

    /*
     * Converted once, kept for the pages that do not exist yet -- and a value
     * that cannot become text is a refusal, not an empty label: swallowing the
     * failure left the conversion's exception pending and the property looking
     * like it had worked.
     */
    GPtrArray *keep = g_ptr_array_new();
    for (uint32_t i = 0; i < n; i++) {
        JSValue     e = JS_GetPropertyUint32(ctx, val, i);
        const char *s = JS_ToCString(ctx, e);

        if (!s) {
            JS_FreeValue(ctx, e);
            g_ptr_array_free(keep, TRUE);
            return JS_EXCEPTION;   /* it threw on the way; that stands */
        }
        g_ptr_array_add(keep, g_strdup(s));
        JS_FreeCString(ctx, s);
        JS_FreeValue(ctx, e);
    }
    g_ptr_array_add(keep, NULL);
    char **labels = (char **)g_ptr_array_free(keep, FALSE);

    g_object_set_data_full(G_OBJECT(w->gtk), TABS_PENDING_KEY, labels,
                           (GDestroyNotify)g_strfreev);

    for (uint32_t i = 0; i < n && (int)i < pages; i++) {
        GtkWidget *page = gtk_notebook_get_nth_page(nb, (int)i);
        GtkWidget *old  = gtk_notebook_get_tab_label(nb, page);
        BtaWidget *prev = old ? g_object_get_data(G_OBJECT(old), BTA_WIDGET_QUARK) : NULL;

        gtk_notebook_set_tab_label(nb, page, gtk_label_new(labels[i]));

        /* Let go *after* the swap, `SetTabLabel`'s order: releasing first could
         * collect a wrapper the notebook is still showing. */
        if (prev)
            bta_widget_release(ctx, this_val, prev->self);
    }
    return JS_UNDEFINED;
}

/*
 * Where the tabs are, or "None" for a notebook with none showing.
 *
 * **`Strip`, which is what a `Switcher` calls it** -- the same question about
 * the same thing, and the two would otherwise answer to `Strip` and
 * `TabPosition`, which is one concept with two names and a coin flip every time
 * one writes it. `Start` and `End` rather than Left and Right for the same
 * reason the switcher uses them: which side that is depends on the language the
 * program is being read in.
 *
 * `None` is the notebook driven from somewhere else -- a wizard whose Next
 * button turns the page, a set of views a menu picks -- and it is `show-tabs`
 * and not a hidden strip, so the pages get the room back.
 */
static JSValue notebook_get_strip(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    GtkNotebook *nb = GTK_NOTEBOOK(w->inner);
    if (!gtk_notebook_get_show_tabs(nb))
        return JS_NewString(ctx, "None");

    switch (gtk_notebook_get_tab_pos(nb)) {
    case GTK_POS_BOTTOM: return JS_NewString(ctx, "Bottom");
    case GTK_POS_LEFT:   return JS_NewString(ctx, "Start");
    case GTK_POS_RIGHT:  return JS_NewString(ctx, "End");
    default:             return JS_NewString(ctx, "Top");
    }
}

static JSValue notebook_set_strip(JSContext *ctx, JSValueConst this_val,
                                  JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *s = JS_ToCString(ctx, val);
    if (!s)
        return JS_EXCEPTION;

    GtkNotebook *nb = GTK_NOTEBOOK(w->inner);
    GtkPositionType at = GTK_POS_TOP;
    bool show = true;

    if      (!g_ascii_strcasecmp(s, "Top"))    at = GTK_POS_TOP;
    else if (!g_ascii_strcasecmp(s, "Bottom")) at = GTK_POS_BOTTOM;
    else if (!g_ascii_strcasecmp(s, "Start"))  at = GTK_POS_LEFT;
    else if (!g_ascii_strcasecmp(s, "End"))    at = GTK_POS_RIGHT;
    else if (!g_ascii_strcasecmp(s, "None"))   show = false;
    else {
        JSValue e = JS_ThrowRangeError(ctx,
            "a strip goes Top, Bottom, Start or End, or None at all, not '%s'", s);
        JS_FreeCString(ctx, s);
        return e;
    }
    JS_FreeCString(ctx, s);

    /* The side is remembered even while nothing is shown, so turning the strip
     * back on puts it where it was rather than at the top. */
    if (show)
        gtk_notebook_set_tab_pos(nb, at);
    gtk_notebook_set_show_tabs(nb, show);

    /*
     * **GTK 4.22 leaves the mnemonic handler of a default tab label behind**
     * when the strip is hidden.  `gtk_notebook_set_show_tabs(FALSE)` unparents
     * the default labels and sets `page->tab_label = NULL` without
     * disconnecting the `mnemonic-activate` signal or clearing its id; showing
     * the strip again makes fresh labels, but `page->mnemonic_activate_signal`
     * still holds the id of the old one.  At dispose GTK then disconnects that
     * id from the new label and GLib says *no handler with id* -- twice, at
     * process teardown, which is exactly the noise `testTabAction` used to
     * leave.  Swapping a label in and out once clears the id while the strip is
     * hidden; the default labels come back, renumbered, when it is shown.
     * Only pages GTK took the default label from are touched: an explicit
     * label kept its handler and stays.
     */
    if (!show) {
        int pages = gtk_notebook_get_n_pages(nb);

        for (int i = 0; i < pages; i++) {
            GtkWidget *page = gtk_notebook_get_nth_page(nb, i);

            if (gtk_notebook_get_tab_label(nb, page))
                continue;
            gtk_notebook_set_tab_label(nb, page, gtk_label_new(NULL));
            gtk_notebook_set_tab_label(nb, page, NULL);
        }
    }
    return JS_UNDEFINED;
}

static const JSCFunctionListEntry notebook_props[] = {
    /* Strip -> string
     *   where the tabs are: `Top` `Bottom` `Start` `End`, or `None` for no
     *   strip at all — which is a notebook only code switches, and a
     *   [`Switcher`](docs/reference/widgets/Switcher.md) is usually the
     *   better answer. Default `"Top"`
     */
    JS_CGETSET_DEF("Strip", notebook_get_strip, notebook_set_strip),
    /* Tabs -> string[]
     *   the labels, as an array of strings. **Translated**
     */
    JS_CGETSET_DEF("Tabs",    notebook_get_tabs,    notebook_set_tabs),
    /* Count
     *   how many pages there are. **An action widget in the strip is not
     *   one**
     */
    JS_CGETSET_DEF("Count",   notebook_get_count,   NULL),
    /* Current -> number
     *   which page is showing, `-1` when there are none. Assigning it
     *   switches, and **raises `Switch`** before the assignment is over. An index past the last page is **kept and
     *   applied when that page arrives**, so a `.form` may declare the page it
     *   opens on. Default `-1`
     */
    JS_CGETSET_DEF("Current", notebook_get_current, notebook_set_current),
    /* Append(child, [label])
     *   one more page, at the end. The child **is** the page — usually a
     *   [`Panel`](docs/reference/widgets/Panel.md), which is then an ordinary
     *   container. **`label` is a widget too** (a
     *   [`Label`](docs/reference/widgets/Label.md)), not text: a tab has room
     *   for one, where a [`Switcher`](docs/reference/widgets/Switcher.md)'s
     *   page name is a string. A tab label that has to change is a `Label`
     *   you keep and mutate
     */
    JS_CFUNC_DEF ("Append",     2, notebook_append),
    /* PageAt(x, y) -> number
     *   the index of the page whose tab is under that point, in this
     *   control's own coordinates, or `-1` where there is none: away from the
     *   strip, on a widget in the strip (`SetAction`), or with `Strip: "None"`. What a form designer
     *   asks to turn a click on the strip into a page, since it keeps the
     *   pointer for itself and the strip never sees the press
     */
    JS_CFUNC_DEF ("PageAt",     2, notebook_page_at),
    /* RemovePage(index)
     *   takes that page out, and the control in it goes with it
     */
    JS_CFUNC_DEF ("RemovePage", 1, notebook_remove),
    /* SetTabLabel(index, label)
     *   renames one, and **`label` is a widget** like `Append`'s — what a tab
     *   showing a file name and an asterisk needs
     */
    JS_CFUNC_DEF ("SetTabLabel", 2, notebook_set_tab_label),
    /* SetAction(control, [where])
     *   puts a widget **in the tab strip** instead of making it a page.
     *   `where` is `Start` or `End`; `null` takes it out. In a `.form` this
     *   is a child carrying `"strip": "End"`
     */
    JS_CFUNC_DEF ("SetAction",   2, notebook_set_action),
    /* GetAction(where)
     *   the widget in that end of the strip, or `null`
     */
    JS_CFUNC_DEF ("GetAction",   1, notebook_get_action),
};

/* What Strip accepts -- the same five a Switcher's does. */
static const char *notebook_options(const char *prop)
{
    return !strcmp(prop, "Strip") ? "Top,Bottom,Start,End,None" : NULL;
}

void bta_notebook_register(void)
{
    const BtaClass rows[] = {
        /* The tab labels: a list of strings a person reads. */
        /* Switch(index)
         *   a different page is showing — chosen by the user, assigned, or
         *   left in front by a page that was taken out. `index` is `Current`,
         *   **the page arrived at**, and the handler may assign `Current`, add
         *   pages and take any of them out, the one just shown included
         */
        /* Reordered(page, index)
         *   the pages changed order — a tab dragged along the strip, or
         *   `Reorder(page, index)` from code, and **both arrive here**. `index`
         *   is where the page landed, which is the half a caller keeping its
         *   own list of pages needs
         */
        BTA_CLASS_ENUM_TEXT("Notebook", "Container", build_notebook, notebook_props,
                       false, notebook_options, "Tabs", "Switch,Reordered"),
    };
    bta_register_classes(rows, (int)G_N_ELEMENTS(rows));
}
