/*
 * Bintana runtime -- GTK4 widgets driven by QuickJS.
 *
 * Every widget visible from JS is one JS object carrying a BtaWidget in its
 * opaque slot.  All widget classes share a single JSClassID; the class
 * hierarchy (Widget -> Control -> Button, ...) lives entirely in the
 * prototype chain, which keeps the C side flat and table driven.
 */
#ifndef BTA_H
#define BTA_H

#include <gtk/gtk.h>
#include "quickjs.h"

#include "bta_graceful.h"

/*
 * **The metadata host compiles the widget files without GTK in the link.**
 *
 * The class rows and their property tables are the one declaration of what a
 * control is; the metadata target needs them without the toolkit behind them.
 * Under `BTA_META_ONLY` a property entry points at a stub with the same name
 * and arity, and a class row carries no `build` and no `probe`, so the linker
 * can drop every function that would call GTK. The names, kinds, lengths and
 * getter/setter pairs -- which is what `Widget.*` reads -- stay exactly what
 * the rows declare.
 *
 * This is the spike of `docs/plans/headless-runtime-plan.md` Phase 1, not the
 * final split: the header still includes GTK for its types, and the core will
 * move `BtaClass` and `BtaWidget` out of it when the host is real.
 */
#ifdef BTA_META_ONLY
#include <stdint.h>
/*
 * The stubs are `static inline` and not exported symbols: they are a property
 * of this build, not of the API, and a link that named them would be one more
 * name `tests/api` had to describe.
 */
static inline JSValue bta_meta_ctor(JSContext *ctx, JSValueConst new_target,
                                    int argc, JSValueConst *argv, int magic)
{
    (void)new_target; (void)argc; (void)argv; (void)magic;
    return JS_ThrowTypeError(ctx, "the metadata host cannot build a widget");
}

static inline JSValue bta_meta_func(JSContext *ctx, JSValueConst this_val,
                                    int argc, JSValueConst *argv)
{
    (void)ctx; (void)this_val; (void)argc; (void)argv;
    return JS_UNDEFINED;
}

static inline JSValue bta_meta_func_magic(JSContext *ctx, JSValueConst this_val,
                                          int argc, JSValueConst *argv,
                                          int magic)
{
    (void)ctx; (void)this_val; (void)argc; (void)argv; (void)magic;
    return JS_UNDEFINED;
}

static inline JSValue bta_meta_get(JSContext *ctx, JSValueConst this_val)
{
    (void)ctx; (void)this_val;
    return JS_UNDEFINED;
}

static inline JSValue bta_meta_set(JSContext *ctx, JSValueConst this_val,
                                   JSValueConst val)
{
    (void)ctx; (void)this_val; (void)val;
    return JS_UNDEFINED;
}

static inline JSValue bta_meta_get_magic(JSContext *ctx, JSValueConst this_val,
                                         int magic)
{
    (void)ctx; (void)this_val; (void)magic;
    return JS_UNDEFINED;
}

static inline JSValue bta_meta_set_magic(JSContext *ctx, JSValueConst this_val,
                                         JSValueConst val, int magic)
{
    (void)ctx; (void)this_val; (void)val; (void)magic;
    return JS_UNDEFINED;
}

#undef JS_CFUNC_DEF
#undef JS_CFUNC_DEF2
#undef JS_CFUNC_MAGIC_DEF
#undef JS_CGETSET_DEF
#undef JS_CGETSET_DEF2
#undef JS_CGETSET_MAGIC_DEF
#undef JS_CGETSET_MAGIC_DEF2

/* The flags and the magic are the row's; only the code behind it is gone. */
#define JS_CFUNC_DEF(name, length, func1) \
    { name, JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE, JS_DEF_CFUNC, 0, \
      { .func = { length, JS_CFUNC_generic, { .generic = bta_meta_func } } } }
#define JS_CFUNC_DEF2(name, length, func1, prop_flags) \
    { name, prop_flags, JS_DEF_CFUNC, 0, \
      { .func = { length, JS_CFUNC_generic, { .generic = bta_meta_func } } } }
#define JS_CFUNC_MAGIC_DEF(name, length, func1, magic) \
    { name, JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE, JS_DEF_CFUNC, magic, \
      { .func = { length, JS_CFUNC_generic_magic, \
                  { .generic_magic = bta_meta_func_magic } } } }
#define JS_CGETSET_DEF(name, fgetter, fsetter) \
    { name, JS_PROP_CONFIGURABLE, JS_DEF_CGETSET, 0, \
      { .getset = { .get = { .getter = \
                                 (uintptr_t)(fgetter) ? bta_meta_get : NULL }, \
                    .set = { .setter = \
                                 (uintptr_t)(fsetter) ? bta_meta_set : NULL } } } }
#define JS_CGETSET_DEF2(name, fgetter, fsetter, prop_flags) \
    { name, prop_flags, JS_DEF_CGETSET, 0, \
      { .getset = { .get = { .getter = \
                                 (uintptr_t)(fgetter) ? bta_meta_get : NULL }, \
                    .set = { .setter = \
                                 (uintptr_t)(fsetter) ? bta_meta_set : NULL } } } }
#define JS_CGETSET_MAGIC_DEF(name, fgetter, fsetter, magic) \
    { name, JS_PROP_CONFIGURABLE, JS_DEF_CGETSET_MAGIC, magic, \
      { .getset = { .get = { .getter_magic = \
                                 (uintptr_t)(fgetter) ? bta_meta_get_magic : NULL }, \
                    .set = { .setter_magic = \
                                 (uintptr_t)(fsetter) ? bta_meta_set_magic : NULL } } } }
#define JS_CGETSET_MAGIC_DEF2(name, fgetter, fsetter, magic, prop_flags) \
    { name, prop_flags, JS_DEF_CGETSET_MAGIC, magic, \
      { .getset = { .get = { .getter_magic = \
                                 (uintptr_t)(fgetter) ? bta_meta_get_magic : NULL }, \
                    .set = { .setter_magic = \
                                 (uintptr_t)(fsetter) ? bta_meta_set_magic : NULL } } } }
#endif

typedef struct BtaWidget BtaWidget;
typedef struct BtaApp    BtaApp;

/*
 * The runtime's own release: `Runtime.Version`, and what
 * `bintana --version` prints.  CMake defines it from the one place it is
 * declared (`project(bintana VERSION ...)`), so the binary and this header
 * cannot disagree; the fallback is for a translation unit built outside that.
 */
#ifndef BTA_VERSION_STRING
#define BTA_VERSION_STRING "unknown"
#endif

/*
 * How long a **blocking** call waits when nobody said.
 *
 * `Exec.Wait` and the seven `Http.*Wait` verbs freeze the window while they
 * wait, and an absent `Timeout` used to mean forever -- a hang with no ending
 * the program had chosen.  Half a minute is well past what either is for
 * (`msgmerge`, `git rev-parse`, a request that answers), and **`Timeout: 0` is
 * the explicit *wait forever*** for the program that means it.  The callback
 * spellings are untouched: nothing is frozen, so they wait as long as they
 * like.
 */
#define BTA_WAIT_DEFAULT 30000

/*
 * The runtime's own notes about a widget -- what it knows and the application
 * does not, kept on the struct rather than as own properties of the wrapper.
 * See the fields at the end of BtaWidget, and `docs/notes/strict-checks.md` for
 * why.
 *
 * `bta_widget_note` hands back the slot itself, so a caller reads it, frees it
 * and writes it in place. Four of them are also readable from JavaScript,
 * through accessors on `Widget.prototype` that this enum drives; `__declared` is
 * the one JavaScript writes too, because `rad.js` leaves the same note the
 * loader does.
 */
typedef enum {
    BTA_NOTE_DECLARED,   /* [declared, applied] per substituted property */
    BTA_NOTE_CHILDREN,   /* containers: the wrappers of what is inside */
    BTA_NOTE_MENUS,      /* forms: the menu spec, as read */
    BTA_NOTE_ACTIONS,    /* forms: the commands, as read */
    BTA_NOTE_COLUMNS,    /* tables: the declared columns */
    BTA_NOTE_PAINTER,    /* drawing areas: made on the first frame painted */
    BTA_NOTE_HANDLERS,   /* the handlers `On(event, fn)` installed, by event */
    BTA_NOTE_DECIMAL,    /* decimal boxes: the exact value, which the spin's
                          * double is only a view of */
} BtaNote;

JSValue *bta_widget_note(BtaWidget *w, BtaNote which);

/*
 * What becomes of a control when its container is not the size the
 * coordinates were written for.  GTK's own four words, because they mean the
 * same here as they do in a box -- and they are the same four cases WinForms
 * spells Anchor = Left / Right / Left,Right / None.
 */
/*
 * ...and in a box the same four words say where the child sits in the cell it
 * was given, which is what GTK's own halign/valign mean. One vocabulary, two
 * containers -- but the *default* cannot be one value, because the two
 * containers disagree about it: a drawn control stays where it was drawn, and a
 * child of a box fills its cell. `Auto` is that disagreement, named: whatever
 * the container does when nothing was asked for.
 */
typedef enum {
    BTA_ALIGN_AUTO,     /* whatever the container does by default */
    BTA_ALIGN_START,    /* keep the distance to the left/top edge: stays put */
    BTA_ALIGN_END,      /* keep the distance to the right/bottom edge: slides */
    BTA_ALIGN_CENTER,   /* keep the proportion: moves half the slack */
    BTA_ALIGN_FILL,     /* keep both distances: stretches */
} BtaAlign;

struct BtaWidget {
    GtkWidget *gtk;    /* outermost widget; this is what the parent lays out */
    GtkWidget *inner;  /* the control proper (differs when wrapped in a scroller) */
    GtkWidget *slot;   /* containers: where children go. NULL for leaf controls */

    /* Forms: the raw box a Toast lives in, a child of the window's overlay.
     * Held with a reference of its own so a timer that outlives the window has
     * a valid pointer to check the form's `closed` against; NULL on anything
     * that is not a form. */
    GtkWidget *toast_box;

    JSContext *ctx;
    JSValue    form;   /* owning Form, duplicated -- reported via gc_mark */
    JSValue    self;   /* this widget's own wrapper, BORROWED (never freed):
                        * the wrapper owns us, so it always outlives us.
                        * Lets Children map GTK widgets back to JS objects. */
    /*
     * Forms: the keepalive a shown window holds.
     *
     * A form's wrapper is an ordinary object, and once it is shown nothing
     * else references it -- its children point back at it, which is a cycle
     * the collector is free to take away.  When it does, the window is left
     * on screen with every handler disconnected: a dialog that opens, looks
     * right, and stops answering at a moment that depends on when the
     * collector last ran.  Sixteen dialogs in the IDE kept a module-level
     * array alive by hand against exactly this.
     *
     * So `Show` takes a strong reference and the allowed close drops it --
     * the same claim `AudioPlayer.Play` makes for the length of a sound.
     * **Invisible to the collector on purpose**: `gc_mark` does not report
     * it, because a cycle detector that could see it would collect the very
     * object it protects.  What that costs is a release on every exit path,
     * `bta_forms_cleanup` included, or `JS_FreeRuntime` aborts at teardown.
     *
     * JS_UNDEFINED on anything that is not a form, and on a form that is not
     * currently shown.  `self` above is borrowed; this one is owned.
     */
    JSValue    held;
    char      *name;   /* control name; the "Button1" in Button1_Click */

    /*
     * Commands. On a **form**, the one action group its menu items, its actions
     * and its bound controls all live in -- created by whichever of the three
     * needs it first, and owned here because it outlives all of them.
     *
     * On any other widget, `action` is the path (`"form.ActDelete"`) of the
     * action this control is bound to, or NULL. A control that has one takes its
     * `Enabled` from the action and refuses to be told otherwise: two places
     * governing one command is the bug an `Action` exists to prevent, and the
     * IDE had it in two files with two different expressions.
     */
    GSimpleActionGroup *actions;   /* forms only */
    char               *action;    /* everything else */

    int        x, y, w, h;
    /* The floor a stretched control may not be squeezed below. 0 means none
     * was declared, and what GTK says the control needs is used instead. */
    int        min_w, min_h;
    /* Read by the surface this widget sits on; meaningless anywhere else,
     * the way Expand is meaningless here. Default Start, i.e. stay put. */
    BtaAlign   halign, valign;
    /* 0 inherits the parent's direction, 1 is left-to-right, 2 right-to-left.
     * Kept as our own answer because `gtk_widget_get_direction` reports the
     * inherited one, and the serialiser has to tell *I said this* from *my
     * parent did*. */
    int        direction;
    /*
     * Where Tab stops on this one, among the children of a `Fixed` surface.
     * Carried out by `bta_fixed_focus`, and meaningless in a box for the same
     * reason X/Y are: there the order Tab walks is the order things are drawn
     * in, and that is not a second thing to declare.
     *
     * 0 for everything until something says otherwise, and ties are broken by
     * the order the children are in -- so a form that declares nothing keeps
     * the order it was drawn in, which is every form written before this
     * existed. No renumbering of siblings: `TabIndex` is sparse on purpose, and
     * a setter that renumbered would be reaching into a form that may be a
     * drawing on the designer's canvas.
     */
    int        tab_index;
    /* How many of a Grid's columns this one takes. Meaningless in any other
     * container, exactly as X/Y are meaningless outside a Fixed. */
    int        span;
    /*
     * Where a Grid puts it, when the order is not the layout: `grid_row` and
     * `grid_col` are 1-based, so zero is *not placed* -- which is how a value
     * written before these existed keeps flowing -- and `row_span` is zero for
     * one row.  `GridRow` answers the 1-based field less one, i.e. -1 when it
     * is not placed, because -1 is what a program can tell from row 0.
     *
     * A child is placed explicitly only when both are set: a row without a
     * column is half a place, and guessing the other half would be a layout
     * nobody wrote.  Meaningless outside a Grid, as `span` is.
     */
    int        grid_row, grid_col, row_span;
    /* Containers: do this one's children follow it when it is resized? Kept
     * here and not on the slot, because Arrangement replaces the slot and the
     * answer has to survive that. */
    bool       anchored;
    /* Containers: what is inside is a drawing of a form being designed, so the
     * controls in it raise no `<name>_<event>` on the form they are bound to
     * (see `Designing` and bta_widget_drawn). */
    bool       designing;
    bool       is_form;
    bool       opened;  /* forms: has Form_Open already fired? */
    bool       opening;     /* forms: it is running now */
    bool       close_asked; /* forms: and it said Close() (see form_show) */
    /* Forms: the window was destroyed by an allowed close, so `Show` can
     * never present it again (see HideOnClose) and must not take a keepalive
     * that nothing will ever release.  False under HideOnClose, which hides
     * instead of destroying. */
    bool       closed;

    /*
     * Forms: the size the `.form` declared, kept apart from the size the window
     * currently is.
     *
     * `w`/`h` are the current size, because `Resize` writes them -- so they stop
     * being the declaration the moment an application restores a remembered
     * window size, which is an ordinary thing for one to do. The anchors need
     * the *drawn* size and nothing else: it is what every coordinate in the file
     * was measured against, and that does not change because somebody made the
     * window smaller. See `bta_fixed.c`, where reading `w` instead of this put a
     * toolbar 68 pixels wider than its own window at every size.
     *
     * Zero on anything that is not a form, and on a form built from code with no
     * `.form` behind it -- there the first allocation is the only answer there is.
     */
    int        drawn_w, drawn_h;

    /*
     * Nonzero while this form's (or component's) `.form` is being applied, so
     * an event a declared property raises reaches no handler by name -- see
     * `emit_on`. A count and not a flag: a component built inside a form loads
     * its own `.form` while the form's is still loading.
     */
    int        loading;

    /*
     * Buttons: what Enter and Escape do on the form this one is on.
     *
     * Plain flags on the button, and **nothing is told to GTK here**. A window
     * has one default widget, so the obvious setter would call
     * `gtk_window_set_default_widget` -- and the designer builds the controls of
     * the form it is drawing inside the *IDE's* window, where every one of them
     * is bound to `MainForm` (see `bta_container_attach`), so that setter cannot
     * tell a drawing from an application and would hand the IDE's Enter key to a
     * button on a canvas. `form_show` resolves them instead: a drawing is never
     * shown as a form, so it can never reach the window.
     */
    bool       is_default;
    bool       is_cancel;

    /*
     * `Allocated`: the connection is made (or its realize handler is armed),
     * and the event has been raised -- once, the first time GTK gave this
     * widget a rectangle.  Kept here and not as JS state because the hook is a
     * GTK signal per widget; see `bta_widget_when_allocated` in bta_widget.c.
     */
    bool       alloc_watching;
    bool       alloc_fired;

    /* The application's own classes, as written in Style: the normal way to
     * dress a control, and the reason the three below are the exception.
     * A space separated list of CSS class names, NULL for none. */
    char      *style;

    /* Colours, applied through a CSS class unique to this widget and a style
     * provider of its own that holds the one rule for that class (see
     * `bta_widget_style_apply`). Allocated lazily: most widgets never set
     * one. `style_body` is the rule last loaded, so the same one is not
     * loaded twice. */
    char           *style_class;
    GtkCssProvider *style_provider;
    char           *style_body;
    char      *background;
    char      *foreground;
    char      *font;        /* a Pango description, re-serialised; NULL for none */
    char      *radius;      /* corner radii, "8" or "8 8 0 0"; NULL for square */
    char      *padding;     /* inner room, same shape; NULL for the theme's */
    /* The room a `Separator` keeps **around** its rule, as the two insets its
     * painted box leaves inside the size it declares -- zero for every other
     * control, and zero when there is no room to keep. `Bounds()` adds them
     * back, because what the layout gave the control *is* the room plus the
     * rule; and the per-widget CSS writes them as margins, which GTK applies
     * when it allocates and does not count when it measures, so no layout at
     * all is changed by them. See the Separator in bta_controls.c. */
    int        room_before;
    int        room_after;
    bool       room_vertical;   /* which axis the room is on */
    /* The keys that press this control, as declared -- kept so the getter and
     * the serialiser answer with what the .form said. */
    char     **shortcuts;
    GtkEventController *shortcut_ctl;   /* owned by the widget, replaced on set */
    char      *shadow;      /* "x y blur spread colour"; NULL for none */
    char      *border;      /* "width style colour", normalised; NULL for none */
    /* Relative size and dimming, which is how a theme's own headings are
     * written: a factor of whatever font is in force, and an opacity. 0 and 1
     * are "nothing said". */
    double     font_scale;
    double     opacity;

    /* Objects that are not this widget but carry handlers of ours: a text
     * buffer, a selection model. Held so the finaliser can unhook them.
     * Allocated lazily; see bta_widget_watch. */
    GPtrArray *watched;

    /* Context menu: the popover, held here and parented to the window's content
     * while it has been shown (bta_menu_popup_show), and the spec it was
     * built from -- kept because a GMenu cannot be walked back into one,
     * exactly as a form keeps __menus. Duplicated, reported via gc_mark. JS_UNDEFINED when the widget has no menu. */
    GtkWidget *popup;
    JSValue    menu;

    /*
     * A `TableView`'s heading menu: the spec, as declared -- no popover of
     * ours, because GTK builds the one a column shows from the model it is
     * given. Kept so the getter and the serialiser answer with what the .form
     * said, and built again for each heading click, because an item has to
     * know which column it was opened over.
     */
    JSValue    header_menu;

    /*
     * The runtime's own notes about this widget -- held **here** and not as own
     * properties of the wrapper, which is where they used to live.
     *
     * A widget's own properties ought to be its properties, and these were six
     * that were not: `__declared`, `__children`, `__menus`, `__actions`,
     * `__columns` and `__painter`, each defined on the object with the
     * enumerable bit off so that nothing which looked would find them.  The
     * argument for moving them, and what it buys, is
     * [`docs/notes/strict-checks.md`](../../docs/notes/strict-checks.md); the short
     * version is that a mode which refuses a property the widget does not have
     * cannot tell a note from a typo, and most of these are created *later*
     * than the widget -- `__columns` when an application assigns `Columns`,
     * `__painter` on the first frame a `DrawingArea` paints -- so pre-creating
     * them is not open either.
     *
     * The comment this reverses is in `bta_table.c`, and it was right about the
     * thing it warned of: keeping a `JSValue` in C is a strong reference the
     * collector cannot see, and `JS_FreeRuntime` aborts on anything still alive.
     * What makes it safe is the line below it -- `gc_mark` -- which this class
     * has had since `w->form` and `w->menu` needed it.  Every one of these is
     * reported there and freed in the finalizer, or the assertion says so at
     * teardown, loudly, and `tests/asan.sh` runs it on every project.
     *
     * JS_UNDEFINED until something writes one.  The four that JavaScript reads
     * are reached through accessors on `Widget.prototype` (`__declared` is the
     * only one it also writes), which are defined outside the published tables
     * because they are not published surface.
     */
    JSValue    declared;   /* [declared, applied] per property the loader
                            * substituted -- written by C and by rad.js both */
    JSValue    children;   /* containers: the wrappers of what is inside */
    JSValue    menus;      /* forms: the menu spec, as it was read */
    JSValue    actions_spec; /* forms: the commands, likewise -- not `actions`,
                              * which is the GSimpleActionGroup above */
    JSValue    columns;    /* tables: the declared columns */
    JSValue    painter;    /* drawing areas: made on the first frame painted */
    /*
     * `On(event, fn)`: this control's own handlers, keyed by event name.
     *
     * The seventh note, and the only one an application writes on purpose --
     * which is why it is here rather than as an own property of the wrapper.
     * A handler closes over the form, the form reaches the control through
     * `__children`, and the control reaches the handler through this: an
     * ordinary cycle that collects **because** `gc_mark` below reports it.
     */
    JSValue    handlers;
    /* What `Form.Bind` listens to on this control, by event. Run before the
     * program's own handler and never instead of it: see `emit_bound`. */
    JSValue    bound;
    /* decimal boxes: the exact value.  The eighth note, and the one that is a
     * strong reference to *the value the control shows* -- see bta_decimal.c's
     * `bta_decimal_new` and the control's own note in bta_controls.c. */
    JSValue    decimal;
};

struct BtaApp {
    JSRuntime      *rt;
    JSContext      *ctx;
    GtkApplication *gapp;

    char           *dir;      /* project directory */
    char           *name;
    /* What the project calls its own release, verbatim out of project.btp;
     * "" when it declares none, which is an ordinary state and not a fault. */
    char           *version;
    /*
     * project.btp's "id": the application's reverse-DNS identity, and the one
     * name its window class, its metainfo and its package all share. **Every
     * application -- one with "startup" or "main" -- declares one**; a library
     * (neither) has none, and `bta_app_new` refuses it as a library rather than
     * asking for an id. `bintana test` runs a library under the test host's
     * id, `io.github.getbintana.Test`. See `bta_app_run` for where the id
     * becomes the window's.
     */
    char           *id;
    char           *startup;  /* class name of the form to open first */
    /*
     * project.btp's "main": the function to call instead of opening a form.
     * NULL for an ordinary application, and the whole of what makes a project a
     * console one -- there is no second switch, because a project either shows
     * a window or it does not.
     */
    char           *entry;
    GPtrArray      *sources;  /* absolute paths of .js files, in load order */
    /*
     * project.btp's "privileged": the helper projects this application may ask
     * the OS to run elevated, resolved to absolute directories.  Empty when it
     * declares none.  `Privilege.Run` accepts nothing outside this list, and a
     * helper must be a `main` project -- see `runtime/src/bta_privilege.c`.
     */
    GPtrArray      *privileged;
    /*
     * The libraries `project.btp`'s "uses" named, resolved to absolute
     * directories in the order they were declared.  A library is a directory of
     * `.js` and `.form` files and nothing else: its sources load before the
     * project's own and its forms are indexed with them, which is the whole of
     * what makes its classes usable from a `.form`.
     */
    GPtrArray      *libs;
    /*
     * The native plugins the libraries carried and the runtime loaded, in load
     * order.  Empty (NULL) for the ordinary project, whose libraries are all
     * JavaScript.  `bta_plugins_load` fills it and `bta_plugins_cleanup`
     * releases it; the entries are bta_plugin.c's own, which is why the type
     * here is only GPtrArray.
     */
    GPtrArray      *plugins;
    /*
     * The native plugins a library's `"plugin": "lazy"` deferred, with the
     * directory and shared object they would load from.  `Runtime.LoadPlugin`
     * opens one on the main thread and moves it to `plugins`; a program that
     * never asks never maps it.
     */
    GPtrArray      *lazy_plugins;
    GHashTable     *forms;    /* class name -> its .form, anywhere in the tree */
    char          **args;     /* NULL-terminated; argv after the project dir */

    /* The console loop, so Application.Quit can stop it. NULL while a form
     * application runs: there GtkApplication owns the loop. */
    GMainLoop      *loop;
    /* Quit was called. Its own flag because a console `main` can call it before
     * the loop exists, and a loop that has not started cannot be stopped. */
    bool            quitting;
    /*
     * An error nobody caught has been reported (`bta_dump_error`, where every
     * uncaught one ends).  The console loop reads it at the end: a traceback
     * that leaves the status at `0` is a failure a runner, a build step or CI
     * reads as success.  `Application.Quit(code)` outranks it.
     */
    bool            uncaught;

    JSValue         startup_form;
    int             exit_code;
    /* project.btp's "singleInstance": a second run of this project hands its
     * arguments to the first and exits.  Needs an "id" -- it is the name the
     * instances find each other by. */
    bool            single;
    /* `on_activate` has built the startup form.  A remote activation of a
     * single-instance application reaches the same signal and must not build
     * a second one. */
    bool            activated;

    /*
     * How this run is to look, from the command line and never from the
     * project: `--text-scale`, `--theme` and `--rtl`. What the IDE's preview
     * asks for, and what anybody checking a form against a long translation,
     * a large font or the other direction can ask for by hand. Applied in
     * `on_activate`, once GTK is up and before the first widget exists.
     * `text_scale` 0 and `theme` NULL mean *as the desktop says*.
     */
    double          text_scale;
    char           *theme;
    bool            rtl;

    /* `bintana test`: run the `*Test.js` files in `tests/` instead of the startup form or
     * `main` (`run_tests`), print a line per test, or a JSON line with
     * `--json`, and keep only the tests whose `Class.method` contains
     * `test_filter` when there is one. */
    bool            testing;
    bool            test_json;
    char           *test_filter;
};

extern JSClassID bta_widget_class_id;

/* Set on every GtkWidget we create, so a GTK child can be mapped back to its
 * BtaWidget when walking a container. Cleared by the finalizer. */
#define BTA_WIDGET_QUARK "bta-widget"

/*
 * One entry per widget class.  bta_widgets_init() walks the table once,
 * chaining each prototype onto its parent's and exposing the constructor as a
 * global, so declaring a new control means adding a row plus a build function
 * -- no plumbing.
 */
typedef struct BtaClass {
    const char *name;
    const char *parent;                 /* NULL for the root class */
    void      (*build)(BtaWidget *w);   /* create the GTK side */
    const JSCFunctionListEntry *props;
    int         nprops;
    bool        is_form;

    /* The values one of this class's properties accepts, comma separated, or
     * NULL when it is free-form.  This is what turns a string property into a
     * drop-down in a property editor instead of a text field, and it belongs
     * next to the property so the two cannot disagree.  The returned string
     * must outlive the call (a literal, or a cached one). */
    const char *(*options)(const char *prop);

    /*
     * The member that holds this class's **value** -- the one a binding to a
     * record's field reads and writes: `Text` for a `TextBox`, `Value` for a
     * `SpinBox`, `Active` for a `CheckButton`.  NULL for a class that has no
     * value to show, which is most of them.
     *
     * And the **event that says the value is done being edited**, which is
     * not the same for every class: a `TextBox` is done on `Activate`, a
     * `ComboBox` on `Select`, a `CheckButton` on `Click`, a `DatePicker` when
     * the day is picked.  NULL for a class whose value is only ever settled by
     * losing the focus.
     *
     * Both are declared per class and not guessed from the name, for the
     * reason `texts` is: a class says which of its members is its value,
     * because `Text` means a caption on a `Label` and the text a person typed
     * on a `TextBox`, and a binding that read the wrong one would show the
     * wrong thing without saying so.  The kind of the value is not declared:
     * it is what the member holds when it is read, which is the answer that
     * cannot drift from the control.
     */
    const char *value_member;
    const char *value_done;

    /*
     * The member that takes **the list of choices** a record's field declares
     * -- `Items` for a `ComboBox` and a `ListBox` -- or NULL for a control
     * that has no list to be given.
     *
     * It is what makes a bound `Field.Enum` show a drop-down that offers the
     * field's own values: the shape says what it accepts, and the control is
     * handed exactly that, so the list and the setter cannot drift.  Declared
     * per class for the reason the value is: a class says which of its members
     * a list of choices goes to.
     */
    const char *choice_member;

    /*
     * The properties of this class that hold text a person reads, comma
     * separated; NULL when it has none.  This is what the .form loader looks
     * up in the catalogue, what a property editor offers a sample value for,
     * and what an extractor collects -- one declaration, three consumers, so
     * none of them keeps a list that can drift.
     *
     * It is declared per class and not deduced from the name for a reason that
     * would otherwise be a disaster: `SourceEditor.Text` is source code and
     * `Terminal.Text` is a screen of output.  Translating either would be
     * silent and catastrophic, so a class says which of its strings are prose.
     *
     * Accumulated along the class chain rather than first-match, unlike
     * `options`: a Button's text properties are its own *plus* Widget's
     * Tooltip.
     */
    const char *texts;

    /*
     * The properties a `.form` applies **after the class's children are
     * built**, comma separated; NULL when every property makes sense before.
     *
     * A property can depend on data the children bring: `ListBox.Index` and
     * `ComboBox.Index` select a row, and there are no rows until `Items` has
     * been applied -- while the serialiser writes `Index` first because it
     * sorts. Settling that in the loader is the same choice `Action` (last)
     * and `Arrangement` (first) already are, and a class that says *after the
     * children* needs no pending value in its own setter.
     *
     * Read by both loaders: `bta_form.c` for the file a form is built from,
     * and `forms.js`'s `AddNode` for a node a designer or a program builds.
     * `Widget.DeferredProperties(type)` is the one answer they share.
     */
    const char *deferred;

    /*
     * The events this class raises, comma separated; NULL when it raises none of
     * its own.  **The first is the default** -- the one a double click in the
     * designer writes, which is the one you almost always want.
     *
     * Declared here for the same reason `texts` is: the answer belongs next to
     * the class, and the alternative is a list somewhere else that drifts the
     * first time a control is added. There was such a list -- `DEFAULT_EVENT` in
     * ide/Designer.js, fifteen types written by hand with `|| "MouseDown"` as the
     * fallback -- so `ColorButton`, `FontButton`, `Notebook`, `Switcher` and
     * `RowList` all double-clicked into a mouse handler nobody wanted.
     *
     * Accumulated along the class chain like `texts` and unlike `options`: a
     * Button's events are its own `Click` *plus* every one Widget raises.
     */
    const char *events;

    /*
     * Whether **this build** can run one.  True for all but the classes whose
     * engine is optional at build time, which declare their own answer.
     *
     * A separate question from whether the class is *there*: `Terminal`
     * without VTE still exists, still builds, still loads out of a `.form` and
     * still answers every property -- what it cannot do is start a child.  So
     * `Widget.Types()` keeps meaning *what classes there are* and this is
     * *what this build can run*, which is the one a palette wants: a control it
     * offers is a control the user can finish.
     *
     * Declared per class for the reason `texts` and `events` are: the answer
     * belongs beside the class, and the alternative is a list of the optional
     * ones somewhere else, drifting from the first `#ifdef` that moves.
     * Not accumulated along the chain -- availability is one class's own.
     */
    bool        available;

    /*
     * Whether **this machine** can run one right now, for a class whose answer
     * is not a build-time constant.  `available` is the default and this, when
     * set, is the answer: `Widget.Available(type)` and an instance's
     * `Available` both come through `bta_class_runnable`.
     *
     * `Video` is the class that needed it.  `Terminal`'s answer is whether VTE
     * was linked in, which is a constant of the build; a `Video` needs a
     * GStreamer base and the `gtk4paintablesink` element, and either can be
     * missing on a machine whose runtime has GStreamer -- and the program that
     * asks is the palette, before anything is played.
     *
     * **The probe caches its own answer.**  It runs on the first question and
     * the answer cannot change while the process lives; `Video`'s asks the
     * GStreamer registry, which is 6 ms with the cache warm and 573 ms cold
     * (measured), and that bill is why this is asked lazily rather than at
     * start-up.
     */
    bool      (*probe)(void);

    JSValue     proto;                  /* filled in by bta_widgets_init */
    JSValue     ctor;
} BtaClass;

/*
 * Widgets are declared per module and gathered here.  Modules register in
 * dependency order (see bta_class_table), because a class's parent prototype
 * has to exist before the child can chain onto it.
 */
void      bta_register_classes(const BtaClass *rows, int n);
BtaClass *bta_class_table(int *count);
BtaClass *bta_class_find(const char *name);
void      bta_seal_methods(JSContext *ctx);
/*
 * Says which member of a class holds its value, and the event that says the
 * value is done being edited (see `BtaClass.value_member` and
 * `BtaClass.value_done`).  Called by the module that owns the class, beside
 * the rows that declare it, so the two cannot drift -- and **refusing a name
 * that is not a class**, so a class renamed without this is caught here and
 * not by a binding that finds no value where one was promised.
 */
void      bta_class_value(const char *cls, const char *member, const char *done);
/* Says which member of a class takes the list of choices a field declares --
 * `Items` for a `ComboBox`, and nothing for a `TextBox`. */
void      bta_class_choices(const char *cls, const char *member);

void bta_core_register(void);      /* bta_controls.c */
/* A radio button's group is the container it is in, so the set changes whenever
 * a child is added or taken out. GTK's group is a chain and not a name, so it is
 * rebuilt from the slot's children; `child` is the one that arrived or left, and
 * anything that is not a radio returns at once. */
void bta_radio_regroup(GtkWidget *slot, GtkWidget *child);
void bta_layout_register(void);    /* bta_layout.c   */
void bta_notebook_register(void);  /* bta_notebook.c */
/* A page just added: give it the tab name the .form promised, if any. Properties
 * are applied before children exist, so the promise outlives the assignment. */
void bta_notebook_page_added(GtkWidget *notebook, GtkWidget *page);

/*
 * The event a control raises when its value changes, for the ones GTK reports
 * through a signal that does not recurse (`notify::*`, `value-changed`). Such a
 * signal says nothing while its own handler runs and repeats itself afterwards,
 * so a handler that changed its own control was told when it was over -- past
 * the `busy` flag it had put up for exactly that -- and told again for ever.
 *
 *   `_signal`  in GTK's handler, with the value there is now;
 *   `_settle`  at the end of every verb that may have changed the value: it
 *              raises at once what was changed from inside the event;
 *   `_raise`   for a verb that kept GTK quiet and says it itself.
 *
 * The value is only compared, so anything that tells two apart will do.
 */
void bta_change_signal(BtaWidget *w, const char *event, gint64 now);
void bta_change_settle(BtaWidget *w, const char *event, gint64 now);
void bta_change_raise(BtaWidget *w, const char *event, gint64 now);
/* The first two, for an event that carries one argument: a plain number. */
void bta_change_signal_arg(BtaWidget *w, const char *event, gint64 now, int arg);
void bta_change_settle_arg(BtaWidget *w, const char *event, gint64 now, int arg);
gint64 bta_change_double(double v);

/*
 * `Select` for a control that holds many rows: it is raised when what is
 * selected changes, **a selection that went empty included**. GTK says a row
 * chosen; a row that left with its selection it says or not by the class and
 * the mode, and from inside the removal, where no JavaScript may run.
 *
 *   `_hold`    before a verb that may take rows away, with how many are
 *              selected; GTK's own word is not heard while one is up;
 *   `_settle`  after it, with how many are now: the outermost one raises one
 *              `Select` when the number moved. **The handler may have let go of
 *              the control**: nothing is asked of it after;
 *   `_signal`  in GTK's handler;
 *   `_left`    in a model's `items-changed`: rows gone by a road no verb of ours
 *              is around (a node folded by the person). Asked again from an idle.
 *   `_quiet`   the end of an assignment that raises nothing.
 */
typedef guint (*BtaSelectCount)(BtaWidget *w);
void bta_select_hold(BtaWidget *w, BtaSelectCount count);
void bta_select_settle(BtaWidget *w, BtaSelectCount count);
void bta_select_quiet(BtaWidget *w, BtaSelectCount count);
void bta_select_signal(BtaWidget *w, BtaSelectCount count);
void bta_select_left(BtaWidget *w, BtaSelectCount count);
guint bta_list_box_selected(BtaWidget *w);
void bta_switcher_settle(BtaWidget *w);
GtkWidget *bta_switcher_heir(GtkWidget *stack, GtkWidget *page);

/* Around anything that makes a notebook change page: `Switch` is raised by the
 * outermost settle, and never from inside GTK. NULL is no notebook. */
void bta_notebook_hold(GtkWidget *notebook);
void bta_notebook_settle(GtkWidget *notebook);
void bta_switcher_register(void);  /* bta_switcher.c */
/* The same promise a Switcher's Tabs makes, kept as each page arrives; a page
 * nothing named gets one anyway, because a nameless button is a blank one. */
void bta_switcher_page_added(GtkWidget *stack, GtkWidget *page);
/* Moves a page among its siblings. GTK has no reorder for a stack, so this is
 * where the pages are taken out and put back; false when it is not one. */
bool bta_switcher_reorder(BtaWidget *w, GtkWidget *child, int index);
void bta_paint_register(void);     /* bta_paint.c: DrawingArea */
/* One frame of a control's handler against a surface somebody else owns, and
 * whether one is already running. `page` is the sheet, 1-based; `DrawPage`
 * is raised when the form declared one. What `Printer` draws through. */
bool bta_paint_page(BtaWidget *w, cairo_t *cr, int width, int height, int page);
bool bta_paint_busy(JSContext *ctx, BtaWidget *w);
bool bta_paint_draws(BtaWidget *w);
void bta_printer_init(JSContext *ctx, JSValue global);
void bta_pdf_init(JSContext *ctx, JSValue global);
/* Lets go of the documents kept for NSS's sake; at exit, after the runtime. */
void bta_pdf_cleanup(void);
/* Key: a private key from a file or a token, through GnuTLS (bta_key.c). */
void bta_key_init(JSContext *ctx, JSValue global);
/* The Painter class, which is not a widget: registered with the runtime's
 * other non-widget classes rather than in the widget table. */
void bta_painter_init(JSContext *ctx, JSValue global);
/* `Text`: what a string measures, asked where there is no painter -- the same
 * font map and the same resolution a Painter's TextWidth answers with. */
void bta_metrics_init(JSContext *ctx, JSValue global);
/* `Drawing`: a Painter over a PNG or a PDF with no control behind it, so a
 * project with no display can draw a document. */
void bta_drawing_init(JSContext *ctx, JSValue global);
void bta_text_register(void);      /* bta_text.c: Editor and TextEditor */
/* `Spell`: words and sentences on liblanguage, with no toolkit in it, so the
 * console host and a task have it too (bta_spell.c). */
void bta_spell_init(JSContext *ctx, JSValue global);
void bta_spell_cleanup(void);
/* What the editors' underline asks of it. All of these may be called from any
 * thread. The first that needs the words of a language loads them, and the
 * first `bta_spell_grammar` its rules, which takes up to two seconds:
 * `bta_spell_loaded` never waits, and is about the words. */
typedef struct {
    guint char_start, char_end;    /* a GtkTextBuffer's offsets */
    guint u16_start, u16_end;      /* JavaScript's */
    guint byte_start, byte_len;
} BtaSpellRange;
typedef struct {
    guint  char_start, char_end;
    char  *message;
    char  *rule;
    char **corrections;
} BtaGrammarIssue;
/* The code of a language that is here, "" being the one in use, or NULL. */
char   *bta_spell_code(const char *given);
bool    bta_spell_loaded(const char *code);
void    bta_spell_load(const char *code);
GArray *bta_spell_scan(const char *code, const char *text, gsize len);
GArray *bta_spell_grammar(const char *code, const char *text, gsize len,
                          const char *const *rules, gsize n_rules, int *cancel);
char  **bta_spell_corrections(const char *code, const char *word);
char   *bta_spell_learn(const char *code, const char *word, bool forever);
/* Called in the main loop when a word or the language in use changes. */
void    bta_spell_on_changed(void (*hook)(void));
/* The wavy underlines of both editors (bta_spell_editor.c): what the
 * properties `SpellCheck`, `GrammarCheck` and `SpellLanguage` hold, and the
 * buffer hook `Change` calls. */
bool bta_spell_editor_enabled(BtaWidget *w, bool grammar);
void bta_spell_editor_set(BtaWidget *w, bool grammar, bool on);
void bta_spell_editor_set_language(BtaWidget *w, const char *language);
const char *bta_spell_editor_language(BtaWidget *w);
void bta_spell_buffer_changed(GtkTextBuffer *buf);
/* The plumbing both editors need over whichever view they built: the scroller
 * that becomes `gtk`, the buffer's `Change` and `Cursor`, and the watch without
 * which those handlers outlive the widget. */
void bta_text_view_setup(BtaWidget *w, GtkWidget *view);
/* The line a JS caller means, 1-based and clamped, as an iter at its start --
 * shared because a SourceEditor's marks are placed by line too. */
void bta_text_iter_at_line(GtkTextBuffer *buf, GtkTextIter *it, int32_t line);
/*
 * The two string bridges `Editor` and `Text` share, over a plain UTF-8 buffer.
 *
 * **A character offset and a JavaScript index are not the same number**, and
 * neither side may answer with the other's: `Offset`/`OffsetAt` count
 * characters, as `Column` and `Select` do; `LineOf` receives the index a
 * search produced (`Regex.Index`, `indexOf`), which counts UTF-16 units.  See
 * `bta_line_of_utf16` for why the conversion cannot be the identity.
 */
int  bta_line_of_utf16(const char *utf8, int index);
/* `Text.LineOf(text, index)` (bta_util.c), installed by both hosts. */
JSValue bta_text_line_of(JSContext *ctx, JSValueConst this_val,
                         int argc, JSValueConst *argv);
/* `Printer.Papers`' table (bta_util.c), the same in both hosts. */
JSValue bta_papers_new(JSContext *ctx);
int  bta_chars_at_position(const char *utf8, int line, int column);
void bta_editor_register(void);    /* bta_editor.c: SourceEditor */
void bta_terminal_register(void);  /* bta_terminal.c */
void bta_tree_register(void);
void bta_table_register(void);      /* bta_tree.c     */

/*
 * Convenience for the module tables.  Designated initialisers, so a field
 * added to BtaClass costs nothing here -- `texts` arrived that way.
 *
 * With one exception, which is why there is an inner macro: a field whose
 * sensible default is **not** the zero value cannot be left out.  `available`
 * is `true` for every class but one, and a `bool` omitted from a designated
 * initialiser is `false` -- so `BTA_CLASS_FULL` fills it in and
 * `BTA_CLASS_OPTIONAL` is how the exception says otherwise.
 */
#ifdef BTA_META_ONLY
/* The metadata host has no toolkit: the row keeps what it says about itself
 * and drops the two function pointers that would pull GTK into the link. */
# define BTA_CLASS_BUILD(build_) NULL
# define BTA_CLASS_PROBE(probe_) NULL
#else
# define BTA_CLASS_BUILD(build_) build_
# define BTA_CLASS_PROBE(probe_) probe_
#endif

#define BTA_CLASS_AT(cname, parent_, build_, props_, nprops_, is_form_,   \
                     options_, texts_, available_, probe_, events_,      \
                     deferred_)                                           \
    { .name = cname, .parent = parent_,                                   \
      .build = BTA_CLASS_BUILD(build_),                                   \
      .props = props_, .nprops = nprops_, .is_form = is_form_,            \
      .options = options_, .texts = texts_, .deferred = deferred_,        \
      .events = events_,                                                  \
      .available = available_, .probe = BTA_CLASS_PROBE(probe_),          \
      .proto = JS_UNDEFINED, .ctor = JS_UNDEFINED }

/* Available, which all but the optional-engine classes are (see the field). */
#define BTA_CLASS_FULL(cname, parent_, build_, props_, nprops_, is_form_, \
                       options_, texts_, events_)                         \
    BTA_CLASS_AT(cname, parent_, build_, props_, nprops_, is_form_,       \
                 options_, texts_, true, NULL, events_, NULL)

/*
 * Every variant takes `events` where a class states what it raises, beside
 * everything else about itself.  NULL for the containers that raise nothing of
 * their own -- which is most of them, and saying so is the point.
 * `BTA_CLASS_DEFERRED` is the one that adds the property phase after it.
 */
#define BTA_CLASS(cname, parent, build, props, is_form, events) \
    BTA_CLASS_FULL(cname, parent, build, props, (int)G_N_ELEMENTS(props), \
                   is_form, NULL, NULL, events)
#define BTA_CLASS_BARE(cname, parent, build, is_form, events) \
    BTA_CLASS_FULL(cname, parent, build, NULL, 0, is_form, NULL, NULL, events)
/* Same, for a class that has enumerated properties (see BtaClass.options). */
#define BTA_CLASS_ENUM(cname, parent, build, props, is_form, options, events) \
    BTA_CLASS_FULL(cname, parent, build, props, (int)G_N_ELEMENTS(props), \
                   is_form, options, NULL, events)
/* ...and for one that has properties holding prose (see BtaClass.texts). */
#define BTA_CLASS_TEXT(cname, parent, build, props, is_form, texts, events) \
    BTA_CLASS_FULL(cname, parent, build, props, (int)G_N_ELEMENTS(props), \
                   is_form, NULL, texts, events)
#define BTA_CLASS_ENUM_TEXT(cname, parent, build, props, is_form, options, texts, events) \
    BTA_CLASS_FULL(cname, parent, build, props, (int)G_N_ELEMENTS(props), \
                   is_form, options, texts, events)
/*
 * ...and for one whose `.form` node applies a property **after its children**
 * (see BtaClass.deferred): `ListBox`, `ComboBox`, `RowList`,
 * `Notebook` and `Switcher` are the callers, and `deferred` is the
 * comma-separated list.  `options` and `texts` are both passed because either kind of class can have one.
 */
#define BTA_CLASS_DEFERRED(cname, parent, build, props, is_form, options,    \
                           texts, events, deferred)                          \
    BTA_CLASS_AT(cname, parent, build, props, (int)G_N_ELEMENTS(props),      \
                 is_form, options, texts, true, NULL, events, deferred)
/*
 * ...and for a class whose engine is optional at build time, which says so
 * itself: `Terminal` is the one, and `#ifdef BTA_HAVE_VTE true #else false` is
 * the whole of the declaration.  `available` comes before `events` because
 * every variant takes `events` last.
 */
#define BTA_CLASS_OPTIONAL(cname, parent, build, props, is_form, available, events) \
    BTA_CLASS_AT(cname, parent, build, props, (int)G_N_ELEMENTS(props), \
                 is_form, NULL, NULL, available, NULL, events, NULL)

/*
 * ...and for the class whose answer is **asked of the machine**, not declared
 * at build time: `probe` is what `Widget.Available(type)` and the instance's
 * `Available` answer with (see BtaClass.probe).  It takes `options` because
 * `Video` -- the one class that needed this -- has enumerated properties.
 */
#define BTA_CLASS_ENUM_PROBE(cname, parent, build, props, is_form, options,  \
                             probe, events)                                  \
    BTA_CLASS_AT(cname, parent, build, props, (int)G_N_ELEMENTS(props),      \
                 is_form, options, NULL, true, probe, events, NULL)

/* The answer for a class, whichever way it declares it. */
bool bta_class_runnable(const BtaClass *cls);

BtaApp *bta_current_app(void);

/* --- runtime ------------------------------------------------------------ */
/* The application at `project_dir`; `testing` lets a library -- no `startup`,
 * no `main` -- be held for `bintana test`, under the test host's id. A library
 * without it is refused as one. */
BtaApp *bta_app_new(const char *project_dir, bool testing);
void    bta_app_free(BtaApp *app);
int     bta_app_run(BtaApp *app, int argc, char **argv);

char   *bta_read_file(const char *path, size_t *len);
/* The target's platform tag (`linux`, `windows`, `macos`), the spelling a
 * source-file suffix and `Environment.Platform` share; "" for another system. */
const char *bta_platform(void);
/* The same bytes as UTF-8 text: a UTF-8 BOM is dropped and a UTF-16/32 BOM is
 * decoded, because that is what a Windows editor writes.  A file with no BOM is
 * copied byte for byte.  Answers a newly allocated, NUL-terminated string. */
char   *bta_text_from_bytes(const char *data, gsize len, gsize *out_len);
/* A `GError` as a stable sentence of ours, out of its domain and code -- never
 * `err->message`, which GLib translates on each desktop.  See bta_util.c. */
const char *bta_gerror_text(const GError *err);
/* And `errno`'s: `g_strerror` is translated too. */
const char *bta_errno_text(int errnum);
/* Loads one project or library file the way both hosts do (bta_module.c).
 * The `_keep` form answers -1 with the error still pending. */
int     bta_eval_file(JSContext *ctx, const char *path);
int     bta_eval_file_keep(JSContext *ctx, const char *path);
void    bta_dump_error(JSContext *ctx);
/* The report is shared (bta_error.c); the host marks the run as failed and
 * says whether it is still showing the error -- true until it calls
 * `bta_error_reporting_done`. The two colours are the terminal's, or "". */
void    bta_host_error_uncaught(void);
bool    bta_host_show_error(JSContext *ctx, const char *msg, const char *stack);
void    bta_error_reporting_done(void);
const char *bta_error_red(void);
const char *bta_error_plain(void);
/* The language without any project (bta_language.c): the intrinsics every
 * host and every `Task` worker start from, and the closing that takes the
 * hatches away once the prelude has what it needs. Both hosts link the one
 * file, so a `main` under `bintana` and under `bintana-gui` is one language. */
JSContext *bta_new_context(JSRuntime *rt);
void       bta_close_hatches(JSContext *ctx);
/* rad.js's door to C (`preludeHooks`): installed by the hosts that run tests,
 * read by name, freed before the context goes. bta_language.c. */
void       bta_prelude_hooks_install(JSContext *ctx, JSValueConst global);
JSValue    bta_prelude_hook(JSContext *ctx, const char *name);
void       bta_prelude_hooks_free(void);
/* What to write instead of a name the language took away: `""` when nothing
 * replaces it, NULL for a name that was never taken. */
const char *bta_replacement_for(const char *name);
/* What to write instead of calling a global that is an object now (`Exec`),
 * or NULL. */
const char *bta_call_replacement_for(const char *name);
/* The same for a member -- `Object.keys`, or one this runtime renamed
 * (`Text.Escape`) -- given the engine's receiver and member; `*owned` is set
 * when the answer was built, and the caller frees it. */
const char *bta_member_replacement_for(const char *owner, const char *member,
                                       char **owned);
/* `Runtime.Replacements()`, off the same rows, for either host to install. */
JSValue bta_application_replacements(JSContext *ctx, JSValueConst this_val,
                                     int argc, JSValueConst *argv);
/* A renamed property's old name, left on `proto` as a refusal that names the
 * new one (bta_language.c); each class calls it beside `JS_SetClassProto`. */
void bta_retire_properties(JSContext *ctx, JSValueConst proto, const char *owner);
/* Whether an accessor is one of those refusals: one function as getter and
 * setter, which nothing else is. Whatever lists a class's members skips it. */
bool bta_is_retired_accessor(JSContext *ctx, JSValueConst getter,
                             JSValueConst setter);
/* `Runtime.LibraryPath` and `Runtime.Libraries` (bta_project.c): the
 * search `uses` resolves with, from the running project when none is named. */
JSValue bta_application_library_path(JSContext *ctx, JSValueConst this_val,
                                     int argc, JSValueConst *argv);
JSValue bta_application_libraries(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv);
/* `Application.HasCommand` (bta_sys.c) and `Runtime.Globals`
 * (bta_language.c), the same in both hosts. */
JSValue bta_application_has_command(JSContext *ctx, JSValueConst this_val,
                                    int argc, JSValueConst *argv);
JSValue bta_application_globals(JSContext *ctx, JSValueConst this_val,
                                int argc, JSValueConst *argv);
/* A function forms.js handed C through `formsHooks` (`showError`,
 * `showPrintPreview`, `rememberWindow`), or undefined. bta_runtime.c. */
JSValue bta_forms_hook(JSContext *ctx, const char *name);
JSValue bta_application_uses(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv);
/*
 * A fatal error raised from C, before any project code has run: it always goes
 * to stderr, and -- when there is a display and an application to own it -- into
 * the same alert a JavaScript error gets.  A form project started from a menu
 * has no terminal to read, and `bta_plugins_load` is the caller that made this
 * necessary: a shared object that will not load stopped the program with
 * nothing on screen.
 *
 * It returns once the alert has been dismissed, so the caller can quit knowing
 * it was seen.  A console project is unaffected: stderr is where its reader
 * already is.
 */
void    bta_report_fatal(BtaApp *app, const char *message);

/* `Message` (bta_message.c), and the host's half of it: show `text` (kind 0
 * Info, 1 Warning, 2 Error) and answer true, or answer false when there is no
 * display and the shared half prints it to stderr. */
void    bta_message_init(JSContext *ctx, JSValueConst global);
bool    bta_message_show(int kind, const char *text, JSContext *ctx,
                         JSValueConst done);

/* The globals a `Task` worker gets that belong to the host that started it,
 * installed by `bta_task.c` after the shared ones: the graphical host's
 * `Bitmap`, `Probe`, `PdfDocument` and `Tray`'s refusals, and in the core
 * `Bitmap` only when the drawing module is loaded. */
void    bta_task_worker_host(JSContext *ctx, JSValueConst global);
/* The host's word when a `Task` is about to start, on the main thread: the
 * console host loads its drawing module there, so a class a worker registers
 * has its number from the main runtime first (QuickJS-ng numbers classes per
 * runtime into one process-wide variable). The graphical host has nothing
 * to do. */
void    bta_task_starting(JSContext *ctx);

/* --- runtime parts (bta_part.c) -------------------------------------------
 *
 * A **part** is a half of the runtime that lives in a file of its own, so a
 * program that never touches it never maps what it links, and an installation
 * that leaves the file out is smaller: `drawing` (cairo, Pango, GdkPixbuf) for
 * the core, `media` (GStreamer) for both hosts.
 *
 * This is **not** the plugin ABI of `bta_plugin.h`: a part is the runtime's
 * own source built separately, shares its headers and resolves its symbols
 * from the executable that loads it -- so a part is built for one host and
 * named after it (`bintana-<part>` is the core's, `bintana-gui-<part>` the
 * graphical host's), and it is rebuilt with the runtime. The loader refuses a
 * part of another ABI, another version or another host, with a sentence.
 *
 * A part answers one symbol, `bta_part_entry`, with the table below. Every
 * hook is optional. `abi` comes first so a part of any ABI can be asked.
 */
#define BTA_PART_ABI 2   /* 1 was the drawing module's own three symbols */

typedef struct BtaPart {
    int          abi;        /* BTA_PART_ABI */
    const char  *name;       /* "media" */
    const char  *host;       /* "core" or "gui": which executable it resolves against */
    const char  *version;    /* BTA_VERSION_STRING of the build that made it */
    /* Widget class rows, into the class table while it is assembled -- so a
     * part with widget classes is opened before the graphical host's table
     * exists, never later. */
    void       (*register_classes)(void);
    /* The globals, into the main context. */
    bool       (*init)(JSContext *ctx, JSValue global);
    /* A `Task` worker's share, if any. */
    bool       (*worker_init)(JSContext *ctx, JSValue global);
    /* At teardown, while the context is still alive. */
    void       (*cleanup)(void);
    /* What is owed an answer: the loop does not end while this is non-zero. */
    guint      (*pending)(void);
} BtaPart;

/* The entry every part file exports. */
typedef const BtaPart *(*BtaPartEntry)(void);

/* Open `bintana[-gui]-<name>` from beside the executable or the installed
 * libdir, once per process and under a lock. NULL when it is not to be had;
 * `bta_part_error` then says why (missing, did not load, another ABI...). */
const BtaPart *bta_part_open(const char *name);
const char    *bta_part_error(const char *name);

/* The parts this process uses, in the order they were added: opened ones and
 * the built-in halves that stand in for a missing one. `register`, `init`,
 * `cleanup` and `pending` walk them; `init` installs each part once. */
void  bta_parts_use(const BtaPart *part);
void  bta_parts_register(void);
bool  bta_parts_init(JSContext *ctx, JSValue global);
void  bta_parts_cleanup(void);
guint bta_parts_pending(void);

/* Names a part brings, installed as getters that open and install the part
 * on the first touch of any of them, then answer the real value -- a program
 * that never touches them never maps the part. `within` is NULL for the
 * global object, or the name of a global object whose members these are
 * (drawing's measurements on `Text`). A part that is not to be had installs
 * `fallback` instead, its built-in refusing half, so the names still answer
 * (`Media.Available` is false) and the verbs say why; with no fallback each
 * touch throws the `bta_part_error`. The core's road for `Media` and
 * `AudioPlayer`, and for drawing. */
void  bta_part_lazy(JSContext *ctx, const char *within, const char *part,
                    const BtaPart *fallback,
                    const char *const *names, int count);
/* Install it now, as a first touch would -- `uses: ["drawing"]`, and before
 * a `Task` starts. False when neither the part nor a fallback is to be had,
 * or its `init` refused; `bta_part_error` says the first. */
bool  bta_part_install(JSContext *ctx, const char *part);
/* Whether a part by that name is installed in this process. Any thread. */
bool  bta_part_installed(const char *part);
/* A `Task` worker's share of every installed part (`worker_init`), from the
 * worker's own thread. */
void  bta_parts_worker_init(JSContext *ctx, JSValue global);

/* What this host's parts are, each opened (not installed) to say so: a line
 * per part for `--parts`, owned by the caller, and `Runtime.Parts()`. */
char   *bta_parts_text(void);
JSValue bta_application_parts(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv);

void    bta_drain_jobs(JSRuntime *rt);   /* run pending promise callbacks */

/* A Debug line from C, where there is no argv to join: threshold, Handler,
 * sink -- everything Logger.Debug does once the line exists. The plain one
 * skips the Handler, for a context where JS must not run (a Wait's traffic,
 * whose caller is blocked mid-call). */
void    bta_log_debug(JSContext *ctx, const char *text);
void    bta_log_debug_plain(const char *text);
/* Installs `Logger` (bta_log.c); both hosts call it. */
void    bta_logger_init(JSContext *ctx, JSValueConst global);

/* Resolves a top-level class by name, including `class X {}` bindings that
 * live in the global lexical scope rather than on globalThis. */
JSValue bta_lookup_global(JSContext *ctx, const char *name);

/* The file a class is written in, or NULL for one no file holds (a class of
 * the runtime's).  A class's `.form`, its `.record` and a task's own file are
 * looked for beside it before they are looked for by name, so two files that
 * each export a `Stepper` keep a Stepper.form each.  Free it with g_free. */
char *bta_class_source(JSContext *ctx, JSValueConst ctor);

/* What a compile declares -- the array `Source.Symbols` hands back, and
 * what `Widget.Members` reads a class's own shape out of.  Takes the text and
 * owns the result. */
JSValue bta_symbols(JSContext *ctx, const char *src);
/* The same pass over a text known to be a script, for a host with no module
 * loader (bta_source.c). */
JSValue bta_symbols_script(JSContext *ctx, const char *src);
/* `Source.Symbols`, `FreeNames` and `Source.Check` (bta_source.c), which
 * every host with a module loader installs. */
JSValue bta_application_symbols(JSContext *ctx, JSValueConst this_val,
                                int argc, JSValueConst *argv);
JSValue bta_application_free_names(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv);
JSValue bta_application_check_source(JSContext *ctx, JSValueConst this_val,
                                     int argc, JSValueConst *argv);

/* --- projects and libraries (bta_project.c) ------------------------------ */
/* The project directory a command-line argument names: the directory itself,
 * or the one a `project.btp` handed over as a file sits in. Free it. */
char *bta_project_dir(const char *path);
/* `<dir>/project.btp`, or the old `project.json` when it is the only one. */
char *bta_project_manifest(const char *dir);
/* Does the manifest declare `"main"`? 1 yes, 0 no (a window project), -1 when
 * it cannot be read as a JSON object -- the full parser reports that. Reads the
 * top-level object only, so a startup project can reach the graphical host
 * without starting the language. */
int bta_project_has_main(const char *dir);
/* Whether the manifest declares `"startup"`: 1 yes, 0 no, -1 unreadable. A
 * project with neither this nor `"main"` is a library. */
int bta_project_has_startup(const char *dir);
/* Whether a library declares a display half (`"display": true`, or a non-empty
 * list of its files): 1 yes, 0 no, -1 unreadable. `bintana test` sends such a
 * library to the graphical host and one without a display to the console. */
int bta_project_has_display(const char *dir);
/* A string key out of a parsed manifest, or `fallback` when it is absent or
 * is not text. */
char *bta_project_string(JSContext *ctx, JSValueConst cfg, const char *key,
                         const char *fallback);
/* Whether the project's id is there and is an application id; when not, the
 * sentence is on stderr and the caller exits 2. `manifest` names the file. */
bool bta_project_id_ok(const char *id, const char *manifest);
/* `<base>/<id>`, created with `mode`: an application's own directory. Free it. */
char *bta_app_dir(const char *base, const char *id, int mode);
/* `CacheDirectory`'s path for that id, not created: `<cache>/<id>`, and on
 * Windows `%LOCALAPPDATA%\<id>\Cache`. Free it. */
char *bta_app_cache_path(const char *id);
/* The proxy resolver every Http session and socket that asks the system is given
 * (bta_proxy.c): the machine's own addresses direct, Windows' own settings on
 * Windows, GIO's default elsewhere. A new reference. */
GProxyResolver *bta_system_proxy_resolver(void);
/* A socket client that asks it: what a connection of the program's is made with. */
GSocketClient *bta_socket_client_new(void);
/* Every `.js` under a directory, subdirectories included. `root` skips the
 * project's own `tests/`, which a run never loads. */
void bta_collect_js(GPtrArray *out, const char *dir, bool root);
/* The basename without a source's platform tag: `Foo.windows.js` answers
 * `Foo.js`, and anything else its own basename. Free it. */
char *bta_logical_js_name(const char *path);
/* The platform a `.js` path names (`Foo.windows.js`), or NULL. */
const char *bta_js_platform(const char *path);
/* The file a `.js` path means on this platform (`Foo.<host>.js` when it is beside
 * it), or NULL for another platform's. Free it. */
char *bta_host_source(const char *path);
/* Where a library may be, most specific first; the array owns its paths. */
void bta_library_candidates(const char *project, GPtrArray *out);
/* The directory of the first place `name` is, or NULL with `tried` naming the
 * places that were not. Free the answer. */
char *bta_library_resolve(const char *project, const char *name, GString *tried);
/* What `uses` named, resolved; a name that is nowhere stops the program. */
GPtrArray *bta_project_libs(JSContext *ctx, const char *dir, JSValueConst cfg);
/* The same walk, answering NULL and the sentence instead of stopping. */
GPtrArray *bta_project_libs_or_error(JSContext *ctx, const char *dir,
                                     JSValueConst cfg, char **error);
/* Whether a library's own project.btp says `"display": true`. */
bool bta_library_needs_display(JSContext *ctx, const char *dir);
/* The files a library lists under `"display"`, which the console host skips. */
GPtrArray *bta_library_display_files(JSContext *ctx, const char *dir);
/* The project's files in load order, a library's sources in front of them. */
GPtrArray *bta_project_sources(JSContext *ctx, const char *dir, GPtrArray *libs,
                               JSValueConst cfg);
/* `path` lies inside the directory `root`, lexically. */
bool bta_path_inside(const char *path, const char *root);
/* The helper projects `"privileged"` names, canonical and inside `dir`; NULL
 * after saying why on stderr when the list is malformed. */
GPtrArray *bta_project_privileged(JSContext *ctx, const char *dir,
                                  JSValueConst cfg);

/* --- modules (bta_module.c, docs/plans/modules-plan.md) ------------------- */
/* Compiles `src` as a script, or as a module when only that compiles -- the
 * further of the two compiles decides, and its error is the one thrown.  The
 * result is a function or a module record, ready for JS_EvalFunction or
 * bta_module_run. */
JSValue bta_compile(JSContext *ctx, const char *src, size_t len,
                    const char *name, bool *is_module);
/* Evaluates a compiled module (taking it) and puts what it exports on the
 * global object; -1 with an exception pending. */
int     bta_module_run(JSContext *ctx, JSValue compiled, const char *path);
/* Once every file is loaded: refuses, naming the file and the line, a file
 * that uses with no import a name two modules export.  -1 with the exception
 * pending. */
int     bta_modules_check(JSContext *ctx);
/* With an exception pending from evaluating the script `path`: when it is the
 * engine's *redeclaration of 'X'* over a name a module exports, replaces it with
 * a sentence naming both files. */
void    bta_modules_explain(JSContext *ctx, const char *path);
/* Whether a module put `name` on the global object -- a program's name, not
 * the runtime's, which is what `Runtime.Globals` needs to tell apart. */
bool    bta_module_exported(JSContext *ctx, const char *name);

/* The files that export `name`, as a sentence, when more than one does; NULL
 * otherwise.  Free it with g_free. */
char   *bta_module_rivals(JSContext *ctx, const char *name);
/* Whether `name` was on the global object before the program's first file --
 * the runtime's own, and not the running program's. Yes when no photograph
 * was taken. What `Widget.Members` with `Sources` resolves an undeclared name
 * against, so an editor is not answered out of its own scope. */
bool    bta_module_runtime_owns(JSContext *ctx, const char *name);
/* Whether the runtime answers `name` before the program does: on the global
 * object in the photograph, or a top-level lexical binding of the prelude
 * (`hasOwn`). No when no photograph was taken. What `Source.FreeNames`
 * leaves out. */
bool    bta_module_runtime_binds(JSContext *ctx, const char *name);
/* Who exports what, for a context that is going away. */
void    bta_modules_forget(JSContext *ctx);
/* Where this context's imports resolve: `./x.js` inside `project` or one of
 * `libs`, a bare name to one of `libs` by its directory's name.  Installs the
 * runtime's module loader; copies both. */
void    bta_modules_scope(JSContext *ctx, const char *project, GPtrArray *libs);
/* Whether the file at `path` (canonical) is already a module of this context
 * -- evaluated because something imported it -- so the loader skips it. */
bool    bta_module_done(JSContext *ctx, const char *path);
/* Around a compile that only checks a text: no import reads the disk. */
void    bta_modules_checking(JSContext *ctx, bool on);
/* A library's `.js` files in the order it loads them (bta_project.c). */
GPtrArray *bta_library_sources(JSContext *ctx, const char *dir);
/* The files its `project.btp` names for a `Task` worker, or NULL when it
 * declares none.  An empty array is "no safe worker files", not "no key". */
GPtrArray *bta_library_worker_sources(JSContext *ctx, const char *dir);
/* A JSDoc comment's description and its `@returns {T}` type, each NULL when
 * absent; the caller frees both. */
void    bta_prelude_sources(const char **rad, const char **forms);
/* Runs one half of the prelude from the bytecode in the binary, not from the
 * text above (bta_prelude.c).  Answers what the script did, or an exception. */
typedef enum { BTA_PRELUDE_RAD, BTA_PRELUDE_FORMS } BtaPrelude;
JSValue bta_prelude_run(JSContext *ctx, BtaPrelude which);
void    bta_split_doc(const char *doc, char **text, char **returns, char **options);
/* A C member's description with its `@options A, B` taken off the end: the
 * text before it and the names after it, each NULL when absent. */
void    bta_doc_take_options(const char *doc, char **text, char **options);
/* The keys a native verb's `@options` declares ("A, B"), or NULL. */
const char *bta_options_declared(const char *owner, const char *member);
/* Refuse a key `opts` has that `owner.member`'s `@options` does not name, in
 * `bintana check`'s words; true when there is none, or `opts` is no plain
 * object, or the verb declares no options. A verb written in JavaScript has
 * its keys learned from its own source (bta_options_learn). bta_language.c. */
bool    bta_options_refuse(JSContext *ctx, JSValueConst opts, const char *owner,
                           const char *member);
/* The same with the sentence's own subject: which item of a menu it is. */
bool    bta_options_refuse_as(JSContext *ctx, JSValueConst opts, const char *owner,
                              const char *member, const char *what);
/* The same for a who spelled `Owner.Member`, which is how the runtime names a
 * verb in its own refusals. */
bool    bta_options_refuse_who(JSContext *ctx, JSValueConst opts, const char *who);
/* Reads the `@options` of every declaration in a source text already loaded,
 * so a verb written in JavaScript is held to the same list as a native one.
 * `bta_close_hatches` learns the preludes; the loader learns each file. */
void    bta_options_learn(JSContext *ctx, const char *src);
/* `"A, B, C"` as a JS array of names; an empty array for NULL or "". */
JSValue bta_options_array(JSContext *ctx, const char *options);

/* --- widgets ------------------------------------------------------------ */
void       bta_widgets_init(JSContext *ctx, JSValue global);
/* Releases the class table's prototypes/constructors before the context dies. */
void       bta_widgets_cleanup(JSContext *ctx);
/* Drops the keepalive every shown form holds.  A strong reference the collector
 * cannot see, so it has to go before JS_FreeRuntime -- see `BtaWidget.held`. */
void       bta_forms_cleanup(void);
/* Writes down every shown form that says `Remember`: `Application.Quit` closes
 * no window, so no close-request would do it. */
void       bta_forms_remember_all(void);
BtaWidget *bta_widget_of(JSValueConst v);
/* Unwraps `this`, throwing a TypeError when it is not a widget. */
BtaWidget *bta_this(JSContext *ctx, JSValueConst this_val);
/* A path argument: a string, or a TypeError naming `who`. `JS_ToCString` would
 * turn `undefined` into a file called `./undefined` -- which `Directory.Make`
 * created and `Database.Sqlite` opened. Every verb that touches the disk with a
 * path the program passed goes through this (bta_sys.c). */
const char *bta_file_path(JSContext *ctx, JSValueConst v, const char *who);

/* Throws an Error whose message is a sentence of any length. QuickJS's
 * `JS_Throw*Error` formats into 256 bytes and cuts the rest without a word:
 * a refusal listing two `pkcs11:` URIs lost the second one, and a message
 * quoting a long path loses its end. Use this where the text can grow --
 * paths, URIs, lists -- (bta_util.c, which every target links). */
JSValue     bta_throw_text(JSContext *ctx, const char *fmt, ...) G_GNUC_PRINTF(2, 3);

/* What a program assigns to something that shows or keeps a text, or NULL with a
 * TypeError naming it. A string, a number, a Decimal -- or any object with a text
 * of its own -- is that text; `null` is none, `""`, which is what an empty field
 * of a database arrives as; `undefined`, a list, a function and any other object
 * are refused. Every one of them goes through this and none through a bare
 * JS_ToCString, which wrote the words "undefined", "null" and "[object Object]"
 * where the text was to be. Freed with JS_FreeCString. */
const char *bta_to_text(JSContext *ctx, JSValueConst val, const char *name);
const char *bta_to_text_len(JSContext *ctx, size_t *len, JSValueConst val,
                            const char *name);

/* A number from a property setter, or false with a TypeError naming the value.
 * Every numeric setter goes through these: JS_ToInt32 turns a string that is not
 * a number into 0 without failing, which is how `Margin = "0 0 0 12"` was a
 * silent zero. */
bool       bta_to_number(JSContext *ctx, JSValueConst val, const char *name,
                         double *out);
/*
 * **What a deadline that expired waits for, before it acts**: `ms` of a loop that
 * was free. A loop the program held comes back to the deadline and to the answer
 * it was for, both due, and the deadline went first; and a grace counted by the
 * clock was spent by a program busy in stretches. So what is counted is the time
 * the loop slept, and a little of every turn, or a program that never lets go
 * would have no deadlines.
 *
 * **A delay and not a lower priority**, which was tried: a program with a `Timer`
 * of 0 ms never gets that far down.
 *
 * A deadline's callback asks this first, and while it answers true it arms itself
 * again in `BTA_DEADLINE_SLICE_MS`. Zeroed when the deadline is armed.
 */
#define BTA_DEADLINE_SLICE_MS 50
typedef struct {
    bool   waiting;
    gint64 from;      /* how free the loop had been when the wait began */
} BtaDeadline;
bool       bta_deadline_waits(BtaDeadline *d, int ms);

/* The same two for an argument somebody computed -- days to add, places to round
 * to -- where `null` and an empty text are a value that never arrived and not a
 * zero, and `true` is not a one.  `bta_to_whole` refuses a fraction too. */
bool       bta_to_amount(JSContext *ctx, JSValueConst val, const char *name,
                         double *out);
bool       bta_to_whole(JSContext *ctx, JSValueConst val, const char *name,
                        int32_t *out);
bool       bta_to_int(JSContext *ctx, JSValueConst val, const char *name,
                      int32_t *out);
/* The form whose event handler is running now, or NULL outside one -- the
 * ambient answer `Application.CurrentForm` gives and `Message` uses as a
 * parent. A component answers with its host form. */
BtaWidget *bta_current_form(void);
/* The form of the application's active window, or NULL when the active window
 * is not one of the program's forms. */
BtaWidget *bta_active_form(void);

/* Selects a row and raises `row-activated` for it, unless the `Select` handler
 * took it away: false then. `ListBox.Activate` and `RowList.Activate`. */
bool bta_list_box_choose(GtkListBox *box, GtkListBoxRow *row);
/* Selects that row and no other, with one `Select`: what assigning `Index` or
 * `Key` does where several are allowed. */
void bta_list_box_select_only(GtkListBox *box, GtkListBoxRow *row);
/* `Activate` for a row the reader activated, which is left the only one selected
 * unless Ctrl or Shift is held; `ListBox` and `RowList`. */
void bta_list_box_activated(BtaWidget *w, GtkListBox *box, GtkListBoxRow *row);
/* Whether Ctrl or Shift is down: the reader is adding to a selection. */
bool bta_selection_extending(GtkWidget *at);
/* Before a row leaves (all of them, for NULL): the focus in it stays in the list,
 * and nothing is selected by that. It can run a `LostFocus` of the program's. */
void bta_list_box_row_leaving(GtkListBox *box, GtkWidget *row);
/* The same for a GtkListView, around rows leaving: the focus waits on the list and
 * goes back to the widget that had it, when it is still drawn. `back` takes the
 * reference `lend` gave, NULL included. */
GtkWidget *bta_list_view_focus_lend(GtkWidget *list);
void       bta_list_view_focus_back(GtkWidget *list, GtkWidget *at);
/* Before a TableView or a TreeView is given the focus: it goes to its row selected. */
void bta_list_view_focus_selected(GtkWidget *view);
/* And the same when the keyboard walks into it, with Tab or an arrow. */
void bta_list_view_focus_init(GtkWidget *view);
/* The keyboard in a list: the arrows enter one that has the focus on itself and
 * not on a row, and Tab goes through it without choosing a row. */
void bta_list_box_enter_init(GtkListBox *box);
/* Calls form.<Name>_<event>() if the form defines it. */
void       bta_emit(BtaWidget *w, const char *event, int argc, JSValueConst *argv);
/* The same, answering whether the handler threw -- which only an exporter needs:
 * a frame that died halfway must not become a file that reports success. */
bool       bta_emit_ok(BtaWidget *w, const char *event, int argc, JSValueConst *argv);
/* An event asked a question: the handler's answer, and whether it threw.
 * Only for an event whose value the runtime needs -- see bta_widget.c. */
JSValue    bta_emit_answer(BtaWidget *w, const char *event, int argc,
                           JSValueConst *argv, bool *threw);
/* Whether the form declared a handler for it -- asked only where there is a
 * second event to fall back on. See bta_widget.c. */
bool       bta_has_handler(BtaWidget *w, const char *event);
bool       bta_widget_drawn(BtaWidget *w);
/* Same as bta_emit, for event sources that are not widgets (menu items).
 * Returns what the handler returned, so an event can be consumed;
 * JS_UNDEFINED when there is no handler. The caller owns the result. */
JSValue    bta_emit_on(JSContext *ctx, JSValueConst form, const char *name,
                       const char *event, int argc, JSValueConst *argv);
/* Instantiates a widget class by name, as the .form loader does. */
JSValue    bta_widget_new(JSContext *ctx, const char *type);
/* Binds a control to its owning form: sets the name used for event lookup. */
void       bta_widget_bind(BtaWidget *w, JSValueConst form, const char *name);
/* Same, for every descendant that has no form yet: a subtree assembled before
 * being attached would otherwise dispatch no events. */
void       bta_widget_bind_tree(BtaWidget *w, JSValueConst form);
/* The `enter`/`leave` of the focus, the pointer and a drag, queued while GTK walks and
 * raised after (bta_widget.c). A handler of a pointer event that emits calls
 * the first before it does, and stops if it answers false: `w` is gone. The
 * other two are the table's own leave. */
bool       bta_crossings_raise(BtaWidget *w);
void       bta_crossing_rows_left(BtaWidget *w);
void       bta_table_rows_left(BtaWidget *w);
/* "I connected a handler on this object, and it carries `w`." Anything that is
 * not the widget itself (a GtkTextBuffer, a selection model) has to say so, or
 * its handlers outlive the widget and fire into freed memory. */
void       bta_widget_watch(BtaWidget *w, gpointer object);
/* The other half, for a connection that has done its job: unhook it and let the
 * object go. A window that is realized again gets a *new* surface each time, and
 * a watch kept past its surface is one dead object per opening. */
void       bta_widget_forget(BtaWidget *w, gpointer object);
/* The key controller every widget gets, the one `KeyPress` is raised from; NULL
 * before the widget is built. */
GtkEventController *bta_widget_keys(BtaWidget *w);
/* The inverse of adopting: drop the parent's JS reference to a child. Every way
 * of removing one has to call it, or the wrappers pile up. */
void       bta_widget_release(JSContext *ctx, JSValueConst parent_val,
                             JSValueConst child_val);
/* Both halves of adding a child, whatever the container: hold a JS reference to
 * it (the wrapper owns the BtaWidget) and bind it to the form. */
void       bta_widget_adopt(JSContext *ctx, JSValueConst parent_val,
                            BtaWidget *parent, JSValueConst child_val,
                            BtaWidget *child);
/* Would this adoption hand the child two handlers for one event -- its own,
 * from `On`, and a `<Name>_<Event>` the form it is joining already answers?
 * **Asked before the child is put into GTK**, and throws when it answers true:
 * `bta_widget_adopt` runs after the attach and so cannot refuse anything. Every
 * verb that brings an *unbound* control into a container asks it first. */
bool       bta_widget_adopt_refused(JSContext *ctx, JSValueConst parent_val,
                                    BtaWidget *parent, BtaWidget *child);
/* Everything asked before a child goes into a container: not into itself, the
 * handler pair above, and -- with `move` -- out of wherever it was (so `Add`
 * moves). Answers false with an exception pending. See its note in
 * bta_widget.c. */
bool       bta_widget_bring_in(JSContext *ctx, JSValueConst parent_val,
                               BtaWidget *parent, BtaWidget *child, bool move);
/* Re-applies x/y/width/height to the GTK layout. */
void       bta_widget_relayout(BtaWidget *w);
/*
 * The first control under `w` carrying `Default` or `Cancel`, in tree order, or
 * NULL when there is none.
 *
 * Walked rather than remembered on purpose: a pointer to a button is a pointer
 * that outlives it -- the family of bug that bit `Notebook.Append` -- and there
 * is nothing here worth a weak reference for. A dialog is a dozen widgets and
 * this runs on a keypress.
 */
BtaWidget *bta_widget_flagged(BtaWidget *w, bool cancel);
/* Puts `child` into `parent`'s slot, however that slot packs its children
 * (GtkFixed by coordinates, GtkBox appended, GtkPaned start-then-end).
 * Returns false and throws when the slot is full or absent. */
bool       bta_container_attach(JSContext *ctx, BtaWidget *parent, BtaWidget *child);
/* Takes `child` out of whatever container holds it, dropping the parent's
 * lifetime reference too. Safe on an already-detached widget. */
bool       bta_container_detach(JSContext *ctx, BtaWidget *child);
/* Empties a container, however its slot holds its children. */
JSValue    bta_container_clear(JSContext *ctx, JSValueConst this_val);
/* The Bintana widget behind one direct GTK child of a slot, or NULL when that
 * child is not ours. A GtkListBox wraps each child in a row of its own, so the
 * widget can be one level below what the slot reports. */
BtaWidget *bta_slot_child(GtkWidget *child);
/* The direct GTK child of the slot that carries `child`: itself, or the row or
 * cell a RowList or a Flow wrapped it in. The inverse of bta_slot_child(). */
GtkWidget *bta_child_holder(GtkWidget *child);
/* What a slot reports as its first content widget: GTK's first child. Every
 * walk over a slot starts here, so a wrapper GTK puts in between has one place
 * to be looked through. */
GtkWidget *bta_slot_first_child(GtkWidget *slot);
/* One row's header, and the size group that makes rows equal -- the two
 * pieces `ListBox` and `RowList` share (bta_layout.c). `Header` is the method
 * itself: `index`, then optional text and style. */
JSValue    bta_list_header(JSContext *ctx, BtaWidget *w, GtkListBox *lb,
                           int argc, JSValueConst *argv);
/* The list's update-header function, which is the only place GTK lets a row
 * header be parented. Both list classes call this when they build. */
void       bta_list_headers_init(GtkListBox *lb);
bool       bta_list_homogeneous_get(GtkWidget *slot);
void       bta_list_homogeneous_set(GtkWidget *slot, bool on);
/* The hook a list's own insertion path calls after GTK wraps a child in a
 * row, so a homogeneous list keeps its new row in the group. */
void       bta_list_row_added(GtkWidget *slot, GtkWidget *row);
/* How many of ours a slot holds, wrappers looked through -- what an index in
 * `Reorder` is counted against. */
int        bta_container_count(GtkWidget *slot);
/* Whether this slot has an order to give: a box, a grid, a notebook, a stack, a
 * split, a flow, a list of rows or a stack of layers. A drawing surface has
 * none -- there the order is the painting order, which is `Raise`/`Lower`. */
bool       bta_container_order(GtkWidget *slot);
/* Moves `child` to that position among its siblings, however this slot keeps
 * their order. `index` counts them *without* the one being moved; in an
 * `Overlay` index 0 is the base layer, the child that fills. Returns false and
 * throws when the slot has no order or the child is not in it. */
bool       bta_container_reorder(JSContext *ctx, BtaWidget *parent,
                                 BtaWidget *child, int index);
/* An image out of bytes in memory: what `Http` answers with and `File.LoadBytes`
 * reads, decoded by GDK the way a file is. NULL with an exception pending when
 * the value is not `Bytes`, is empty, or holds no image `gdk-pixbuf` knows;
 * `who` names the caller in that complaint. The caller owns the texture. */
GdkTexture *bta_texture_from_bytes(JSContext *ctx, JSValueConst val, const char *who);
/* Whether this widget is drawn on a dark ground, derived from the ink its text
 * uses -- the one answer GTK really has (see the definition; the two settings
 * that look like this question answer wrongly). Takes a GtkWidget rather than a
 * BtaWidget because a Painter asks it about the surface it is painting. */
bool bta_widget_dark(GtkWidget *at);
/* The widget whose resolved style answers for `at`: `at` itself once it is in a
 * window, and otherwise the application's first window, which is the answer it
 * will have the moment it is added. **Every reader of a widget's ink goes
 * through this**, since the failure without it is silent and looks like
 * something else: an unrooted control reports white ink, so a drawing saved out
 * of one comes out with white text and nothing else wrong. NULL in, NULL out --
 * a console project has no window to borrow a theme from and so has no theme. */
GtkWidget *bta_style_root(GtkWidget *at);
/* Scroll a row into view inside whatever scrolled window holds it -- the
 * arithmetic `GtkListBox` has no call for. */
void bta_widget_reveal(GtkWidget *target);
/* `Width` and `Height`, stored and carried out: the accessors a class uses for
 * its own when one of them means something else there -- a `Separator`'s size
 * is the room around its rule, so it shadows both and delegates the storing
 * here. `height` picks which of the two. */
JSValue bta_widget_get_geom(JSContext *ctx, JSValueConst this_val, bool height);
JSValue bta_widget_set_geom(JSContext *ctx, JSValueConst this_val,
                            JSValueConst val, bool height);
/* Apply this widget's per-widget CSS again. What a class that *computes* part
 * of its style asks for after the number it came from changed (the Separator's
 * room; see `w->room`). */
void bta_widget_style_apply(BtaWidget *w);
/* The room a `Separator` keeps around its rule, recomputed from the size it
 * declares. Called where every geometry change lands -- `bta_widget_relayout`
 * -- and by the one setter that does not pass through there, `Orientation`.
 * Idempotent: an unchanged room costs a string compare. */
void bta_separator_room(BtaWidget *w);
/* The Widget prototype's own accessors, shared by the class table. */
const JSCFunctionListEntry *bta_widget_base_props(int *count);
/* The values `Cursor` accepts, comma separated, for Widget's `options`. Built
 * from the same table the setter checks against, so the drop-down cannot drift
 * from what is allowed. */
const char *bta_widget_cursor_options(void);
/* Whether `prop` is one of the properties holding prose for this object's class
 * or any it inherits from (see BtaClass.texts).  Answers about the prototype
 * chain, so it works on anything the loader is applying properties to. */
bool bta_widget_text_prop(JSContext *ctx, JSValueConst obj, const char *prop);
/* Same, and says *where* in the property the prose is: `field` comes back newly
 * allocated for a declaration like `"Columns.Text"`, NULL when the whole value
 * is prose. See the definition. */
bool bta_widget_text_prop_field(JSContext *ctx, JSValueConst obj,
                                const char *prop, char **field);

/* --- the RAD surface ---------------------------------------------------- */
/*
 * The container behind Arrangement = "Fixed": absolute coordinates that
 * survive a resize, because each child's HAlign/VAlign says what to do with
 * the slack. See bta_fixed.c.
 */
#define BTA_TYPE_FIXED (bta_fixed_get_type())
G_DECLARE_FINAL_TYPE(BtaFixed, bta_fixed, BTA, FIXED, GtkWidget)
GtkWidget *bta_fixed_new(void);
/*
 * The same layout, as a manager one can hand to any widget.
 *
 * What a container is and how it arranges its children are two questions, and
 * GTK4 keeps them apart: this is what lets `Arrangement` swap the arrangement
 * *in place*, leaving the widget the parent lays out -- with its CSS node, its
 * handlers and its place among its siblings -- exactly where it was.
 */
GtkLayoutManager *bta_fixed_layout_new(void);
/*
 * Which arrangement a surface is wearing at the moment.
 *
 * `BTA_IS_FIXED(w)` is the other question -- is this one of our surfaces, i.e.
 * can it be re-arranged at all -- and the two must not be confused: a `Panel`
 * arranged `Horizontal` is still a `BtaFixed`, and treating it as a coordinate
 * surface is what would take `HAlign` away from every child of a box. Anything
 * that is not one of our surfaces answers false to both.
 */
bool              bta_surface_is_fixed(GtkWidget *widget);
bool              bta_surface_is_box(GtkWidget *widget);
/* Off for a surface that is a drawing board rather than a window: children sit
 * exactly where they were drawn, whatever size the surface grew to. Harmless
 * on anything that is not one of ours. */
void       bta_fixed_set_anchored(GtkWidget *fixed, bool on);
bool       bta_fixed_get_anchored(GtkWidget *fixed);

/* --- native plugins -----------------------------------------------------
 *
 * A library named by `uses` may carry `<name>/<name>.<G_MODULE_SUFFIX>` beside
 * its `.js`, and the runtime loads it before the library's sources so the
 * native half can install a global the JavaScript half wraps.  The contract a
 * plugin is written against is `runtime/include/bta_plugin.h`, which is the
 * only header a plugin needs and the only thing this installs.
 *
 * Loaded from `install_globals`, after the runtime's own globals and before
 * `rad.js`.  `bta_plugins_load` answers false when a shared object is there and
 * cannot be used -- not a plugin file at all, another ABI, an init that failed
 * -- and the caller stops the program, because half a library is not a state to
 * run in.  `bta_plugins_cleanup` runs the plugins' own cleanup and closes them,
 * after the context is gone.
 */
bool bta_plugins_load(BtaApp *app, JSContext *ctx, JSValue global);
/* Runtime.LoadPlugin(name): open a library's deferred native half on the main
 * thread.  A missing name or a broken object throws; a loaded one is true. */
JSValue bta_plugin_load(JSContext *ctx, JSValueConst this_val, int argc,
                        JSValueConst *argv);
void bta_plugins_cleanup(BtaApp *app);
/* A `Task`'s plugins: at `Start`, on the main thread, the ones loaded at boot
 * that declared `BTA_PLUGIN_WORKER_SAFE` (the array is the caller's, the
 * records are not); then, on the task's thread, each one's `init` with the
 * task's global -- false, with the error thrown, when one refuses. */
GPtrArray *bta_plugins_for_tasks(BtaApp *app);
bool bta_plugins_task_init(JSContext *ctx, JSValue global, GPtrArray *plugins);

/* --- sockets -----------------------------------------------------------
 *
 * `Socket` and `ServerSocket`, TCP and Unix domain, asynchronously on the
 * main loop.  A worker has no loop: `bta_socket_init_worker` installs the two
 * names and refuses, the same mould as `Http`'s blocking half.
 */
void  bta_socket_init(JSContext *ctx, JSValue global);
void  bta_socket_init_worker(JSContext *ctx, JSValue global);
void  bta_socket_cleanup(void);   /* closes listeners and connections */
guint bta_socket_pending(void);   /* sockets and listeners still live */
/* A Unix socket path, for every road that takes one (bta_socket.c): the
 * bytes `sun_path` holds (0 where there are none), and what is at a path
 * before a listener binds it -- NULL when it is free now, a socket nobody
 * accepts on being unlinked, else why it is not. */
gsize       bta_unix_path_max(void);
const char *bta_unix_clear_stale(const char *path);

/* SerialPort -- termios, on the main loop.  A worker has no loop, so its name
 * refuses there. */
void  bta_serial_init(JSContext *ctx, JSValue global);
void  bta_serial_init_worker(JSContext *ctx, JSValue global);
void  bta_serial_cleanup(void);   /* closes open ports */
guint bta_serial_pending(void);   /* ports still open */

/* --- Http ------------------------------------------------------------- */
void  bta_http_init(JSContext *ctx, JSValue global);
/* A worker's `Http`: the blocking verbs only, on a session of this thread. */
void  bta_http_init_worker(JSContext *ctx, JSValue global);
void  bta_http_cleanup(void);   /* cancels requests still in flight */
guint bta_http_pending(void);   /* requests owed an answer */

/* --- media: Video and AudioPlayer --------------------------------------
 *
 * Playback over GStreamer, one playbin3 per player. The Video widget shows
 * its frames through the gtk4paintablesink in a GtkPicture; an AudioPlayer
 * is the same pipeline with the video branch switched off and no window.
 * **A runtime part** (see BtaPart): the engine is `bintana-gui-media` for the
 * graphical host and `bintana-media` for the core, both built from
 * bta_media.c with BTA_HAVE_GST. The graphical host also links the same file
 * *without* it, the half that refuses: Video, AudioPlayer and Media exist,
 * a .form naming a Video loads, and playing says what is missing -- the
 * bta_sqlite.c mold, with "not installed" beside "built without".
 *
 * `bta_media_part` is the graphical host's choice: the part when it opens,
 * else the built-in refusing half.
 */
const BtaPart *bta_media_part(void);
/* The refusing half itself, for a host that opens the part later: the core's
 * fallback when `bintana-media` is not to be had. */
const BtaPart *bta_media_builtin(void);
void  bta_printer_cleanup(void); /* cancels print dialogs still waiting */

/* --- Keyring -------------------------------------------------------------
 *
 * The system's secret store, through libsecret: `Available`, `Store`,
 * `Lookup` and `Delete`, all asynchronous and all taking a callback, because
 * the vault is a service on the session bus that may be locked. Optional at
 * build time (BTA_HAVE_LIBSECRET); without it `Available` is false and the
 * verbs refuse with a sentence naming the package. See bta_keyring.c.
 */
void  bta_keyring_init(JSContext *ctx, JSValue global);
void  bta_keyring_cleanup(void); /* cancels calls still in flight */
guint bta_keyring_pending(void); /* vault calls owed an answer (console loop) */
void  bta_network_init(JSContext *ctx, JSValue global);
void  bta_network_cleanup(void); /* cancels Reach calls, drops OnChange */
guint bta_network_pending(void); /* Reach calls owed an answer (console loop) */

/* --- Scrolling, shared by Scroller and Editor -------------------------- */
/*
 * Where a widget is scrolled to, for the two that can answer.
 *
 * A `Scroller` *is* a GtkScrolledWindow and an `Editor` *builds* one around its
 * view (`bta_text_view_setup`), so both have the same thing underneath and both
 * publish the same four names and the same `Scroll` event.  One implementation,
 * in `bta_layout.c`, because two would be two answers to one question -- and
 * because `ScrollY` has to mean the same number in both places for a caller
 * that keeps two of them in step.
 */
enum { BTA_SCROLL_X, BTA_SCROLL_Y, BTA_SCROLL_MAX_X, BTA_SCROLL_MAX_Y };
JSValue bta_scroll_get(JSContext *ctx, JSValueConst this_val, int magic);
JSValue bta_scroll_set(JSContext *ctx, JSValueConst this_val, JSValueConst val,
                       int magic);
/* Both adjustments, reporting through one `Scroll(x, y)`. */
void bta_scroll_watch(BtaWidget *w);
/* The `GtkScrolledWindow` a scrolling widget reports through: `w->gtk` itself,
 * or the one an editor keeps inside the box it wears when it has a minimap
 * beside it (`bta_editor.c`). */
GtkScrolledWindow *bta_scrolled(BtaWidget *w);
/* Opens every fold of a `SourceEditor` that hides that 1-based line, so a cursor
 * moved there is somewhere that can be seen.  Called by what moves it
 * (`GotoLine`, `Select`, the search); a no-op on an editor with no folds. */
void bta_editor_reveal(BtaWidget *w, int line);
/* What an assistive technology says about a control: `bta_a11y_refresh` puts
 * its name (the author's, or an icon-only button's short tooltip) where the
 * screen reader reads it, and `bta_a11y_walk` runs `fn` on a control's widget and
 * on the focusable ones a few levels inside it, which is where the focus -- and
 * so the reading -- actually is. */
void bta_a11y_refresh(BtaWidget *w);
/* Settles every `Label.For` of a form's tree that named a control not yet built,
 * once the loader has built them all. */
void bta_labels_resolve(JSContext *ctx, JSValueConst form_obj, BtaWidget *form);
void bta_a11y_walk(GtkWidget *wd, int depth, void (*fn)(GtkWidget *, gpointer),
                   gpointer data);

/* --- File / Dir / Exec -------------------------------------------------- */
void bta_sys_init(JSContext *ctx, JSValue global);
/* The same `Environment` without `Set` and without the `CurrentDirectory`
 * setter; the directory it answers is the one at the call.  A worker calls this
 * after `bta_sys_init`. */
void bta_sys_env_readonly(JSContext *ctx, JSValue global);
/* Where this binary is -- `/proc/self/exe` or `GetModuleFileName`, one answer
 * for the two callers that need it (`Application.Executable` and the library
 * search). Newly allocated, or NULL where the platform will not say. */
char *bta_exe_path(void);

/* --- Desktop -------------------------------------------------------------
 *
 * The session a program is running in: the XDG directories a user's own data
 * goes in, and `Desktop.Entries` -- the `.desktop` files of
 * `$XDG_DATA_HOME/applications`, read and written through `GKeyFile`, which
 * is the platform's implementation of that format.  See bta_desktop.c.
 */
void bta_desktop_init(JSContext *ctx, JSValue global);

/*
 * The debugger (`runtime/src/bta_debug.c`), which exists only under `--debug`.
 *
 * `bta_debug_want` is the flag the command line sets; `bta_debug_start` installs
 * the hook and waits for the IDE to say what it wants stopped at, before a line
 * of the project has run.  With no `--debug` all three are no-ops and QuickJS
 * never gets a handler, which is the whole of what an ordinary run pays.
 */
void bta_debug_want(void);
bool bta_debug_enabled(void);

/*
 * Strict checks (`--strict`): a control refuses a property it does not have.
 *
 * `widget.Txt = "x"` on a widget whose class has no `Txt` creates an own
 * property and does nothing, forever -- the quietest failure this language has,
 * and the one `Ide.Live` and `Ide.Check` answer statically. This is the other
 * half: a control that has been built is made **non-extensible**, so the same
 * line throws where it is written, with a traceback, in a file nobody has open
 * and through a name nothing could have read (`this[which].Txt`).
 *
 * `preventExtensions` and not `freeze`: a widget's properties are accessors on
 * its prototype, so assigning one is a setter call and creates nothing, while
 * assigning a name the class lacks is an attempt to *add* an own property --
 * which is exactly the one to refuse. Freezing would refuse both.
 *
 * It works because every project source is evaluated with `JS_EVAL_FLAG_STRICT`
 * (see `bta_runtime.c`): in sloppy mode the refusal would be silent, which is
 * the state it exists to end.
 *
 * Off unless asked for, and named for development: an application storing state
 * on a control is ordinary JavaScript and would start throwing.
 * `docs/notes/strict-checks.md` has the whole argument, including why a *form* is
 * never sealed -- it is the application's own object, and `Form_Open` assigning
 * `this.anything` is what every program here does.
 */
void bta_strict_want(void);
bool bta_strict(void);
/* Seal one object, if the mode is on. Silent and cheap when it is not. */
void bta_strict_seal(JSContext *ctx, JSValueConst obj);
/* The hook `rad.js` seals a Record with -- same mode, same silence. Not a
 * language name: it is captured by the prelude and deleted with the hatches. */
void bta_strict_init(JSContext *ctx, JSValueConst global);

/* Installs `bindControl(control, event, fn)`, the hatch `Form.Bind` captures
 * and `bta_close_hatches` deletes. */
void bta_bind_hook_install(JSContext *ctx, JSValueConst global);
void bta_debug_start(JSContext *ctx);
void bta_debug_stopping(JSContext *ctx, int code);
/* A Task worker's context gets the debugger's hook; its stops name `name`. */
void bta_debug_worker(JSContext *ctx, const char *name);
void bta_debug_worker_done(JSContext *ctx);
/* A project file just compiled: what lines it can stop on. */
void bta_debug_compiled(JSContext *ctx, const char *path, JSValueConst compiled);
/* Around every compile (`bta_compile`): the parser's function spans are
 * collected for `path`, so a breakpoint stays in the function it was asked
 * in. `retry` when a failed script compile is tried again as a module. */
void bta_debug_compile_begin(JSContext *ctx);
void bta_debug_compile_retry(JSContext *ctx);
void bta_debug_compile_end(JSContext *ctx, const char *path);
void bta_sys_cleanup(void);   /* cancels children still running */
/*
 * How much of the program is still owed an answer: children running, timers
 * armed, files watched.  A console project ends when this reaches zero -- the
 * same bargain node makes, and the only one that lets a `main` that only prints
 * return without hanging and a `main` that spawns something wait for it.
 */
guint bta_sys_pending(void);

/* --- profiling -------------------------------------------------------------
 *
 * Sysprof (`runtime/src/bta_profile.c`): the marks a capture carries -- where
 * the time went in a form being built, a script being loaded, a frame being
 * drawn, a `Task` running, an event's handler.  The marks are what a sampled
 * profile cannot see: QuickJS interprets, so a native stack says
 * `JS_CallInternal` and never which function a `.js` file declared.
 *
 * `--profile <file>` writes a Sysprof capture of those marks with no Sysprof
 * installed, to be opened later; running under `sysprof-cli` or the Sysprof
 * application instead connects the collector, and GTK's own frame marks join
 * the same capture.  **Both are inert when nobody is listening**: `begin`
 * answers 0, and every call site's mark is a branch that does nothing, so an
 * ordinary run pays a load per instrumented point and no allocation.
 *
 * `bta_profile_init` is the `Profile` object an application uses for its own
 * code (`Begin`/`End`/`Mark`/`Active`), installed by `install_globals` and by
 * a worker's own boot.
 */
bool bta_profile_start(const char *file);   /* false + a sentence when the build lacks it */
void bta_profile_finish(void);              /* flush the capture; called by main too */
bool bta_profile_active(void);
/* A span's start: 0 when nobody is listening, which is what every call site
 * guards on and why nothing is timed when the profiler is off. */
int64_t bta_profile_begin(void);
void    bta_profile_end(int64_t begin, const char *group, const char *name,
                        const char *message);
/* The same, with the end read by the caller: for a mark whose name has to be
 * built after the work, so the profiler's own string work is not charged to
 * the handler being measured. */
void    bta_profile_end_at(int64_t begin, int64_t end, const char *group,
                           const char *name, const char *message);
/* Ends the "Startup" span opened by `bta_profile_start`: the window is up, or
 * a console `main` has returned. */
void bta_profile_startup_done(const char *project);
void bta_profile_init(JSContext *ctx, JSValue global);

/* --- Task ----------------------------------------------------------------
 *
 * A class that runs in a thread of its own: `class Sizer extends Task` with a
 * `Run(msg)` method, `new Sizer()` as the handle, `Start(data)` as the trigger
 * and `Done`/`Error`/`Progress` as the answers. One shot -- a Task runs once.
 * See runtime/src/bta_task.c, which is the whole of it.
 */
void bta_task_init(JSContext *ctx, JSValue global);
/* Cancellable: a refcounted GIO signal a program can share between tasks. */
void bta_cancellable_init(JSContext *ctx, JSValue global);
/* A JS wrapper around `cancel` (NULL makes a fresh signal). */
JSValue bta_cancellable_new(JSContext *ctx, GCancellable *cancel);
/* The GIO signal behind a JS value, or NULL when it is not a Cancellable.
 * Borrowed. */
GCancellable *bta_cancellable_get(JSContext *ctx, JSValueConst v);
/* Chain two GIO signals: `to` is cancelled when `from` is.  Answer the handler
 * id for `g_cancellable_disconnect`, or 0. */
gulong bta_cancellable_link(GCancellable *from, GCancellable *to);
/* A trailing Cancellable argument past the first `fixed`: its signal
 * (borrowed) in `*out`, with `*argc` dropped by one, or NULL when there is
 * none.  False, with a TypeError naming `who`, for a token anywhere else. */
bool bta_cancellable_arg(JSContext *ctx, int *argc, JSValueConst *argv,
                         int fixed, const char *who, GCancellable **out);
/* False, with a TypeError naming the argument, when `opts` carries a
 * `Cancellable` -- the spelling that moved to the last argument. */
bool bta_cancellable_not_option(JSContext *ctx, JSValueConst opts,
                                const char *who);
/* The worker's *end now* signal -- raised by a task's `Timeout`, `KillAfter`
 * and teardown -- or NULL on the main thread.  Borrowed. */
GCancellable *bta_task_hard_cancellable(JSContext *ctx);
/* What a blocking call hands GIO: `given` joined with the worker's end-now
 * signal (see bta_cancellable.c).  End the scope on every path. */
typedef struct {
    GCancellable *use, *given, *hard;
    gulong        link_g, link_h;
} BtaCancelScope;
GCancellable *bta_cancel_scope(JSContext *ctx, GCancellable *given,
                               BtaCancelScope *s);
void          bta_cancel_scope_end(BtaCancelScope *s);
/* A verb whose last argument may be a Cancellable, written as `fn##_in(ctx,
 * this_val, argc, argv, cancel)`: this defines `fn`, which takes the token,
 * joins it with the worker's end-now signal, calls the body and ends the
 * scope -- so no return path of the body can forget to. */
#define BTA_CANCEL_SCOPED(fn, who)                                              \
    static JSValue fn(JSContext *ctx, JSValueConst this_val, int argc,        \
                      JSValueConst *argv)                                     \
    {                                                                         \
        BtaCancelScope sc_;                                                   \
        GCancellable  *given_;                                                \
        if (!bta_cancellable_arg(ctx, &argc, argv, 1, who, &given_))          \
            return JS_EXCEPTION;                                              \
        JSValue r_ = fn##_in(ctx, this_val, argc, argv,                       \
                             bta_cancel_scope(ctx, given_, &sc_));            \
        bta_cancel_scope_end(&sc_);                                           \
        return r_;                                                            \
    }
/* True when this context runs inside a worker thread. Widgets (and anything
 * else that touches GTK) ask this before constructing, because GTK off the
 * main thread is a crash and not an error. */
bool bta_task_is_worker(JSContext *ctx);
/* A Task still owed an answer, for the console loop's pending sum. */
guint bta_task_pending(void);
void bta_task_cleanup(void);   /* stops and joins workers still running */
guint bta_task_adrift(void);   /* how many `bta_task_cleanup` could not join */

/* --- Lock ----------------------------------------------------------------
 *
 * `Lock.Hold(name, fn)`: run `fn` with a named lock held, so two threads take
 * turns over a sequence. Named rather than held because a `Task` runs in a
 * runtime of its own and no object crosses a message; the table is
 * process-global, which is the scope the two share. See runtime/src/bta_lock.c.
 */
void bta_lock_init(JSContext *ctx, JSValue global);

/* --- Random ---------------------------------------------------------------
 *
 * `Random.Bytes`, `Int` and `Uuid`, from the operating system's source and never
 * a weaker one. Pure and callback-free, so a worker installs it too. See
 * runtime/src/bta_random.c.
 */
void bta_random_init(JSContext *ctx, JSValue global);

/* --- Gzip -----------------------------------------------------------------
 *
 * `Gzip.Compress`/`Decompress` over values and `CompressFile`/`DecompressFile`
 * over files, on GIO's zlib converters. Concatenated members are read to the
 * end, a truncated stream throws, and the output has a ceiling. Pure and
 * callback-free, so a worker installs it too. See runtime/src/bta_gzip.c.
 */
void bta_gzip_init(JSContext *ctx, JSValue global);

/* --- Zlib -----------------------------------------------------------------
 *
 * `Zlib.Compress`/`Decompress` over values: zlib framing (RFC 1950), or raw
 * DEFLATE (RFC 1951) with `{ Raw: true }`. One stream, read whole; bytes after
 * it, a truncated stream and anything that is not the format asked for throw.
 * Raw carries no checksum. Pure and callback-free, so a worker installs it too.
 * See runtime/src/bta_zlib.c.
 */
void bta_zlib_init(JSContext *ctx, JSValue global);

/* Console (bta_console.c): the terminal the program was started from. The
 * two hooks go around every line written to stdout or stderr -- `Logger`'s too -- so a status line is taken off and drawn again under it. */
void bta_console_init(JSContext *ctx, JSValue global);
/* The globals a console program is written with, installed by the graphical
 * host, the core and a Task worker from one list (bta_console_install.c):
 * MAIN is `bintana-gui`/`bintana`, WORKER is a `Task`'s thread. What differs
 * by mode is chosen here; each host adds its own above this. */
typedef enum { BTA_CONSOLE_MAIN, BTA_CONSOLE_WORKER } BtaConsoleMode;
void bta_console_install(JSContext *ctx, JSValueConst global,
                         BtaConsoleMode mode, const char *project,
                         GPtrArray *libs, const char *language);
/* One global a host cannot install, with every member the signatures know:
 * each call (or property read/write) throws `what it needs` (bta_stubs.c). */
void bta_stub_global(JSContext *ctx, JSValueConst global, const char *owner,
                     const char *why);
/* Logger.Handler is held from C; let go before the context is. */
void bta_logger_cleanup(void);
/* A `Task`'s thread: WriteLine, Write, Error, Style and the facts. */
void bta_console_init_worker(JSContext *ctx, JSValue global);
void bta_console_cleanup(void);
void bta_console_before(void);
void bta_console_after(bool whole_line);

/*
 * Cipher: AES-256-GCM behind `Encrypt`/`Decrypt`, with the key hashed to the 32
 * bytes the cipher takes. Optional at build time (BTA_HAVE_GNUTLS), the sqlite
 * mould: without it `Available` is false and the verbs refuse.
 */
void bta_cipher_init(JSContext *ctx, JSValue global);

/* --- Notification ---------------------------------------------------------
 *
 * `Notification.Send` and `Withdraw`, through the `GApplication` so that a
 * packaged program reaches the desktop by its portal. Main thread only, and a
 * project with a `main` has no application to send from. See
 * runtime/src/bta_notification.c.
 */
void bta_notification_init(JSContext *ctx, JSValue global);
void bta_notification_cleanup(void);   /* forget the click action */
/* The click a backend delivered, on the main loop: calls
 * `Notification.OnActivate(id, action)`. */
void bta_notification_activate(const char *id, const char *action);

/* Tray -- one status icon, one native backend per platform. */
void  bta_tray_init(JSContext *ctx, JSValue global);
void  bta_tray_init_worker(JSContext *ctx, JSValue global);
void  bta_tray_cleanup(void);

/* --- Zip ------------------------------------------------------------------
 *
 * `Zip.Open` and the `ZipArchive` it answers: a reader of the central directory,
 * with every entry's CRC checked, a ceiling on what it inflates to, and names
 * refused before they become paths. Pure and callback-free, so a worker installs
 * it too. See runtime/src/bta_zip.c.
 */
void bta_zip_init(JSContext *ctx, JSValue global);

/* --- Probe ----------------------------------------------------------------
 *
 * `Probe.Image(path)` -- what a file *is*, read from its header and with
 * nothing built: a picture's pixels, which no widget can answer on a console
 * project and none can answer before a layout has been drawn. The namespace is
 * the point -- a verb per *kind* of thing, named the way `ffprobe` and
 * `identify` name the operation. Pure and callback-free, so a worker installs it
 * too. See runtime/src/bta_probe.c.
 */
void bta_probe_init(JSContext *ctx, JSValue global);
/* The cairo context of a Painter that is drawing a frame now, or NULL with an
 * exception pending: what a page of another kind of document is drawn onto. */
cairo_t *bta_painter_cairo(JSContext *ctx, JSValueConst painter);

/*
 * `Popover.Show(content, anchor, [options])` -- a control floating over another,
 * opened by a verb and **in no form's tree**. It replaced a container class of
 * the same name, whose every difficulty came from living in the tree. A job per
 * open control holds it and its `Closed` function until the popover is down;
 * `bta_popover_cleanup` lets go of what is still open at teardown, before the
 * context goes. See runtime/src/bta_popover.c.
 */
void bta_popover_init(JSContext *ctx, JSValue global);
void bta_popover_cleanup(void);
bool bta_popover_take(BtaWidget *cw);
/* A window lost or regained the user's attention: the popovers that would
 * otherwise outlive it on screen are put away, and the program's own come back
 * (see bta_popover.c). Called from the form's `notify::is-active`. */
void bta_popover_window_active(GtkWidget *window, bool active);
/* The completion popup of the SourceEditor that has the window's focus, put
 * away: GtkSourceView's own `hide`, not its popover's (bta_editor.c). */
void bta_editor_hide_completion(GtkWidget *window);

/* --- commands: actions and menus ---------------------------------------- */

/*
 * The form's action group, made on the first call and inserted on its widget.
 * Menus, actions and bound controls share one: an accelerator, a menu item and a
 * button naming the same command have to resolve it in the same place.
 */
GSimpleActionGroup *bta_form_actions(BtaWidget *form);

/*
 * Builds the form's commands from a .form "actions" array, exposing each on the
 * form by name. Called **before** the menus and the children, both of which may
 * name one.
 */
/* One accelerator or a list of them, read and parsed: the texts into `want`
 * (which frees them) and each keyval and its modifiers into `keys`. False with
 * a sentence that begins with `who` when one is not an accelerator. */
bool bta_accels_read(JSContext *ctx, JSValueConst val, const char *who,
                     GPtrArray *want, GPtrArray *keys);
int bta_actions_build(JSContext *ctx, JSValueConst form_obj, BtaWidget *w,
                      JSValueConst actions);

/* Whether that name is a command of this form, so a control can refuse to bind
 * to one that is not there rather than doing nothing when it is pressed. */
bool bta_action_exists(BtaWidget *form, const char *name);

/*
 * Whether `s` is an ASCII identifier: `A-Z`, `a-z`, `_` or `$`, then those and
 * digits. This is the spelling of a control or a class name, which is narrower
 * than the JavaScript identifiers underneath. **A menu item or a command is
 * not this**: it becomes `form.<name>` in a detailed action, and GLib's
 * `g_action_name_is_valid` allows only alphanumerics, `-` and `.` -- so `_` is
 * refused there and `.` is accepted. See `action_name_ok` in `bta_menu.c`.
 */
bool bta_is_identifier(const char *s);

/* How GTK spells the group a form's commands live in: `form.ActDelete`. */
#define BTA_ACTION_GROUP "form"

/*
 * Puts the action's label and icon on a control that has just bound to it --
 * and only where the control declared neither, so a toolbar button stays
 * icon-only while the menu shows the label.
 */
void bta_action_dress(JSContext *ctx, BtaWidget *form, const char *name,
                      JSValueConst control);

/*
 * A note that `key` was *declared* as one value and *applied* as another, which
 * is what the serialiser writes back while the applied one is still there. The
 * loader's own use is a substituted `Width`; a control dressed by a command uses
 * it to serialise as having declared nothing.
 */
void bta_note_declared(JSContext *ctx, JSValueConst target, const char *key,
                       JSValueConst declared, JSValueConst applied);

/* --- menus -------------------------------------------------------------- */
void bta_menu_init(JSContext *ctx);
/*
 * The class of a `MenuItem` or an `Action`, as the class-level verbs see it:
 * a synthetic constructor with that prototype and with the static `Events`
 * (and empty `TextProperties`) a project class carries. `JS_UNDEFINED` for
 * any other name. Only those two classes have no global constructor -- a
 * `.form`'s loader makes their instances -- so without this `Widget.Member`,
 * `PropertyNames`, `Methods` and `EventNames` could not answer for them with
 * no window, which is what `bintana check` needs.
 */
JSValue bta_menu_class_value(JSContext *ctx, const char *type);
/* Builds the form's menu bar from a .form "menus" array, exposing each item on
 * the form by name and registering its accelerator. */
int  bta_menus_build(JSContext *ctx, JSValueConst form_obj, BtaWidget *w,
                     JSValueConst menus);
/* The same spec, as a context menu on one widget: the items are exposed on the
 * form by name and dispatch as Name_Click like any other. Replaces whatever
 * menu the widget had; a NULL or empty spec leaves it with none. */
int  bta_menu_popup_build(JSContext *ctx, JSValueConst form_obj, BtaWidget *w,
                          JSValueConst menus);
/*
 * The same spec again, for a table's column heading.  Built with `column` so
 * every item's Click handler is told which heading it was opened over -- the
 * trailing argument, after whatever the item's kind already carries.
 *
 * The model is the caller's: a table sets it on the column, which is what GTK
 * shows.  The action group is inserted on the widget's `inner` and left there,
 * because the popover GTK builds is parented to the column's title and has to
 * reach it.  NULL with a pending exception when the spec is refused, which the
 * caller reports with bta_dump_error; `column` of -1 is a spec being checked,
 * not one being opened.
 */
GMenu *bta_menu_header_build(JSContext *ctx, JSValueConst form_obj,
                             BtaWidget *w, JSValueConst menus, int column);
/* Pops the widget's context menu up at a point in its own coordinates. */
void bta_menu_popup_show(BtaWidget *w, double x, double y);
/* Drops it: called from the widget finaliser, which owns the popover. */
void bta_menu_popup_free(BtaWidget *w);

/*
 * Reaching the row a node shows as, for the two widgets that nest
 * (`runtime/src/bta_treerows.c`).
 *
 * `TreeView` and `TableView` in tree mode are the same three pieces -- a store
 * of roots, a `GtkTreeListModel` over it, and nodes that know their parent --
 * and they had one copy each of the same walk. What differs between them is
 * only the node type, so that is all a caller declares: three one-line
 * accessors, and the walk is shared.
 *
 * `children` is the node's own child store and `roots` the top-level one, which
 * is what a node with no parent lives in.
 */
typedef struct {
    gpointer    (*parent)(gpointer node);     /* NULL for a root */
    GListModel *(*children)(gpointer node);
    GListModel *(*roots)(BtaWidget *w);
} BtaTreeShape;

/* The row, or NULL when an ancestor is collapsed and it is therefore not in the
 * flattened list at all. The caller owns what comes back. */
GtkTreeListRow *bta_tree_row_of(BtaWidget *w, GtkTreeListModel *tree,
                                gpointer node, const BtaTreeShape *shape);
/* Open or close one node, if it has a row to open. */
void bta_tree_set_expanded(BtaWidget *w, GtkTreeListModel *tree, gpointer node,
                           bool open, const BtaTreeShape *shape);
/* Open everything between the root and this node -- and the node itself when
 * asked, which is what makes a node added later show its own children. */
void bta_tree_reveal(BtaWidget *w, GtkTreeListModel *tree, gpointer node,
                     bool with_node, const BtaTreeShape *shape);

/* Whether the icon search path (the desktop's, plus <project>/icons) has an
 * icon by that name. `widget` may be NULL for the default display. */
bool bta_icon_available(GtkWidget *widget, const char *name);
/* Show a named icon on a GtkImage by whichever route is safe: GTK rasterises an
 * SVG icon on a thread pool, and two icons whose SVG carries text race there, so
 * those are resolved here and handed over as a paintable instead.  Every icon
 * the runtime draws goes through this. */
void bta_image_set_icon(GtkWidget *image, const char *name);
/* The same answer for a widget that takes a paintable rather than a GtkImage:
 * NULL means "use the icon name, it is fine". Transfer full. */
GtkIconPaintable *bta_icon_paintable(GtkWidget *widget, const char *name, int size);

/* Re-places a Grid's children: they flow in order, wrapping at `Columns`, so
 * anything that changes the order or the spans has to say so. Harmless on a slot
 * that is not one. */
void bta_grid_reflow(GtkWidget *slot);

/* --- Locale -------------------------------------------------------------
 *
 * Translation, from the project's own po/<lang>.po.  The .po and not the .mo:
 * a project directory holds sources, nothing in it is generated or compiled,
 * and .po is the interchange format every translation tool already speaks.
 */
/* `libs` are the library directories from project.btp's `uses`: their `po/`
 * is read before the project's, so the project's wording wins. */
void bta_locale_init(JSContext *ctx, JSValue global, const char *project_dir,
                    GPtrArray *libs);

/* The same, with the language named instead of auto-detected.  `NULL` asks for
 * the desktop's language, as `bta_locale_init` does; `""` means no catalogue;
 * a name loads that `po`.  Every thread has its own catalogue, so a `Task`
 * calls this on its worker with the language the application had at `Start`. */
void bta_locale_init_for(JSContext *ctx, JSValue global, const char *project_dir,
                         GPtrArray *libs, const char *language);

/* The catalogue in use on this thread, `""` when none.  Borrowed. */
const char *bta_locale_language(void);

/* Decimal: exact base-10 arithmetic with the ordinary operators, which needs
 * the JS_SetArithHandler patch in vendor/quickjs. */
void bta_decimal_init(JSContext *ctx, JSValue global);

/* bta_bigfloat.c: `BigFloat`, binary floating point at the bits asked for and
 * correctly rounded in the mode asked for, over libbf (vendor/libbf). */
void bta_bigfloat_init(JSContext *ctx, JSValue global);

/*
 * `Connection` -- the base class every driver's connections inherit from, whose
 * prototype rad.js hangs `Table` on -- and `Database`, the object a driver adds
 * its opener to.  Everything a driver shares, which is an interface and not an
 * implementation.  Registered before any driver.
 */
void bta_database_init(JSContext *ctx, JSValue global);

/* The base prototype, for a driver to build its own on with JS_NewObjectProto.
 * A fresh reference: the caller frees it. */
JSValue bta_connection_proto(JSContext *ctx);

/* One driver's opener onto `Database` -- `bta_database_driver(ctx, "Sqlite",
 * open, 1)` makes `Database.Sqlite(path)`. */
void bta_database_driver(JSContext *ctx, const char *name,
                         JSCFunction *open, int nargs);

/*
 * The sqlite driver.  Optional at build time (BTA_HAVE_SQLITE); without it
 * `Database.Sqlite` says which package is missing.  The mapping from a row to a
 * `Record` is in rad.js -- see the head of bta_sqlite.c for why it cannot be
 * anywhere else.
 */
void bta_sqlite_init(JSContext *ctx, JSValue global);

/*
 * The ODBC driver: `Database.Odbc`, through unixODBC on Linux and macOS and
 * odbc32 on Windows.  Optional at build time (BTA_HAVE_ODBC); without it
 * `Database.Odbc` says which package is missing.  See docs/plans/odbc-plan.md.
 */
void bta_odbc_init(JSContext *ctx, JSValue global);

/*
 * Xml: XML as a **document** -- parse, walk, edit, write -- at JSON's level.
 * Optional at build time (BTA_HAVE_LIBXML), the sqlite mould: without it `Xml`
 * exists, `Available` is false and every verb refuses with a sentence.  A
 * record's mapping onto an element -- `static Xml`, `LoadXml`/`ToXml`/
 * `SaveXml` -- is in rad.js, beside `Table`; docs/plans/xml-plan.md is the
 * design.
 */
void bta_xml_init(JSContext *ctx, JSValue global);

/*
 * Bytes: the value a file is when it is not text. One class, immutable, with the
 * operations an application actually performs on a file it read.
 */
void bta_bytes_init(JSContext *ctx, JSValue global);
/* A new Bytes over a **copy** of this memory -- the callers all hand over
 * something whose lifetime is not ours (a GLib buffer, a sqlite BLOB). */
JSValue bta_bytes_new(JSContext *ctx, const void *data, size_t len);
/* The bytes this value holds, or NULL when it is not a Bytes. Never NULL for
 * one that is: an empty Bytes points at nothing rather than being nothing. */
const uint8_t *bta_bytes_get(JSValueConst v, size_t *len);

/*
 * Bitmap: a picture as a value, with scale, crop, rotate and flip.  A
 * GdkPixbuf underneath, so it works in a Task as well as on a form; the class
 * is the value, `Picture` the control that shows it and `Image` the control
 * that is not it.
 */
void bta_bitmap_init(JSContext *ctx, JSValue global);
/* Takes ownership of `pixbuf`. */
JSValue bta_bitmap_new(JSContext *ctx, GdkPixbuf *pixbuf);
/* The pixels, borrowed; NULL when the value is not a Bitmap. */
GdkPixbuf *bta_bitmap_pixbuf(JSValueConst v);

/* Day: a calendar date as "YYYY-MM-DD" text -- the value DatePicker and
 * Field.Date already hold -- with the arithmetic JavaScript's instant cannot do
 * correctly. */
void bta_day_init(JSContext *ctx, JSValue global);

/* Zone: the IANA time zones -- where the database is, which zone this machine
 * is in; the reader and the rest of the global are rad.js's. bta_day_init
 * installs it, so every host that has Day and Time has Zone. */
void bta_zone_init(JSContext *ctx, JSValue global);

/*
 * A Decimal's digits, for Locale to format without a double in the way: `units`
 * in the smallest place and `scale` places, e.g. 1999 and 2 for 19.99.  `want`
 * asks for a particular number of places, or -1 for the value's own.
 *
 * Three answers and not two, because "not a decimal" and "a decimal that would
 * not fit" are different things and only the second leaves an exception behind:
 *   1  written
 *   0  not a Decimal -- nothing written, nothing thrown
 *  -1  a Decimal, but it could not be scaled; an exception is pending
 */
int bta_decimal_parts(JSContext *ctx, JSValueConst v, int want,
                      int64_t *units, int *scale);

/*
 * A decimal held as **text**, for whoever has to order, compare or total one
 * where there is no JS context to complain to -- which is a sqlite callback in
 * the middle of a statement.  `false` when the text is not a decimal; nothing is
 * ever thrown.
 *
 * Two integers rather than a value, because a decimal *written down* is always
 * exactly `units` at `scale` places: `10/3` has no text.
 */
bool bta_decimal_from_text(const char *text, int64_t *units, int *scale);

/* And the other way into the language: a Decimal value from whole units at a
 * scale.  An exception is pending on failure. */
JSValue bta_decimal_new(JSContext *ctx, int64_t units, int scale);

/* And back -- `199` at 2 places is `"1.99"`.  A fresh string, g_free'd by the
 * caller. */
char *bta_decimal_to_text(int64_t units, int scale);

/*
 * How a number is written: what `Locale.Number`/`Locale.Currency` take as their
 * options object, and what a `DecimalBox` reads off its properties.  One struct
 * because the control, a label and a report must spell the same amount the same
 * way -- and `bta_locale_format_number` below is the one place that knows how.
 */
typedef struct {
    int         places;        /* -1: the value's own, or the currency's */
    bool        group;         /* thousands separators */
    const char *prefix;        /* outside the number: "aprox. " */
    const char *suffix;        /* and outside it: " kg", " h" */
    bool        currency;      /* the locale's symbol and its side */
    const char *symbol;        /* an override, or NULL for the locale's */
    bool        symbol_before; /* an override's side, and its gap */
    bool        symbol_space;
} BtaNumberFmt;

/* `places` -1 and grouping on, which is what `Locale.Number(v)` means. */
void bta_number_fmt_default(BtaNumberFmt *f);

/* Render `v` -- a Decimal, a number or numeric text -- with `f`.  NULL with an
 * exception pending when `v` is not a number. */
char *bta_locale_format_number(JSContext *ctx, JSValueConst v,
                               const BtaNumberFmt *f);

/* The way back: text into whole units at a scale, honouring the affixes and the
 * locale's grouping and decimal point.  `false` when it is not a number, and
 * **nothing is thrown** -- a field being typed into is not an error. */
bool bta_locale_parse_number(const char *text, const BtaNumberFmt *f,
                             int64_t *units, int *scale);

void bta_locale_cleanup(void);

/* -1, 0 or 1: the desktop's order, for `Locale.Compare` and `COLLATE LOCALE`. */
int bta_locale_collate(const char *a, const char *b);
/*
 * The catalogue's version of `msgid`, or NULL when there is no catalogue or no
 * entry for it.  `ctxt` disambiguates a word that is not translated the same
 * way twice (gettext's msgctxt); NULL for none.
 *
 * The caller does not own the result: it lives in **this thread's** catalogue
 * until that thread reloads it.  Copy it before running any JavaScript that
 * could assign `Locale.Current`.
 */
const char *bta_locale_lookup(const char *ctxt, const char *msgid);
/* `{0}`, `{1}`... replaced by argv[0..].  Positional and not `%s`, because a
 * translator has to be able to reorder them.  Always a fresh string. */
char *bta_locale_format(JSContext *ctx, const char *text,
                        int argc, JSValueConst *argv);

/* --- .form loader ------------------------------------------------------- */
/* Reads <project>/<class_name>.form and populates `form_obj` with the widget
 * tree, wiring each control to its Name_Event handlers. */
int bta_form_build(JSContext *ctx, JSValueConst form_obj, JSValueConst ctor,
                   const char *class_name);

/* Installs `recordFile(name)`, the hook `Record.File` is written on: where a
 * class's `.record` file is, or "" when it is built in code.  Its own index per
 * context, because a Task worker asks the same question from its own thread. */
void bta_record_init(JSContext *ctx, JSValueConst global, const char *dir,
                     GPtrArray *libs);

/* Reads every `.form` under the project and its libraries and installs the
 * parser's form scope: the names a class's `.form` declares, so its instance
 * methods can write `Btn1.Text` instead of `this.Btn1.Text`.  Called once, after
 * the prelude and before the first source is compiled; a `.form` that is broken
 * or has no class is skipped here and reported by the loader when it is used.
 * `bta_form_scope_clear` takes the handler out before the context goes. */
void bta_form_scope_install(JSContext *ctx, const char *dir, GPtrArray *libs,
                            GPtrArray *sources);
void bta_form_scope_clear(JSContext *ctx);
/* A one-class scope for one compile: `Source.FormUses` compiles a form's
 * text under its own names without making them the process's.  Push and pop are
 * nestable and restore the project's scope when the last one goes. */
void bta_form_scope_push(JSContext *ctx, const char *class_name,
                         const char *const *names, int count);
void bta_form_scope_pop(JSContext *ctx);
/* `Source.FormUses(text, class, names)`: every bare form name the
 * compiler resolves in `text`, as `{ Name, Line, Column }`, in source order. */
JSValue bta_application_form_uses(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv);
/* Why `name` cannot be a control -- a class or other top-level name of the
 * program, or a name of the runtime -- or NULL.  The `.form` loader refuses
 * the control with that sentence before building anything. */
const char *bta_form_scope_reserved(JSContext *ctx, const char *name);

/* Installs `classOfName(name)`, the value a bare name resolves to; rad.js
 * captures it for the `.record` loader and the hatches take it away. */
void bta_class_of_name_init(JSContext *ctx, JSValueConst global);

/*
 * Platform log backends.  The runtime logs to stdout and stderr on its own;
 * these are what a system that has something better offers instead, and a build
 * without one answers false and is none the worse for it.  Levels are the
 * runtime's own order: 0 Debug, 1 Info, 2 Warning, 3 Error.
 *
 * One name and one pair of questions, answered by one file per system:
 * `bta_journal.c` is systemd's journal, `bta_eventlog.c` is the Windows Event
 * Log.  `why` is a sentence for the refusal when `available` is false.
 */
const char *bta_platform_log_name(void);
bool        bta_platform_log_available(void);
const char *bta_platform_log_why(void);
bool        bta_platform_log_send(int level, const char *text);

/*
 * `Privilege`, the launcher for a helper project run elevated.  The runtime
 * never handles the password and never elevates itself: `Run` starts a
 * `main` project through pkexec on Linux or through the `--elevate` launcher
 * on Windows, and the OS shows its own consent dialog.
 */
void bta_privilege_init(JSContext *ctx, JSValueConst global, bool worker);
bool bta_privilege_elevated(void);
bool bta_privilege_can_elevate(void);
#ifdef G_OS_WIN32
/* The internal `--elevate` mode: ShellExecuteEx("runas") on the helper, with
 * its output in a temporary file that this process forwards. */
int bta_privilege_elevate(int argc, char **argv);
#endif

#ifdef G_OS_WIN32
/* Writes the `Bintana` event source into HKLM, with this executable as its
 * message file: what `bintana --register-event-source` runs.  Needs an
 * administrator; false with `bta_platform_log_why()` set otherwise. */
bool bta_eventlog_register(void);
#endif

#endif /* BTA_H */
