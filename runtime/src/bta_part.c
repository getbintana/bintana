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
 * Main thread only: the class table is assembled there, the context is
 * initialised and torn down there, and the loop that asks `pending` is the
 * main one. */

typedef struct {
    const BtaPart *part;
    bool           registered;
    bool           installed;
} PartUse;

static GArray *parts_used;   /* PartUse */

void bta_parts_use(const BtaPart *part)
{
    if (!part)
        return;
    if (!parts_used)
        parts_used = g_array_new(FALSE, TRUE, sizeof(PartUse));
    for (guint i = 0; i < parts_used->len; i++)
        if (g_array_index(parts_used, PartUse, i).part == part)
            return;

    PartUse use = { part, false, false };
    g_array_append_val(parts_used, use);
}

void bta_parts_register(void)
{
    for (guint i = 0; parts_used && i < parts_used->len; i++) {
        PartUse *u = &g_array_index(parts_used, PartUse, i);

        if (!u->registered && u->part->register_classes)
            u->part->register_classes();
        u->registered = true;
    }
}

bool bta_parts_init(JSContext *ctx, JSValue global)
{
    bool ok = true;

    for (guint i = 0; parts_used && i < parts_used->len; i++) {
        PartUse *u = &g_array_index(parts_used, PartUse, i);

        if (u->installed)
            continue;
        u->installed = true;
        if (u->part->init && !u->part->init(ctx, global))
            ok = false;
    }
    return ok;
}

void bta_parts_cleanup(void)
{
    for (guint i = 0; parts_used && i < parts_used->len; i++) {
        PartUse *u = &g_array_index(parts_used, PartUse, i);

        if (u->installed && u->part->cleanup)
            u->part->cleanup();
    }
}

guint bta_parts_pending(void)
{
    guint n = 0;

    for (guint i = 0; parts_used && i < parts_used->len; i++) {
        PartUse *u = &g_array_index(parts_used, PartUse, i);

        if (u->installed && u->part->pending)
            n += u->part->pending();
    }
    return n;
}

/* ------------------------------------------------------------ on first touch
 *
 * The drawing module's road, for any part whose surface is a few globals: a
 * getter (and a setter, so an assignment before any read works too) stands in
 * for each name. The first touch opens the part, takes every stand-in of that
 * part away, installs the part into this context and answers the real value.
 * The magic of each getter is the index of its row in `lazy_rows`, which holds
 * the part's name and the holder's names; rows live for the process.
 */
typedef struct {
    char          *part;
    const BtaPart *fallback;  /* the built-in half, or NULL */
    char         **names;     /* NULL-terminated, the part's names on this holder */
} LazyRow;

static GPtrArray *lazy_rows;   /* LazyRow*, main thread only */

static void lazy_forget(JSContext *ctx, JSValueConst holder, LazyRow *row)
{
    for (char **n = row->names; *n; n++) {
        JSAtom a = JS_NewAtom(ctx, *n);
        JS_DeleteProperty(ctx, holder, a, 0);
        JS_FreeAtom(ctx, a);
    }
}

static JSValue lazy_touch(JSContext *ctx, JSValueConst this_val, int magic,
                          JSValueConst *value, const char *name)
{
    LazyRow       *row  = lazy_rows->pdata[magic];
    const BtaPart *part = bta_part_open(row->part);

    /* Not to be had: the built-in half stands in, and its verbs say why --
     * the graphical host's bargain, so a program asks `Media.Available` the
     * same way in both. */
    if (!part)
        part = row->fallback;
    if (!part) {
        const char *why = bta_part_error(row->part);
        return bta_throw_text(ctx, "%s: %s", name,
                              why ? why : "the part is not to be had");
    }

    /* The stand-ins go first: the part's own `init` defines the same names,
     * and a getter left in place would shadow what it installs. */
    lazy_forget(ctx, this_val, row);
    bta_parts_use(part);

    JSValue global = JS_GetGlobalObject(ctx);
    bool    ok     = bta_parts_init(ctx, global);

    JS_FreeValue(ctx, global);
    if (!ok)
        return JS_HasException(ctx) ? JS_EXCEPTION
             : bta_throw_text(ctx, "%s: the %s part refused to install itself",
                              name, row->part);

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

void bta_part_lazy(JSContext *ctx, JSValueConst holder, const char *part,
                   const BtaPart *fallback,
                   const char *const *names, int count)
{
    LazyRow *row = g_new0(LazyRow, 1);

    row->part     = g_strdup(part);
    row->fallback = fallback;
    row->names = g_new0(char *, count + 1);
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
