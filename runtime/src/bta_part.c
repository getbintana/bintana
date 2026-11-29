/*
 * Runtime parts: the halves of the runtime that live in a file of their own.
 *
 * `bintana-drawing` carries cairo, Pango and GdkPixbuf for the core;
 * `bintana-media` and `bintana-gui-media` carry GStreamer for the core and for
 * the graphical host. A program that never touches a part never maps what it
 * links, and an installation that leaves the file out -- an application's
 * setup that plays no video -- is that much smaller. The contract is the
 * `BtaPart` table in bta.h; this file finds, opens and checks a part, and
 * keeps the list of the parts this process uses.
 *
 * **A part is named after the host it plugs into**, because it resolves the
 * runtime's symbols from that executable: on Windows the import names the
 * `.exe` itself, and on Linux the core does not have the widget symbols a
 * graphical part would ask for. The core is `bintana-<part>`, the graphical
 * host `bintana-gui-<part>` (BTA_PART_HOST).
 *
 * It is found in two places and no others: beside the binary (the build tree,
 * and Windows, where a DLL goes beside the executable), and where this build
 * installs it -- `BTA_BIN_TO_MODULES`, the hop from bindir to the configured
 * libdir, which CMake works out.
 *
 * **Opened once per process, under a lock, and never closed**: the classes a
 * part registers live as long as the process. A part that is missing, will not
 * load, or speaks another ABI, version or host is remembered with the
 * sentence that says so, and every later ask answers it.
 */
#include "bta.h"

#include <gmodule.h>
#include <string.h>

#ifndef BTA_PART_HOST
#error "BTA_PART_HOST names the executable this file is linked into: \"core\" or \"gui\""
#endif

typedef struct {
    const BtaPart *part;    /* NULL when not to be had */
    char          *path;    /* the file found, even one refused; NULL when none */
    char          *error;   /* why not, when not */
} PartSlot;

static GMutex      part_lock;
static GHashTable *part_slots;   /* name -> PartSlot*, for the process's life */

/* The file a part has for this host: `bintana-media.so` for the core,
 * `bintana-gui-media.dll` for the graphical host on Windows. */
static char *part_file(const char *name)
{
    return g_strdup_printf("%s%s.%s",
                           strcmp(BTA_PART_HOST, "gui") ? "bintana-" : "bintana-gui-",
                           name, G_MODULE_SUFFIX);
}

static GPtrArray *part_places(const char *file)
{
    GPtrArray *tried = g_ptr_array_new_with_free_func(g_free);
    char      *exe   = bta_exe_path();

    if (exe) {
        char *bin = g_path_get_dirname(exe);

        g_ptr_array_add(tried, g_build_filename(bin, file, NULL));
#ifdef BTA_BIN_TO_MODULES
        char *dir = g_build_filename(bin, BTA_BIN_TO_MODULES, NULL);

        g_ptr_array_add(tried, g_canonicalize_filename(file, dir));
        g_free(dir);
#endif
        g_free(bin);
        g_free(exe);
    }
    return tried;
}

/* Find, open and check; the slot says what happened. Called with the lock. */
static void part_load(const char *name, PartSlot *slot)
{
    char      *file  = part_file(name);
    GPtrArray *tried = part_places(file);
    char      *path  = NULL;

    for (guint i = 0; i < tried->len && !path; i++)
        if (g_file_test(tried->pdata[i], G_FILE_TEST_IS_REGULAR))
            path = g_strdup(tried->pdata[i]);

    if (!path) {
        GString *s = g_string_new(NULL);

        g_string_printf(s, "%s is not installed: %s is in none of:", name, file);
        for (guint i = 0; i < tried->len; i++)
            g_string_append_printf(s, "\n  %s", (char *)tried->pdata[i]);
        slot->error = g_string_free(s, FALSE);
        g_ptr_array_unref(tried);
        g_free(file);
        return;
    }
    g_ptr_array_unref(tried);
    g_free(file);

    GModule       *m     = g_module_open(path, G_MODULE_BIND_LOCAL);
    gpointer       sym   = NULL;
    const BtaPart *part  = NULL;

    if (!m) {
        slot->error = g_strdup_printf("the %s part %s did not load: %s", name,
                                      path, g_module_error() ?: "unknown");
    } else if (!g_module_symbol(m, "bta_part_entry", &sym) || !sym ||
               !(part = ((BtaPartEntry)sym)())) {
        slot->error = g_strdup_printf("%s is not a Bintana runtime part", path);
    } else if (part->abi != BTA_PART_ABI) {
        slot->error = g_strdup_printf("%s speaks part ABI %d, this runtime %d -- "
                                      "install the two from the same build",
                                      path, part->abi, BTA_PART_ABI);
    } else if (!part->name || strcmp(part->name, name) ||
               !part->host || strcmp(part->host, BTA_PART_HOST)) {
        slot->error = g_strdup_printf("%s is the %s part for the %s host, not "
                                      "%s for the %s host", path,
                                      part->name ? part->name : "(unnamed)",
                                      part->host ? part->host : "(unnamed)",
                                      name, BTA_PART_HOST);
    } else if (!part->version || strcmp(part->version, BTA_VERSION_STRING)) {
        slot->error = g_strdup_printf("%s is from Bintana %s, this runtime is %s "
                                      "-- install the two from the same build",
                                      path, part->version ? part->version : "(none)",
                                      BTA_VERSION_STRING);
    } else {
        slot->part = part;
    }
    if (!slot->part && m)
        g_module_close(m);
    slot->path = path;
}

static PartSlot *part_slot(const char *name)
{
    PartSlot *slot;

    if (!part_slots)
        part_slots = g_hash_table_new(g_str_hash, g_str_equal);
    slot = g_hash_table_lookup(part_slots, name);
    if (!slot) {
        slot = g_new0(PartSlot, 1);
        part_load(name, slot);
        g_hash_table_insert(part_slots, g_strdup(name), slot);
    }
    return slot;
}

const BtaPart *bta_part_open(const char *name)
{
    g_mutex_lock(&part_lock);
    const BtaPart *part = part_slot(name)->part;
    g_mutex_unlock(&part_lock);
    return part;
}

/* The sentence is the slot's and lives as long as the process, so it is safe
 * to hand out after the lock is let go: nothing writes a slot twice. */
const char *bta_part_error(const char *name)
{
    g_mutex_lock(&part_lock);
    PartSlot   *slot = part_slots ? g_hash_table_lookup(part_slots, name) : NULL;
    const char *why  = slot ? slot->error : NULL;
    g_mutex_unlock(&part_lock);
    return why;
}

/* ------------------------------------------------------------ the parts used
 *
 * Changed on the main thread only -- the class table is assembled there, the
 * context is initialised and torn down there, and the loop that asks
 * `pending` is the main one -- and read from a `Task` worker too, which asks
 * what it gets (`bta_parts_worker_init`). So every touch of the list is under
 * `parts_lock`, and no hook runs with it held: a hook runs JavaScript, and
 * the list is read again from inside some of them. */

typedef struct {
    const BtaPart *part;
    bool           registered;
    bool           installed;
} PartUse;

static GMutex  parts_lock;
static GArray *parts_used;   /* PartUse */

void bta_parts_use(const BtaPart *part)
{
    if (!part)
        return;
    g_mutex_lock(&parts_lock);
    if (!parts_used)
        parts_used = g_array_new(FALSE, TRUE, sizeof(PartUse));

    bool known = false;
    for (guint i = 0; i < parts_used->len && !known; i++)
        known = g_array_index(parts_used, PartUse, i).part == part;
    if (!known) {
        PartUse use = { part, false, false };
        g_array_append_val(parts_used, use);
    }
    g_mutex_unlock(&parts_lock);
}

/* The parts that are (or are not) installed, and whether each is now marked
 * so: a copy, taken under the lock, for the caller to walk without it. */
static GPtrArray *parts_take(bool installed, bool mark_installed, bool mark_registered)
{
    GPtrArray *out = g_ptr_array_new();

    g_mutex_lock(&parts_lock);
    for (guint i = 0; parts_used && i < parts_used->len; i++) {
        PartUse *u = &g_array_index(parts_used, PartUse, i);

        if (mark_registered) {
            if (!u->registered)
                g_ptr_array_add(out, (gpointer)u->part);
            u->registered = true;
        } else if (u->installed == installed) {
            g_ptr_array_add(out, (gpointer)u->part);
            if (mark_installed)
                u->installed = true;
        }
    }
    g_mutex_unlock(&parts_lock);
    return out;
}

void bta_parts_register(void)
{
    GPtrArray *todo = parts_take(false, false, true);

    for (guint i = 0; i < todo->len; i++) {
        const BtaPart *p = todo->pdata[i];

        if (p->register_classes)
            p->register_classes();
    }
    g_ptr_array_unref(todo);
}

bool bta_parts_init(JSContext *ctx, JSValue global)
{
    GPtrArray *todo = parts_take(false, true, false);
    bool       ok   = true;

    for (guint i = 0; i < todo->len; i++) {
        const BtaPart *p = todo->pdata[i];

        if (p->init && !p->init(ctx, global))
            ok = false;
    }
    g_ptr_array_unref(todo);
    return ok;
}

void bta_parts_cleanup(void)
{
    GPtrArray *done = parts_take(true, false, false);

    for (guint i = 0; i < done->len; i++) {
        const BtaPart *p = done->pdata[i];

        if (p->cleanup)
            p->cleanup();
    }
    g_ptr_array_unref(done);
}

guint bta_parts_pending(void)
{
    GPtrArray *done = parts_take(true, false, false);
    guint      n    = 0;

    for (guint i = 0; i < done->len; i++) {
        const BtaPart *p = done->pdata[i];

        if (p->pending)
            n += p->pending();
    }
    g_ptr_array_unref(done);
    return n;
}

bool bta_part_installed(const char *name)
{
    bool yes = false;

    g_mutex_lock(&parts_lock);
    for (guint i = 0; parts_used && i < parts_used->len && !yes; i++) {
        PartUse *u = &g_array_index(parts_used, PartUse, i);

        yes = u->installed && !strcmp(u->part->name, name);
    }
    g_mutex_unlock(&parts_lock);
    return yes;
}

/* A `Task` worker's share of each installed part, from the worker's thread:
 * the parts were settled on the main thread before it started
 * (`bta_task_starting`). */
void bta_parts_worker_init(JSContext *ctx, JSValue global)
{
    GPtrArray *done = parts_take(true, false, false);

    for (guint i = 0; i < done->len; i++) {
        const BtaPart *p = done->pdata[i];

        if (p->worker_init)
            p->worker_init(ctx, global);
    }
    g_ptr_array_unref(done);
}

/* ------------------------------------------------------------ on first touch
 *
 * For a part whose surface is a few names: a getter (and a setter, so an
 * assignment before any read works too) stands in for each, on the global
 * object or on a global object's members (`Text`'s measurements, which are
 * drawing's). The first touch of any of them installs the part: every
 * stand-in of that part goes, wherever it is, the part's `init` runs, and the
 * touched name answers its real value. The magic of each getter is the index
 * of its row in `lazy_rows`; rows live for the process and hold names, never a
 * JSValue, so nothing of them outlives the context. Main thread only.
 */
typedef struct {
    char          *part;
    const BtaPart *fallback;  /* the built-in half, or NULL */
    char          *within;    /* NULL: the global object; else a global object's name */
    char         **names;     /* NULL-terminated */
} LazyRow;

static GPtrArray *lazy_rows;   /* LazyRow* */

static JSValue lazy_holder(JSContext *ctx, const char *within)
{
    JSValue global = JS_GetGlobalObject(ctx);

    if (!within)
        return global;

    JSValue holder = JS_GetPropertyStr(ctx, global, within);
    JS_FreeValue(ctx, global);
    return holder;
}

/* Every stand-in of the part, on every holder. */
static void lazy_forget(JSContext *ctx, const char *part)
{
    for (guint r = 0; lazy_rows && r < lazy_rows->len; r++) {
        LazyRow *row = lazy_rows->pdata[r];

        if (strcmp(row->part, part))
            continue;

        JSValue holder = lazy_holder(ctx, row->within);

        if (JS_IsObject(holder))
            for (char **n = row->names; *n; n++) {
                JSAtom a = JS_NewAtom(ctx, *n);
                JS_DeleteProperty(ctx, holder, a, 0);
                JS_FreeAtom(ctx, a);
            }
        JS_FreeValue(ctx, holder);
    }
}

static const BtaPart *lazy_fallback(const char *part)
{
    for (guint r = 0; lazy_rows && r < lazy_rows->len; r++) {
        LazyRow *row = lazy_rows->pdata[r];

        if (!strcmp(row->part, part) && row->fallback)
            return row->fallback;
    }
    return NULL;
}

bool bta_part_install(JSContext *ctx, const char *name)
{
    if (bta_part_installed(name))
        return true;

    /* Not to be had: the built-in half stands in, and its verbs say why --
     * the graphical host's bargain, so a program asks `Media.Available` the
     * same way in both. */
    const BtaPart *part = bta_part_open(name);
    if (!part)
        part = lazy_fallback(name);
    if (!part)
        return false;

    /* The stand-ins go first: the part's own `init` defines the same names,
     * and a getter left in place would shadow what it installs -- or, for a
     * plain assignment, be called by it. */
    lazy_forget(ctx, name);
    bta_parts_use(part);

    JSValue global = JS_GetGlobalObject(ctx);
    bool    ok     = bta_parts_init(ctx, global);

    JS_FreeValue(ctx, global);
    return ok;
}

static JSValue lazy_touch(JSContext *ctx, JSValueConst this_val, int magic,
                          JSValueConst *value, const char *name)
{
    LazyRow *row = lazy_rows->pdata[magic];

    if (!bta_part_install(ctx, row->part)) {
        if (JS_HasException(ctx))
            return JS_EXCEPTION;

        const char *why = bta_part_error(row->part);
        return bta_throw_text(ctx, "%s: %s", name,
                              why ? why : "the part refused to install itself");
    }

    if (value)
        return JS_SetPropertyStr(ctx, this_val, name, JS_DupValue(ctx, *value)) < 0
             ? JS_EXCEPTION : JS_UNDEFINED;
    return JS_GetPropertyStr(ctx, this_val, name);
}

/* QuickJS hands a getter no atom, so each one carries its property's name as
 * its one datum. */
static const char *lazy_name(JSContext *ctx, JSValueConst name, char *buf, size_t len)
{
    const char *s = JS_ToCString(ctx, name);

    g_strlcpy(buf, s ? s : "", len);
    JS_FreeCString(ctx, s);
    return buf;
}

static JSValue lazy_get(JSContext *ctx, JSValueConst this_val, int argc,
                        JSValueConst *argv, int magic, JSValue *func_data)
{
    char buf[64];

    (void)argc; (void)argv;
    return lazy_touch(ctx, this_val, magic, NULL,
                      lazy_name(ctx, func_data[0], buf, sizeof buf));
}

static JSValue lazy_set(JSContext *ctx, JSValueConst this_val, int argc,
                        JSValueConst *argv, int magic, JSValue *func_data)
{
    char    buf[64];
    JSValue v = argc > 0 ? argv[0] : JS_UNDEFINED;

    return lazy_touch(ctx, this_val, magic, &v,
                      lazy_name(ctx, func_data[0], buf, sizeof buf));
}

void bta_part_lazy(JSContext *ctx, const char *within, const char *part,
                   const BtaPart *fallback,
                   const char *const *names, int count)
{
    JSValue holder = lazy_holder(ctx, within);

    if (!JS_IsObject(holder)) {
        JS_FreeValue(ctx, holder);
        g_warning("bta_part_lazy: there is no global object named '%s'", within);
        return;
    }

    LazyRow *row = g_new0(LazyRow, 1);

    row->part     = g_strdup(part);
    row->fallback = fallback;
    row->within   = g_strdup(within);
    row->names    = g_new0(char *, count + 1);
    for (int i = 0; i < count; i++)
        row->names[i] = g_strdup(names[i]);
    if (!lazy_rows)
        lazy_rows = g_ptr_array_new();
    g_ptr_array_add(lazy_rows, row);

    int magic = (int)lazy_rows->len - 1;

    for (int i = 0; i < count; i++) {
        JSAtom  a    = JS_NewAtom(ctx, names[i]);
        JSValue name = JS_NewString(ctx, names[i]);
        JSValue get  = JS_NewCFunctionData(ctx, lazy_get, 0, magic, 1, &name);
        JSValue set  = JS_NewCFunctionData(ctx, lazy_set, 1, magic, 1, &name);

        JS_FreeValue(ctx, name);

        JS_DeleteProperty(ctx, holder, a, 0);
        JS_DefinePropertyGetSet(ctx, holder, a, get, set,
                                JS_PROP_CONFIGURABLE | JS_PROP_ENUMERABLE);
        JS_FreeAtom(ctx, a);
    }
    JS_FreeValue(ctx, holder);
}

/* -------------------------------------------------------------- what there is
 *
 * The parts this host can have, and for one this build did not make, why --
 * so "why is there no video" has an answer from the binary itself:
 * `bintana --parts`, `bintana-gui --parts` and `Application.Parts()`. Asking
 * opens each part (and maps what it links) but installs none.
 */
typedef struct {
    const char *name;
    const char *unbuilt;   /* NULL when this build made the part */
} KnownPart;

static const KnownPart known_parts[] = {
#ifdef BTA_HEADLESS
    { "drawing", NULL },
#endif
#ifdef BTA_MEDIA_PART
    { "media", NULL },
#else
    { "media", "this runtime was built without GStreamer, so there is no media part" },
#endif
};

typedef struct {
    const char *name;
    char       *file;     /* owned; NULL when none was found */
    bool        ready;
    char       *error;    /* owned; NULL when ready */
} PartState;

static void part_state(const KnownPart *k, PartState *out)
{
    out->name  = k->name;
    out->file  = NULL;
    out->ready = false;
    out->error = NULL;
    if (k->unbuilt) {
        out->error = g_strdup(k->unbuilt);
        return;
    }
    out->ready = bta_part_open(k->name) != NULL;

    g_mutex_lock(&part_lock);
    PartSlot *slot = g_hash_table_lookup(part_slots, k->name);
    out->file  = g_strdup(slot->path);
    out->error = out->ready ? NULL : g_strdup(slot->error);
    g_mutex_unlock(&part_lock);
}

static void part_state_clear(PartState *s)
{
    g_free(s->file);
    g_free(s->error);
}

char *bta_parts_text(void)
{
    GString *s = g_string_new(NULL);

    for (size_t i = 0; i < G_N_ELEMENTS(known_parts); i++) {
        PartState st;

        part_state(&known_parts[i], &st);
        g_string_append_printf(s, "%-8s %s\n", st.name,
                               st.ready ? st.file : st.error);
        part_state_clear(&st);
    }
    return g_string_free(s, FALSE);
}

JSValue bta_application_parts(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv)
{
    JSValue list = JS_NewArray(ctx);

    (void)this_val; (void)argc; (void)argv;
    for (size_t i = 0; i < G_N_ELEMENTS(known_parts); i++) {
        PartState st;
        JSValue   row = JS_NewObject(ctx);

        part_state(&known_parts[i], &st);
        JS_SetPropertyStr(ctx, row, "Name", JS_NewString(ctx, st.name));
        JS_SetPropertyStr(ctx, row, "File",
                          st.file ? JS_NewString(ctx, st.file) : JS_NULL);
        JS_SetPropertyStr(ctx, row, "Ready", JS_NewBool(ctx, st.ready));
        JS_SetPropertyStr(ctx, row, "Error",
                          st.error ? JS_NewString(ctx, st.error) : JS_NULL);
        JS_SetPropertyUint32(ctx, list, (uint32_t)i, row);
        part_state_clear(&st);
    }
    return list;
}
