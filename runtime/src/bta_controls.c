/*
 * The widget class table and the GTK4 side of each control.
 *
 * Adding a control means: a build function, a props array, and one row at the
 * bottom of bta_classes[] (parents must appear before their children).
 */
#include "bta.h"

#include <locale.h>
#include <math.h>
#include <string.h>

#ifdef G_OS_WIN32
#include <gdk/win32/gdkwin32.h>
#endif

/* Every control lands in a GtkFixed, so RAD coordinates are literal. */
#define FIXED_SLOT(w) ((w)->slot)

/* ------------------------------------------------------------------ Form */

/*
 * The keepalive a shown form holds.
 *
 * `AudioPlayer.Play` is the same bargain for the length of a sound: a window
 * that is open is doing something the collector must not undo, and a form
 * whose wrapper nothing else references would otherwise be taken away -- its
 * window left on screen with every handler disconnected, which reads as a
 * dialog that stopped answering and reproduces only when the collector last
 * ran.  Sixteen dialogs in the IDE kept a module-level array alive by hand
 * against exactly this, which is the shape of a missing primitive.
 *
 * The reference is deliberately **not** in `gc_mark`: a cycle detector that
 * could see it would collect what it protects.  What follows is that every
 * path that ends a window's life has to drop it -- `on_close_request` below
 * when the close is allowed -- and that `bta_forms_cleanup` has to sweep
 * whatever is still held at teardown, or `JS_FreeRuntime` aborts on an object
 * left alive.  `held_forms` is the list that sweep walks; it is kept in step
 * with `w->held` by the two helpers, and by nothing else.
 */
static GList *held_forms = NULL;

static void form_hold(BtaWidget *w, JSValueConst self)
{
    if (!JS_IsUndefined(w->held))
        return;                         /* shown twice: one claim, not two */

    w->held = JS_DupValue(w->ctx, self);
    held_forms = g_list_prepend(held_forms, w);
}

/*
 * Drop the claim.  The window itself is GTK's business from here -- with
 * `HideOnClose` it is hidden, without it destroyed -- and the wrapper stays
 * alive until the program lets go of its own reference, exactly as before.
 */
static void form_drop(BtaWidget *w)
{
    if (JS_IsUndefined(w->held))
        return;

    held_forms = g_list_remove(held_forms, w);

    JSValue held = w->held;
    w->held = JS_UNDEFINED;
    JS_FreeValue(w->ctx, held);
}

/*
 * Whatever is still shown when the program ends.  A form that was closed
 * dropped its claim already; this is the one that was open at quit, and
 * without it the strong reference outlives the context and the runtime's own
 * teardown assertion fires.
 *
 * Popped off the list before the free, so the list is never walked while a
 * release is in flight.
 */
void bta_forms_cleanup(void)
{
    while (held_forms) {
        BtaWidget *w = held_forms->data;

        held_forms = g_list_delete_link(held_forms, held_forms);

        JSValue held = w->held;
        w->held = JS_UNDEFINED;
        if (!JS_IsUndefined(held))
            JS_FreeValue(w->ctx, held);
    }
}

/*
 * The form of the application's active window, which is what a timer callback
 * or a library outside an event has instead of `bta_current_form`. The active
 * window may be a message, a dialog or a form; only a held form answers here.
 */
BtaWidget *bta_active_form(void)
{
    BtaApp    *app    = bta_current_app();
    GtkWindow *active = app && app->gapp
                            ? gtk_application_get_active_window(app->gapp) : NULL;

    if (!active)
        return NULL;

    for (GList *l = held_forms; l; l = l->next) {
        BtaWidget *w = l->data;
        if (w && w->gtk == GTK_WIDGET(active) && !w->closed)
            return w;
    }
    return NULL;
}

/*
 * `Remember`: the window as the person left it, kept in `Settings`.
 *
 * The bookkeeping is `rememberWindow` in `forms.js` -- which key, which numbers,
 * what a hand-edited file may and may not say -- and this file only says
 * *when*: before `Form_Open` (so a handler can still overrule it), on every
 * resize (noted, not written), and when the window goes, which is an allowed
 * close or an `Application.Quit` with the window still up -- the second closes
 * nothing, so it walks the forms that are shown.  The IDE's `Session` did all
 * of this by hand for its own window, and this is that, for every form.
 *
 * The flag lives on the window like `DragToMove`'s gesture: a fact about the
 * window that nothing in `BtaWidget` needs to carry.
 */
#define FORM_REMEMBER_KEY "bta-form-remember"

static bool form_remembers(BtaWidget *w)
{
    return w && w->is_form && w->gtk &&
           g_object_get_data(G_OBJECT(w->gtk), FORM_REMEMBER_KEY) != NULL;
}

/* A name in the prelude that C looks up, as `showError` is: lower case, outside
 * the surface.  A failure is printed and consumed -- a window that cannot be
 * remembered is not a reason for the window to fail. */
static void form_remember(BtaWidget *w, const char *what, int cw, int ch)
{
    if (!form_remembers(w))
        return;

    JSContext *ctx = w->ctx;
    JSValue    fn  = bta_forms_hook(ctx, "rememberWindow");

    if (JS_IsFunction(ctx, fn)) {
        JSValue argv[4] = { JS_DupValue(ctx, w->self), JS_NewString(ctx, what),
                            JS_NewInt32(ctx, cw), JS_NewInt32(ctx, ch) };
        JSValue r = JS_Call(ctx, fn, JS_UNDEFINED, 4, (JSValueConst *)argv);

        if (JS_IsException(r)) {
            JSValue     e = JS_GetException(ctx);
            const char *m = JS_ToCString(ctx, e);

            fprintf(stderr, "bintana: Remember failed: %s\n", m ? m : "?");
            if (!m)
                JS_FreeValue(ctx, JS_GetException(ctx));
            JS_FreeCString(ctx, m);
            JS_FreeValue(ctx, e);
        }
        JS_FreeValue(ctx, r);
        for (int i = 0; i < 4; i++)
            JS_FreeValue(ctx, argv[i]);
    }
    JS_FreeValue(ctx, fn);
}

/* `Application.Quit` closes nothing, so the windows still up are written down
 * here.  The list is copied first: what runs is JavaScript, and a handler of
 * its own is free to close a form, which takes it off `held_forms`. */
void bta_forms_remember_all(void)
{
    GList *shown = g_list_copy(held_forms);

    for (GList *l = shown; l; l = l->next) {
        BtaWidget *w = l->data;
        if (g_list_find(held_forms, w))
            form_remember(w, "save", 0, 0);
    }
    g_list_free(shown);
}

/*
 * A form's parts are its Timer's and its clients' -- things with no GTK
 * widget behind them.  They are not destroyed with the window, so a timer
 * that was running would keep firing into a form nobody has any more.  The
 * allowed close is the moment to stop them; `StopParts` is the prelude's and
 * it is called even on the `HideOnClose` path, where the form can be shown
 * again and the program can start its own timer again.
 */
static void form_stop_parts(BtaWidget *w)
{
    JSContext *ctx = w->ctx;
    JSValue    fn  = JS_GetPropertyStr(ctx, w->self, "StopParts");

    if (!JS_IsFunction(ctx, fn)) {
        JS_FreeValue(ctx, fn);
        return;
    }

    JSValue r = JS_Call(ctx, fn, w->self, 0, NULL);
    if (JS_IsException(r)) {
        JSValue     e   = JS_GetException(ctx);
        const char *msg = JS_ToCString(ctx, e);
        fprintf(stderr, "bintana: StopParts failed: %s\n", msg ? msg : "?");
        if (msg) JS_FreeCString(ctx, msg);
        JS_FreeValue(ctx, e);
    }
    JS_FreeValue(ctx, r);
    JS_FreeValue(ctx, fn);
}

/*
 * A form is *asked* whether it is closing, and answers by returning.
 *
 * The convention is `KeyPress`'s, for the same reason: **returning true from
 * `Form_Close` keeps the window open**, and returning nothing at all -- which is
 * what every handler written before this did -- lets it go.  So the default is
 * the old behaviour and the veto is a thing one says out loud.
 *
 * It exists because the alternative is losing work.  A window's X is the one
 * path an application cannot govern, so a form with unsaved changes had to
 * choose between saving behind the user's back and dropping what they typed --
 * `PoForm` picked the first for exactly this reason, and both are surprises.
 * With a veto, "there are three unsaved files, really quit?" is an ordinary
 * dialog: veto now, and quit from the answer.
 *
 * The handler runs while GTK is delivering `close-request`, so what it must not
 * do is close the window again from inside itself; `Application.Quit` and a
 * later `Close()` from the dialog's answer are both fine, being a return to the
 * main loop away.
 */
static gboolean on_close_request(GtkWindow *win, gpointer user_data)
{
    BtaWidget *w   = user_data;
    JSContext *ctx = w->ctx;

    JSValue  r    = bta_emit_answer(w, "Close", 0, NULL, NULL);
    gboolean stay = JS_ToBool(ctx, r) > 0;
    JS_FreeValue(ctx, r);

    /*
     * The allowed close is the moment the keepalive ends, and it is here and
     * not in `Close()` because this handler may veto -- a form that refuses
     * to go is still doing something and is still held.
     *
     * `HideOnClose` is the same release: a form that was put away is not on
     * screen, and showing it again takes the claim anew.  What it is not is
     * *destroyed*, so `closed` stays false and a later `Show` still works.
     */
    if (!stay) {
        /* Before the drop: the size is the form's last word, and a window
         * put away by `HideOnClose` is remembered the same as one closed. One
         * closed from its `Form_Open` had no size to remember. */
        form_stop_parts(w);
        if (!w->close_asked)
            form_remember(w, "save", 0, 0);
        form_drop(w);
        if (!gtk_window_get_hide_on_close(win))
            w->closed = true;
    }

    return stay;   /* TRUE = keep it open, FALSE = let the window close */
}

/* Below, with the window state: GTK4 has no size-allocate signal, so a resize is
 * heard from the window's own GdkSurface -- which exists from `realize` on. */
static void on_form_realized(GtkWidget *win, gpointer user_data);

/*
 * The desktop changed the theme under a running window.
 *
 * Raised on the form and on nothing else: what a change of theme costs is the
 * icons and colours an application chose for itself, and that is a decision a
 * *form* made -- one handler that walks its own controls, rather than the same
 * event delivered to forty of them. `Form_Resize` is the same shape for the
 * same reason.
 *
 * **Raised once GTK has drawn a frame in the new colours, not from the
 * notification.** Inside the settings' `notify` the styles are still the old
 * ones -- measured on GTK 4.22 through `Application.Theme`: `Dark` read in the
 * handler answered the ground being left, every time, and the right one a
 * frame later. GTK re-resolves the CSS in the frame's layout phase, so the
 * event waits for the second tick after the change: the first is that frame's
 * update phase, still before the styles; the second comes after it.
 *
 * **And once per change.** A desktop -- or `Application.Theme` -- moves
 * several settings for one change (`prefer-dark` and, from 4.20, the colour
 * scheme), and each notifies; a tick already pending takes the rest in.
 *
 * **A form that is not on screen hears it when it is shown**, after its
 * first frame there: a tick runs only while the window is mapped, and an
 * unmapped window's styles were measured stale too -- raising it at once
 * handed the handler the old answer. A form that is never shown never hears
 * it, and has drawn nothing that needed restyling.
 *
 * The tick holds no pointer to the wrapper: it finds it again through the
 * widget's quark, which the finaliser clears, and GTK drops the tick with the
 * window.
 */
#define THEME_TICK_KEY "bta-theme-tick"

static gboolean theme_tick(GtkWidget *win, GdkFrameClock *clock, gpointer data)
{
    int *frames = data;

    if (++*frames < 2)
        return G_SOURCE_CONTINUE;

    g_object_set_data(G_OBJECT(win), THEME_TICK_KEY, NULL);
    BtaWidget *w = g_object_get_data(G_OBJECT(win), BTA_WIDGET_QUARK);
    if (w)
        bta_emit(w, "ThemeChange", 0, NULL);
    return G_SOURCE_REMOVE;
}

static void on_theme_change(GObject *settings, GParamSpec *spec, gpointer data)
{
    BtaWidget *w   = data;
    GtkWidget *win = w->gtk;

    if (!win)
        return;
    if (g_object_get_data(G_OBJECT(win), THEME_TICK_KEY))
        return;

    g_object_set_data(G_OBJECT(win), THEME_TICK_KEY, GINT_TO_POINTER(1));
    gtk_widget_add_tick_callback(win, theme_tick, g_new0(int, 1), g_free);
}

/*
 * The window gained or lost the user's attention.
 *
 * `is-active` is the window manager's word for it, and it changes for reasons
 * the program did not cause -- a click on another window, alt-tab, a dialog
 * of its own taking the focus -- which is why it is an event and not something
 * to poll. A modal dialog opened *from* this form deactivates it, so a form that
 * pauses its timer on `Deactivate` pauses it behind its own dialogs too.
 *
 * **Only while it is on screen.** A window that is being closed or put away
 * loses its activity on the way out, and no JavaScript runs in a signal that is
 * part of hiding; what is not mapped has nothing to report.
 */
static void on_form_active(GObject *win, GParamSpec *spec, gpointer data)
{
    BtaWidget *w = data;

    if (!gtk_widget_get_mapped(GTK_WIDGET(win)))
        return;
    /* What floats over the window goes with its turn: on X11 a popover that
     * does not hide itself stayed above every other application. */
    bta_popover_window_active(GTK_WIDGET(win), gtk_window_is_active(GTK_WINDOW(win)));
    bta_emit(w, gtk_window_is_active(GTK_WINDOW(win)) ? "Activate" : "Deactivate", 0, NULL);
}

/*
 * **A window the desktop maximized is not a window GTK maximized.** The
 * runtime asks for the system title bar on Windows (`GTK_CSD=0`), so the
 * maximize button belongs to the desktop and GTK never hears
 * `gtk_window_maximize`; the `GdkToplevelLayout` it keeps for the window still
 * says it is restored. Any restyle then asks GDK for a layout -- opening a
 * menu marks its item selected -- and GDK lays the window out at its natural
 * size: still `IsZoomed` to Windows, no longer filling the screen.
 *
 * Saying the state back is what keeps the two notions in step. Calling
 * `gtk_window_maximize`/`unmaximize` is the only way to tell GDK's Win32
 * backend about the new layout (`gdk_win32_toplevel_present` is the one
 * writer of it). Maximizing a window already maximized does nothing else;
 * restoring does -- see the restored branch below.
 *
 * The key is the bit that layout currently carries: `1` maximized, `2`
 * restored, absent while full screen owns the layout. The program's own
 * `Maximized` sets it before calling GTK (`form_set_state`), so the
 * notification that follows does not present the window a second time; a
 * state the desktop set is synced here.
 */
#define FORM_MAX_STATE_KEY "bta-form-max-state"

#ifdef G_OS_WIN32
static void form_sync_maximized(BtaWidget *w, gboolean maximized)
{
    GtkWindow *win  = GTK_WINDOW(w->gtk);
    int        want = maximized ? 1 : 2;

    if (GPOINTER_TO_INT(g_object_get_data(G_OBJECT(win),
                                          FORM_MAX_STATE_KEY)) == want)
        return;

    /* Before the call, not after: presenting the window can notify again. */
    g_object_set_data(G_OBJECT(win), FORM_MAX_STATE_KEY,
                      GINT_TO_POINTER(want));

    if (maximized) {
        gtk_window_maximize(win);
        return;
    }

    /*
     * Restored is the delicate direction. The layout must stop saying
     * maximized, or the next restyle takes GDK's maximized branch and grows
     * the window to the work area. But GDK's present issues `SW_RESTORE`
     * unconditionally, and on a window the desktop has just placed -- Win+Left
     * from maximized restores and snaps in one go -- that puts the window back
     * at its pre-maximize rectangle. So the rectangle the desktop chose is read
     * first and put back if the present moved it.
     */
    GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(win));
    HWND        hwnd    = surface ? gdk_win32_surface_get_handle(surface) : NULL;
    RECT        before, after;
    gboolean    known   = hwnd && GetWindowRect(hwnd, &before);

    gtk_window_unmaximize(win);

    if (known && GetWindowRect(hwnd, &after) &&
        !EqualRect(&before, &after) && !IsZoomed(hwnd) && !IsIconic(hwnd))
        SetWindowPos(hwnd, NULL, before.left, before.top,
                     before.right - before.left, before.bottom - before.top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
}
#endif

/*
 * It was maximized, restored or put in full screen -- by the title bar, a
 * keyboard shortcut or the program's own `Maximized`/`FullScreen`. The event
 * carries nothing: the handler reads the two properties, so one that fires for
 * both at once (leaving full screen straight into a maximized window) is
 * answered by the same read.
 */
static void on_form_state(GObject *win, GParamSpec *spec, gpointer data)
{
    BtaWidget *w = data;

    if (!gtk_widget_get_mapped(GTK_WIDGET(win)))
        return;

#ifdef G_OS_WIN32
    /*
     * Full screen owns the layout: there is no maximized bit to keep in it,
     * and unmaximizing on the way in would take the window out of it. On the
     * way out, what the desktop returns to is the state to encode -- GTK's own
     * unfullscreen put the base layout back, whatever the window is now.
     */
    if (!g_strcmp0(spec->name, "fullscreened")) {
        g_object_set_data(win, FORM_MAX_STATE_KEY, NULL);
        /* Restored, the base layout unfullscreen put back is already right. */
        if (!gtk_window_is_fullscreen(GTK_WINDOW(win)) &&
            gtk_window_is_maximized(GTK_WINDOW(win)))
            form_sync_maximized(w, TRUE);
    } else if (!g_strcmp0(spec->name, "maximized")) {
        if (gtk_window_is_fullscreen(GTK_WINDOW(win)))
            g_object_set_data(win, FORM_MAX_STATE_KEY, NULL);
        else
            form_sync_maximized(w, gtk_window_is_maximized(GTK_WINDOW(win)));
    }
#endif

    bta_emit(w, "StateChange", 0, NULL);
}

static void build_form(BtaWidget *w)
{
    w->gtk = gtk_window_new();

    g_signal_connect(w->gtk, "realize", G_CALLBACK(on_form_realized), w);

    /*
     * The settings object belongs to the display and outlives every window on
     * it, so this is exactly the case `bta_widget_watch` exists for: a handler
     * left on it after the form is gone would fire on freed memory the next
     * time somebody switched themes.
     */
    GtkSettings *settings = gtk_settings_get_default();
    if (settings) {
        g_signal_connect(settings, "notify::gtk-application-prefer-dark-theme",
                         G_CALLBACK(on_theme_change), w);
        g_signal_connect(settings, "notify::gtk-theme-name",
                         G_CALLBACK(on_theme_change), w);
        /* 4.20's word for it, and the one that decides there: a desktop that
         * goes dark through the portal moves this and not `prefer-dark`, and
         * a form that did not listen never heard it. Looked up by name, since
         * the floor is 4.10 and connecting to a property that is not there is
         * a warning. */
        if (g_object_class_find_property(G_OBJECT_GET_CLASS(settings),
                                         "gtk-interface-color-scheme"))
            g_signal_connect(settings, "notify::gtk-interface-color-scheme",
                             G_CALLBACK(on_theme_change), w);
        bta_widget_watch(w, settings);
    }

    /*
     * The window's child is the surface, and nothing in between.
     *
     * It used to be a column with the surface inside it, for two reasons that
     * are both gone: `Arrangement` needed something that survived the slot being
     * replaced, and it swaps a layout manager now; and a menu bar has to go above
     * the surface, which is true of the three forms in this tree that have one
     * and of thirty-six that do not. `bta_menus_build` puts the column in when
     * there is a bar to put in it, which is the only moment it is a widget doing
     * anything.
     */
    /*
     * The window's child is the stage: an overlay whose main child is the
     * surface and whose toast layer is the box a Toast uses. The surface is
     * `w->slot` still, so `Arrangement`, the anchors and the designer's input
     * layer see what they always did; the menu bar, when there is one, goes
     * inside the overlay as the main child (`bta_menus_build`).
     */
    w->slot = bta_fixed_new();
    gtk_widget_set_hexpand(w->slot, TRUE);
    gtk_widget_set_vexpand(w->slot, TRUE);

    GtkWidget *stage = gtk_overlay_new();
    gtk_overlay_set_child(GTK_OVERLAY(stage), w->slot);
    gtk_window_set_child(GTK_WINDOW(w->gtk), stage);

    /*
     * **The toast layer, empty until something asks for one.** A box of its
     * own and not the form's Fixed: the toast is a child of the window, so it
     * follows the edge on resize and sits above the surface, and the Fixed's
     * coordinates stay the design's. The box is hidden while empty, which is
     * why a form that never toasts draws nothing extra.
     */
    GtkWidget *toast = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_halign(toast, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(toast, GTK_ALIGN_END);
    gtk_widget_set_margin_top(toast, 12);
    gtk_widget_set_margin_bottom(toast, 12);
    gtk_widget_set_margin_start(toast, 12);
    gtk_widget_set_margin_end(toast, 12);
    gtk_widget_set_visible(toast, FALSE);
    gtk_overlay_add_overlay(GTK_OVERLAY(stage), toast);
    w->toast_box = g_object_ref(toast);

    w->w = 400;
    w->h = 300;
    gtk_window_set_default_size(GTK_WINDOW(w->gtk), w->w, w->h);

    g_signal_connect(w->gtk, "close-request", G_CALLBACK(on_close_request), w);
    g_signal_connect(w->gtk, "notify::is-active",   G_CALLBACK(on_form_active), w);
    g_signal_connect(w->gtk, "notify::maximized",   G_CALLBACK(on_form_state),  w);
    g_signal_connect(w->gtk, "notify::fullscreened", G_CALLBACK(on_form_state), w);
}

/*
 * The window's icon: what the desktop shows for it in a task list, a switcher
 * or a dock.  A name from the icon search path, like Button.Icon -- and since
 * <project>/icons is in that path, an application's own icon is a file it
 * ships rather than anything the runtime has to be told about.
 *
 * Stored as it was given and only *applied* when the desktop really has it, the
 * same as a Button's: whoever picked the name is the only one who can pick a
 * fallback, and a .form must round-trip what it declared even on a machine
 * whose theme is missing it.
 */
#define FORM_ICON_KEY "bta-form-icon"

static JSValue form_get_icon(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *s = g_object_get_data(G_OBJECT(w->gtk), FORM_ICON_KEY);
    return JS_NewString(ctx, s ? s : "");
}

static JSValue form_set_icon(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *s = JS_ToCString(ctx, val);
    if (!s)
        return JS_EXCEPTION;

    g_object_set_data_full(G_OBJECT(w->gtk), FORM_ICON_KEY, g_strdup(s), g_free);
    gtk_window_set_icon_name(GTK_WINDOW(w->gtk),
                             *s && bta_icon_available(w->gtk, s) ? s : NULL);

    JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}

static JSValue form_get_text(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    const char *t = gtk_window_get_title(GTK_WINDOW(w->gtk));
    return JS_NewString(ctx, t ? t : "");
}

static JSValue form_set_text(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *s = JS_ToCString(ctx, val);
    if (!s)
        return JS_EXCEPTION;
    gtk_window_set_title(GTK_WINDOW(w->gtk), s);
    JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}

static JSValue form_get_modal(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewBool(ctx, gtk_window_get_modal(GTK_WINDOW(w->gtk)));
}

static JSValue form_set_modal(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int b = JS_ToBool(ctx, val);
    if (b < 0)
        return JS_EXCEPTION;
    gtk_window_set_modal(GTK_WINDOW(w->gtk), b);
    return JS_UNDEFINED;
}

/*
 * Clears `Default` or `Cancel` everywhere under `w` except on `keep`.
 *
 * Two buttons declaring the same one is a form in the wrong order rather than an
 * error -- so the first in tree order wins and the losers are *cleared* rather
 * than left standing. Otherwise the property grid would show two defaults and
 * the serialiser would write two, while only one of them ever did anything.
 */
static void form_keep_one(BtaWidget *w, bool cancel, BtaWidget *keep)
{
    if (!w || !w->slot)
        return;

    for (GtkWidget *c = bta_slot_first_child(w->slot);
         c; c = gtk_widget_get_next_sibling(c)) {

        BtaWidget *cw = bta_slot_child(c);
        if (!cw)
            continue;
        if (cw != keep) {
            if (cancel) cw->is_cancel  = false;
            else        cw->is_default = false;
        }
        form_keep_one(cw, cancel, keep);
    }
}

/*
 * What Enter and Escape do, settled once the form is a real window.
 *
 * **This is the only place a button reaches `gtk_window_set_default_widget`,
 * and that is the point.** A window has one default widget, so the obvious
 * design is a setter that calls it -- and the designer builds the controls of
 * the form it is drawing inside the IDE's own window, where `bta_container_attach`
 * binds every one of them to `MainForm`. A setter cannot tell that drawing from
 * an application: both are buttons whose form is a form whose widget is the root
 * window. It would hand the IDE's Enter key to a button on a canvas.
 *
 * Resolving at Show is what closes that: a drawing is never shown as a form.
 * The flags are ordinary widget state until then, which is also what makes them
 * serialisable, designable and true before the window exists.
 *
 * Escape does its own walk when it is pressed (`bta_widget_flagged`), so the
 * cancel button is settled here only to keep the declaration honest.
 */
static void form_resolve_buttons(BtaWidget *w)
{
    if (!w || !w->is_form || !GTK_IS_WINDOW(w->gtk))
        return;

    BtaWidget *def = bta_widget_flagged(w, false);
    form_keep_one(w, false, def);
    form_keep_one(w, true, bta_widget_flagged(w, true));

    gtk_window_set_default_widget(GTK_WINDOW(w->gtk), def ? def->gtk : NULL);
}

static JSValue form_show(JSContext *ctx, JSValueConst this_val,
                         int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    BtaApp    *app    = bta_current_app();
    GtkWindow *window = GTK_WINDOW(w->gtk);

    /*
     * The window is about to be shown, so the form is doing something the
     * collector must not undo -- taken **before** `Form_Open`, or a handler
     * that drops the program's own last reference while building its dialog
     * would lose it in the same turn.  `closed` is the form whose window GTK
     * already took apart: `Show` cannot bring it back, and holding it would
     * be a claim no close would ever release.
     */
    if (!w->closed)
        form_hold(w, this_val);

    /* Read the active window before adding ourselves, or a modal dialog would
     * end up transient for itself. */
    GtkWindow *parent = app && app->gapp
                            ? gtk_application_get_active_window(app->gapp) : NULL;

    if (app && app->gapp && !gtk_window_get_application(window))
        gtk_application_add_window(app->gapp, window);

    if (gtk_window_get_modal(window) && parent && parent != window &&
        !gtk_window_get_transient_for(window))
        gtk_window_set_transient_for(window, parent);

    if (!w->opened) {
        w->opened = true;
        /* Before `Form_Open`, so a handler that sizes the window itself has
         * the last word over what was remembered. */
        form_remember(w, "restore", 0, 0);
        w->opening = true;
        bta_emit(w, "Open", 0, NULL);
        w->opening = false;

        /*
         * **`Close()` in the handler closes the form**, which has not been on
         * screen: `gtk_window_close` does nothing to a window that is not
         * realized, so the call was lost and the form opened anyway. Realized
         * and not presented, it goes the way of any other close, and one that
         * `Form_Close` vetoes is shown.
         */
        if (w->close_asked) {
            gtk_widget_realize(w->gtk);
            gtk_window_close(window);
            w->close_asked = false;
            if (w->closed || JS_IsUndefined(w->held))
                return JS_UNDEFINED;
        }
    }

    /* After the Open handler, not before: a form that builds its own buttons
     * there is as ordinary as one that declared them in its .form. */
    form_resolve_buttons(w);

    gtk_window_present(GTK_WINDOW(w->gtk));
    return JS_UNDEFINED;
}

static JSValue form_close(JSContext *ctx, JSValueConst this_val,
                          int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    /* Inside `Form_Open` there is no window to close yet: `form_show` does. */
    if (w->opening)
        w->close_asked = true;
    else
        gtk_window_close(GTK_WINDOW(w->gtk));
    return JS_UNDEFINED;
}

static JSValue form_center(JSContext *ctx, JSValueConst this_val,
                           int argc, JSValueConst *argv)
{
    /* Wayland leaves window placement to the compositor; this is a no-op there
     * on purpose rather than a lie. */
    return JS_UNDEFINED;
}

/*
 * DefaultButton / CancelButton -- the form's answer to *who answers Enter, and
 * who answers Escape*.
 *
 * WinForms' spelling, kept as a **read**: the declaration is on the button and
 * this is the resolved result. Read-only, so the serialiser and the property
 * grid both skip it on their own -- a form writing a control's name into its
 * `.form` would be a second place the same answer lives, and the two would
 * eventually disagree.
 *
 * `DefaultButton` asks the *window*, not the flag, which is the point of it: it
 * is the only thing that can say `form_show` really reached GTK. Nothing else
 * about Enter is observable from JS -- a key event is not something the suite
 * can make -- so without this the whole feature would be by-hand only.
 */
static JSValue form_get_default_button(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    GtkWidget *def = GTK_IS_WINDOW(w->gtk)
                         ? gtk_window_get_default_widget(GTK_WINDOW(w->gtk))
                         : NULL;
    BtaWidget *cw = def ? bta_slot_child(def) : NULL;

    /* null and not undefined: "there is none" is an answer, and a form with no
     * default button is the ordinary case rather than a missing property. */
    return cw ? JS_DupValue(ctx, cw->self) : JS_NULL;
}

static JSValue form_get_cancel_button(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    /* The same walk Escape does, so what this reports and what Escape presses
     * cannot come apart. */
    BtaWidget *cw = bta_widget_flagged(w, true);
    return cw ? JS_DupValue(ctx, cw->self) : JS_NULL;
}

/* ------------------------------------------------------- window state */

/*
 * `Resizable` and `Maximized`, and the difference between them is the whole of
 * why there are two accessors here and not one pattern.
 *
 * **`Resizable` is a request GTK remembers**, like `Modal`: set it and it reads
 * back, window or no window. It is also the one this pair exists for -- a dialog
 * that asks for a name has nothing to gain from being dragged bigger, and
 * nothing at all from being maximised, and until now every one of them could be.
 *
 * **`Maximized` is a state, and a state is not true until there is a window to be
 * true of.** Declaring it in a `.form` works -- the request is honoured when the
 * form is shown -- but reading it back the instant it is set answers what GTK
 * knows, which before mapping is `false`. That is the honest answer rather than a
 * second stored truth, and it is what `Focused` already does: report reality, not
 * intent.
 *
 * There is no `Minimized` to read. GTK4 can ask for it and cannot answer about
 * it -- a minimised window is the compositor's business on Wayland -- so what is
 * here is `Minimize()`, a verb, which is what a thing you can request and not
 * observe should be.
 */
enum { WIN_RESIZABLE, WIN_MAXIMIZED, WIN_FULLSCREEN, WIN_HIDEONCLOSE,
       WIN_DECORATED, WIN_DRAGTOMOVE, WIN_REMEMBER };

/*
 * `DragToMove`: a press anywhere nothing else claims, dragged past the desktop's
 * threshold, moves the window -- what `GtkWindowHandle` does around a header
 * bar, done by a gesture on the window instead of a widget around the content.
 *
 * **Not a `GtkWindowHandle` in the tree**, because the tree is the form's: the
 * window's child is the surface and nothing in between (see `build_form`), and
 * a wrapper there would be one more thing `Arrangement`, the menu bar and the
 * designer's input layer all have to know about. A gesture on the window sees
 * exactly the presses that bubbled up to it, which is the same set the handle
 * sees: a `TextBox` claims its drag and still selects, and a `DrawingArea` --
 * whose `MouseDown` only listens -- is a handle. **So is a `Button`, past the
 * threshold**: `GtkButton` does not claim its press, and `GtkWindowHandle` has
 * no rule about its children either, so a header bar's buttons drag the window
 * the same way. Measured in `testFrameless`.
 *
 * The threshold is what keeps a click a click: `MouseDown`, `MouseUp` and
 * `DblClick` still arrive for a press that never moved far, and only the one
 * that did becomes a move. The move itself is the compositor's
 * (`gdk_toplevel_begin_move`), so it works the same on Wayland, where nothing
 * else can place a window.
 *
 * The gesture belongs to the window (`gtk_widget_add_controller`) and its
 * handler takes nothing from us but the widget it is attached to, so there is
 * no `BtaWidget` behind it for a finaliser to have to unhook.
 */
#define FORM_DRAG_KEY "bta-form-drag"

static void on_form_drag_update(GtkGestureDrag *g, double dx, double dy,
                                gpointer user_data)
{
    GtkEventController *c   = GTK_EVENT_CONTROLLER(g);
    GtkWidget          *win = gtk_event_controller_get_widget(c);
    double              sx, sy;

    if (!gtk_gesture_drag_get_start_point(g, &sx, &sy) ||
        !gtk_drag_check_threshold(win, (int)sx, (int)sy,
                                  (int)(sx + dx), (int)(sy + dy)))
        return;

    GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(win));
    if (!surface || !GDK_IS_TOPLEVEL(surface))
        return;

    /* The start point is in the window's coordinates, and the surface's are
     * offset from those by whatever the window draws outside itself (a CSD
     * shadow). */
    double nx, ny;
    gtk_native_get_surface_transform(GTK_NATIVE(win), &nx, &ny);

    gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_CLAIMED);
    gdk_toplevel_begin_move(GDK_TOPLEVEL(surface),
                            gtk_gesture_get_device(GTK_GESTURE(g)),
                            (int)gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(g)),
                            sx + nx, sy + ny,
                            gtk_event_controller_get_current_event_time(c));
    gtk_event_controller_reset(c);
}

static void form_set_drag_to_move(BtaWidget *w, bool on)
{
    GtkEventController *was = g_object_get_data(G_OBJECT(w->gtk), FORM_DRAG_KEY);

    if (on == (was != NULL))
        return;

    if (!on) {
        g_object_set_data(G_OBJECT(w->gtk), FORM_DRAG_KEY, NULL);
        gtk_widget_remove_controller(w->gtk, was);
        return;
    }

    GtkGesture *g = gtk_gesture_drag_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(g), GDK_BUTTON_PRIMARY);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(g),
                                               GTK_PHASE_BUBBLE);
    g_signal_connect(g, "drag-update", G_CALLBACK(on_form_drag_update), NULL);
    gtk_widget_add_controller(w->gtk, GTK_EVENT_CONTROLLER(g));
    g_object_set_data(G_OBJECT(w->gtk), FORM_DRAG_KEY, g);
}

static JSValue form_get_state(JSContext *ctx, JSValueConst this_val, int magic)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    GtkWindow *win = GTK_WINDOW(w->gtk);
    switch (magic) {
    case WIN_RESIZABLE:   return JS_NewBool(ctx, gtk_window_get_resizable(win));
    case WIN_FULLSCREEN:  return JS_NewBool(ctx, gtk_window_is_fullscreen(win));
    case WIN_HIDEONCLOSE: return JS_NewBool(ctx, gtk_window_get_hide_on_close(win));
    case WIN_DECORATED:   return JS_NewBool(ctx, gtk_window_get_decorated(win));
    case WIN_DRAGTOMOVE:
        return JS_NewBool(ctx, g_object_get_data(G_OBJECT(win), FORM_DRAG_KEY) != NULL);
    case WIN_REMEMBER:    return JS_NewBool(ctx, form_remembers(w));
    default:            return JS_NewBool(ctx, gtk_window_is_maximized(win));
    }
}

static JSValue form_set_state(JSContext *ctx, JSValueConst this_val,
                              JSValueConst val, int magic)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int b = JS_ToBool(ctx, val);
    if (b < 0)
        return JS_EXCEPTION;

    GtkWindow *win = GTK_WINDOW(w->gtk);
    switch (magic) {
    case WIN_RESIZABLE:
        gtk_window_set_resizable(win, b);
        break;
    case WIN_FULLSCREEN:
#ifdef G_OS_WIN32
        /* Full screen owns the layout now; see form_sync_maximized. */
        g_object_set_data(G_OBJECT(win), FORM_MAX_STATE_KEY, NULL);
#endif
        if (b) gtk_window_fullscreen(win); else gtk_window_unfullscreen(win);
        break;
    case WIN_HIDEONCLOSE:
        gtk_window_set_hide_on_close(win, b);
        break;
    case WIN_DECORATED:
        gtk_window_set_decorated(win, b);
        break;
    case WIN_DRAGTOMOVE:
        form_set_drag_to_move(w, b);
        break;
    case WIN_REMEMBER:
        g_object_set_data(G_OBJECT(win), FORM_REMEMBER_KEY, b ? GINT_TO_POINTER(1) : NULL);
        break;
    default:
#ifdef G_OS_WIN32
        /* The layout this call is about to set; see form_sync_maximized. */
        g_object_set_data(G_OBJECT(win), FORM_MAX_STATE_KEY,
                          GINT_TO_POINTER(b ? 1 : 2));
#endif
        if (b) gtk_window_maximize(win);   else gtk_window_unmaximize(win);
        break;
    }
    return JS_UNDEFINED;
}

static JSValue form_minimize(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    gtk_window_minimize(GTK_WINDOW(w->gtk));
    return JS_UNDEFINED;
}

/*
 * `Resize(width, height)` -- the window changed size.
 *
 * GTK4 removed the `size-allocate` *signal*, so what reports a resize is the
 * window's `GdkSurface::layout` -- see `on_surface_size` for why it is that and
 * not the `default-width`/`default-height` pair it used to be. That pair was
 * "verified rather than assumed" here, and the verification was wrong: the note
 * this replaces claimed `gtk_widget_get_width` already answered the new size
 * when the notification arrived, and measuring it properly -- a real window
 * dragged from 400x300 to 640x500 -- showed it answering the old one.
 *
 * **One resize is one event.** The last size emitted is kept and compared,
 * which swallows the layouts that report no change -- a form that relaid itself
 * twice per drag step would be this event's whole cost.
 */
#define LAST_SIZE_KEY "bta-last-size"

/*
 * A window's size, told by the thing that has it.
 *
 * **`notify::default-width` looked like the way to hear about a resize and was
 * not.** It fires when GTK updates the size the window would *remember*, which
 * happens before the new size has been laid out -- so the handler read
 * `gtk_widget_get_width()` and got the size the window had *before* the change,
 * every time, and the size it was being told about never arrived at all.
 * Measured on a real display: a window dragged from 400x300 to 640x500 raised
 * one `Resize` saying `400x300`, with `Bounds()` already answering 640x500. And
 * on the way up the notification comes while there is no allocation at all, so
 * the 0x0 guard dropped it and **no window was ever told the size it opened
 * at** -- which is what this event's own documentation promised. A secondary
 * window was hit hardest, since a form that is never resized by hand got no
 * `Resize` in its whole life.
 *
 * `GdkSurface::layout` is the one that means it: GTK4 has no `size-allocate`,
 * and this is the signal `GtkWindow` itself lays the window out on. Hooking it
 * from our own `realize` handler is what puts ours *after* GTK's -- the class
 * closure for `realize` runs before any user handler, so `gtk_window_realize`
 * has already connected by the time this does, and same-signal handlers run in
 * connection order. The allocation is therefore done when the event is raised,
 * which is what makes the pair it carries agree with `Bounds()`. Measured, not
 * assumed: hearing the surface's `notify::width` instead gives the right numbers
 * a frame *before* the layout that carries them out, and every `Bounds()` read
 * inside such a handler answers about the previous size.
 *
 * `layout` is also emitted for a relayout that is not a resize, and the pair is
 * still packed into one value with repeats dropped -- a form relaid out twice
 * per drag step is what that would cost.
 */
static void on_surface_size(GdkSurface *surface, int cw, int ch, gpointer user_data)
{
    BtaWidget *w = user_data;

    /* 0x0 is not a size anybody asked to hear about. */
    if (cw <= 0 || ch <= 0)
        return;

    gpointer was = g_object_get_data(G_OBJECT(w->gtk), LAST_SIZE_KEY);
    guint    now = ((guint)cw << 16) | (guint)ch;
    if (was && GPOINTER_TO_UINT(was) == now)
        return;
    g_object_set_data(G_OBJECT(w->gtk), LAST_SIZE_KEY, GUINT_TO_POINTER(now));

    form_remember(w, "size", cw, ch);

    JSValue argv[2] = { JS_NewInt32(w->ctx, cw), JS_NewInt32(w->ctx, ch) };
    JSValue r = bta_emit_answer(w, "Resize", 2, argv, NULL);

    JS_FreeValue(w->ctx, r);
    JS_FreeValue(w->ctx, argv[0]);
    JS_FreeValue(w->ctx, argv[1]);
}

/*
 * The surface is made at realize and destroyed at unrealize, so this is the one
 * place it can be hooked -- and it can happen twice, which would connect a
 * second handler and report every resize twice.  Asking GTK whether this widget
 * is already listening to that surface is the check; a flag of our own would be
 * a second bookkeeping to keep in step with GTK's own lifetime.
 *
 * `bta_widget_watch` is what unhooks it: the surface is not the widget, so the
 * finaliser's sweep over gtk/inner/slot cannot find it on its own.
 */
static void on_form_realized(GtkWidget *win, gpointer user_data)
{
    BtaWidget  *w       = user_data;
    GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(win));

    if (!surface ||
        g_signal_handler_find(surface, G_SIGNAL_MATCH_DATA,
                              0, 0, NULL, NULL, w) != 0)
        return;

    /*
     * A window that is closed and shown again is unrealized and realized again,
     * and GTK gives it a **new** surface each time -- so the one before it would
     * sit in the watch list until the form itself was collected, one dead
     * surface per opening. A window has exactly one, so the previous one goes.
     */
    for (guint i = 0; w->watched && i < w->watched->len; i++) {
        if (GDK_IS_SURFACE(w->watched->pdata[i])) {
            bta_widget_forget(w, w->watched->pdata[i]);
            break;
        }
    }

    g_signal_connect(surface, "layout", G_CALLBACK(on_surface_size), w);
    bta_widget_watch(w, surface);
}

static const JSCFunctionListEntry form_props[] = {
    /* Text -> string
     *   the window title. **Translated**. `Caption` is an alias
     */
    JS_CGETSET_DEF("Text",  form_get_text,  form_set_text),
    /* Icon -> string
     *   the window's icon, for a task list or a dock. A name the theme lacks
     *   is not shown but **is kept**, so a `.form` round-trips
     */
    JS_CGETSET_DEF("Icon",  form_get_icon,  form_set_icon),
    /* Modal -> boolean
     *   blocks its parent. Made transient for the active window on `Show()`
     */
    JS_CGETSET_DEF("Modal", form_get_modal, form_set_modal),
    /* DefaultButton
     *   the button Enter presses, resolved from whichever declared `Default`.
     *   **`null` inside `Form_Open`** — it is settled after that handler
     */
    JS_CGETSET_DEF("DefaultButton", form_get_default_button, NULL),
    /* CancelButton
     *   the button Escape presses, likewise
     */
    JS_CGETSET_DEF("CancelButton",  form_get_cancel_button,  NULL),
    /* Show()
     *   presents the window, and fires `Open` **before returning** the first
     *   time. **The runtime holds the form while its window is open**, so
     *   `new AskForm().Show()` needs no reference kept anywhere
     */
    JS_CFUNC_DEF("Show",   0, form_show),
    /* Close()
     *   closes it, through `Form_Close`, which may refuse. The runtime's
     *   claim on the form ends here, and on `HideOnClose` when it is put away.
     *   Called in `Form_Open`, the form is closed when that returns and is
     *   never on screen
     */
    JS_CFUNC_DEF("Close",  0, form_close),
    /* Center()
     *   **a no-op on Wayland**: the compositor places windows.
     *   [`Screen`](docs/llm/library.md#screen) answers how big the desktop
     *   is, which is a different question from where a window goes
     */
    JS_CFUNC_DEF("Center", 0, form_center),
    /* Resizable -> boolean
     *   bounds the **user**, not the layout: the contents still drive the
     *   size, so a longer translation still opens it wider. Default `true`
     */
    JS_CGETSET_MAGIC_DEF("Resizable",  form_get_state, form_set_state, WIN_RESIZABLE),
    /* Maximized -> boolean
     *   a **state**: reads `false` until there is a window; set before
     *   `Show()` it applies when the window appears. **Keep it out of the
     *   `.form`**
     */
    JS_CGETSET_MAGIC_DEF("Maximized",  form_get_state, form_set_state, WIN_MAXIMIZED),
    /* FullScreen -> boolean
     *   the same, for the whole screen
     */
    JS_CGETSET_MAGIC_DEF("FullScreen", form_get_state, form_set_state, WIN_FULLSCREEN),
    /*
     * Closed, or put away?
     *
     * A window that is *the* something -- the find bar's own window, a palette,
     * a log -- is opened and closed over and over, and each time it comes back
     * it should be where it was, with what was typed in it.
     *
     * **And without this it does not come back at all.** GTK takes the window
     * apart on close, and this runtime builds a form's window once, when the
     * form is constructed: `Show` on a closed one is not an error and not a
     * window either -- measured, it stays 0x0 forever. So a form meant to be
     * reopened either says this, or is constructed again every time (which is
     * what the IDE's dialogs do). Hidden, `Show` brings it back with its size
     * and everything in it.
     *
     * `Form_Close` still runs and can still veto: what is being chosen here is
     * what happens once the close is allowed, not whether it is.
     */
    /* HideOnClose -> boolean
     *   put away instead of taken apart. **A closed form's window is
     *   destroyed**, so `Show()` on it is not a window either — it stays 0×0.
     *   Declare this, or construct the form again
     */
    JS_CGETSET_MAGIC_DEF("HideOnClose", form_get_state, form_set_state, WIN_HIDEONCLOSE),
    /* Remember -> boolean
     *   the window comes back as the person left it: its size, whether it was
     *   maximised and where each named `Split` divider sat, kept in
     *   `Settings` under `window.<FormClass>`. Restored before `Form_Open`,
     *   so a handler that sizes the window itself still wins; written when
     *   the window closes or `Application.Quit` runs. **There is no
     *   position**: GTK4 cannot place its own window. Default `false`
     */
    JS_CGETSET_MAGIC_DEF("Remember",    form_get_state, form_set_state, WIN_REMEMBER),
    /* Decorated -> boolean
     *   whether the desktop draws a title bar and a frame. `false` is a window
     *   of only its contents — a clock, a splash, a palette — which **cannot be
     *   moved by the user** unless it also says `DragToMove`. With a
     *   `Background` of `"rgba(0,0,0,0)"` the desktop shows through wherever
     *   nothing is drawn, on a compositing desktop. Default `true`
     */
    JS_CGETSET_MAGIC_DEF("Decorated",   form_get_state, form_set_state, WIN_DECORATED),
    /* DragToMove -> boolean
     *   a press dragged anywhere on the form that **no control claims** moves
     *   the window, as a header bar does. A press that does not move past the
     *   desktop's threshold is still a click — `MouseDown`, `DblClick` and a
     *   `Button`'s `Click` arrive — and a `TextBox` claims its drag and still
     *   selects; a drag that starts on a `Button` moves the window, the same as
     *   in GTK's own header bars. What a window with `Decorated` `false` needs
     *   to be movable at all. Default `false`
     */
    JS_CGETSET_MAGIC_DEF("DragToMove",  form_get_state, form_set_state, WIN_DRAGTOMOVE),
    /* Minimize()
     *   a verb because there is nothing to read back — GTK reports nothing
     *   about a minimised window
     */
    JS_CFUNC_DEF("Minimize", 0, form_minimize),
};

/* ------------------------------------------------------------- Container */

static JSValue container_add(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv)
{
    BtaWidget *p = bta_this(ctx, this_val);
    if (!p)
        return JS_EXCEPTION;

    BtaWidget *c = argc > 0 ? bta_widget_of(argv[0]) : NULL;
    if (!c)
        return JS_ThrowTypeError(ctx, "Add() expects a widget");

    /* Before GTK holds it: adopt binds the form and runs after the attach, so
     * this is the only point a refusal leaves nothing behind. It also takes the
     * control out of wherever it was, which is what makes `Add` a move. */
    if (!bta_widget_bring_in(ctx, this_val, p, c, true))
        return JS_EXCEPTION;

    /* A page is the notebook's before `Switch` says it is showing. */
    GtkWidget *book = p->slot && GTK_IS_NOTEBOOK(p->slot) ? p->slot : NULL;

    bta_notebook_hold(book);
    if (!bta_container_attach(ctx, p, c)) {
        bta_notebook_settle(book);
        return JS_EXCEPTION;
    }
    bta_widget_relayout(c);

    /* Hold a JS reference so the wrapper (and its event bindings) outlive the
     * caller's expression, and bind the child to the form. */
    bta_widget_adopt(ctx, this_val, p, argv[0], c);
    bta_notebook_settle(book);
    return JS_UNDEFINED;
}

/*
 * Arrangement picks how a container lays its children out: "Fixed" keeps the
 * RAD x/y model, "Horizontal"/"Vertical" swap in a box so the contents follow
 * the window when it is resized.  Containers whose slot *is* their own widget
 * (HBox, HSplit, ...) already are their arrangement and reject the change.
 */
/*
 * Anchored: whether this container's children follow it when it is resized.
 *
 * On by default, which is what a window wants. Off is for a surface that is a
 * drawing board and not a running form -- the designer's canvas, above all,
 * which is stretched to whatever room the IDE has and must still show every
 * control at the size and place the .form says. Anchoring it would show the
 * form as if it had been designed at the canvas's size, which is nothing
 * anybody drew.
 *
 * Meaningless on a container that is not Fixed, the way Expand is meaningless
 * on one that is; it is ignored there rather than refused.
 */
static JSValue cont_get_anchored(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    if (!w->slot)
        return JS_ThrowTypeError(ctx, "not a container");
    return JS_NewBool(ctx, w->anchored);
}

static JSValue cont_set_anchored(JSContext *ctx, JSValueConst this_val,
                                 JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    if (!w->slot)
        return JS_ThrowTypeError(ctx, "not a container");

    int b = JS_ToBool(ctx, val);
    if (b < 0)
        return JS_EXCEPTION;

    w->anchored = b;
    bta_fixed_set_anchored(w->slot, b);
    return JS_UNDEFINED;
}

/*
 * Designing: this container holds a drawing of a form, not a form.
 *
 * What it changes is the dispatch -- see bta_widget_drawn -- and nothing about
 * layout or drawing: the controls inside are real and look real, they simply
 * do not run `<name>_<event>` on the form that owns them, which in a designer
 * is the designer's own.
 */
static JSValue cont_get_designing(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    if (!w->slot)
        return JS_ThrowTypeError(ctx, "not a container");
    return JS_NewBool(ctx, w->designing);
}

static JSValue cont_set_designing(JSContext *ctx, JSValueConst this_val,
                                  JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    if (!w->slot)
        return JS_ThrowTypeError(ctx, "not a container");

    int b = JS_ToBool(ctx, val);
    if (b < 0)
        return JS_EXCEPTION;
    w->designing = b;
    return JS_UNDEFINED;
}

/*
 * Spacing and Homogeneous belong to the box a container *is arranged as*, not
 * to a class of its own -- which is why they live here now.  On a container
 * that is not arranged as a box they read 0 and false and assigning is ignored,
 * the same bargain Expand makes inside a Fixed: meaningless, not an error.
 */
static JSValue cont_get_spacing(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    if (bta_surface_is_box(w->slot))
        return JS_NewInt32(ctx, gtk_box_layout_get_spacing(
            GTK_BOX_LAYOUT(gtk_widget_get_layout_manager(w->slot))));
    if (w->slot && GTK_IS_GRID(w->slot))
        return JS_NewInt32(ctx, (int)gtk_grid_get_column_spacing(GTK_GRID(w->slot)));
    /* A flow spaces in two directions and is asked for one number, so it is
     * kept square: two properties for one gap nobody wants apart. */
    if (w->slot && GTK_IS_FLOW_BOX(w->slot))
        return JS_NewInt32(ctx,
            (int)gtk_flow_box_get_column_spacing(GTK_FLOW_BOX(w->slot)));
    return JS_NewInt32(ctx, 0);
}

static JSValue cont_set_spacing(JSContext *ctx, JSValueConst this_val,
                                JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int32_t n;
    if (!bta_to_int(ctx, val, "Spacing", &n))
        return JS_EXCEPTION;
    /* Refused, like RowSpacing/ColumnSpacing are: a negative gap would reach
     * GTK as a guint of four billion and more. */
    if (n < 0)
        return JS_ThrowRangeError(ctx, "Spacing cannot be negative");
    if (bta_surface_is_box(w->slot))
        gtk_box_layout_set_spacing(
            GTK_BOX_LAYOUT(gtk_widget_get_layout_manager(w->slot)), (guint)n);
    else if (w->slot && GTK_IS_GRID(w->slot)) {
        gtk_grid_set_row_spacing(GTK_GRID(w->slot), (guint)n);
        gtk_grid_set_column_spacing(GTK_GRID(w->slot), (guint)n);
    } else if (w->slot && GTK_IS_FLOW_BOX(w->slot)) {
        gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(w->slot), (guint)n);
        gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(w->slot), (guint)n);
    }
    return JS_UNDEFINED;
}

static JSValue cont_get_homogeneous(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    if (w->slot && GTK_IS_FLOW_BOX(w->slot))
        return JS_NewBool(ctx, gtk_flow_box_get_homogeneous(GTK_FLOW_BOX(w->slot)));
    return JS_NewBool(ctx, bta_surface_is_box(w->slot) &&
        gtk_box_layout_get_homogeneous(
            GTK_BOX_LAYOUT(gtk_widget_get_layout_manager(w->slot))));
}

static JSValue cont_set_homogeneous(JSContext *ctx, JSValueConst this_val,
                                    JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int b = JS_ToBool(ctx, val);
    if (b < 0)
        return JS_EXCEPTION;
    if (bta_surface_is_box(w->slot))
        gtk_box_layout_set_homogeneous(
            GTK_BOX_LAYOUT(gtk_widget_get_layout_manager(w->slot)), b);
    else if (w->slot && GTK_IS_GRID(w->slot)) {
        /* Both axes: a homogeneous grid is a chessboard, and one axis of it is
         * a thing nobody has ever asked for by that name. */
        gtk_grid_set_row_homogeneous(GTK_GRID(w->slot), b);
        gtk_grid_set_column_homogeneous(GTK_GRID(w->slot), b);
    } else if (w->slot && GTK_IS_FLOW_BOX(w->slot))
        gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(w->slot), b);
    return JS_UNDEFINED;
}

static JSValue cont_get_arrangement(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    if (!w->slot)
        return JS_ThrowTypeError(ctx, "not a container");

    /*
     * A container that is not one of our surfaces has no arrangement to report:
     * what it does with its children is its nature -- a Split is two halves, a
     * Grid is a table, a RowList is rows. Answering "Horizontal" for one of those
     * would put a second, unsettable spelling of the same fact in the .form, and
     * loading it back would throw.
     *
     * **Asked of the surface and not of the slot's type**, which is the change
     * the layout manager brought: a `Panel` arranged `Horizontal` is the same
     * `BtaFixed` widget it was when it was arranged `Fixed`, so the type cannot
     * answer this and the manager has to.
     */
    if (!BTA_IS_FIXED(w->slot))
        return JS_NewString(ctx, "");
    if (bta_surface_is_fixed(w->slot))
        return JS_NewString(ctx, "Fixed");

    return JS_NewString(ctx,
        gtk_orientable_get_orientation(
            GTK_ORIENTABLE(gtk_widget_get_layout_manager(w->slot)))
            == GTK_ORIENTATION_HORIZONTAL ? "Horizontal" : "Vertical");
}

/*
 * Placement: how this container decides where a child goes.
 *
 * `Arrangement` is what a person may *choose* and reads `""` on a container
 * whose nature settles it; this is the answer for every container, which is a
 * different question and the one an editor has to ask. Six words, because
 * there are six kinds of answer a gesture has to be written against:
 *
 *   Coordinates  a drawing surface: X/Y mean something, dragging moves
 *   Order        a box, a grid, a flow, a list of rows: the place in the line
 *   Layers       a stack: the order is the z-order, index 0 is what fills
 *   Pages        one at a time behind a strip: there is no "where the pointer is"
 *   Halves       a split: two places, and the index names which
 *   Single       one child and one place: an `AspectFrame`, which gives it the
 *                whole rectangle its proportion works out
 *
 * It exists because the designer was deciding this by class name -- a table of
 * six names in JavaScript, which is how `Overlay`, `Flow` and `RowList` came to
 * be on its palette while every gesture treated them as boxes and raised *this
 * container has no order to give*. The runtime is the only thing that knows what
 * its slot is; asking it is one sentence instead of a second list to keep in
 * step. The same trade `Widget.Available` made.
 *
 * Read-only, so the serialiser passes over it: it is not a property of the file,
 * it is a fact about the class and its arrangement.
 */
static JSValue cont_get_placement(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    if (!w->slot)
        return JS_ThrowTypeError(ctx, "not a container");

    if (BTA_IS_FIXED(w->slot) && bta_surface_is_fixed(w->slot))
        return JS_NewString(ctx, "Coordinates");
    if (GTK_IS_OVERLAY(w->slot))
        return JS_NewString(ctx, "Layers");
    if (GTK_IS_NOTEBOOK(w->slot) || GTK_IS_STACK(w->slot))
        return JS_NewString(ctx, "Pages");
    if (GTK_IS_PANED(w->slot))
        return JS_NewString(ctx, "Halves");
    if (bta_container_order(w->slot))
        return JS_NewString(ctx, "Order");

    /* One child, and one place to put it: there is no coordinate to give it, no
     * order to put it in and nothing to choose -- an `AspectFrame` hands its
     * child the whole rectangle the proportion works out. A gesture there is
     * *land*, which is why it needs a word of its own: told `Coordinates` an editor offers X/Y that do nothing, told
     * `Order` it asks for an order the container has not got. */
    if (GTK_IS_ASPECT_FRAME(w->slot))
        return JS_NewString(ctx, "Single");

    /* Nothing answers this today -- every container the runtime has is one of
     * the six above. It stays as the answer for a slot nobody has classified,
     * because a guess would be worse than a blank. */
    return JS_NewString(ctx, "");
}

static JSValue cont_set_arrangement(JSContext *ctx, JSValueConst this_val,
                                    JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    if (!w->slot)
        return JS_ThrowTypeError(ctx, "not a container");

    /* Only a surface of ours can be re-arranged. Every other container's
     * arrangement is its nature: a Split is two halves, a Grid is a table, a
     * RowList is rows, and a Switcher's pages are a stack the strip points at. */
    if (!BTA_IS_FIXED(w->slot))
        return JS_ThrowTypeError(ctx,
            "%s arranges its children by its own nature",
            w->name ? w->name : "this container");

    const char *s = JS_ToCString(ctx, val);
    if (!s)
        return JS_EXCEPTION;

    bool           fixed = !g_ascii_strcasecmp(s, "Fixed");
    bool           row   = !g_ascii_strcasecmp(s, "Horizontal");
    bool           col   = !g_ascii_strcasecmp(s, "Vertical");

    if (!fixed && !row && !col) {
        JSValue e = JS_ThrowRangeError(ctx,
            "Arrangement must be Fixed, Horizontal or Vertical, not '%s'", s);
        JS_FreeCString(ctx, s);
        return e;
    }
    JS_FreeCString(ctx, s);

    /*
     * **The children do not move.** They are children of the same widget, and
     * what changes is who lays them out -- so there is nothing to unparent, no
     * order to rebuild, no reference to hold across the swap, and no holder to
     * put a new slot into.
     *
     * This is what the two-box `Panel` bought at the cost of a CSS bug, and it
     * used to be thirty-one lines of it here: every child taken off, the old slot
     * removed from whichever of four kinds of holder it sat in, the new one put
     * back, and every child re-parented in order. Their `x`/`y` were never touched
     * then either, which is why `Fixed` -> `Horizontal` -> `Fixed` put every
     * control back where it was; now nothing is touched at all.
     */
    GtkLayoutManager *had = gtk_widget_get_layout_manager(w->slot);

    if (fixed) {
        if (!bta_surface_is_fixed(w->slot))
            gtk_widget_set_layout_manager(w->slot, bta_fixed_layout_new());
    } else if (GTK_IS_BOX_LAYOUT(had)) {
        /*
         * Already a box: turn it, and keep it. `Spacing` and `Homogeneous`
         * belong to the box a container is arranged as, and building a fresh one
         * to go from a row to a column would silently drop both -- which the
         * version that replaced the whole slot did.
         */
        gtk_orientable_set_orientation(GTK_ORIENTABLE(had),
            row ? GTK_ORIENTATION_HORIZONTAL : GTK_ORIENTATION_VERTICAL);
    } else {
        gtk_widget_set_layout_manager(w->slot,
            gtk_box_layout_new(row ? GTK_ORIENTATION_HORIZONTAL
                                   : GTK_ORIENTATION_VERTICAL));
    }

    /*
     * The classes GTK's own boxes carry, because a theme reads them: Adwaita's
     * `linked` is `.linked:not(.vertical) > button`, so a vertical strip has to
     * say so and a horizontal one has to not. A `GtkBox` adds these from its
     * orientation; a widget wearing a box layout has to be told.
     */
    gtk_widget_remove_css_class(w->slot, "horizontal");
    gtk_widget_remove_css_class(w->slot, "vertical");
    if (row) gtk_widget_add_css_class(w->slot, "horizontal");
    if (col) gtk_widget_add_css_class(w->slot, "vertical");

    /* What kind of container a child is in is exactly what HAlign/VAlign are
     * carried out by, and it has just changed: a control that was centred in a
     * row must not stay GTK-centred inside a rectangle a surface works out for
     * itself. */
    for (GtkWidget *c = gtk_widget_get_first_child(w->slot); c;
         c = gtk_widget_get_next_sibling(c)) {
        BtaWidget *cw = g_object_get_data(G_OBJECT(c), BTA_WIDGET_QUARK);
        if (cw)
            bta_widget_relayout(cw);
    }

    /* Anchoring is the container's answer and the manager is where it lives, so
     * a new one has to be told -- including coming back from a box, which had
     * nowhere to keep it. */
    bta_fixed_set_anchored(w->slot, w->anchored);
    return JS_UNDEFINED;
}

/*
 * The children actually in this container, in layout order.  Read from GTK
 * rather than from a JS-side list, so it stays true no matter how a child got
 * there -- .form loading, Add(), or anything that reparents later.
 */
static JSValue cont_get_children(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *p = bta_this(ctx, this_val);
    if (!p)
        return JS_EXCEPTION;

    JSValue  arr = JS_NewArray(ctx);
    uint32_t i   = 0;

    if (!p->slot)
        return arr;

    /*
     * A notebook's GTK children are its header and its stack, not its pages, so
     * walking them would answer nothing at all.  The pages are what a page is a
     * child of the notebook means.
     */
    if (GTK_IS_NOTEBOOK(p->slot)) {
        GtkNotebook *nb = GTK_NOTEBOOK(p->slot);
        int          n  = gtk_notebook_get_n_pages(nb);

        for (int k = 0; k < n; k++) {
            BtaWidget *cw = bta_slot_child(gtk_notebook_get_nth_page(nb, k));
            if (cw)
                JS_SetPropertyUint32(ctx, arr, i++, JS_DupValue(ctx, cw->self));
        }
        return arr;
    }

    for (GtkWidget *c = bta_slot_first_child(p->slot);
         c; c = gtk_widget_get_next_sibling(c)) {

        BtaWidget *cw = bta_slot_child(c);
        if (cw)
            JS_SetPropertyUint32(ctx, arr, i++, JS_DupValue(ctx, cw->self));
    }
    return arr;
}

JSValue bta_container_clear(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *p = bta_this(ctx, this_val);
    if (!p)
        return JS_EXCEPTION;
    if (!p->slot)
        return JS_ThrowTypeError(ctx, "not a container");

    /*
     * A notebook first: its children are pages, kept in a stack of GTK's own,
     * and what the generic walk below would find is the tab bar -- unparenting
     * that leaves a notebook that can no longer hold a page.
     */
    if (GTK_IS_NOTEBOOK(p->slot)) {
        GtkWidget *page;
        while ((page = gtk_notebook_get_nth_page(GTK_NOTEBOOK(p->slot), 0))) {
            BtaWidget *pw = bta_slot_child(page);
            if (pw) {
                if (!bta_container_detach(ctx, pw))
                    return JS_EXCEPTION;
            } else {
                gtk_notebook_remove_page(GTK_NOTEBOOK(p->slot), 0);
            }
        }
        return JS_UNDEFINED;
    }

    /* Before the rows are collected: it can run a `LostFocus`, and the program
     * may take rows out in it, or the list. */
    if (GTK_IS_LIST_BOX(p->slot)) {
        bta_list_box_row_leaving(GTK_LIST_BOX(p->slot), NULL);
        if (!p->slot)
            return JS_UNDEFINED;
    }

    /*
     * Two passes, and both halves matter.
     *
     * **Collected first**, because detaching moves the sibling list underneath a
     * walk: `gtk_widget_get_first_child` in a loop only works while every child
     * is going, and the moment one stays it hands back the same widget forever.
     *
     * **And only what is ours**, because a container's internal children sit
     * among its contents -- a `GtkPaned`'s drag handle, a scroller's bars -- and
     * they are not what `Clear()` was asked about. The old walk had a
     * `gtk_widget_unparent(c)` fallback for "not ours", which is how clearing a
     * `Split` came to unparent the handle and then read a widget that was no
     * longer there: three
     * `Gtk-CRITICAL gtk_widget_unparent: assertion 'GTK_IS_WIDGET (widget)'
     * failed` per call for a paned, one for an overlay, and success reported
     * either way, which is why it sat unnoticed. A container empties of its
     * children and keeps its own machinery.
     *
     * A ref each, so a pointer stays a pointer across the detach that frees it;
     * the wrapper holds one of its own (`g_object_ref_sink` at construction), so
     * this only has to outlive the loop.
     */
    GPtrArray *ours = g_ptr_array_new_with_free_func(g_object_unref);

    for (GtkWidget *c = bta_slot_first_child(p->slot); c;
         c = gtk_widget_get_next_sibling(c)) {
        /* A ListBox's rows are text and have no wrapper, and they *are* its
         * contents -- the one kind of child that is ours without being one of
         * ours. */
        if (bta_slot_child(c) || GTK_IS_LIST_BOX(p->slot))
            g_ptr_array_add(ours, g_object_ref(c));
    }

    /* The page showing goes last: before it, each one taken out would hand the
     * switcher to the next and say so, for pages that are all leaving. */
    guint at;
    if (GTK_IS_STACK(p->slot) &&
        g_ptr_array_find(ours, gtk_stack_get_visible_child(GTK_STACK(p->slot)), &at))
        g_ptr_array_add(ours, g_ptr_array_steal_index(ours, at));

    JSValue ret = JS_UNDEFINED;

    for (guint i = 0; i < ours->len; i++) {
        GtkWidget *c  = ours->pdata[i];
        BtaWidget *cw = bta_slot_child(c);

        if (cw) {
            if (!bta_container_detach(ctx, cw)) {
                ret = JS_EXCEPTION;
                break;
            }
        } else if (gtk_widget_get_parent(c) == p->slot) {
            gtk_list_box_remove(GTK_LIST_BOX(p->slot), c);   /* a text row */
        }
    }

    g_ptr_array_free(ours, TRUE);
    return ret;
}

static JSValue container_clear(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv)
{
    return bta_container_clear(ctx, this_val);
}

/*
 * The deepest Bintana widget under a point, or null for empty space.
 *
 * The designer needs this to select a control nested inside a container, and
 * asking GTK is the only way to get it right: a Frame insets its contents by a
 * border and a label whose sizes are the theme's business, so redoing the
 * arithmetic in JS would mis-hit by a few pixels on exactly the containers
 * that make nesting worth having.
 */
static JSValue cont_pick_at(JSContext *ctx, JSValueConst this_val,
                            int argc, JSValueConst *argv)
{
    BtaWidget *p = bta_this(ctx, this_val);
    if (!p)
        return JS_EXCEPTION;

    double x, y;
    if (argc < 2)
        return JS_ThrowTypeError(ctx, "PickAt(x, y) needs a point");
    if (JS_ToFloat64(ctx, &x, argv[0]) || JS_ToFloat64(ctx, &y, argv[1]))
        return JS_EXCEPTION;

    /* Insensitive and non-targetable widgets are pickable here on purpose: a
     * disabled Button still has to be selectable in the designer. */
    GtkWidget *root = p->slot ? p->slot : p->gtk;
    GtkWidget *hit  = gtk_widget_pick(root, x, y,
                                      GTK_PICK_NON_TARGETABLE | GTK_PICK_INSENSITIVE);

    for (GtkWidget *c = hit; c; c = gtk_widget_get_parent(c)) {
        BtaWidget *cw = g_object_get_data(G_OBJECT(c), BTA_WIDGET_QUARK);
        if (cw && cw != p)
            return JS_DupValue(ctx, cw->self);
        if (c == root || c == p->gtk)
            break;          /* reached ourselves: the point is on empty space */
    }
    return JS_NULL;
}

static bool widget_is_within(BtaWidget *w, BtaWidget *ancestor)
{
    if (!ancestor)
        return false;
    for (GtkWidget *c = w->gtk; c; c = gtk_widget_get_parent(c))
        if (c == ancestor->gtk)
            return true;
    return false;
}

/*
 * The innermost container that could accept a drop at this point.
 *
 * `ignore` is the widget being dragged, and it matters: it sits under the
 * pointer for the whole gesture, so without excluding it the answer would
 * always be "its own parent". GTK has no ignore-list for picking, so it is
 * made untargetable for the duration of the call.
 */
static JSValue cont_container_at(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv)
{
    BtaWidget *p = bta_this(ctx, this_val);
    if (!p)
        return JS_EXCEPTION;

    double x, y;
    if (argc < 2)
        return JS_ThrowTypeError(ctx, "ContainerAt(x, y, [ignore]) needs a point");
    if (JS_ToFloat64(ctx, &x, argv[0]) || JS_ToFloat64(ctx, &y, argv[1]))
        return JS_EXCEPTION;

    BtaWidget *ignore = argc > 2 ? bta_widget_of(argv[2]) : NULL;
    bool       could  = ignore && gtk_widget_get_can_target(ignore->gtk);
    if (could)
        gtk_widget_set_can_target(ignore->gtk, FALSE);

    GtkWidget *root = p->slot ? p->slot : p->gtk;
    GtkWidget *hit  = gtk_widget_pick(root, x, y, GTK_PICK_INSENSITIVE);

    if (could)
        gtk_widget_set_can_target(ignore->gtk, TRUE);

    for (GtkWidget *c = hit; c; c = gtk_widget_get_parent(c)) {
        BtaWidget *cw = g_object_get_data(G_OBJECT(c), BTA_WIDGET_QUARK);
        if (cw && cw->slot && !widget_is_within(cw, ignore))
            return JS_DupValue(ctx, cw->self);
        if (c == root || c == p->gtk)
            break;
    }
    /* Nothing else claimed it, so it lands here. */
    return JS_DupValue(ctx, p->self);
}

/*
 * Converts a point given in `from`'s coordinates into this container's content
 * coordinates -- the space its children's X/Y live in.  Needed to reparent a
 * control without teleporting it: X/Y are relative to the container, and a
 * Frame's content starts inside its border and label.
 */
static JSValue cont_local_point(JSContext *ctx, JSValueConst this_val,
                                int argc, JSValueConst *argv)
{
    BtaWidget *p = bta_this(ctx, this_val);
    if (!p)
        return JS_EXCEPTION;

    double x, y;
    if (argc < 2)
        return JS_ThrowTypeError(ctx, "LocalPoint(x, y, from) needs a point");
    if (JS_ToFloat64(ctx, &x, argv[0]) || JS_ToFloat64(ctx, &y, argv[1]))
        return JS_EXCEPTION;

    BtaWidget *from = argc > 2 ? bta_widget_of(argv[2]) : NULL;
    if (!from)
        return JS_ThrowTypeError(ctx, "LocalPoint(x, y, from) expects a widget");

    graphene_point_t out;
    if (!gtk_widget_compute_point(from->gtk, p->slot ? p->slot : p->gtk,
                                  &GRAPHENE_POINT_INIT((float)x, (float)y), &out))
        return JS_NULL;

    JSValue arr = JS_NewArray(ctx);
    JS_SetPropertyUint32(ctx, arr, 0, JS_NewInt32(ctx, (int)out.x));
    JS_SetPropertyUint32(ctx, arr, 1, JS_NewInt32(ctx, (int)out.y));
    return arr;
}

/*
 * Reorder(child, index): move a child to that position among its siblings.
 *
 * In a box, order *is* position -- there are no coordinates to move a control
 * by, so this is what dragging one has to do.  A notebook orders its pages the
 * same way, a split has exactly two halves, a flow and a list of rows are
 * sequences, and in an `Overlay` the order is the stack: index 0 is the base
 * layer, the child that fills.
 *
 * In a Fixed the order is the painting order and Raise/Lower already say it, so
 * this refuses: silently doing something else would be worse than saying no.
 *
 * The work is `bta_container_reorder`, beside the attach and detach it mirrors,
 * because `Raise`/`Lower` and the designer's drag ask the same question and an
 * index has to mean the same thing to all three.
 */
static JSValue cont_reorder(JSContext *ctx, JSValueConst this_val,
                            int argc, JSValueConst *argv)
{
    BtaWidget *p = bta_this(ctx, this_val);
    if (!p)
        return JS_EXCEPTION;
    if (!bta_container_order(p->slot))
        return JS_ThrowTypeError(ctx, "this container has no order to give");

    BtaWidget *child = argc > 0 ? bta_widget_of(argv[0]) : NULL;
    if (!child)
        return JS_ThrowTypeError(ctx, "Reorder(child, index) expects a widget");

    int32_t index = 0;
    if (argc < 2 || !bta_to_int(ctx, argv[1], "Reorder", &index))
        return JS_ThrowTypeError(ctx, "Reorder(child, index) expects an index");

    return bta_container_reorder(ctx, p, child, index)
         ? JS_UNDEFINED : JS_EXCEPTION;
}

/*
 * FocusNext / FocusPrevious -- move the focus one place along the tab order.
 *
 * What Tab does, said from code, and the prior art has it: WinForms spells it
 * `SelectNextControl` and Delphi `SelectNext`. It earns its place here without
 * the tests: `TxtName_Activate() { this.TxtDesc.SetFocus(); }` -- Enter walking
 * to the next field -- is in two of this IDE's dialogs, and naming the next
 * control writes the order down a second time, in the one place that will not be
 * updated when the form is redrawn.
 *
 * The answer is whether the focus moved: false is nothing focusable left in that
 * direction, which the caller is entitled to know rather than guess from what it
 * can see.
 *
 * On `Container` and not on `Form`, so the walk can be confined to the panel that
 * holds the fields rather than always crossing the whole window -- a form is a
 * container, so `this.FocusNext()` in a dialog means what it did.
 */
static JSValue cont_focus_step(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv, int magic)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    /* Asked of this container, so it walks in from wherever the focus is now --
     * which is what makes a surface's own `focus` (the tab order) the thing that
     * answers, rather than this deciding anything itself. */
    return JS_NewBool(ctx, gtk_widget_child_focus(w->gtk, magic
                               ? GTK_DIR_TAB_BACKWARD : GTK_DIR_TAB_FORWARD));
}

static const JSCFunctionListEntry container_props[] = {
    /* FocusNext()
     *   whether the focus moved: what Tab does, kept **inside this
     *   container**
     */
    JS_CFUNC_MAGIC_DEF("FocusNext",     0, cont_focus_step, 0),
    /* FocusPrevious()
     *   the same, backwards
     */
    JS_CFUNC_MAGIC_DEF("FocusPrevious", 0, cont_focus_step, 1),
    /* Arrangement -> string
     *   `Fixed` (the default) lays children out by `X`/`Y` and
     *   `Width`/`Height`; `Horizontal` is a row and `Vertical` a column,
     *   where coordinates mean nothing and `Spacing` and `Homogeneous` do.
     *   **Not on every container**; see the table above
     */
    JS_CGETSET_DEF("Arrangement", cont_get_arrangement, cont_set_arrangement),
    /* Placement
     *   how this one places a child, which is the question an editor asks:
     *   `Coordinates` `Order` `Layers` `Pages` `Halves`. Every container
     *   answers, including the ones that refuse `Arrangement`
     */
    JS_CGETSET_DEF("Placement",   cont_get_placement,   NULL),
    /* Spacing -> number
     *   pixels between children, in a row or a column
     */
    JS_CGETSET_DEF("Spacing",     cont_get_spacing,     cont_set_spacing),
    /* Homogeneous -> boolean
     *   every child the same size along the axis — what a row of buttons that
     *   must all match wants
     */
    JS_CGETSET_DEF("Homogeneous", cont_get_homogeneous, cont_set_homogeneous),
    /* Anchored -> boolean
     *   with it off, children stay exactly where they were drawn however big
     *   the container gets — a drawing board rather than a window. Default
     *   `true`
     */
    JS_CGETSET_DEF("Anchored",    cont_get_anchored,    cont_set_anchored),
    /* Designing -> boolean
     *   a drawing of a form rather than a form: the controls inside it, at any
     *   depth, run no `<name>_<event>` on the form they belong to, while a
     *   handler installed with `On` still answers. What a form designer sets
     *   on its canvas, so a drawn `Notebook` named like one of the designer's
     *   own does not run the designer's handler. Default `false`
     */
    JS_CGETSET_DEF("Designing",   cont_get_designing,   cont_set_designing),
    /* Children
     *   its real children, one level deep, in the order they are in
     */
    JS_CGETSET_DEF("Children",    cont_get_children,    NULL),
    /* Reorder(child, index)
     *   moves a child among its siblings. The index counts them *without* the
     *   one being moved. **Every container with an order answers it**: a box,
     *   a `Grid`, a `Flow`, a `RowList`, a `Notebook`, a `Switcher`, a
     *   `Split` (the index names the half) and an `Overlay` (index `0` is the
     *   base layer, the one that fills). A `Fixed` refuses — there the order
     *   is the painting order, which is `Raise`/`Lower`
     */
    JS_CFUNC_DEF("Reorder",     2, cont_reorder),
    /* PickAt(x, y)
     *   the topmost child at that point, or `null`. **At any depth**: what
     *   comes back may be a label inside a panel inside a row
     */
    JS_CFUNC_DEF("PickAt",      2, cont_pick_at),
    /* ContainerAt(x, y, [ignore])
     *   the innermost container that could take a drop there. `ignore`
     *   excludes the widget being dragged, which would otherwise always
     *   answer
     */
    JS_CFUNC_DEF("ContainerAt", 3, cont_container_at),
    /* LocalPoint(x, y, from)
     *   `[x, y]`: a point in another widget's coordinates, expressed in this
     *   container's
     */
    JS_CFUNC_DEF("LocalPoint",  3, cont_local_point),
    /* Add(widget)
     *   puts a widget in. A control already in another container is **moved**
     *   out of it; one that contains this container is refused, as is the
     *   container itself. A `Split` refuses a third
     */
    JS_CFUNC_DEF("Add",   1, container_add),
    /* Clear()
     *   removes **and destroys** every child, and the container can be
     *   refilled afterwards
     */
    JS_CFUNC_DEF("Clear", 0, container_clear),
};

/* ----------------------------------------------------------------- Panel */

/* The outer box is a holder so the inner slot can be swapped by Arrangement. */
/*
 * **One widget: the surface *is* the panel.**
 *
 * It used to be two boxes -- an outer one that stayed put and an inner slot that
 * `Arrangement` replaced -- and the outer one was there for exactly one reason:
 * something had to survive the swap, because `w->gtk` is what the parent lays
 * out. Now the swap is a layout manager (see `bta_fixed.c`), so nothing is
 * replaced and there is nothing to hold.
 *
 * What that cost while it lasted was not academic. A theme class went on the
 * outer box while the children were in the inner one, so every rule written
 * against a direct child missed: `Style = "linked"` on a row of buttons rendered
 * identical, pixel for pixel, to no class at all, because Adwaita's rule is
 * `.linked:not(.vertical) > button` -- and the outer box was vertical besides.
 */
static void build_panel(BtaWidget *w)
{
    w->gtk  = bta_fixed_new();
    w->slot = w->gtk;

    /*
     * Said explicitly, and false is not the same as unset: GTK propagates a
     * child's expand upwards, so a container holding one greedy control would
     * become greedy itself -- a row of buttons taking half the window. An
     * explicit value is what stops the propagation, and `Expand` overrides it
     * from the .form like any other property.
     */
    gtk_widget_set_hexpand(w->gtk, FALSE);
    gtk_widget_set_vexpand(w->gtk, FALSE);
}

/* ------------------------------------------------------------- Component */

/*
 * A component is a form that is not a window: its own .form file, its own class
 * with its own handlers, dropped inside another form as if it were a control.
 *
 * The widget is a Panel's -- coordinates by default, Arrangement to change that
 * -- because a component is laid out like any other form.  What makes it a
 * component is the constructor: a subclass of Component loads <Class>.form into
 * itself, exactly as a Form does.
 */
static void build_component(BtaWidget *w)
{
    /* A Panel's widget, for the reason above: one surface, and `Arrangement`
     * swaps its layout manager. */
    w->gtk  = bta_fixed_new();
    w->slot = w->gtk;

    gtk_widget_set_hexpand(w->gtk, FALSE);
    gtk_widget_set_vexpand(w->gtk, FALSE);
}

/* ----------------------------------------------------------------- Label */

static void build_label(BtaWidget *w)
{
    w->gtk = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(w->gtk), 0.0f);   /* left, like VB */
    gtk_label_set_yalign(GTK_LABEL(w->gtk), 0.5f);
}

static JSValue label_get_text(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    /* What was written, and not what Pango drew: with `Markup` on those differ
     * by the tags, and a label that lost them the first time its form was saved
     * would be a label that changed by being saved. */
    GtkLabel *label = GTK_LABEL(w->gtk);
    return JS_NewString(ctx, gtk_label_get_use_markup(label)
                                 ? gtk_label_get_label(label)
                                 : gtk_label_get_text(label));
}

static JSValue label_set_text(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *s = JS_ToCString(ctx, val);
    if (!s)
        return JS_EXCEPTION;

    /* One call or the other, and the flag decides which: `set_text` escapes
     * what it is given and `set_markup` parses it, so a label whose Markup was
     * turned on after its Text has to be told again -- which is what
     * `label_set_markup` below does. */
    if (gtk_label_get_use_markup(GTK_LABEL(w->gtk)))
        gtk_label_set_markup(GTK_LABEL(w->gtk), s);
    else
        gtk_label_set_text(GTK_LABEL(w->gtk), s);

    JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}

/*
 * Whether `Text` is Pango markup -- `<b>`, `<i>`, `<span foreground=...>`.
 *
 * The alternative was a second property holding the marked-up string, and two
 * places for one sentence is how they end up disagreeing: `Text` stays the one
 * thing a label says, and this says how to read it. It is also what keeps
 * translation working -- the catalogue collects `Text`, markup and all, which is
 * what every gettext project has always done with it.
 *
 * `Text` reads back **what was written**, tags included, and not what Pango drew:
 * a round trip through a `.form` that lost the tags would be a label that
 * changed the first time it was saved.
 */
static JSValue label_get_markup(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewBool(ctx, gtk_label_get_use_markup(GTK_LABEL(w->gtk)));
}

static JSValue label_set_markup(JSContext *ctx, JSValueConst this_val,
                                JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int b = JS_ToBool(ctx, val);
    if (b < 0)
        return JS_EXCEPTION;

    GtkLabel *label = GTK_LABEL(w->gtk);
    if (b == gtk_label_get_use_markup(label))
        return JS_UNDEFINED;

    /* What it is holding, said again the other way: the string it was given is
     * `get_label`, which is the source and not the drawn text. */
    char *had = g_strdup(gtk_label_get_label(label));

    gtk_label_set_use_markup(label, b);
    if (b) gtk_label_set_markup(label, had ? had : "");
    else   gtk_label_set_text(label, had ? had : "");

    g_free(had);
    return JS_UNDEFINED;
}

/*
 * How many lines it may take before it stops -- 0 for as many as it needs.
 *
 * Only means anything with `Wrap` on, since a label that does not wrap has one
 * line by construction, and it is at its most useful with `Ellipsize` too: three
 * lines and an ellipsis is what a description in a list looks like when the text
 * is somebody else's and could be a paragraph.
 */
static JSValue label_get_lines(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int n = gtk_label_get_lines(GTK_LABEL(w->gtk));
    return JS_NewInt32(ctx, n < 0 ? 0 : n);
}

static JSValue label_set_lines(JSContext *ctx, JSValueConst this_val,
                               JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int32_t n;
    if (!bta_to_int(ctx, val, "Lines", &n))
        return JS_EXCEPTION;
    if (n < 0)
        return JS_ThrowRangeError(ctx, "Lines: %d is not a number of lines", n);

    gtk_label_set_lines(GTK_LABEL(w->gtk), n == 0 ? -1 : n);
    return JS_UNDEFINED;
}

/*
 * Whether the words can be picked up.
 *
 * The case is always the same one: something the program is *telling* you -- a
 * path, an error, a version -- that you then need somewhere else. A label one
 * cannot copy from turns that into retyping.
 */
static JSValue label_get_selectable(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewBool(ctx, gtk_label_get_selectable(GTK_LABEL(w->gtk)));
}

static JSValue label_set_selectable(JSContext *ctx, JSValueConst this_val,
                                    JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int b = JS_ToBool(ctx, val);
    if (b < 0)
        return JS_EXCEPTION;

    gtk_label_set_selectable(GTK_LABEL(w->gtk), b);
    return JS_UNDEFINED;
}

static JSValue label_get_align(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    float x = gtk_label_get_xalign(GTK_LABEL(w->gtk));
    return JS_NewString(ctx, x < 0.25f ? "Left" : (x > 0.75f ? "Right" : "Center"));
}

static JSValue label_set_align(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *s = JS_ToCString(ctx, val);
    if (!s)
        return JS_EXCEPTION;

    /* Anything but the three is refused, as `HAlign` and `TextBox.Alignment`
     * refuse theirs: it used to become `Left` without a word, so a `.form`
     * that wrote `HAlign`'s `"End"` here loaded, and the label was not what
     * it said (`bintana-md`). Case is taken, as `HAlign` takes it. */
    float x;
    if      (!g_ascii_strcasecmp(s, "Left"))   x = 0.0f;
    else if (!g_ascii_strcasecmp(s, "Center")) x = 0.5f;
    else if (!g_ascii_strcasecmp(s, "Right"))  x = 1.0f;
    else {
        JSValue e = JS_ThrowRangeError(ctx,
            "Alignment must be Left, Center or Right, not '%s'", s);
        JS_FreeCString(ctx, s);
        return e;
    }
    gtk_label_set_xalign(GTK_LABEL(w->gtk), x);
    /* `xalign` places the block; the lines of a wrapped text are justified by
     * `justify`, which defaults to left -- so a centred paragraph came out as a
     * centred box of left-aligned lines. */
    gtk_label_set_justify(GTK_LABEL(w->gtk), x == 0.5f ? GTK_JUSTIFY_CENTER
                                           : x == 1.0f ? GTK_JUSTIFY_RIGHT
                                                       : GTK_JUSTIFY_LEFT);

    JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}

/*
 * What stops a long line from stretching whatever holds it, and it is the same
 * measure for both answers to it: a label that neither wraps nor ellipsizes asks
 * for the natural width of its whole text, so capping max-width-chars is what
 * collapses that request.  GTK then clamps it back up to the requested Width and
 * the text is laid out inside exactly the box that was asked for.
 */
static void label_fit(GtkLabel *label)
{
    gboolean bounded = gtk_label_get_wrap(label) ||
                       gtk_label_get_ellipsize(label) != PANGO_ELLIPSIZE_NONE;

    gtk_label_set_max_width_chars(label, bounded ? 1 : -1);
}

/*
 * Wrap: a paragraph instead of one long line.
 */
static JSValue label_get_wrap(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewBool(ctx, gtk_label_get_wrap(GTK_LABEL(w->gtk)));
}

static JSValue label_set_wrap(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int on = JS_ToBool(ctx, val);
    if (on < 0)
        return JS_EXCEPTION;

    GtkLabel *label = GTK_LABEL(w->gtk);

    gtk_label_set_wrap(label, on);
    gtk_label_set_wrap_mode(label, PANGO_WRAP_WORD_CHAR);

    /* The other answer to the same question, and a label cannot give both: text
     * that wraps has no end to put the ellipsis at. */
    if (on)
        gtk_label_set_ellipsize(label, PANGO_ELLIPSIZE_NONE);
    label_fit(label);

    /* Wrapped text reads from the top of its box, not from the middle of it. */
    gtk_label_set_yalign(label, on ? 0.0f : 0.5f);
    return JS_UNDEFINED;
}

/*
 * Ellipsize: one line still, and what does not fit ends in a "...".
 *
 * `Wrap` gives the text more lines; this keeps the one and gives up the tail of
 * it, which is what a caption on a fixed strip wants -- a window title over a
 * form, a path in a status bar.  Both cap the natural width, so either stops a
 * long string from stretching its container; the difference is only what happens
 * to the text that does not fit.
 */
static JSValue label_get_ellipsize(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewBool(ctx,
                      gtk_label_get_ellipsize(GTK_LABEL(w->gtk)) != PANGO_ELLIPSIZE_NONE);
}

static JSValue label_set_ellipsize(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int on = JS_ToBool(ctx, val);
    if (on < 0)
        return JS_EXCEPTION;

    GtkLabel *label = GTK_LABEL(w->gtk);

    gtk_label_set_ellipsize(label, on ? PANGO_ELLIPSIZE_END : PANGO_ELLIPSIZE_NONE);
    if (on) {
        gtk_label_set_wrap(label, FALSE);
        gtk_label_set_yalign(label, 0.5f);
    }
    label_fit(label);
    return JS_UNDEFINED;
}

/* -------------------------------------------------------------- Label.For
 *
 * A caption's relation to the field it captions: *labelled by*, which is what
 * a screen reader reads out when the focus arrives on the field.  Beside it the
 * two look like a pair; to Orca the field is a box with no name, because GTK
 * cannot know which label belongs to which entry.
 *
 * `For` takes **the control's name** -- what a `.form` can write -- or the
 * control itself, and reads back the name.  A name is resolved against the form
 * that owns the label, and a `.form` applies its properties before the sibling
 * exists, so a name that is not there yet is kept and settled by
 * `bta_labels_resolve` when the form has been built.  A name nothing ever answers
 * stays unsettled, silently: the same trade a handler named for a control that
 * is not there makes, and what the IDE's check for names is for.
 *
 * Mnemonics are not part of this: they are refused on purpose (the marker lives
 * in translated prose and a collision is silent), and Orca does not need one.
 */
#define LABEL_FOR_KEY "bta-label-for"

typedef struct {
    char      *name;       /* as declared, "" for none */
    GtkWidget *target;     /* the control it is bound to, or NULL; weak */
    gboolean   pending;    /* a name not yet found */
} LabelFor;

static void label_for_free(gpointer data)
{
    LabelFor *lf = data;

    if (lf->target)
        g_object_remove_weak_pointer(G_OBJECT(lf->target), (gpointer *)&lf->target);
    g_free(lf->name);
    g_free(lf);
}

static void relate_cb(GtkWidget *t, gpointer label)
{
    /* A reference list in the variable arguments is **the accessibles one after
     * another and a NULL**, not a GList: a GList is taken for one object and
     * answers *does not implement GtkAccessible*. */
    gtk_accessible_update_relation(GTK_ACCESSIBLE(t), GTK_ACCESSIBLE_RELATION_LABELLED_BY,
                                   GTK_ACCESSIBLE(label), NULL, -1);
}

static void unrelate_cb(GtkWidget *t, gpointer unused)
{
    gtk_accessible_reset_relation(GTK_ACCESSIBLE(t), GTK_ACCESSIBLE_RELATION_LABELLED_BY);
}

static LabelFor *label_for_of(GtkWidget *label)
{
    LabelFor *lf = g_object_get_data(G_OBJECT(label), LABEL_FOR_KEY);

    if (!lf) {
        lf       = g_new0(LabelFor, 1);
        lf->name = g_strdup("");
        g_object_set_data_full(G_OBJECT(label), LABEL_FOR_KEY, lf, label_for_free);
    }
    return lf;
}

/* Binds the caption to a control, letting go of the one it had. */
static void label_for_bind(GtkWidget *label, GtkWidget *target, const char *name)
{
    LabelFor *lf = label_for_of(label);

    if (lf->target) {
        bta_a11y_walk(lf->target, 0, unrelate_cb, NULL);
        g_object_remove_weak_pointer(G_OBJECT(lf->target), (gpointer *)&lf->target);
        lf->target = NULL;
    }
    g_free(lf->name);
    lf->name    = g_strdup(name ? name : "");
    lf->pending = false;

    if (target) {
        lf->target = target;
        g_object_add_weak_pointer(G_OBJECT(target), (gpointer *)&lf->target);
        bta_a11y_walk(target, 0, relate_cb, label);
    }
}

static JSValue label_get_for(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    LabelFor *lf = g_object_get_data(G_OBJECT(w->gtk), LABEL_FOR_KEY);

    return JS_NewString(ctx, lf ? lf->name : "");
}

static JSValue label_set_for(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    if (JS_IsUndefined(val) || JS_IsNull(val)) {
        label_for_bind(w->gtk, NULL, "");
        return JS_UNDEFINED;
    }

    if (JS_IsObject(val)) {
        BtaWidget *t = bta_widget_of(val);

        if (!t)
            return JS_ThrowTypeError(ctx, "For: that is not a control");
        label_for_bind(w->gtk, t->gtk, t->name);
        return JS_UNDEFINED;
    }

    const char *name = JS_ToCString(ctx, val);
    if (!name)
        return JS_EXCEPTION;

    if (!*name) {
        label_for_bind(w->gtk, NULL, "");
        JS_FreeCString(ctx, name);
        return JS_UNDEFINED;
    }

    /* A name: the control is the form's property of that name, if the form has
     * built it yet. */
    BtaWidget *t = NULL;
    if (JS_IsObject(w->form)) {
        JSValue c = JS_GetPropertyStr(ctx, w->form, name);

        /* A form accessor of that name can throw: that is the answer, given
         * before anything here has been changed -- not an exception left
         * pending for whoever calls into JavaScript next. */
        if (JS_IsException(c)) {
            JS_FreeCString(ctx, name);
            return JS_EXCEPTION;
        }
        if (JS_IsObject(c))
            t = bta_widget_of(c);
        JS_FreeValue(ctx, c);
    }
    label_for_bind(w->gtk, t ? t->gtk : NULL, name);
    label_for_of(w->gtk)->pending = (t == NULL);
    JS_FreeCString(ctx, name);
    return JS_UNDEFINED;
}

/* The unsettled names of one form's tree, settled: called when the loader has
 * built every control, which is the first moment a name can be answered. */
static void labels_resolve_in(JSContext *ctx, JSValueConst form_obj, GtkWidget *wd)
{
    LabelFor *lf = g_object_get_data(G_OBJECT(wd), LABEL_FOR_KEY);

    if (lf && lf->pending && *lf->name) {
        JSValue    c = JS_GetPropertyStr(ctx, form_obj, lf->name);
        BtaWidget *t = JS_IsObject(c) ? bta_widget_of(c) : NULL;

        /* A getter of that name that throws names no control: consumed here,
         * since the loader goes on and the next call into JavaScript would
         * otherwise find it pending.  The name stays unsettled, like any name
         * nothing answers. */
        if (JS_IsException(c))
            JS_FreeValue(ctx, JS_GetException(ctx));

        if (t) {
            char *name = g_strdup(lf->name);

            label_for_bind(wd, t->gtk, name);
            g_free(name);
        }
        JS_FreeValue(ctx, c);
    }
    for (GtkWidget *c = gtk_widget_get_first_child(wd); c; c = gtk_widget_get_next_sibling(c))
        labels_resolve_in(ctx, form_obj, c);
}

void bta_labels_resolve(JSContext *ctx, JSValueConst form_obj, BtaWidget *form)
{
    labels_resolve_in(ctx, form_obj, form->gtk);
}

static const JSCFunctionListEntry label_props[] = {
    /* Text -> string
     *   what it says. **Translated**: a label declared in a `.form` goes
     *   through the catalogue, and what is filled in from code does not
     */
    JS_CGETSET_DEF("Text",      label_get_text,  label_set_text),
    /* Alignment -> string
     *   `Left` `Center` `Right` — where the text sits **within the label**,
     *   which is only visible once the label is wider than its words. Default
     *   `"Left"`; another word is refused (`HAlign` places the label itself)
     */
    JS_CGETSET_DEF("Alignment", label_get_align, label_set_align),
    /* Wrap -> boolean
     *   wrap long text over as many lines as it takes. The label then wants a
     *   width to wrap *at* — in a box, that is what `HExpand` gives it
     */
    JS_CGETSET_DEF("Wrap",      label_get_wrap,  label_set_wrap),
    /* Ellipsize -> boolean
     *   keep one line and end it with `…` when it does not fit. What a file
     *   name in a row wants: it gives up its tail rather than the row's shape
     */
    JS_CGETSET_DEF("Ellipsize", label_get_ellipsize, label_set_ellipsize),
    /* Lines -> number
     *   at most this many lines while wrapping; `0` is no limit. Beyond it
     *   the text is cut
     */
    JS_CGETSET_DEF("Lines",      label_get_lines,      label_set_lines),
    /* Markup -> boolean
     *   read `Text` as **Pango markup** — `<b>`, `<i>`, `<tt>`, `<s>`, `<span
     *   foreground="…">` — instead of as plain words
     */
    JS_CGETSET_DEF("Markup",     label_get_markup,     label_set_markup),
    /* Selectable -> boolean
     *   the user may select the text with the pointer and copy it
     */
    JS_CGETSET_DEF("Selectable", label_get_selectable, label_set_selectable),
    /* For -> string
     *   the control this is the caption of, **by name** in a `.form` or as the
     *   control itself in code -- reads back the name. A screen reader says it
     *   when the focus arrives on that control, which GTK cannot know from two
     *   widgets standing side by side. A name is resolved against the form, once
     *   it is built; one nothing answers stays unsettled and says nothing.
     *   `""` is none
     */
    JS_CGETSET_DEF("For", label_get_for, label_set_for),
};

/* ---------------------------------------------------------------- Button */

static void on_button_clicked(GtkButton *b, gpointer user_data)
{
    bta_emit((BtaWidget *)user_data, "Click", 0, NULL);
}

static void build_button(BtaWidget *w)
{
    w->gtk = gtk_button_new_with_label("");
    g_signal_connect(w->gtk, "clicked", G_CALLBACK(on_button_clicked), w);
}

/*
 * A GtkButton shows either a label or one custom child, never both, so "icon
 * beside text" means building that row ourselves.  Both values are kept on the
 * widget and the child is rebuilt whenever either changes -- otherwise setting
 * Text after Icon would silently throw the icon away.
 */
#define BTN_TEXT_KEY "bta-button-text"
#define BTN_ICON_KEY "bta-button-icon"
#define BTN_ELLIPSIZE_KEY "bta-button-ellipsize"

static const char *button_stored(BtaWidget *w, const char *key)
{
    const char *s = g_object_get_data(G_OBJECT(w->gtk), key);
    return s ? s : "";
}

/* Read back what was set, not gtk_button_get_label(): with an icon the button
 * carries a custom child and GTK reports no label at all. */
static JSValue button_get_text(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewString(ctx, button_stored(w, BTN_TEXT_KEY));
}

/*
 * An icon name the theme does not have would render as a broken-image glyph;
 * dropping it leaves the button readable on a system without that icon.
 *
 * Also asked from JS as Application.HasIcon(): whoever *picks* the name is the
 * only one who can choose a fallback, and silently dropping it is what makes
 * an icon-only button come out empty.  `widget` may be NULL for the default
 * display.
 */
/* Does the icon put any ink on a 16x16 square?  Drawing it is the only honest
 * answer: an icon theme in the wild ships SVGs that render to nothing (art
 * placed far outside the frame by a translate, with no viewBox to bring it
 * back), and those are indistinguishable from a good one until rendered. */
static bool icon_has_ink(GtkIconPaintable *icon)
{
    GtkSnapshot *snapshot = gtk_snapshot_new();
    gdk_paintable_snapshot(GDK_PAINTABLE(icon), snapshot, 16, 16);

    GskRenderNode *node = gtk_snapshot_free_to_node(snapshot);
    if (!node)
        return false;

    cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 16, 16);
    cairo_t         *cr      = cairo_create(surface);

    gsk_render_node_draw(node, cr);
    cairo_destroy(cr);
    cairo_surface_flush(surface);

    const uint32_t *pixels = (const uint32_t *)cairo_image_surface_get_data(surface);
    int             stride = cairo_image_surface_get_stride(surface) / 4;
    bool            ink    = false;

    for (int y = 0; y < 16 && !ink; y++)
        for (int x = 0; x < 16; x++)
            if (pixels[y * stride + x] >> 24) {     /* any alpha at all */
                ink = true;
                break;
            }

    cairo_surface_destroy(surface);
    gsk_render_node_unref(node);
    return ink;
}

/*
 * An icon resolved here rather than by name, which is the whole of the
 * difference: `gtk_image_set_from_icon_name` looks the icon up with
 * `GTK_ICON_LOOKUP_PRELOAD` and GTK rasterises it on a thread pool, and an SVG
 * containing text is laid out there with pango -- which builds its per-font
 * caches lazily and unlocked, so two such icons rasterised at once race and one
 * thread finds the other's half-built cache.  A SIGSEGV in
 * `_pango_cairo_font_private_get_scaled_font`, under a stack that is entirely
 * GTK's, on GTK 4.22.4 with pango 1.57.1; forty lines of plain GTK reproduce it,
 * and `elementary-xfce` ships two window buttons that trip it -- their SVGs
 * carry an editor's leftover empty `<text>` nodes, drawing nothing at all.
 *
 * Looked up without that flag, the SVG is rasterised where it is drawn, on this
 * thread, and there is nothing to race with.  Nothing else changes: it is the
 * desktop's own icon, symbolic recolouring and all.
 *
 * What a paintable does not do is follow the theme and the scale by itself, the
 * way a name does -- so `bta_image_set_icon` asks again when either moves.
 */
GtkIconPaintable *bta_icon_paintable(GtkWidget *widget, const char *name, int size)
{
    if (!name || !*name)
        return NULL;

    GdkDisplay *display = widget ? gtk_widget_get_display(widget)
                                 : gdk_display_get_default();
    GtkIconTheme *theme = display ? gtk_icon_theme_get_for_display(display) : NULL;
    if (!theme)
        return NULL;

    int scale = widget ? gtk_widget_get_scale_factor(widget) : 1;
    GtkTextDirection dir = widget ? gtk_widget_get_direction(widget)
                                  : GTK_TEXT_DIR_LTR;

    return gtk_icon_theme_lookup_icon(theme, name, NULL, size > 0 ? size : 16,
                                      scale > 0 ? scale : 1, dir, 0);
}

#define IMG_NAME_KEY "bta-icon-name"

static void image_apply_icon(GtkWidget *image)
{
    const char *name = g_object_get_data(G_OBJECT(image), IMG_NAME_KEY);

    if (!name || !*name) {
        gtk_image_clear(GTK_IMAGE(image));
        return;
    }

    GtkIconPaintable *icon =
        bta_icon_paintable(image, name, gtk_image_get_pixel_size(GTK_IMAGE(image)));

    gtk_image_set_from_paintable(GTK_IMAGE(image), GDK_PAINTABLE(icon));
    g_clear_object(&icon);
}

static void image_icon_again(GObject *from, GParamSpec *pspec, gpointer image)
{
    image_apply_icon(image);
}

/* A `GtkImage` that was already resolved left-to-right has to ask again when
 * the direction changes: the theme's mirrored variant is a different file. */
static void image_direction_changed(GtkWidget *image, GtkTextDirection previous,
                                    gpointer user_data)
{
    image_apply_icon(image);
}

/*
 * Show a named icon on a GtkImage.  Every icon the runtime draws goes through
 * here, so no application can put one on GTK's icon thread by accident.
 *
 * A paintable is resolved once, at one size and one scale, where a name is
 * re-resolved by GTK whenever either changes -- so the name is kept on the
 * widget and asked for again when the scale factor moves (a window dragged to
 * another monitor) or the desktop changes its icon theme.  Without that, this
 * would trade a crash for icons that quietly go blurry.
 */
void bta_image_set_icon(GtkWidget *image, const char *name)
{
    g_object_set_data_full(G_OBJECT(image), IMG_NAME_KEY,
                           g_strdup(name ? name : ""), g_free);

    if (!g_object_get_data(G_OBJECT(image), "bta-icon-watched")) {
        GdkDisplay   *display = gtk_widget_get_display(image);
        GtkIconTheme *theme   = display ? gtk_icon_theme_get_for_display(display)
                                        : NULL;

        g_object_set_data(G_OBJECT(image), "bta-icon-watched", GINT_TO_POINTER(1));
        g_signal_connect(image, "notify::scale-factor",
                         G_CALLBACK(image_icon_again), image);
        g_signal_connect(image, "direction-changed",
                         G_CALLBACK(image_direction_changed), image);
        if (theme)
            g_signal_connect_object(theme, "changed",
                                    G_CALLBACK(image_apply_icon), image,
                                    G_CONNECT_SWAPPED);
    }

    image_apply_icon(image);
}

bool bta_icon_available(GtkWidget *widget, const char *name)
{
    if (!name || !*name)
        return false;

    GdkDisplay *display = widget ? gtk_widget_get_display(widget)
                                 : gdk_display_get_default();
    GtkIconTheme *theme = display ? gtk_icon_theme_get_for_display(display) : NULL;
    if (!theme)
        return false;

    GtkIconPaintable *icon = gtk_icon_theme_lookup_icon(theme, name, NULL, 16, 1,
                                                        widget ? gtk_widget_get_direction(widget)
                                                               : GTK_TEXT_DIR_LTR,
                                                        0);
    if (!icon)
        return false;

    /* Lookup never fails: a name the theme's index claims but does not ship
     * comes back as the theme's own image-missing. */
    GFile *file = gtk_icon_paintable_get_file(icon);
    char  *base = file ? g_file_get_basename(file) : NULL;
    bool   real = base && !g_str_has_prefix(base, "image-missing")
                       && icon_has_ink(icon);

    g_free(base);
    g_object_unref(icon);
    return real;
}

static void button_rebuild(BtaWidget *w)
{
    const char *text = button_stored(w, BTN_TEXT_KEY);
    const char *icon = button_stored(w, BTN_ICON_KEY);
    bool        show = bta_icon_available(w->gtk, icon);

    if (show && *text) {
        GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        GtkWidget *img = gtk_image_new();

        bta_image_set_icon(img, icon);
        gtk_widget_set_halign(box, GTK_ALIGN_CENTER);
        gtk_box_append(GTK_BOX(box), img);
        gtk_box_append(GTK_BOX(box), gtk_label_new(text));
        gtk_button_set_child(GTK_BUTTON(w->gtk), box);
    } else if (show) {
        /* What gtk_button_set_icon_name does, minus the icon name: the same
         * child and the same class, with the icon taken by the safe route. */
        GtkWidget *img = gtk_image_new();

        bta_image_set_icon(img, icon);
        gtk_button_set_child(GTK_BUTTON(w->gtk), img);
        gtk_widget_add_css_class(w->gtk, "image-button");
    } else {
        gtk_button_set_label(GTK_BUTTON(w->gtk), text);
    }

    /* Ellipsize reaches the caption wherever the face put it: the button's own
     * label, or the one beside the icon. A rebuilt face is a new label, so it
     * is applied on every rebuild and not once. */
    {
        bool       on    = g_object_get_data(G_OBJECT(w->gtk), BTN_ELLIPSIZE_KEY) != NULL;
        GtkWidget *child = gtk_button_get_child(GTK_BUTTON(w->gtk));
        GtkWidget *label = GTK_IS_LABEL(child) ? child : NULL;

        if (!label && GTK_IS_BOX(child))
            for (GtkWidget *c = gtk_widget_get_first_child(child); c;
                 c = gtk_widget_get_next_sibling(c))
                if (GTK_IS_LABEL(c)) label = c;
        /* Both ways: `gtk_button_set_label` keeps the label it already has. */
        if (label) {
            gtk_label_set_ellipsize(GTK_LABEL(label),
                                    on ? PANGO_ELLIPSIZE_END : PANGO_ELLIPSIZE_NONE);
            gtk_label_set_max_width_chars(GTK_LABEL(label), on ? 1 : -1);
        }
    }

    /* The face decides whether the tooltip is what it is called by. */
    bta_a11y_refresh(w);
}

/*
 * Ellipsize: the caption stays one line and gives up its tail.
 *
 * A button's natural width is its words, and where controls are placed by
 * position nothing else caps it: examples/camera's link to the last file,
 * "Photo 2026-11-29 08.56.46.png", made the window eleven pixels wider than
 * the form. `Label` has had this; a button had to have its text cut in code.
 */
static JSValue button_get_ellipsize(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewBool(ctx, g_object_get_data(G_OBJECT(w->gtk), BTN_ELLIPSIZE_KEY) != NULL);
}

static JSValue button_set_ellipsize(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int on = JS_ToBool(ctx, val);
    if (on < 0)
        return JS_EXCEPTION;

    g_object_set_data(G_OBJECT(w->gtk), BTN_ELLIPSIZE_KEY, on ? GINT_TO_POINTER(1) : NULL);
    button_rebuild(w);
    return JS_UNDEFINED;
}

static JSValue button_store(JSContext *ctx, JSValueConst this_val,
                            JSValueConst val, const char *key)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *s = JS_ToCString(ctx, val);
    if (!s)
        return JS_EXCEPTION;

    g_object_set_data_full(G_OBJECT(w->gtk), key, g_strdup(s), g_free);
    JS_FreeCString(ctx, s);

    button_rebuild(w);
    return JS_UNDEFINED;
}

static JSValue button_set_text(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    return button_store(ctx, this_val, val, BTN_TEXT_KEY);
}

static JSValue button_get_icon(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewString(ctx, button_stored(w, BTN_ICON_KEY));
}

static JSValue button_set_icon(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    return button_store(ctx, this_val, val, BTN_ICON_KEY);
}

/* Presses the button from code: same signal, same handler, same as a user
 * click.  Needed for default buttons and keyboard shortcuts, and it is what
 * lets a UI be driven by a test. */
static JSValue button_click(JSContext *ctx, JSValueConst this_val,
                            int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    if (gtk_widget_get_sensitive(w->gtk))
        g_signal_emit_by_name(w->gtk, "clicked");
    return JS_UNDEFINED;
}

/*
 * Default / Cancel -- what Enter and Escape do on the form this button is on.
 *
 * On the button and not on the form, which is where VB6, Delphi and Gambas put
 * it and where WinForms moved it away from. Both spellings work; this one is
 * the only one that works *here*. A `Form.DefaultButton = "BtnOk"` naming a
 * control cannot be applied from a `.form` at all: `bta_form_build` applies the
 * form's own properties before `build_children`, so the name would point at
 * nothing yet and would have to be stored and resolved later -- a hole where a
 * typo does nothing in silence, and a reference the IDE's rename would have to
 * chase through a `.form` for the first time.
 *
 * Setting one tells GTK nothing; see the note on `is_default` in bta.h for why
 * that matters, and `form_show` for where it lands.
 */
enum { BTN_DEFAULT, BTN_CANCEL };

static JSValue button_get_flag(JSContext *ctx, JSValueConst this_val, int magic)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewBool(ctx, magic == BTN_DEFAULT ? w->is_default : w->is_cancel);
}

static JSValue button_set_flag(JSContext *ctx, JSValueConst this_val,
                               JSValueConst val, int magic)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int b = JS_ToBool(ctx, val);
    if (b < 0)
        return JS_EXCEPTION;

    if (magic == BTN_DEFAULT) w->is_default = b;
    else                      w->is_cancel  = b;

    /*
     * And that is all it does. **The tempting version -- push it to the window
     * now, so a form already on screen follows -- cannot be written safely.**
     * Making an assignment win over an earlier declaration means clearing the
     * flag on its siblings, and the siblings a button can reach are its *form's*
     * -- which in the designer is `MainForm`, whose controls are the IDE's own.
     * A drawing would be clearing the IDE's declarations and handing the IDE's
     * Enter key to a button on a canvas, and no test of a drawn form would ever
     * notice.
     *
     * So the window learns at Show, where a drawing never goes. `Cancel` needs
     * nothing either way: Escape walks for it at the moment it is pressed.
     */
    return JS_UNDEFINED;
}

/* Icon is a property, not a SetIcon() method: only properties are discovered
 * by the serialiser and the designer's grid, so a method would be invisible to
 * both -- and the .form files already write it as one. */
static const JSCFunctionListEntry button_props[] = {
    /* Text -> string
     *   the caption. **Translated** — a button declared in a `.form` goes
     *   through the catalogue
     */
    JS_CGETSET_DEF("Text", button_get_text, button_set_text),
    /* Icon -> string
     *   an icon name from the theme. With `Text` it builds the box itself —
     *   icon, then caption; alone it gets the icon-button treatment, which is
     *   the square toolbar shape. **A name the theme cannot draw is dropped
     *   in silence**, so a button that came out bare is usually a misspelt
     *   icon
     */
    JS_CGETSET_DEF("Icon", button_get_icon, button_set_icon),
    /* Ellipsize -> boolean
     *   one line, and a caption longer than the button ends in "…" instead
     *   of widening it -- give the button a `Width`, since its words are
     *   what it is otherwise as wide as
     */
    JS_CGETSET_DEF("Ellipsize", button_get_ellipsize, button_set_ellipsize),
    /* Default -> boolean
     *   Enter on this form presses it. The keyboard only — `Style:
     *   "suggested-action"` is the looks
     */
    JS_CGETSET_MAGIC_DEF("Default", button_get_flag, button_set_flag, BTN_DEFAULT),
    /* Cancel -> boolean
     *   Escape on this form presses it. **Without one, Escape does nothing at
     *   all**: a dialog that cannot be dismissed with Escape is a dialog
     *   somebody will complain about
     */
    JS_CGETSET_MAGIC_DEF("Cancel",  button_get_flag, button_set_flag, BTN_CANCEL),
    /* Click()
     *   presses it from code: the handler runs exactly as if the user had,
     *   once per call
     */
    JS_CFUNC_DEF("Click", 0, button_click),
};

/* --------------------------------------------------------------- TextBox */

/*
 * A mask says the shape of what may be typed: `0` a digit, `A` a letter, `?`
 * any character, `*` a letter or digit, and every other character a literal.
 * A literal is put in for the person; a character that does not fit the next
 * slot is refused (dropped while typing, a `TypeError` when `Text` is assigned
 * from code).  `11.111.111-1` is a tax id, `+00 000 00 00 00` a phone.
 */
static bool mask_is_token(gunichar c)
{
    return c == '0' || c == 'A' || c == '?' || c == '*';
}

static bool mask_accepts(gunichar token, gunichar c)
{
    switch (token) {
    case '0': return g_unichar_isdigit(c);
    case 'A': return g_unichar_isalpha(c);
    case '*': return g_unichar_isalnum(c);
    case '?': return TRUE;
    default:  return FALSE;
    }
}

/*
 * `input` fitted into `mask`.  `strict` refuses the first character that does
 * not fit and leaves `*bad`; otherwise it drops it and tries the next one,
 * which is what a keystroke is -- the field refuses the key by not keeping it.
 * The answer stops at the last character the input filled, so a half-typed
 * mask is `12.3` and not `12.3__.___-_`.
 */
static char *mask_format(const char *mask, const char *input, bool strict,
                         bool *bad, int *filled)
{
    GString    *out  = g_string_new(NULL);
    const char *m    = mask;
    const char *p    = input;
    int         used = 0;

    *bad = false;

    while (*m) {
        gunichar mc = g_utf8_get_char(m);

        if (mask_is_token(mc)) {
            if (!*p)
                break;

            gunichar c = g_utf8_get_char(p);
            if (!mask_accepts(mc, c)) {
                if (strict) {
                    *bad = true;
                    break;
                }
                p = g_utf8_next_char(p);
                continue;
            }
            g_string_append_unichar(out, c);
            used++;
            p = g_utf8_next_char(p);
        } else {
            if (!*p)
                break;
            if (g_utf8_get_char(p) == mc)
                p = g_utf8_next_char(p);
            g_string_append_unichar(out, mc);
        }
        m = g_utf8_next_char(m);
    }

    if (strict && *p)
        *bad = true;
    if (filled)
        *filled = used;

    return g_string_free(out, FALSE);
}

/* The mask on this entry, or NULL. */
static const char *textbox_mask(GtkWidget *entry)
{
    return g_object_get_data(G_OBJECT(entry), "bta-mask");
}

static void on_entry_changed(GtkEditable *e, gpointer user_data);

/*
 * The shape a typed text takes.  A field without a mask is left alone; a field
 * with one is rewritten only when the formatted answer differs, and the
 * `changed` signal is blocked across that write so one keystroke is one
 * `Change`.
 */
static void textbox_mask_format(BtaWidget *w)
{
    const char *mask = textbox_mask(w->gtk);
    if (!mask || !*mask)
        return;

    const char *text = gtk_editable_get_text(GTK_EDITABLE(w->gtk));
    bool        bad  = false;
    char       *out  = mask_format(mask, text, false, &bad, NULL);

    if (g_strcmp0(out, text) != 0) {
        g_signal_handlers_block_by_func(w->gtk, G_CALLBACK(on_entry_changed), w);
        gtk_editable_set_text(GTK_EDITABLE(w->gtk), out);
        gtk_editable_set_position(GTK_EDITABLE(w->gtk), -1);
        g_signal_handlers_unblock_by_func(w->gtk, G_CALLBACK(on_entry_changed), w);
    }
    g_free(out);
}

static void on_entry_changed(GtkEditable *e, gpointer user_data)
{
    BtaWidget *w = user_data;

    /* A mask formats before the event: a `Change` handler sees the shape the
     * field promised, not the characters half-way through it. */
    textbox_mask_format(w);

    bta_emit(w, "Change", 0, NULL);
}

/*
 * A text assigned: one `Change`, with the new text in it, and none when it is
 * the text already there.  GTK replaces by deleting and inserting and reports
 * both, so a handler ran first with the field empty; and it reports the same
 * text assigned again, so `Text = Text.toUpperCase()` in `Change` never ended.
 * Asked afterwards as well, since `MaxLength` may cut it back to what it was.
 */
static void textbox_write(BtaWidget *w, const char *text)
{
    GtkEditable *e   = GTK_EDITABLE(w->gtk);
    char        *was = g_strdup(gtk_editable_get_text(e));

    if (strcmp(was, text) != 0) {
        g_signal_handlers_block_by_func(e, G_CALLBACK(on_entry_changed), w);
        gtk_editable_set_text(e, text);
        g_signal_handlers_unblock_by_func(e, G_CALLBACK(on_entry_changed), w);
        if (strcmp(was, gtk_editable_get_text(e)) != 0)
            on_entry_changed(e, w);
    }
    g_free(was);
}

static void on_entry_activate(GtkEntry *e, gpointer user_data)
{
    bta_emit((BtaWidget *)user_data, "Activate", 0, NULL);
}

/*
 * The icon sits inside the field, on the right, and is clickable.  It replaces
 * the old GtkFileChooserButton that GTK4 removed: a field showing the path plus
 * an icon that opens the dialog says the same thing and also lets one type it.
 */
static void on_entry_icon(GtkEntry *e, GtkEntryIconPosition pos, gpointer user_data)
{
    bta_emit((BtaWidget *)user_data, "IconClick", 0, NULL);
}

static void build_textbox(BtaWidget *w)
{
    w->gtk = gtk_entry_new();
    g_signal_connect(w->gtk, "changed",  G_CALLBACK(on_entry_changed),  w);
    g_signal_connect(w->gtk, "activate", G_CALLBACK(on_entry_activate), w);
    g_signal_connect(w->gtk, "icon-press", G_CALLBACK(on_entry_icon),   w);
}

static JSValue textbox_get_icon(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *name = gtk_entry_get_icon_name(GTK_ENTRY(w->gtk),
                                               GTK_ENTRY_ICON_SECONDARY);
    return JS_NewString(ctx, name ? name : "");
}

static JSValue textbox_set_icon(JSContext *ctx, JSValueConst this_val,
                                JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *name = JS_ToCString(ctx, val);
    if (!name)
        return JS_EXCEPTION;

    /* An icon the theme does not have is dropped, the same as in Button: better
     * a field with no icon than the broken-image glyph. */
    bool show = bta_icon_available(w->gtk, name);
    gtk_entry_set_icon_from_icon_name(GTK_ENTRY(w->gtk), GTK_ENTRY_ICON_SECONDARY,
                                      show ? name : NULL);
    gtk_entry_set_icon_activatable(GTK_ENTRY(w->gtk), GTK_ENTRY_ICON_SECONDARY, TRUE);

    JS_FreeCString(ctx, name);
    return JS_UNDEFINED;
}

static JSValue textbox_get_text(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewString(ctx, gtk_editable_get_text(GTK_EDITABLE(w->gtk)));
}

static JSValue textbox_set_text(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *s = JS_ToCString(ctx, val);
    if (!s)
        return JS_EXCEPTION;

    const char *mask = textbox_mask(w->gtk);
    if (mask && *mask) {
        bool  bad = false;
        char *out = mask_format(mask, s, true, &bad, NULL);

        if (bad) {
            g_free(out);
            JSValue error = JS_ThrowTypeError(ctx, "Text \"%s\" does not fit Mask \"%s\"",
                                              s, mask);
            JS_FreeCString(ctx, s);
            return error;
        }
        textbox_write(w, out);
        g_free(out);
    } else {
        textbox_write(w, s);
    }
    JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}

/* The shape typed text takes, as `mask_format` spells it; `""` is no mask. */
static JSValue textbox_get_mask(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *mask = textbox_mask(w->gtk);
    return JS_NewString(ctx, mask ? mask : "");
}

static JSValue textbox_set_mask(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *mask = JS_ToCString(ctx, val);
    if (!mask)
        return JS_EXCEPTION;

    /* A mask that the text already there does not fit is refused whole: the
     * old mask and the old text stay, rather than a field that says one thing
     * and holds another. */
    const char *text = gtk_editable_get_text(GTK_EDITABLE(w->gtk));
    char       *out  = NULL;
    if (*mask && *text) {
        bool bad = false;
        out = mask_format(mask, text, true, &bad, NULL);
        if (bad) {
            g_free(out);
            JSValue error = JS_ThrowTypeError(ctx, "Mask \"%s\" does not fit Text \"%s\"",
                                              mask, text);
            JS_FreeCString(ctx, mask);
            return error;
        }
    }

    g_object_set_data_full(G_OBJECT(w->gtk), "bta-mask", g_strdup(mask), g_free);
    if (out) {
        textbox_write(w, out);
        g_free(out);
    }
    JS_FreeCString(ctx, mask);
    return JS_UNDEFINED;
}

/*
 * The hint drawn in an empty field.
 *
 * Worth having on its own account -- it is the standard way to say what a field
 * is for without a label beside it -- and it is what makes an *empty* editor
 * mean something: the property grid's design mode shows the real value here
 * behind a blank field, so "no design value" and "a design value of nothing"
 * stop looking the same.
 */
static JSValue textbox_get_placeholder(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *s = gtk_entry_get_placeholder_text(GTK_ENTRY(w->gtk));
    return JS_NewString(ctx, s ? s : "");
}

static JSValue textbox_set_placeholder(JSContext *ctx, JSValueConst this_val,
                                       JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *s = JS_ToCString(ctx, val);
    if (!s)
        return JS_EXCEPTION;

    /* GTK draws nothing for "", which is also what it does for NULL; passing
     * the empty string through keeps the round trip exact. */
    gtk_entry_set_placeholder_text(GTK_ENTRY(w->gtk), s);
    JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}

/*
 * `ActivatesDefault` -- Enter in this field presses the form's default button
 * instead of raising `Activate`.
 *
 * **It is one or the other, which is GTK's own bargain and worth stating**: with
 * this on, the entry does not emit `activate` at all. That is not a limitation to
 * work around, it is the question being asked -- Enter in a field means one of
 * two things and only the form knows which. Both are in this IDE today, written
 * by hand: `TxtDesc_Activate() { this.accept(); }` is this property, and
 * `TxtPrName_Activate() { this.TxtPrDesc.SetFocus(); }` is Enter walking to the
 * next field, which is a tab order and not a default button.
 *
 * Off by default, so nothing that already handles `Activate` changes meaning.
 */
enum { TB_READONLY, TB_PASSWORD, TB_ACTIVATES };

static JSValue textbox_get_flag(JSContext *ctx, JSValueConst this_val, int magic)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    switch (magic) {
    case TB_READONLY:
        return JS_NewBool(ctx, !gtk_editable_get_editable(GTK_EDITABLE(w->gtk)));
    case TB_ACTIVATES:
        return JS_NewBool(ctx, gtk_entry_get_activates_default(GTK_ENTRY(w->gtk)));
    default:
        return JS_NewBool(ctx, !gtk_entry_get_visibility(GTK_ENTRY(w->gtk)));
    }
}

static JSValue textbox_set_flag(JSContext *ctx, JSValueConst this_val,
                                JSValueConst val, int magic)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int b = JS_ToBool(ctx, val);
    if (b < 0)
        return JS_EXCEPTION;

    switch (magic) {
    case TB_READONLY:
        gtk_editable_set_editable(GTK_EDITABLE(w->gtk), !b);
        break;
    case TB_ACTIVATES:
        gtk_entry_set_activates_default(GTK_ENTRY(w->gtk), b);
        break;
    default:
        gtk_entry_set_visibility(GTK_ENTRY(w->gtk), !b);
        break;
    }
    return JS_UNDEFINED;
}

/*
 * How many characters it will take, 0 for as many as one types.
 *
 * The field stops accepting them rather than complaining afterwards, which is
 * the point: a code that is six long is six long, and a form that says so while
 * it is being filled in never has to say it again in a dialog.
 */
static JSValue textbox_get_maxlength(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewInt32(ctx, gtk_entry_get_max_length(GTK_ENTRY(w->gtk)));
}

static JSValue textbox_set_maxlength(JSContext *ctx, JSValueConst this_val,
                                     JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int32_t n;
    if (!bta_to_int(ctx, val, "MaxLength", &n))
        return JS_EXCEPTION;
    if (n < 0)
        return JS_ThrowRangeError(ctx, "MaxLength: %d is not a length", n);

    gtk_entry_set_max_length(GTK_ENTRY(w->gtk), n);
    return JS_UNDEFINED;
}

/*
 * What kind of thing goes in it.
 *
 * Not validation -- nothing here refuses an address that is not one -- but a
 * *declaration*, which is what a phone with an on-screen keyboard reads to open
 * the number pad instead of the alphabet, and what a input method reads to stop
 * autocapitalising a URL. On a desktop it costs nothing and on a tablet it is
 * the difference between a form one can fill in and one one cannot.
 *
 * A curated list and not GTK's eleven: `Password` and `Pin` are left out because
 * this class already has a `Password` flag, and two ways to say one thing is how
 * they end up disagreeing.
 */
static JSValue textbox_get_purpose(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    switch (gtk_entry_get_input_purpose(GTK_ENTRY(w->gtk))) {
    case GTK_INPUT_PURPOSE_DIGITS: return JS_NewString(ctx, "Digits");
    case GTK_INPUT_PURPOSE_NUMBER: return JS_NewString(ctx, "Number");
    case GTK_INPUT_PURPOSE_PHONE:  return JS_NewString(ctx, "Phone");
    case GTK_INPUT_PURPOSE_URL:    return JS_NewString(ctx, "Url");
    case GTK_INPUT_PURPOSE_EMAIL:  return JS_NewString(ctx, "Email");
    case GTK_INPUT_PURPOSE_NAME:   return JS_NewString(ctx, "Name");
    default:                       return JS_NewString(ctx, "Text");
    }
}

static JSValue textbox_set_purpose(JSContext *ctx, JSValueConst this_val,
                                   JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *s = JS_ToCString(ctx, val);
    if (!s)
        return JS_EXCEPTION;

    GtkInputPurpose p;
    if      (!g_ascii_strcasecmp(s, "Text"))   p = GTK_INPUT_PURPOSE_FREE_FORM;
    else if (!g_ascii_strcasecmp(s, "Digits")) p = GTK_INPUT_PURPOSE_DIGITS;
    else if (!g_ascii_strcasecmp(s, "Number")) p = GTK_INPUT_PURPOSE_NUMBER;
    else if (!g_ascii_strcasecmp(s, "Phone"))  p = GTK_INPUT_PURPOSE_PHONE;
    else if (!g_ascii_strcasecmp(s, "Url"))    p = GTK_INPUT_PURPOSE_URL;
    else if (!g_ascii_strcasecmp(s, "Email"))  p = GTK_INPUT_PURPOSE_EMAIL;
    else if (!g_ascii_strcasecmp(s, "Name"))   p = GTK_INPUT_PURPOSE_NAME;
    else {
        JSValue e = JS_ThrowRangeError(ctx, "Purpose: '%s' is not Text, Digits, "
                                            "Number, Phone, Url, Email or Name", s);
        JS_FreeCString(ctx, s);
        return e;
    }
    JS_FreeCString(ctx, s);

    gtk_entry_set_input_purpose(GTK_ENTRY(w->gtk), p);
    return JS_UNDEFINED;
}

/* Which end the text sits at -- the same word a Label uses for the same
 * question, because a right-aligned column of numbers is made of both. */
static JSValue textbox_get_alignment(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    float x = gtk_entry_get_alignment(GTK_ENTRY(w->gtk));
    return JS_NewString(ctx, x > 0.75f ? "Right" : x > 0.25f ? "Center" : "Left");
}

static JSValue textbox_set_alignment(JSContext *ctx, JSValueConst this_val,
                                     JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *s = JS_ToCString(ctx, val);
    if (!s)
        return JS_EXCEPTION;

    float x;
    if      (!g_ascii_strcasecmp(s, "Left"))   x = 0.0f;
    else if (!g_ascii_strcasecmp(s, "Center")) x = 0.5f;
    else if (!g_ascii_strcasecmp(s, "Right"))  x = 1.0f;
    else {
        JSValue e = JS_ThrowRangeError(ctx, "Alignment: '%s' is not Left, "
                                            "Center or Right", s);
        JS_FreeCString(ctx, s);
        return e;
    }
    JS_FreeCString(ctx, s);

    gtk_entry_set_alignment(GTK_ENTRY(w->gtk), x);
    return JS_UNDEFINED;
}

/*
 * The selection: what is highlighted, and putting it where one wants.
 *
 * `Select(0)` with no length is a cursor and not a selection, which is how one
 * puts the caret somewhere; `SelectAll()` is the one every field that opens with
 * a value in it wants on focus, so that typing replaces it.
 *
 * A length past the end is the end, rather than an error: the caller counting
 * characters is usually a search that just found one, and clamping is what it
 * would have written itself.
 */
static JSValue textbox_select(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int32_t start = 0, len = 0;
    if (argc > 0 && !bta_to_int(ctx, argv[0], "Select", &start))
        return JS_EXCEPTION;
    if (argc > 1 && !JS_IsUndefined(argv[1]) && !bta_to_int(ctx, argv[1], "Select", &len))
        return JS_EXCEPTION;

    if (start < 0 || len < 0)
        return JS_ThrowRangeError(ctx, "Select(start, length): a position is "
                                       "not negative");

    gtk_editable_select_region(GTK_EDITABLE(w->gtk), start, start + len);
    return JS_UNDEFINED;
}

static JSValue textbox_select_all(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    gtk_editable_select_region(GTK_EDITABLE(w->gtk), 0, -1);
    return JS_UNDEFINED;
}

/*
 * The words a field offers while somebody types.
 *
 * **It completes and does not restrict**: what is typed is still `Text`, which
 * is the difference between this and a `ComboBox`.  `GtkEntryCompletion` gives
 * the popup and the inline completion; the model is a one-column string store,
 * rebuilt whole on every assignment so a refusal leaves the old list in place.
 * An empty array is a field that offers nothing.
 */
static JSValue textbox_get_completion(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    GtkEntryCompletion *c = gtk_entry_get_completion(GTK_ENTRY(w->gtk));
    GtkTreeModel       *m = c ? gtk_entry_completion_get_model(c) : NULL;
    G_GNUC_END_IGNORE_DEPRECATIONS
    JSValue             out = JS_NewArray(ctx);

    if (!m)
        return out;

    GtkTreeIter it;
    uint32_t    at = 0;

    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    for (gboolean ok = gtk_tree_model_get_iter_first(m, &it); ok;
         ok = gtk_tree_model_iter_next(m, &it)) {
        GValue value = G_VALUE_INIT;
        gtk_tree_model_get_value(m, &it, 0, &value);

        const char *text = G_VALUE_HOLDS_STRING(&value)
                               ? g_value_get_string(&value) : "";
        JS_SetPropertyUint32(ctx, out, at++, JS_NewString(ctx, text ? text : ""));
        g_value_unset(&value);
    }
    G_GNUC_END_IGNORE_DEPRECATIONS
    return out;
}

static JSValue textbox_set_completion(JSContext *ctx, JSValueConst this_val,
                                      JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    if (!JS_IsArray(val))
        return JS_ThrowTypeError(ctx, "Completion expects an array of strings");

    JSValue  lenv = JS_GetPropertyStr(ctx, val, "length");
    uint32_t n    = 0;
    int      rc   = JS_ToUint32(ctx, &n, lenv);
    JS_FreeValue(ctx, lenv);
    if (rc < 0)
        return JS_EXCEPTION;

    /* Everything converted before the store is touched: an entry that is not
     * text is a refusal, and the list that was there stays. */
    char **words = g_new0(char *, n + 1);
    for (uint32_t i = 0; i < n; i++) {
        JSValue     e  = JS_GetPropertyUint32(ctx, val, i);
        bool        is_text = JS_IsString(e);
        const char *s  = is_text ? JS_ToCString(ctx, e) : NULL;

        if (!s) {
            JS_FreeValue(ctx, e);
            g_strfreev(words);
            if (!is_text)
                return JS_ThrowTypeError(ctx, "Completion: entry %u is not text", i);
            return JS_EXCEPTION;
        }
        words[i] = g_strdup(s);
        JS_FreeCString(ctx, s);
        JS_FreeValue(ctx, e);
    }

    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    GtkEntryCompletion *c = gtk_entry_get_completion(GTK_ENTRY(w->gtk));
    if (!c) {
        c = gtk_entry_completion_new();
        gtk_entry_completion_set_inline_completion(c, TRUE);
        gtk_entry_completion_set_popup_completion(c, TRUE);
        gtk_entry_completion_set_minimum_key_length(c, 0);
        gtk_entry_set_completion(GTK_ENTRY(w->gtk), c);
        g_object_unref(c);
    }
    G_GNUC_END_IGNORE_DEPRECATIONS

    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    GtkListStore *store = gtk_list_store_new(1, G_TYPE_STRING);
    for (uint32_t i = 0; i < n; i++) {
        GtkTreeIter it;
        gtk_list_store_append(store, &it);
        gtk_list_store_set(store, &it, 0, words[i], -1);
    }
    gtk_entry_completion_set_model(c, GTK_TREE_MODEL(store));
    gtk_entry_completion_set_text_column(c, 0);
    G_GNUC_END_IGNORE_DEPRECATIONS
    g_object_unref(store);
    g_strfreev(words);

    return JS_UNDEFINED;
}

/* What is highlighted right now, "" for nothing -- which is what a *Copy* or a
 * *Replace* over a field has to ask before it can do anything. */
static JSValue textbox_get_selected(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int start, end;
    if (!gtk_editable_get_selection_bounds(GTK_EDITABLE(w->gtk), &start, &end))
        return JS_NewString(ctx, "");

    char *text = gtk_editable_get_chars(GTK_EDITABLE(w->gtk), start, end);
    JSValue out = JS_NewString(ctx, text ? text : "");
    g_free(text);
    return out;
}

/* The caret's position in characters, which is what `Editor.Offset` is: the
 * same question about the same thing, so it has the same name. */
static JSValue textbox_get_offset(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewInt32(ctx, gtk_editable_get_position(GTK_EDITABLE(w->gtk)));
}

/*
 * `Insert(text)` -- at the caret, which is what typing does and what
 * `Editor.Insert` does. The pair with `Offset` is `SelStart`'s, and it is how a
 * program completes or formats what somebody is typing without rebuilding the
 * whole `Text` (which moves the caret to the end).
 */
static JSValue textbox_insert(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    if (argc < 1 || JS_IsUndefined(argv[0]) || JS_IsNull(argv[0]))
        return JS_ThrowTypeError(ctx, "Insert(text) needs the text");

    const char *s = JS_ToCString(ctx, argv[0]);
    if (!s)
        return JS_EXCEPTION;

    GtkEditable *e  = GTK_EDITABLE(w->gtk);
    int          at = gtk_editable_get_position(e);

    /* The position comes back pointing after what went in, and the caret is put
     * there: a programmatic insert does not move the cursor on its own, and
     * leaving it where it was is not what typing does. */
    gtk_editable_insert_text(e, s, -1, &at);
    gtk_editable_set_position(e, at);
    JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}

static const JSCFunctionListEntry textbox_props[] = {
    /* Text -> string
     *   what is in the field. **Translated**, so a starting value declared in
     *   a `.form` goes through the catalogue — which is why a value that is
     *   *data* is assigned from code
     */
    JS_CGETSET_DEF("Text", textbox_get_text, textbox_set_text),
    /* MaxLength -> number
     *   how many characters may be typed; `0` is no limit
     */
    JS_CGETSET_DEF("MaxLength", textbox_get_maxlength, textbox_set_maxlength),
    /* Mask -> string
     *   the shape of what may be typed: `0` a digit, `A` a letter, `?` any
     *   character, `*` a letter or digit, everything else a literal put in for
     *   the person. `""` is no mask. What does not fit is refused — dropped
     *   while typing, a `TypeError` when `Text` is assigned from code
     */
    JS_CGETSET_DEF("Mask", textbox_get_mask, textbox_set_mask),
    /* Purpose -> string
     *   `Text` `Digits` `Number` `Phone` `Url` `Email` `Name` — what the
     *   keyboard and the input method should expect. Default `"Text"`. On a
     *   phone it is which keyboard appears; on a desktop it is what the input
     *   method does. **It does not validate**: a field of `Purpose: "Number"`
     *   still takes letters, and what refuses them is a
     *   [`SpinBox`](docs/reference/widgets/SpinBox.md) or your own check
     */
    JS_CGETSET_DEF("Purpose",   textbox_get_purpose,   textbox_set_purpose),
    /* Alignment -> string
     *   `Left` `Center` `Right`, default `"Left"`. Numbers read
     *   right-aligned, which is the one case worth changing it for
     */
    JS_CGETSET_DEF("Alignment", textbox_get_alignment, textbox_set_alignment),
    /* The name `Editor` uses, and not a second one: a `TextBox` and a
     * `TextEditor` answer the same question. */
    /* Selection
     *   what is selected, `""` when nothing is. The same name, and the same
     *   question, as `Editor.Selection`
     */
    JS_CGETSET_DEF("Selection", textbox_get_selected, NULL),
    /* Offset
     *   the caret's position in characters, counting from `0` — `SelStart`
     */
    JS_CGETSET_DEF("Offset",    textbox_get_offset,   NULL),
    /* Insert(text)
     *   writes it at the caret and leaves the caret after it. Not `Text =
     *   ...`, which rebuilds the field and puts the caret at the end
     */
    JS_CFUNC_DEF("Insert", 1, textbox_insert),
    /* Select(start, length)
     *   selects that run, counting from `0`
     */
    JS_CFUNC_DEF("Select",    2, textbox_select),
    /* SelectAll()
     *   selects everything, so **the next keystroke replaces it**
     */
    JS_CFUNC_DEF("SelectAll", 0, textbox_select_all),
    /* Placeholder -> string
     *   the grey words shown while it is empty. **Translated**. It is a hint,
     *   never a label: a field whose only label is its placeholder has no
     *   label once somebody types in it
     */
    JS_CGETSET_DEF("Placeholder", textbox_get_placeholder, textbox_set_placeholder),
    /* Completion -> string[]
     *   the words it offers while somebody types, an array of strings; `[]`
     *   offers none. It completes and **does not restrict**: what is typed is
     *   still `Text`, which is the difference from a `ComboBox`
     */
    JS_CGETSET_DEF("Completion", textbox_get_completion, textbox_set_completion),
    /* Icon -> string
     *   an icon **inside** the field, at the end. Clicking it raises
     *   `IconClick`
     */
    JS_CGETSET_DEF("Icon", textbox_get_icon, textbox_set_icon),
    /* ReadOnly -> boolean
     *   shown but not editable. **The program can still write to it** — which
     *   is what a field that reports something wants
     */
    JS_CGETSET_MAGIC_DEF("ReadOnly", textbox_get_flag, textbox_set_flag, TB_READONLY),
    /* Password -> boolean
     *   the characters are drawn as dots. `Text` still answers with the real
     *   thing, because the program is the one asking
     */
    JS_CGETSET_MAGIC_DEF("Password", textbox_get_flag, textbox_set_flag, TB_PASSWORD),
    /* ActivatesDefault -> boolean
     *   Enter presses the form's **default button** *instead of* raising
     *   `Activate`
     */
    JS_CGETSET_MAGIC_DEF("ActivatesDefault", textbox_get_flag, textbox_set_flag,
                         TB_ACTIVATES),
};

static const char *textbox_options(const char *prop)
{
    if (!strcmp(prop, "Purpose"))
        return "Text,Digits,Number,Phone,Url,Email,Name";
    if (!strcmp(prop, "Alignment"))
        return "Left,Center,Right";
    return NULL;
}

/* ----------------------------------------------------------- CheckButton */

static void on_check_toggled(GtkCheckButton *b, gpointer user_data)
{
    bta_emit((BtaWidget *)user_data, "Click", 0, NULL);
}

/* ------------------------------------------------------------- grouping */

/*
 * What makes a `CheckButton` one of a set: a name.
 *
 * **This is the one thing unifying the two controls cost, and it is worth
 * stating plainly.** There used to be a `RadioButton` class, and what made a set
 * was the *container*: the radios of one Panel were one group, nothing had to be
 * declared, and `Group` existed only for two sets that had to share a container.
 * That rule cannot survive one class -- a check box and a radio are the same
 * widget now, so "everything in this Panel is one exclusive set" would turn every
 * row of tick boxes into a set of choices. The class cannot guess whether a tick
 * or a choice was meant, so it is said: an empty `Group` is a check box, a name
 * makes it one of that set.
 *
 * The container still *scopes* the name, which is the half worth keeping: the
 * same `Group` in two Panels is two sets, so a form can hold as many as it has
 * containers without inventing unique names for each.
 *
 * The chain is rebuilt whenever the set can have changed -- one added to a
 * container, taken out of one, or given another `Group` -- because GTK's group
 * is a linked list and not a name: each member joins the first one it finds.
 */
#define RADIO_GROUP_KEY  "bta-radio-group"
#define RADIO_ANCHOR_KEY "bta-radio-anchor"

/*
 * Whether this widget is a `CheckButton` at all -- only they are given the key,
 * and every one of them has it from the moment it is built. Asked apart from
 * *which group it is in*, because those are two questions now: an empty name is
 * a perfectly ordinary check button and still has to be unlinked from whatever
 * set it used to be in.
 */
static bool is_checkbutton(GtkWidget *widget)
{
    return widget && g_object_get_data(G_OBJECT(widget), RADIO_GROUP_KEY) != NULL;
}

/*
 * The set it belongs to, or nothing.
 *
 * **The empty name is not a set.** It is what a check button says when nobody
 * asked it to be one of several -- a box one ticks, on or off, alone. A name is
 * what makes it one of that set among its siblings, and GTK draws it round and
 * exclusive because of the grouping rather than because of anything we say.
 */
static const char *radio_group_of(GtkWidget *widget)
{
    const char *group = widget
        ? g_object_get_data(G_OBJECT(widget), RADIO_GROUP_KEY) : NULL;

    return group && *group ? group : NULL;
}

/*
 * A group of one is still a group, and GTK4 has to be told so.
 *
 * There is no radio button in GTK4: `GtkRadioButton` was removed, and what a
 * radio *is* now is a `GtkCheckButton` that belongs to a group. Grouping is what
 * makes the indicator a circle instead of a square, and it is also what makes a
 * second click leave it on instead of turning it off -- so an ungrouped one is a
 * check box in both halves, not merely in appearance. Measured, both ways: a
 * lone one drew a rounded square and answered `false` after two clicks, while
 * one with a neighbour drew a circle and answered `true`.
 *
 * The runtime used to leave the head of every group ungrouped, which is harmless
 * while somebody else is chained to it and is the whole story when nobody is --
 * the first one dropped on a form, which is exactly when one looks at it.
 *
 * So the first member of a named set gets a companion: an ordinary
 * `GtkCheckButton` that is never parented, never drawn and never read, whose
 * only job is to be somebody to be grouped *with*. GTK offers no other lever --
 * no property, no CSS name -- and a widget nobody shows costs a GObject.
 *
 * Only for a *named* set: a check button with no group is meant to be square,
 * and giving that one a companion would draw every check box in the language as
 * a radio.
 *
 * Sunk on creation, because a `GtkWidget` arrives with a floating reference and
 * this one never gets a parent to claim it; freed with the radio it belongs to.
 */
static GtkWidget *radio_anchor(GtkWidget *radio)
{
    GtkWidget *anchor = g_object_get_data(G_OBJECT(radio), RADIO_ANCHOR_KEY);
    if (anchor)
        return anchor;

    anchor = gtk_check_button_new();
    g_object_ref_sink(anchor);
    g_object_set_data_full(G_OBJECT(radio), RADIO_ANCHOR_KEY, anchor, g_object_unref);
    return anchor;
}

/* Alone in a group of its own: what a radio is when nothing else shares its
 * name, and what the head of a group was given instead of `NULL`. */
static void radio_stand_alone(GtkWidget *radio)
{
    gtk_check_button_set_group(GTK_CHECK_BUTTON(radio),
                               GTK_CHECK_BUTTON(radio_anchor(radio)));
}

void bta_radio_regroup(GtkWidget *slot, GtkWidget *child)
{
    /* Nothing to do for the other thousand things that get added to a container,
     * which is why this can sit in the middle of attach and detach. */
    if (!slot || !child || !is_checkbutton(child))
        return;

    /*
     * Out of whatever chain it was in, before anything else.  On the way out that
     * is the whole job -- one that left still points into the set it left, and
     * toggling it later would turn something off in a container it is no longer
     * in.  On the way in, the two passes below put it back.
     */
    gtk_check_button_set_group(GTK_CHECK_BUTTON(child), NULL);

    /*
     * **Everything out, and then everything in.  Two passes, and the first one
     * is not optional.**
     *
     * `gtk_check_button_set_group` moves a button from the list it is in into
     * the target's -- so re-grouping one that is *already* in that list unlinks
     * and relinks it inside itself, and the list closes into a cycle. Nothing
     * complains: the damage shows up on the next click, when GTK walks the group
     * to turn the others off and walks forever. It took a hang with no output to
     * find, and it is reachable in the ordinary way -- this runs on every child
     * added to a container, so the second radio dropped on a form re-groups the
     * first one, which by then is already leading its own anchor.
     */
    for (GtkWidget *c = gtk_widget_get_first_child(slot); c;
         c = gtk_widget_get_next_sibling(c)) {
        /* A RowList puts each child in a row of its own, so it can be one level
         * below what the slot reports. */
        BtaWidget *cw = bta_slot_child(c);
        if (cw && is_checkbutton(cw->gtk))
            gtk_check_button_set_group(GTK_CHECK_BUTTON(cw->gtk), NULL);
    }

    GHashTable *heads = g_hash_table_new(g_str_hash, g_str_equal);

    for (GtkWidget *c = gtk_widget_get_first_child(slot); c;
         c = gtk_widget_get_next_sibling(c)) {
        BtaWidget *cw = bta_slot_child(c);
        if (!cw)
            continue;

        const char *group = radio_group_of(cw->gtk);
        if (!group)
            continue;

        GtkWidget *head = g_hash_table_lookup(heads, group);
        if (head) {
            gtk_check_button_set_group(GTK_CHECK_BUTTON(cw->gtk),
                                       GTK_CHECK_BUTTON(head));
        } else {
            /* The first of its name leads it: into a group of its own, which is
             * what keeps it round while it is the only one. */
            radio_stand_alone(cw->gtk);
            g_hash_table_insert(heads, (gpointer)group, cw->gtk);
        }
    }
    g_hash_table_destroy(heads);
}

static JSValue radio_get_group(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *group = radio_group_of(w->gtk);
    return JS_NewString(ctx, group ? group : "");
}

static JSValue radio_set_group(JSContext *ctx, JSValueConst this_val,
                               JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *group = JS_ToCString(ctx, val);
    if (!group)
        return JS_EXCEPTION;

    g_object_set_data_full(G_OBJECT(w->gtk), RADIO_GROUP_KEY,
                           g_strdup(group), g_free);
    JS_FreeCString(ctx, group);

    /* Changing the name changes two sets: the one left and the one joined. */
    bta_radio_regroup(gtk_widget_get_parent(w->gtk), w->gtk);
    return JS_UNDEFINED;
}

/*
 * CheckButton: a box one ticks, or one of a set -- and which of the two it is
 * comes from `Group`, exactly as it does in GTK4.
 *
 * **There is no separate radio button here, because there is none in GTK4.**
 * `GtkRadioButton` was removed: what a radio *is* now is a `GtkCheckButton` that
 * belongs to a group, and belonging is what draws the indicator round, makes the
 * set exclusive and makes a second click leave it on. Two classes over one
 * widget, differing only in whether a property is set, is the `ListBox`/`ListView`
 * confusion this project already refused once.
 *
 * **It is not what other RAD tools do**, and that is worth saying rather than
 * hiding: VB, Delphi and Gambas all have two controls, and somebody arriving
 * from those will look for a RadioButton and not find one. What they get instead
 * is one control whose `.form` says which it is -- and no `RadioButton` that
 * silently behaves like a check box because it happened to be the only one, which
 * is what the two-class version did here.
 */
static void build_checkbutton(BtaWidget *w)
{
    w->gtk = gtk_check_button_new_with_label("");
    g_object_set_data_full(G_OBJECT(w->gtk), RADIO_GROUP_KEY, g_strdup(""), g_free);
    g_signal_connect(w->gtk, "toggled", G_CALLBACK(on_check_toggled), w);
}

static JSValue check_get_text(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    const char *t = gtk_check_button_get_label(GTK_CHECK_BUTTON(w->gtk));
    return JS_NewString(ctx, t ? t : "");
}

static JSValue check_set_text(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *s = JS_ToCString(ctx, val);
    if (!s)
        return JS_EXCEPTION;
    gtk_check_button_set_label(GTK_CHECK_BUTTON(w->gtk), s);
    JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}

static JSValue check_get_active(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewBool(ctx, gtk_check_button_get_active(GTK_CHECK_BUTTON(w->gtk)));
}

static JSValue check_set_active(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int b = JS_ToBool(ctx, val);
    if (b < 0)
        return JS_EXCEPTION;
    gtk_check_button_set_active(GTK_CHECK_BUTTON(w->gtk), b);
    return JS_UNDEFINED;
}

static const JSCFunctionListEntry checkbutton_props[] = {
    /* Text -> string
     *   the caption beside the box. **Translated**
     */
    JS_CGETSET_DEF("Text",  check_get_text,  check_set_text),
    /* Active -> boolean
     *   whether it is ticked. Assigning it **raises `Click`**, the same as
     *   the user ticking it
     */
    JS_CGETSET_DEF("Active", check_get_active, check_set_active),
    /* Group -> string
     *   empty is a check box. A name makes it one of that exclusive set:
     *   ticking one unticks the rest. **The container scopes the name**, so
     *   two groups called `kind` in two panels are two sets
     */
    JS_CGETSET_DEF("Group", radio_get_group, radio_set_group),
};

/* ---------------------------------------------------------------- Switch */

/*
 * A `GtkSwitch`: the same question a CheckButton asks, drawn the way the desktop
 * draws a setting that takes effect the moment it is flipped.  So it is the
 * CheckButton's `Active` and its `Click`, and nothing else -- a switch
 * carries no caption of its own, and the label beside it is a Label.
 *
 * `notify::active` and not `state-set`: the second is the hook for a setting
 * that takes a while to apply and may refuse, and what a handler there returns
 * decides whether the switch moves at all.  There is nothing here to refuse, and
 * `active` is the property both the pointer and an assignment from JS go through
 * -- which is what makes the round trip a real signal rather than an echo.
 */
static void on_switch_active(GObject *sw, GParamSpec *pspec, gpointer user_data)
{
    (void)pspec;
    bta_change_signal(user_data, "Click", gtk_switch_get_active(GTK_SWITCH(sw)));
}

static void build_switch(BtaWidget *w)
{
    w->gtk = gtk_switch_new();
    g_signal_connect(w->gtk, "notify::active", G_CALLBACK(on_switch_active), w);
}

static JSValue switch_get_active(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewBool(ctx, gtk_switch_get_active(GTK_SWITCH(w->gtk)));
}

static JSValue switch_set_active(JSContext *ctx, JSValueConst this_val,
                                JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int b = JS_ToBool(ctx, val);
    if (b < 0)
        return JS_EXCEPTION;
    gtk_switch_set_active(GTK_SWITCH(w->gtk), b);
    bta_change_settle(w, "Click", gtk_switch_get_active(GTK_SWITCH(w->gtk)));
    return JS_UNDEFINED;
}

static const JSCFunctionListEntry switch_props[] = {
    /* Active -> boolean
     *   whether it is on. Assigning it **raises `Click`**, the same as the
     *   user moving it. No caption: the words beside it are a `Label`
     */
    JS_CGETSET_DEF("Active", switch_get_active, switch_set_active),
};

/* --------------------------------------------------------------- ListBox */

/*
 * **Quiet while several are allowed**: GtkListBox raises `row-selected` *and*
 * `selected-rows-changed` for a row chosen in either mode, so the two handlers
 * divide the modes between them, or every choice arrives twice.
 */
static void on_row_selected(GtkListBox *lb, GtkListBoxRow *row, gpointer user_data)
{
    if (row && gtk_list_box_get_selection_mode(lb) != GTK_SELECTION_MULTIPLE)
        bta_emit((BtaWidget *)user_data, "Select", 0, NULL);
}

/*
 * Where several are allowed this is the one that speaks: it is the signal that
 * comes once per change with the selection already made, whether a row was
 * added, taken out or chosen alone. It comes in single mode too, where
 * `on_row_selected` has already said it.
 *
 * Emitted only when something is selected, which is what `Select` has always
 * meant here: a list that just went empty did not select anything.
 */
static void on_rows_changed(GtkListBox *lb, gpointer user_data)
{
    BtaWidget *w = user_data;

    if (gtk_list_box_get_selection_mode(lb) != GTK_SELECTION_MULTIPLE)
        return;

    GList *rows = gtk_list_box_get_selected_rows(lb);
    if (rows)
        bta_emit(w, "Select", 0, NULL);
    g_list_free(rows);
}

/*
 * Choosing a row, which is not the same as landing on one.
 *
 * `Select` is where the highlight is -- it fires on every arrow key -- and
 * `Activate` is the user saying *this one*: a double click, or Enter. Every
 * other list in this runtime already told the two apart (`TreeView` and
 * `TableView` both raise `Activate`), and a `ListBox` raising only `Select` made
 * "open what I picked" impossible to write without watching for double clicks by
 * hand.
 */
static void on_row_activated(GtkListBox *box, GtkListBoxRow *row,
                             gpointer user_data)
{
    bta_list_box_activated(user_data, box, row);
}

static void build_listbox(BtaWidget *w)
{
    w->inner = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(w->inner), GTK_SELECTION_SINGLE);
    /* A double click, like every other list here: one click is where the
     * highlight goes and two are a decision. */
    gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(w->inner), FALSE);
    bta_list_headers_init(GTK_LIST_BOX(w->inner));
    bta_list_box_enter_init(GTK_LIST_BOX(w->inner));

    w->gtk = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(w->gtk),
                                   GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(w->gtk), w->inner);

    g_signal_connect(w->inner, "row-selected", G_CALLBACK(on_row_selected), w);
    g_signal_connect(w->inner, "selected-rows-changed",
                     G_CALLBACK(on_rows_changed), w);
    g_signal_connect(w->inner, "row-activated", G_CALLBACK(on_row_activated), w);
}

/*
 * ...or one click, for a list that *is* the choice -- a palette, a picker in a
 * popover, anywhere the row is not something one browses before deciding.
 */
static JSValue listbox_get_single(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewBool(ctx,
        gtk_list_box_get_activate_on_single_click(GTK_LIST_BOX(w->inner)));
}

static JSValue listbox_set_single(JSContext *ctx, JSValueConst this_val,
                                  JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int b = JS_ToBool(ctx, val);
    if (b < 0)
        return JS_EXCEPTION;

    gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(w->inner), b);
    return JS_UNDEFINED;
}

static JSValue listbox_get_homogeneous(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewBool(ctx, bta_list_homogeneous_get(w->inner));
}

static JSValue listbox_set_homogeneous(JSContext *ctx, JSValueConst this_val,
                                       JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int b = JS_ToBool(ctx, val);
    if (b < 0)
        return JS_EXCEPTION;
    bta_list_homogeneous_set(w->inner, b != 0);
    return JS_UNDEFINED;
}

static JSValue listbox_header(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return bta_list_header(ctx, w, GTK_LIST_BOX(w->inner), argc, argv);
}

/* The last row knows its place, so the count is not a walk: counted one by one
 * from the top, filling a list of 20 000 took eighteen seconds. A placeholder
 * is a child of the box too, hence the step back. */
static int listbox_count(BtaWidget *w)
{
    GtkWidget *at = gtk_widget_get_last_child(w->inner);

    while (at && !GTK_IS_LIST_BOX_ROW(at))
        at = gtk_widget_get_prev_sibling(at);
    return at ? gtk_list_box_row_get_index(GTK_LIST_BOX_ROW(at)) + 1 : 0;
}

static const char *row_text(GtkListBoxRow *row)
{
    if (!row)
        return NULL;
    GtkWidget *child = gtk_list_box_row_get_child(row);
    return GTK_IS_LABEL(child) ? gtk_label_get_text(GTK_LABEL(child)) : NULL;
}

/*
 * The application's own name for a row, which is VB's `ItemData`.
 *
 * A list of translated strings cannot be addressed by its text -- the words
 * change with the language and are not identity -- so a row may carry a key:
 * `Add("Abrir", "open")`, and `Key` is what a handler reads and what selects
 * the row it belongs to. Stored on GTK's row, so it dies with the row and there
 * is no second array to keep in step with `Items`.
 */
#define LISTBOX_ROW_KEY "bta-row-key"

static void listbox_append(BtaWidget *w, const char *text, const char *key)
{
    GtkWidget *label = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    gtk_widget_set_margin_start(label, 4);
    gtk_widget_set_margin_end(label, 4);

    /* The row GTK would have made around the label, made here: it is in hand,
     * where asking for the last one back is a search per row. */
    GtkWidget *row = gtk_list_box_row_new();
    gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), label);
    gtk_list_box_append(GTK_LIST_BOX(w->inner), row);
    bta_list_row_added(w->inner, row);

    if (key && *key)
        g_object_set_data_full(G_OBJECT(row), LISTBOX_ROW_KEY,
                               g_strdup(key), g_free);
}

/*
 * **The focus is moved before the row goes, or GTK moves it after**: a window
 * whose focus was unparented looks for the next place forward at its next
 * frame, and when that is a list, arriving selects its row -- so refilling one
 * list chose a row in the list beside it, and raised its `Select`. It goes to
 * the row that takes the place, focused and not selected, or to the list when
 * there is none.
 */
void bta_list_box_row_leaving(GtkListBox *box, GtkWidget *row)
{
    GtkRoot   *root = gtk_widget_get_root(GTK_WIDGET(box));
    GtkWidget *at   = root ? gtk_root_get_focus(root) : NULL;
    GtkWidget *from = row ? row : GTK_WIDGET(box);
    GtkWidget *next = NULL;

    if (!at || gtk_widget_in_destruction(GTK_WIDGET(box)) ||
        (at != from && !gtk_widget_is_ancestor(at, from)))
        return;

    if (row) {
        for (next = gtk_widget_get_next_sibling(row);
             next && !(GTK_IS_LIST_BOX_ROW(next) && gtk_widget_get_child_visible(next));
             next = gtk_widget_get_next_sibling(next))
            ;
        if (!next)
            for (next = gtk_widget_get_prev_sibling(row);
                 next && !(GTK_IS_LIST_BOX_ROW(next) && gtk_widget_get_child_visible(next));
                 next = gtk_widget_get_prev_sibling(next))
                ;
    }
    if (!next || !gtk_widget_grab_focus(next))
        gtk_root_set_focus(root, GTK_WIDGET(box));
}

/*
 * A list emptied under the focus holds it on itself, and so does one given it by
 * `SetFocus`, and there GTK's arrows do nothing: they move from a row. With a row
 * selected they go on from that one; with none they go to the first row -- the
 * last, for End -- and select it, as they do anywhere else in the list.
 *
 * **And from a control inside a row they move from that row.** GTK moves from the
 * last row that had the focus itself, and Tab goes to what a row holds without
 * passing through it.
 */
static void on_list_move_cursor(GtkListBox *box, GtkMovementStep step, int count,
                                gboolean extend, gboolean modify, gpointer data)
{
    GtkRoot *root = gtk_widget_get_root(GTK_WIDGET(box));

    GtkWidget *focus = root ? gtk_root_get_focus(root) : NULL;

    if (focus != GTK_WIDGET(box)) {
        GtkWidget *in = gtk_widget_get_focus_child(GTK_WIDGET(box));

        if (in && focus && in != focus && GTK_IS_LIST_BOX_ROW(in) &&
            gtk_widget_is_ancestor(focus, in))
            gtk_widget_grab_focus(in);
        return;
    }

    for (GtkWidget *at = gtk_widget_get_first_child(GTK_WIDGET(box)); at;
         at = gtk_widget_get_next_sibling(at))
        if (GTK_IS_LIST_BOX_ROW(at) && gtk_widget_get_child_visible(at) &&
            gtk_list_box_row_is_selected(GTK_LIST_BOX_ROW(at)) &&
            gtk_widget_grab_focus(at))
            return;                 /* GTK moves from there */

    bool       last = step == GTK_MOVEMENT_BUFFER_ENDS && count > 0;
    GtkWidget *row  = last ? gtk_widget_get_last_child(GTK_WIDGET(box))
                           : gtk_widget_get_first_child(GTK_WIDGET(box));

    while (row && !(GTK_IS_LIST_BOX_ROW(row) && gtk_widget_get_child_visible(row)))
        row = last ? gtk_widget_get_prev_sibling(row) : gtk_widget_get_next_sibling(row);

    g_signal_stop_emission_by_name(box, "move-cursor");
    if (row && gtk_widget_grab_focus(row) && !modify)
        bta_list_box_select_only(box, GTK_LIST_BOX_ROW(row));
}

/*
 * **Tab goes through a list and chooses nothing.** GTK's own walk stops at every
 * row and *selects* the one it stops at, so a reader on the way to the button
 * below left another row chosen -- and coming in said `Select` for the row
 * already chosen. Here:
 *
 *   - a list whose rows hold something to stop at has those stops, row by row,
 *     and none for the row itself: the arrows are what walk the rows;
 *   - any other is one stop, on the row selected or on the first.
 *
 * `focus` is where a widget says what Tab does in it (see `bta_fixed_focus`), and
 * a GtkListBox cannot be derived from: the class's is wrapped, for the lists
 * marked here and no other of the process.
 */
#define LIST_TAB_MARK "bta-list-tab"

static gboolean (*list_box_focus)(GtkWidget *, GtkDirectionType);

/* The focus onto something inside this row, further on than where it is. */
static bool list_row_enter(GtkRoot *root, GtkWidget *row, GtkDirectionType way)
{
    GtkWidget *in  = gtk_list_box_row_get_child(GTK_LIST_BOX_ROW(row));
    GtkWidget *was = gtk_root_get_focus(root);

    if (!in)
        return false;
    /* A control that has the focus takes it again and answers true: only a
     * container has somewhere further on. */
    if (was && (was == in || gtk_widget_is_ancestor(was, in))) {
        BtaWidget *w = g_object_get_data(G_OBJECT(in), BTA_WIDGET_QUARK);
        if (!w || !w->slot)
            return false;
    }
    return gtk_widget_child_focus(in, way) && gtk_root_get_focus(root) != was;
}

static gboolean on_list_box_focus(GtkWidget *box, GtkDirectionType way)
{
    GtkRoot *root = gtk_widget_get_root(box);

    if (!root || !g_object_get_data(G_OBJECT(box), LIST_TAB_MARK) ||
        (way != GTK_DIR_TAB_FORWARD && way != GTK_DIR_TAB_BACKWARD))
        return list_box_focus(box, way);

    bool       back = way == GTK_DIR_TAB_BACKWARD;
    GtkWidget *was  = gtk_root_get_focus(root);
    bool       here = was && (was == box || gtk_widget_is_ancestor(was, box));
    GtkWidget *row  = here ? gtk_widget_get_focus_child(box) : NULL;

    /* From the row itself, backwards is the row before: what it holds is after. */
    if (row && row == was && back)
        row = gtk_widget_get_prev_sibling(row);
    else if (!row)
        row = back ? gtk_widget_get_last_child(box) : gtk_widget_get_first_child(box);

    for (; row; row = back ? gtk_widget_get_prev_sibling(row)
                           : gtk_widget_get_next_sibling(row))
        if (GTK_IS_LIST_BOX_ROW(row) && gtk_widget_get_child_visible(row) &&
            list_row_enter(root, row, way))
            return TRUE;
    if (here)
        return FALSE;                       /* on to what is beside the list */

    /* The row selected, and failing that the first that takes the focus: a row
     * hidden, filtered out or disabled does not. */
    for (int any = 0; any < 2; any++)
        for (row = gtk_widget_get_first_child(box); row; row = gtk_widget_get_next_sibling(row))
            if (GTK_IS_LIST_BOX_ROW(row) && gtk_widget_get_visible(row) &&
                gtk_widget_get_child_visible(row) &&
                (any || gtk_list_box_row_is_selected(GTK_LIST_BOX_ROW(row))) &&
                gtk_widget_grab_focus(row))
                return TRUE;
    return FALSE;
}

void bta_list_box_enter_init(GtkListBox *box)
{
    GtkWidgetClass *klass = GTK_WIDGET_GET_CLASS(box);

    g_signal_connect(box, "move-cursor", G_CALLBACK(on_list_move_cursor), NULL);
    g_object_set_data(G_OBJECT(box), LIST_TAB_MARK, GINT_TO_POINTER(1));
    if (!list_box_focus) {
        list_box_focus = klass->focus;
        klass->focus   = on_list_box_focus;
    }
}

static void listbox_clear(BtaWidget *w)
{
    GtkListBoxRow *row;
    bta_list_box_row_leaving(GTK_LIST_BOX(w->inner), NULL);
    while ((row = gtk_list_box_get_row_at_index(GTK_LIST_BOX(w->inner), 0)))
        gtk_list_box_remove(GTK_LIST_BOX(w->inner), GTK_WIDGET(row));
}

static JSValue listbox_get_items(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    JSValue arr = JS_NewArray(ctx);
    int     n   = listbox_count(w);
    for (int i = 0; i < n; i++) {
        const char *t = row_text(gtk_list_box_get_row_at_index(GTK_LIST_BOX(w->inner), i));
        JS_SetPropertyUint32(ctx, arr, i, JS_NewString(ctx, t ? t : ""));
    }
    return arr;
}

static GtkListBoxRow *listbox_first_selected(BtaWidget *w);

static JSValue listbox_set_items(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    if (!JS_IsArray(val))
        return JS_ThrowTypeError(ctx, "Items expects an array");

    JSValue  lenv = JS_GetPropertyStr(ctx, val, "length");
    uint32_t n    = 0;
    JS_ToUint32(ctx, &n, lenv);
    JS_FreeValue(ctx, lenv);

    /* Converted before the list is touched: a value that cannot become text is
     * a refusal, and refusing after a `clear` would leave a half-filled list --
     * the `AddNode` trap. */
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

    /* **The row that was chosen stays chosen, while there still is one.** A
     * `ComboBox` keeps its `Index` through new `Items` and a `ListBox` dropped
     * it to -1, so a list's rows edited in the designer (the property grid's
     * list editor) lost the `Index` the form declared. Put back quietly: the
     * setter raises nothing, and the chosen row is where it was. */
    GtkListBoxRow *had = listbox_first_selected(w);
    int            was = had ? gtk_list_box_row_get_index(had) : -1;

    listbox_clear(w);
    for (guint i = 0; i < keep->len; i++)
        listbox_append(w, g_ptr_array_index(keep, i), NULL);
    g_ptr_array_free(keep, TRUE);

    GtkListBoxRow *again = was >= 0
        ? gtk_list_box_get_row_at_index(GTK_LIST_BOX(w->inner), was) : NULL;
    if (again) {
        g_signal_handlers_block_by_func(w->inner, on_row_selected, w);
        g_signal_handlers_block_by_func(w->inner, on_rows_changed, w);
        gtk_list_box_select_row(GTK_LIST_BOX(w->inner), again);
        g_signal_handlers_unblock_by_func(w->inner, on_rows_changed, w);
        g_signal_handlers_unblock_by_func(w->inner, on_row_selected, w);

        /* And the reader's place with it, when the focus was in the list. */
        GtkRoot *root = gtk_widget_get_root(w->inner);
        if (root && gtk_root_get_focus(root) == w->inner)
            gtk_widget_grab_focus(GTK_WIDGET(again));
    }
    return JS_UNDEFINED;
}

/*
 * The first selected row, whatever the selection mode.  Walked by index rather
 * than asked of GTK, because in multiple mode `gtk_list_box_get_selected_row` is
 * the row last touched: NULL after a `select_all`, and a row no longer selected
 * after an `unselect_row`.
 */
static GtkListBoxRow *listbox_first_selected(BtaWidget *w)
{
    int n = listbox_count(w);

    for (int i = 0; i < n; i++) {
        GtkListBoxRow *row = gtk_list_box_get_row_at_index(GTK_LIST_BOX(w->inner), i);
        if (row && gtk_list_box_row_is_selected(row))
            return row;
    }
    return NULL;
}

/*
 * Selects a row **and only that one**, which is what an assignment says
 * (`Index`, `Key`): with several allowed `gtk_list_box_select_row` adds it to
 * the others, and that is `Select(index)`. The others go quietly first, so the
 * program hears one `Select`, with the selection already made -- and none when
 * the row was the only one selected to begin with.
 */
void bta_list_box_select_only(GtkListBox *box, GtkListBoxRow *row)
{
    if (gtk_list_box_get_selection_mode(box) == GTK_SELECTION_MULTIPLE) {
        GList *rows  = gtk_list_box_get_selected_rows(box);
        bool   alone = rows && !rows->next && rows->data == row;

        g_list_free(rows);
        if (alone)
            return;

        guint one  = g_signal_lookup("row-selected", GTK_TYPE_LIST_BOX);
        guint many = g_signal_lookup("selected-rows-changed", GTK_TYPE_LIST_BOX);

        g_signal_handlers_block_matched(box, G_SIGNAL_MATCH_ID, one, 0,
                                        NULL, NULL, NULL);
        g_signal_handlers_block_matched(box, G_SIGNAL_MATCH_ID, many, 0,
                                        NULL, NULL, NULL);
        gtk_list_box_unselect_all(box);
        g_signal_handlers_unblock_matched(box, G_SIGNAL_MATCH_ID, many, 0,
                                          NULL, NULL, NULL);
        g_signal_handlers_unblock_matched(box, G_SIGNAL_MATCH_ID, one, 0,
                                          NULL, NULL, NULL);
    }
    gtk_list_box_select_row(box, row);
}

static JSValue listbox_get_index(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    GtkListBoxRow *row = listbox_first_selected(w);
    return JS_NewInt32(ctx, row ? gtk_list_box_row_get_index(row) : -1);
}

static JSValue listbox_set_index(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int32_t i;
    if (!bta_to_int(ctx, val, "Index", &i))
        return JS_EXCEPTION;

    /* A row that is not there is no row, as in a RowList and a TableView: the
     * one selected before is not what was asked for. */
    GtkListBoxRow *row = i < 0 ? NULL
                       : gtk_list_box_get_row_at_index(GTK_LIST_BOX(w->inner), i);
    if (row)
        bta_list_box_select_only(GTK_LIST_BOX(w->inner), row);
    else
        gtk_list_box_unselect_all(GTK_LIST_BOX(w->inner));
    return JS_UNDEFINED;
}

static JSValue listbox_get_text(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *t = row_text(listbox_first_selected(w));
    return JS_NewString(ctx, t ? t : "");
}

/* ------------------------------------------------- ListBox: more than one */

static JSValue listbox_get_multi(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    return JS_NewBool(ctx, gtk_list_box_get_selection_mode(GTK_LIST_BOX(w->inner))
                               == GTK_SELECTION_MULTIPLE);
}

static JSValue listbox_set_multi(JSContext *ctx, JSValueConst this_val,
                                 JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int b = JS_ToBool(ctx, val);
    if (b < 0)
        return JS_EXCEPTION;

    /* Not NONE for the off case: a list nobody can select in is a different
     * control, and Index would stop answering. */
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(w->inner),
                                   b ? GTK_SELECTION_MULTIPLE
                                     : GTK_SELECTION_SINGLE);
    return JS_UNDEFINED;
}

/*
 * Which rows are selected, ascending.  Read-only on purpose: what is selected is
 * a fact about the moment and not part of the design, and a setter would have the
 * serialiser write it into the `.form`.  `Select` and `Deselect` are how it
 * changes -- one row at a time, the way a user changes it.
 */
static JSValue listbox_get_selection(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    JSValue arr = JS_NewArray(ctx);
    int     n   = listbox_count(w);
    uint32_t k  = 0;

    for (int i = 0; i < n; i++) {
        GtkListBoxRow *row = gtk_list_box_get_row_at_index(GTK_LIST_BOX(w->inner), i);
        if (row && gtk_list_box_row_is_selected(row))
            JS_SetPropertyUint32(ctx, arr, k++, JS_NewInt32(ctx, i));
    }
    return arr;
}

enum { LB_SELECT, LB_DESELECT };

static JSValue listbox_select_one(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv, int magic)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int32_t i;
    if (argc < 1)
        return JS_ThrowTypeError(ctx,
            "Select(index)/Deselect(index) needs a row index");
    if (!bta_to_int(ctx, argv[0], "Select", &i))
        return JS_EXCEPTION;        /* it threw on the way; that stands */

    GtkListBoxRow *row = gtk_list_box_get_row_at_index(GTK_LIST_BOX(w->inner), i);
    if (!row)
        return JS_NewBool(ctx, false);      /* no such row: not an error */

    if (magic == LB_SELECT)
        gtk_list_box_select_row(GTK_LIST_BOX(w->inner), row);
    else
        gtk_list_box_unselect_row(GTK_LIST_BOX(w->inner), row);
    return JS_NewBool(ctx, true);
}

/* Everything, or nothing.  Selecting all of a single-selection list would be one
 * row, so it says so instead of doing something surprising. */
static JSValue listbox_select_all(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    GtkListBox *lb = GTK_LIST_BOX(w->inner);
    if (gtk_list_box_get_selection_mode(lb) != GTK_SELECTION_MULTIPLE)
        return JS_ThrowTypeError(ctx, "SelectAll needs MultiSelect");

    gtk_list_box_select_all(lb);
    return JS_UNDEFINED;
}

static JSValue listbox_deselect_all(JSContext *ctx, JSValueConst this_val,
                                    int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    gtk_list_box_unselect_all(GTK_LIST_BOX(w->inner));
    return JS_UNDEFINED;
}

static JSValue listbox_get_count(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewInt32(ctx, listbox_count(w));
}

static JSValue listbox_add(JSContext *ctx, JSValueConst this_val,
                           int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    /* QuickJS pads `argv` to the declared arity, so `Add()` arrives as
     * `argc == 1` with `undefined` -- and used to append the text
     * "undefined". */
    if (argc < 1 || JS_IsUndefined(argv[0]) || JS_IsNull(argv[0]))
        return JS_ThrowTypeError(ctx, "Add(text, [key]) needs the text");

    const char *s = JS_ToCString(ctx, argv[0]);
    if (!s)
        return JS_EXCEPTION;

    const char *key = NULL;
    if (argc > 1 && !JS_IsUndefined(argv[1]) && !JS_IsNull(argv[1])) {
        key = JS_ToCString(ctx, argv[1]);
        if (!key) {
            JS_FreeCString(ctx, s);
            return JS_EXCEPTION;
        }
    }

    listbox_append(w, s, key);
    JS_FreeCString(ctx, key);
    JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}

static GtkListBoxRow *listbox_row_by_key(BtaWidget *w, const char *key)
{
    int n = listbox_count(w);

    for (int i = 0; i < n; i++) {
        GtkListBoxRow *row = gtk_list_box_get_row_at_index(GTK_LIST_BOX(w->inner), i);
        const char *k = row ? g_object_get_data(G_OBJECT(row), LISTBOX_ROW_KEY) : NULL;

        if (k && !strcmp(k, key))
            return row;
    }
    return NULL;
}

/*
 * `Key` -- the selected row's key, and assigning selects the row it belongs to.
 * `""` clears the selection, and a key nothing has is a `RangeError`, the same
 * bargain `TreeView.Key` makes.
 */
static JSValue listbox_get_key(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    GtkListBoxRow *row = listbox_first_selected(w);
    const char    *k   = row ? g_object_get_data(G_OBJECT(row), LISTBOX_ROW_KEY) : NULL;

    return JS_NewString(ctx, k ? k : "");
}

static JSValue listbox_set_key(JSContext *ctx, JSValueConst this_val,
                               JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *key = JS_ToCString(ctx, val);
    if (!key)
        return JS_EXCEPTION;

    if (!*key) {
        gtk_list_box_unselect_all(GTK_LIST_BOX(w->inner));
        JS_FreeCString(ctx, key);
        return JS_UNDEFINED;
    }

    GtkListBoxRow *row = listbox_row_by_key(w, key);
    if (!row) {
        JSValue e = JS_ThrowRangeError(ctx, "Key: there is no row with the key '%s'",
                                       key);
        JS_FreeCString(ctx, key);
        return e;
    }

    bta_list_box_select_only(GTK_LIST_BOX(w->inner), row);
    JS_FreeCString(ctx, key);
    return JS_UNDEFINED;
}

/* `KeyAt(index)` -- one row's key without selecting it. */
static JSValue listbox_key_at(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "KeyAt(index) needs a row index");

    int32_t i;
    if (!bta_to_int(ctx, argv[0], "KeyAt", &i))
        return JS_EXCEPTION;
    if (i < 0 || i >= listbox_count(w))
        return JS_ThrowRangeError(ctx, "KeyAt: there is no row %d", i);

    GtkListBoxRow *row = gtk_list_box_get_row_at_index(GTK_LIST_BOX(w->inner), i);
    const char    *k   = row ? g_object_get_data(G_OBJECT(row), LISTBOX_ROW_KEY) : NULL;

    return JS_NewString(ctx, k ? k : "");
}

static JSValue listbox_clear_js(JSContext *ctx, JSValueConst this_val,
                                int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    listbox_clear(w);
    return JS_UNDEFINED;
}

static JSValue listbox_remove(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int32_t i;
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "RemoveRow(index) needs a row index");
    if (!bta_to_int(ctx, argv[0], "RemoveRow", &i))
        return JS_EXCEPTION;

    GtkListBoxRow *row = gtk_list_box_get_row_at_index(GTK_LIST_BOX(w->inner), i);
    if (!row)
        return JS_ThrowRangeError(ctx, "RemoveRow: there is no row %d", i);

    bta_list_box_row_leaving(GTK_LIST_BOX(w->inner), GTK_WIDGET(row));
    gtk_list_box_remove(GTK_LIST_BOX(w->inner), GTK_WIDGET(row));
    return JS_UNDEFINED;
}

/*
 * `SetText(index, text)` -- one row's words, in place.
 *
 * A `ListBox` had `Items` and no way to change one of them, so a program that
 * renamed a row read the whole list back, changed the string and wrote it
 * again -- with the selection and the scroll lost on the way.
 */
static JSValue listbox_set_text(JSContext *ctx, JSValueConst this_val,
                                int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    if (argc < 2)
        return JS_ThrowTypeError(ctx, "SetText(index, text) needs a row and the text");

    int32_t i;
    if (!bta_to_int(ctx, argv[0], "SetText", &i))
        return JS_EXCEPTION;

    if (JS_IsUndefined(argv[1]) || JS_IsNull(argv[1]))
        return JS_ThrowTypeError(ctx, "SetText(index, text) needs the text");
    const char *s = JS_ToCString(ctx, argv[1]);
    if (!s)
        return JS_EXCEPTION;

    GtkListBoxRow *row = gtk_list_box_get_row_at_index(GTK_LIST_BOX(w->inner), i);
    if (!row) {
        JS_FreeCString(ctx, s);
        return JS_ThrowRangeError(ctx, "SetText: there is no row %d", i);
    }

    GtkWidget *label = gtk_list_box_row_get_child(GTK_LIST_BOX_ROW(row));
    if (GTK_IS_LABEL(label))
        gtk_label_set_text(GTK_LABEL(label), s);
    JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}

/*
 * `Reveal(index)` -- bring that row into view, which is what selecting from
 * code does not do and what a list built from a search result needs.
 */
static JSValue listbox_reveal(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int32_t i;
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "Reveal(index) needs a row index");
    if (!bta_to_int(ctx, argv[0], "Reveal", &i))
        return JS_EXCEPTION;

    GtkListBoxRow *row = gtk_list_box_get_row_at_index(GTK_LIST_BOX(w->inner), i);
    if (!row)
        return JS_NewBool(ctx, false);      /* no such row: not an error */

    bta_widget_reveal(GTK_WIDGET(row));
    return JS_NewBool(ctx, true);
}

/*
 * Selects a row -- alone, or `Index` would name another in the handler -- and
 * raises `row-activated` for it, if it is still there: the `Select` in between
 * is the program's, and one that empties or refills the list -- or deletes it
 * -- has taken the row away.
 */
bool bta_list_box_choose(GtkListBox *box, GtkListBoxRow *row)
{
    g_object_ref(box);
    g_object_ref(row);
    bta_list_box_select_only(box, row);

    bool there = gtk_widget_get_parent(GTK_WIDGET(row)) == GTK_WIDGET(box);

    if (there)
        g_signal_emit_by_name(box, "row-activated", row);
    g_object_unref(row);
    g_object_unref(box);
    return there;
}

/*
 * Asked of the keyboard and not of an event, because the signals that say a row
 * was activated carry none. Return with either held is no activation in GTK's
 * lists, so with one down it is the pointer's.
 */
bool bta_selection_extending(GtkWidget *at)
{
    GdkSeat   *seat = gdk_display_get_default_seat(gtk_widget_get_display(at));
    GdkDevice *keys = seat ? gdk_seat_get_keyboard(seat) : NULL;

    return keys && (gdk_device_get_modifier_state(keys) &
                    (GDK_CONTROL_MASK | GDK_SHIFT_MASK));
}

/*
 * `Activate` carries no row and the handler asks `Index`, which is the first one
 * selected: Enter with several activated the row under GTK's cursor and `Index`
 * named another. So the row activated is left the only one, as a double click
 * leaves it -- but not under Ctrl or Shift, where the reader is adding rows. The
 * `Select` in between is the program's, and one that takes the row away, or
 * chooses another, has given the gesture up.
 */
void bta_list_box_activated(BtaWidget *w, GtkListBox *box, GtkListBoxRow *row)
{
    if (gtk_list_box_get_selection_mode(box) != GTK_SELECTION_MULTIPLE ||
        bta_selection_extending(GTK_WIDGET(box))) {
        bta_emit(w, "Activate", 0, NULL);
        return;
    }

    JSContext *ctx  = w->ctx;
    JSValue    self = JS_DupValue(ctx, w->self);

    g_object_ref(box);
    g_object_ref(row);
    bta_list_box_select_only(box, row);
    if (w->inner == GTK_WIDGET(box) &&
        gtk_widget_get_parent(GTK_WIDGET(row)) == GTK_WIDGET(box) &&
        gtk_list_box_row_is_selected(row))
        bta_emit(w, "Activate", 0, NULL);
    g_object_unref(row);
    g_object_unref(box);
    JS_FreeValue(ctx, self);
}

/*
 * Choosing a row from code, the way `Button.Click()` presses a button: what the
 * user's double click does, without one. A program that has just written the row
 * it wants selected should be able to say "and this is the one" in the same
 * sentence -- and it is what lets the event be tested at all, since a signal
 * nothing can raise is a signal nothing can check.
 *
 * Without an argument it is the row that is already current, which is what Enter
 * does on a list somebody has arrowed down.
 */
static JSValue listbox_activate(JSContext *ctx, JSValueConst this_val,
                                int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int index;
    if (argc > 0 && !JS_IsUndefined(argv[0])) {
        if (!bta_to_int(ctx, argv[0], "Activate", &index))
            return JS_EXCEPTION;
    } else {
        GtkListBoxRow *at = listbox_first_selected(w);
        index = at ? gtk_list_box_row_get_index(at) : -1;
    }

    GtkListBoxRow *row = index >= 0
        ? gtk_list_box_get_row_at_index(GTK_LIST_BOX(w->inner), index) : NULL;

    /* Nothing there is nothing to choose, and not an error: a list one has not
     * selected in yet is an ordinary state -- so it answers `false`, the same
     * answer `Select` gives. */
    if (!row)
        return JS_NewBool(ctx, false);

    /*
     * Selected first, because that is what the double click did: `Activate`
     * carries no row of its own -- `TreeView`'s does not either -- so the
     * handler asks the list which one, and the list has to already know.
     */
    return JS_NewBool(ctx, bta_list_box_choose(GTK_LIST_BOX(w->inner), row));
}

static const JSCFunctionListEntry listbox_props[] = {
    /* Items -> string[]
     *   the whole list, as an array of strings. Assigning replaces every row
     *   at once, keeping the chosen row's `Index` while the new list has one
     *   there; reading gives the rows as they are now. **Translated** — a
     *   list declared in a `.form` goes through the catalogue
     */
    JS_CGETSET_DEF("Items", listbox_get_items, listbox_set_items),
    /* Index -> number
     *   the selected row, `-1` for none, and for an index
     *   no row answers to. Assigning selects it alone — and
     *   **raises `Select`**. With several selected it is the first of them, and
     *   `Select(index)` is what adds one. Default `-1`
     */
    JS_CGETSET_DEF("Index", listbox_get_index, listbox_set_index),
    /* Text
     *   the words of the selected row, `""` when there is no selection
     */
    JS_CGETSET_DEF("Text",  listbox_get_text,  NULL),
    /* Count
     *   how many rows there are
     */
    JS_CGETSET_DEF("Count", listbox_get_count, NULL),
    /* MultiSelect -> boolean
     *   more than one row at a time
     */
    JS_CGETSET_DEF("MultiSelect", listbox_get_multi,     listbox_set_multi),
    /* Selection
     *   every selected row, as an array of indices in order
     */
    JS_CGETSET_DEF("Selection",   listbox_get_selection, NULL),
    /* Key -> string
     *   the selected row's key, `""` for none; assigning selects the row it
     *   belongs to, alone; `""` clears the selection, and a key nothing has is a
     *   `RangeError`. **Compare `Key`, never `Text`** — the words are prose
     *   and a translated build answers in another language
     */
    JS_CGETSET_DEF("Key",         listbox_get_key,       listbox_set_key),
    /* ActivateOnSingleClick -> boolean
     *   raise `Activate` on one click instead of two. Default `false`
     */
    JS_CGETSET_DEF("ActivateOnSingleClick",
                   listbox_get_single, listbox_set_single),
    /* Homogeneous -> boolean
     *   every row the same height, the tallest one's. Rows keep their content
     *   and their own requests; this is the size group GTK has no list
     *   property for. Default `false`
     */
    JS_CGETSET_DEF("Homogeneous",
                   listbox_get_homogeneous, listbox_set_homogeneous),
    /* Add(text, [key])
     *   one row at the end, which is what a list being filled a row at a time
     *   wants. `key` is the application's own name for it
     */
    JS_CFUNC_DEF("Add",    2, listbox_add),
    /* Header(index, [text], [style])
     *   the band above that row, or `""` when it has none. Assigning text
     *   makes it a header GTK lays out across the list, **outside the rows
     *   `Count` numbers and the selection can reach**; `style` is one or more
     *   CSS classes, like `Style`, and `""` takes it away. A header is not a
     *   row: it does not change an index, and it goes when its row does
     */
    JS_CFUNC_DEF("Header", 3, listbox_header),
    /* KeyAt(index)
     *   that row's key, without selecting it. **`RangeError`** when there is
     *   no such row
     */
    JS_CFUNC_DEF("KeyAt",  1, listbox_key_at),
    /* Clear()
     *   empties it
     */
    JS_CFUNC_DEF("Clear",  0, listbox_clear_js),
    /* RemoveRow(index)
     *   takes that row out. **`RangeError`** when there is no such row
     */
    JS_CFUNC_DEF("RemoveRow", 1, listbox_remove),
    /* SetText(index, text)
     *   renames one in place, leaving the selection and the scroll where they
     *   are. **Translated**; **`RangeError`** when there is no such row
     */
    JS_CFUNC_DEF("SetText",   2, listbox_set_text),
    /* Reveal(index)
     *   brings that row into view with the least scrolling it takes, and
     *   answers whether there was one
     */
    JS_CFUNC_DEF("Reveal",    1, listbox_reveal),
    /* Select(index)
     *   selects that row, leaving the others where several are allowed
     */
    JS_CFUNC_MAGIC_DEF("Select",   1, listbox_select_one, LB_SELECT),
    /* Deselect(index)
     *   unselects it
     */
    JS_CFUNC_MAGIC_DEF("Deselect", 1, listbox_select_one, LB_DESELECT),
    /* Activate([index])
     *   raises `Activate` for that row, as a double click would, and leaves it
     *   the only one selected; the row `Index` answers with no argument.
     *   Answers whether there was one
     */
    JS_CFUNC_DEF("Activate", 1, listbox_activate),
    /* SelectAll()
     *   with `MultiSelect`
     */
    JS_CFUNC_DEF("SelectAll",   0, listbox_select_all),
    /* DeselectAll()
     *   selects nothing
     */
    JS_CFUNC_DEF("DeselectAll", 0, listbox_deselect_all),
};

/* -------------------------------------------------------------- ComboBox */

/*
 * A GtkDropDown over a GtkStringList: one choice out of a closed list.  The
 * list is the model, so Items is the whole state and Index/Text are views over
 * the selection -- the same shape as ListBox, which is what makes the two
 * interchangeable in a form.
 *
 * Unlike a ListBox it is never left showing nothing: GTK keeps one item
 * selected as long as there is one, so Index is -1 only while the list is
 * empty, and Text refuses a value the list does not have instead of quietly
 * showing a different one.
 *
 * `AllowEmpty` is the opt-in for a field that is optional: the drop-down may
 * then show nothing, and `Index = -1`, `Text = ""` and `Key = ""` say so.  GTK
 * cannot do that by itself -- GtkDropDown owns a GtkSingleSelection with
 * autoselect on, which ignores GTK_INVALID_LIST_POSITION, and exposes nothing
 * to turn it off (measured: `Index = -1` stayed where it was).  So an
 * `AllowEmpty` combo carries a **sentinel row of "" at position 0** of the
 * model, which is what "nothing chosen" is.  Every door below reads the model
 * through `combo_off`, so the program never sees the sentinel: `Count`, `Items`
 * and `Index` count the rows it put there.  The drop-down's list shows it as a
 * blank first line, which is also how a person undoes a choice.
 */
static int combo_selected(BtaWidget *w);

static void on_combo_selected(GObject *obj, GParamSpec *pspec, gpointer user_data)
{
    bta_change_signal(user_data, "Select", combo_selected(user_data));
}

/* The end of every verb that touches the model or the choice. */
static void combo_settle(BtaWidget *w)
{
    bta_change_settle(w, "Select", combo_selected(w));
}

static void combo_choose(BtaWidget *w, guint row)
{
    gtk_drop_down_set_selected(GTK_DROP_DOWN(w->gtk), row);
    combo_settle(w);
}

static void build_combobox(BtaWidget *w)
{
    /* gtk_drop_down_new() takes the model; with a GtkStringList and no factory
     * of our own it installs the default one, which renders the strings. */
    w->gtk = gtk_drop_down_new(G_LIST_MODEL(gtk_string_list_new(NULL)), NULL);
    g_signal_connect(w->gtk, "notify::selected", G_CALLBACK(on_combo_selected), w);
}

static GtkStringList *combo_model(BtaWidget *w)
{
    return GTK_STRING_LIST(gtk_drop_down_get_model(GTK_DROP_DOWN(w->gtk)));
}

#define COMBO_EMPTY_KEY "bta-combo-allow-empty"

static gboolean combo_allows_empty(BtaWidget *w)
{
    return g_object_get_data(G_OBJECT(w->gtk), COMBO_EMPTY_KEY) != NULL;
}

/* How many rows of the model are ours and not the program's: 1 with the
 * sentinel, 0 without. */
static guint combo_off(BtaWidget *w)
{
    return combo_allows_empty(w) ? 1 : 0;
}

/* The model's selection as the program counts it: -1 for nothing chosen, which
 * is the sentinel on an `AllowEmpty` combo and no rows at all otherwise. */
static int combo_selected(BtaWidget *w)
{
    guint sel = gtk_drop_down_get_selected(GTK_DROP_DOWN(w->gtk));
    guint off = combo_off(w);

    return (sel == GTK_INVALID_LIST_POSITION || sel < off) ? -1 : (int)(sel - off);
}

/* Brackets a mutation that may take the chosen row away, on an `AllowEmpty`
 * combo: GTK's auto-select moves the choice to a neighbour, and the program
 * should hear one Select, for the net change, with nothing chosen when the
 * row it had chosen is gone. */
static gboolean combo_quiet_begin(BtaWidget *w, int *prev)
{
    if (!combo_allows_empty(w))
        return FALSE;
    *prev = combo_selected(w);
    g_signal_handlers_block_by_func(w->gtk, on_combo_selected, w);
    return TRUE;
}

/* `clear`: the row that was chosen is gone, so choose the sentinel. */
static void combo_quiet_end(BtaWidget *w, gboolean quiet, int prev, gboolean clear)
{
    if (!quiet)
        return;
    if (clear)
        gtk_drop_down_set_selected(GTK_DROP_DOWN(w->gtk), 0);
    g_signal_handlers_unblock_by_func(w->gtk, on_combo_selected, w);
    if (combo_selected(w) != prev)
        bta_change_raise(w, "Select", combo_selected(w));
}

/* The parallel array of keys; defined below, beside the four doors that keep it
 * in step with the model. */
static GPtrArray *combo_keys(BtaWidget *w);

/* The program's rows: the model's, less the sentinel. */
static guint combo_count(BtaWidget *w)
{
    return g_list_model_get_n_items(G_LIST_MODEL(combo_model(w))) - combo_off(w);
}

/* One of the program's rows by its own index. */
static const char *combo_row(BtaWidget *w, guint i)
{
    return gtk_string_list_get_string(combo_model(w), i + combo_off(w));
}

static JSValue combo_get_items(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    JSValue arr = JS_NewArray(ctx);
    guint   n   = combo_count(w);
    for (guint i = 0; i < n; i++) {
        const char *s = combo_row(w, i);
        JS_SetPropertyUint32(ctx, arr, i, JS_NewString(ctx, s ? s : ""));
    }
    return arr;
}

static JSValue combo_set_items(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    if (!JS_IsArray(val))
        return JS_ThrowTypeError(ctx, "Items expects an array");

    JSValue  lenv = JS_GetPropertyStr(ctx, val, "length");
    uint32_t n    = 0;
    JS_ToUint32(ctx, &n, lenv);
    JS_FreeValue(ctx, lenv);

    /* Build the whole strv first: splicing it in one call means one selection
     * change, so a handler never sees a half-filled list. */
    guint  off  = combo_off(w);
    char **strv = g_new0(char *, n + off + 1);
    if (off)
        strv[0] = g_strdup("");
    for (uint32_t i = 0; i < n; i++) {
        JSValue     e = JS_GetPropertyUint32(ctx, val, i);
        const char *s = JS_ToCString(ctx, e);

        if (!s) {
            JS_FreeValue(ctx, e);
            g_strfreev(strv);          /* zeroed, so it stops at the first NULL */
            return JS_EXCEPTION;       /* it threw on the way; that stands */
        }
        strv[i + off] = g_strdup(s);
        JS_FreeCString(ctx, s);
        JS_FreeValue(ctx, e);
    }

    /* One splice, not a clear plus n appends: the selection then moves once,
     * so a Select handler never sees a half-filled list. */
    int      prev;
    gboolean quiet = combo_quiet_begin(w, &prev);

    /* The keys are a parallel array and this is one of the four doors that
     * changes the model: a list assigned as strings has no keys. Emptied first,
     * since a resize alone keeps the old ones on the new rows, and before the
     * model, whose `Select` may read `Key`. */
    g_ptr_array_set_size(combo_keys(w), 0);
    g_ptr_array_set_size(combo_keys(w), n);
    gtk_string_list_splice(combo_model(w), 0,
                           g_list_model_get_n_items(G_LIST_MODEL(combo_model(w))),
                           (const char *const *)strv);
    g_strfreev(strv);
    combo_quiet_end(w, quiet, prev, TRUE);
    combo_settle(w);
    return JS_UNDEFINED;
}

static JSValue combo_get_index(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    return JS_NewInt32(ctx, combo_selected(w));
}

static JSValue combo_set_index(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int32_t i;
    if (!bta_to_int(ctx, val, "Index", &i))
        return JS_EXCEPTION;

    /* -1 clears only where the combo says it may be empty; otherwise, like an
     * index out of range, it moves nothing: a drop-down always shows a row. */
    if (i == -1 && combo_allows_empty(w))
        combo_choose(w, 0);
    else if (i >= 0 && (guint)i < combo_count(w))
        combo_choose(w, (guint)i + combo_off(w));
    return JS_UNDEFINED;
}

static JSValue combo_get_text(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int sel = combo_selected(w);
    if (sel < 0)
        return JS_NewString(ctx, "");

    const char *s = combo_row(w, (guint)sel);
    return JS_NewString(ctx, s ? s : "");
}

/*
 * Setting Text picks the matching item.  A value that is not in the list is an
 * error rather than a no-op, because the alternative is a control that reads
 * back something other than what was just assigned to it.  In a .form the
 * items have to come first; the serialiser writes them in that order.
 */
static JSValue combo_set_text(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *s = JS_ToCString(ctx, val);
    if (!s)
        return JS_EXCEPTION;

    if (!*s && combo_allows_empty(w)) {
        combo_choose(w, 0);
        JS_FreeCString(ctx, s);
        return JS_UNDEFINED;
    }

    guint found = GTK_INVALID_LIST_POSITION;
    guint n     = combo_count(w);
    for (guint i = 0; i < n && found == GTK_INVALID_LIST_POSITION; i++) {
        const char *item = combo_row(w, i);
        if (item && !strcmp(item, s))
            found = i;
    }

    if (found == GTK_INVALID_LIST_POSITION && (n > 0 || *s)) {
        JSValue e = JS_ThrowRangeError(ctx, "'%s' is not one of %s's items", s,
                                       w->name ? w->name : "the combo");
        JS_FreeCString(ctx, s);
        return e;
    }
    if (found != GTK_INVALID_LIST_POSITION)
        combo_choose(w, found + combo_off(w));

    JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}

static JSValue combo_get_count(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewInt32(ctx, (int)combo_count(w));
}

/*
 * The keys, one per row, beside a model that can only hold strings.
 *
 * `GtkStringList` has no place for an application's own name for a row, so the
 * keys are a parallel array -- and **every mutation of the model has to touch
 * it**: `Items`, `Add`, `RemoveRow` and `Clear` are the four doors, and a
 * fifth added later without a line here is a key that answers for the wrong
 * row. It dies with the widget.
 */
#define COMBO_KEYS_KEY "bta-combo-keys"

static GPtrArray *combo_keys(BtaWidget *w)
{
    GPtrArray *keys = g_object_get_data(G_OBJECT(w->gtk), COMBO_KEYS_KEY);

    if (!keys) {
        keys = g_ptr_array_new_with_free_func(g_free);
        g_object_set_data_full(G_OBJECT(w->gtk), COMBO_KEYS_KEY, keys,
                               (GDestroyNotify)g_ptr_array_unref);
    }
    return keys;
}

static JSValue combo_add(JSContext *ctx, JSValueConst this_val,
                         int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    if (argc < 1 || JS_IsUndefined(argv[0]) || JS_IsNull(argv[0]))
        return JS_ThrowTypeError(ctx, "Add(text, [key]) needs the text");

    const char *s = JS_ToCString(ctx, argv[0]);
    if (!s)
        return JS_EXCEPTION;

    const char *key = NULL;
    if (argc > 1 && !JS_IsUndefined(argv[1]) && !JS_IsNull(argv[1])) {
        key = JS_ToCString(ctx, argv[1]);
        if (!key) {
            JS_FreeCString(ctx, s);
            return JS_EXCEPTION;
        }
    }

    /* The key first: the first row is selected as it arrives, and the `Select`
     * that raises asks for `Key`. */
    g_ptr_array_add(combo_keys(w), key ? g_strdup(key) : NULL);
    gtk_string_list_append(combo_model(w), s);

    JS_FreeCString(ctx, key);
    JS_FreeCString(ctx, s);
    combo_settle(w);
    return JS_UNDEFINED;
}

/* `Key` -- the selected row's key, and assigning selects the row it belongs to. */
static JSValue combo_get_key(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int sel = combo_selected(w);
    if (sel < 0)
        return JS_NewString(ctx, "");

    GPtrArray *keys = combo_keys(w);
    const char *k = (guint)sel < keys->len ? g_ptr_array_index(keys, sel) : NULL;

    return JS_NewString(ctx, k ? k : "");
}

static JSValue combo_set_key(JSContext *ctx, JSValueConst this_val,
                             JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *key = JS_ToCString(ctx, val);
    if (!key)
        return JS_EXCEPTION;

    /* An empty key is not an empty selection: a drop-down with items always has
     * one chosen, which is what `gtk_drop_down_set_autoselect`'s default means.
     * The same answer `Index = -1` gives: it moves nothing. */
    if (!*key) {
        if (combo_allows_empty(w))
            combo_choose(w, 0);
        JS_FreeCString(ctx, key);
        return JS_UNDEFINED;
    }

    GPtrArray *keys = combo_keys(w);

    for (guint i = 0; i < keys->len; i++) {
        const char *k = g_ptr_array_index(keys, i);

        if (k && !strcmp(k, key)) {
            combo_choose(w, i + combo_off(w));
            JS_FreeCString(ctx, key);
            return JS_UNDEFINED;
        }
    }

    JSValue e = JS_ThrowRangeError(ctx, "Key: there is no row with the key '%s'",
                                   key);
    JS_FreeCString(ctx, key);
    return e;
}

/* `KeyAt(index)` -- one row's key without selecting it. */
static JSValue combo_key_at(JSContext *ctx, JSValueConst this_val,
                            int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "KeyAt(index) needs a row index");

    int32_t i;
    if (!bta_to_int(ctx, argv[0], "KeyAt", &i))
        return JS_EXCEPTION;
    if (i < 0 || (guint)i >= combo_count(w))
        return JS_ThrowRangeError(ctx, "KeyAt: there is no row %d", i);

    GPtrArray *keys = combo_keys(w);
    const char *k = g_ptr_array_index(keys, (guint)i);

    return JS_NewString(ctx, k ? k : "");
}

/*
 * `RemoveRow(index)` and `SetText(index, text)` -- the two item verbs a
 * `ComboBox` was missing, and the reason a program ended up comparing
 * translated strings to find the row it wanted.
 */
static JSValue combo_remove(JSContext *ctx, JSValueConst this_val,
                            int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "RemoveRow(index) needs a row index");

    int32_t i;
    if (!bta_to_int(ctx, argv[0], "RemoveRow", &i))
        return JS_EXCEPTION;
    if (i < 0 || (guint)i >= combo_count(w))
        return JS_ThrowRangeError(ctx, "RemoveRow: there is no row %d", i);

    int      prev;
    gboolean quiet = combo_quiet_begin(w, &prev);

    /* The key goes first: a `Select` raised by the splice (or by
     * `combo_quiet_end`) reads `Key`, and the array has to be the model's shape
     * by then -- after the splice, a handler asking for the row that moved up
     * read the key of the row that was removed. */
    g_ptr_array_remove_index(combo_keys(w), (guint)i);
    gtk_string_list_splice(combo_model(w), (guint)i + combo_off(w), 1, NULL);
    combo_quiet_end(w, quiet, prev, prev == i);
    combo_settle(w);
    return JS_UNDEFINED;
}

static JSValue combo_set_row_text(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    if (argc < 2)
        return JS_ThrowTypeError(ctx, "SetText(index, text) needs a row and the text");

    int32_t i;
    if (!bta_to_int(ctx, argv[0], "SetText", &i))
        return JS_EXCEPTION;

    if (JS_IsUndefined(argv[1]) || JS_IsNull(argv[1]))
        return JS_ThrowTypeError(ctx, "SetText(index, text) needs the text");
    const char *s = JS_ToCString(ctx, argv[1]);
    if (!s)
        return JS_EXCEPTION;

    if (i < 0 || (guint)i >= combo_count(w)) {
        JS_FreeCString(ctx, s);
        return JS_ThrowRangeError(ctx, "SetText: there is no row %d", i);
    }

    /* `splice` copies what it is handed, so the borrowed string is enough. */
    const char *one[2] = { s, NULL };

    gtk_string_list_splice(combo_model(w), (guint)i + combo_off(w), 1, one);
    JS_FreeCString(ctx, s);
    combo_settle(w);
    return JS_UNDEFINED;
}

static JSValue combo_clear(JSContext *ctx, JSValueConst this_val,
                           int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    /* The sentinel stays, and is what is chosen. */
    gtk_string_list_splice(combo_model(w), combo_off(w), combo_count(w), NULL);
    g_ptr_array_set_size(combo_keys(w), 0);
    combo_settle(w);
    return JS_UNDEFINED;
}

static JSValue combo_get_allow_empty(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewBool(ctx, combo_allows_empty(w));
}

static JSValue combo_set_allow_empty(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int b = JS_ToBool(ctx, val);
    if (b < 0)
        return JS_EXCEPTION;

    if ((b != 0) == combo_allows_empty(w))
        return JS_UNDEFINED;

    /* Putting the sentinel in or taking it out moves the model's positions, not
     * the program's rows, and a setter raises no event: so GTK's notifications
     * are held back, and the choice is carried over by hand. */
    int  chosen = combo_selected(w);
    guint rows  = combo_count(w);

    g_signal_handlers_block_by_func(w->gtk, on_combo_selected, w);
    if (b) {
        gtk_string_list_splice(combo_model(w), 0, 0, (const char *const[]){ "", NULL });
        g_object_set_data(G_OBJECT(w->gtk), COMBO_EMPTY_KEY, GINT_TO_POINTER(1));
        gtk_drop_down_set_selected(GTK_DROP_DOWN(w->gtk), (guint)(chosen + 1));
    } else {
        g_object_set_data(G_OBJECT(w->gtk), COMBO_EMPTY_KEY, NULL);
        gtk_string_list_splice(combo_model(w), 0, 1, NULL);
        /* A list with rows has one chosen, and the first is what a fresh combo
         * would show; with none, there is nothing to choose. */
        if (rows > 0)
            gtk_drop_down_set_selected(GTK_DROP_DOWN(w->gtk), chosen < 0 ? 0 : (guint)chosen);
    }
    g_signal_handlers_unblock_by_func(w->gtk, on_combo_selected, w);
    combo_settle(w);
    return JS_UNDEFINED;
}

static const JSCFunctionListEntry combobox_props[] = {
    /* AllowEmpty -> boolean
     *   `true` lets the drop-down show **nothing chosen**, for a field that is
     *   optional: `Index = -1`, `Text = ""` and `Key = ""` then clear the
     *   choice, `Items` and `Add` leave it empty, and removing the chosen row
     *   empties it. Default `false`, where a drop-down with rows always has
     *   one chosen. Set it before `Items`; a `.form` orders it already
     */
    JS_CGETSET_DEF("AllowEmpty", combo_get_allow_empty, combo_set_allow_empty),
    /* Items -> string[]
     *   the contents, as an array of strings. Assigning replaces every row at
     *   once **and chooses the first one** — a non-empty drop-down always has
     *   something chosen, unless `AllowEmpty` is on, which leaves nothing
     *   chosen. **Translated**: a list declared in a `.form` goes
     *   through the catalogue
     */
    JS_CGETSET_DEF("Items", combo_get_items, combo_set_items),
    /* Key -> string
     *   the selected row's application key; assigning selects the row it
     *   belongs to, and a key nothing has is a `RangeError`. `""` moves
     *   nothing, as `Index = -1` does — a drop-down with items always has one
     *   chosen; with `AllowEmpty` it clears the choice
     */
    JS_CGETSET_DEF("Key",   combo_get_key,   combo_set_key),
    /* Index -> number
     *   which is chosen; `-1` when the list is empty or, with `AllowEmpty`,
     *   when nothing is chosen. Assigning chooses the row; **assigning `-1`
     *   moves nothing** unless `AllowEmpty` is on, because a drop-down with
     *   items always has one chosen (the first, until told otherwise),
     *   and neither does an index no row answers to
     */
    JS_CGETSET_DEF("Index", combo_get_index, combo_set_index),
    /* Text -> string
     *   the chosen row's words, `""` when nothing is. Reading it is reading
     *   the *translated* text. Assigning `""` clears the choice with
     *   `AllowEmpty` on, and is a `RangeError` on a list with rows otherwise
     */
    JS_CGETSET_DEF("Text",  combo_get_text,  combo_set_text),
    /* Count
     *   how many rows there are
     */
    JS_CGETSET_DEF("Count", combo_get_count, NULL),
    /* Add(text, [key])
     *   one more, at the end. `key` is the application's own name for it
     */
    JS_CFUNC_DEF("Add",   2, combo_add),
    /* KeyAt(index)
     *   that row's key, without selecting it. **`RangeError`** when there is
     *   no such row
     */
    JS_CFUNC_DEF("KeyAt", 1, combo_key_at),
    /* RemoveRow(index)
     *   takes that row out. **`RangeError`** when there is no such row
     */
    JS_CFUNC_DEF("RemoveRow", 1, combo_remove),
    /* SetText(index, text)
     *   renames one in place, leaving the selection where it is.
     *   **Translated**; **`RangeError`** when there is no such row
     */
    JS_CFUNC_DEF("SetText",   2, combo_set_row_text),
    /* Clear()
     *   empties it, and nothing is chosen afterwards
     */
    JS_CFUNC_DEF("Clear", 0, combo_clear),
};

/* --------------------------------------------------------------- SpinBox */

static void on_spin_changed(GtkSpinButton *b, gpointer user_data)
{
    bta_change_signal(user_data, "Change",
                      bta_change_double(gtk_spin_button_get_value(b)));
}

static void spin_settle(BtaWidget *w)
{
    bta_change_settle(w, "Change", bta_change_double(
                          gtk_spin_button_get_value(GTK_SPIN_BUTTON(w->gtk))));
}

/*
 * Enter means `Activate` in both fields built on a `GtkSpinButton`, once the
 * value is the one typed.
 *
 * It is the inner text's signal and not `GtkSpinButton::activate`, which stays
 * silent for the Enter that commits a value and waits for a second one -- and
 * is 4.14, over a floor of 4.10.  The spin connected to this one when it was
 * made, so by now it has read the text and said `Change`.
 *
 * **Not when the text was refused**: that Enter puts the old value back, and a
 * form that saves on `Activate` would save it as if it were the new one.
 */
#define SPIN_REFUSED_KEY "bta-spin-refused"

static void spin_refused(GtkSpinButton *spin, bool refused)
{
    g_object_set_data(G_OBJECT(spin), SPIN_REFUSED_KEY, GINT_TO_POINTER(refused));
}

static void on_enter_activate(GtkText *text, gpointer user_data)
{
    BtaWidget *w = user_data;

    /* Taken out of the form by the `Change` that came first. */
    if (!w->gtk || !gtk_widget_get_root(w->gtk))
        return;

    GObject *spin    = G_OBJECT(w->gtk);
    bool     refused = g_object_get_data(spin, SPIN_REFUSED_KEY) != NULL;

    /* A field that is read only reads nothing on Enter: what is noted there is
     * from before. */
    if (refused && gtk_editable_get_editable(GTK_EDITABLE(spin)))
        return;
    bta_emit(w, "Activate", 0, NULL);
}

static void wire_enter(BtaWidget *w)
{
    GtkEditable *text = gtk_editable_get_delegate(GTK_EDITABLE(w->gtk));

    g_signal_connect(text, "activate", G_CALLBACK(on_enter_activate), w);
    bta_widget_watch(w, text);
}

/* What is no number leaves the value it had, as in a DecimalBox: GTK's own
 * reading made it 0.  TRUE and never GTK_INPUT_ERROR; see DecimalBox. */
static gint on_spin_input(GtkSpinButton *spin, gdouble *new_value, gpointer user_data)
{
    char *end = NULL;

    g_strtod(gtk_editable_get_text(GTK_EDITABLE(spin)), &end);

    bool refused = end && *end;

    spin_refused(spin, refused);
    if (!refused)
        return FALSE;                   /* GTK reads it, as it always has */
    *new_value = gtk_spin_button_get_value(spin);
    return TRUE;
}

/*
 * The range is wide by default on purpose: properties are applied in whatever
 * order they appear in the .form, so a narrow starting range would silently
 * clamp a Value set before its Max.  Width comes from width-chars instead of
 * from the range, or a spin that accepts six digits would be drawn six digits
 * wide even when it holds 8.
 */
static void build_spinbox(BtaWidget *w)
{
    w->gtk = gtk_spin_button_new_with_range(-1000000, 1000000, 1);
    gtk_spin_button_set_numeric(GTK_SPIN_BUTTON(w->gtk), TRUE);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(w->gtk), 0);
    gtk_editable_set_width_chars(GTK_EDITABLE(w->gtk), 6);
    gtk_editable_set_max_width_chars(GTK_EDITABLE(w->gtk), 6);

    g_signal_connect(w->gtk, "value-changed", G_CALLBACK(on_spin_changed),  w);
    g_signal_connect(w->gtk, "input",         G_CALLBACK(on_spin_input),    w);
    wire_enter(w);
}

/*
 * Whether a limit or a step is one a `SpinBox` or a `Slider` can have; throws
 * otherwise. GTK keeps the old one for an infinite number, with a critical and
 * nothing said to the program, and takes a step of zero or less, which leaves
 * the arrows dead or backwards. Ten steps are what Page moves, so they have to
 * be a number too.
 */
static bool range_number_ok(JSContext *ctx, const char *name, double v, bool step)
{
    char n[G_ASCII_DTOSTR_BUF_SIZE];

    if (step && v <= 0)
        JS_ThrowRangeError(ctx, "%s: %s is not above zero", name,
                           g_ascii_dtostr(n, sizeof n, v));
    else if (!isfinite(step ? v * 10 : v))
        JS_ThrowRangeError(ctx, "%s: %s is not a finite number", name,
                           isfinite(v) ? g_ascii_dtostr(n, sizeof n, v)
                                       : v > 0 ? "Infinity" : "-Infinity");
    else
        return true;
    return false;
}

enum { SPIN_VALUE, SPIN_MIN, SPIN_MAX, SPIN_STEP, SPIN_DECIMALS };

static JSValue spin_get(JSContext *ctx, JSValueConst this_val, int magic)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    GtkSpinButton *sb = GTK_SPIN_BUTTON(w->gtk);
    double lo, hi, step;

    switch (magic) {
    case SPIN_VALUE: {
        /* Rounded to the digits it displays: GTK snaps the value that way when
         * the user types one, so reading back a value set from code has to
         * agree with reading back the same value typed into the box. */
        double f = pow(10, gtk_spin_button_get_digits(sb));
        return JS_NewFloat64(ctx, round(gtk_spin_button_get_value(sb) * f) / f);
    }
    case SPIN_DECIMALS:
        return JS_NewInt32(ctx, (int)gtk_spin_button_get_digits(sb));
    case SPIN_STEP:
        gtk_spin_button_get_increments(sb, &step, NULL);
        return JS_NewFloat64(ctx, step);
    default:
        gtk_spin_button_get_range(sb, &lo, &hi);
        return JS_NewFloat64(ctx, magic == SPIN_MIN ? lo : hi);
    }
}

static JSValue spin_set(JSContext *ctx, JSValueConst this_val,
                        JSValueConst val, int magic)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    static const char *const NAMES[] = { "Value", "Min", "Max", "Step",
                                         "Decimals" };
    double v;
    if (!bta_to_number(ctx, val,
                       magic >= 0 && magic < (int)G_N_ELEMENTS(NAMES)
                           ? NAMES[magic] : "SpinBox", &v))
        return JS_EXCEPTION;
    if ((magic == SPIN_MIN || magic == SPIN_MAX || magic == SPIN_STEP) &&
        !range_number_ok(ctx, NAMES[magic], v, magic == SPIN_STEP))
        return JS_EXCEPTION;

    GtkSpinButton *sb = GTK_SPIN_BUTTON(w->gtk);
    double lo, hi;

    switch (magic) {
    case SPIN_VALUE:
        gtk_spin_button_set_value(sb, v);
        break;
    case SPIN_DECIMALS:
        /* A whole number GTK will take: casting Infinity or 1e12 to a `guint`
         * is undefined in C, and past twenty GTK prints a critical and keeps
         * the old value while the setter says nothing -- `DecimalBox`'s rule. */
        if (v < 0 || v > 20 || v != (double)(guint)v)
            return JS_ThrowRangeError(ctx, "Decimals: %s is not a whole number "
                                           "between 0 and 20",
                                      g_ascii_dtostr((char[G_ASCII_DTOSTR_BUF_SIZE]){0},
                                                     G_ASCII_DTOSTR_BUF_SIZE, v));
        gtk_spin_button_set_digits(sb, (guint)v);
        break;
    case SPIN_STEP:
        /* Page is what PageUp moves by; ten steps is the usual feel. */
        gtk_spin_button_set_increments(sb, v, v * 10);
        break;
    default:
        gtk_spin_button_get_range(sb, &lo, &hi);
        /* Past the other limit it takes that one along: GTK refuses an inverted
         * range with a critical and keeps the old one, so `Min = 2000000`
         * under the factory `Max` was not heard. Not refused, because the two
         * are assigned one at a time and `Max` is first in a `.form`. */
        if (magic == SPIN_MIN) { lo = v; hi = MAX(hi, v); }
        else                   { hi = v; lo = MIN(lo, v); }
        gtk_spin_button_set_range(sb, lo, hi);
        break;
    }
    spin_settle(w);
    return JS_UNDEFINED;
}

/*
 * Two habits a spin box can have, and both are about what the *box* does rather
 * than what it holds.
 *
 * `Wrap` is the hour that goes 23 -> 00: a field whose range is a circle, which
 * is a property of the quantity and not of the widget style.
 *
 * `Numeric` is the box refusing letters as they are typed, and it is **on**:
 * `gtk_spin_button_new_with_range` turns it on and this runtime keeps it that
 * way, because a box with arrows on it that accepts "hola" is a surprise. What
 * turning it off is for is the box that also takes a word -- a page number that
 * accepts `end`, a size that accepts `auto` -- where the program parses what was
 * typed itself.
 *
 * There is deliberately no `Page`: `Step` already sets what PageUp moves by --
 * ten steps -- and a `Page` that the next assignment to `Step` quietly undid
 * would be worse than not having one.
 */
enum { SPIN_WRAP, SPIN_NUMERIC };

static JSValue spin_get_flag(JSContext *ctx, JSValueConst this_val, int magic)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    GtkSpinButton *sb = GTK_SPIN_BUTTON(w->gtk);
    return JS_NewBool(ctx, magic == SPIN_WRAP ? gtk_spin_button_get_wrap(sb)
                                              : gtk_spin_button_get_numeric(sb));
}

static JSValue spin_set_flag(JSContext *ctx, JSValueConst this_val,
                             JSValueConst val, int magic)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int b = JS_ToBool(ctx, val);
    if (b < 0)
        return JS_EXCEPTION;

    GtkSpinButton *sb = GTK_SPIN_BUTTON(w->gtk);
    if (magic == SPIN_WRAP) gtk_spin_button_set_wrap(sb, b);
    else                    gtk_spin_button_set_numeric(sb, b);
    return JS_UNDEFINED;
}

static const JSCFunctionListEntry spinbox_props[] = {
    /* Value -> number
     *   the number in it
     */
    JS_CGETSET_MAGIC_DEF("Value",    spin_get, spin_set, SPIN_VALUE),
    /* Min -> number
     *   the floor. **Declare it before `Value`**, or the value is clamped to
     *   the factory range first and the number you set is not the number you
     *   get. Above `Max` it takes `Max` along. Default `-1000000`
     */
    JS_CGETSET_MAGIC_DEF("Min",      spin_get, spin_set, SPIN_MIN),
    /* Max -> number
     *   the ceiling, likewise: below `Min` it takes `Min` along. Default
     *   `1000000`
     */
    JS_CGETSET_MAGIC_DEF("Max",      spin_get, spin_set, SPIN_MAX),
    /* Step -> number
     *   what one press of an arrow, or one notch of the wheel, moves: above
     *   zero, refused otherwise. Default `1`
     */
    JS_CGETSET_MAGIC_DEF("Step",     spin_get, spin_set, SPIN_STEP),
    /* Decimals -> number
     *   places shown and accepted: a whole number from `0` to `20`, refused
     *   otherwise. `0` is whole numbers
     */
    JS_CGETSET_MAGIC_DEF("Decimals", spin_get, spin_set, SPIN_DECIMALS),
    /* Wrap -> boolean
     *   past `Max` comes back to `Min` — for the things that are circular,
     *   like an hour or a degree
     */
    JS_CGETSET_MAGIC_DEF("Wrap",     spin_get_flag, spin_set_flag, SPIN_WRAP),
    /* Numeric -> boolean
     *   refuse anything that is not a number. Default `true`, and there is
     *   rarely a reason to turn it off
     */
    JS_CGETSET_MAGIC_DEF("Numeric",  spin_get_flag, spin_set_flag, SPIN_NUMERIC),
};

/* ------------------------------------------------------------- DecimalBox */

/*
 * A number with a fixed number of places, and **the value is exact**.
 *
 * `GtkSpinButton` is a composite of a `GtkText` and two arrows and its value is
 * a double; this keeps the value the application reads and writes as a
 * `Decimal` in a note, and uses the spin's `output`/`input` signals -- the two
 * conversions GTK itself offers -- so the double is only ever a *view*: the
 * arrows step it, and what a person types is parsed exactly.
 *
 * It is not a money control.  Money is the case that asked for it, and `Format`
 * knows the desktop's currency, but a duration, a weight or a percentage are the
 * same control with a `Suffix`: `{ Suffix: " h", Decimals: 1 }` is `1,5 h`.
 *
 * The three things measured before this was written, on GTK 4.22:
 *
 *  - `output` runs **before** `value-changed`, and the text at that moment is
 *    the old one -- so the handler renders from the note and returns TRUE, and
 *    never lets GTK's default formatting run.
 *  - a step changes the double first, so `output` is where the new double has
 *    to be read back into the note (rounded to `Decimals`); a parse sets a
 *    guard instead, because there the note is already the truth.
 *  - `input` returning `GTK_INPUT_ERROR` leaves GTK using an **uninitialized**
 *    `new_value` -- the field came out holding a denormal.  A refusal restores
 *    the text itself and answers TRUE.
 */
#define DECIMAL_STATE_KEY    "bta-decimal-state"
#define DECIMAL_UPDATING_KEY "bta-decimal-updating"
#define DBX_MAX_DECIMALS     9

enum { DBX_NUMBER, DBX_CURRENCY };

typedef struct {
    char *min;      /* machine text, exact, so a huge limit survives a read */
    char *max;
    char *step;
    char *prefix;
    char *suffix;
    char *symbol;   /* `Currency`: the symbol, "" for the desktop's */
    bool  group;
    int   format;
} DecimalBoxState;

static void decimal_state_free(DecimalBoxState *st)
{
    g_free(st->min);
    g_free(st->max);
    g_free(st->step);
    g_free(st->prefix);
    g_free(st->suffix);
    g_free(st->symbol);
    g_free(st);
}

static DecimalBoxState *decimal_state(BtaWidget *w)
{
    DecimalBoxState *st = g_object_get_data(G_OBJECT(w->gtk), DECIMAL_STATE_KEY);

    if (!st) {
        st = g_new0(DecimalBoxState, 1);
        g_object_set_data_full(G_OBJECT(w->gtk), DECIMAL_STATE_KEY, st,
                               (GDestroyNotify)decimal_state_free);
    }
    return st;
}

static JSValue *decimal_note(BtaWidget *w)
{
    return bta_widget_note(w, BTA_NOTE_DECIMAL);
}

static JSValue decimal_value(BtaWidget *w)
{
    return JS_DupValue(w->ctx, *decimal_note(w));
}

/* Units at a scale, as a double -- for the spin's own state, which is only a
 * view.  A value too big for a double is clamped by the spin's range anyway. */
static double decimal_as_double(int64_t units, int scale)
{
    return (double)units / pow(10.0, scale);
}

static int decimal_cmp(int64_t u1, int s1, int64_t u2, int s2)
{
    __int128 a = u1, b = u2;

    while (s1 < s2) { a *= 10; s1++; }
    while (s2 < s1) { b *= 10; s2++; }

    return a < b ? -1 : (a > b ? 1 : 0);
}

/*
 * The value at `places`, rounded away from zero -- the same rule `Decimal`'s
 * own `Round` defaults to.
 *
 * **`Decimals` is the control's scale: what it holds is what it shows.** The
 * alternative -- keep more precision than is displayed -- would be lost on the
 * first arrow anyway, because a step goes through the spin's double and comes
 * back at this scale; and a program that needs to keep a longer value has no
 * business keeping it in a field that cannot show it.
 */
static void decimal_at_scale(int64_t *units, int *scale, int places)
{
    if (*scale < places) {
        /* Widened too, so what `Value` answers says the places it shows.  A
         * value too big to widen keeps its own scale: the display pads with
         * zeros anyway, and an overflow here would be a wrong number. */
        __int128 w = *units;

        for (int i = *scale; i < places; i++)
            w *= 10;
        if (w <= INT64_MAX && w >= INT64_MIN) {
            *units = (int64_t)w;
            *scale = places;
        }
        return;
    }
    if (*scale == places)
        return;

    int64_t div = 1;

    for (int i = *scale - places; i > 0; i--)
        div *= 10;

    int64_t u    = *units;
    int64_t q    = u / div;
    int64_t r    = u % div;
    int64_t absr = r < 0 ? -r : r;

    if (absr >= div / 2)
        q += (u < 0 ? -1 : 1);

    *units = q;
    *scale = places;
}

/* The value inside `Min`/`Max`, in place, which is what a spin means by them. */
static void decimal_inside(BtaWidget *w, int64_t *units, int *scale)
{
    DecimalBoxState *st = decimal_state(w);
    int64_t          lu;
    int              ls;

    if (st->min && bta_decimal_from_text(st->min, &lu, &ls) &&
        decimal_cmp(*units, *scale, lu, ls) < 0) {
        *units = lu;
        *scale = ls;
    }
    if (st->max && bta_decimal_from_text(st->max, &lu, &ls) &&
        decimal_cmp(*units, *scale, lu, ls) > 0) {
        *units = lu;
        *scale = ls;
    }
}

/* A double as a Decimal at `places`, through its machine text and never through
 * the shortest-double reading: this is a *rounded* view and the rounding is the
 * control's `Decimals`. */
static JSValue decimal_from_double(JSContext *ctx, double d, int places)
{
    char buf[512], format[8];

    g_snprintf(format, sizeof format, "%%.%df", places);
    g_ascii_formatd(buf, sizeof buf, format, d);

    int64_t units;
    int     scale;

    if (!bta_decimal_from_text(buf, &units, &scale))
        return JS_NULL;
    return bta_decimal_new(ctx, units, scale);
}

static void decimal_format(BtaWidget *w, BtaNumberFmt *f)
{
    DecimalBoxState *st = decimal_state(w);

    bta_number_fmt_default(f);
    f->places   = gtk_spin_button_get_digits(GTK_SPIN_BUTTON(w->gtk));
    f->group    = st->group;
    f->prefix   = st->prefix;
    f->suffix   = st->suffix;
    f->currency = st->format == DBX_CURRENCY;
    f->symbol   = st->symbol;

    /* Another currency is placed the way this desktop places one: `US$` goes
     * before in Argentina and after in Germany, and the app says neither. */
    if (st->symbol && *st->symbol) {
        struct lconv *lc = localeconv();

        f->symbol_before = lc->p_cs_precedes == 1;
        f->symbol_space  = lc->p_sep_by_space == 1;
    }
}

static void decimal_render(BtaWidget *w)
{
    BtaNumberFmt f;
    JSValue      v = decimal_value(w);

    decimal_format(w, &f);

    char *shown = bta_locale_format_number(w->ctx, v, &f);

    JS_FreeValue(w->ctx, v);
    if (shown) {
        gtk_editable_set_text(GTK_EDITABLE(w->gtk), shown);
        g_free(shown);
    }
}

/* The double is the new truth: a step, a wrap or a clamp from GTK itself. */
static void decimal_read_back(BtaWidget *w)
{
    GtkSpinButton *spin = GTK_SPIN_BUTTON(w->gtk);
    JSValue        nv   = decimal_from_double(w->ctx,
                                              gtk_spin_button_get_value(spin),
                                              gtk_spin_button_get_digits(spin));

    if (JS_IsException(nv)) {
        JS_FreeValue(w->ctx, JS_GetException(w->ctx));
    } else if (!JS_IsNull(nv)) {
        JSValue *slot = decimal_note(w);

        JS_FreeValue(w->ctx, *slot);
        *slot = nv;
        return;
    }
    JS_FreeValue(w->ctx, nv);
}

/* Whether the exact value is the one the spin is on. Then the double has
 * nothing to add, and reading it back could only lose digits: GTK asks late
 * when the value was assigned from inside `Change`. */
static bool decimal_holds(BtaWidget *w, double shown)
{
    JSValue v = decimal_value(w);
    int64_t units;
    int     scale;
    bool    same = bta_decimal_parts(w->ctx, v, -1, &units, &scale) > 0 &&
                   decimal_as_double(units, scale) == shown;

    JS_FreeValue(w->ctx, v);
    return same;
}

static gboolean on_decimal_output(GtkSpinButton *spin, gpointer user_data)
{
    BtaWidget *w = user_data;

    if (g_object_get_data(G_OBJECT(spin), DECIMAL_UPDATING_KEY)) {
        g_object_set_data(G_OBJECT(spin), DECIMAL_UPDATING_KEY, NULL);
    } else if (!decimal_holds(w, gtk_spin_button_get_value(spin))) {
        decimal_read_back(w);
    }
    decimal_render(w);
    return TRUE;      /* handled: GTK's own formatting never runs */
}

static gint on_decimal_input(GtkSpinButton *spin, gdouble *new_value,
                             gpointer user_data)
{
    BtaWidget *w = user_data;
    BtaNumberFmt f;

    decimal_format(w, &f);

    const char *text = gtk_editable_get_text(GTK_EDITABLE(spin));
    int64_t     units;
    int         scale;

    if (bta_locale_parse_number(text, &f, &units, &scale)) {
        decimal_inside(w, &units, &scale);
        decimal_at_scale(&units, &scale, f.places);

        JSValue v = bta_decimal_new(w->ctx, units, scale);

        if (!JS_IsException(v)) {
            JSValue *slot = decimal_note(w);

            JS_FreeValue(w->ctx, *slot);
            *slot = v;

            *new_value = decimal_as_double(units, scale);
            spin_refused(spin, false);
            g_object_set_data(G_OBJECT(spin), DECIMAL_UPDATING_KEY,
                              GINT_TO_POINTER(1));
            return TRUE;
        }
        JS_FreeValue(w->ctx, JS_GetException(w->ctx));
    }

    /* Refused: the value stands and the text goes back to what it said.  **TRUE
     * and never GTK_INPUT_ERROR** -- measured, that answer leaves GTK using an
     * uninitialized `new_value`. */
    *new_value = gtk_spin_button_get_value(spin);
    spin_refused(spin, true);
    decimal_render(w);
    return TRUE;
}

static void on_decimal_changed(GtkSpinButton *spin, gpointer user_data)
{
    g_object_set_data(G_OBJECT(spin), DECIMAL_UPDATING_KEY, NULL);
    on_spin_changed(spin, user_data);
}

/*
 * A value from JavaScript: a Decimal, a number or text.
 *
 * **Text is machine text first and locale text second**, and the order is
 * load-bearing: a `.form` and `Decimal.toJSON()` both spell a decimal the C way
 * (`"1234.567"`), and the locale parser reads that dot as Argentina's grouping
 * separator -- so `"1234.567"` came back as `1234567`.  Only what the machine
 * form cannot read falls through to the locale, which is what lets a person
 * write `"1.234,56"` from code.
 */
static JSValue decimal_parts_js(JSContext *ctx, JSValueConst val,
                                const char *name, int64_t *units, int *scale)
{
    if (JS_IsString(val) || JS_IsNumber(val)) {
        const char *s = JS_ToCString(ctx, val);
        if (!s)
            return JS_EXCEPTION;

        bool ok = bta_decimal_from_text(s, units, scale);

        if (!ok) {
            BtaNumberFmt f;

            bta_number_fmt_default(&f);
            f.group = true;
            ok      = bta_locale_parse_number(s, &f, units, scale);
        }
        if (!ok)
            JS_ThrowTypeError(ctx, "%s: '%s' is not a number", name, s);
        JS_FreeCString(ctx, s);
        return ok ? JS_UNDEFINED : JS_EXCEPTION;
    }

    int held = bta_decimal_parts(ctx, val, -1, units, scale);

    if (held < 0)
        return JS_EXCEPTION;
    if (held == 0)
        return JS_ThrowTypeError(ctx, "%s expects a Decimal, a number or "
                                      "numeric text", name);
    return JS_UNDEFINED;
}

static void decimal_put(BtaWidget *w, int64_t units, int scale)
{
    decimal_inside(w, &units, &scale);
    decimal_at_scale(&units, &scale, gtk_spin_button_get_digits(
                                         GTK_SPIN_BUTTON(w->gtk)));

    JSValue v = bta_decimal_new(w->ctx, units, scale);

    if (JS_IsException(v)) {
        JS_FreeValue(w->ctx, JS_GetException(w->ctx));
        return;
    }

    JSValue *slot = decimal_note(w);

    JS_FreeValue(w->ctx, *slot);
    *slot = v;

    g_object_set_data(G_OBJECT(w->gtk), DECIMAL_UPDATING_KEY, GINT_TO_POINTER(1));
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(w->gtk),
                              decimal_as_double(units, scale));
    /* Cleared here too: a set_value that lands on the value it already had
     * emits nothing, and a guard left standing would swallow the next step. */
    g_object_set_data(G_OBJECT(w->gtk), DECIMAL_UPDATING_KEY, NULL);

    decimal_render(w);
}

static JSValue decimalbox_get_value(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return decimal_value(w);
}

static JSValue decimalbox_set_value(JSContext *ctx, JSValueConst this_val,
                                    JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int64_t units;
    int     scale;

    if (JS_IsException(decimal_parts_js(ctx, val, "Value", &units, &scale)))
        return JS_EXCEPTION;

    decimal_put(w, units, scale);
    spin_settle(w);
    return JS_UNDEFINED;
}

enum { DBX_MIN, DBX_MAX, DBX_STEP };

/* The three limits are Decimals kept as machine text, so reading one back is
 * exact however big it is -- the spin's own range is a double and would round
 * it. */
static JSValue decimalbox_get_limit(JSContext *ctx, JSValueConst this_val,
                                    int magic)
{
    BtaWidget       *w  = bta_this(ctx, this_val);
    DecimalBoxState *st = w ? decimal_state(w) : NULL;

    if (!st)
        return JS_EXCEPTION;

    const char *held = magic == DBX_MIN ? st->min
                     : magic == DBX_MAX ? st->max : st->step;
    int64_t     units;
    int         scale;

    if (!held || !bta_decimal_from_text(held, &units, &scale))
        return JS_ThrowPlainError(ctx, "this box lost its own limits");

    return bta_decimal_new(ctx, units, scale);
}

static JSValue decimalbox_set_limit(JSContext *ctx, JSValueConst this_val,
                                    JSValueConst val, int magic)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    static const char *const NAMES[] = { "Min", "Max", "Step" };
    int64_t units;
    int     scale;

    if (JS_IsException(decimal_parts_js(ctx, val, NAMES[magic], &units, &scale)))
        return JS_EXCEPTION;
    if (magic == DBX_STEP && units <= 0) {
        char *had = bta_decimal_to_text(units, scale);

        JS_ThrowRangeError(ctx, "Step: %s is not above zero", had);
        g_free(had);
        return JS_EXCEPTION;
    }

    DecimalBoxState *st = decimal_state(w);

    /* A limit set past the other takes it along, as in a SpinBox and a Slider:
     * a refusal here made moving a whole range depend on which end went first. */
    if (magic != DBX_STEP) {
        char  **other = magic == DBX_MIN ? &st->max : &st->min;
        int64_t o_u;
        int     o_s;

        if (*other && bta_decimal_from_text(*other, &o_u, &o_s)) {
            int cmp = decimal_cmp(units, scale, o_u, o_s);

            if (magic == DBX_MIN ? cmp > 0 : cmp < 0) {
                g_free(*other);
                *other = bta_decimal_to_text(units, scale);
            }
        }
    }

    char  *text = bta_decimal_to_text(units, scale);
    char **slot = magic == DBX_MIN ? &st->min
                : magic == DBX_MAX ? &st->max : &st->step;

    g_free(*slot);
    *slot = text;

    if (magic == DBX_STEP) {
        gtk_spin_button_set_increments(GTK_SPIN_BUTTON(w->gtk),
                                       decimal_as_double(units, scale),
                                       decimal_as_double(units, scale) * 10);
    } else {
        int64_t mu;
        int     ms;
        double  lo = -1000000000000000.0, hi = 1000000000000000.0;

        if (st->min && bta_decimal_from_text(st->min, &mu, &ms))
            lo = decimal_as_double(mu, ms);
        if (st->max && bta_decimal_from_text(st->max, &mu, &ms))
            hi = decimal_as_double(mu, ms);

        gtk_spin_button_set_range(GTK_SPIN_BUTTON(w->gtk), lo, hi);
    }

    /* The value may have just been put outside them. */
    JSValue v = decimal_value(w);

    if (bta_decimal_parts(ctx, v, -1, &units, &scale) > 0)
        decimal_put(w, units, scale);
    JS_FreeValue(ctx, v);
    spin_settle(w);

    return JS_UNDEFINED;
}

static JSValue decimalbox_get_decimals(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewInt32(ctx, gtk_spin_button_get_digits(GTK_SPIN_BUTTON(w->gtk)));
}

static JSValue decimalbox_set_decimals(JSContext *ctx, JSValueConst this_val,
                                       JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int32_t places;
    if (!bta_to_int(ctx, val, "Decimals", &places))
        return JS_EXCEPTION;
    if (places < 0 || places > DBX_MAX_DECIMALS)
        return JS_ThrowRangeError(ctx,
            "Decimals: %d is not between 0 and %d", places, DBX_MAX_DECIMALS);

    gtk_spin_button_set_digits(GTK_SPIN_BUTTON(w->gtk), places);
    decimal_render(w);
    return JS_UNDEFINED;
}

enum { DBX_GROUP, DBX_WRAP, DBX_PREFIX, DBX_SUFFIX, DBX_CURRENCY_SYMBOL };

static JSValue decimalbox_get_setting(JSContext *ctx, JSValueConst this_val,
                                      int magic)
{
    BtaWidget       *w  = bta_this(ctx, this_val);
    DecimalBoxState *st = w ? decimal_state(w) : NULL;

    if (!st)
        return JS_EXCEPTION;

    switch (magic) {
    case DBX_GROUP:  return JS_NewBool(ctx, st->group);
    case DBX_WRAP:   return JS_NewBool(ctx, gtk_spin_button_get_wrap(
                                                GTK_SPIN_BUTTON(w->gtk)));
    case DBX_PREFIX: return JS_NewString(ctx, st->prefix ? st->prefix : "");
    case DBX_SUFFIX: return JS_NewString(ctx, st->suffix ? st->suffix : "");
    default:         return JS_NewString(ctx, st->symbol ? st->symbol : "");
    }
}

static JSValue decimalbox_set_setting(JSContext *ctx, JSValueConst this_val,
                                      JSValueConst val, int magic)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    DecimalBoxState *st = decimal_state(w);

    if (magic == DBX_GROUP) {
        int on = JS_ToBool(ctx, val);
        if (on < 0)
            return JS_EXCEPTION;
        st->group = on;
    } else if (magic == DBX_WRAP) {
        int on = JS_ToBool(ctx, val);
        if (on < 0)
            return JS_EXCEPTION;
        gtk_spin_button_set_wrap(GTK_SPIN_BUTTON(w->gtk), on);
        return JS_UNDEFINED;
    } else {
        if (!JS_IsString(val))
            return JS_ThrowTypeError(ctx, "this setting is text");
        const char *s = JS_ToCString(ctx, val);
        if (!s)
            return JS_EXCEPTION;

        char **slot = magic == DBX_PREFIX ? &st->prefix
                    : magic == DBX_SUFFIX ? &st->suffix : &st->symbol;

        g_free(*slot);
        *slot = g_strdup(s);
        JS_FreeCString(ctx, s);
    }

    decimal_render(w);
    return JS_UNDEFINED;
}

static JSValue decimalbox_get_format(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewString(ctx, decimal_state(w)->format == DBX_CURRENCY
                                ? "Currency" : "Number");
}

static JSValue decimalbox_set_format(JSContext *ctx, JSValueConst this_val,
                                     JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *s = JS_ToCString(ctx, val);
    if (!s)
        return JS_EXCEPTION;

    if (!g_ascii_strcasecmp(s, "Number"))
        decimal_state(w)->format = DBX_NUMBER;
    else if (!g_ascii_strcasecmp(s, "Currency"))
        decimal_state(w)->format = DBX_CURRENCY;
    else {
        JSValue e = JS_ThrowRangeError(ctx,
            "Format: 'Number' or 'Currency', not '%s'", s);
        JS_FreeCString(ctx, s);
        return e;
    }

    JS_FreeCString(ctx, s);
    decimal_render(w);
    return JS_UNDEFINED;
}

static const char *decimalbox_options(const char *prop)
{
    return !strcmp(prop, "Format") ? "Number,Currency" : NULL;
}

static void build_decimalbox(BtaWidget *w)
{
    /* The range is the double's own safe integer band, which is where an exact
     * step still lands: Min/Max say more and are kept as Decimals. */
    w->gtk = gtk_spin_button_new_with_range(-1000000000000000.0,
                                            1000000000000000.0, 1);
    /* **At zero, like the value noted below.** `new_with_range` starts the
     * adjustment at its *minimum*, and the first `output` GTK sends once the
     * field is shown reads the double back as the truth: a DecimalBox nobody
     * had given a value opened at -1000000000000000, a frame after it said
     * 0. Before any handler is connected, so nothing hears it. */
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(w->gtk), 0);
    gtk_spin_button_set_digits(GTK_SPIN_BUTTON(w->gtk), 2);
    /* Off: the parsing is ours, and GTK's own numeric filter would refuse the
     * grouping and the affixes a person is allowed to type. */
    gtk_spin_button_set_numeric(GTK_SPIN_BUTTON(w->gtk), FALSE);
    gtk_editable_set_width_chars(GTK_EDITABLE(w->gtk), 12);
    gtk_editable_set_max_width_chars(GTK_EDITABLE(w->gtk), 12);

    DecimalBoxState *st = decimal_state(w);

    st->min    = g_strdup("-1000000000000000");
    st->max    = g_strdup("1000000000000000");
    st->step   = g_strdup("1");
    st->prefix = g_strdup("");
    st->suffix = g_strdup("");
    st->symbol = g_strdup("");
    st->group  = false;
    st->format = DBX_NUMBER;

    JSValue *slot = decimal_note(w);

    JS_FreeValue(w->ctx, *slot);
    *slot = bta_decimal_new(w->ctx, 0, 2);

    g_signal_connect(w->gtk, "output",        G_CALLBACK(on_decimal_output),  w);
    g_signal_connect(w->gtk, "input",         G_CALLBACK(on_decimal_input),   w);
    g_signal_connect(w->gtk, "value-changed", G_CALLBACK(on_decimal_changed), w);
    wire_enter(w);
}

/* What the field says, formatted -- a reading, like `ListBox.Text`: what is in
 * it is the `Value` and not a second way to set one. */
static JSValue decimalbox_get_text(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewString(ctx, gtk_editable_get_text(GTK_EDITABLE(w->gtk)));
}

static const JSCFunctionListEntry decimalbox_props[] = {
    /* Value -> Decimal
     *   the number, a `Decimal`. Assigning a `Decimal`, a number or text;
     *   **machine text first** (`"1234.567"`, which is what a `.form` and
     *   `Decimal.toJSON()` carry) and this desktop's spelling second
     *   (`"1.234,56"`)
     */
    JS_CGETSET_DEF("Value", decimalbox_get_value, decimalbox_set_value),
    /* Text
     *   what the field says, with the separators, the grouping and the unit
     */
    JS_CGETSET_DEF("Text",  decimalbox_get_text,  NULL),
    /* Min -> Decimal
     *   the floor, as a `Decimal`. Above `Max` it takes `Max` along. Default `-1000000000000000`
     */
    JS_CGETSET_MAGIC_DEF("Min",   decimalbox_get_limit, decimalbox_set_limit, DBX_MIN),
    /* Max -> Decimal
     *   the ceiling, a `Decimal`. Below `Min` it takes `Min` along. Default `1000000000000000`
     */
    JS_CGETSET_MAGIC_DEF("Max",   decimalbox_get_limit, decimalbox_set_limit, DBX_MAX),
    /* Step -> Decimal
     *   what one press of an arrow moves, a `Decimal` above zero, refused
     *   otherwise. Default `1`
     */
    JS_CGETSET_MAGIC_DEF("Step",  decimalbox_get_limit, decimalbox_set_limit, DBX_STEP),
    /* Decimals -> number
     *   with `Currency` and no `Decimals`, the currency's own places: two
     *   nearly everywhere, zero for yen. Default `2`, up to `9`. `0` is whole
     *   numbers, up to `9`
     */
    JS_CGETSET_DEF("Decimals", decimalbox_get_decimals, decimalbox_set_decimals),
    /* Group -> boolean
     *   thousands separators. **Off by default**, because a separator
     *   appearing while a number is typed is in the way. Default `false`
     */
    JS_CGETSET_MAGIC_DEF("Group",   decimalbox_get_setting, decimalbox_set_setting, DBX_GROUP),
    /* Wrap -> boolean
     *   past `Max` comes back to `Min`
     */
    JS_CGETSET_MAGIC_DEF("Wrap",    decimalbox_get_setting, decimalbox_set_setting, DBX_WRAP),
    /* Prefix -> string
     *   text outside the number — `"aprox. "`
     */
    JS_CGETSET_MAGIC_DEF("Prefix",  decimalbox_get_setting, decimalbox_set_setting, DBX_PREFIX),
    /* Suffix -> string
     *   text outside it — `" kg"`, `" h"`, `" km/h"`
     */
    JS_CGETSET_MAGIC_DEF("Suffix",  decimalbox_get_setting, decimalbox_set_setting, DBX_SUFFIX),
    /* Currency -> string
     *   the symbol. `""` is **this desktop's** currency, with the side and
     *   the places `localeconv` says; `"US$"` is another one, and where it
     *   goes is still this desktop's rule — `US$ 1.234,56` here, `$1,234.56`
     *   there, and the program says neither
     */
    JS_CGETSET_MAGIC_DEF("Currency", decimalbox_get_setting, decimalbox_set_setting,
                         DBX_CURRENCY_SYMBOL),
    /* Format -> string
     *   `Number` `Currency`. Default `"Number"`
     */
    JS_CGETSET_DEF("Format", decimalbox_get_format, decimalbox_set_format),
};

/* ---------------------------------------------------------- ToggleButton */

/*
 * A button that stays in.  It is a GtkButton, so Text and Icon are the button's
 * own accessors -- what it adds is a Value that can be read and written, and a
 * Click that reports the new state rather than the press.
 */
static void on_toggle_toggled(GtkToggleButton *b, gpointer user_data)
{
    bta_emit((BtaWidget *)user_data, "Click", 0, NULL);
}

static void build_togglebutton(BtaWidget *w)
{
    w->gtk = gtk_toggle_button_new();
    g_signal_connect(w->gtk, "toggled", G_CALLBACK(on_toggle_toggled), w);
}

static JSValue toggle_get_active(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewBool(ctx, gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(w->gtk)));
}

static JSValue toggle_set_active(JSContext *ctx, JSValueConst this_val,
                                JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int b = JS_ToBool(ctx, val);
    if (b < 0)
        return JS_EXCEPTION;
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(w->gtk), b);
    return JS_UNDEFINED;
}

static const JSCFunctionListEntry togglebutton_props[] = {
    /* Text -> string
     *   the caption. **Translated**
     */
    JS_CGETSET_DEF("Text",  button_get_text, button_set_text),
    /* Icon -> string
     *   an icon from the theme. Alone it gets the icon-button treatment,
     *   which is the square toolbar shape; a name the theme cannot draw is
     *   dropped in silence
     */
    JS_CGETSET_DEF("Icon",  button_get_icon, button_set_icon),
    /* Ellipsize -> boolean
     *   one line, and a caption longer than the button ends in "…" instead
     *   of widening it -- give the button a `Width`, since its words are
     *   what it is otherwise as wide as
     */
    JS_CGETSET_DEF("Ellipsize", button_get_ellipsize, button_set_ellipsize),
    /* Active -> boolean
     *   whether it is in. Assigning it **raises `Click`**
     */
    JS_CGETSET_DEF("Active", toggle_get_active, toggle_set_active),
    /* Click()
     *   presses it from code: toggles `Active` and runs the handler
     */
    JS_CFUNC_DEF("Click", 0, button_click),
};

/* ----------------------------------------------------------- Orientation */

/*
 * Which way a control that can go either way goes.  One accessor for all of
 * them, because GtkOrientable is exactly what they have in common -- and the
 * word is not `Arrangement`: that one says what a *container* does with its
 * children, and these have none.
 */
static JSValue orient_get(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    GtkOrientation o = gtk_orientable_get_orientation(GTK_ORIENTABLE(w->gtk));
    return JS_NewString(ctx, o == GTK_ORIENTATION_VERTICAL ? "Vertical"
                                                           : "Horizontal");
}

static JSValue orient_set(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *s = JS_ToCString(ctx, val);
    if (!s)
        return JS_EXCEPTION;

    GtkOrientation o;
    if (!g_ascii_strcasecmp(s, "Horizontal"))    o = GTK_ORIENTATION_HORIZONTAL;
    else if (!g_ascii_strcasecmp(s, "Vertical")) o = GTK_ORIENTATION_VERTICAL;
    else {
        JSValue e = JS_ThrowRangeError(ctx, "Orientation: '%s' is not "
                                           "Horizontal or Vertical", s);
        JS_FreeCString(ctx, s);
        return e;
    }
    JS_FreeCString(ctx, s);

    gtk_orientable_set_orientation(GTK_ORIENTABLE(w->gtk), o);
    return JS_UNDEFINED;
}

static const char *orient_options(const char *prop)
{
    return !strcmp(prop, "Orientation") ? "Horizontal,Vertical" : NULL;
}

/* ---------------------------------------------------------------- Picture
 *
 * An image that fills the room it is given, which is the one thing `Image`
 * deliberately does not do.
 *
 * **They are two controls because they answer two questions.** `Image` is a
 * `GtkImage`: it draws an *icon* -- a name from the desktop's theme, or a small
 * file standing in for one -- at its natural size, and refusing to scale is
 * exactly what one wants there, since an icon blown up to 300px is a blurry
 * mistake and the theme has a proper 48px file for the asking. `Picture` is a
 * `GtkPicture`: it draws a *photograph*, and a photograph that is not scaled to
 * the space it was given is not being shown.
 *
 * `Fit` is the whole of the difference between showing one and showing it well,
 * and the four words are GTK's own: `Contain` (all of it, letterboxed -- the
 * default and what a viewer wants), `Cover` (fills the frame, cropping what does
 * not fit -- what a thumbnail wants), `Fill` (stretched, distorted, and
 * occasionally what is meant), `ScaleDown` (natural size, shrunk only if it does
 * not fit -- which is `Image`'s behaviour, available here for the case that
 * wants both).
 *
 * **What it cannot do is SVG.** `GdkTexture` reads PNG, JPEG and TIFF; anything
 * else is the pixbuf loaders' business, which is how `Image` gets scalable icons
 * and this does not. Said out loud in the error rather than left as a file that
 * silently shows nothing.
 *
 * `Zoom` is the other half of showing an image: `Fit` says what to do with the
 * room there is, and `Zoom` says to ignore the room and draw at a size of one's
 * own -- which inside a `Scroller` is what panning around a photograph means.
 * Zero, the default, leaves it to `Fit`.
 *
 * **What is deliberately not here is rotation and the scaling filter**, and it
 * is worth writing down why rather than discovering it twice. GTK's own
 * `image_scaling` demo does both, and to do them it does *not* use a
 * `GtkPicture`: it writes a widget of its own with a `snapshot` that appends the
 * texture scaled and transformed, because a `GdkPaintable` in a `GtkPicture` is
 * drawn the way GTK decides. Adding them here means the same custom widget --
 * `bta_fixed.c` is the precedent that this codebase can write one -- and it is a
 * piece of work with a design of its own, not a property.
 *
 * The same demo shows the other thing this does not do: it decodes in a thread,
 * with a wait cursor and a cancellable, because a large photograph takes long
 * enough to freeze a window. `File` here is synchronous and honest about it.
 */
/*
 * A texture out of bytes in memory, which is the half of showing a picture this
 * runtime could not do.
 *
 * `Http` answers a body as `Bytes` and `File.LoadBytes` reads one, and the only
 * thing that could *show* an image wanted a path -- so the whole of "download it
 * and show it" was a temporary file, written and deleted around a control that
 * would rather have been handed the bytes. GDK decodes from memory as readily as
 * from a file (`gdk_texture_new_from_bytes`, which sniffs the format the way the
 * filename version does), so the gap was never GTK's.
 *
 * The complaint is the setter's, and it names what it got rather than what it
 * wanted: `Bytes` that are not an image is the ordinary failure here -- an HTTP
 * error page answered with 200, most often -- and *cannot read 1.2 kB: unknown
 * image format* is the sentence that ends that hunt. "Read" and not "show"
 * because the clipboard takes the same road without showing anything.
 */
GdkTexture *bta_texture_from_bytes(JSContext *ctx, JSValueConst val,
                                   const char *who)
{
    size_t         len  = 0;
    const uint8_t *data = bta_bytes_get(val, &len);

    if (!data) {
        JS_ThrowTypeError(ctx, "%s expects Bytes -- what Http answers with and "
                               "File.LoadBytes reads", who);
        return NULL;
    }
    if (!len) {
        JS_ThrowRangeError(ctx, "%s: no bytes at all", who);
        return NULL;
    }

    GBytes     *held    = g_bytes_new(data, len);
    GError     *error   = NULL;
    GdkTexture *texture = gdk_texture_new_from_bytes(held, &error);

    g_bytes_unref(held);
    if (!texture) {
        JS_ThrowTypeError(ctx, "%s: cannot read %zu bytes: %s", who, len,
                          error ? bta_gerror_text(error) : "not an image");
        g_clear_error(&error);
        return NULL;
    }
    return texture;
}

#define PIC_FILE_KEY "bta-picture-file"
#define PIC_ZOOM_KEY "bta-picture-zoom"

/*
 * A texture that reports a different size than it has.
 *
 * **Zooming cannot be done with `gtk_widget_set_size_request`**, which was the
 * first attempt and lasted until a picture was moved between containers: that
 * call is the *runtime's* own channel -- `widget_apply_align` re-applies the
 * declared `Width`/`Height` on every adoption and every relayout, so a request
 * made behind its back is wiped the next time anything moves. Writing the zoom
 * into `w->w`/`w->h` instead would have been worse: those are what the
 * serialiser saves, so the zoom would have ended up in the `.form` as a size
 * nobody drew.
 *
 * What a widget's natural size actually comes from, for a `GtkPicture`, is the
 * paintable -- so the zoom belongs there. This wraps the texture and answers a
 * scaled intrinsic size, drawing it into whatever room it is given; GTK's own
 * `image_scaling` demo does the same arithmetic by hand in a custom widget's
 * `snapshot`, which is the same idea one level lower.
 */
#define BTA_TYPE_ZOOMED (bta_zoomed_get_type())
G_DECLARE_FINAL_TYPE(BtaZoomed, bta_zoomed, BTA, ZOOMED, GObject)

struct _BtaZoomed {
    GObject       parent_instance;
    GdkPaintable *source;
    double        zoom;
};

static void bta_zoomed_snapshot(GdkPaintable *paintable, GdkSnapshot *snapshot,
                                double width, double height)
{
    BtaZoomed *self = BTA_ZOOMED(paintable);
    if (self->source)
        gdk_paintable_snapshot(self->source, snapshot, width, height);
}

static int bta_zoomed_get_width(GdkPaintable *paintable)
{
    BtaZoomed *self = BTA_ZOOMED(paintable);
    return self->source
        ? (int)(gdk_paintable_get_intrinsic_width(self->source) * self->zoom) : 0;
}

static int bta_zoomed_get_height(GdkPaintable *paintable)
{
    BtaZoomed *self = BTA_ZOOMED(paintable);
    return self->source
        ? (int)(gdk_paintable_get_intrinsic_height(self->source) * self->zoom) : 0;
}

static double bta_zoomed_get_ratio(GdkPaintable *paintable)
{
    BtaZoomed *self = BTA_ZOOMED(paintable);
    return self->source ? gdk_paintable_get_intrinsic_aspect_ratio(self->source) : 0;
}

static void zoomed_iface_init(GdkPaintableInterface *iface)
{
    iface->snapshot              = bta_zoomed_snapshot;
    iface->get_intrinsic_width   = bta_zoomed_get_width;
    iface->get_intrinsic_height  = bta_zoomed_get_height;
    iface->get_intrinsic_aspect_ratio = bta_zoomed_get_ratio;
}

G_DEFINE_TYPE_WITH_CODE(BtaZoomed, bta_zoomed, G_TYPE_OBJECT,
    G_IMPLEMENT_INTERFACE(GDK_TYPE_PAINTABLE, zoomed_iface_init))

static void bta_zoomed_finalize(GObject *object)
{
    g_clear_object(&BTA_ZOOMED(object)->source);
    G_OBJECT_CLASS(bta_zoomed_parent_class)->finalize(object);
}

static void bta_zoomed_class_init(BtaZoomedClass *klass)
{
    G_OBJECT_CLASS(klass)->finalize = bta_zoomed_finalize;
}

static void bta_zoomed_init(BtaZoomed *self) { self->zoom = 1.0; }

static void build_picture(BtaWidget *w)
{
    w->gtk = gtk_picture_new();

    /* A picture with nothing in it asks for no room at all, which inside a
     * `Fixed` is a control one cannot select or drop anything on. The floor
     * lasts exactly as long as it is empty -- see `picture_apply_zoom`. */
    gtk_widget_set_size_request(w->gtk, 32, 32);
}

/*
 * The size a zoomed picture asks for, worked out from the file it is showing --
 * so it has to be redone when the file changes as well as when the zoom does,
 * or the second image in a viewer would be drawn at the first one's size.
 */
#define PIC_TEXTURE_KEY "bta-picture-texture"
#define PIC_BITMAP_KEY  "bta-picture-bitmap"
#define PIC_FIT_KEY     "bta-picture-fit"

/*
 * The `Fit` that was asked for, kept apart from GTK's `content-fit` -- which a
 * zoom borrows. It used to be read back off the widget, so `Zoom = 2` turned
 * `Fit` into `"Fill"` and `Zoom = 0` left it there: a viewer going back to
 * *fit to window* stretched every picture after the first zoom.
 */
static GtkContentFit picture_fit(BtaWidget *w)
{
    gpointer kept = g_object_get_data(G_OBJECT(w->gtk), PIC_FIT_KEY);
    return kept ? (GtkContentFit)(GPOINTER_TO_INT(kept) - 1)
                : GTK_CONTENT_FIT_CONTAIN;
}

static void picture_apply_zoom(BtaWidget *w)
{
    gpointer  stored  = g_object_get_data(G_OBJECT(w->gtk), PIC_ZOOM_KEY);
    double    zoom    = stored ? *(double *)stored : 0.0;
    GdkTexture *texture = g_object_get_data(G_OBJECT(w->gtk), PIC_TEXTURE_KEY);

    if (!texture) {
        gtk_picture_set_paintable(GTK_PICTURE(w->gtk), NULL);
        return;
    }

    if (zoom <= 0) {
        /* The room's business again: the texture at its own intrinsic size,
         * shrinkable, and `Fit` deciding what to do with the space. */
        gtk_picture_set_can_shrink(GTK_PICTURE(w->gtk), TRUE);
        gtk_picture_set_content_fit(GTK_PICTURE(w->gtk), picture_fit(w));
        gtk_picture_set_paintable(GTK_PICTURE(w->gtk), GDK_PAINTABLE(texture));
        return;
    }

    BtaZoomed *zoomed = g_object_new(BTA_TYPE_ZOOMED, NULL);
    zoomed->source = GDK_PAINTABLE(g_object_ref(texture));
    zoomed->zoom   = zoom;

    /*
     * Not shrinkable: a `Scroller` hands its child the *minimum*, so a
     * shrinkable one there is drawn at nothing at all. And scaled down rather
     * than filled, which never scales at all here -- the allocation is never
     * below the zoomed size -- but given **more** room than that, it draws the
     * picture at its zoom in the middle of it instead of stretching it to the
     * room. That is what lets a viewer's picture fill its view (so `Fit` has
     * the room when the zoom is taken off) and still sit centred, the size the
     * zoom says, while it is on: examples/viewer drew a tall picture at the
     * view's left edge.
     */
    gtk_picture_set_content_fit(GTK_PICTURE(w->gtk), GTK_CONTENT_FIT_SCALE_DOWN);
    gtk_picture_set_can_shrink(GTK_PICTURE(w->gtk), FALSE);
    gtk_picture_set_paintable(GTK_PICTURE(w->gtk), GDK_PAINTABLE(zoomed));
    g_object_unref(zoomed);
}

static JSValue picture_get_file(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *s = g_object_get_data(G_OBJECT(w->gtk), PIC_FILE_KEY);
    return JS_NewString(ctx, s ? s : "");
}

/*
 * Loaded through a texture rather than handed to `gtk_picture_set_filename`,
 * which reports nothing: a path that is missing, unreadable or not an image at
 * all would leave an empty frame and no way to tell which. A setter that throws
 * is the same bargain `Language` and `Theme` make.
 */
static JSValue picture_set_file(JSContext *ctx, JSValueConst this_val,
                                JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    /* `null` takes the picture off, like `""`; any other value that is not
     * text is a mistake, not a file called "null" or "42". */
    bool        off  = JS_IsNull(val) || JS_IsUndefined(val);
    const char *path = off ? NULL : bta_file_path(ctx, val, "Picture.File");
    if (!off && !path)
        return JS_EXCEPTION;

    if (off || !*path) {
        g_object_set_data(G_OBJECT(w->gtk), PIC_TEXTURE_KEY, NULL);
        g_object_set_data(G_OBJECT(w->gtk), PIC_FILE_KEY, NULL);
        g_object_set_data(G_OBJECT(w->gtk), PIC_BITMAP_KEY, NULL);
        picture_apply_zoom(w);
        JS_FreeCString(ctx, path);
        return JS_UNDEFINED;
    }

    GError    *error   = NULL;
    GdkTexture *texture = gdk_texture_new_from_filename(path, &error);

    if (!texture) {
        JSValue e = JS_ThrowTypeError(ctx, "cannot show %s: %s", path,
                                      error ? bta_gerror_text(error) : "not an image");
        g_clear_error(&error);
        JS_FreeCString(ctx, path);
        return e;
    }

    g_object_set_data_full(G_OBJECT(w->gtk), PIC_TEXTURE_KEY, texture, g_object_unref);
    g_object_set_data_full(G_OBJECT(w->gtk), PIC_FILE_KEY, g_strdup(path), g_free);
    g_object_set_data(G_OBJECT(w->gtk), PIC_BITMAP_KEY, NULL);
    picture_apply_zoom(w);      /* the new file's size, not the old one's */
    JS_FreeCString(ctx, path);
    return JS_UNDEFINED;
}

/*
 * The same picture, out of memory instead of off the disk.
 *
 * A verb and not a property, which is the decision worth writing down: a
 * property in this runtime is a promise that the designer can edit it and the
 * `.form` can carry it, and a megabyte of JPEG is neither. `File` stays the
 * property -- it is a name, it round-trips, a form can declare one -- and what
 * arrives at run time arrives through a call.
 *
 * **One source at a time, the last one wins**, which is the rule `Image` already
 * had: bytes clear `File`, so reading it back says `""` rather than naming a
 * file that is not what is on screen.
 */
static JSValue picture_load_bytes(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "LoadBytes expects (bytes)");

    GdkTexture *texture = bta_texture_from_bytes(ctx, argv[0], "LoadBytes");
    if (!texture)
        return JS_EXCEPTION;

    g_object_set_data_full(G_OBJECT(w->gtk), PIC_TEXTURE_KEY, texture, g_object_unref);
    g_object_set_data(G_OBJECT(w->gtk), PIC_FILE_KEY, NULL);
    g_object_set_data(G_OBJECT(w->gtk), PIC_BITMAP_KEY, NULL);
    picture_apply_zoom(w);      /* these bytes' size, not the last file's */
    return JS_UNDEFINED;
}

/*
 * A `Bitmap` to show, which is the value `Scale`/`Crop`/`Rotate` answer.
 *
 * It is a property and not a verb because it is the third source the control
 * has -- `File`, `LoadBytes` and a value -- and the three are one thing: the
 * last one wins and the other names are cleared, exactly as `File` and
 * `LoadBytes` already do.  The serialiser never writes it: a Bitmap is not a
 * `.form` value (`savableValue` refuses objects that are not Decimal), so this
 * is a runtime source, like `LoadBytes`, said as a property because the reader
 * assigns it rather than calling it.
 */
static JSValue picture_get_bitmap(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    GdkPixbuf *pixbuf = g_object_get_data(G_OBJECT(w->gtk), PIC_BITMAP_KEY);
    return pixbuf ? bta_bitmap_new(ctx, g_object_ref(pixbuf)) : JS_NULL;
}

static JSValue picture_set_bitmap(JSContext *ctx, JSValueConst this_val,
                                  JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    if (JS_IsNull(val) || JS_IsUndefined(val)) {
        g_object_set_data(G_OBJECT(w->gtk), PIC_TEXTURE_KEY, NULL);
        g_object_set_data(G_OBJECT(w->gtk), PIC_FILE_KEY, NULL);
        g_object_set_data(G_OBJECT(w->gtk), PIC_BITMAP_KEY, NULL);
        picture_apply_zoom(w);
        return JS_UNDEFINED;
    }

    GdkPixbuf *pixbuf = bta_bitmap_pixbuf(val);
    if (!pixbuf)
        return JS_ThrowTypeError(ctx, "Source expects a Bitmap, or null");

    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    GdkTexture *texture = gdk_texture_new_for_pixbuf(pixbuf);
    G_GNUC_END_IGNORE_DEPRECATIONS
    g_object_set_data_full(G_OBJECT(w->gtk), PIC_TEXTURE_KEY, texture, g_object_unref);
    g_object_set_data(G_OBJECT(w->gtk), PIC_FILE_KEY, NULL);
    g_object_set_data_full(G_OBJECT(w->gtk), PIC_BITMAP_KEY,
                           g_object_ref(pixbuf), g_object_unref);
    picture_apply_zoom(w);
    return JS_UNDEFINED;
}

static const char *const PIC_FIT[] = { "Fill", "Contain", "Cover", "ScaleDown" };

static JSValue picture_get_fit(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    return JS_NewString(ctx, PIC_FIT[picture_fit(w)]);
}

static JSValue picture_set_fit(JSContext *ctx, JSValueConst this_val,
                               JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *name = JS_ToCString(ctx, val);
    if (!name)
        return JS_EXCEPTION;

    int which = -1;
    for (int i = 0; i < 4; i++)
        if (!g_ascii_strcasecmp(name, PIC_FIT[i]))
            which = i;

    if (which < 0) {
        JSValue e = JS_ThrowRangeError(ctx,
            "Fit: '%s' is not Fill, Contain, Cover or ScaleDown", name);
        JS_FreeCString(ctx, name);
        return e;
    }
    JS_FreeCString(ctx, name);

    g_object_set_data(G_OBJECT(w->gtk), PIC_FIT_KEY, GINT_TO_POINTER(which + 1));
    picture_apply_zoom(w);
    return JS_UNDEFINED;
}

/*
 * How big the picture really is, which is not how big the control is.
 *
 * A viewer needs both: the control's `Bounds()` to know the room, and this to
 * say "1920 x 1080" and to decide whether showing it at natural size is worth
 * offering. Read-only, so it stays out of the `.form` -- it is a fact about the
 * file and not a design decision.
 */
enum { PIC_SOURCE_W, PIC_SOURCE_H };

static JSValue picture_get_source(JSContext *ctx, JSValueConst this_val, int magic)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    /* The file's own size, which is why it reads the texture and not the
     * paintable: a zoomed one reports the size it is being drawn at, and what a
     * viewer wants to put in its title bar is what the file really is. */
    GdkTexture *texture = g_object_get_data(G_OBJECT(w->gtk), PIC_TEXTURE_KEY);
    if (!texture)
        return JS_NewInt32(ctx, 0);

    return JS_NewInt32(ctx, magic == PIC_SOURCE_W
        ? gdk_texture_get_width(texture) : gdk_texture_get_height(texture));
}

/*
 * Drawn at its own size rather than at the room's.
 *
 * `Fit` answers "what do I do with the space I was given"; this answers "give me
 * the space I want" -- the size request becomes the natural size times the zoom,
 * so a `Scroller` around it gets something to scroll. Zero puts it back under
 * `Fit`'s control, which is what a picture on an ordinary form wants.
 */
static JSValue picture_get_zoom(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    gpointer stored = g_object_get_data(G_OBJECT(w->gtk), PIC_ZOOM_KEY);
    return JS_NewFloat64(ctx, stored ? *(double *)stored : 0.0);
}

static JSValue picture_set_zoom(JSContext *ctx, JSValueConst this_val,
                                JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    double zoom;
    if (!bta_to_number(ctx, val, "Zoom", &zoom))
        return JS_EXCEPTION;
    if (zoom < 0)
        return JS_ThrowRangeError(ctx, "Zoom cannot be negative");

    double *kept = g_new(double, 1);
    *kept = zoom;
    g_object_set_data_full(G_OBJECT(w->gtk), PIC_ZOOM_KEY, kept, g_free);

    picture_apply_zoom(w);
    return JS_UNDEFINED;
}

static const JSCFunctionListEntry picture_props[] = {
    /* File -> string
     *   the path. What `GdkTexture` reads: PNG, JPEG, WebP, TIFF, BMP. **SVG
     *   is not among them** — a scalable icon is the pixbuf loaders'
     *   business, which is why an [`Image`](docs/reference/widgets/Image.md)
     *   draws one and this does not. Setting it clears `Source`;
     *   `""` or `null` takes the picture off
     */
    JS_CGETSET_DEF("File", picture_get_file, picture_set_file),
    /* LoadBytes(bytes)
     *   the photograph out of memory instead — a download shown without a
     *   temporary file. Clears `File` and `Source`; `SourceWidth` and
     *   `SourceHeight` measure it the same way
     */
    JS_CFUNC_DEF("LoadBytes", 1, picture_load_bytes),
    /* Source -> Bitmap|null
     *   a `Bitmap` to show -- the value `Scale`, `Crop` and `Rotate` answer.
     *   Setting it clears `File`; `null` clears it. The getter answers the
     *   `Bitmap` it was given, or `null` for a file or bytes. **Not saved**:
     *   a Bitmap is runtime data, like `LoadBytes`
     */
    JS_CGETSET_DEF("Source", picture_get_bitmap, picture_set_bitmap),
    /* Fit -> string
     *   what to do with the room there is: `Contain` (the whole picture,
     *   letterboxed), `Cover` (fill the room, cropping), `Fill` (stretch,
     *   distorting) or `ScaleDown` (never enlarge). Default `"Contain"`.
     *   Kept while a `Zoom` is on, and in force again when it is taken off
     */
    JS_CGETSET_DEF("Fit",  picture_get_fit,  picture_set_fit),
    /* Zoom -> number
     *   how big to be, whatever the room is: a factor, where `1` is one image
     *   pixel to one screen pixel. `0` means *let `Fit` decide*. Given more
     *   room than the zoom needs -- an `Expand`ing picture in an arranged
     *   `Scroller` -- it is drawn at its zoom in the middle of it
     */
    JS_CGETSET_DEF("Zoom", picture_get_zoom, picture_set_zoom),
    /* SourceWidth
     *   what is really in the picture — the file's or the Bitmap's — which is
     *   the number a zoom is computed from and the one a title bar shows. `0`
     *   when nothing is loaded
     */
    JS_CGETSET_MAGIC_DEF("SourceWidth",  picture_get_source, NULL, PIC_SOURCE_W),
    /* SourceHeight
     *   the picture's own height, from the file or the Bitmap
     */
    JS_CGETSET_MAGIC_DEF("SourceHeight", picture_get_source, NULL, PIC_SOURCE_H),
};

static const char *picture_options(const char *prop)
{
    return !strcmp(prop, "Fit") ? "Fill,Contain,Cover,ScaleDown" : NULL;
}

/* ---------------------------------------------------------------- Spinner
 *
 * The one thing missing from the vocabulary of "the program is doing
 * something": a `ProgressBar` says *how far along*, and most work does not know.
 * A spinner says only that there is work, which is the honest answer while a
 * child process runs or a file is read.
 *
 * `Active` and not GTK's own `spinning`, which is the one place the naming rule
 * beats mirroring the toolkit: everything here that is on or off says `Active`,
 * and a second word for the same question would be a thing to look up.
 */
static void build_spinner(BtaWidget *w)
{
    w->gtk = gtk_spinner_new();
}

static JSValue spinner_get_active(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewBool(ctx, gtk_spinner_get_spinning(GTK_SPINNER(w->gtk)));
}

static JSValue spinner_set_active(JSContext *ctx, JSValueConst this_val,
                                  JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int b = JS_ToBool(ctx, val);
    if (b < 0)
        return JS_EXCEPTION;
    gtk_spinner_set_spinning(GTK_SPINNER(w->gtk), b);
    return JS_UNDEFINED;
}

static const JSCFunctionListEntry spinner_props[] = {
    /* Active -> boolean
     *   whether it spins. A spinner that is not spinning is invisible in most
     *   themes, so this is the whole of turning it on and off. Work with no
     *   end in sight
     */
    JS_CGETSET_DEF("Active", spinner_get_active, spinner_set_active),
};

/* ------------------------------------------------------------- LinkButton
 *
 * A button that is an address. Pressed, it hands the URI to the desktop --
 * which is the whole of it, and the reason it is not a `Button` with a
 * `Click` handler calling `Exec`: what opens a link is the user's browser and
 * the desktop knows which that is.
 */
static void build_linkbutton(BtaWidget *w)
{
    w->gtk = gtk_link_button_new_with_label("", "");
    g_signal_connect(w->gtk, "clicked", G_CALLBACK(on_button_clicked), w);
}

enum { LINK_TEXT, LINK_URI };

static JSValue link_get(JSContext *ctx, JSValueConst this_val, int magic)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *s = magic == LINK_TEXT
        ? gtk_button_get_label(GTK_BUTTON(w->gtk))
        : gtk_link_button_get_uri(GTK_LINK_BUTTON(w->gtk));
    return JS_NewString(ctx, s ? s : "");
}

static JSValue link_set(JSContext *ctx, JSValueConst this_val,
                        JSValueConst val, int magic)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *s = JS_ToCString(ctx, val);
    if (!s)
        return JS_EXCEPTION;

    if (magic == LINK_TEXT) gtk_button_set_label(GTK_BUTTON(w->gtk), s);
    else                    gtk_link_button_set_uri(GTK_LINK_BUTTON(w->gtk), s);

    /* A link with no words shows the address, which is what one wants from a
     * link somebody only gave an address to. */
    if (magic == LINK_URI && !*gtk_button_get_label(GTK_BUTTON(w->gtk)))
        gtk_button_set_label(GTK_BUTTON(w->gtk), s);

    JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}

static const JSCFunctionListEntry linkbutton_props[] = {
    /* Text -> string
     *   what the user reads. **Translated**. With no `Text` the address
     *   itself is shown, which is right for a home page and wrong for
     *   everything else
     */
    JS_CGETSET_MAGIC_DEF("Text", link_get, link_set, LINK_TEXT),
    /* Uri -> string
     *   `https://…`, `mailto:…`, `file:///…` — whatever the desktop knows how
     *   to open
     */
    JS_CGETSET_MAGIC_DEF("Uri",  link_get, link_set, LINK_URI),
};

/* --------------------------------------------------------------- LevelBar
 *
 * A meter, which is not a progress bar and is drawn as one only by accident of
 * both being a filled strip: a progress bar says how far along a piece of work
 * is and ends; a level says how full something *is* -- a battery, a signal, a
 * disk -- and has no end. `Mode` is the difference the theme draws: continuous
 * fills, discrete shows blocks.
 */
static void build_levelbar(BtaWidget *w)
{
    w->gtk = gtk_level_bar_new();
}

enum { LEVEL_VALUE, LEVEL_MIN, LEVEL_MAX };

static JSValue level_get(JSContext *ctx, JSValueConst this_val, int magic)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    GtkLevelBar *bar = GTK_LEVEL_BAR(w->gtk);
    switch (magic) {
    case LEVEL_VALUE: return JS_NewFloat64(ctx, gtk_level_bar_get_value(bar));
    case LEVEL_MIN:   return JS_NewFloat64(ctx, gtk_level_bar_get_min_value(bar));
    default:          return JS_NewFloat64(ctx, gtk_level_bar_get_max_value(bar));
    }
}

static JSValue level_set(JSContext *ctx, JSValueConst this_val,
                         JSValueConst val, int magic)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    static const char *const NAMES[] = { "Value", "Min", "Max" };
    double v;
    if (!bta_to_number(ctx, val,
                       magic >= 0 && magic < (int)G_N_ELEMENTS(NAMES)
                           ? NAMES[magic] : "LevelBar", &v))
        return JS_EXCEPTION;

    GtkLevelBar *bar = GTK_LEVEL_BAR(w->gtk);

    /*
     * A level says where a reading sits between two ends, so the ends are two
     * and in order.  An end past the other is refused rather than taking it
     * along, as a SpinBox's does: `20..20` is a range a number can be typed in
     * and one no reading has a place in.  GTK takes no end below zero, and said
     * so on the console only.
     */
    if (magic != LEVEL_VALUE) {
        double lo = magic == LEVEL_MIN ? v : gtk_level_bar_get_min_value(bar);
        double hi = magic == LEVEL_MAX ? v : gtk_level_bar_get_max_value(bar);
        char   a[G_ASCII_DTOSTR_BUF_SIZE], b[G_ASCII_DTOSTR_BUF_SIZE];

        g_ascii_formatd(a, sizeof a, "%.15g", v);
        if (v < 0)
            return JS_ThrowRangeError(ctx,
                "%s: %s is below zero, where a LevelBar has no scale",
                NAMES[magic], a);
        if (lo >= hi) {
            g_ascii_formatd(b, sizeof b, "%.15g", magic == LEVEL_MIN ? hi : lo);
            return JS_ThrowRangeError(ctx, magic == LEVEL_MIN
                ? "Min: %s is not below Max, which is %s -- to move both up, set Max first"
                : "Max: %s is not above Min, which is %s -- to move both down, set Min first",
                a, b);
        }
    }

    switch (magic) {
    case LEVEL_VALUE:
        /* Clamped rather than refused, the way a ProgressBar's is: a reading
         * out of range is a reading, and a meter that threw would take the
         * program down for a disk that filled up. */
        gtk_level_bar_set_value(bar, CLAMP(v, gtk_level_bar_get_min_value(bar),
                                              gtk_level_bar_get_max_value(bar)));
        break;
    case LEVEL_MIN: gtk_level_bar_set_min_value(bar, v); break;
    default:        gtk_level_bar_set_max_value(bar, v); break;
    }
    return JS_UNDEFINED;
}

static JSValue level_get_mode(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    return JS_NewString(ctx,
        gtk_level_bar_get_mode(GTK_LEVEL_BAR(w->gtk)) == GTK_LEVEL_BAR_MODE_DISCRETE
            ? "Discrete" : "Continuous");
}

static JSValue level_set_mode(JSContext *ctx, JSValueConst this_val,
                              JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *s = JS_ToCString(ctx, val);
    if (!s)
        return JS_EXCEPTION;

    GtkLevelBarMode mode;
    if (!g_ascii_strcasecmp(s, "Continuous"))    mode = GTK_LEVEL_BAR_MODE_CONTINUOUS;
    else if (!g_ascii_strcasecmp(s, "Discrete")) mode = GTK_LEVEL_BAR_MODE_DISCRETE;
    else {
        JSValue e = JS_ThrowRangeError(ctx,
            "Mode: '%s' is not Continuous or Discrete", s);
        JS_FreeCString(ctx, s);
        return e;
    }
    JS_FreeCString(ctx, s);

    gtk_level_bar_set_mode(GTK_LEVEL_BAR(w->gtk), mode);
    return JS_UNDEFINED;
}

static const JSCFunctionListEntry levelbar_props[] = {
    /* Value -> number
     *   where the reading sits
     */
    JS_CGETSET_MAGIC_DEF("Value", level_get, level_set, LEVEL_VALUE),
    /* Min -> number
     *   the bottom of the scale: zero or more, and below `Max` -- refused
     *   otherwise, since a level needs two ends to sit between. To move both
     *   up, assign `Max` first
     */
    JS_CGETSET_MAGIC_DEF("Min",   level_get, level_set, LEVEL_MIN),
    /* Max -> number
     *   the top. **Default `1`**, which is GTK's own convention for this
     *   control: a fraction, where `0.75` is three quarters. Give it `100` if
     *   a percentage reads better in your arithmetic. Above `Min`, refused
     *   otherwise
     */
    JS_CGETSET_MAGIC_DEF("Max",   level_get, level_set, LEVEL_MAX),
    /* Mode -> string
     *   `Continuous` is a bar that fills; `Discrete` is blocks — five bars of
     *   signal, four blocks of battery — which is what to use when the
     *   underlying reading has steps. Default `"Continuous"`
     */
    JS_CGETSET_DEF("Mode",        level_get_mode, level_set_mode),
    /* Orientation -> string
     *   `Horizontal` `Vertical`. Default `"Horizontal"`
     */
    JS_CGETSET_DEF("Orientation", orient_get, orient_set),
};

static const char *level_options(const char *prop)
{
    if (!strcmp(prop, "Mode"))        return "Continuous,Discrete";
    if (!strcmp(prop, "Orientation")) return "Horizontal,Vertical";
    return NULL;
}


/* ------------------------------------------------------------- Separator */

/*
 * A rule: the line between one group of things and the next.
 *
 * The last of the plain controls to be missing, and it is missing because it is
 * the one nobody notices until a dialog has three groups of fields and nothing
 * between them. It uses less than it used to -- space and a heading say the same
 * thing more quietly -- and that is an argument about taste, not about whether a
 * widget set should have one.
 *
 * **The size it declares is the room, and the rule stands centred in it.** A
 * `GtkSeparator` draws nothing of its own -- it is a `separator` CSS node and
 * the theme paints its *whole allocation* -- so one 76 wide used to come out a
 * 76-wide band of border colour: the square everybody draws once. What a width
 * is wanted for there is the space between two groups, so the runtime reads it
 * that way: the separator keeps its declared size in the layout and the
 * *painted* box shrinks to a one-pixel rule, centred, through a CSS margin.
 * That margin is the load-bearing part -- GTK applies CSS margins when it
 * allocates and does not count them when it measures (`gtk_widget_allocate`,
 * `gtk_widget_adjust_size_request`) -- so a box's cell and a surface's
 * rectangle are exactly what they were, and the room costs the layout nothing.
 *
 * `Orientation` is the same word `Slider` and `ProgressBar` answer to: what the
 * three have in common is `GtkOrientable`. Which axis the room is on follows
 * from it -- the size *across* the rule -- and the other axis keeps its old
 * meaning, a minimum length. `Margin` still applies outside all of it, and the
 * theme still decides the rule's colour: a separator of the twentieth theme
 * looks like that theme's. And `Bounds()` answers the **room**, not the rule --
 * the room plus the rule is what the layout gave the control, which is also
 * what the designer needs to select it by the space it takes.
 */
static void build_separator(BtaWidget *w)
{
    w->gtk = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
}

/*
 * The room the declared size asks for, as the two insets the painted box
 * leaves inside it -- and as the CSS margins that put them there.
 *
 * A size of one or less means *no room*: nothing is inset and the rule fills
 * the box exactly as it always did, which is what `Width: 1` says. The rule is
 * one pixel -- the theme's colour, the runtime's thickness -- and everything
 * the declared size has beyond it is split as evenly as it divides.
 *
 * Called from `bta_widget_relayout`, where every geometry change lands, and
 * from the orientation setter, which is the one that does not go through
 * there. Idempotent: a room that did not change costs the comparison, so the
 * stylesheet is only touched when a number moved.
 */
void bta_separator_room(BtaWidget *w)
{
    bool vertical = gtk_orientable_get_orientation(GTK_ORIENTABLE(w->gtk))
                        == GTK_ORIENTATION_VERTICAL;
    int  cell     = vertical ? w->w : w->h;
    int  before   = 0;
    int  after    = 0;

    if (cell > 1) {
        before = (cell - 1) / 2;
        after  = cell - 1 - before;
    }

    /* The axis matters whenever there is any room: a cell of 2 is no room
     * before and one after, and turned over it must move to the other axis. */
    if (before == w->room_before && after == w->room_after &&
        ((!before && !after) || vertical == w->room_vertical))
        return;

    w->room_before   = before;
    w->room_after    = after;
    w->room_vertical = vertical;
    bta_widget_style_apply(w);
}

/* Width and Height, shadowed: their storing and their relayout are the base
 * accessors', and the room that follows is `bta_separator_room`'s, which
 * `bta_widget_set_geom` reaches through `bta_widget_relayout`. That these two
 * are the class's own is what says in the documentation -- and in the property
 * grid -- that the number means something else here. */
static JSValue separator_get_width(JSContext *ctx, JSValueConst this_val)
{
    return bta_widget_get_geom(ctx, this_val, false);
}

static JSValue separator_set_width(JSContext *ctx, JSValueConst this_val,
                                   JSValueConst val)
{
    return bta_widget_set_geom(ctx, this_val, val, false);
}

static JSValue separator_get_height(JSContext *ctx, JSValueConst this_val)
{
    return bta_widget_get_geom(ctx, this_val, true);
}

static JSValue separator_set_height(JSContext *ctx, JSValueConst this_val,
                                    JSValueConst val)
{
    return bta_widget_set_geom(ctx, this_val, val, true);
}

/* Its own, and not the shared `orient_set`: which axis the room is on is the
 * orientation's to say, and turning one over hands the *other* axis back to
 * the alignment it was declared with -- which is `bta_widget_relayout`'s two
 * steps, `widget_apply_align` and the room. */
static JSValue separator_set_orientation(JSContext *ctx, JSValueConst this_val,
                                         JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    JSValue r = orient_set(ctx, this_val, val);
    if (JS_IsException(r))
        return r;

    bta_widget_relayout(w);
    return r;
}

static const JSCFunctionListEntry separator_props[] = {
    /* Width -> number
     *   the **room** it takes across itself, not the thickness of the rule: a
     *   `Vertical` separator is this wide, and its one-pixel rule stands
     *   centred in it -- `Width: 76` is a rule with 37 pixels of air on each
     *   side. `1` (or less) is a rule with no room. **The container cannot
     *   stretch it into a band**: the axis across the rule is the one a size
     *   means room on, and the rule is one pixel there whatever the container
     *   gives. On a `Horizontal` separator this is the rule's length instead,
     *   and `Height` is the room
     */
    JS_CGETSET_DEF("Width",  separator_get_width,  separator_set_width),
    /* Height -> number
     *   the same on the other axis: the room across a `Horizontal` separator,
     *   and the length of a `Vertical` one
     */
    JS_CGETSET_DEF("Height", separator_get_height, separator_set_height),
    /* Orientation -> string
     *   `Horizontal` `Vertical`. **Which axis the room is on**: the size across
     *   the rule, the other one being a minimum length. Default
     *   `"Horizontal"`. A `Horizontal` separator is a line across, between two
     *   rows of things; a `Vertical` one divides a toolbar
     */
    JS_CGETSET_DEF("Orientation", orient_get, separator_set_orientation),
};

/* ----------------------------------------------------------- ProgressBar */

/*
 * How far along something is, as a percentage.
 *
 * 0 to 100 and not GTK's 0.0 to 1.0: a progress bar is filled in by a loop that
 * counted something, and `done / total * 100` is what that loop has.  Out of
 * range is clamped rather than refused -- a rounding error at the end of a long
 * job is not a bug in the program's arithmetic worth stopping it for.
 */
static void build_progressbar(BtaWidget *w)
{
    w->gtk = gtk_progress_bar_new();
}

enum { PROG_VALUE, PROG_SHOWTEXT };

static JSValue prog_get(JSContext *ctx, JSValueConst this_val, int magic)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    GtkProgressBar *pb = GTK_PROGRESS_BAR(w->gtk);
    if (magic == PROG_SHOWTEXT)
        return JS_NewBool(ctx, gtk_progress_bar_get_show_text(pb));

    /* Rounded, because what GTK keeps is the percentage divided by a hundred and
     * multiplying it back does not always land where it started: 42 comes back
     * as 42.000000000000006, and a property that will not round-trip is one a
     * property grid flickers on and a .form grows a decimal tail in. */
    double pct = gtk_progress_bar_get_fraction(pb) * 100.0;
    return JS_NewFloat64(ctx, round(pct * 10000.0) / 10000.0);
}

static JSValue prog_set(JSContext *ctx, JSValueConst this_val,
                        JSValueConst val, int magic)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    GtkProgressBar *pb = GTK_PROGRESS_BAR(w->gtk);

    if (magic == PROG_SHOWTEXT) {
        int b = JS_ToBool(ctx, val);
        if (b < 0)
            return JS_EXCEPTION;
        gtk_progress_bar_set_show_text(pb, b);
        return JS_UNDEFINED;
    }

    double v;
    if (!bta_to_number(ctx, val, "Value", &v))
        return JS_EXCEPTION;
    gtk_progress_bar_set_fraction(pb, CLAMP(v, 0.0, 100.0) / 100.0);
    return JS_UNDEFINED;
}

static JSValue prog_get_text(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *t = gtk_progress_bar_get_text(GTK_PROGRESS_BAR(w->gtk));
    return JS_NewString(ctx, t ? t : "");
}

/*
 * The text drawn over the bar.  Empty puts GTK's own percentage back, which is
 * what a bar with ShowText and nothing to say should read -- and NULL is how GTK
 * spells that, so an empty string cannot be stored as one.
 */
static JSValue prog_set_text(JSContext *ctx, JSValueConst this_val,
                             JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *t = JS_ToCString(ctx, val);
    if (!t)
        return JS_EXCEPTION;

    gtk_progress_bar_set_text(GTK_PROGRESS_BAR(w->gtk), *t ? t : NULL);
    JS_FreeCString(ctx, t);
    return JS_UNDEFINED;
}

/* For a job whose length nobody knows: the bar says "still working" instead of
 * pretending to a number it does not have. */
static JSValue prog_pulse(JSContext *ctx, JSValueConst this_val,
                          int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    gtk_progress_bar_pulse(GTK_PROGRESS_BAR(w->gtk));
    return JS_UNDEFINED;
}

static const JSCFunctionListEntry progressbar_props[] = {
    /* Value -> number
     *   `0` to `100`, **clamped rather than refused**: a number outside it
     *   lands on the nearest end instead of throwing, because a progress that
     *   is 103% is an arithmetic slip and not a reason to stop the work
     */
    JS_CGETSET_MAGIC_DEF("Value",    prog_get, prog_set, PROG_VALUE),
    /* ShowText -> boolean
     *   draw `Text` inside the bar
     */
    JS_CGETSET_MAGIC_DEF("ShowText", prog_get, prog_set, PROG_SHOWTEXT),
    /* Text -> string
     *   what it reads. **Translated** — and `Fill` is how the numbers stay
     *   out of the catalogue: declare `"{0} of {1} files"` and fill it
     */
    JS_CGETSET_DEF("Text", prog_get_text, prog_set_text),
    /* Orientation -> string
     *   `Horizontal` `Vertical`. Default `"Horizontal"`
     */
    JS_CGETSET_DEF("Orientation", orient_get, orient_set),
    /* Pulse()
     *   one step of the indeterminate animation. For work with no measurable
     *   end, a `Spinner` says it better
     */
    JS_CFUNC_DEF("Pulse", 0, prog_pulse),
};

/* ---------------------------------------------------------------- Slider */

/*
 * A value picked by dragging.  The same four words a SpinBox uses for the same
 * four things -- Value, Min, Max, Step -- because they are the same question
 * asked with the mouse instead of the keyboard.
 */
static void on_slider_changed(GtkRange *r, gpointer user_data)
{
    bta_change_signal(user_data, "Change", bta_change_double(gtk_range_get_value(r)));
}

static void build_slider(BtaWidget *w)
{
    w->gtk = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 100, 1);
    gtk_scale_set_draw_value(GTK_SCALE(w->gtk), FALSE);
    g_signal_connect(w->gtk, "value-changed", G_CALLBACK(on_slider_changed), w);
}

/*
 * The decimals a slider's *value* has: `Decimals`, or as many as `Step` needs
 * when that is more. With `Decimals` alone a slider from 0 to 1 by 0.05 read 0
 * where its `.form` said 0.25, and could only be dragged to its two ends.
 */
static int slider_places(BtaWidget *w)
{
    double step   = gtk_adjustment_get_step_increment(
                        gtk_range_get_adjustment(GTK_RANGE(w->gtk)));
    int    places = 0;

    for (double f = 1; places < 9; places++, f *= 10)
        if (fabs(step * f - round(step * f)) < 1e-9 * f)
            break;
    return MAX(places, gtk_scale_get_digits(GTK_SCALE(w->gtk)));
}

/* What a drag lands on. GTK sets it again from its own digits whenever those
 * or `draw-value` change, so every setter of either ends here. */
static void slider_round(BtaWidget *w)
{
    gtk_range_set_round_digits(GTK_RANGE(w->gtk), slider_places(w));
}

enum { SLIDE_VALUE, SLIDE_MIN, SLIDE_MAX, SLIDE_STEP, SLIDE_SHOWVALUE };

static JSValue slider_get(JSContext *ctx, JSValueConst this_val, int magic)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    GtkRange *r = GTK_RANGE(w->gtk);

    switch (magic) {
    case SLIDE_VALUE: {
        /* Rounded to the decimals it works in, the way a SpinBox reads back:
         * GTK snaps a *dragged* value to them, so a value set from code has to
         * come back the same as the one the user could have landed on. */
        double f = pow(10, slider_places(w));
        return JS_NewFloat64(ctx, round(gtk_range_get_value(r) * f) / f);
    }
    case SLIDE_SHOWVALUE:
        return JS_NewBool(ctx, gtk_scale_get_draw_value(GTK_SCALE(w->gtk)));
    case SLIDE_STEP: {
        GtkAdjustment *a = gtk_range_get_adjustment(r);
        return JS_NewFloat64(ctx, gtk_adjustment_get_step_increment(a));
    }
    default: {
        GtkAdjustment *a = gtk_range_get_adjustment(r);
        return JS_NewFloat64(ctx, magic == SLIDE_MIN
                                      ? gtk_adjustment_get_lower(a)
                                      : gtk_adjustment_get_upper(a));
    }
    }
}

static JSValue slider_set(JSContext *ctx, JSValueConst this_val,
                          JSValueConst val, int magic)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    if (magic == SLIDE_SHOWVALUE) {
        int b = JS_ToBool(ctx, val);
        if (b < 0)
            return JS_EXCEPTION;
        gtk_scale_set_draw_value(GTK_SCALE(w->gtk), b);
        slider_round(w);
        return JS_UNDEFINED;
    }

    static const char *const NAMES[] = { "Value", "Min", "Max", "Step",
                                         "ShowValue" };
    double v;
    if (!bta_to_number(ctx, val,
                       magic >= 0 && magic < (int)G_N_ELEMENTS(NAMES)
                           ? NAMES[magic] : "Slider", &v))
        return JS_EXCEPTION;
    if (magic != SLIDE_VALUE &&
        !range_number_ok(ctx, NAMES[magic], v, magic == SLIDE_STEP))
        return JS_EXCEPTION;

    GtkRange      *r = GTK_RANGE(w->gtk);
    GtkAdjustment *a = gtk_range_get_adjustment(r);

    switch (magic) {
    case SLIDE_VALUE:
        gtk_range_set_value(r, v);
        break;
    case SLIDE_STEP:
        /* Page is what PageUp moves by; ten steps, as the SpinBox does. */
        gtk_adjustment_set_step_increment(a, v);
        gtk_adjustment_set_page_increment(a, v * 10);
        slider_round(w);
        break;
    /* Past the other limit it takes that one along, as a `SpinBox` does. */
    case SLIDE_MIN:
        if (v > gtk_adjustment_get_upper(a))
            gtk_adjustment_set_upper(a, v);
        gtk_adjustment_set_lower(a, v);
        break;
    default:
        if (v < gtk_adjustment_get_lower(a))
            gtk_adjustment_set_lower(a, v);
        gtk_adjustment_set_upper(a, v);
        break;
    }
    /* A spin button brings its value inside a new range; an adjustment leaves
     * it out there, and `Value` answered 50 under a `Max` of 10. */
    if (magic == SLIDE_MIN || magic == SLIDE_MAX)
        gtk_range_set_value(r, CLAMP(gtk_range_get_value(r),
                                     gtk_adjustment_get_lower(a),
                                     gtk_adjustment_get_upper(a)));
    bta_change_settle(w, "Change", bta_change_double(gtk_range_get_value(r)));
    return JS_UNDEFINED;
}

/*
 * How many decimals the slider works in.
 *
 * `Decimals` and not GTK's `digits`, because a `SpinBox` already calls this
 * `Decimals` and it is the same question asked of the same kind of number. It is
 * a rounding and not only a label: the value the slider reports is snapped to
 * it, so a slider of whole numbers cannot hand a program 7.0000001.
 */
static JSValue slider_get_decimals(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewInt32(ctx, gtk_scale_get_digits(GTK_SCALE(w->gtk)));
}

static JSValue slider_set_decimals(JSContext *ctx, JSValueConst this_val,
                                   JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int32_t n;
    if (!bta_to_int(ctx, val, "Decimals", &n))
        return JS_EXCEPTION;
    if (n < 0)
        return JS_ThrowRangeError(ctx, "Decimals: %d is not a number of "
                                       "decimals", n);

    gtk_scale_set_digits(GTK_SCALE(w->gtk), n);
    slider_round(w);
    return JS_UNDEFINED;
}

/* Which end the low values are at.  A volume that fills upwards and a vertical
 * slider that starts at the top are the same widget with this turned over. */
static JSValue slider_get_inverted(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewBool(ctx, gtk_range_get_inverted(GTK_RANGE(w->gtk)));
}

static JSValue slider_set_inverted(JSContext *ctx, JSValueConst this_val,
                                   JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int b = JS_ToBool(ctx, val);
    if (b < 0)
        return JS_EXCEPTION;

    gtk_range_set_inverted(GTK_RANGE(w->gtk), b);
    return JS_UNDEFINED;
}

/* Where the number shows, for the sliders that show one (`ShowValue`). */
static JSValue slider_get_valuepos(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    switch (gtk_scale_get_value_pos(GTK_SCALE(w->gtk))) {
    case GTK_POS_LEFT:   return JS_NewString(ctx, "Left");
    case GTK_POS_RIGHT:  return JS_NewString(ctx, "Right");
    case GTK_POS_BOTTOM: return JS_NewString(ctx, "Bottom");
    default:             return JS_NewString(ctx, "Top");
    }
}

static JSValue slider_set_valuepos(JSContext *ctx, JSValueConst this_val,
                                   JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *s = JS_ToCString(ctx, val);
    if (!s)
        return JS_EXCEPTION;

    GtkPositionType p;
    if      (!g_ascii_strcasecmp(s, "Top"))    p = GTK_POS_TOP;
    else if (!g_ascii_strcasecmp(s, "Bottom")) p = GTK_POS_BOTTOM;
    else if (!g_ascii_strcasecmp(s, "Left"))   p = GTK_POS_LEFT;
    else if (!g_ascii_strcasecmp(s, "Right"))  p = GTK_POS_RIGHT;
    else {
        JSValue e = JS_ThrowRangeError(ctx, "ValuePosition: '%s' is not Top, "
                                            "Bottom, Left or Right", s);
        JS_FreeCString(ctx, s);
        return e;
    }
    JS_FreeCString(ctx, s);

    gtk_scale_set_value_pos(GTK_SCALE(w->gtk), p);
    return JS_UNDEFINED;
}

/*
 * A tick on the rail, with a word under it if one is given.
 *
 * `Mark` and `ClearMarks`, which is what a `SourceEditor` calls the same idea --
 * something put *at* a place rather than a property of the whole. It is the
 * difference between a slider one drags blind and one that says where *Normal*
 * is; and the value the drag settles on snaps to a mark when it lands near it,
 * which is GTK's doing and the reason a mark is worth more than a label beside
 * the widget.
 */
static JSValue slider_mark(JSContext *ctx, JSValueConst this_val,
                           int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    double at;
    if (argc < 1 || JS_ToFloat64(ctx, &at, argv[0]))
        return JS_ThrowTypeError(ctx, "Mark(value, text) needs a value");

    const char *text = NULL;
    if (argc > 1 && !JS_IsUndefined(argv[1]) && !JS_IsNull(argv[1])) {
        text = JS_ToCString(ctx, argv[1]);
        if (!text)
            return JS_EXCEPTION;
    }

    /* Under a horizontal rail and beside a vertical one, which is where a
     * reading goes on each: the caller is saying what, not where. */
    GtkPositionType where =
        gtk_orientable_get_orientation(GTK_ORIENTABLE(w->gtk)) ==
            GTK_ORIENTATION_VERTICAL ? GTK_POS_RIGHT : GTK_POS_BOTTOM;

    gtk_scale_add_mark(GTK_SCALE(w->gtk), at, where, text);
    if (text)
        JS_FreeCString(ctx, text);
    return JS_UNDEFINED;
}

static JSValue slider_clear_marks(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    gtk_scale_clear_marks(GTK_SCALE(w->gtk));
    return JS_UNDEFINED;
}

static const JSCFunctionListEntry slider_props[] = {
    /* Value -> number
     *   where it sits
     */
    JS_CGETSET_MAGIC_DEF("Value",     slider_get, slider_set, SLIDE_VALUE),
    /* Min -> number
     *   the floor. **Declare it before `Value`**, as in a `SpinBox`: a value
     *   under it is brought up to it, with a `Change`. Above `Max` it takes
     *   `Max` along. Default `0`
     */
    JS_CGETSET_MAGIC_DEF("Min",       slider_get, slider_set, SLIDE_MIN),
    /* Max -> number
     *   the ceiling, likewise: a value over it is brought down. Default
     *   `100`, which is what a percentage wants
     */
    JS_CGETSET_MAGIC_DEF("Max",       slider_get, slider_set, SLIDE_MAX),
    /* Step -> number
     *   what an arrow key moves; Page moves ten of them. Above zero, refused
     *   otherwise. `Value` has at least the decimals this needs. Default `1`
     */
    JS_CGETSET_MAGIC_DEF("Step",      slider_get, slider_set, SLIDE_STEP),
    /* ShowValue -> boolean
     *   draw the number beside the rail — worth it when the number means
     *   something to the user, and noise when it does not
     */
    JS_CGETSET_MAGIC_DEF("ShowValue", slider_get, slider_set, SLIDE_SHOWVALUE),
    /* Decimals -> number
     *   how many places the number it draws has, and the ones `Value` is
     *   rounded to, unless `Step` needs more. Default `0`
     */
    JS_CGETSET_DEF("Decimals",      slider_get_decimals, slider_set_decimals),
    /* Inverted -> boolean
     *   put the high end where the low one was
     */
    JS_CGETSET_DEF("Inverted",      slider_get_inverted, slider_set_inverted),
    /* ValuePosition -> string
     *   which side that number sits on: `Top` `Bottom` `Left` `Right`.
     *   Default `"Top"`
     */
    JS_CGETSET_DEF("ValuePosition", slider_get_valuepos, slider_set_valuepos),
    /* Orientation -> string
     *   `Horizontal` or `Vertical`. A vertical slider reads bottom to top.
     *   Default `"Horizontal"`
     */
    JS_CGETSET_DEF("Orientation", orient_get, orient_set),
    /* Mark(value, [text])
     *   a tick at that value, with an optional label under it
     */
    JS_CFUNC_DEF("Mark",       2, slider_mark),
    /* ClearMarks()
     *   takes them all off
     */
    JS_CFUNC_DEF("ClearMarks", 0, slider_clear_marks),
};

static const char *slider_options(const char *prop)
{
    if (!strcmp(prop, "ValuePosition")) return "Top,Bottom,Left,Right";
    return orient_options(prop);
}

/* --------------------------------------------- DatePicker and Calendar */

/*
 * Two controls over one GtkCalendar: a date on one line, and the month itself.
 *
 * GTK has a calendar and no date field, so the field is made here: a menu button
 * that reads as the date it holds, with the calendar in its popover.  What that
 * buys over a bare calendar is room -- a calendar is the size of a month, and a
 * form asking for a birthday has a line for it.  `Calendar` is the other answer
 * to the same question, for the form that has the room and wants the month
 * visible; it comes after the picker in this file and shares everything above
 * `build_datepicker` with it.
 *
 * `Value` is an ISO date ("2026-08-11") and not a Date object, because a `.form`
 * is JSON: a value that cannot be written down is one the designer cannot edit
 * and the serialiser would drop.  `Format` is what the button *reads* (strftime),
 * so the string a program compares and the text a person recognises do not have
 * to be the same one.
 *
 * The shared part is bigger than it looks, and it is why the two live together:
 * one parser, one complaint, one relabel that knows it has nothing to say
 * without a button, and one page-turn handler -- which is the thing neither
 * control could get right alone (see `on_date_page`).
 */
#define CAL_KEY    "bta-calendar"
#define FORMAT_KEY "bta-date-format"
#define DATE_ISO   "%Y-%m-%d"

/*
 * No date at all, which is a state GTK does not have.
 *
 * A `GtkCalendar` always holds a day -- there is no null in it and nowhere to
 * put one -- so a picker that starts on today answered *today* for a field
 * nobody filled in, and an optional date could not come back empty from the
 * screen it was edited on. That is not a missing convenience: `Field.Date`
 * already spells the empty one `""` and lets it through when the field is not
 * required, so the control was writing a date the program never meant, silently
 * and into the record. Found by `data-plan.md`, which wrote it down as the limit
 * that keeps an optional date from making the round trip.
 *
 * So the flag is ours and the calendar underneath is left holding whatever it
 * held: that is what the popover opens on, and it is why browsing months in an
 * empty picker does not fill it in. The empty state ends when a day is chosen,
 * which is the one gesture that means *this date*.
 *
 * **It is the field's and not the month's.** A `Calendar` is a drawing of a
 * month with a day on it, and there is no way to draw one with none -- so it
 * refuses `""` rather than accepting it and lying, which is the same call
 * `Style` makes about a class name it could never resolve.
 */
#define EMPTY_KEY  "bta-date-empty"
/* What the button reads with no date in it. An em dash and not a blank, which
 * is a button the size of its own padding and reads as broken; `Placeholder`
 * is there for the form that wants to say it in words, and is prose like a
 * `TextBox`'s. */
#define HOLDER_KEY "bta-date-placeholder"
#define DATE_NONE  "\u2014"

/* A DatePicker is a menu button with a calendar in its popover; a Calendar is
 * the calendar. Only the first can be empty, and this is the question the rest
 * of the file already asks to tell them apart. */
static gboolean date_is_picker(BtaWidget *w)
{
    return GTK_IS_MENU_BUTTON(w->gtk);
}

static gboolean date_empty(BtaWidget *w)
{
    return g_object_get_data(G_OBJECT(w->gtk), EMPTY_KEY) != NULL;
}

static void date_set_empty(BtaWidget *w, gboolean empty)
{
    g_object_set_data(G_OBJECT(w->gtk), EMPTY_KEY,
                      empty ? GINT_TO_POINTER(1) : NULL);
}

static const char *date_placeholder(BtaWidget *w)
{
    const char *t = g_object_get_data(G_OBJECT(w->gtk), HOLDER_KEY);
    return t && *t ? t : DATE_NONE;
}

/* A `Calendar` *is* the calendar; a `DatePicker` keeps one in its popover.  That
 * is the whole difference between the two controls, so it is the only thing the
 * code below asks about. */
static GtkCalendar *date_calendar(BtaWidget *w)
{
    if (GTK_IS_CALENDAR(w->gtk))
        return GTK_CALENDAR(w->gtk);
    return GTK_CALENDAR(g_object_get_data(G_OBJECT(w->gtk), CAL_KEY));
}

static const char *date_format(BtaWidget *w)
{
    const char *f = g_object_get_data(G_OBJECT(w->gtk), FORMAT_KEY);
    return f && *f ? f : DATE_ISO;
}

/*
 * "YYYY-MM-DD" and nothing else.  Refused and not guessed: a date the program
 * did not mean is worse than being told the string was not one.  `%n` is what
 * rejects a tail, and `g_date_valid_dmy` is what rejects the 30th of February.
 */
static gboolean date_parse(const char *s, int *y, int *m, int *d)
{
    int end = 0;

    if (sscanf(s, "%4d-%2d-%2d%n", y, m, d, &end) != 3 || s[end] != '\0')
        return FALSE;
    return g_date_valid_dmy((GDateDay)*d, (GDateMonth)*m, (GDateYear)*y);
}

/* Named by the member that was given the string, since `Value`, `Mark` and
 * `Unmark` all take one and the complaint has to say which. */
static JSValue date_refuse(JSContext *ctx, const char *what, const char *s)
{
    return JS_ThrowRangeError(ctx, "%s: '%s' is not a date "
                                   "(expected YYYY-MM-DD)", what, s);
}

/* The button says what the calendar holds, in whatever Format asked for -- and
 * a `Calendar` has no button, so there is nothing to say. */
static void date_relabel(BtaWidget *w)
{
    if (!GTK_IS_MENU_BUTTON(w->gtk))
        return;

    if (date_empty(w)) {
        gtk_menu_button_set_label(GTK_MENU_BUTTON(w->gtk), date_placeholder(w));
        return;
    }

    GDateTime *when = gtk_calendar_get_date(date_calendar(w));
    char      *text = g_date_time_format(when, date_format(w));

    gtk_menu_button_set_label(GTK_MENU_BUTTON(w->gtk), text ? text : "");
    g_free(text);
    g_date_time_unref(when);
}

/* The value as one number, to tell two apart: 0 is the empty date. */
static gint64 date_said(BtaWidget *w)
{
    if (date_empty(w))
        return 0;

    GDateTime *when = gtk_calendar_get_date(date_calendar(w));
    gint64     said = g_date_time_get_year(when) * 10000 +
                      g_date_time_get_month(when) * 100 +
                      g_date_time_get_day_of_month(when);

    g_date_time_unref(when);
    return said;
}

/* Choosing a day is the gesture that means *this date*, so it is what ends the
 * empty state -- and the only thing that does. */
static void on_date_selected(GtkCalendar *cal, gpointer user_data)
{
    BtaWidget *w = user_data;

    date_set_empty(w, FALSE);
    date_relabel(w);
    bta_change_raise(w, "Change", date_said(w));
}

#define MARKS_KEY "bta-calendar-marks"

/* The dates marked, earliest first -- ISO text sorts chronologically, which is
 * the one thing the format was designed for.  NULL until something is marked:
 * most calendars never are, and an empty array on every one of them is a cost
 * for nothing. */
static GPtrArray *cal_marks(BtaWidget *w, gboolean create)
{
    GPtrArray *marks = g_object_get_data(G_OBJECT(w->gtk), MARKS_KEY);

    if (!marks && create) {
        marks = g_ptr_array_new_with_free_func(g_free);
        g_object_set_data_full(G_OBJECT(w->gtk), MARKS_KEY, marks,
                               (GDestroyNotify)g_ptr_array_unref);
    }
    return marks;
}

/* Where a date is, or where it would go: the index, and whether it is there. */
static guint cal_marks_find(GPtrArray *marks, const char *iso, gboolean *found)
{
    guint i = 0;

    *found = FALSE;
    if (!marks)
        return 0;

    for (; i < marks->len; i++) {
        int cmp = strcmp(g_ptr_array_index(marks, i), iso);
        if (cmp == 0) { *found = TRUE; return i; }
        if (cmp > 0)                   return i;
    }
    return i;
}

static void cal_apply_marks(BtaWidget *w)
{
    GtkCalendar *cal   = date_calendar(w);
    GPtrArray   *marks = cal_marks(w, FALSE);

    gtk_calendar_clear_marks(cal);
    if (!marks || !marks->len)
        return;

    GDateTime *when  = gtk_calendar_get_date(cal);
    int        year  = g_date_time_get_year(when);
    int        month = g_date_time_get_month(when);
    g_date_time_unref(when);

    for (guint i = 0; i < marks->len; i++) {
        int y = 0, m = 0, d = 0;
        if (date_parse(g_ptr_array_index(marks, i), &y, &m, &d) &&
            y == year && m == month)
            gtk_calendar_mark_day(cal, (guint)d);
    }
}

/*
 * Turning the page, by hand or by an assignment that lands in another month.
 *
 * **This is a change of value and not a change of view**, which is the whole
 * reason it is connected: GTK has one date and no separate notion of the month on
 * screen, so `Value` follows the page.  Measured before it was believed -- two
 * presses of the calendar's next-month arrow moved `Value` from 2026-03-08 to
 * 2026-05-08 and raised nothing at all, and a `DatePicker` did the same behind a
 * button whose label still read March.  So all three answers are brought back
 * together here: the marks in view, the button's label, and the event.
 */
static void on_date_page(GObject *cal, GParamSpec *spec, gpointer user_data)
{
    BtaWidget *w = user_data;

    cal_apply_marks(w);
    date_relabel(w);

    /* `Change` is raised through `date_said`, since `notify` repeats itself when
     * the handler turns the page. Unless there is no date: then the page is a page and nothing else --
     * looking through the months of an empty picker for the one wanted must not
     * fill it in on the way, and `Value` did not change, so neither did
     * anything to raise `Change` about. */
    if (!date_empty(w))
        bta_change_signal(w, "Change", date_said(w));
}

static void build_datepicker(BtaWidget *w)
{
    GtkWidget *cal = gtk_calendar_new();
    GtkWidget *pop = gtk_popover_new();

    gtk_popover_set_child(GTK_POPOVER(pop), cal);

    w->gtk = gtk_menu_button_new();
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(w->gtk), pop);
    g_object_set_data(G_OBJECT(w->gtk), CAL_KEY, cal);

    /* The calendar is not the widget and lives in a surface of its own, so the
     * finaliser's sweep cannot find this handler: it has to be told. */
    g_signal_connect(cal, "day-selected", G_CALLBACK(on_date_selected), w);
    g_signal_connect(cal, "notify::month", G_CALLBACK(on_date_page), w);
    g_signal_connect(cal, "notify::year",  G_CALLBACK(on_date_page), w);
    bta_widget_watch(w, cal);

    date_relabel(w);            /* today, until someone says otherwise */
}

static JSValue date_get_value(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    /* `""` and not null: it is what `Field.Date` calls an empty date, what a
     * `.form` can write down, and what a `TextBox` answers when it holds
     * nothing. One spelling for the whole road. */
    if (date_empty(w))
        return JS_NewString(ctx, "");

    GDateTime *when = gtk_calendar_get_date(date_calendar(w));
    char      *iso  = g_date_time_format(when, DATE_ISO);
    JSValue    out  = JS_NewString(ctx, iso ? iso : "");

    g_free(iso);
    g_date_time_unref(when);
    return out;
}

static JSValue date_set_value(JSContext *ctx, JSValueConst this_val,
                              JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *s = JS_ToCString(ctx, val);
    if (!s)
        return JS_EXCEPTION;

    if (!*s) {
        JS_FreeCString(ctx, s);

        if (!date_is_picker(w))
            return JS_ThrowRangeError(ctx, "Value: a Calendar always has a day "
                                           "on it and cannot be empty -- the "
                                           "empty date is a DatePicker's");

        /* The calendar keeps the date it had: it is what the popover opens on,
         * and picking a day out of the month one was already looking at is the
         * ordinary way back out of empty. */
        bool had = !date_empty(w);

        date_set_empty(w, TRUE);
        date_relabel(w);
        if (had)
            bta_change_raise(w, "Change", 0);
        return JS_UNDEFINED;
    }

    int y = 0, m = 0, d = 0;
    if (!date_parse(s, &y, &m, &d)) {
        JSValue e = date_refuse(ctx, "Value", s);
        JS_FreeCString(ctx, s);
        return e;
    }
    JS_FreeCString(ctx, s);

    gint64 was = date_said(w);

    date_set_empty(w, FALSE);

    GtkCalendar *cal = date_calendar(w);

    /*
     * One assignment, one event, whichever GTK this is.  `set_day`/`set_month`/
     * `set_year` are 4.14 and the runtime's floor is 4.10, so on the older GTK
     * the whole date goes in through `select_day` -- deprecated only in 4.20,
     * where the guarded branch is the one compiled.  **Both** handlers are
     * blocked either way: `notify::month` is a change of value too (see
     * `on_date_page`), so an assignment that lands in another month would raise
     * it on the way and again at the end.  The same bargain Switcher.Reorder
     * makes, and the reason the day goes to 1 first in the setters: standing on
     * the 31st and moving to February would otherwise clamp on the way through.
     */
    g_signal_handlers_block_by_func(cal, G_CALLBACK(on_date_selected), w);
    g_signal_handlers_block_by_func(cal, G_CALLBACK(on_date_page), w);
#if GTK_CHECK_VERSION(4, 14, 0)
    gtk_calendar_set_day(cal, 1);
    gtk_calendar_set_year(cal, y);
    gtk_calendar_set_month(cal, m - 1);        /* GTK counts months from zero */
    gtk_calendar_set_day(cal, d);
#else
    {
        GDateTime *date = g_date_time_new_local(y, m, d, 0, 0, 0);
        if (date) {
            gtk_calendar_select_day(cal, date);
            g_date_time_unref(date);
        }
    }
#endif
    g_signal_handlers_unblock_by_func(cal, G_CALLBACK(on_date_page), w);
    g_signal_handlers_unblock_by_func(cal, G_CALLBACK(on_date_selected), w);

    cal_apply_marks(w);            /* the month on screen may be another one */
    date_relabel(w);
    if (date_said(w) != was)
        bta_change_raise(w, "Change", date_said(w));
    return JS_UNDEFINED;
}

static JSValue date_get_format(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewString(ctx, date_format(w));
}

static JSValue date_set_format(JSContext *ctx, JSValueConst this_val,
                               JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *f = JS_ToCString(ctx, val);
    if (!f)
        return JS_EXCEPTION;

    g_object_set_data_full(G_OBJECT(w->gtk), FORMAT_KEY, g_strdup(f), g_free);
    JS_FreeCString(ctx, f);

    date_relabel(w);
    return JS_UNDEFINED;
}

static JSValue date_get_placeholder(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewString(ctx, date_placeholder(w));
}

static JSValue date_set_placeholder(JSContext *ctx, JSValueConst this_val,
                                    JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *t = JS_ToCString(ctx, val);
    if (!t)
        return JS_EXCEPTION;

    /* `""` restores the em dash rather than blanking the button, the way `""`
     * on a colour restores the theme's: nothing said is not the same as *say
     * nothing*, and a button with no label at all is the size of its padding. */
    g_object_set_data_full(G_OBJECT(w->gtk), HOLDER_KEY, g_strdup(t), g_free);
    JS_FreeCString(ctx, t);

    date_relabel(w);
    return JS_UNDEFINED;
}

static const JSCFunctionListEntry datepicker_props[] = {
    /* Value -> string
     *   the date as `"YYYY-MM-DD"` — the same text a
     *   [`Day`](docs/llm/library.md#day) works in, which is what makes a date
     *   in this runtime comparable, sortable and storable without a timezone
     *   ever entering it. Default is today
     */
    JS_CGETSET_DEF("Value",  date_get_value,  date_set_value),
    /* Format -> string
     *   a strftime pattern — `"%d/%m/%Y"`, `"%e %B %Y"` — for what the
     *   **button** shows. It does not change `Value`, which is always ISO
     */
    JS_CGETSET_DEF("Format", date_get_format, date_set_format),
    /* Placeholder -> string
     *   what the button reads while `Value` is `""`. Default `"—"`; `""`
     *   restores the dash. **Translated**
     */
    JS_CGETSET_DEF("Placeholder", date_get_placeholder, date_set_placeholder),
};

/* ------------------------------------------- Calendar: the month itself */

/*
 * The month itself, on the form.
 *
 * `DatePicker` is this control behind a button, and the two are a build function
 * apart: there the calendar lives in a popover, here it *is* the widget.  Which
 * one a form wants is a question of room -- a field asking for a birthday has a
 * line for it, and an agenda showing which days are taken has a month -- so both
 * exist over the same `Value`, the same ISO text and the same `Change`.  Nothing
 * below is a second spelling of anything above: the value, the parsing and the
 * complaint are the ones `DatePicker` already had.
 *
 * What only this one can do is **mark** days, which is why it is worth having and
 * not just a popover pinned open: a month with the taken days marked is what a
 * calendar is for, and a popover has nowhere to say it.
 *
 * **A mark here is a date and GTK's is a day of the month.**
 * `gtk_calendar_mark_day` takes a number from 1 to 31 and puts the mark on
 * whatever month is on screen, so marking the 4th and turning the page shows the
 * 4th of the next month marked as well.  That is never what an application
 * means, so what is kept is the list of dates and the marks in view are
 * re-applied whenever the month changes.  The list is the truth and GTK's marks
 * are a drawing of the part of it that is visible.
 */
static void build_calendar(BtaWidget *w)
{
    w->gtk = gtk_calendar_new();

    g_signal_connect(w->gtk, "day-selected", G_CALLBACK(on_date_selected), w);
    g_signal_connect(w->gtk, "notify::month", G_CALLBACK(on_date_page), w);
    g_signal_connect(w->gtk, "notify::year",  G_CALLBACK(on_date_page), w);
}

/* The three parts of a month GTK can leave off, so a calendar can be the whole
 * page of a wall calendar or the bare grid under a heading the form drew. */
enum { CAL_HEADING, CAL_DAYNAMES, CAL_WEEKS };

static JSValue cal_get_shows(JSContext *ctx, JSValueConst this_val, int magic)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    GtkCalendar *cal = date_calendar(w);
    gboolean     on  = magic == CAL_HEADING  ? gtk_calendar_get_show_heading(cal)
                     : magic == CAL_DAYNAMES ? gtk_calendar_get_show_day_names(cal)
                                             : gtk_calendar_get_show_week_numbers(cal);
    return JS_NewBool(ctx, on);
}

static JSValue cal_set_shows(JSContext *ctx, JSValueConst this_val,
                             JSValueConst val, int magic)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int b = JS_ToBool(ctx, val);
    if (b < 0)
        return JS_EXCEPTION;

    GtkCalendar *cal = date_calendar(w);
    switch (magic) {
    case CAL_HEADING:  gtk_calendar_set_show_heading(cal, b);      break;
    case CAL_DAYNAMES: gtk_calendar_set_show_day_names(cal, b);    break;
    default:           gtk_calendar_set_show_week_numbers(cal, b); break;
    }
    return JS_UNDEFINED;
}

static JSValue cal_get_marks(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    JSValue    arr   = JS_NewArray(ctx);
    GPtrArray *marks = cal_marks(w, FALSE);

    for (guint i = 0; marks && i < marks->len; i++)
        JS_SetPropertyUint32(ctx, arr, i,
                             JS_NewString(ctx, g_ptr_array_index(marks, i)));
    return arr;
}

/* Mark and Unmark take the argument the same way and differ in what they do
 * with the answer, so the reading and the complaint are written once. */
static JSValue cal_mark_arg(JSContext *ctx, JSValueConst this_val,
                            JSValueConst val, const char *what,
                            BtaWidget **out, char **iso)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *s = JS_ToCString(ctx, val);
    if (!s)
        return JS_EXCEPTION;

    int y = 0, m = 0, d = 0;
    if (!date_parse(s, &y, &m, &d)) {
        JSValue e = date_refuse(ctx, what, s);
        JS_FreeCString(ctx, s);
        return e;
    }

    /* Normalised, so "2026-9-4" and "2026-09-04" are one mark and not two, and
     * so the list sorts by strcmp. */
    *iso = g_strdup_printf("%04d-%02d-%02d", y, m, d);
    JS_FreeCString(ctx, s);
    *out = w;
    return JS_UNDEFINED;
}

static JSValue cal_mark(JSContext *ctx, JSValueConst this_val,
                        int argc, JSValueConst *argv)
{
    BtaWidget *w   = NULL;
    char      *iso = NULL;
    JSValue    bad = cal_mark_arg(ctx, this_val, argc > 0 ? argv[0] : JS_UNDEFINED,
                                  "Mark", &w, &iso);
    if (JS_IsException(bad))
        return bad;

    GPtrArray *marks = cal_marks(w, TRUE);
    gboolean   found = FALSE;
    guint      at    = cal_marks_find(marks, iso, &found);

    if (found) g_free(iso);                       /* marked twice is marked once */
    else       g_ptr_array_insert(marks, (int)at, iso);

    cal_apply_marks(w);
    return JS_UNDEFINED;
}

static JSValue cal_unmark(JSContext *ctx, JSValueConst this_val,
                          int argc, JSValueConst *argv)
{
    BtaWidget *w   = NULL;
    char      *iso = NULL;
    JSValue    bad = cal_mark_arg(ctx, this_val, argc > 0 ? argv[0] : JS_UNDEFINED,
                                  "Unmark", &w, &iso);
    if (JS_IsException(bad))
        return bad;

    GPtrArray *marks = cal_marks(w, FALSE);
    gboolean   found = FALSE;
    guint      at    = cal_marks_find(marks, iso, &found);

    g_free(iso);
    if (found)
        g_ptr_array_remove_index(marks, at);      /* unmarking what is not marked
                                                   * is not an error: it is the
                                                   * state the caller asked for */
    cal_apply_marks(w);
    return JS_UNDEFINED;
}

static JSValue cal_clear_marks(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    GPtrArray *marks = cal_marks(w, FALSE);
    if (marks && marks->len)
        g_ptr_array_remove_range(marks, 0, marks->len);

    cal_apply_marks(w);
    return JS_UNDEFINED;
}

static const JSCFunctionListEntry calendar_props[] = {
    /* Value -> string
     *   the chosen day as `"YYYY-MM-DD"` — the same text a
     *   [`Day`](docs/llm/library.md#day) works in. Default is today
     */
    JS_CGETSET_DEF("Value", date_get_value, date_set_value),
    /* ShowHeading -> boolean
     *   the month and year above the grid. Default `true`
     */
    JS_CGETSET_MAGIC_DEF("ShowHeading",     cal_get_shows, cal_set_shows, CAL_HEADING),
    /* ShowDayNames -> boolean
     *   the row of weekday names. Default `true`
     */
    JS_CGETSET_MAGIC_DEF("ShowDayNames",    cal_get_shows, cal_set_shows, CAL_DAYNAMES),
    /* ShowWeekNumbers -> boolean
     *   the week number down the side. Default `false`, and worth turning on
     *   where people plan in weeks
     */
    JS_CGETSET_MAGIC_DEF("ShowWeekNumbers", cal_get_shows, cal_set_shows, CAL_WEEKS),
    /* Marks
     *   the dates marked, as `"YYYY-MM-DD"` strings, earliest first
     */
    JS_CGETSET_DEF("Marks", cal_get_marks, NULL),
    /* Mark(date)
     *   marks that date. Marking one twice marks it once
     */
    JS_CFUNC_DEF("Mark",       1, cal_mark),
    /* Unmark(date)
     *   takes that one off. One that was not marked is not an error
     */
    JS_CFUNC_DEF("Unmark",     1, cal_unmark),
    /* ClearMarks()
     *   takes them all off
     */
    JS_CFUNC_DEF("ClearMarks", 0, cal_clear_marks),
};

/* ------------------------------------------------------------ ColorButton */

/*
 * A swatch that opens the desktop's colour chooser. **One widget: the swatch.**
 *
 * GtkColorDialogButton is the swatch; what it has no idea of is *no colour*, and
 * here that is a real value: `Background = ""` means "whatever the theme says",
 * which is the state most controls are in and the one a person needs a way back
 * to. `Value = ""` is that way back, and it is the whole of it.
 *
 * There was a clear button beside it, in a box that this file made, and the
 * affordance had exactly one user: the IDE's property grid, a program that
 * builds rows of controls for a living. It puts its own clear beside the swatch
 * now, and a widget that is a swatch is a swatch.
 *
 * **It does not make `Style = "flat"` work, and that was measured.** The class
 * lands on this widget now rather than on a box of ours, but a
 * GtkColorDialogButton is itself a composite -- its CSS node is `colorbutton`
 * with a `button` inside -- and Adwaita writes `button.flat`. So the rule still
 * cannot reach it, and there is nothing left here to remove that would change
 * that: the remaining nesting is GTK's own. What the project's own stylesheet
 * can now say is `colorbutton.mine`, which before went to a box.
 *
 * Value is the colour as a CSS string, `""` for none -- exactly what Background
 * and Foreground take, so this control edits them without anything in between.
 */
#define COLORBTN_VALUE_KEY "bta-colorbutton-value"
#define COLORBTN_MUTE_KEY  "bta-colorbutton-mute"

static const char *colorbtn_stored(BtaWidget *w)
{
    const char *s = g_object_get_data(G_OBJECT(w->gtk), COLORBTN_VALUE_KEY);
    return s ? s : "";
}

static void colorbtn_store(BtaWidget *w, const char *css)
{
    g_object_set_data_full(G_OBJECT(w->gtk), COLORBTN_VALUE_KEY,
                           g_strdup(css ? css : ""), g_free);
}

/* Assigning the swatch makes GTK notify, and that notification is our own
 * doing rather than the user's -- muted so Change means "it changed", not
 * "something wrote to it". */
#define COLORBTN_SHOWN_KEY "bta-colorbutton-shown"

static void colorbtn_show(BtaWidget *w, const GdkRGBA *rgba)
{
    g_object_set_data_full(G_OBJECT(w->gtk), COLORBTN_SHOWN_KEY,
                           gdk_rgba_copy(rgba), (GDestroyNotify)gdk_rgba_free);
    g_object_set_data(G_OBJECT(w->gtk), COLORBTN_MUTE_KEY, GINT_TO_POINTER(1));
    gtk_color_dialog_button_set_rgba(GTK_COLOR_DIALOG_BUTTON(w->inner), rgba);
    g_object_set_data(G_OBJECT(w->gtk), COLORBTN_MUTE_KEY, NULL);
}

static void on_colorbtn_rgba(GObject *src, GParamSpec *spec, gpointer user_data)
{
    BtaWidget *w = user_data;

    if (g_object_get_data(G_OBJECT(w->gtk), COLORBTN_MUTE_KEY))
        return;

    const GdkRGBA *rgba = gtk_color_dialog_button_get_rgba(
        GTK_COLOR_DIALOG_BUTTON(w->inner));

    /* What `colorbtn_show` put there, reported late: `notify` holds it back
     * while its own handler runs, and the mute is off by the time it comes. */
    const GdkRGBA *put = g_object_get_data(G_OBJECT(w->gtk), COLORBTN_SHOWN_KEY);
    if (put && rgba && gdk_rgba_equal(put, rgba))
        return;
    g_object_set_data(G_OBJECT(w->gtk), COLORBTN_SHOWN_KEY, NULL);

    char *css = rgba ? gdk_rgba_to_string(rgba) : NULL;

    colorbtn_store(w, css);
    g_free(css);

    bta_emit(w, "Change", 0, NULL);
}

static void build_colorbutton(BtaWidget *w)
{
    GtkColorDialog *dialog = gtk_color_dialog_new();

    w->gtk   = gtk_color_dialog_button_new(dialog);   /* takes the dialog */
    w->inner = w->gtk;

    colorbtn_store(w, "");
    /* Transparent is what "none" looks like on a swatch: GTK draws the
     * chequerboard, which reads as nothing rather than as black. */
    colorbtn_show(w, &(GdkRGBA){ 0, 0, 0, 0 });

    /* On `gtk` itself now, so the finaliser's own sweep finds it and there is
     * nothing to `bta_widget_watch`. */
    g_signal_connect(w->gtk, "notify::rgba", G_CALLBACK(on_colorbtn_rgba), w);
}

static JSValue colorbtn_get_value(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewString(ctx, colorbtn_stored(w));
}

static JSValue colorbtn_set_value(JSContext *ctx, JSValueConst this_val,
                                  JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *s = JS_ToCString(ctx, val);
    if (!s)
        return JS_EXCEPTION;

    GdkRGBA rgba = { 0, 0, 0, 0 };
    bool    some = *s && gdk_rgba_parse(&rgba, s);

    bool same = !strcmp(colorbtn_stored(w), some ? s : "");

    colorbtn_show(w, &rgba);
    colorbtn_store(w, some ? s : "");

    JS_FreeCString(ctx, s);
    if (same)
        return JS_UNDEFINED;

    /* Like a TextBox's Text: assigning it goes out to GTK and comes back as a
     * real change, which is the round trip worth having. */
    bta_emit(w, "Change", 0, NULL);
    return JS_UNDEFINED;
}

static const JSCFunctionListEntry colorbutton_props[] = {
    /* Value -> string
     *   what was chosen, as an `rgb(…)` or `rgba(…)` string — **what
     *   `Background`, `Foreground` and `Painter.Color` take**, so a colour
     *   goes from this control to whatever is drawn with it and nothing has
     *   to parse anything. `""` is no colour, and the button shows the
     *   cleared state. What comes back is what `Background` takes
     */
    JS_CGETSET_DEF("Value", colorbtn_get_value, colorbtn_set_value),
};

/* ------------------------------------------------------------- FontButton */

/*
 * The same shape as ColorButton, for the other thing a person picks rather than
 * spells: GtkFontDialogButton shows the font and opens the desktop's chooser,
 * and `Value = ""` gets back to the theme's, which is what every control starts
 * out with.
 *
 * One widget, and for the same reason -- see ColorButton above.
 *
 * Value is a Pango description ("Cantarell Bold 12"), which is exactly what
 * Widget.Font takes.
 */
#define FONTBTN_VALUE_KEY "bta-fontbutton-value"
#define FONTBTN_MUTE_KEY  "bta-fontbutton-mute"
#define FONTBTN_SHOWN_KEY "bta-fontbutton-shown"

static const char *fontbtn_stored(BtaWidget *w)
{
    const char *s = g_object_get_data(G_OBJECT(w->gtk), FONTBTN_VALUE_KEY);
    return s ? s : "";
}

static void fontbtn_store(BtaWidget *w, const char *desc)
{
    g_object_set_data_full(G_OBJECT(w->gtk), FONTBTN_VALUE_KEY,
                           g_strdup(desc ? desc : ""), g_free);
}

/*
 * A font button always shows *some* font -- GtkFontDialogButton has no idea of
 * none and asserts on a NULL description -- so "none" is drawn as the one the
 * theme would use anyway, which is exactly what Font = "" means.
 *
 * Taken from GtkSettings and not from the widget's Pango context, which is the
 * whole point: the context's description is in *device units*, so an empty
 * button reported the desktop's 11pt as a pixel count -- a different number
 * from the one the very same button shows once a font is chosen, and a unit
 * nobody selected. gtk-font-name is the setting as the desktop states it, in
 * points, which is what every other size here is in.
 */
static void fontbtn_show(BtaWidget *w, const PangoFontDescription *d)
{
    PangoFontDescription *theme = NULL;
    const PangoFontDescription *shown = d;

    if (!shown) {
        GtkSettings *settings = gtk_settings_get_default();
        char        *name     = NULL;

        if (settings)
            g_object_get(settings, "gtk-font-name", &name, NULL);
        if (name && *name)
            theme = pango_font_description_from_string(name);
        g_free(name);

        shown = theme;
    }
    if (!shown) {
        pango_font_description_free(theme);
        return;                 /* nothing to show it as; leave it alone */
    }

    g_object_set_data_full(G_OBJECT(w->gtk), FONTBTN_SHOWN_KEY,
                           pango_font_description_to_string(shown), g_free);
    g_object_set_data(G_OBJECT(w->gtk), FONTBTN_MUTE_KEY, GINT_TO_POINTER(1));
    gtk_font_dialog_button_set_font_desc(GTK_FONT_DIALOG_BUTTON(w->inner), shown);
    g_object_set_data(G_OBJECT(w->gtk), FONTBTN_MUTE_KEY, NULL);

    pango_font_description_free(theme);
}

/*
 * What a string describes, or NULL for nothing.
 *
 * Only blank is nothing: Pango takes almost anything else -- "," comes back as
 * "Normal" -- and judging it here would be inventing a rule Widget.Font does
 * not have either.
 */
static PangoFontDescription *font_desc_of(const char *s)
{
    if (!s) return NULL;

    while (*s == ' ' || *s == '\t') s++;
    if (!*s) return NULL;

    return pango_font_description_from_string(s);
}

static void on_fontbtn_changed(GObject *src, GParamSpec *spec, gpointer user_data)
{
    BtaWidget *w = user_data;

    if (g_object_get_data(G_OBJECT(w->gtk), FONTBTN_MUTE_KEY))
        return;

    PangoFontDescription *d = gtk_font_dialog_button_get_font_desc(
        GTK_FONT_DIALOG_BUTTON(w->inner));
    char *desc = d ? pango_font_description_to_string(d) : NULL;

    /* Our own, reported late: see the ColorButton's. */
    const char *put = g_object_get_data(G_OBJECT(w->gtk), FONTBTN_SHOWN_KEY);
    if (put && !g_strcmp0(put, desc)) {
        g_free(desc);
        return;
    }
    g_object_set_data(G_OBJECT(w->gtk), FONTBTN_SHOWN_KEY, NULL);

    fontbtn_store(w, desc);
    g_free(desc);

    bta_emit(w, "Change", 0, NULL);
}

static void build_fontbutton(BtaWidget *w)
{
    GtkFontDialog *dialog = gtk_font_dialog_new();

    w->gtk   = gtk_font_dialog_button_new(dialog);    /* takes the dialog */
    w->inner = w->gtk;

    fontbtn_store(w, "");
    /* Left alone, GtkFontDialogButton shows a default of its own -- 12 here,
     * where the desktop's is 11.  An empty button has to say the same thing
     * whether it was never set or was cleared. */
    fontbtn_show(w, NULL);

    g_signal_connect(w->gtk, "notify::font-desc",
                     G_CALLBACK(on_fontbtn_changed), w);
}

static JSValue fontbtn_get_value(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewString(ctx, fontbtn_stored(w));
}

static JSValue fontbtn_set_value(JSContext *ctx, JSValueConst this_val,
                                 JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *s = JS_ToCString(ctx, val);
    if (!s)
        return JS_EXCEPTION;

    PangoFontDescription *d    = font_desc_of(s);
    char                 *desc = d ? pango_font_description_to_string(d) : NULL;
    bool same = !strcmp(fontbtn_stored(w), desc ? desc : "");

    fontbtn_show(w, d);
    fontbtn_store(w, desc);

    g_free(desc);
    if (d) pango_font_description_free(d);
    JS_FreeCString(ctx, s);

    if (!same)
        bta_emit(w, "Change", 0, NULL);
    return JS_UNDEFINED;
}

static const JSCFunctionListEntry fontbutton_props[] = {
    /* Value -> string
     *   a Pango description — `"Cantarell Bold 12"` — which is **what
     *   [`Font`](docs/reference/widgets/Widget.md#how-it-looks) takes on
     *   every control**, what `Painter.Font` takes, and what
     *   [`Text`](docs/llm/library.md#text) measures with. `""` is no font,
     *   meaning *the theme's*
     */
    JS_CGETSET_DEF("Value", fontbtn_get_value, fontbtn_set_value),
};

/* The values a container's or a label's enumerated properties accept. Declared
 * beside the property, so a property editor never has to know these names. */
static const char *widget_options(const char *prop)
{
    if (!strcmp(prop, "HAlign") || !strcmp(prop, "VAlign"))
        return "Auto,Start,End,Center,Fill";
    /* Built in bta_widget.c out of the same table the setter checks, which is
     * what keeps a list of twenty-eight names honest. */
    if (!strcmp(prop, "Cursor"))
        return bta_widget_cursor_options();
    return NULL;
}

static const char *container_options(const char *prop)
{
    return !strcmp(prop, "Arrangement") ? "Fixed,Horizontal,Vertical" : NULL;
}

static const char *label_options(const char *prop)
{
    return !strcmp(prop, "Alignment") ? "Left,Center,Right" : NULL;
}

/* ----------------------------------------------------------------- Image */

/*
 * A picture: an icon out of the theme, or a file.
 *
 * A `Button` could always show an icon and nothing else could, which made the
 * one place an application most wants a picture -- the empty state, the thing a
 * window shows before there is anything to show -- a button pretending not to be
 * one. The IDE's own welcome page is the case that asked for it.
 *
 * Both sources are one property each and the last one set wins, because that is
 * what a GtkImage is: it holds one thing at a time, and asking it to remember
 * the other would be inventing state GTK does not have. Reading gives back what
 * was assigned, so a `.form` round-trips either way.
 *
 * `Size` is the side in pixels. GTK sizes an icon by its own scale otherwise,
 * which is right for a toolbar and much too small for a page about nothing.
 */
#define IMG_ICON_KEY "bta-image-icon"
#define IMG_FILE_KEY "bta-image-file"

static void build_image(BtaWidget *w)
{
    w->gtk = gtk_image_new();
}

static const char *image_stored(BtaWidget *w, const char *key)
{
    const char *s = g_object_get_data(G_OBJECT(w->gtk), key);
    return s ? s : "";
}

/* One source at a time: setting either clears the other, so what is drawn and
 * what is written back cannot disagree. */
static JSValue image_store(JSContext *ctx, JSValueConst this_val,
                           JSValueConst val, const char *key)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *s = JS_ToCString(ctx, val);
    if (!s)
        return JS_EXCEPTION;

    const char *other = !strcmp(key, IMG_ICON_KEY) ? IMG_FILE_KEY : IMG_ICON_KEY;
    g_object_set_data(G_OBJECT(w->gtk), other, NULL);
    g_object_set_data_full(G_OBJECT(w->gtk), key, g_strdup(s), g_free);

    /*
     * **And the icon the widget was told to *keep* re-resolving**, which is a
     * second thing and was the bug: `bta_image_set_icon` leaves the name on the
     * widget and hooks the icon theme, so that an icon follows a change of theme
     * or of scale. Clearing `Icon` here left that name behind -- and the next
     * theme change put the old icon back over the file (or the bytes) that had
     * replaced it. Nothing showed it until something else was shown.
     */
    if (strcmp(key, IMG_ICON_KEY))
        g_object_set_data(G_OBJECT(w->gtk), IMG_NAME_KEY, NULL);

    if (!*s)
        gtk_image_clear(GTK_IMAGE(w->gtk));
    else if (!strcmp(key, IMG_ICON_KEY))
        /* Dropped when the desktop has no such icon, exactly as a Button drops
         * one: an icon-only Image showing the broken-image glyph is worse than
         * one showing nothing.  The name is still what reads back -- what was
         * assigned round-trips whether or not this machine can draw it. */
        bta_image_set_icon(w->gtk, bta_icon_available(w->gtk, s) ? s : NULL);
    else
        gtk_image_set_from_file(GTK_IMAGE(w->gtk), s);

    JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}

static JSValue image_get_icon(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewString(ctx, image_stored(w, IMG_ICON_KEY));
}

static JSValue image_set_icon(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    return image_store(ctx, this_val, val, IMG_ICON_KEY);
}

static JSValue image_get_file(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewString(ctx, image_stored(w, IMG_FILE_KEY));
}

static JSValue image_set_file(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    return image_store(ctx, this_val, val, IMG_FILE_KEY);
}

static JSValue image_get_size(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewInt32(ctx, gtk_image_get_pixel_size(GTK_IMAGE(w->gtk)));
}

static JSValue image_set_size(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int32_t n;
    if (!bta_to_int(ctx, val, "Size", &n))
        return JS_EXCEPTION;
    /* -1 is GTK's own "whatever the icon size says", which is what an image
     * that never asked for a size has. */
    gtk_image_set_pixel_size(GTK_IMAGE(w->gtk), n > 0 ? n : -1);

    /* An icon taken by the safe route is a paintable, and a paintable is
     * resolved at one size: the size having changed, it has to be asked for
     * again.  Setting it by name would have followed on its own, which is why
     * this was not needed before and is easy to forget now. */
    const char *icon = image_stored(w, IMG_ICON_KEY);
    if (*icon)
        bta_image_set_icon(w->gtk, icon);

    return JS_UNDEFINED;
}

/*
 * The third source, and the only one that is a verb: an image already in memory.
 *
 * `Icon` and `File` are names -- a `.form` can declare either and the designer
 * can edit both -- and bytes are neither, so they arrive through a call. The
 * rule above holds all the same: the last source wins, so `Icon` and `File` both
 * read `""` afterwards and cannot name something that is not what is drawn.
 *
 * `Size` still applies, because it is the widget's and not the image's: GTK
 * scales a paintable into the pixel size the image was given.
 */
static JSValue image_load_bytes(JSContext *ctx, JSValueConst this_val,
                                int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "LoadBytes expects (bytes)");

    GdkTexture *texture = bta_texture_from_bytes(ctx, argv[0], "LoadBytes");
    if (!texture)
        return JS_EXCEPTION;

    g_object_set_data(G_OBJECT(w->gtk), IMG_ICON_KEY, NULL);
    g_object_set_data(G_OBJECT(w->gtk), IMG_FILE_KEY, NULL);
    g_object_set_data(G_OBJECT(w->gtk), IMG_NAME_KEY, NULL);

    gtk_image_set_from_paintable(GTK_IMAGE(w->gtk), GDK_PAINTABLE(texture));
    g_object_unref(texture);    /* the image holds its own reference now */
    return JS_UNDEFINED;
}

static const JSCFunctionListEntry image_props[] = {
    /* Icon -> string
     *   a name from the desktop's icon theme — `"document-save-symbolic"`,
     *   `"folder"`. **A name the theme lacks is not drawn and is kept**, so a
     *   form round-trips; `Application.HasIcon(name)` is how to ask first,
     *   and a list of candidates with a shipped one last is the pattern this
     *   tree uses. Setting it clears `File`
     */
    JS_CGETSET_DEF("Icon", image_get_icon, image_set_icon),
    /* File -> string
     *   a path to an image, which is what a project's own artwork is. Setting
     *   it clears `Icon`, and setting `Icon` clears it: the control draws one
     *   thing
     */
    JS_CGETSET_DEF("File", image_get_file, image_set_file),
    /* LoadBytes(bytes)
     *   an image already in memory — what [`Http`](docs/llm/library.md#http)
     *   answers with and `File.LoadBytes` reads. Clears both names, since
     *   neither is what is drawn any more. **A verb and not a property**: a
     *   `.form` could not carry a megabyte of JPEG
     */
    JS_CFUNC_DEF("LoadBytes", 1, image_load_bytes),
    /* Size -> number
     *   the pixels it is drawn at; `-1` is the icon's natural size. Default
     *   `-1`
     */
    JS_CGETSET_DEF("Size", image_get_size, image_set_size),
};

void bta_core_register(void)
{
    /* Widget's own accessors live in bta_widget.c. */
    int nbase;
    const JSCFunctionListEntry *base = bta_widget_base_props(&nbase);

    const BtaClass rows[] = {
        /*
         * `Tooltip` on the root, so every control in the set has one property
         * holding prose whether or not it has a `Text`.  Its `texts` is
         * inherited by all of them, which is what makes the accumulating walk
         * in text_props_of() necessary rather than convenient.
         */
        /* MouseDown(x, y, button, ctrl, shift)
         *   coordinates are relative to the widget
         */
        /* MouseUp(x, y, button, ctrl, shift)
         *   and came up
         */
        /* MouseCancel(x, y)
         *   the press that began with a `MouseDown` is not going to end in a
         *   `MouseUp`: something took it -- a second finger, a drag and drop that
         *   began from this control, a scroller that claimed a touch drag. Drop
         *   what the press was doing; `x` and `y` are the last point it was seen
         *   at. Raised once per press, and never without a `MouseDown` before it
         */
        /* LongPress(x, y)
         *   a press held still for about half a second, with **any** pointer, at
         *   the point it began. A touch or a pen's long press also opens the
         *   control's `PopupMenu` (the nearest one outward, as the secondary
         *   button does) and cancels the click that would follow; a mouse's does
         *   not open it -- it has a button for that -- so a program that wants one
         *   on a held mouse opens it here
         */
        /* Transform(phase, dx, dy, scale, angle, x, y)
         *   two fingers, as **one stream** for pan, zoom and rotate, while
         *   `Gestures` is on. `phase` is `"Begin"`, `"Update"` or `"End"`; the rest
         *   are the change **since `Begin`** -- `dx`/`dy` how far the centre between
         *   the fingers moved, `scale` how much farther apart they are (`1` at the
         *   start, `2` twice as far), `angle` how far they turned in degrees
         *   (positive is clockwise) -- and `x`/`y` is that centre, in the control's
         *   own coordinates (on a touchpad the pointer does not move, so the
         *   centre starts at the pointer and follows the fingers' drift: the
         *   pivot to zoom about). The first finger's click ends in `MouseCancel`.
         *   **Only where the toolkit delivers a second finger**: Linux does; the
         *   Windows backend, measured, delivers one finger as a mouse
         */
        /* Swipe(vx, vy, fingers)
         *   a flick as the fingers lift, while `Gestures` is on, **at 100 pixels per
         *   second or more** (GTK reports a swipe at the end of every press, a
         *   tap included, with a velocity of nothing): the velocity in
         *   pixels per second (a touchpad's are its own, accelerated units: a fast
         *   flick reads in the tens of thousands) and **how many fingers made it** -- `1` (a mouse
         *   drag released while moving is one too), `3` or `4`; two fingers
         *   moving are `Transform`'s pan. A touchpad's three- and four-finger
         *   swipe is the same event, its velocity taken from the last 100 ms of
         *   the gesture; **there is no long press with fingers on a touchpad on X11**,
         *   which has no hold gesture
         */
        /* MouseMove(x, y, button, ctrl, shift)
         *   the pointer moved over it. `button` is `0` here
         */
        /* MouseEnter(x, y)
         *   the question motion cannot answer: there is no `MouseMove` for
         *   having left
         */
        /* MouseLeave()
         *   and left — the question motion cannot answer, since there is no
         *   `MouseMove` for having gone
         */
        /* MouseWheel(dx, dy, touch)
         *   how far the wheel turned, in GTK's units: one notch is `1.0` on a
         *   wheel and a fraction on a touchpad. `touch` is `true` for **fingers**
         *   -- a touchpad's two-finger scroll -- and `false` for a wheel: a notch
         *   means *a step*, fingers mean *move the content*. GTK does not say
         *   which, so it is **inferred**: a fraction, or one in the last 200 ms.
         *   **Returning `true` consumes it**, which stops the scroller around it
         *   from also moving
         */
        /* DblClick(x, y, button, ctrl, shift)
         *   two clicks
         */
        /* KeyPress(key, ctrl, shift, alt)
         *   a key went down. **Returning `true` consumes it.** A control that
         *   edits text claims a printable key, so on a `TextBox` `b` arrives
         *   only as `KeyRelease`
         */
        /* KeyRelease(key, ctrl, shift, alt)
         *   and came up. Nothing here is consumable
         */
        /* GotFocus()
         *   answers for the **control**, so it fires for the focus arriving
         *   anywhere within it
         */
        /* LostFocus()
         *   where *the user is done with this box* is said — validation,
         *   formatting, saving a field
         */
        /* Drop(data, x, y)
         *   something with `DragData` was dropped on a widget with
         *   `AcceptDrop`. The point is in **this widget's** coordinates, and
         *   so is `Bounds(this widget)` asked of a child — so *which row a
         *   drop is over* is a comparison and not arithmetic, and on a
         *   scroller both numbers already carry the scroll (a child above the
         *   view reads a negative `Y`). A hidden child measures 0x0, so skip
         *   what is not `Visible`. Only arrives when the drop was not refused
         *   (see `DragOver`). **Undo here whatever `DragEnter` lit up**: no
         *   `DragLeave` follows a drop (see its row). Refused drops never
         *   arrive (see `DragOver`).
         */
        /* FileDrop(paths, x, y)
         *   files were dropped from the file manager or the desktop on a
         *   widget with `AcceptFiles`. `paths` is an array of full paths —
         *   **only files that have one**: a file on a remote share has no
         *   local path and does not arrive, and a drop of nothing but those
         *   is refused rather than delivered empty
         */
        /* DragEnter(data, x, y)
         *   the drag came over a widget with `AcceptDrop`, carrying the same
         *   point `Drop` will. What the target lights up with — a column, a
         *   highlight — goes here. **The refusal does not live here**: what
         *   this one answers is not read, and a `DragOver` at the same point
         *   follows at once, so a target that refuses says so in `DragOver`
         */
        /* DragOver(data, x, y)
         *   the drag moved over it, point after point. Where an insertion
         *   line sits is recomputed here. **Returning `false` refuses the
         *   drop at that point**: the cursor shows it and `Drop` never fires.
         *   Anything else — including answering nothing — accepts it, and
         *   with no handler everything is accepted. Strictly `false`: a
         *   handler that answers nothing returns `undefined`, which must not
         *   refuse every drag anywhere
         */
        /* DragLeave()
         *   the drag left without dropping. Undoes what `DragEnter` did —
         *   **and a drop is not a leave**: measured, nothing arrives after a
         *   `Drop`, and the leave for that target is delivered at the *next*
         *   drag instead, right after its `DragBegin` and for a target that
         *   drag never touched. So a target undoes its own feedback in `Drop`
         *   as well, and anything counting enters against leaves has to
         *   expect the late one
         */
        /* DragBegin()
         *   on the widget being dragged: the drag started. Grey the card here
         */
        /* DragEnd()
         *   on the widget being dragged: the drag finished — dropped or
         *   refused. Puts back whatever `DragBegin` changed
         */
        /* Allocated(box)
         *   the first time GTK has given it a real rectangle — the moment
         *   `Form_Open` is reliably too early for. `box` is `Bounds()`
         *   exactly (`{X, Y, Width, Height}`, window coordinates). **Once**:
         *   a control that was already on screen has missed it, so ask
         *   `Bounds()` first when it may have. A control on a hidden page
         *   hears it when the page is shown. Nothing polls — the hook is the
         *   window's own layout pass
         */
        BTA_CLASS_FULL("Widget", NULL, NULL, base, nbase, false,
                       widget_options, "Tooltip,AccessibleName,AccessibleDescription", "MouseDown,MouseUp,MouseCancel,LongPress,Transform,Swipe,MouseMove,MouseEnter,MouseLeave,MouseWheel,DblClick,KeyPress,KeyRelease,GotFocus,LostFocus,Drop,FileDrop,DragEnter,DragOver,DragLeave,DragBegin,DragEnd,Allocated"),
        BTA_CLASS_ENUM("Container", "Widget",  NULL, container_props, false, container_options, NULL),
        BTA_CLASS_BARE("Control",   "Widget",    NULL,                            false, NULL),
        /* A window's title is prose; so is the caption of everything below. */
        /* Open()
         *   the first time it is shown, **before `Show()` returns**. Where a
         *   form fills itself in
         */
        /* Close()
         *   it is closing. **Returning `true` keeps it open** — which is
         *   where *save before closing?* lives. **Returning `true` keeps it
         *   open**; returning nothing lets it go
         */
        /* Resize(width, height)
         *   the size GTK settled on — the same numbers `Bounds()` gives.
         *   Fires when the window is first given a size too
         */
        /* ThemeChange()
         *   the desktop or `Application.Theme` changed the theme. Raised
         *   **once per change, after the window's first frame in the new
         *   colours**, so [`Dark`](docs/reference/widgets/Widget.md#how-it-looks)
         *   read inside the handler is the new answer; a form that is not on
         *   screen hears it when it is shown
         */
        /* Activate()
         *   the window became the one the user is working in: a click on
         *   it, alt-tab, or a dialog of its own closing. Where a form
         *   re-reads what another program may have changed, or resumes
         *   what `Deactivate` paused
         */
        /* Deactivate()
         *   the window stopped being that one — another program's window,
         *   or **a dialog this form opened**. Raised only while the window
         *   is on screen, never as it closes
         */
        /* StateChange()
         *   [`Maximized`](docs/reference/widgets/Form.md) or
         *   [`FullScreen`](docs/reference/widgets/Form.md) changed, by the
         *   title bar, a key or the program itself. Carries nothing: read
         *   the two properties. **May fire twice for one gesture**
         */
        BTA_CLASS_TEXT("Form",      "Container", build_form,     form_props,      true, "Text",
                       "Open,Close,Resize,ThemeChange,Activate,Deactivate,StateChange"),
        BTA_CLASS_BARE("Panel",     "Container", build_panel,                     false, NULL),
        BTA_CLASS_BARE("Component", "Container", build_component,                 false, NULL),
        BTA_CLASS_ENUM_TEXT("Label", "Control",  build_label,    label_props, false,
                       label_options, "Text", NULL),
        /* Click()
         *   it was pressed — by the mouse, by the keyboard, by its
         *   `Shortcut`, by an `Action`, or by `Click()`
         */
        BTA_CLASS_TEXT("Button",    "Control",   build_button,   button_props,    false, "Text", "Click"),
        BTA_CLASS     ("Image",     "Control",   build_image,    image_props,     false, NULL),
        /* No `texts`: a rule has nothing to read. No events of its own either --
         * it cannot be clicked on purpose, and what it inherits from Widget is
         * what a mouse passing over it would report. */
        BTA_CLASS_ENUM("Separator", "Control",   build_separator, separator_props, false,
                       orient_options, NULL),
        /* A TextBox's Text is what it starts with -- prose -- and Placeholder is
         * the hint behind it, which is prose that is only ever read. */
        /* Change()
         *   the value changed — typed, pasted, cleared, **or assigned from
         *   code**, so a form that fills a field in raises its own handler. One
         *   event for a whole assignment, and **none for the text it already
         *   has**
         */
        /* Activate()
         *   Enter in the field, when `ActivatesDefault` is off
         */
        /* IconClick()
         *   the icon inside the field was clicked
         */
        BTA_CLASS_ENUM_TEXT("TextBox", "Control", build_textbox, textbox_props, false,
                       textbox_options, "Text,Placeholder", "Change,Activate,IconClick"),
        /* One control, and `Group` says which of the two it is: see
         * build_checkbutton for why there is no RadioButton beside it. */
        /* Click()
         *   it was pressed — or assigned
         */
        BTA_CLASS_TEXT("CheckButton", "Control", build_checkbutton,
                       checkbutton_props, false, "Text", "Click"),
        /* No `texts`: a switch has no caption to translate.  The Label beside
         * it is where the prose is, and that one is already a Label. */
        /* Click()
         *   it was moved — or assigned
         */
        BTA_CLASS     ("Switch",    "Control",   build_switch,   switch_props,    false, "Click"),
        /* `Items` is a list of strings a person reads, so each entry goes
         * through the catalogue.  ListBox.Text is read-only (it reports the
         * selection) and so is not one of these. */
        /* Select()
         *   the selection moved. Ask `Index` or `Text` for what it is now
         */
        /* Activate()
         *   a double click on a row, or Enter on it: the gesture for *use
         *   this one*. **The row is left the only one
         *   selected**, so `Index` names it -- unless Ctrl or Shift is held,
         *   which is adding rows
         */
        BTA_CLASS_DEFERRED("ListBox", "Control", build_listbox, listbox_props, false,
                           NULL, "Items", "Select,Activate", "Index"),
        /* Select()
         *   the selection moved. Ask `Index` or `Text` for what it is now
         */
        BTA_CLASS_DEFERRED("ComboBox", "Control", build_combobox, combobox_props, false,
                           NULL, "Items,Text", "Select", "Index"),
        /* Change()
         *   the value changed — stepped, typed, or **assigned from code**.
         *   None for the value it already has
         */
        /* Activate()
         *   Enter in the field, with the value typed already in `Value`. Not when what
         *   was typed is no number: that Enter puts the old value back
         */
        BTA_CLASS     ("SpinBox",   "Control",   build_spinbox,  spinbox_props,   false, "Change,Activate"),
        /* Change()
         *   the value changed — stepped, typed, or **assigned from code**
         */
        /* Activate()
         *   Enter in the field, with the value typed already in `Value`. Not when what
         *   was typed is no number: that Enter puts the old value back
         */
        BTA_CLASS_ENUM_TEXT("DecimalBox", "Control", build_decimalbox,
                            decimalbox_props, false, decimalbox_options, NULL,
                            "Change,Activate"),
        /* Three small ones, each a word the vocabulary was missing: work with no
         * end in sight, an address, and a reading. */
        BTA_CLASS_ENUM("Picture",    "Control", build_picture,    picture_props,
                       false, picture_options, NULL),
        BTA_CLASS     ("Spinner",    "Control", build_spinner,    spinner_props,
                       false, NULL),
        /* Click()
         *   it was pressed. The address is handed over **as well**: this
         *   event is for the application that wants to know, not for one that
         *   wants to decide
         */
        BTA_CLASS_TEXT("LinkButton", "Control", build_linkbutton, linkbutton_props,
                       false, "Text", "Click"),
        BTA_CLASS_ENUM("LevelBar",   "Control", build_levelbar,   levelbar_props,
                       false, level_options, NULL),
        /* Click()
         *   it was pressed — or assigned
         */
        BTA_CLASS_TEXT("ToggleButton", "Control", build_togglebutton,
                       togglebutton_props, false, "Text", "Click"),
        BTA_CLASS_ENUM_TEXT("ProgressBar", "Control", build_progressbar,
                       progressbar_props, false, orient_options, "Text", NULL),
        /* Change()
         *   the value changed — dragged, keyed, or **assigned from code**. It
         *   fires **while dragging**, once per step, which is what makes a
         *   live preview possible and what makes an expensive handler feel
         *   heavy
         */
        BTA_CLASS_ENUM("Slider",       "Control", build_slider,
                       slider_props, false, slider_options, "Change"),
        /* `Placeholder` is prose and `Format` is not, which is the same line
         * `TextBox` draws: one is read by a person, the other is a strftime
         * pattern that a catalogue would turn into a different date. */
        /* Change()
         *   the value changed, including from an assignment in code. One
         *   event each time, and **none for the value it already has**
         */
        BTA_CLASS_TEXT("DatePicker",   "Control", build_datepicker,
                       datepicker_props, false, "Placeholder", "Change"),
        /* Change()
         *   the value changed, including from an assignment in code. One
         *   event each time, and **none for the value it already has**
         */
        BTA_CLASS     ("Calendar",     "Control", build_calendar,
                       calendar_props, false, "Change"),
        /* Change()
         *   the value changed, including from an assignment in code. One
         *   event each time, and **none for the value it already has**
         */
        BTA_CLASS     ("ColorButton", "Control",  build_colorbutton,
                       colorbutton_props, false, "Change"),
        /* Change()
         *   the value changed, including from an assignment in code. One
         *   event each time, and **none for the value it already has**
         */
        BTA_CLASS     ("FontButton",  "Control",  build_fontbutton,
                       fontbutton_props, false, "Change"),
    };
    bta_register_classes(rows, (int)G_N_ELEMENTS(rows));

    /*
     * **Which member of each class holds its value, and when that value is
     * done being edited**, said here -- beside the rows that declare the
     * classes -- so the two cannot drift.  A binding to a record's field reads
     * and writes the member, and writes back on the event and on losing the
     * focus.  A class that is not here has no value to bind: `Label` is a
     * caption and `Button` is a command, and neither is a field of a record.
     *
     * The event is the one each class raises when the person has finished
     * with it: a `TextBox` on `Activate` (Enter), a `ComboBox` on `Select`,
     * a `CheckButton` on `Click`, a `DatePicker` when the day is picked.
     */
    bta_class_value("TextBox",     "Text",   "Activate");
    bta_class_value("CheckButton", "Active", "Click");
    bta_class_value("Switch",      "Active", "Click");
    bta_class_value("ListBox",     "Text",   "Select");
    bta_class_value("ComboBox",    "Text",   "Select");
    bta_class_value("SpinBox",     "Value",  "Activate");
    bta_class_value("DecimalBox",  "Value",  "Activate");
    bta_class_value("Slider",      "Value",  "Change");
    bta_class_value("DatePicker",  "Value",  "Change");

    /*
     * **The two controls that take a list of choices**, and the member it goes
     * to: a bound `Field.Enum` is handed the field's own values, so the
     * drop-down offers exactly what the field accepts -- the same bargain
     * `PropertyOptions` makes, one step further.
     */
    bta_class_choices("ComboBox", "Items");
    bta_class_choices("ListBox",  "Items");
}
