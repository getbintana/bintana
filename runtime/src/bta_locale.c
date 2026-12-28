/*
 * Locale -- the project's own translations, read from <project>/po/<lang>.po.
 *
 * Found by name, the way <project>/icons and <project>/app.css are: nothing in
 * project.btp points at it, so nothing has to be configured for a project to
 * become translatable.
 *
 * **The .po and not the .mo, on purpose.**  A project directory holds sources;
 * nothing in it is generated or compiled, and a catalogue is no exception.  The
 * cost is parsing a text file at startup instead of mapping a hash table, which
 * for the few hundred strings a form-based application has is not measurable.
 * What it buys is that the file in the tree is the same file Poedit and Weblate
 * edit -- .mo is only .po compiled -- so the tooling works without this runtime
 * knowing that any of it exists.
 *
 * The literal is the key, which is gettext's bargain and Qt's: a form reads as
 * prose with no indirection, an untranslated application shows real text rather
 * than `@string/save`, and two forms that both say "Save" share one entry
 * without anybody arranging it.
 */
#include "bta.h"

#include <inttypes.h>
#include <limits.h>    /* CHAR_MAX, which is localeconv's "stop grouping" */
#include <locale.h>
#ifndef G_OS_WIN32
#include <langinfo.h>  /* D_FMT, the desktop's own date pattern */
#else
#include <windows.h>   /* GetDateFormatEx: the user's own regional format */
#endif
#include <math.h>      /* isfinite, for a value Number will not write */
#include <stdio.h>
#include <string.h>

/*
 * gettext's own way of keying a string that has a context: the two joined by
 * EOT.  Worth following exactly, because it is what a .po file's msgctxt means
 * and what every tool that writes one assumes.
 */
#define CTXT_SEP "\004"

typedef struct {
    GPtrArray *forms;   /* char*, one per plural form; [0] is the singular */
} Entry;

/*
 * **One catalogue per thread, and not one per process.**
 *
 * The main thread fills its catalogue from `po/` and can reload it with
 * `Locale.Current`; a `Task` worker gets its own copy, built from the same
 * directories and pinned to the language the application had at `Start`.  The
 * two never touch each other's table, which is what makes `Locale.Text` safe
 * in a worker without a lock: there is no shared mutable state to order.
 *
 * It also gives a task the semantics a form already has -- the words it was
 * built with do not change underneath it -- where a shared catalogue behind a
 * per-call lock would let a task see two languages in one answer.
 */
/* A text and its `g_utf8_collate_key`, for `Locale.Compare`. */
typedef struct {
    char *text;
    char *key;
} Collated;

#define COLLATED_SLOTS 4096     /* a power of two */
#define COLLATED_BYTES 128      /* a longer text is not a name, and not kept */

typedef struct {
    /*
     * The catalogue directories, in **load order**: every library's `po/` first
     * and the project's last, so a project that translates a string a library
     * also translates wins. Empty before init.
     *
     * One table and several files, rather than a domain per library: a `Locale.Text`
     * cannot say which library it is in -- it is a call in somebody's method --
     * so a domain would have to be deduced from the caller, which is a stack walk
     * to answer a question nobody asked. What a library ships is prose in the
     * same application, and the application's own wording wins.
     */
    GPtrArray  *dirs;       /* char*, "<somewhere>/po" */
    char       *language;   /* the catalogue in use; "" when there is none */
    GHashTable *entries;    /* key -> Entry*, NULL when there is no catalogue */
    int         nplurals;
    char       *plural;     /* the expression out of Plural-Forms */
    Collated   *collated;   /* COLLATED_SLOTS of them, NULL until a Compare */
} LocaleState;

static void entry_free(gpointer p)
{
    Entry *e = p;
    g_ptr_array_free(e->forms, TRUE);
    g_free(e);
}

static void locale_state_free(gpointer data)
{
    LocaleState *s = data;

    if (!s)
        return;
    if (s->entries)
        g_hash_table_destroy(s->entries);
    if (s->dirs)
        g_ptr_array_free(s->dirs, TRUE);
    for (int i = 0; s->collated && i < COLLATED_SLOTS; i++) {
        g_free(s->collated[i].text);
        g_free(s->collated[i].key);
    }
    g_free(s->collated);
    g_free(s->language);
    g_free(s->plural);
    g_free(s);
}

static GPrivate locale_key = G_PRIVATE_INIT(locale_state_free);

static LocaleState *locale_state(void)
{
    LocaleState *s = g_private_get(&locale_key);

    if (!s) {
        s = g_new0(LocaleState, 1);
        g_private_set(&locale_key, s);
    }
    return s;
}

#define L (*locale_state())

/* ------------------------------------------------------------ plural forms
 *
 * A .po header carries its language's rule as a C expression over `n`:
 *
 *   Plural-Forms: nplurals=3; plural=(n%10==1 && n%100!=11 ? 0 : n != 0 ? 1 : 2);
 *
 * There is no way around evaluating it.  `eval` is not part of this language
 * (and is removed from the context before any project code runs), and a table
 * of known languages would be wrong for the next one -- so the expression is
 * parsed here.  The grammar is small and closed: C's conditional expression
 * over one variable and integer literals, nothing that can reach out.
 */
typedef struct {
    const char *p;
    long        n;
    bool        bad;
} Plural;

static long p_cond(Plural *e);

static void p_space(Plural *e)
{
    while (*e->p == ' ' || *e->p == '\t')
        e->p++;
}

/* Does the input continue with this operator?  Consumes it if so. */
static bool p_eat(Plural *e, const char *op)
{
    p_space(e);
    size_t len = strlen(op);
    if (strncmp(e->p, op, len) != 0)
        return false;

    /* `<` must not swallow the `<=` next to it, nor `|` the `||`. */
    if (len == 1 && (*op == '<' || *op == '>') && e->p[1] == '=')
        return false;

    e->p += len;
    return true;
}

static long p_primary(Plural *e)
{
    p_space(e);

    if (*e->p == '(') {
        e->p++;
        long v = p_cond(e);
        p_space(e);
        if (*e->p == ')')
            e->p++;
        else
            e->bad = true;
        return v;
    }
    if (*e->p == 'n') {
        e->p++;
        return e->n;
    }
    if (g_ascii_isdigit(*e->p)) {
        /* By hand rather than strtol: GTK has called setlocale() by now, and a
         * number in a catalogue header is not the desktop's to spell. */
        long v = 0;
        while (g_ascii_isdigit(*e->p))
            v = v * 10 + (*e->p++ - '0');
        return v;
    }
    e->bad = true;
    return 0;
}

static long p_unary(Plural *e)
{
    p_space(e);
    if (*e->p == '!' && e->p[1] != '=') {
        e->p++;
        return !p_unary(e);
    }
    if (*e->p == '-') {
        e->p++;
        return -p_unary(e);
    }
    return p_primary(e);
}

static long p_mul(Plural *e)
{
    long v = p_unary(e);
    for (;;) {
        p_space(e);
        if (p_eat(e, "*"))      v = v * p_unary(e);
        else if (p_eat(e, "/")) { long d = p_unary(e); v = d ? v / d : 0; }
        else if (p_eat(e, "%")) { long d = p_unary(e); v = d ? v % d : 0; }
        else return v;
    }
}

static long p_add(Plural *e)
{
    long v = p_mul(e);
    for (;;) {
        if (p_eat(e, "+"))      v = v + p_mul(e);
        else if (p_eat(e, "-")) v = v - p_mul(e);
        else return v;
    }
}

static long p_rel(Plural *e)
{
    long v = p_add(e);
    for (;;) {
        if (p_eat(e, "<="))     v = v <= p_add(e);
        else if (p_eat(e, ">=")) v = v >= p_add(e);
        else if (p_eat(e, "<"))  v = v <  p_add(e);
        else if (p_eat(e, ">"))  v = v >  p_add(e);
        else return v;
    }
}

static long p_eq(Plural *e)
{
    long v = p_rel(e);
    for (;;) {
        if (p_eat(e, "=="))      v = v == p_rel(e);
        else if (p_eat(e, "!=")) v = v != p_rel(e);
        else return v;
    }
}

static long p_and(Plural *e)
{
    long v = p_eq(e);
    while (p_eat(e, "&&"))
        v = p_eq(e) && v;      /* both sides evaluated: no side effects to skip */
    return v;
}

static long p_or(Plural *e)
{
    long v = p_and(e);
    while (p_eat(e, "||"))
        v = p_and(e) || v;
    return v;
}

static long p_cond(Plural *e)
{
    long v = p_or(e);
    if (!p_eat(e, "?"))
        return v;

    long yes = p_cond(e);
    if (!p_eat(e, ":")) {
        e->bad = true;
        return v;
    }
    long no = p_cond(e);
    return v ? yes : no;
}

/*
 * Which plural form `n` takes.  0 when there is no catalogue or the header did
 * not say, which is English's rule and the honest default: the caller falls
 * back to the two forms it was given anyway.
 */
static int plural_index(long n)
{
    if (!L.plural || L.nplurals < 1)
        return n == 1 ? 0 : 1;

    Plural e = { .p = L.plural, .n = n, .bad = false };
    long   v = p_cond(&e);

    if (e.bad || v < 0 || v >= L.nplurals)
        return 0;
    return (int)v;
}

/* -------------------------------------------------------------- .po parsing */

/*
 * One `"..."` segment, unescaped, appended to `out`.  Stops at the closing
 * quote, which is the first one not preceded by a backslash -- so a msgid
 * containing a quote survives.
 */
static void po_unquote(GString *out, const char *line)
{
    const char *p = strchr(line, '"');
    if (!p)
        return;

    for (p++; *p && *p != '"'; p++) {
        if (*p != '\\') {
            g_string_append_c(out, *p);
            continue;
        }
        switch (*++p) {
        case 'n':  g_string_append_c(out, '\n'); break;
        case 't':  g_string_append_c(out, '\t'); break;
        case 'r':  g_string_append_c(out, '\r'); break;
        case '"':  g_string_append_c(out, '"');  break;
        case '\\': g_string_append_c(out, '\\'); break;
        case '\0': return;                       /* truncated: stop */
        default:   g_string_append_c(out, *p);   break;
        }
    }
}

/*
 * `nplurals=3; plural=(...)` out of the header entry.
 *
 * Anything else the header carries (Language, charset, the project's name) is
 * metadata for a translator's tool and means nothing here: the file is read as
 * UTF-8 because every file in this runtime is.
 */
static void po_header(const char *header)
{
    const char *pf = strstr(header, "Plural-Forms:");
    if (!pf)
        return;

    const char *np = strstr(pf, "nplurals=");
    if (np) {
        np += strlen("nplurals=");
        int v = 0;
        while (g_ascii_isdigit(*np))
            v = v * 10 + (*np++ - '0');
        if (v > 0)
            L.nplurals = v;
    }

    const char *ex = strstr(pf, "plural=");
    if (!ex)
        return;
    ex += strlen("plural=");

    /* To the end of the field, which a header line ends with a newline or a
     * semicolon. */
    const char *end = ex;
    while (*end && *end != '\n' && *end != ';')
        end++;

    g_free(L.plural);
    L.plural = g_strndup(ex, (size_t)(end - ex));
}

/*
 * The parser reads a file once for either of two purposes, and they want
 * different things out of it.
 *
 * **The catalogue** wants what can be shown: fuzzy entries dropped, empty ones
 * dropped, the header consumed for its plural rule.
 *
 * **An editor** wants the file *back*, which means it must not lose a single
 * line it did not understand -- a translator's notes, the extractor's `#.`
 * comments, the `#:` references, the `#~` blocks a merge left behind.  Losing
 * any of it means saving destroys work, which is worse than not editing at all.
 *
 * So `list` decides: NULL fills the catalogue, non-NULL builds an array of JS
 * objects that carry everything, including the lines this file has no model for
 * -- those ride along verbatim in `comments` and are written back untouched.
 */
typedef struct {
    GString   *ctxt, *id, *id_plural;
    GPtrArray *strs;      /* GString* per form */
    GString   *cur;       /* where a bare "..." continuation line appends */
    bool       fuzzy;
    bool       have;      /* anything worth flushing? */
    bool       has_ctxt;  /* told apart from a context that is "" */
    bool       has_plural;

    /* Lossless mode only. */
    JSContext *ctx;
    JSValue   *list;      /* NULL in catalogue mode */
    uint32_t   n;
    GPtrArray *comments;  /* char*, every `#` line as written */
    GPtrArray *flags;     /* char*, what a `#,` line held */
} PoEntry;

static void po_entry_reset(PoEntry *e)
{
    g_string_truncate(e->ctxt, 0);
    g_string_truncate(e->id, 0);
    g_string_truncate(e->id_plural, 0);
    for (guint i = 0; i < e->strs->len; i++)
        g_string_free(e->strs->pdata[i], TRUE);
    g_ptr_array_set_size(e->strs, 0);
    e->cur        = NULL;
    e->fuzzy      = false;
    e->have       = false;
    e->has_ctxt   = false;
    e->has_plural = false;

    if (e->comments) g_ptr_array_set_size(e->comments, 0);
    if (e->flags)    g_ptr_array_set_size(e->flags, 0);
}

/* A GPtrArray of char* as a JS array of strings. */
static JSValue strings_of(JSContext *ctx, GPtrArray *a)
{
    JSValue out = JS_NewArray(ctx);
    for (guint i = 0; a && i < a->len; i++)
        JS_SetPropertyUint32(ctx, out, i, JS_NewString(ctx, a->pdata[i]));
    return out;
}

/*
 * One entry as the editor sees it.  `msgid` is **null** for a block that is
 * comments and nothing else -- the `#~` tail a merge leaves at the end of a file
 * is the case, and having a shape for it is what makes writing the file back an
 * exact operation rather than an approximate one.
 */
static void po_emit_js(PoEntry *e)
{
    JSContext *ctx = e->ctx;
    JSValue    o   = JS_NewObject(ctx);

    JS_SetPropertyStr(ctx, o, "comments", strings_of(ctx, e->comments));
    JS_SetPropertyStr(ctx, o, "flags",    strings_of(ctx, e->flags));

    if (!e->have) {
        JS_SetPropertyStr(ctx, o, "msgid", JS_NULL);
        JS_SetPropertyStr(ctx, o, "forms", JS_NewArray(ctx));
    } else {
        if (e->has_ctxt)
            JS_SetPropertyStr(ctx, o, "ctxt", JS_NewString(ctx, e->ctxt->str));
        JS_SetPropertyStr(ctx, o, "msgid", JS_NewString(ctx, e->id->str));
        if (e->has_plural)
            JS_SetPropertyStr(ctx, o, "plural",
                              JS_NewString(ctx, e->id_plural->str));

        JSValue forms = JS_NewArray(ctx);
        for (guint i = 0; i < e->strs->len; i++)
            JS_SetPropertyUint32(ctx, forms, i,
                JS_NewString(ctx, ((GString *)e->strs->pdata[i])->str));
        JS_SetPropertyStr(ctx, o, "forms", forms);
    }

    JS_SetPropertyUint32(ctx, *e->list, e->n++, o);
}

/*
 * The entry as it stands, into the catalogue.
 *
 * A **fuzzy** entry is dropped: fuzzy means a tool guessed the translation from
 * a similar string and nobody has confirmed it, so showing it is worse than
 * showing the original.  An **empty** msgstr is dropped for the same practical
 * reason -- an untranslated entry is what a freshly extracted .po is full of,
 * and it must not blank out the text on screen.
 */
static void po_flush(PoEntry *e)
{
    /* Lossless mode keeps everything, the header and a bare block of comments
     * included: what it is building is the file, not a lookup table. */
    if (e->list) {
        if (e->have || (e->comments && e->comments->len) ||
            (e->flags && e->flags->len)) {
            po_emit_js(e);
        }
        po_entry_reset(e);
        return;
    }

    if (!e->have)
        return;

    /* The header: msgid "", whose msgstr is the metadata block. */
    if (e->id->len == 0) {
        if (e->strs->len > 0)
            po_header(((GString *)e->strs->pdata[0])->str);
        po_entry_reset(e);
        return;
    }
    if (e->fuzzy) {
        po_entry_reset(e);
        return;
    }

    /* Every form empty means untranslated; one empty form among several is a
     * hole in a language's table and the singular stands in for it. */
    bool any = false;
    for (guint i = 0; i < e->strs->len; i++)
        if (((GString *)e->strs->pdata[i])->len > 0)
            any = true;
    if (!any) {
        po_entry_reset(e);
        return;
    }

    Entry *entry = g_new0(Entry, 1);
    entry->forms = g_ptr_array_new_with_free_func(g_free);
    for (guint i = 0; i < e->strs->len; i++)
        g_ptr_array_add(entry->forms,
                        g_strdup(((GString *)e->strs->pdata[i])->str));

    char *key = e->ctxt->len > 0
        ? g_strconcat(e->ctxt->str, CTXT_SEP, e->id->str, NULL)
        : g_strdup(e->id->str);

    /* Later wins, which is what a file with a duplicate msgid means: the last
     * word on it. */
    g_hash_table_replace(L.entries, key, entry);
    po_entry_reset(e);
}

/*
 * The one parse.  `list` NULL fills the catalogue; non-NULL builds the array an
 * editor reads and writes back.
 */
static bool po_parse(const char *path, JSContext *ctx, JSValue *list)
{
    size_t len;
    char  *src = bta_read_file(path, &len);
    if (!src)
        return false;

    /*
     * **Kept if there is one, because several files make one catalogue**: a
     * library's `po/` is read before the project's, so a second parse has to add
     * to the table rather than replace it -- and a msgid in both is answered by
     * whichever file came last, which is the project's. Creating a fresh table
     * here silently threw the libraries' translations away, and looked exactly
     * like a catalogue that had not been found.
     */
    if (!list && !L.entries) {
        L.entries = g_hash_table_new_full(g_str_hash, g_str_equal,
                                          g_free, entry_free);
    }

    /* The forms are freed by hand at the end: a GString wants g_string_free
     * with a flag, which is not the shape of a GDestroyNotify. */
    PoEntry e = {
        .ctxt = g_string_new(NULL), .id = g_string_new(NULL),
        .id_plural = g_string_new(NULL),
        .strs = g_ptr_array_new(),
        .cur = NULL,
        .ctx = ctx, .list = list,
        .comments = list ? g_ptr_array_new_with_free_func(g_free) : NULL,
        .flags    = list ? g_ptr_array_new_with_free_func(g_free) : NULL,
    };

    char **lines = g_strsplit(src, "\n", -1);
    g_free(src);

    for (char **lp = lines; *lp; lp++) {
        char *line = *lp;
        while (*line == ' ' || *line == '\t')
            line++;

        if (*line == '\0') {
            po_flush(&e);
            continue;
        }
        if (*line == '#') {
            /*
             * `#~` is an obsolete entry a tool kept for reference; it is not
             * part of the catalogue. `#,` carries the flags, fuzzy among them.
             *
             * An editor keeps every one of these as written -- **including the
             * `#~` blocks, which are deliberately not modelled**: carrying them
             * along as comment lines is lossless and costs nothing, where giving
             * them a shape would mean parsing entries nobody edits.  The flags
             * are the exception, kept apart because toggling fuzzy is an edit.
             */
            /* A comment after a msgstr is the start of the next entry, not the
             * tail of this one -- which is what makes a file written without
             * blank lines between entries parse the same as one with them. */
            if (e.strs->len > 0)
                po_flush(&e);

            if (e.flags && line[1] == ',') {
                char **parts = g_strsplit(line + 2, ",", -1);
                for (char **p = parts; *p; p++) {
                    g_strstrip(*p);
                    if (**p)
                        g_ptr_array_add(e.flags, g_strdup(*p));
                }
                g_strfreev(parts);
            } else if (e.comments) {
                g_ptr_array_add(e.comments, g_strdup(line));
            }

            if (line[1] == '~')
                continue;
            if (line[1] == ',' && strstr(line, "fuzzy"))
                e.fuzzy = true;
            continue;
        }

        if (g_str_has_prefix(line, "msgctxt")) {
            /* Opens an entry -- but only when the previous one is finished, the
             * same test `msgid` makes. Flushing unconditionally would cut the
             * comment block that belongs to *this* entry loose as a block of its
             * own, which reads back the same and writes back with a blank line
             * through the middle of it. */
            if (e.strs->len > 0)
                po_flush(&e);
            e.cur = e.ctxt;
            e.have = true;
            e.has_ctxt = true;
            po_unquote(e.cur, line);
        } else if (g_str_has_prefix(line, "msgid_plural")) {
            e.cur = e.id_plural;
            e.has_plural = true;
            po_unquote(e.cur, line);
        } else if (g_str_has_prefix(line, "msgid")) {
            /* A msgid with no msgctxt before it also opens one, but only when
             * the previous entry has already been given a msgstr -- otherwise
             * this is the msgid of the entry msgctxt just opened. */
            if (e.strs->len > 0)
                po_flush(&e);
            e.cur  = e.id;
            e.have = true;
            po_unquote(e.cur, line);
        } else if (g_str_has_prefix(line, "msgstr")) {
            guint want = 0;
            if (line[strlen("msgstr")] == '[') {
                const char *d = line + strlen("msgstr[");
                while (g_ascii_isdigit(*d))
                    want = want * 10 + (guint)(*d++ - '0');
            }
            while (e.strs->len <= want)
                g_ptr_array_add(e.strs, g_string_new(NULL));
            e.cur = e.strs->pdata[want];
            po_unquote(e.cur, line);
        } else if (*line == '"' && e.cur) {
            po_unquote(e.cur, line);      /* a continuation of whatever is open */
        }
    }
    po_flush(&e);
    g_strfreev(lines);

    po_entry_reset(&e);            /* frees whatever forms are still open */
    g_string_free(e.ctxt, TRUE);
    g_string_free(e.id, TRUE);
    g_string_free(e.id_plural, TRUE);
    g_ptr_array_free(e.strs, TRUE);
    if (e.comments) g_ptr_array_free(e.comments, TRUE);
    if (e.flags)    g_ptr_array_free(e.flags, TRUE);

    return true;
}

static bool po_load(const char *path)
{
    return po_parse(path, NULL, NULL);
}

/* --------------------------------------------------------------- .po writing */

/*
 * One `"..."` segment, escaped: the inverse of `po_unquote`.
 *
 * A newline becomes `\n` and not a real one, which is what keeps a value with a
 * line break in it on one line of the file; `po_line` below is what splits a
 * multi-line value the way msgfmt and xgettext write it.
 */
static void po_quote(GString *out, const char *s)
{
    g_string_append_c(out, '"');
    for (const char *p = s; *p; p++) {
        switch (*p) {
        case '\\': g_string_append(out, "\\\\"); break;
        case '"':  g_string_append(out, "\\\""); break;
        case '\n': g_string_append(out, "\\n");  break;
        case '\t': g_string_append(out, "\\t");  break;
        default:   g_string_append_c(out, *p);   break;
        }
    }
    g_string_append_c(out, '"');
}

/*
 * `keyword "value"`, or the multi-line spelling when the value has newlines in
 * it: `keyword ""` and then one quoted chunk per line.
 *
 * That second form is what msgfmt and xgettext write, and the header -- one
 * entry whose value is the whole metadata block -- is unreadable without it.
 * It is spelling and not content: the same value reads back as one string,
 * which is why what the suite asserts is *nothing lost* and not byte-identity.
 */
static void po_line(GString *out, const char *keyword, const char *value)
{
    if (!strchr(value, '\n')) {
        g_string_append_printf(out, "%s ", keyword);
        po_quote(out, value);
        g_string_append_c(out, '\n');
        return;
    }

    bool   ends  = g_str_has_suffix(value, "\n");
    char **parts = g_strsplit(value, "\n", -1);
    guint  n     = g_strv_length(parts);

    g_string_append_printf(out, "%s \"\"\n", keyword);

    for (guint i = 0; i < n; i++) {
        /* The empty piece a trailing newline leaves is not a chunk of its own. */
        if (ends && i == n - 1)
            break;

        if (i == n - 1) {
            po_quote(out, parts[i]);        /* the value does not end in \n */
        } else {
            char *chunk = g_strconcat(parts[i], "\n", NULL);
            po_quote(out, chunk);
            g_free(chunk);
        }
        g_string_append_c(out, '\n');
    }
    g_strfreev(parts);
}

static void catalogue_clear(void)
{
    if (L.entries) {
        g_hash_table_destroy(L.entries);
        L.entries = NULL;
    }
    g_clear_pointer(&L.plural, g_free);
    L.nplurals = 0;
}

/* Loads po/<lang>.po, or clears the catalogue when `lang` is empty or has no
 * file.  Answers whether anything is in use now. */
/*
 * Every catalogue for that language, merged into one table.
 *
 * The files are read in `L.dirs` order -- libraries first, the project last --
 * and `po_parse` inserts, so the last file to mention a msgid is the one that
 * answers for it. One file being there is enough: a project with no `po/` of its
 * own still speaks the language its libraries were translated into.
 */
static bool catalogue_use(const char *lang)
{
    catalogue_clear();
    g_free(L.language);
    L.language = g_strdup("");

    if (!L.dirs || !lang || !*lang)
        return false;

    bool any = false;
    for (guint i = 0; i < L.dirs->len; i++) {
        char *path = g_strdup_printf("%s%s%s.po",
                                     (const char *)g_ptr_array_index(L.dirs, i),
                                     G_DIR_SEPARATOR_S, lang);

        if (g_file_test(path, G_FILE_TEST_IS_REGULAR) && po_load(path))
            any = true;
        g_free(path);
    }

    if (any) {
        g_free(L.language);
        L.language = g_strdup(lang);
    }
    return any;
}

/* -------------------------------------------------------------- the lookups */

const char *bta_locale_lookup(const char *ctxt, const char *msgid)
{
    if (!L.entries || !msgid)
        return NULL;

    char        *key = ctxt && *ctxt
        ? g_strconcat(ctxt, CTXT_SEP, msgid, NULL) : NULL;
    const Entry *e   = g_hash_table_lookup(L.entries, key ? key : msgid);
    g_free(key);

    if (!e || e->forms->len == 0)
        return NULL;

    const char *s = e->forms->pdata[0];
    return (s && *s) ? s : NULL;
}

/* The plural form of an entry, falling back to its singular: a language's table
 * with a hole in it must still say something. */
static const char *lookup_form(const char *ctxt, const char *msgid, int index)
{
    if (!L.entries || !msgid)
        return NULL;

    char        *key = ctxt && *ctxt
        ? g_strconcat(ctxt, CTXT_SEP, msgid, NULL) : NULL;
    const Entry *e   = g_hash_table_lookup(L.entries, key ? key : msgid);
    g_free(key);

    if (!e || e->forms->len == 0)
        return NULL;

    const char *s = index >= 0 && (guint)index < e->forms->len
        ? e->forms->pdata[index] : NULL;
    if (!s || !*s)
        s = e->forms->pdata[0];
    return (s && *s) ? s : NULL;
}

/* ------------------------------------------------------------ interpolation */

char *bta_locale_format(JSContext *ctx, const char *text,
                        int argc, JSValueConst *argv)
{
    if (!text)
        return g_strdup("");
    if (argc <= 0 || !strchr(text, '{'))
        return g_strdup(text);

    /*
     * **The template is ours before any argument is converted.** `text` points
     * into the catalogue, and `JS_ToCString` below can call a `toString` that
     * assigns `Locale.Current`; the reload frees the entry `text` points into,
     * so formatting from it afterwards would read freed memory.  This is a
     * same-thread use-after-free, not a Task race -- a lock around the lookup
     * would not reach it, and holding one across `JS_ToCString` would deadlock
     * the reload.  A copy is what makes the call see one catalogue from the
     * first hole to the last.
     */
    char *tpl = g_strdup(text);
    if (!tpl)
        return NULL;

    /*
     * The arguments as strings, once: a template may name the same one twice.
     * **A value that cannot become text is a refusal** and not an empty
     * substitution -- `as[i] = g_strdup(s ? s : "")` swallowed the failure with
     * the conversion's exception still pending, so the template came out with a
     * hole in it and the error landed on whoever asked next.
     */
    char **as = g_new0(char *, (size_t)argc + 1);
    for (int i = 0; i < argc; i++) {
        const char *s = JS_ToCString(ctx, argv[i]);

        if (!s) {
            g_strfreev(as);            /* zeroed, so it stops at the first NULL */
            g_free(tpl);
            return NULL;               /* it threw on the way; that stands */
        }
        as[i] = g_strdup(s);
        JS_FreeCString(ctx, s);
    }

    GString *out = g_string_new(NULL);
    for (const char *p = tpl; *p; ) {
        if (*p != '{' || !g_ascii_isdigit(p[1])) {
            g_string_append_c(out, *p++);
            continue;
        }
        const char *d = p + 1;
        int         k = 0;
        while (g_ascii_isdigit(*d))
            k = k * 10 + (*d++ - '0');

        /* Only `{0}` is a placeholder; `{0` or `{0x}` is text that happens to
         * start with a brace, and passing it through is what keeps a template
         * from mangling anything it did not intend. */
        if (*d != '}') {
            g_string_append_c(out, *p++);
            continue;
        }
        /* A placeholder nobody passed an argument for stays as written, which
         * says so on screen instead of silently vanishing. */
        if (k < argc)
            g_string_append(out, as[k]);
        else
            g_string_append_len(out, p, (size_t)(d - p) + 1);
        p = d + 1;
    }

    for (int i = 0; i < argc; i++)
        g_free(as[i]);
    g_free(as);
    g_free(tpl);
    return g_string_free(out, FALSE);
}

/* ---------------------------------------------------------------- JS surface */

/*
 * Locale.Text(msgid, ...args)
 *
 * The msgid is the text itself, in whatever language the project is written in.
 * With no catalogue -- or none for this locale -- it is what comes back, which
 * is why an untranslated application is a working one.
 */
static JSValue js_locale_text(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv)
{
    const char *msgid = argc > 0 ? JS_ToCString(ctx, argv[0]) : NULL;
    if (!msgid)
        return JS_ThrowTypeError(ctx, "Locale.Text(text, ...) expects a text");

    const char *found = bta_locale_lookup(NULL, msgid);
    char       *out   = bta_locale_format(ctx, found ? found : msgid,
                                          argc - 1, argv + 1);

    JS_FreeCString(ctx, msgid);
    if (!out)
        return JS_EXCEPTION;           /* an argument could not become text */

    JSValue r = JS_NewString(ctx, out);

    g_free(out);
    return r;
}

/*
 * Locale.Context(context, msgid, ...args)
 *
 * For the word that is not translated the same way twice -- "Open" the verb on
 * a button and "Open" the state of a file.  The context is not shown; it is
 * part of the key, and what a translator reads to tell the two apart.
 */
static JSValue js_locale_context(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv)
{
    const char *ctxt  = argc > 0 ? JS_ToCString(ctx, argv[0]) : NULL;
    const char *msgid = argc > 1 ? JS_ToCString(ctx, argv[1]) : NULL;

    if (!ctxt || !msgid) {
        JS_FreeCString(ctx, ctxt);
        JS_FreeCString(ctx, msgid);
        return JS_ThrowTypeError(ctx,
            "Locale.Context(context, text, ...) expects both");
    }

    const char *found = bta_locale_lookup(ctxt, msgid);
    char       *out   = bta_locale_format(ctx, found ? found : msgid,
                                          argc - 2, argv + 2);

    JS_FreeCString(ctx, ctxt);
    JS_FreeCString(ctx, msgid);
    if (!out)
        return JS_EXCEPTION;           /* an argument could not become text */

    JSValue r = JS_NewString(ctx, out);

    g_free(out);
    return r;
}

/*
 * Locale.Plural(one, many, n, ...args)
 *
 * The two msgids come first, as they do in ngettext, and that order is not
 * cosmetic: an extractor has to find both literals, and with `n` in front of
 * them it would have to skip an arbitrary expression -- `this.files.length`, a
 * call, a sum -- to reach the first one.
 *
 * `n` fills `{0}` without being passed twice, and anything after it fills
 * `{1}` onwards.
 *
 * **A fraction takes the form of two**, and is written whole: gettext's rules are
 * about integers, `1.5` was cut to 1 and read "1 hour", and two is the form a
 * fraction goes with in English, Spanish and the Slavic languages alike.
 */
static JSValue js_locale_plural(JSContext *ctx, JSValueConst this_val,
                                int argc, JSValueConst *argv)
{
    const char *one  = argc > 0 ? JS_ToCString(ctx, argv[0]) : NULL;
    const char *many = argc > 1 ? JS_ToCString(ctx, argv[1]) : NULL;
    double      said = 0;

    if (!one || !many || argc < 3) {
        JS_FreeCString(ctx, one);
        JS_FreeCString(ctx, many);
        return JS_ThrowTypeError(ctx,
            "Locale.Plural(one, many, n, ...) expects two texts and a number");
    }
    if (!bta_to_amount(ctx, argv[2], "Locale.Plural: n", &said)) {
        JS_FreeCString(ctx, one);
        JS_FreeCString(ctx, many);
        return JS_EXCEPTION;
    }

    bool    whole = said == floor(said) && fabs(said) < 9007199254740992.0;
    int64_t n     = whole ? (int64_t)said : 2;

    const char *found = lookup_form(NULL, one, plural_index((long)n));
    /* No catalogue: English's rule over the two the caller wrote, which is the
     * only honest answer -- the project's own language may have others, and
     * those live in its own .po like everyone else's. */
    const char *text  = found ? found : (n == 1 ? one : many);

    /* n as {0}, then the caller's own arguments. */
    JSValue *args = g_new0(JSValue, (size_t)argc - 2);
    args[0] = whole ? JS_NewInt64(ctx, n) : JS_DupValue(ctx, argv[2]);
    for (int i = 3; i < argc; i++)
        args[i - 2] = JS_DupValue(ctx, argv[i]);

    char *out = bta_locale_format(ctx, text, argc - 2, args);

    for (int i = 0; i < argc - 2; i++)
        JS_FreeValue(ctx, args[i]);
    g_free(args);
    JS_FreeCString(ctx, one);
    JS_FreeCString(ctx, many);
    if (!out)
        return JS_EXCEPTION;           /* an argument could not become text */

    JSValue r = JS_NewString(ctx, out);

    g_free(out);
    return r;
}

/*
 * Locale.Read(path): a catalogue as data, losing nothing.
 *
 * The reading the runtime does for itself throws away everything it cannot show
 * -- fuzzy entries, empty ones, comments, the `#~` blocks a merge leaves behind.
 * An editor needs the opposite: whatever it does not understand has to survive
 * being written back, or saving destroys a translator's work.  So this is the
 * same parse with nothing discarded.
 *
 * One entry per element, in file order:
 *
 *   { comments: ["#: Form1.form: Label1.Text"], flags: ["fuzzy"],
 *     ctxt: "verb",            // absent when it has none
 *     msgid: "Open",           // **null** for a block that is only comments
 *     plural: "Opens",         // absent unless it has a msgid_plural
 *     forms: ["Abrir"] }       // one per plural form
 *
 * The header is an ordinary entry whose msgid is `""`, so writing the file back
 * is one loop with no special case -- and so is reading `nplurals` out of it.
 *
 * It is published rather than kept for the IDE because the rule of this project
 * is that the IDE has no privileged API: reading a catalogue is a thing every
 * application can now do, and an application that wants to show how translated
 * it is has the same answer the editor does.
 */
static JSValue js_locale_read(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv)
{
    if (argc < 1 || !JS_IsString(argv[0]))
        return JS_ThrowTypeError(ctx, "Locale.Read(path) expects a path");

    const char *path = JS_ToCString(ctx, argv[0]);
    if (!path)
        return JS_EXCEPTION;

    JSValue out = JS_NewArray(ctx);
    bool    ok  = po_parse(path, ctx, &out);

    if (!ok) {
        JS_FreeValue(ctx, out);
        JSValue e = JS_ThrowTypeError(ctx, "Locale.Read: cannot read %s", path);
        JS_FreeCString(ctx, path);
        return e;
    }
    JS_FreeCString(ctx, path);
    return out;
}

/*
 * One property as text: 1 with `*out` set, 0 when it is absent (or null), and
 * -1 with the exception set when it is something else.
 *
 * **Strict, because a writer is where a wrong type becomes a wrong file.**  A
 * number in a `msgstr` would go through `JS_ToCString` as "5" and be written as
 * a translation nobody typed; naming the entry and the property is the
 * difference between a refusal and a catalogue with a hole in it.
 */
static int po_read_string(JSContext *ctx, JSValueConst entry, const char *key,
                          uint32_t index, char **out)
{
    *out = NULL;

    JSValue v = JS_GetPropertyStr(ctx, entry, key);
    if (JS_IsException(v))
        return -1;
    if (JS_IsUndefined(v) || JS_IsNull(v)) {
        JS_FreeValue(ctx, v);
        return 0;
    }
    if (!JS_IsString(v)) {
        JS_FreeValue(ctx, v);
        JS_ThrowTypeError(ctx,
            "Locale.Write: entry %u has a %s that is not text", index, key);
        return -1;
    }

    const char *s = JS_ToCString(ctx, v);
    JS_FreeValue(ctx, v);
    if (!s)
        return -1;

    *out = g_strdup(s);
    JS_FreeCString(ctx, s);
    return 1;
}

/* The same for a list of texts: absent is an empty list, and anything inside it
 * that is not text is refused with the index it is at. */
static bool po_read_strings(JSContext *ctx, JSValueConst entry, const char *key,
                            uint32_t index, GPtrArray **out)
{
    *out = NULL;

    JSValue v = JS_GetPropertyStr(ctx, entry, key);
    if (JS_IsException(v))
        return false;
    if (JS_IsUndefined(v) || JS_IsNull(v)) {
        JS_FreeValue(ctx, v);
        return true;
    }
    if (!JS_IsArray(v)) {
        JS_FreeValue(ctx, v);
        JS_ThrowTypeError(ctx,
            "Locale.Write: entry %u has a %s that is not a list", index, key);
        return false;
    }

    uint32_t n   = 0;
    JSValue  len = JS_GetPropertyStr(ctx, v, "length");
    if (JS_ToUint32(ctx, &n, len)) {
        JS_FreeValue(ctx, len);
        JS_FreeValue(ctx, v);
        return false;
    }
    JS_FreeValue(ctx, len);

    GPtrArray *a = g_ptr_array_new_with_free_func(g_free);

    for (uint32_t i = 0; i < n; i++) {
        JSValue item = JS_GetPropertyUint32(ctx, v, i);

        if (!JS_IsString(item)) {
            JS_FreeValue(ctx, item);
            JS_FreeValue(ctx, v);
            g_ptr_array_free(a, TRUE);
            JS_ThrowTypeError(ctx,
                "Locale.Write: entry %u has a %s[%u] that is not text",
                index, key, i);
            return false;
        }

        const char *s = JS_ToCString(ctx, item);
        JS_FreeValue(ctx, item);
        if (!s) {
            JS_FreeValue(ctx, v);
            g_ptr_array_free(a, TRUE);
            return false;
        }
        g_ptr_array_add(a, g_strdup(s));
        JS_FreeCString(ctx, s);
    }

    JS_FreeValue(ctx, v);
    *out = a;
    return true;
}

/*
 * One entry, as the file would have it.
 *
 * `msgid` null (or absent) is a block of comments and nothing else -- the `#~`
 * tail a merge leaves behind -- and the only case with no msgid line.  Comments
 * come before the flags because that is how the reader tells them apart: a `#,`
 * line is a flag and every other `#` is a comment, whichever order they arrived
 * in.
 */
static bool po_write_entry(JSContext *ctx, GString *out, JSValueConst entry,
                           uint32_t index)
{
    GPtrArray *comments = NULL, *flags = NULL, *forms = NULL;
    char      *ctxt = NULL, *msgid = NULL, *plural = NULL;
    bool       ok   = false;

    if (!JS_IsObject(entry) || JS_IsArray(entry)) {
        JS_ThrowTypeError(ctx, "Locale.Write: entry %u is not an entry", index);
        return false;
    }

    if (!po_read_strings(ctx, entry, "comments", index, &comments) ||
        !po_read_strings(ctx, entry, "flags",    index, &flags) ||
        !po_read_strings(ctx, entry, "forms",    index, &forms) ||
        po_read_string(ctx, entry, "ctxt",   index, &ctxt)   < 0 ||
        po_read_string(ctx, entry, "msgid",  index, &msgid)  < 0 ||
        po_read_string(ctx, entry, "plural", index, &plural) < 0)
        goto done;

    for (guint i = 0; comments && i < comments->len; i++)
        g_string_append_printf(out, "%s\n", (const char *)comments->pdata[i]);

    if (flags && flags->len) {
        g_string_append(out, "#, ");
        for (guint i = 0; i < flags->len; i++) {
            if (i)
                g_string_append(out, ", ");
            g_string_append(out, (const char *)flags->pdata[i]);
        }
        g_string_append_c(out, '\n');
    }

    if (msgid) {
        if (ctxt)
            po_line(out, "msgctxt", ctxt);
        po_line(out, "msgid", msgid);

        if (plural) {
            po_line(out, "msgid_plural", plural);
            guint n = (forms && forms->len) ? forms->len : 1;
            for (guint i = 0; i < n; i++) {
                char keyword[32];
                g_snprintf(keyword, sizeof keyword, "msgstr[%u]", i);
                po_line(out, keyword,
                        (forms && i < forms->len) ? forms->pdata[i] : "");
            }
        } else {
            po_line(out, "msgstr", (forms && forms->len) ? forms->pdata[0] : "");
        }
    }

    g_string_append_c(out, '\n');       /* a blank line between entries */
    ok = true;

 done:
    g_free(ctxt);
    g_free(msgid);
    g_free(plural);
    if (comments) g_ptr_array_free(comments, TRUE);
    if (flags)    g_ptr_array_free(flags, TRUE);
    if (forms)    g_ptr_array_free(forms, TRUE);
    return ok;
}

/*
 * Locale.Write(path, entries): a catalogue back, losing nothing.
 *
 * The inverse of `Locale.Read`, and the same promise from the other side:
 * whatever the reader kept has to come out again -- comments, flags, the `#~`
 * tail -- or an editor built on the pair destroys a translator's work the first
 * time it saves.  One loop and no special cases, the same way the reader is
 * one parse: the header is an ordinary entry whose msgid is `""`, and a block
 * that is only comments is one whose msgid is null.
 *
 * **The whole text is built before the file is touched**, so a refusal leaves
 * the catalogue exactly as it was, and the write itself is
 * `bta_graceful_fs_write` -- `g_file_set_contents`, a temporary and a rename,
 * the promise `File.Save` makes.
 */
static JSValue js_locale_write(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv)
{
    if (argc < 2 || !JS_IsString(argv[0]))
        return JS_ThrowTypeError(ctx,
            "Locale.Write(path, entries) expects a path and a list");

    if (!JS_IsArray(argv[1]))
        return JS_ThrowTypeError(ctx,
            "Locale.Write(path, entries) expects a list of entries");

    uint32_t n   = 0;
    JSValue  len = JS_GetPropertyStr(ctx, argv[1], "length");
    if (JS_ToUint32(ctx, &n, len)) {
        JS_FreeValue(ctx, len);
        return JS_EXCEPTION;
    }
    JS_FreeValue(ctx, len);

    const char *path = JS_ToCString(ctx, argv[0]);
    if (!path)
        return JS_EXCEPTION;

    GString *out = g_string_new(NULL);

    for (uint32_t i = 0; i < n; i++) {
        JSValue entry = JS_GetPropertyUint32(ctx, argv[1], i);
        bool    ok    = po_write_entry(ctx, out, entry, i);

        JS_FreeValue(ctx, entry);
        if (!ok) {
            g_string_free(out, TRUE);
            JS_FreeCString(ctx, path);
            return JS_EXCEPTION;
        }
    }

    /* One trailing newline, like every other file this runtime writes. */
    while (out->len > 0 && out->str[out->len - 1] == '\n')
        g_string_truncate(out, out->len - 1);
    g_string_append_c(out, '\n');

    GError *err = NULL;
    bool    ok  = bta_graceful_fs_write(path, out->str, (gssize)out->len, &err);

    g_string_free(out, TRUE);

    if (!ok) {
        JSValue e = JS_ThrowTypeError(ctx, "Locale.Write: cannot write %s: %s",
                                      path, bta_gerror_text(err));
        g_clear_error(&err);
        JS_FreeCString(ctx, path);
        return e;
    }

    JS_FreeCString(ctx, path);
    return JS_UNDEFINED;
}

static JSValue js_locale_get_current(JSContext *ctx, JSValueConst this_val)
{
    return JS_NewString(ctx, L.language ? L.language : "");
}

/*
 * Assigning reloads the catalogue -- and only affects what is built after it.
 *
 * A form already on screen keeps the text it was given: its widgets hold
 * strings, not references to a catalogue.  Saying so is better than pretending
 * otherwise, and an application that offers a language menu reopens its window.
 */
static JSValue js_locale_set_current(JSContext *ctx, JSValueConst this_val,
                                     JSValueConst val)
{
    const char *lang = JS_ToCString(ctx, val);
    if (!lang)
        return JS_EXCEPTION;

    bool ok = catalogue_use(lang);
    if (!ok && *lang) {
        JSValue e = JS_ThrowTypeError(ctx,
            "Locale.Current: no po/%s.po in this project", lang);
        JS_FreeCString(ctx, lang);
        return e;
    }
    JS_FreeCString(ctx, lang);
    return JS_UNDEFINED;
}

/* g_ptr_array_sort hands the comparator the *slots*, not what is in them. */
static int name_cmp(const void *a, const void *b)
{
    return g_strcmp0(*(const char *const *)a, *(const char *const *)b);
}

/* Every catalogue the project ships, sorted -- what a language menu is built
 * from.  The names are the file names, which are the locales they are for. */
static JSValue js_locale_get_available(JSContext *ctx, JSValueConst this_val)
{
    JSValue out = JS_NewArray(ctx);
    if (!L.dirs)
        return out;

    GPtrArray *names = g_ptr_array_new_with_free_func(g_free);

    /* The union over the project's and its libraries': a language menu offers
     * what the application can *say*, and a string translated only by a library
     * is still translated. Listed once, however many files have it. */
    for (guint i = 0; i < L.dirs->len; i++) {
        GDir *d = g_dir_open(g_ptr_array_index(L.dirs, i), 0, NULL);
        if (!d)
            continue;

        const char *name;
        while ((name = g_dir_read_name(d))) {
            if (!g_str_has_suffix(name, ".po"))
                continue;

            char *bare = g_strndup(name, strlen(name) - 3);
            bool  had  = false;

            for (guint j = 0; j < names->len && !had; j++)
                had = g_str_equal(bare, g_ptr_array_index(names, j));
            if (had) g_free(bare);
            else     g_ptr_array_add(names, bare);
        }
        g_dir_close(d);
    }

    g_ptr_array_sort(names, name_cmp);
    for (guint i = 0; i < names->len; i++)
        JS_SetPropertyUint32(ctx, out, i, JS_NewString(ctx, names->pdata[i]));
    g_ptr_array_free(names, TRUE);
    return out;
}

/* ------------------------------------------------------------------------
 * Number and Date -- how the *desktop* spells a value, which is not the same
 * question as which catalogue the project is showing.
 *
 * **The two are deliberately different sources**, and that is the one thing to
 * know before reading further.  `Locale.Current` picks the `.po` a project's
 * prose comes from; these two follow the C locale, which is the desktop's own
 * `LANG`.  A Spanish speaker on a German desktop wants Spanish words and German
 * numbers -- those are two settings because they are two decisions, and it is
 * the same reason `Application.DecorationLayout` reads the desktop's answer
 * rather than one of ours, and the same reason `File.Info`'s `Type` is a content
 * type instead of GIO's description: what the desktop translates is not this
 * runtime's to overrule.
 *
 * This is also the first place in the runtime that *wants* the locale's
 * spelling.  Everywhere else it was a hazard to be shut out -- CSS written with
 * `g_ascii_formatd` because `%g` says "11,5" here and CSS cannot parse it, the
 * Plural-Forms digits read one at a time because a catalogue header is not the
 * desktop's to spell.  The rule those two follow is worth stating once: **machine
 * text is always the C locale, human text is the desktop's**, and these two are
 * the human side.
 * ---------------------------------------------------------------------- */

/* Refused rather than printed: `Locale.Number(0/0)` is a bug in the caller, and
 * "nan" in a label says nothing to whoever reads it.  The same bargain
 * Field.Number makes. */
static bool locale_finite(JSContext *ctx, JSValueConst v, const char *who,
                          double *out)
{
    if (JS_ToFloat64(ctx, out, v) < 0)
        return false;
    if (!isfinite(*out)) {
        JS_ThrowRangeError(ctx, "%s: %s is not a number that can be written",
                           who, isnan(*out) ? "NaN" : "an infinity");
        return false;
    }
    return true;
}

/*
 * The fewest decimals that still say exactly this number, up to six.
 *
 * What `Locale.Number(x)` means with no second argument: 3 is "3" and not
 * "3,00", and 19.99 is "19,99" and not "19,990000".  Capped because a double
 * carries about seventeen digits and nobody reading a form wants them -- a value
 * that needs more says so by asking for them.
 */
#define LOCALE_MAX_DECIMALS 6

/* What a shown value may carry, which is the Decimal ceiling: past it there is
 * no value to show, only a rounding nobody asked for. */
#define DEC_SHOWN_MAX 9

static int locale_decimals_for(double value)
{
    /* Wide enough for %.6f of any double, which is 320-odd characters at the
     * top of the range. */
    char buf[512];

    for (int d = 0; d < LOCALE_MAX_DECIMALS; d++) {
        char format[8];
        g_snprintf(format, sizeof format, "%%.%df", d);

        /*
         * g_ascii_formatd and not g_strdup_printf, and this is the trap the note
         * above is about -- walked into while writing it.  With the desktop's
         * locale in force `%.2f` of 19.99 writes "19,99", which g_ascii_strtod
         * reads as 19, so nothing ever round-tripped and every value came back
         * with six decimals.  **The comparison is machine text**: both halves
         * have to be spelled the C way.
         */
        g_ascii_formatd(buf, sizeof buf, format, value);
        if (g_ascii_strtod(buf, NULL) == value)
            return d;
    }
    return LOCALE_MAX_DECIMALS;
}

/*
 * A run of digits, prepended into `out` grouped from the right.
 *
 * The grouping follows `localeconv`'s rule and not a guess of three: the rule is
 * a list, and its last entry repeats, which is how India groups the first three
 * digits and then by twos.  A `CHAR_MAX` in it means *stop grouping here*.
 *
 * A function of its own because two callers group: an exact value's digits
 * (`locale_group`) and a double already written out by `printf` (Windows, where
 * the `%'` flag does not exist -- see `locale_group_double`).
 */
static void locale_group_run(GString *out, const char *digits, size_t n)
{
    struct lconv *lc   = localeconv();
    const char   *sep  = lc->thousands_sep;
    const char   *rule = lc->grouping;

    size_t      left = n;
    int         step = rule && *rule && *rule != CHAR_MAX ? *rule : 0;
    const char *r    = rule;

    while (left > 0) {
        size_t take = (step > 0 && (size_t)step < left) ? (size_t)step : left;

        g_string_prepend_len(out, digits + (left - take), take);
        left -= take;

        if (left > 0 && sep && *sep)
            g_string_prepend(out, sep);

        /* The next entry of the rule, and the last one repeats forever. */
        if (step > 0 && r && *r) {
            if (*(r + 1) && *(r + 1) != CHAR_MAX)
                r++;
            step = (*r == CHAR_MAX) ? 0 : *r;
        }
    }
}

/*
 * A run of digits with the locale's separators put in, and no double anywhere.
 *
 * `units` and `scale` are a decimal's own -- 1999 and 2 for 19.99 -- so this is
 * how an exact value reaches a label without being converted to floating point
 * on the way, which would be the one place the exactness could still be lost.
 */
static char *locale_group_opt(int64_t units, int scale, bool group)
{
    struct lconv *lc    = localeconv();
    const char   *point = lc->decimal_point[0] ? lc->decimal_point : ".";

    bool neg = units < 0;
    /* On the absolute value, and via a string so INT64_MIN has nowhere to
     * overflow: negating it is undefined and this is the one value that would. */
    char *digits = g_strdup_printf("%" PRId64, units);
    const char *all = digits + (neg ? 1 : 0);
    size_t      n   = strlen(all);

    /* Pad so there are at least `scale` decimals plus one whole digit. */
    GString *whole = g_string_new(NULL);
    GString *frac  = g_string_new(NULL);

    if ((int)n <= scale) {
        g_string_append(whole, "0");
        for (int i = 0; i < scale - (int)n; i++)
            g_string_append_c(frac, '0');
        g_string_append(frac, all);
    } else {
        g_string_append_len(whole, all, n - scale);
        g_string_append(frac, all + (n - scale));
    }

    GString *out = g_string_new(NULL);

    if (group)
        locale_group_run(out, whole->str, whole->len);
    else
        g_string_append_len(out, whole->str, whole->len);

    if (scale > 0) {
        g_string_append(out, point);
        g_string_append(out, frac->str);
    }
    if (neg)
        g_string_prepend(out, "-");

    g_string_free(whole, TRUE);
    g_string_free(frac, TRUE);
    g_free(digits);
    return g_string_free(out, FALSE);
}

/* ------------------------------------------------- numbers, one way and back
 *
 * The one place a number becomes text and text becomes a number, because three
 * callers need the same answer: `Locale.Number`/`Locale.Currency`, the
 * `DecimalBox` that shows a value and parses what was typed, and any label or
 * report that formats the same amount.  See `BtaNumberFmt` in bta.h for what a
 * format may say.
 */
#ifdef G_OS_WIN32
static char *locale_group_double(double value, int decimals);
#endif

void bta_number_fmt_default(BtaNumberFmt *f)
{
    f->places        = -1;
    f->group         = true;
    f->prefix        = NULL;
    f->suffix        = NULL;
    f->currency      = false;
    f->symbol        = NULL;
    f->symbol_before = false;
    f->symbol_space  = false;
}

/* The symbol, its side and its gap: an override wins, then the currency's, and
 * neither is a symbol at all when the locale has none. */
static const char *number_symbol(const BtaNumberFmt *f, bool *before, bool *space)
{
    struct lconv *lc = localeconv();

    *before = false;
    *space  = false;

    if (f->symbol && *f->symbol) {
        *before = f->symbol_before;
        *space  = f->symbol_space;
        return f->symbol;
    }
    if (f->currency && lc->currency_symbol && *lc->currency_symbol) {
        *before = lc->p_cs_precedes == 1;
        *space  = lc->p_sep_by_space == 1;
        return lc->currency_symbol;
    }
    return NULL;
}

/*
 * Where this desktop writes the minus of an amount of money, in POSIX's own
 * numbers: 0 parentheses around it all, 1 before the symbol and the amount, 2
 * after them, 3 just before the symbol, 4 just after it.  Argentina and the
 * United States are 1 (`-$ 5,00`, `-$5.00`), the Netherlands 4 (`€ -5,00`),
 * Hong Kong 0.  A locale that does not say is 1.
 */
static int money_sign_place(void)
{
    int at = localeconv()->n_sign_posn;

    return at >= 0 && at <= 4 ? at : 1;
}

char *bta_locale_format_number(JSContext *ctx, JSValueConst v, const BtaNumberFmt *f)
{
    struct lconv *lc    = localeconv();
    bool          money = f->currency && !(f->symbol && *f->symbol);

    /* What the currency's own places are, when the format does not say.  The
     * same CHAR_MAX-is-no-answer reading `Locale.Currency` has always made. */
    int want = f->places;
    if (want < 0 && money) {
        want = lc->frac_digits;
        if (want == CHAR_MAX || want < 0 || want > DEC_SHOWN_MAX)
            want = 2;
    }

    int64_t units = 0;
    int     scale = 0;
    int     held  = bta_decimal_parts(ctx, v, want, &units, &scale);

    if (held < 0)
        return NULL;

    char *amount;
    bool  negative = false;

    if (held > 0) {
        /* A Decimal: its own digits, never a double -- the one place the
         * exactness could still be dropped. */
        amount = locale_group_opt(units, scale, f->group);
    } else {
        double value = 0;
        if (!locale_finite(ctx, v, "Locale.Number", &value))
            return NULL;

        int decimals = want >= 0 ? want : locale_decimals_for(value);

        /* The magnitude alone, and the sign is put in below: UCRT's `%f`
         * spelled a negative number `5-`, and money has a place of its own. */
        negative = value < 0;
        value    = fabs(value);
#ifdef G_OS_WIN32
        amount = f->group ? locale_group_double(value, decimals)
                          : g_strdup_printf("%.*f", decimals, value);
#else
        amount = f->group ? g_strdup_printf("%'.*f", decimals, value)
                          : g_strdup_printf("%.*f", decimals, value);
#endif
    }

    bool        before = false, space = false;
    const char *symbol = number_symbol(f, &before, &space);
    GString    *out    = g_string_new(NULL);
    const char *digits = amount;

    if (*digits == '-') {
        negative = true;
        digits++;
    }
    /* `-0.004` at two places is zero, and zero has no sign. */
    if (!strpbrk(digits, "123456789"))
        negative = false;

    /* With no symbol the sign is the number's, against its digits. */
    int  at      = !negative ? -1 : symbol ? money_sign_place() : 4;
    bool leading = !symbol || before;

    if (f->prefix)
        g_string_append(out, f->prefix);
    if (at == 0)
        g_string_append_c(out, '(');
    else if (at == 1 || (at == 3 && leading))
        g_string_append_c(out, '-');
    if (symbol && before) {
        g_string_append(out, symbol);
        if (space)
            g_string_append_c(out, ' ');
    }
    if (at == 4 && leading)
        g_string_append_c(out, '-');
    g_string_append(out, digits);
    if (symbol && !before) {
        if (space)
            g_string_append_c(out, ' ');
        if (at == 3)
            g_string_append_c(out, '-');
        g_string_append(out, symbol);
        if (at == 4)
            g_string_append_c(out, '-');
    }
    if (at == 0)
        g_string_append_c(out, ')');
    else if (at == 2)
        g_string_append_c(out, '-');
    if (f->suffix)
        g_string_append(out, f->suffix);

    g_free(amount);
    return g_string_free(out, FALSE);
}

static char *str_without(const char *s, const char *what)
{
    GString *out = g_string_new(NULL);

    for (const char *p = s; *p; ) {
        if (strncmp(p, what, strlen(what)) == 0) {
            p += strlen(what);
            continue;
        }
        g_string_append_c(out, *p++);
    }
    return g_string_free(out, FALSE);
}

/*
 * The whole part of a number with its separators taken out, or NULL when they
 * are not where this locale puts them.  Where that is, is asked of what writes
 * them: India groups by three and then by twos.  And nothing grouped starts
 * with a zero, so `0.500` is a half and not five hundred.
 */
static char *locale_ungroup(const char *whole, const char *sep)
{
    char *digits = str_without(whole, sep);
    char *found  = NULL;

    if (*digits && strspn(digits, "0123456789") == strlen(digits) && *digits != '0') {
        GString *written = g_string_new(NULL);

        locale_group_run(written, digits, strlen(digits));
        if (!strcmp(written->str, whole))
            found = g_steal_pointer(&digits);
        g_string_free(written, TRUE);
    }
    g_free(digits);
    return found;
}

/*
 * What stands outside the digits, taken off when it is there: the prefix, the
 * currency's symbol, the suffix.  **None is required**: a person who clears a
 * field of money types the amount and not the `$`, and asking for it threw the
 * amount away.
 */
static bool strip_front(const char **start, size_t *len, const char *what)
{
    size_t n = what ? strlen(what) : 0;

    if (!n || *len < n || strncmp(*start, what, n) != 0)
        return false;

    *start += n;
    *len   -= n;
    while (*len > 0 && g_ascii_isspace(**start)) {
        (*start)++;
        (*len)--;
    }
    return true;
}

static void strip_back(const char *start, size_t *len, const char *what)
{
    size_t n = what ? strlen(what) : 0;

    if (!n || *len < n || strncmp(start + *len - n, what, n) != 0)
        return;

    *len -= n;
    while (*len > 0 && g_ascii_isspace(start[*len - 1]))
        (*len)--;
}

/* A sign here, which is one more of those seen: `-$ 5` and `$ -5` are the same
 * amount, and `-$ -5` is none. */
static void strip_sign(const char **start, size_t *len, int *seen, bool *minus)
{
    if (*len > 0 && (**start == '-' || **start == '+')) {
        *minus = **start == '-';
        (*start)++;
        (*len)--;
        (*seen)++;
    }
}

/* The same at the other end, where an amount of money may carry it: `$ 5-`. */
static void strip_back_sign(const char *start, size_t *len, int *seen, bool *minus)
{
    if (*len > 0 && start[*len - 1] == '-') {
        *minus = true;
        (*len)--;
        (*seen)++;
        while (*len > 0 && g_ascii_isspace(start[*len - 1]))
            (*len)--;
    }
}

bool bta_locale_parse_number(const char *text, const BtaNumberFmt *f,
                             int64_t *units, int *scale)
{
    if (!text)
        return false;

    while (g_ascii_isspace(*text))
        text++;

    const char *start = text;
    size_t      len   = strlen(text);

    while (len > 0 && g_ascii_isspace(start[len - 1]))
        len--;

    /* The affixes are the outside, so they come off first -- and the symbol
     * sits inside them, where the formatter put it. */
    int         signs  = 0;
    bool        minus  = false, before = false, space = false;
    const char *symbol = number_symbol(f, &before, &space);

    strip_back(start, &len, f->suffix);
    bool prefixed = strip_front(&start, &len, f->prefix);

    /* Money is read with its minus in any of the places a desktop writes one. */
    if (symbol && len > 1 && *start == '(' && start[len - 1] == ')') {
        start++;
        len -= 2;
        minus = true;
        signs++;
    }
    strip_sign(&start, &len, &signs, &minus);
    if (!prefixed && strip_front(&start, &len, f->prefix))
        strip_sign(&start, &len, &signs, &minus);
    if (before && strip_front(&start, &len, symbol))
        strip_sign(&start, &len, &signs, &minus);
    if (symbol)
        strip_back_sign(start, &len, &signs, &minus);
    if (!before) {
        strip_back(start, &len, symbol);
        if (symbol)
            strip_back_sign(start, &len, &signs, &minus);
    }

    /* A digit or a decimal point from here on, whatever was taken off. */
    if (signs > 1 || len == 0 || *start == '-' || *start == '+')
        return false;

    char *body = g_strdup_printf("%s%.*s", minus ? "-" : "", (int)len, start);

    struct lconv *lc    = localeconv();
    const char   *point = lc->decimal_point[0] ? lc->decimal_point : ".";
    const char   *sep   = lc->thousands_sep ? lc->thousands_sep : "";

    char *flat = NULL;

    if (*sep && strcmp(sep, point) != 0 && strstr(body, sep)) {
        const char *digits = body + (minus ? 1 : 0);
        const char *at     = strstr(digits, point);
        char       *whole  = at ? g_strndup(digits, (gsize)(at - digits))
                                : g_strdup(digits);
        char       *plain  = locale_ungroup(whole, sep);

        g_free(whole);
        if (plain && !(at && strstr(at, sep))) {
            flat = g_strconcat(minus ? "-" : "", plain, at ? at : "", NULL);
        } else if (at) {
            /* Both signs and not in their places: `1,234.56` where the comma is
             * the point. It read as 1.23456, a thousandth of what was typed. */
            g_free(plain);
            g_free(body);
            return false;
        }
        /* With no point, a separator out of place is a decimal point typed the
         * foreign way: `12.5`, which is what a hand does. */
        g_free(plain);
    }

    bool ok = bta_decimal_from_text(flat ? flat : body, units, scale);

    g_free(flat);
    g_free(body);
    return ok;
}

#ifdef G_OS_WIN32
/*
 * The same grouping for a double, by hand: `%'.*f` is a POSIX extension that
 * UCRT's printf does not implement, and it would come out with no separators
 * at all -- or, worse, with a stray character where the flag was.
 *
 * The digits come from `printf`, which takes the locale's decimal point from
 * `setlocale` the ordinary way; the separators are the only part put in here,
 * by the same rule `locale_group_run` follows.
 */
static char *locale_group_double(double value, int decimals)
{
    struct lconv *lc    = localeconv();
    const char   *point = lc->decimal_point[0] ? lc->decimal_point : ".";

    char   *plain = g_strdup_printf("%.*f", decimals, value);
    char   *at    = strstr(plain, point);
    size_t  whole = at ? (size_t)(at - plain) : strlen(plain);
    size_t  skip  = plain[0] == '-' ? 1 : 0;

    GString *out = g_string_new(NULL);

    if (skip)
        g_string_append_c(out, '-');
    locale_group_run(out, plain + skip, whole - skip);
    if (at)
        g_string_append(out, at);       /* the point and what follows it */

    g_free(plain);
    return g_string_free(out, FALSE);
}
#endif

/*
 * Locale.Number(value, [decimals]) -- grouped, with the desktop's separators.
 *
 * The grouping is `%'` from POSIX, which reads `localeconv`'s `grouping` rule
 * rather than assuming three: some locales group by four, and India groups the
 * first three and then by twos.  Which is the whole reason not to insert
 * separators by hand.
 */
/*
 * The second argument of `Locale.Number`/`Currency`/`Parse`: a number of
 * places, as it has always been, or an object that says more.  The strings it
 * reads are owned here because a `BtaNumberFmt` borrows them.
 */
typedef struct {
    BtaNumberFmt fmt;
    char        *prefix;
    char        *suffix;
    char        *symbol;
} LocaleNumOpts;

static void locale_opts_free(LocaleNumOpts *o)
{
    g_free(o->prefix);
    g_free(o->suffix);
    g_free(o->symbol);
}

static bool locale_opts_places(JSContext *ctx, JSValueConst v, const char *who,
                               int *out)
{
    int32_t asked = 0;

    if (!bta_to_int(ctx, v, who, &asked))
        return false;
    if (asked < 0 || asked > DEC_SHOWN_MAX) {
        JS_ThrowRangeError(ctx, "%s: %d decimals is not between 0 and %d",
                           who, asked, DEC_SHOWN_MAX);
        return false;
    }
    *out = asked;
    return true;
}

static bool locale_opts(JSContext *ctx, JSValueConst v, const char *who,
                        const char *member, LocaleNumOpts *o)
{
    bta_number_fmt_default(&o->fmt);

    /* Owned by this struct and freed by `locale_opts_free` on every path, so
     * they start empty and not as whatever the stack had. */
    o->prefix = o->suffix = o->symbol = NULL;

    if (JS_IsUndefined(v) || JS_IsNull(v))
        return true;

    if (!JS_IsObject(v) || JS_IsArray(v) || JS_IsFunction(ctx, v))
        return locale_opts_places(ctx, v, who, &o->fmt.places);

    if (!bta_options_refuse(ctx, v, "Locale", member))
        return false;

    JSValue p = JS_GetPropertyStr(ctx, v, "Decimals");
    if (!JS_IsUndefined(p) && !JS_IsNull(p) &&
        !locale_opts_places(ctx, p, who, &o->fmt.places)) {
        JS_FreeValue(ctx, p);
        return false;
    }
    JS_FreeValue(ctx, p);

    JSValue g = JS_GetPropertyStr(ctx, v, "Group");
    if (!JS_IsUndefined(g))
        o->fmt.group = JS_ToBool(ctx, g) > 0;
    JS_FreeValue(ctx, g);

    JSValue c = JS_GetPropertyStr(ctx, v, "Currency");
    if (!JS_IsUndefined(c))
        o->fmt.currency = JS_ToBool(ctx, c) > 0;
    JS_FreeValue(ctx, c);

    const struct { const char *key; char **slot; const char **to; } names[] = {
        { "Prefix", &o->prefix, &o->fmt.prefix },
        { "Suffix", &o->suffix, &o->fmt.suffix },
        { "Symbol", &o->symbol, &o->fmt.symbol },
    };

    for (size_t i = 0; i < G_N_ELEMENTS(names); i++) {
        JSValue s = JS_GetPropertyStr(ctx, v, names[i].key);

        if (!JS_IsUndefined(s) && !JS_IsNull(s)) {
            const char *text = JS_ToCString(ctx, s);

            if (!text) {
                JS_FreeValue(ctx, s);
                return false;
            }
            *names[i].slot = g_strdup(text);
            *names[i].to   = *names[i].slot;
            JS_FreeCString(ctx, text);
        }
        JS_FreeValue(ctx, s);
    }

    /*
     * An override's side is the locale's unless told: a symbol for another
     * currency wants to be placed the way this desktop places one -- `US$` goes
     * before in Argentina, and the app does not have to know that.
     */
    struct lconv *lc = localeconv();
    bool          before = lc->p_cs_precedes == 1;
    bool          space  = lc->p_sep_by_space == 1;

    JSValue b = JS_GetPropertyStr(ctx, v, "Before");
    o->fmt.symbol_before = JS_IsUndefined(b) ? before : JS_ToBool(ctx, b) > 0;
    JS_FreeValue(ctx, b);

    JSValue sp = JS_GetPropertyStr(ctx, v, "Space");
    o->fmt.symbol_space = JS_IsUndefined(sp) ? space : JS_ToBool(ctx, sp) > 0;
    JS_FreeValue(ctx, sp);

    return true;
}

/*
 * Locale.Number(value, [decimals | options]) -- grouped, with the desktop's
 * separators.
 *
 * The grouping is `%'` from POSIX, which reads `localeconv`'s `grouping` rule
 * rather than assuming three: some locales group by four, and India groups the
 * first three and then by twos.  Which is the whole reason not to insert
 * separators by hand.
 *
 * The options object is the same one the `DecimalBox` keeps as its format:
 * `{ Decimals, Group, Prefix, Suffix }`.  A `Decimal` goes through its own
 * digits and never through a double, and an explicit `Decimals` rounds it --
 * showing a value at a fixed number of places is exactly where a rounding
 * decision belongs, which is what `Locale.Currency` has always done.
 */
static JSValue js_locale_number(JSContext *ctx, JSValueConst this_val,
                                int argc, JSValueConst *argv)
{
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "Locale.Number(value, [decimals]) needs a value");

    LocaleNumOpts o;

    if (!locale_opts(ctx, argc > 1 ? argv[1] : JS_UNDEFINED,
                     "Locale.Number", "Number", &o))
        return JS_EXCEPTION;

    char *shown = bta_locale_format_number(ctx, argv[0], &o.fmt);

    locale_opts_free(&o);
    if (!shown)
        return JS_EXCEPTION;

    JSValue out = JS_NewString(ctx, shown);

    g_free(shown);
    return out;
}

/*
 * What Locale.Date accepts, which is more than a Date on purpose.
 *
 * A `Field.Date` holds `"YYYY-MM-DD"` -- that is what a Record's date field *is*
 * -- so `Locale.Date(customer.Since)` is the call this exists for and a version
 * that only took a `Date` would miss its own customer.  A number is milliseconds
 * since the epoch, which is what a `Date` answers when asked for one.
 */
static GDateTime *locale_when(JSContext *ctx, JSValueConst v)
{
    if (JS_IsString(v)) {
        const char *text = JS_ToCString(ctx, v);
        if (!text)
            return NULL;

        /* Read a digit at a time, for the reason the Plural-Forms parser does:
         * a date in a file is not the desktop's to spell. */
        int n[3] = { 0, 0, 0 };
        int part = 0, digits = 0;
        bool ok = true;

        for (const char *p = text; *p && part < 3; p++) {
            if (g_ascii_isdigit(*p)) {
                n[part] = n[part] * 10 + (*p - '0');
                digits++;
            } else if (*p == '-' && digits > 0) {
                part++;
                digits = 0;
            } else {
                break;      /* a time may follow the date; the rest is ignored */
            }
        }
        if (part < 2 || n[0] == 0)
            ok = false;

        JS_FreeCString(ctx, text);
        if (!ok) {
            JS_ThrowRangeError(ctx, "Locale.Date: expected a Date, milliseconds, "
                                    "or a date as YYYY-MM-DD");
            return NULL;
        }
        /* Local midnight, which is what a date with no time means to whoever
         * wrote it down. */
        GDateTime *when = g_date_time_new_local(n[0], n[1], n[2], 0, 0, 0);
        if (!when)
            JS_ThrowRangeError(ctx, "Locale.Date: %d-%02d-%02d is not a date",
                               n[0], n[1], n[2]);
        return when;
    }

    /* A Date answers its time value when asked for a number, so this covers
     * both a Date object and a plain count of milliseconds. */
    double ms = 0;
    if (!locale_finite(ctx, v, "Locale.Date", &ms))
        return NULL;

    GDateTime *when = g_date_time_new_from_unix_local((gint64)(ms / 1000.0));
    if (!when)
        JS_ThrowRangeError(ctx, "Locale.Date: that is not a moment this can write");
    return when;
}

/*
 * A strftime pattern with its year widened to four digits: `%y` (and glibc's
 * `%Ey`/`%Oy`) becomes `%Y`. The pattern and not the output, because
 * replacing two digits in the text would have to guess which pair is the year.
 */
static char *widen_year(const char *pattern)
{
    GString *fmt = g_string_new(pattern);

    for (gsize i = 0; i + 1 < fmt->len; i++) {
        if (fmt->str[i] != '%')
            continue;
        if (fmt->str[i + 1] == '%') {   /* a literal percent, not a field */
            i++;
            continue;
        }
        gsize j = i + 1;
        if (fmt->str[j] == 'E' || fmt->str[j] == 'O')   /* glibc's modifiers */
            j++;
        if (j < fmt->len && fmt->str[j] == 'y')
            fmt->str[j] = 'Y';
    }
    return g_string_free(fmt, FALSE);
}

/*
 * The default date: the locale's own `%x` with the year spelled in four digits.
 *
 * `%x` is the one the desktop defines -- order, separators and all -- and on a
 * Spanish desktop glibc's is `%d/%m/%y`, so the first second of 1970 was
 * `31/12/69`: a date nobody reads twice without asking which century.  There
 * is no four-digit `%x`, so the **pattern** is asked for (`D_FMT`) and the year
 * field widened.
 *
 * On Windows this is only the fallback for a date Windows will not write (one
 * before 1601): `win_date_text` asks the user's regional format first. There
 * GLib's `%x` is not the system's at all -- with no `nl_langinfo`, GLib takes
 * it from its own catalogue, `glib20`'s translation of `%m/%d/%y` -- so that
 * pattern is the one widened.
 */
static char *locale_date_default(GDateTime *when)
{
#ifdef G_OS_WIN32
    const char *pattern = g_dpgettext2("glib20", "GDateTime", "%m/%d/%y");
#else
    const char *pattern = nl_langinfo(D_FMT);
#endif
    if (!pattern || !*pattern)
        return g_date_time_format(when, "%x");

    char *fmt   = widen_year(pattern);
    char *shown = g_date_time_format(when, fmt);
    g_free(fmt);

    /* A desktop that does not spell its own pattern answers `%x` as before. */
    return shown ? shown : g_date_time_format(when, "%x");
}

#ifdef G_OS_WIN32
/*
 * Which of Windows' locales writes the dates: the user's own regional format
 * -- what Settings > Time & language says, and what every other program on the
 * machine writes with -- unless the environment names one, the way `LC_TIME`
 * does on Linux: `LC_ALL`, then `LC_TIME`, then `LANG`. `C`, `POSIX` and
 * `C.UTF-8` are the invariant locale (`MM/dd/yyyy`, English names), which is
 * what a test or a script that wants a known answer asks for; `es_AR.UTF-8` is
 * `es-AR`. A name Windows does not know is the user's format, not a refusal.
 *
 * The answer is NULL for the user's own, or a name the caller frees.
 */
static gunichar2 *win_time_locale(void)
{
    const char *names[] = { "LC_ALL", "LC_TIME", "LANG" };
    const char *want    = NULL;

    for (unsigned i = 0; i < G_N_ELEMENTS(names) && !want; i++) {
        const char *v = g_getenv(names[i]);
        if (v && *v)
            want = v;
    }
    if (!want)
        return NULL;

    if (!strcmp(want, "C") || !strcmp(want, "POSIX") || !strncmp(want, "C.", 2))
        return g_new0(gunichar2, 1);            /* LOCALE_NAME_INVARIANT: "" */

    char *tag = g_strdup(want);
    tag[strcspn(tag, ".@")] = '\0';             /* es_AR.UTF-8@euro -> es_AR */
    g_strdelimit(tag, "_", '-');
    gunichar2 *wide = g_utf8_to_utf16(tag, -1, NULL, NULL, NULL);
    g_free(tag);

    if (wide && IsValidLocaleName((LPCWSTR)wide))
        return wide;
    g_free(wide);
    return NULL;
}

/* A Windows date picture with its year widened to four digits: a run of one or
 * two `y` outside the quoted text becomes `yyyy`, as `widen_year` does for a
 * strftime pattern. */
static gunichar2 *win_widen_year(const wchar_t *pic)
{
    GString *out    = g_string_new(NULL);
    gboolean quoted = FALSE;
    char    *utf8   = g_utf16_to_utf8((const gunichar2 *)pic, -1, NULL, NULL, NULL);

    for (const char *c = utf8 ? utf8 : ""; *c; ) {
        if (*c == '\'') {
            quoted = !quoted;
            g_string_append_c(out, *c++);
            continue;
        }
        if (!quoted && *c == 'y') {
            gsize run = strspn(c, "y");
            if (run < 4)
                g_string_append(out, "yyyy");
            else
                g_string_append_len(out, c, (gssize)run);
            c += run;
            continue;
        }
        g_string_append_c(out, *c++);
    }
    g_free(utf8);

    gunichar2 *wide = g_utf8_to_utf16(out->str, -1, NULL, NULL, NULL);
    g_string_free(out, TRUE);
    return wide;
}

/*
 * One of `Locale.Date`'s kinds, written by Windows in the user's regional
 * format -- or NULL, and the caller falls back to GLib.
 *
 * **GLib does not ask Windows.** With no `nl_langinfo`, its `%x`, `%A` and `%B`
 * come from its own catalogue: before the setup carried `glib20.mo` every date
 * was `11/22/26`, month first and two digits, in any language; with it, a
 * Spanish desktop read `22/11/26` and `Domingo` -- and neither looked at the
 * regional format the person had chosen. Linux asks glibc, which is the
 * desktop's `LC_TIME`; this is the same question asked of the system that
 * answers it here: the short-date picture (`LOCALE_SSHORTDATE`, year widened),
 * `dddd`, `MMMM` and the time format. `kind` is the index in `js_locale_date`'s
 * table: 0 Date, 1 Time, 2 DateTime, 4 Weekday, 5 Month.
 *
 * **Weekday and Month are the Gregorian calendar's names, whatever the user's
 * calendar is.** They exist to build a sentence around a day and a year the
 * program holds -- `Locale.Text("{0} {1} de {2} de {3}", weekday, day, month,
 * year)` -- and those are Gregorian (`Day`'s "YYYY-MM-DD"); a locale whose
 * default calendar is another (ar-SA's is the Hijri, Umm al-Qura) answered
 * `ربيع الأول` for 31 August, a month of a calendar the day and the year in
 * the sentence are not of. So they are asked of the locale's Gregorian
 * calendar (`GetCalendarInfoEx`, `CAL_GREGORIAN`). Date, Time and DateTime are
 * whole spellings of a moment and stay what Windows writes for the person's
 * calendar, as every other program on the machine does.
 */
static char *win_date_text(GDateTime *when, int kind)
{
    int year = g_date_time_get_year(when);
    if (year < 1601 || year > 30827)            /* SYSTEMTIME's range */
        return NULL;

    SYSTEMTIME st = { 0 };
    st.wYear      = (WORD)year;
    st.wMonth     = (WORD)g_date_time_get_month(when);
    st.wDay       = (WORD)g_date_time_get_day_of_month(when);
    st.wDayOfWeek = (WORD)(g_date_time_get_day_of_week(when) % 7);   /* 7 Sunday -> 0 */
    st.wHour      = (WORD)g_date_time_get_hour(when);
    st.wMinute    = (WORD)g_date_time_get_minute(when);
    st.wSecond    = (WORD)g_date_time_get_second(when);

    gunichar2 *loc  = win_time_locale();
    LPCWSTR    name = loc ? (LPCWSTR)loc : LOCALE_NAME_USER_DEFAULT;
    wchar_t    buf[256];
    int        n    = 0;
    char      *out  = NULL;

    switch (kind) {
    case 0: {
        wchar_t pic[128];
        if (GetLocaleInfoEx(name, LOCALE_SSHORTDATE, pic, G_N_ELEMENTS(pic)) > 0) {
            gunichar2 *wide = win_widen_year(pic);
            if (wide)
                n = GetDateFormatEx(name, 0, &st, (LPCWSTR)wide, buf,
                                    G_N_ELEMENTS(buf), NULL);
            g_free(wide);
        }
        break;
    }
    case 1:
        n = GetTimeFormatEx(name, 0, &st, NULL, buf, G_N_ELEMENTS(buf));
        break;
    case 2: {
        char *date = win_date_text(when, 0);
        char *time = date ? win_date_text(when, 1) : NULL;
        if (date && time)
            out = g_strconcat(date, " ", time, NULL);
        g_free(date);
        g_free(time);
        break;
    }
    case 4:
        /* Monday is CAL_SDAYNAME1, as GLib's day 1 is. */
        n = GetCalendarInfoEx(name, CAL_GREGORIAN, NULL,
                              CAL_SDAYNAME1 + (g_date_time_get_day_of_week(when) - 1),
                              buf, G_N_ELEMENTS(buf), NULL);
        if (n <= 0)
            n = GetDateFormatEx(name, 0, &st, L"dddd", buf, G_N_ELEMENTS(buf), NULL);
        break;
    case 5:
        n = GetCalendarInfoEx(name, CAL_GREGORIAN, NULL,
                              CAL_SMONTHNAME1 + (st.wMonth - 1),
                              buf, G_N_ELEMENTS(buf), NULL);
        if (n <= 0)
            n = GetDateFormatEx(name, 0, &st, L"MMMM", buf, G_N_ELEMENTS(buf), NULL);
        break;
    }

    if (n > 0)
        out = g_utf16_to_utf8((const gunichar2 *)buf, -1, NULL, NULL, NULL);
    g_free(loc);
    return out;
}
#endif

/*
 * Locale.Date(when, [format]) -- the desktop's own date, time, or both.
 *
 * Six names and no pattern language yet, and the whole spellings are exactly
 * the ones the locale itself defines: `%x` -- **with the year widened to four
 * digits**, see `locale_date_default` -- `%X`, `%c` and ISO 8601.  A "long
 * date" is not among them because glibc does not carry one -- assembling `%A
 * %d %B %Y` would read "lunes 31 agosto 2026" in Spanish, missing the
 * connector words a person writes, and inventing those per language is a
 * catalogue and not a format.  So it waits for the custom patterns, where it
 * belongs.
 */
static JSValue js_locale_date(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv)
{
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "Locale.Date(when, [format]) needs a date");

    /*
     * The formats the **locale itself** defines, and no others.  The first four
     * are whole spellings of a moment; the last two are single fields, and they
     * are here for the sentence a format cannot write.
     *
     * There is still no `"Long"`, for the reason written where this list used to
     * end at four: glibc carries no long-date pattern, and assembling `%A %d %B
     * %Y` reads *"lunes 31 agosto 2026"* in Spanish -- missing the connector
     * words a person writes, which differ per language and are a **catalogue**
     * and not a format.  `Weekday` and `Month` are the halves that let the
     * application write that sentence where it belongs:
     *
     *     Locale.Text("{0}, {1} {2} {3}", Locale.Date(d, "Weekday"), day,
     *                 Locale.Date(d, "Month"), year)
     *
     * -- whose msgid reads *"Sunday, 8 March 2026"* and whose `es.po` says
     * *"{0} {1} de {2} de {3}"*, reordering and adding the connectors that only
     * a translator knows about.  That is the same bargain `{0}` makes everywhere
     * else here, and it is why these two are fields rather than a fifth whole
     * spelling.
     */
    static const struct { const char *name, *fmt; } kinds[] = {
        /* The default: the locale's own pattern with a four-digit year, which
         * is `locale_date_default`'s and not a format string. */
        { "Date",     NULL },
        { "Time",     "%X" },
        { "DateTime", "%c" },
        { "ISO",      NULL },   /* not the locale's, which is the point of it */
        { "Weekday",  "%A" },   /* the day's name, for a sentence to be built of */
        { "Month",    "%B" },
    };

    int which = 0;
    if (argc > 1 && !JS_IsUndefined(argv[1]) && !JS_IsNull(argv[1])) {
        const char *asked = JS_ToCString(ctx, argv[1]);
        if (!asked)
            return JS_EXCEPTION;

        which = -1;
        for (unsigned i = 0; i < G_N_ELEMENTS(kinds); i++)
            if (g_str_equal(asked, kinds[i].name))
                which = (int)i;

        if (which < 0) {
            JSValue e = JS_ThrowRangeError(ctx,
                "Locale.Date: '%s' is not one of Date, Time, DateTime, ISO, "
                "Weekday, Month",
                asked);
            JS_FreeCString(ctx, asked);
            return e;
        }
        JS_FreeCString(ctx, asked);
    }

    GDateTime *when = locale_when(ctx, argv[0]);
    if (!when)
        return JS_EXCEPTION;

    char *shown = NULL;
#ifdef G_OS_WIN32
    /* Windows writes its own dates in the user's regional format; GLib is the
     * fallback for what it will not write. ISO is nobody's locale. */
    if (which != 3)
        shown = win_date_text(when, which);
#endif
    if (!shown)
        shown = which == 0
              ? locale_date_default(when)
              : (kinds[which].fmt ? g_date_time_format(when, kinds[which].fmt)
                                  : g_date_time_format_iso8601(when));
    g_date_time_unref(when);

    /* A format the locale does not define comes back NULL -- `%r` does, on a
     * desktop with no 12-hour clock -- so it is answered rather than crashed on,
     * even though none of the four above has ever done it. */
    if (!shown)
        return JS_ThrowPlainError(ctx,
            "Locale.Date: this desktop does not spell %s", kinds[which].name);

    JSValue out = JS_NewString(ctx, shown);
    g_free(shown);
    return out;
}

/*
 * Locale.Currency(value, [decimals]) -- money, spelled the way this desktop
 * spells money.
 *
 * `localeconv` knows all four things that differ and that nobody guesses right:
 * the symbol, how many places the currency uses, **which side the symbol goes
 * on**, and whether a space separates it.  Argentina writes `$ 1.234,56`,
 * Germany `1.234,56 EUR`, the United States `$1,234.56`; a program that
 * concatenated a symbol would be wrong in two of the three.  And the minus has
 * a place of its own (`money_sign_place`): `-$ 1.234,56`, not `$ -1.234,56`.
 *
 * The places default to the currency's own -- two nearly everywhere, zero for
 * yen, three for the dinar -- which is `frac_digits`, and is the number an
 * amount should be rounded to before it is anybody's total.
 *
 * A Decimal goes through its digits and never through a double.  Which is the
 * point of the pair: `Decimal` keeps the arithmetic exact and this keeps the
 * showing exact.
 */
static JSValue js_locale_currency(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv)
{
    if (argc < 1)
        return JS_ThrowTypeError(ctx,
            "Locale.Currency(value, [decimals]) needs a value");

    LocaleNumOpts o;

    if (!locale_opts(ctx, argc > 1 ? argv[1] : JS_UNDEFINED,
                     "Locale.Currency", "Currency", &o))
        return JS_EXCEPTION;

    /*
     * A currency by default, and **an override makes it another one**: the
     * symbol is the app's and the side it goes on is still this desktop's, which
     * is the whole of what a finance app handling several currencies needs --
     * `{ Symbol: "US$" }` is `US$ 1.234,56` here and `$1,234.56` there without
     * the program knowing either rule.
     */
    o.fmt.currency = true;

    char *shown = bta_locale_format_number(ctx, argv[0], &o.fmt);

    locale_opts_free(&o);
    if (!shown)
        return JS_EXCEPTION;

    JSValue out = JS_NewString(ctx, shown);

    g_free(shown);
    return out;
}

/*
 * Locale.Parse(text, [options]) -- the way back, or `null`.
 *
 * What a field that takes a number needs and had no word for: the same affixes
 * and the same locale rules `Locale.Number` writes with, read backwards.  It
 * answers a `Decimal` and never a double, and **`null` rather than a throw**
 * when the text is not a number -- a field being typed into is not an error,
 * and the caller decides what an empty or half-typed entry means.
 *
 *     Locale.Parse("1.234,56")                       // → 1234.56
 *     Locale.Parse("12,5 kg", { Suffix: " kg" })     // → 12.5
 *     Locale.Parse("US$ 1.234,56", { Symbol: "US$" })// → 1234.56
 */
static JSValue js_locale_parse(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv)
{
    if (argc < 1 || !JS_IsString(argv[0]))
        return JS_ThrowTypeError(ctx, "Locale.Parse(text, [options]) needs text");

    LocaleNumOpts o;

    if (!locale_opts(ctx, argc > 1 ? argv[1] : JS_UNDEFINED,
                     "Locale.Parse", "Parse", &o))
        return JS_EXCEPTION;

    const char *text = JS_ToCString(ctx, argv[0]);
    if (!text) {
        locale_opts_free(&o);
        return JS_EXCEPTION;
    }

    int64_t units = 0;
    int     scale = 0;
    bool    ok    = bta_locale_parse_number(text, &o.fmt, &units, &scale);

    JS_FreeCString(ctx, text);
    locale_opts_free(&o);

    return ok ? bta_decimal_new(ctx, units, scale) : JS_NULL;
}

/*
 * The character this desktop writes a decimal with.
 *
 * Which a program needs the moment it lets somebody *type* a number rather than
 * only showing one: an entry being built up -- "3," on its way to "3,5" -- is
 * not a number yet and cannot be formatted, so the field has to write the
 * separator itself.  The calculator example is the case that asked for it.
 *
 * A character and not a rule: grouping is `Locale.Number`'s business, and
 * handing out the thousands separator too would invite somebody to assemble a
 * number by hand and get India wrong.
 */
static JSValue js_locale_get_point(JSContext *ctx, JSValueConst this_val)
{
    struct lconv *lc = localeconv();

    return JS_NewString(ctx, lc->decimal_point[0] ? lc->decimal_point : ".");
}


/* ------------------------------------------------------- ordering and finding
 *
 * The two things a list of names needs and that the language underneath cannot
 * do: put them in order, and find one that was typed without its accents.
 *
 * `localeCompare` is installed -- it is a method of `String` and nothing took it
 * away -- and on this engine it is `strcmp` wearing the name.  QuickJS is built
 * without ICU, so there is no `Intl` and the fallback is a codepoint compare,
 * which is not an approximation of alphabetical order but a different order:
 *
 *     ["Zapata", "Álvarez", "Ñandú"].sort()   ->  Zapata, Álvarez, Ñandú
 *
 * Every accented word in the language this file is commented in sorts after Z,
 * silently, on a machine where the desktop and `Locale.Number` and `Locale.Date`
 * are all already speaking Spanish.  So this is the same bargain the rest of this
 * module makes: the answer is the desktop's, read from the C locale that
 * `setlocale(LC_ALL, "")` at startup already put in place.
 */

/*
 * The key `text` sorts by, to be compared byte by byte, or NULL when it is not
 * UTF-8.
 *
 * **Kept, because a sort asks about the same names over and over**: 50 000 of
 * them are 836 000 comparisons, and `g_utf8_collate` normalises both sides of
 * each. A slot per hash and the newest text wins it, so what is kept has a
 * ceiling whatever the list is.
 *
 * Every text is ordered by its key, the long ones that are not kept too: an
 * order that used the key for some and `g_utf8_collate` for others would be
 * two, and `sort` needs one. `held` is a key the caller is still reading, whose
 * slot is not to be taken. What is not kept is put in `own`, to be freed.
 */
static const char *collate_key(const char *text, const char *held, char **own)
{
    LocaleState *s   = locale_state();
    size_t       len = strlen(text);
    Collated    *at  = NULL;

    if (len <= COLLATED_BYTES) {
        if (!s->collated)
            s->collated = g_new0(Collated, COLLATED_SLOTS);

        guint h = g_str_hash(text);

        at = &s->collated[(h ^ (h >> 12)) & (COLLATED_SLOTS - 1)];
        if (at->text && strcmp(at->text, text) == 0)
            return at->key;
    }
    if (!g_utf8_validate(text, (gssize)len, NULL))
        return NULL;

    char *key = g_utf8_collate_key(text, (gssize)len);

    if (!at || (held && at->key == held))
        return *own = key;
    g_free(at->text);
    g_free(at->key);
    at->text = g_strndup(text, len);
    at->key  = key;
    return key;
}

/*
 * The order of `Locale.Compare` and of `COLLATE LOCALE`, which is one function
 * because the two promise to agree.
 *
 * By the keys, and not `g_utf8_collate` for what is asked once: glib documents
 * them as one order and glibc's `strcoll` and `strxfrm` differ on some 20 of
 * 400 000 random pairs ("中1" and "中1.", where the key puts the shorter first).
 *
 * A lone surrogate survives a round trip through a JS string and is not UTF-8 on
 * the way out; `g_utf8_collate_key` says nothing about what it does with one.
 * Falling back to a byte compare answers something rather than nothing.
 */
int bta_locale_collate(const char *a, const char *b)
{
    char       *own_a = NULL, *own_b = NULL;
    const char *key_a = collate_key(a, NULL, &own_a);
    const char *key_b = key_a ? collate_key(b, key_a, &own_b) : NULL;
    int         r     = key_b ? strcmp(key_a, key_b) : strcmp(a, b);

    g_free(own_a);
    g_free(own_b);
    return r < 0 ? -1 : r > 0 ? 1 : 0;
}

/*
 * Locale.Compare(a, b) -- -1, 0 or 1, in this desktop's own order.
 *
 * Shaped to be handed straight to `sort`, because that is where it is needed:
 *
 *     names.sort(Locale.Compare)
 *     rows.sort((a, b) => Locale.Compare(a.Name, b.Name))
 *
 * Normalised to the three values rather than passing `strcoll`'s number through.
 * `sort` only reads the sign, but a comparison is also written into an `if`, and
 * a function that answered 2 on one machine and 34 on another would invite a
 * test that pinned the wrong one.
 *
 * `TableView.SortBy` has collated since it was written -- `g_utf8_collate`, in
 * bta_table.c -- which is exactly what made this gap hard to see: the widget that
 * sorts its own rows was right, and every list a program sorted by hand was
 * wrong.  Including the IDE's project tree, which sorted its files with
 * `localeCompare`.
 */
static JSValue js_locale_compare(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv)
{
    if (argc < 2)
        return JS_ThrowTypeError(ctx, "Locale.Compare(a, b) needs two strings");

    const char *a = JS_ToCString(ctx, argv[0]);
    if (!a)
        return JS_EXCEPTION;

    const char *b = JS_ToCString(ctx, argv[1]);
    if (!b) {
        JS_FreeCString(ctx, a);
        return JS_EXCEPTION;
    }

    int r = bta_locale_collate(a, b);

    JS_FreeCString(ctx, a);
    JS_FreeCString(ctx, b);
    return JS_NewInt32(ctx, r);
}

/*
 * What a string looks like once nothing about how it is written matters any
 * more: no case, no accents, no ligatures.
 *
 * Decompose (NFKD, which splits `á` into `a` and a combining acute and turns a
 * `ﬁ` ligature into `fi`), drop every combining mark, then casefold -- which is
 * not `tolower`: it is the full Unicode fold, so `ß` becomes `ss` and Turkish
 * `İ` -- already reduced to `I` by the step before -- becomes `i`.
 *
 * Marks are dropped rather than transliterated, so this reaches every alphabet
 * and not only the Latin one: `g_str_to_ascii` would answer `?` for Greek and
 * for Cyrillic, and a search box that cannot find a Russian name is worse than
 * one that cannot ignore its accents.
 */
static char *fold_for_search(const char *s)
{
    char *split = g_utf8_normalize(s, -1, G_NORMALIZE_ALL);
    if (!split)
        return NULL;

    GString *bare = g_string_new(NULL);

    for (const char *p = split; *p; p = g_utf8_next_char(p)) {
        gunichar c = g_utf8_get_char(p);

        if (g_unichar_type(c) != G_UNICODE_NON_SPACING_MARK)
            g_string_append_unichar(bare, c);
    }
    g_free(split);

    char *folded = g_utf8_casefold(bare->str, -1);
    g_string_free(bare, TRUE);
    return folded;
}

/*
 * Locale.Contains(text, needle) -- should a search for `needle` find `text`?
 *
 *     Locale.Contains("Echeverría, Nahuel", "ver")        // true
 *     Locale.Contains("García, Andrés", "garcia")         // true
 *     Locale.Contains("Álvarez, María", "maria alv")      // true
 *     Locale.Contains("Álvarez, María", "maria zapata")   // false
 *
 * Two rules, and the first is the one everybody already expects: **a word of
 * `needle` matches anywhere in `text`**, the way `includes` does, so a fragment
 * out of the middle of a name finds it.
 *
 * The second is what `includes` cannot do: it is asked of both sides *folded*,
 * so `garcia` finds *García*.  Somebody typing into a search field is not going
 * to reach for the dead key, and `"Á".toLowerCase()` is `"á"` and not `"a"` --
 * no amount of lowercasing in JS gets there, because the question is about the
 * alphabet and not about the character.
 *
 * And the needle is split on its spaces, every word of which has to be found.
 * That is what makes `maria alv` turn up *Álvarez, María* whichever way round
 * the list writes the two halves -- a plain substring search cannot, and it is
 * how anyone types when they half remember a name.
 *
 * **This was `g_str_match_string` first**, which is GTK's own rule for a search
 * entry: a word of `text` *starting with* a word of `needle`.  It is defensible
 * -- `ana` does not drag in *Santana* -- and it was wrong here within a minute
 * of somebody using it, because `ver` did not find *Echeverría* and there is no
 * reading of a search box under which that is the right answer.
 */
static JSValue js_locale_contains(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv)
{
    if (argc < 2)
        return JS_ThrowTypeError(ctx,
            "Locale.Contains(text, needle) needs a text and what was typed");

    const char *text = JS_ToCString(ctx, argv[0]);
    if (!text)
        return JS_EXCEPTION;

    const char *needle = JS_ToCString(ctx, argv[1]);
    if (!needle) {
        JS_FreeCString(ctx, text);
        return JS_EXCEPTION;
    }

    char *folded = fold_for_search(text);
    char *typed  = fold_for_search(needle);
    bool  r      = true;

    if (!folded || !typed) {
        /* Not valid UTF-8 on one side or the other, which a JS string can hold.
         * A plain substring is the honest answer rather than none. */
        r = strstr(text, needle) != NULL;
    } else {
        /* Every word typed has to be somewhere in it.  A needle of nothing
         * splits to nothing and matches -- which is what a search field holds
         * before anybody types in it, so no caller needs a guard of its own. */
        char **words = g_strsplit_set(typed, " \t\n", -1);

        for (int i = 0; words[i]; i++)
            if (*words[i] && !strstr(folded, words[i])) {
                r = false;
                break;
            }
        g_strfreev(words);
    }

    g_free(folded);
    g_free(typed);
    JS_FreeCString(ctx, text);
    JS_FreeCString(ctx, needle);

    return JS_NewBool(ctx, r);
}

static const JSCFunctionListEntry locale_props[] = {
    /* Text(msgid, ...args) -> string
     *   the catalogue's version of a string, with `{0}`, `{1}` filled in from
     *   the arguments. **The msgid itself when there is no entry**, so an
     *   application with no catalogue at all still reads correctly
     */
    JS_CFUNC_DEF("Text",    1, js_locale_text),
    /* Plural(one, many, n, ...args) -> string
     *   the form `n` takes **by the catalogue's own rule** — which is not
     *   *one or many* in every language, and is why this is not an `if` you
     *   write yourself. `n` also fills `{0}`. A fraction takes the plural, and
     *   `{0}` is all of it, spelled as `Locale.Text` spells a number. What is
     *   no number throws
     */
    JS_CFUNC_DEF("Plural",  3, js_locale_plural),
    /* Context(ctxt, msgid, ...args) -> string
     *   gettext's `msgctxt`, for the word that is not translated the same way
     *   twice — *Open* the verb on a button and *Open* the state of a file.
     *   The context is part of the key and is never shown
     */
    JS_CFUNC_DEF("Context", 2, js_locale_context),
    /* Read(path) -> object[]
     *   a catalogue as data, losing nothing: entries, contexts, plurals,
     *   comments and the fuzzy flags. What a translation editor reads
     */
    JS_CFUNC_DEF("Read",    1, js_locale_read),
    /* Write(path, entries)
     *   those entries back as a `.po` — the same shape `Read` answers with,
     *   so the two are one pair. **Nothing is lost in either direction**,
     *   which is what makes an editor built on them safe on a file it only
     *   half understands. The two are one pair: what the reader kept, the
     *   writer writes
     */
    JS_CFUNC_DEF("Write",   2, js_locale_write),
    /* Number(value, [options]) -> string
     *   grouped, with this desktop's separators. As many decimals as the
     *   value has, unless told. What rounds to zero has no sign
     *   @options Decimals, Group, Currency, Prefix, Suffix, Symbol, Before, Space
     */
    JS_CFUNC_DEF("Number",  2, js_locale_number),
    /* Date(when, [format]) -> string
     *   `"Date"` `"Time"` `"DateTime"` `"ISO"` `"Weekday"` `"Month"`. `when`
     *   is a `Date` **or** a `"YYYY-MM-DD"` string. The default -- `"Date"`
     *   -- is the desktop's own pattern **with the year in four digits**
     */
    JS_CFUNC_DEF("Date",    2, js_locale_date),
    /* Currency(value, [options]) -> string
     *   money, with the symbol where this desktop puts it — which is before
     *   the number in some places and after it in others — and the minus where
     *   this desktop puts that: `-$ 5,00` in Argentina, `€ -5,00` in the
     *   Netherlands, `($5.00)` in Hong Kong
     *   @options Decimals, Group, Prefix, Suffix, Symbol, Before, Space
     */
    JS_CFUNC_DEF("Currency", 2, js_locale_currency),
    /* Parse(text, [options]) -> Decimal or null
     *   a [`Decimal`](docs/reference/globals/Decimal.md), or `null` when the
     *   text is not a number. **`null` and not a throw**: a field being typed
     *   into is not an error. The same format read backwards, with the symbol,
     *   the prefix and the suffix read when they are there and not asked for.
     *   A thousands separator has to be where this desktop puts it: `1,234.56`
     *   is `null` where the comma is the decimal point
     *   @options Decimals, Group, Currency, Prefix, Suffix, Symbol, Before, Space
     */
    JS_CFUNC_DEF("Parse",   2, js_locale_parse),
    /* Compare(a, b) -> number
     *   `-1`, `0` or `1`, in the order this desktop puts names in.
     *   `localeCompare` is **refused** and its message points here: it
     *   compares code units and puts `Álvarez` after `Zapata`
     */
    JS_CFUNC_DEF("Compare", 2, js_locale_compare),
    /* Contains(text, needle) -> boolean
     *   whether `text` contains every word of `needle`, in any order, **accents
     *   and case folded** -- whether a search for `needle` should find `text`:
     *   `cordoba` finds `Córdoba`, `ver` finds `Echeverría` and `maria alv`
     *   finds `Álvarez, María`. `toLowerCase().includes()` does none of them.
     *   Was `Locale.Matches`, beside a `Regex.Matches` that answers a list
     */
    JS_CFUNC_DEF("Contains", 2, js_locale_contains),
    /* DecimalPoint
     *   the character a decimal is written with here, for the rare case that
     *   has to parse one back
     */
    JS_CGETSET_DEF("DecimalPoint", js_locale_get_point, NULL),
    /* Current
     *   which catalogue is in use, `""` for none. **Assigning reloads it, and
     *   affects only what is built afterwards** — a form already on screen
     *   keeps the words it was built with
     */
    JS_CGETSET_DEF("Current",   js_locale_get_current, js_locale_set_current),
    /* Available
     *   the catalogue names this project ships, sorted — what a language menu
     *   is built from
     */
    JS_CGETSET_DEF("Available", js_locale_get_available, NULL),
};

/*
 * Builds **this thread's** catalogue.
 *
 * `language` is what the caller wants:
 *
 *   - `NULL`  auto-detect from the desktop, which is what a program's main
 *             thread does at boot;
 *   - `""`    no catalogue -- the `msgid` itself, which is what a worker gets
 *             when the application had no language at `Start`;
 *   - a name  that `.po`, or no catalogue at all when the project has none.
 *
 * A `Task` calls this on its own thread with the language the application had
 * at `Start`, so the worker and the main thread never share a table.  That is
 * also why `Locale.Current` inside a task reloads only that task's copy: the
 * process-global state that would have needed a lock is gone.
 */
void bta_locale_init_for(JSContext *ctx, JSValue global, const char *project_dir,
                         GPtrArray *libs, const char *language)
{
    LocaleState *s      = locale_state();
    /* Owned before the state is cleared: `language` may be this thread's own
     * `bta_locale_language()`, which the clear below frees. */
    char        *wanted = language ? g_strdup(language) : NULL;

    /* Initialising a thread twice is allowed: drop what this thread had. */
    catalogue_clear();
    g_clear_pointer(&s->language, g_free);
    if (s->dirs) {
        g_ptr_array_free(s->dirs, TRUE);
        s->dirs = NULL;
    }

    s->dirs     = g_ptr_array_new_with_free_func(g_free);
    s->language = g_strdup("");

    /* Libraries first and the project last: that is load order, and the last
     * file to mention a msgid answers for it. */
    for (guint i = 0; libs && i < libs->len; i++)
        g_ptr_array_add(s->dirs, g_build_filename(g_ptr_array_index(libs, i),
                                                  "po", NULL));
    g_ptr_array_add(s->dirs, g_build_filename(project_dir, "po", NULL));

    if (wanted) {
        /* A worker's snapshot.  An empty name means "the application had no
         * catalogue", and must not fall back to the desktop's language --
         * that would translate with something the application never chose. */
        if (*wanted)
            catalogue_use(wanted);
    } else {
        bool any = false;

        for (guint i = 0; i < s->dirs->len && !any; i++)
            any = g_file_test(g_ptr_array_index(s->dirs, i),
                              G_FILE_TEST_IS_DIR);
        if (any) {
            const char * const *names = g_get_language_names();

            for (int i = 0; names && names[i]; i++) {
                if (g_str_equal(names[i], "C"))
                    break;                  /* C means "no translation" */
                if (catalogue_use(names[i]))
                    break;
            }
        }
    }
    g_free(wanted);

    JSValue locale = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, locale, locale_props,
                               G_N_ELEMENTS(locale_props));
    JS_SetPropertyStr(ctx, global, "Locale", locale);
}

/*
 * The main thread's boot: auto-detect from the desktop.  `g_get_language_names`
 * hands back the whole ordered list a locale implies -- es_AR.UTF-8, es_AR,
 * es, C -- so a project shipping only es.po serves an Argentine desktop
 * without anybody listing the variants; C ends the walk because it means "no
 * translation".
 */
void bta_locale_init(JSContext *ctx, JSValue global, const char *project_dir,
                     GPtrArray *libs)
{
    bta_locale_init_for(ctx, global, project_dir, libs, NULL);
}

/*
 * The catalogue in use **on this thread**, `""` when none.  Borrowed, and only
 * read on the thread that owns the catalogue; `task_start` copies it before a
 * worker exists.
 */
const char *bta_locale_language(void)
{
    LocaleState *s = g_private_get(&locale_key);

    return s && s->language ? s->language : "";
}

/*
 * Frees this thread's catalogue.  `g_private_replace` runs the destructor on
 * the old value, which is the same one `G_PRIVATE_INIT` installs, so the main
 * thread at teardown and a worker on its way out take the same road.
 */
void bta_locale_cleanup(void)
{
    if (g_private_get(&locale_key))
        g_private_replace(&locale_key, NULL);
}
