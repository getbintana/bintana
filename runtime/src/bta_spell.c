/*
 * Spell -- the words and the sentences of a text, on liblanguage.
 *
 * **One library and one language for both.** `Scan` marks the words and
 * `Grammar` the sentences; they take the same codes, the same `Skip` and share
 * what a language loads. liblanguage reads LanguageTool's rules natively and
 * the machine's Hunspell dictionaries, so a language of either kind is one row
 * of `Languages`, with `Grammar` saying which kind it is.
 *
 * **There is no toolkit in this file.** It is the same in `bintana-gui`, in
 * the console host and in a `Task`. The underline of both editors is
 * bta_spell_editor.c, which calls the functions declared in bta.h.
 *
 * **Two engines.** `catalogue` never loads a language: it answers which ones
 * there are, at any time and from any thread. `engine` holds the loaded ones
 * behind a reader-writer lock: a load, `Add` and `Ignore` write, everything
 * else reads. The whole process shares a language, and none is ever unloaded.
 *
 * **The rules wait for somebody to ask.** The words of a language are 20 MB and
 * a tenth of a second; its rules, five times that and up to two seconds. So
 * they are loaded by the first `Grammar`, into the same language: the speller
 * and what was added to it stay.
 *
 * **Offsets are the caller's.** `Scan` and `Grammar` answer JavaScript string
 * indices, a `GtkTextBuffer` counts characters and the library counts bytes;
 * the scanner records all three while it walks.
 *
 * **Optional at build time** (`BTA_HAVE_LIBLANGUAGE`), the sqlite mould:
 * without it every name exists, `Available` is false, nothing is wrong with
 * any text, and assigning `Language` says what is missing.
 */
#include "bta.h"

#include <errno.h>
#include <string.h>

#ifdef BTA_HAVE_LIBLANGUAGE
#include <liblanguage/liblanguage.h>

typedef struct {
    ll_speller *speller;   /* the engine's; NULL when it cannot check words */
    char       *error;     /* why it did not load, or NULL */
    bool        complete;  /* the rules were loaded too, or tried */
    char       *rules_error;
} SpellLanguage;

static GOnce       catalogue_once = G_ONCE_INIT;
static ll_engine  *catalogue;
static GRWLock     lock;
static ll_engine  *engine;       /* behind `lock`, as are the next two */
static GHashTable *loaded;       /* code -> SpellLanguage */
static char       *personal;     /* the person's own words, a file */
static GMutex      default_lock;
static char       *default_code; /* what `Language` was given, or NULL */
static int         writers;      /* atomic: somebody waits to write */
static int         closing;      /* atomic */
static void      (*changed_hook)(void);

/* ---------------------------------------------------------- languages --- */

static ll_engine *engine_new(void)
{
    const char *const *dirs = g_get_system_data_dirs();
    ll_engine         *made = NULL;
    char              *path;
    char              *exe;

    if (ll_engine_new(&made) != LL_OK)
        return NULL;
    /* `liblanguage/es.llpack` under the person's data directory, then under
     * the system's: a file there adds a language without a rebuild. */
    path = g_build_filename(g_get_user_data_dir(), "liblanguage", NULL);
    ll_engine_add_data_path(made, path);
    g_free(path);
    for (guint i = 0; dirs[i] != NULL; i++) {
        path = g_build_filename(dirs[i], "liblanguage", NULL);
        ll_engine_add_data_path(made, path);
        g_free(path);
    }
    /* And the pack the downloadable tree carries: `bin/../share/liblanguage`,
     * the same hop the launcher and the shipped libraries walk. */
    exe = bta_exe_path();
    if (exe != NULL) {
        char *bin = g_path_get_dirname(exe);
        char *up  = g_path_get_dirname(bin);

        path = g_build_filename(up, "share", "liblanguage", NULL);
        ll_engine_add_data_path(made, path);
        g_free(path);
        g_free(up);
        g_free(bin);
        g_free(exe);
    }
    return made;
}

static gpointer catalogue_make(gpointer data)
{
    (void)data;
    catalogue = engine_new();
    return NULL;
}

static bool find_language(const char *code, ll_language_info *info)
{
    *info = (ll_language_info)LL_LANGUAGE_INFO_INIT;
    g_once(&catalogue_once, catalogue_make, NULL);
    return catalogue != NULL &&
           ll_engine_find_available(catalogue, code, info) == LL_OK;
}

/* The library writes `es-AR` and a desktop `es_AR`; ours is the desktop's,
 * which is also how the dictionaries' files are named. */
static char *public_code(const char *code)
{
    char *out  = g_strdup(code);
    char *dash = strchr(out, '-');

    if (dash != NULL)
        *dash = '_';
    return out;
}

/* `es-ar`, `es_AR.UTF-8` or `ca_ES@valencia` as `Languages` writes them, or
 * NULL when that language is not on this machine. */
static char *resolve_code(const char *given)
{
    char            *want = g_strdup(given);
    char            *dot  = strchr(want, '.');
    char            *out;
    ll_language_info info;

    if (dot != NULL) {
        const char *at = strchr(dot, '@');

        at = at != NULL ? at : dot + strlen(dot);
        memmove(dot, at, strlen(at) + 1);
    }
    g_strdelimit(want, "@", '-');
    out = find_language(want, &info) ? public_code(info.code) : NULL;
    g_free(want);
    return out;
}

/* The desktop's first language that is here. A desktop with none -- `C`, a CI
 * runner -- gets English when there is one. */
static char *desktop_code(void)
{
    const char *const *names = g_get_language_names();
    char              *code  = NULL;

    for (guint i = 0; code == NULL && names[i] != NULL; i++)
        if (strcmp(names[i], "C") != 0 && strcmp(names[i], "POSIX") != 0)
            code = resolve_code(names[i]);
    return code != NULL ? code : resolve_code("en_US");
}

char *bta_spell_code(const char *given)
{
    char *code;

    if (given != NULL && *given != '\0')
        return resolve_code(given);
    g_mutex_lock(&default_lock);
    code = g_strdup(default_code);
    g_mutex_unlock(&default_lock);
    return code != NULL ? code : desktop_code();
}

/* What a language calls itself, which is how a language menu names it: the
 * person looking for theirs may not read the desktop's. */
static const char *const spell_names[][2] = {
    { "af", "Afrikaans" },   { "ar", "العربية" },     { "ast", "Asturianu" },
    { "be", "Беларуская" },  { "bg", "Български" },   { "bn", "বাংলা" },
    { "br", "Brezhoneg" },   { "bs", "Bosanski" },    { "ca", "Català" },
    { "cs", "Čeština" },     { "cy", "Cymraeg" },     { "da", "Dansk" },
    { "de", "Deutsch" },     { "el", "Ελληνικά" },    { "en", "English" },
    { "eo", "Esperanto" },   { "es", "Español" },     { "et", "Eesti" },
    { "eu", "Euskara" },     { "fa", "فارسی" },       { "fi", "Suomi" },
    { "fo", "Føroyskt" },    { "fr", "Français" },    { "fy", "Frysk" },
    { "ga", "Gaeilge" },     { "gd", "Gàidhlig" },    { "gl", "Galego" },
    { "gn", "Avañe'ẽ" },     { "gu", "ગુજરાતી" },      { "he", "עברית" },
    { "hi", "हिन्दी" },        { "hr", "Hrvatski" },    { "hu", "Magyar" },
    { "hy", "Հայերեն" },     { "id", "Indonesia" },   { "is", "Íslenska" },
    { "it", "Italiano" },    { "ka", "ქართული" },     { "kk", "Қазақ" },
    { "ko", "한국어" },       { "la", "Latina" },      { "lb", "Lëtzebuergesch" },
    { "lt", "Lietuvių" },    { "lv", "Latviešu" },    { "mk", "Македонски" },
    { "mn", "Монгол" },      { "ms", "Melayu" },      { "nb", "Norsk bokmål" },
    { "ne", "नेपाली" },        { "nl", "Nederlands" },  { "nn", "Norsk nynorsk" },
    { "oc", "Occitan" },     { "pl", "Polski" },      { "pt", "Português" },
    { "qu", "Runasimi" },    { "ro", "Română" },      { "ru", "Русский" },
    { "sk", "Slovenčina" },  { "sl", "Slovenščina" }, { "sq", "Shqip" },
    { "sr", "Српски" },      { "sv", "Svenska" },     { "sw", "Kiswahili" },
    { "ta", "தமிழ்" },        { "te", "తెలుగు" },       { "th", "ไทย" },
    { "tr", "Türkçe" },      { "uk", "Українська" },  { "uz", "O‘zbek" },
    { "vi", "Tiếng Việt" },
};

/* A region in the language that is written there; one not here keeps its two
 * letters. */
static const char *const spell_regions[][2] = {
    { "ca_ES-balear", "balear" },   { "ca_ES-valencia", "valencià" },
    { "de_AT", "Österreich" },      { "de_BE", "Belgien" },
    { "de_CH", "Schweiz" },         { "de_DE", "Deutschland" },
    { "de_LI", "Liechtenstein" },   { "de_LU", "Luxemburg" },
    { "en_AU", "Australia" },       { "en_CA", "Canada" },
    { "en_GB", "United Kingdom" },  { "en_IE", "Ireland" },
    { "en_IN", "India" },           { "en_NZ", "New Zealand" },
    { "en_US", "United States" },   { "en_ZA", "South Africa" },
    { "es_AR", "Argentina" },       { "es_BO", "Bolivia" },
    { "es_CL", "Chile" },           { "es_CO", "Colombia" },
    { "es_CR", "Costa Rica" },      { "es_CU", "Cuba" },
    { "es_DO", "República Dominicana" }, { "es_EC", "Ecuador" },
    { "es_ES", "España" },          { "es_GQ", "Guinea Ecuatorial" },
    { "es_GT", "Guatemala" },       { "es_HN", "Honduras" },
    { "es_MX", "México" },          { "es_NI", "Nicaragua" },
    { "es_PA", "Panamá" },          { "es_PE", "Perú" },
    { "es_PH", "Filipinas" },       { "es_PR", "Puerto Rico" },
    { "es_PY", "Paraguay" },        { "es_SV", "El Salvador" },
    { "es_US", "Estados Unidos" },  { "es_UY", "Uruguay" },
    { "es_VE", "Venezuela" },       { "fr_BE", "Belgique" },
    { "fr_CA", "Canada" },          { "fr_CH", "Suisse" },
    { "fr_FR", "France" },          { "it_CH", "Svizzera" },
    { "it_IT", "Italia" },          { "nl_BE", "België" },
    { "nl_NL", "Nederland" },       { "pt_AO", "Angola" },
    { "pt_BR", "Brasil" },          { "pt_MZ", "Moçambique" },
    { "pt_PT", "Portugal" },
};

static const char *spell_look_up(const char *const (*table)[2], gsize n,
                                 const char *key)
{
    for (gsize i = 0; i < n; i++)
        if (strcmp(table[i][0], key) == 0)
            return table[i][1];
    return NULL;
}

static char *language_group(const ll_language_info *info)
{
    char       *base = g_strndup(info->code, strcspn(info->code, "-"));
    const char *name = spell_look_up(spell_names, G_N_ELEMENTS(spell_names), base);
    /* The library's name of a language it does not know is the code. */
    char       *out  = g_strdup(name != NULL ? name
                              : info->features & LL_FEATURE_GRAMMAR ? info->name
                                                                    : base);

    g_free(base);
    return out;
}

/* ------------------------------------------------------------ loading --- */

/* A `Grammar` that is reading a long text steps aside for a writer and starts
 * again, so that `Add` in a menu does not wait for it. */
static void write_lock(void)
{
    g_atomic_int_inc(&writers);
    g_rw_lock_writer_lock(&lock);
    (void)g_atomic_int_dec_and_test(&writers);
}

static gint word_compare(gconstpointer a, gconstpointer b, gpointer data)
{
    (void)data;
    return strcmp(a, b);
}

/* The person's words, one file for every language and every program that uses
 * it: they are mostly names. The first time it takes the ones that Enchant
 * keeps, which are where `Add` wrote before; Enchant's files stay. */
static char *personal_open(void)
{
    char       *path = g_build_filename(g_get_user_data_dir(), "liblanguage",
                                        "personal.dic", NULL);
    const char *own  = g_getenv("ENCHANT_CONFIG_DIR");
    char       *from = own != NULL && *own != '\0'
                     ? g_strdup(own)
                     : g_build_filename(g_get_user_config_dir(), "enchant", NULL);
    GDir       *dir  = g_file_test(path, G_FILE_TEST_EXISTS)
                     ? NULL : g_dir_open(from, 0, NULL);

    if (dir != NULL) {
        GTree      *words = g_tree_new_full(word_compare, NULL, g_free, NULL);
        GString    *out   = g_string_new(NULL);
        const char *name;

        while ((name = g_dir_read_name(dir)) != NULL) {
            char *file = g_build_filename(from, name, NULL);
            char *text = NULL;

            if (g_str_has_suffix(name, ".dic") &&
                g_file_get_contents(file, &text, NULL, NULL) &&
                g_utf8_validate(text, -1, NULL)) {
                char **lines = g_strsplit_set(text, "\r\n", -1);

                for (char **line = lines; *line != NULL; line++)
                    if (*g_strstrip(*line) != '\0' && **line != '#')
                        g_tree_replace(words, g_strdup(*line), NULL);
                g_strfreev(lines);
            }
            g_free(text);
            g_free(file);
        }
        g_dir_close(dir);
        for (GTreeNode *n = g_tree_node_first(words); n != NULL;
             n = g_tree_node_next(n))
            g_string_append_printf(out, "%s\n", (const char *)g_tree_node_key(n));
        if (out->len > 0) {
            char   *folder = g_path_get_dirname(path);
            GError *error  = NULL;

            if (g_mkdir_with_parents(folder, 0700) != 0 ||
                !g_file_set_contents(path, out->str, (gssize)out->len, &error))
                g_warning("Spell: cannot write %s: %s", path,
                          error != NULL ? error->message : g_strerror(errno));
            g_clear_error(&error);
            g_free(folder);
        }
        g_string_free(out, TRUE);
        g_tree_unref(words);
    }
    g_free(from);
    return path;
}

static void language_free(gpointer data)
{
    SpellLanguage *language = data;

    g_free(language->error);
    g_free(language->rules_error);
    g_free(language);
}

static char *load_error(void)
{
    const char *why = ll_last_error();

    return g_strdup(why != NULL && *why != '\0' ? why : "out of memory");
}

/* These two with the lock held for writing. */
static void load_words(const char *code)
{
    SpellLanguage *language;
    size_t         rules = 0;

    if (loaded == NULL)
        loaded = g_hash_table_new_full(g_str_hash, g_str_equal, g_free,
                                       language_free);
    if (g_hash_table_contains(loaded, code))
        return;
    if (engine == NULL)
        engine = engine_new();
    if (personal == NULL)
        personal = personal_open();

    language = g_new0(SpellLanguage, 1);
    if (engine == NULL || ll_engine_load_speller(engine, code, NULL) != LL_OK) {
        language->error = load_error();
    } else if (ll_engine_get_speller(engine, code, &language->speller) != LL_OK) {
        language->speller = NULL;
    } else if (ll_speller_set_user_dictionary(language->speller,
                                              personal) != LL_OK) {
        g_warning("Spell: %s", ll_last_error());
    }
    /* A dictionary has nothing else to load. */
    language->complete = ll_engine_rule_count(engine, code, &rules) == LL_OK;
    g_hash_table_insert(loaded, g_strdup(code), language);
}

static void load_locked(const char *code, bool rules)
{
    SpellLanguage *language;

    load_words(code);
    language = g_hash_table_lookup(loaded, code);
    if (!rules || language->error != NULL || language->complete)
        return;
    if (ll_engine_load_language(engine, code, NULL) != LL_OK)
        language->rules_error = load_error();
    language->complete = true;
}

/* The language, with its rules or only its words, and the lock held for
 * reading. Or NULL with the lock free: it did not load, and `*why` says it when
 * asked to (the caller frees it), or the program is closing. */
static SpellLanguage *acquire(const char *code, bool rules, char **why)
{
    for (;;) {
        SpellLanguage *language;

        g_rw_lock_reader_lock(&lock);
        if (g_atomic_int_get(&closing)) {
            g_rw_lock_reader_unlock(&lock);
            return NULL;
        }
        language = loaded != NULL ? g_hash_table_lookup(loaded, code) : NULL;
        if (language != NULL &&
            (!rules || language->complete || language->error != NULL)) {
            const char *error = language->error != NULL || !rules
                              ? language->error : language->rules_error;

            if (error == NULL)
                return language;
            if (why != NULL)
                *why = g_strdup_printf("cannot load \"%s\": %s", code, error);
            g_rw_lock_reader_unlock(&lock);
            return NULL;
        }
        g_rw_lock_reader_unlock(&lock);

        write_lock();
        if (!g_atomic_int_get(&closing))
            load_locked(code, rules);
        g_rw_lock_writer_unlock(&lock);
    }
}

void bta_spell_load(const char *code)
{
    if (acquire(code, false, NULL) != NULL)
        g_rw_lock_reader_unlock(&lock);
}

/* Never waits: a language that is being loaded is not loaded. */
bool bta_spell_loaded(const char *code)
{
    bool found;

    if (!g_rw_lock_reader_trylock(&lock))
        return false;
    found = loaded != NULL && g_hash_table_contains(loaded, code);
    g_rw_lock_reader_unlock(&lock);
    return found;
}

/* -------------------------------------------------------------- words --- */

static bool misspelt(const ll_speller *speller, const char *word)
{
    int wrong = 0;

    return ll_speller_check(speller, word, &wrong) == LL_OK && wrong;
}

/* One piece of a word with apostrophes: `école`, or the `l'` before it. */
static bool piece_is_right(const ll_speller *speller, const char *piece)
{
    char *elided;
    bool  right;

    if (*piece == '\0' || *g_utf8_next_char(piece) == '\0' ||
        !misspelt(speller, piece))
        return true;
    elided = g_strconcat(piece, "'", NULL);
    right  = !misspelt(speller, elided);
    g_free(elided);
    return right;
}

/* `don't` is a word of its dictionary; `l'école`, `it's` and `geht's` are not,
 * and are right when their pieces are. Both apostrophes are the same one. */
static bool word_is_right(const ll_speller *speller, const char *word)
{
    char **pieces;
    char  *plain, *curly;
    bool   right = !misspelt(speller, word);

    if (right || (strchr(word, '\'') == NULL && strstr(word, "’") == NULL))
        return right;
    pieces = g_strsplit(word, "’", -1);
    plain  = g_strjoinv("'", pieces);
    g_strfreev(pieces);
    pieces = g_strsplit(plain, "'", -1);
    curly  = g_strjoinv("’", pieces);   /* Breton's c’hoar */
    right  = !misspelt(speller, plain) || !misspelt(speller, curly);
    if (!right) {
        right = true;
        for (char **p = pieces; right && *p != NULL; p++)
            right = piece_is_right(speller, *p);
    }
    g_strfreev(pieces);
    g_free(plain);
    g_free(curly);
    return right;
}

/* A letter, or a mark that belongs to the one before it. */
static bool is_letter(gunichar ch)
{
    return g_unichar_isalpha(ch) || g_unichar_ismark(ch);
}

/* What joins two letters into one word: `don't`, `l’école`, `col·legi`. */
static bool is_joiner(gunichar ch)
{
    return ch == '\'' || ch == 0x2019 || ch == 0xB7;
}

/* Scripts that do not write a space between two words: there is no telling
 * where one ends without a dictionary to cut with. */
static bool is_unspaced(gunichar ch)
{
    switch (g_unichar_get_script(ch)) {
    case G_UNICODE_SCRIPT_HAN:
    case G_UNICODE_SCRIPT_HIRAGANA:
    case G_UNICODE_SCRIPT_KATAKANA:
    case G_UNICODE_SCRIPT_THAI:
    case G_UNICODE_SCRIPT_LAO:
    case G_UNICODE_SCRIPT_KHMER:
    case G_UNICODE_SCRIPT_MYANMAR:
        return true;
    default:
        return false;
    }
}

/* The misspelt words. A word with a digit in it is a name of something, one
 * letter is a variable or a list's mark, and neither is looked up. `spans` is
 * sorted; a word never reaches into one. */
static GArray *scan_words(const ll_speller *speller, const char *text,
                          gsize len, const ll_span *spans, gsize n_spans)
{
    GArray     *out = g_array_new(FALSE, FALSE, sizeof(BtaSpellRange));
    const char *p   = text;
    const char *end = text + len;
    guint       chars = 0, u16 = 0;
    gsize       span  = 0;

    while (p < end) {
        BtaSpellRange range = { 0 };
        const char   *start = p;
        guint         letters = 0;
        bool          digit   = false, unspaced = false;

        range.char_start = chars;
        range.u16_start  = u16;
        while (p < end) {
            gunichar    ch   = g_utf8_get_char(p);
            const char *next = g_utf8_next_char(p);
            gsize       at   = (gsize)(p - text);

            while (span < n_spans && spans[span].to <= at)
                span++;
            if (span < n_spans && spans[span].from <= at)
                break;
            if (is_letter(ch)) {
                letters++;
                unspaced = unspaced || is_unspaced(ch);
            } else if (g_unichar_isdigit(ch)) {
                digit = true;
            } else if (!(p > start && is_joiner(ch) && next < end &&
                         is_letter(g_utf8_get_char(next)) &&
                         !(span < n_spans &&
                           spans[span].from <= (gsize)(next - text)))) {
                break;
            }
            p = next;
            chars++;
            u16 += ch > 0xFFFF ? 2u : 1u;
        }
        if (p == start) {
            u16 += g_utf8_get_char(p) > 0xFFFF ? 2u : 1u;
            chars++;
            p = g_utf8_next_char(p);
            continue;
        }
        if (letters > 1 && !digit && !unspaced) {
            char *word = g_strndup(start, (gsize)(p - start));

            range.byte_start = (guint)(start - text);
            range.byte_len   = (guint)(p - start);
            range.char_end   = chars;
            range.u16_end    = u16;
            if (!word_is_right(speller, word))
                g_array_append_val(out, range);
            g_free(word);
        }
    }
    return out;
}

GArray *bta_spell_scan(const char *code, const char *text, gsize len)
{
    SpellLanguage *language = acquire(code, false, NULL);
    GArray        *out;

    if (language == NULL)
        return g_array_new(FALSE, FALSE, sizeof(BtaSpellRange));
    out = language->speller != NULL
        ? scan_words(language->speller, text, len, NULL, 0)
        : g_array_new(FALSE, FALSE, sizeof(BtaSpellRange));
    g_rw_lock_reader_unlock(&lock);
    return out;
}

#define SPELL_MOST 10   /* a menu, not a dictionary */

static void suggest(const ll_speller *speller, const char *before,
                    const char *word, const char *after, GPtrArray *out)
{
    char **list  = NULL;
    size_t count = 0;

    if (ll_speller_suggest(speller, word, SPELL_MOST, &list, &count) != LL_OK)
        return;
    for (size_t i = 0; i < count && out->len < SPELL_MOST; i++) {
        char *whole = g_strconcat(before, list[i], after, NULL);

        if (g_ptr_array_find_with_equal_func(out, whole, g_str_equal, NULL))
            g_free(whole);
        else
            g_ptr_array_add(out, whole);
    }
    ll_suggestions_free(list, count);
}

static char **corrections_of(const ll_speller *speller, const char *word)
{
    GPtrArray *out = g_ptr_array_new();

    /* `l'ecole`: the piece that is wrong, with the rest put back. */
    for (const char *p = word; *p != '\0'; ) {
        const char *stop = p;
        char       *piece;

        while (*stop != '\0' && *stop != '\'' && !g_str_has_prefix(stop, "’"))
            stop = g_utf8_next_char(stop);
        piece = g_strndup(p, (gsize)(stop - p));
        if ((p != word || *stop != '\0') && !piece_is_right(speller, piece)) {
            char *before = g_strndup(word, (gsize)(p - word));

            suggest(speller, before, piece, stop, out);
            g_free(before);
        }
        g_free(piece);
        p = *stop != '\0' ? g_utf8_next_char(stop) : stop;
    }
    suggest(speller, "", word, "", out);
    g_ptr_array_add(out, NULL);
    return (char **)g_ptr_array_free(out, FALSE);
}

char **bta_spell_corrections(const char *code, const char *word)
{
    SpellLanguage *language = acquire(code, false, NULL);
    char         **out;

    if (language == NULL)
        return g_new0(char *, 1);
    out = language->speller != NULL ? corrections_of(language->speller, word)
                                    : g_new0(char *, 1);
    g_rw_lock_reader_unlock(&lock);
    return out;
}

static gboolean changed_idle(gpointer data)
{
    (void)data;
    if (changed_hook != NULL && !g_atomic_int_get(&closing))
        changed_hook();
    return G_SOURCE_REMOVE;
}

/* A `Task` may call these too, and the editors belong to the main loop. */
static void changed(void)
{
    if (changed_hook != NULL)
        g_idle_add(changed_idle, NULL);
}

void bta_spell_on_changed(void (*hook)(void))
{
    changed_hook = hook;
}

/* Adds the word for good, or ignores it until the program ends. Answers why
 * it could not, for the caller to free, or NULL. */
char *bta_spell_learn(const char *code, const char *word, bool forever)
{
    SpellLanguage *language;
    char          *why = NULL;
    int            status;

    language = acquire(code, false, &why);
    if (language == NULL)
        return why;
    if (language->speller == NULL) {
        g_rw_lock_reader_unlock(&lock);
        return NULL;
    }
    g_rw_lock_reader_unlock(&lock);   /* it stays: none is ever unloaded */

    /* `closing` is set before cleanup takes the writer lock; if cleanup got it
     * first, `language` is gone and is not looked at again. */
    write_lock();
    if (g_atomic_int_get(&closing)) {
        status = LL_OK;
    } else if (forever) {
        char *folder = g_path_get_dirname(personal);

        g_mkdir_with_parents(folder, 0700);
        g_free(folder);
        status = ll_speller_add_word(language->speller, word);
        if (status != LL_OK)
            why = g_strdup(ll_last_error());
        else {
            /* The file is every language's: the others read it again. */
            GHashTableIter iter;
            gpointer       other;

            g_hash_table_iter_init(&iter, loaded);
            while (g_hash_table_iter_next(&iter, NULL, &other)) {
                ll_speller *speller = ((SpellLanguage *)other)->speller;

                if (speller != NULL && speller != language->speller)
                    ll_speller_set_user_dictionary(speller, personal);
            }
        }
    } else {
        status = ll_speller_add_ignore_word(language->speller, word);
        if (status != LL_OK)
            why = g_strdup(ll_last_error());
    }
    g_rw_lock_writer_unlock(&lock);
    if (status == LL_OK)
        changed();
    return why;
}

/* ---------------------------------------------------------- sentences --- */

typedef struct {
    int *cancel;   /* atomic; NULL when nobody cancels */
} GrammarWatch;

static int grammar_stop(void *data)
{
    const GrammarWatch *watch = data;

    return g_atomic_int_get(&writers) > 0 || g_atomic_int_get(&closing) ||
           (watch->cancel != NULL && g_atomic_int_get(watch->cancel));
}

/* NULL with `*why` NULL when it was cancelled or there is nothing to say. */
static ll_result *check_sentences(const char *code, const char *text, gsize len,
                                  const ll_span *spans, gsize n_spans,
                                  const char *const *rules, gsize n_rules,
                                  int *cancel, char **why)
{
    GrammarWatch watch = { cancel };

    for (;;) {
        ll_check_options check;
        ll_result       *result = NULL;
        int              status;

        if (acquire(code, true, why) == NULL)
            return NULL;
        ll_check_options_init(&check);
        check.include_spelling   = 0;   /* `Scan` answers for the words */
        check.max_suggestions    = SPELL_MOST;
        check.exclude_rules      = rules;
        check.exclude_rule_count = n_rules;
        check.spans              = spans;
        check.span_count         = n_spans;
        check.span_size          = sizeof(ll_span);
        check.cancel             = grammar_stop;
        check.cancel_user_data   = &watch;
        status = ll_check_text(engine, code, text, len, &check, &result);
        if (status != LL_OK && status != LL_ERROR_CANCELLED)
            *why = g_strdup(ll_last_error());
        g_rw_lock_reader_unlock(&lock);

        if (status != LL_ERROR_CANCELLED)
            return result;
        if (g_atomic_int_get(&closing) ||
            (cancel != NULL && g_atomic_int_get(cancel)))
            return NULL;
        /* A lock may prefer its readers, so the writer is let in here. */
        while (g_atomic_int_get(&writers) > 0 && !g_atomic_int_get(&closing))
            g_usleep(1000);
    }
}

static void issue_clear(gpointer data)
{
    BtaGrammarIssue *issue = data;

    g_free(issue->message);
    g_free(issue->rule);
    g_strfreev(issue->corrections);
}

GArray *bta_spell_grammar(const char *code, const char *text, gsize len,
                          const char *const *rules, gsize n_rules, int *cancel)
{
    GArray     *out  = g_array_new(FALSE, TRUE, sizeof(BtaGrammarIssue));
    char       *why  = NULL;
    ll_result  *result = check_sentences(code, text, len, NULL, 0, rules,
                                         n_rules, cancel, &why);
    size_t      count  = result != NULL ? ll_result_count(result) : 0;
    const char *at     = text;
    guint       chars  = 0;

    g_array_set_clear_func(out, issue_clear);
    for (size_t i = 0; i < count; i++) {
        const ll_match *m     = ll_result_get(result, i);
        BtaGrammarIssue issue = { 0 };
        GPtrArray      *list  = g_ptr_array_new();

        /* In order by where they start, so one walk counts the characters. */
        if (text + m->from < at) {
            at    = text;
            chars = 0;
        }
        chars += (guint)g_utf8_strlen(at, text + m->from - at);
        at     = text + m->from;
        issue.char_start = chars;
        issue.char_end   = chars + (guint)g_utf8_strlen(at, (gssize)(m->to - m->from));
        issue.message    = g_strdup(m->message != NULL ? m->message : "");
        issue.rule       = g_strdup(m->rule_id != NULL ? m->rule_id : "");
        for (size_t k = 0; k < m->suggestion_count; k++)
            g_ptr_array_add(list, g_strdup(m->suggestions[k]));
        g_ptr_array_add(list, NULL);
        issue.corrections = (char **)g_ptr_array_free(list, FALSE);
        g_array_append_val(out, issue);
    }
    ll_result_free(result);
    if (why != NULL)
        g_warning("Spell: %s", why);
    g_free(why);
    return out;
}

/* ------------------------------------------------- what a call is given --- */

/* The text as the library takes it, and the UTF-16 index of every byte. A NUL
 * and half a surrogate pair are legal in a JavaScript string and not in UTF-8;
 * each is replaced by something of its own length, so no offset moves. */
static char *text_and_units(const char *text, size_t len, guint32 **units)
{
    char    *copy = g_malloc(len + 1);
    guint32 *map  = g_new(guint32, len + 1);
    guint32  at   = 0;

    memcpy(copy, text, len);
    copy[len] = '\0';
    for (size_t i = 0; i < len; ) {
        guchar c    = (guchar)copy[i];
        size_t size = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;

        if (c == 0)
            copy[i] = ' ';
        else if (c == 0xED && i + 2 < len && (guchar)copy[i + 1] >= 0xA0)
            memcpy(copy + i, "\xEF\xBF\xBD", 3);
        for (size_t k = 0; k < size && i + k < len; k++)
            map[i + k] = at;
        at += size == 4 ? 2 : 1;
        i  += size;
    }
    map[len] = at;
    *units = map;
    return copy;
}

/* The byte a UTF-16 index starts at, or false when it is outside the text or
 * inside a pair. */
static bool byte_of(const guint32 *units, size_t len, int index, size_t *byte)
{
    size_t low = 0, high = len;

    if (index < 0 || (guint32)index > units[len])
        return false;
    while (low < high) {
        size_t mid = low + (high - low) / 2;

        if (units[mid] < (guint32)index)
            low = mid + 1;
        else
            high = mid;
    }
    *byte = low;
    return units[low] == (guint32)index;
}

typedef struct {
    const char *who;     /* `Spell.Scan`, for what it refuses */
    char       *code;    /* NULL when no language is here to use */
    char       *text;
    guint32    *units;
    size_t      len;
    GArray     *spans;   /* ll_span */
    GPtrArray  *rules;
} SpellCall;

static void call_clear(SpellCall *call)
{
    g_free(call->code);
    g_free(call->text);
    g_free(call->units);
    g_clear_pointer(&call->spans, g_array_unref);
    g_clear_pointer(&call->rules, g_ptr_array_unref);
}

static bool read_length(JSContext *ctx, JSValueConst list, uint32_t *len)
{
    JSValue v  = JS_GetPropertyStr(ctx, list, "length");
    bool    ok = !JS_IsException(v) && JS_ToUint32(ctx, len, v) == 0;

    JS_FreeValue(ctx, v);
    return ok;
}

static bool read_index(JSContext *ctx, JSValueConst item, const char *key,
                       const char *who, int *out)
{
    JSValue v    = JS_GetPropertyStr(ctx, item, key);
    char   *name = g_strdup_printf("%s: Skip %s", who, key);
    bool    ok   = !JS_IsException(v) && bta_to_int(ctx, v, name, out);

    g_free(name);
    JS_FreeValue(ctx, v);
    return ok;
}

static bool read_skip(JSContext *ctx, JSValueConst value, SpellCall *call)
{
    uint32_t count = 0;

    if (JS_IsUndefined(value) || JS_IsNull(value))
        return true;
    if (!JS_IsArray(value)) {
        JS_ThrowTypeError(ctx, "%s: Skip is a list of { Start, End, [Hidden] }",
                          call->who);
        return false;
    }
    if (!read_length(ctx, value, &count))
        return false;

    for (uint32_t i = 0; i < count; i++) {
        JSValue item  = JS_GetPropertyUint32(ctx, value, i);
        ll_span span  = { 0 };
        int     start = 0, end = 0;
        bool    ok    = false;

        if (JS_IsException(item))
            return false;
        if (!JS_IsObject(item)) {
            JS_ThrowTypeError(ctx, "%s: Skip[%u] is not a { Start, End, [Hidden] }",
                              call->who, i);
        } else if (read_index(ctx, item, "Start", call->who, &start) &&
                   read_index(ctx, item, "End", call->who, &end)) {
            JSValue hidden = JS_GetPropertyStr(ctx, item, "Hidden");

            if (JS_IsException(hidden)) {
                /* pending already */
            } else if (!byte_of(call->units, call->len, start, &span.from) ||
                       !byte_of(call->units, call->len, end, &span.to) ||
                       span.from >= span.to) {
                JS_ThrowRangeError(ctx,
                    "%s: Skip[%u] (%d to %d) is not a part of the text",
                    call->who, i, start, end);
            } else if (call->spans->len > 0 &&
                       g_array_index(call->spans, ll_span,
                                     call->spans->len - 1).to > span.from) {
                JS_ThrowRangeError(ctx,
                    "%s: Skip[%u] (%d to %d) starts before the one "
                    "ahead of it ends; they go in order and apart",
                    call->who, i, start, end);
            } else {
                span.role = JS_ToBool(ctx, hidden) ? LL_SPAN_HIDDEN
                                                   : LL_SPAN_OBJECT;
                g_array_append_val(call->spans, span);
                ok = true;
            }
            JS_FreeValue(ctx, hidden);
        }
        JS_FreeValue(ctx, item);
        if (!ok)
            return false;
    }
    return true;
}

static bool read_rules(JSContext *ctx, JSValueConst value, SpellCall *call)
{
    uint32_t count = 0;

    if (JS_IsUndefined(value) || JS_IsNull(value))
        return true;
    if (!JS_IsArray(value)) {
        JS_ThrowTypeError(ctx, "%s: IgnoreRules is a list of Rule names", call->who);
        return false;
    }
    if (!read_length(ctx, value, &count))
        return false;
    for (uint32_t i = 0; i < count; i++) {
        JSValue     item = JS_GetPropertyUint32(ctx, value, i);
        const char *rule = JS_IsException(item) ? NULL : JS_ToCString(ctx, item);

        JS_FreeValue(ctx, item);
        if (rule == NULL)
            return false;
        g_ptr_array_add(call->rules, g_strdup(rule));
        JS_FreeCString(ctx, rule);
    }
    return true;
}

/* A language that is named has to be here; the one a call follows does not,
 * and then `*code` is NULL with nothing pending. */
static bool read_language(JSContext *ctx, JSValueConst value, const char *who,
                          char **code)
{
    const char *given = NULL;

    if (!JS_IsUndefined(value) && !JS_IsNull(value)) {
        given = JS_ToCString(ctx, value);
        if (given == NULL)
            return false;
    }
    *code = bta_spell_code(given);
    if (*code == NULL && given != NULL && *given != '\0') {
        bta_throw_text(ctx, "%s: no language \"%s\" here; Spell.Languages lists "
                       "the installed ones", who, given);
        JS_FreeCString(ctx, given);
        return false;
    }
    if (given != NULL)
        JS_FreeCString(ctx, given);
    return true;
}

/* The text and `[language | options]`, for the verbs that take a text. */
static bool read_call(JSContext *ctx, JSValueConst text, JSValueConst options,
                      const char *member, SpellCall *call)
{
    JSValue     language = JS_UNDEFINED, skip = JS_UNDEFINED;
    JSValue     ignore   = JS_UNDEFINED;
    const char *raw;
    bool        ok = false;

    call->spans = g_array_new(FALSE, FALSE, sizeof(ll_span));
    call->rules = g_ptr_array_new_with_free_func(g_free);
    if (JS_IsNull(text) || JS_IsUndefined(text)) {
        JS_ThrowTypeError(ctx, "%s: expected text", call->who);
        return false;
    }
    if (JS_IsObject(options)) {
        if (JS_IsArray(options)) {
            JS_ThrowTypeError(ctx, "%s: options is an object such as "
                              "{ Language: \"es\" }", call->who);
            return false;
        }
        if (!bta_options_refuse(ctx, options, "Spell", member))
            return false;
        language = JS_GetPropertyStr(ctx, options, "Language");
        skip     = JS_GetPropertyStr(ctx, options, "Skip");
        ignore   = JS_GetPropertyStr(ctx, options, "IgnoreRules");
    } else {
        language = JS_DupValue(ctx, options);
    }
    if (!JS_IsException(language) && !JS_IsException(skip) &&
        !JS_IsException(ignore) &&
        (raw = JS_ToCStringLen(ctx, &call->len, text)) != NULL) {
        call->text = text_and_units(raw, call->len, &call->units);
        JS_FreeCString(ctx, raw);
        ok = read_skip(ctx, skip, call) && read_rules(ctx, ignore, call) &&
             read_language(ctx, language, call->who, &call->code);
    }
    JS_FreeValue(ctx, language);
    JS_FreeValue(ctx, skip);
    JS_FreeValue(ctx, ignore);
    return ok;
}

/* ---------------------------------------------------------- the members --- */

static JSValue spell_get_available(JSContext *ctx, JSValueConst this_val)
{
    char   *code = bta_spell_code(NULL);
    JSValue out  = JS_NewBool(ctx, code != NULL);

    (void)this_val;
    g_free(code);
    return out;
}

static JSValue spell_get_language(JSContext *ctx, JSValueConst this_val)
{
    char   *code = bta_spell_code(NULL);
    JSValue out  = JS_NewString(ctx, code != NULL ? code : "");

    (void)this_val;
    g_free(code);
    return out;
}

static JSValue spell_set_language(JSContext *ctx, JSValueConst this_val,
                                  JSValueConst value)
{
    const char *given = JS_ToCString(ctx, value);
    char       *code;
    bool        follow;

    (void)this_val;
    if (given == NULL)
        return JS_EXCEPTION;
    follow = *given == '\0';
    code   = follow ? desktop_code() : resolve_code(given);
    if (code == NULL) {
        bta_throw_text(ctx, "Spell.Language: no language \"%s\" here; install its "
                       "dictionary or choose a code from Spell.Languages", given);
        JS_FreeCString(ctx, given);
        return JS_EXCEPTION;
    }
    JS_FreeCString(ctx, given);
    g_mutex_lock(&default_lock);
    g_free(default_code);
    default_code = follow ? NULL : g_strdup(code);
    g_mutex_unlock(&default_lock);
    g_free(code);
    changed();
    return JS_UNDEFINED;
}

typedef struct {
    char *code, *name, *group;
    bool  grammar;
} SpellRow;

static void row_free(gpointer data)
{
    SpellRow *row = data;

    g_free(row->code);
    g_free(row->name);
    g_free(row->group);
    g_free(row);
}

static int row_compare(gconstpointer a, gconstpointer b)
{
    const SpellRow *x = *(SpellRow *const *)a, *y = *(SpellRow *const *)b;
    int             by_name = g_utf8_collate(x->name, y->name);

    return by_name != 0 ? by_name : strcmp(x->code, y->code);
}

static void row_add(GPtrArray *rows, const ll_language_info *info)
{
    char *code = public_code(info->code);
    char *tail = strchr(code, '_');

    for (guint i = 0; i < rows->len; i++)
        if (strcmp(((SpellRow *)g_ptr_array_index(rows, i))->code, code) == 0) {
            g_free(code);
            return;
        }
    {
        SpellRow   *row    = g_new0(SpellRow, 1);
        const char *region = spell_look_up(spell_regions,
                                           G_N_ELEMENTS(spell_regions), code);

        row->code    = code;
        row->group   = language_group(info);
        row->name    = tail == NULL ? g_strdup(row->group)
                     : g_strdup_printf("%s (%s)", row->group,
                                       region != NULL ? region : tail + 1);
        row->grammar = (info->features & LL_FEATURE_GRAMMAR) != 0;
        g_ptr_array_add(rows, row);
    }
}

static JSValue spell_languages(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv)
{
    JSValue          array = JS_NewArray(ctx);
    GPtrArray       *rows  = g_ptr_array_new_with_free_func(row_free);
    char            *used  = bta_spell_code(NULL);
    ll_language_info info;
    size_t           count = 0;

    (void)this_val; (void)argc; (void)argv;
    if (catalogue != NULL)
        ll_engine_available_count(catalogue, &count);
    /* The one in use is not always one of the machine's own rows: a desktop in
     * es_AR with only the data of es uses it as es_AR. */
    if (used != NULL && find_language(used, &info))
        row_add(rows, &info);
    for (size_t i = 0; i < count; i++) {
        info = (ll_language_info)LL_LANGUAGE_INFO_INIT;
        /* Another thread may have made a shorter list meanwhile. */
        if (ll_engine_available_info(catalogue, i, &info) == LL_OK)
            row_add(rows, &info);
    }
    g_free(used);

    g_ptr_array_sort(rows, row_compare);
    for (guint i = 0; i < rows->len; i++) {
        const SpellRow *row    = g_ptr_array_index(rows, i);
        JSValue         object = JS_NewObject(ctx);

        JS_SetPropertyStr(ctx, object, "Code",  JS_NewString(ctx, row->code));
        JS_SetPropertyStr(ctx, object, "Name",  JS_NewString(ctx, row->name));
        JS_SetPropertyStr(ctx, object, "Group", JS_NewString(ctx, row->group));
        JS_SetPropertyStr(ctx, object, "Grammar", JS_NewBool(ctx, row->grammar));
        JS_SetPropertyUint32(ctx, array, i, object);
    }
    g_ptr_array_unref(rows);
    return array;
}

static JSValue spell_supports(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv)
{
    const char *given = NULL;
    char       *code;
    JSValue     out;

    (void)this_val;
    if (argc > 0 && !JS_IsUndefined(argv[0]) && !JS_IsNull(argv[0])) {
        given = JS_ToCString(ctx, argv[0]);
        if (given == NULL)
            return JS_EXCEPTION;
    }
    code = bta_spell_code(given);
    out  = JS_NewBool(ctx, code != NULL);
    g_free(code);
    if (given != NULL)
        JS_FreeCString(ctx, given);
    return out;
}

/* The word and the language of a verb about one word. */
static bool read_word(JSContext *ctx, int argc, JSValueConst *argv,
                      const char *who, const char **word, char **code)
{
    *word = NULL;
    *code = NULL;
    if (argc < 1) {
        JS_ThrowTypeError(ctx, "%s(word, [language]): expected a word", who);
        return false;
    }
    *word = JS_ToCString(ctx, argv[0]);
    if (*word == NULL)
        return false;
    if (read_language(ctx, argc > 1 ? argv[1] : JS_UNDEFINED, who, code))
        return true;
    JS_FreeCString(ctx, *word);
    return false;
}

static JSValue throw_why(JSContext *ctx, const char *who, char *why)
{
    bta_throw_text(ctx, "%s: %s", who, why);
    g_free(why);
    return JS_EXCEPTION;
}

static JSValue spell_check(JSContext *ctx, JSValueConst this_val,
                           int argc, JSValueConst *argv)
{
    const char    *word;
    char          *code, *why = NULL;
    SpellLanguage *language;
    bool           right = true;

    (void)this_val;
    if (!read_word(ctx, argc, argv, "Spell.Check", &word, &code))
        return JS_EXCEPTION;
    language = code != NULL ? acquire(code, false, &why) : NULL;
    if (language != NULL) {
        right = language->speller == NULL || *word == '\0' ||
                word_is_right(language->speller, word);
        g_rw_lock_reader_unlock(&lock);
    }
    g_free(code);
    JS_FreeCString(ctx, word);
    return why != NULL ? throw_why(ctx, "Spell.Check", why)
                       : JS_NewBool(ctx, right);
}

static JSValue spell_corrections(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv)
{
    const char    *word;
    char          *code, *why = NULL;
    char         **list = NULL;
    SpellLanguage *language;
    JSValue        array;

    (void)this_val;
    if (!read_word(ctx, argc, argv, "Spell.Corrections", &word, &code))
        return JS_EXCEPTION;
    language = code != NULL && *word != '\0' ? acquire(code, false, &why) : NULL;
    if (language != NULL) {
        if (language->speller != NULL)
            list = corrections_of(language->speller, word);
        g_rw_lock_reader_unlock(&lock);
    }
    g_free(code);
    JS_FreeCString(ctx, word);
    if (why != NULL)
        return throw_why(ctx, "Spell.Corrections", why);
    array = JS_NewArray(ctx);
    for (guint i = 0; list != NULL && list[i] != NULL; i++)
        JS_SetPropertyUint32(ctx, array, i, JS_NewString(ctx, list[i]));
    g_strfreev(list);
    return array;
}

static JSValue range_object(JSContext *ctx, const char *text,
                            const BtaSpellRange *r)
{
    JSValue object = JS_NewObject(ctx);

    JS_SetPropertyStr(ctx, object, "Word",
                      JS_NewStringLen(ctx, text + r->byte_start, r->byte_len));
    JS_SetPropertyStr(ctx, object, "Start", JS_NewInt32(ctx, (int)r->u16_start));
    JS_SetPropertyStr(ctx, object, "End",   JS_NewInt32(ctx, (int)r->u16_end));
    return object;
}

/* The ranges of a call, or NULL with an exception pending. */
static GArray *scan_call(JSContext *ctx, const SpellCall *call)
{
    SpellLanguage *language;
    GArray        *ranges = NULL;
    char          *why    = NULL;

    language = call->code != NULL && call->len > 0
             ? acquire(call->code, false, &why) : NULL;
    if (language != NULL) {
        if (language->speller != NULL)
            ranges = scan_words(language->speller, call->text, call->len,
                                (const ll_span *)(void *)call->spans->data,
                                call->spans->len);
        g_rw_lock_reader_unlock(&lock);
    }
    if (why != NULL) {
        throw_why(ctx, call->who, why);
        return NULL;
    }
    return ranges != NULL ? ranges
                          : g_array_new(FALSE, FALSE, sizeof(BtaSpellRange));
}

static JSValue spell_scan(JSContext *ctx, JSValueConst this_val,
                          int argc, JSValueConst *argv)
{
    SpellCall call = { .who = "Spell.Scan" };
    JSValue   out  = JS_EXCEPTION;
    GArray   *ranges;

    (void)this_val;
    if (read_call(ctx, argc > 0 ? argv[0] : JS_UNDEFINED,
                  argc > 1 ? argv[1] : JS_UNDEFINED, "Scan", &call) &&
        (ranges = scan_call(ctx, &call)) != NULL) {
        out = JS_NewArray(ctx);
        for (guint i = 0; i < ranges->len; i++)
            JS_SetPropertyUint32(ctx, out, i,
                range_object(ctx, call.text,
                             &g_array_index(ranges, BtaSpellRange, i)));
        g_array_unref(ranges);
    }
    call_clear(&call);
    return out;
}

static JSValue spell_word_at(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv)
{
    SpellCall call = { .who = "Spell.WordAt" };
    JSValue   out  = JS_EXCEPTION;
    GArray   *ranges;
    int       at;

    (void)this_val;
    if (argc < 2)
        return JS_ThrowTypeError(ctx,
            "Spell.WordAt(text, at, [language]): expected text and an index");
    if (!bta_to_int(ctx, argv[1], "Spell.WordAt", &at))
        return JS_EXCEPTION;
    if (read_call(ctx, argv[0], argc > 2 ? argv[2] : JS_UNDEFINED, "WordAt",
                  &call) &&
        (ranges = scan_call(ctx, &call)) != NULL) {
        out = JS_NULL;
        for (guint i = 0; i < ranges->len; i++) {
            BtaSpellRange *r = &g_array_index(ranges, BtaSpellRange, i);

            if (at >= (int)r->u16_start && at <= (int)r->u16_end) {
                out = range_object(ctx, call.text, r);
                break;
            }
        }
        g_array_unref(ranges);
    }
    call_clear(&call);
    return out;
}

static JSValue learn_call(JSContext *ctx, int argc, JSValueConst *argv,
                          const char *who, bool forever)
{
    const char *word;
    char       *code, *why = NULL;

    if (!read_word(ctx, argc, argv, who, &word, &code))
        return JS_EXCEPTION;
    if (code != NULL)
        why = bta_spell_learn(code, word, forever);
    g_free(code);
    JS_FreeCString(ctx, word);
    return why != NULL ? throw_why(ctx, who, why) : JS_UNDEFINED;
}

static JSValue spell_add(JSContext *ctx, JSValueConst this_val,
                         int argc, JSValueConst *argv)
{
    (void)this_val;
    return learn_call(ctx, argc, argv, "Spell.Add", true);
}

static JSValue spell_ignore(JSContext *ctx, JSValueConst this_val,
                            int argc, JSValueConst *argv)
{
    (void)this_val;
    return learn_call(ctx, argc, argv, "Spell.Ignore", false);
}

static JSValue match_object(JSContext *ctx, const ll_match *m,
                            const guint32 *units)
{
    JSValue object = JS_NewObject(ctx);
    JSValue list   = JS_NewArray(ctx);

    for (size_t i = 0; i < m->suggestion_count; i++)
        JS_SetPropertyUint32(ctx, list, (uint32_t)i,
                             JS_NewString(ctx, m->suggestions[i]));
    JS_SetPropertyStr(ctx, object, "Start",
                      JS_NewInt32(ctx, (int)units[m->from]));
    JS_SetPropertyStr(ctx, object, "End",
                      JS_NewInt32(ctx, (int)units[m->to]));
    JS_SetPropertyStr(ctx, object, "Message",
                      JS_NewString(ctx, m->message ? m->message : ""));
    JS_SetPropertyStr(ctx, object, "Corrections", list);
    JS_SetPropertyStr(ctx, object, "Rule",
                      JS_NewString(ctx, m->rule_id ? m->rule_id : ""));
    JS_SetPropertyStr(ctx, object, "Category",
                      JS_NewString(ctx, m->category_id ? m->category_id : ""));
    return object;
}

static JSValue spell_grammar(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv)
{
    SpellCall        call   = { .who = "Spell.Grammar" };
    JSValue          out    = JS_EXCEPTION;
    ll_result       *result = NULL;
    ll_language_info info;
    char            *why    = NULL;

    (void)this_val;
    if (read_call(ctx, argc > 0 ? argv[0] : JS_UNDEFINED,
                  argc > 1 ? argv[1] : JS_UNDEFINED, "Grammar", &call)) {
        /* A dictionary alone is not worth loading for this. */
        if (call.code != NULL && call.len > 0 &&
            find_language(call.code, &info) &&
            (info.features & LL_FEATURE_GRAMMAR))
            result = check_sentences(call.code, call.text, call.len,
                (const ll_span *)(void *)call.spans->data, call.spans->len,
                (const char *const *)call.rules->pdata, call.rules->len,
                NULL, &why);
        if (why != NULL) {
            throw_why(ctx, call.who, why);
        } else {
            size_t count = result != NULL ? ll_result_count(result) : 0;

            out = JS_NewArray(ctx);
            for (size_t i = 0; i < count; i++)
                JS_SetPropertyUint32(ctx, out, (uint32_t)i,
                    match_object(ctx, ll_result_get(result, i), call.units));
        }
        ll_result_free(result);
    }
    call_clear(&call);
    return out;
}

void bta_spell_cleanup(void)
{
    /* What an editor left running stops here; a `Task` is gone already. */
    g_atomic_int_set(&closing, 1);
    write_lock();
    g_clear_pointer(&loaded, g_hash_table_destroy);
    g_clear_pointer(&engine, ll_engine_free);
    g_clear_pointer(&personal, g_free);
    g_rw_lock_writer_unlock(&lock);
    g_clear_pointer(&catalogue, ll_engine_free);
    g_clear_pointer(&default_code, g_free);
}

#else /* no liblanguage at build time */

/* The same surface with nothing behind it: nothing is misspelt, there are no
 * corrections, and the one verb that would silently do nothing, assigning a
 * language, says why. */

static JSValue spell_get_available(JSContext *ctx, JSValueConst this_val)
{
    (void)ctx; (void)this_val;
    return JS_FALSE;
}

static JSValue spell_get_language(JSContext *ctx, JSValueConst this_val)
{
    (void)this_val;
    return JS_NewString(ctx, "");
}

static JSValue spell_set_language(JSContext *ctx, JSValueConst this_val,
                                  JSValueConst value)
{
    (void)this_val; (void)value;
    return JS_ThrowPlainError(ctx,
        "Spell.Language: this runtime was built without liblanguage; install it "
        "(https://github.com/liblanguage/liblanguage) and build again");
}

static JSValue spell_nothing(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv)
{
    (void)this_val; (void)argc; (void)argv;
    return JS_NewArray(ctx);
}
#define spell_languages   spell_nothing
#define spell_corrections spell_nothing
#define spell_scan        spell_nothing
#define spell_grammar     spell_nothing

static JSValue spell_supports(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv)
{
    (void)ctx; (void)this_val; (void)argc; (void)argv;
    return JS_FALSE;
}

static JSValue spell_check(JSContext *ctx, JSValueConst this_val,
                           int argc, JSValueConst *argv)
{
    (void)ctx; (void)this_val; (void)argc; (void)argv;
    return JS_TRUE;
}

static JSValue spell_word_at(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv)
{
    (void)ctx; (void)this_val; (void)argc; (void)argv;
    return JS_NULL;
}

static JSValue spell_add(JSContext *ctx, JSValueConst this_val,
                         int argc, JSValueConst *argv)
{
    (void)ctx; (void)this_val; (void)argc; (void)argv;
    return JS_UNDEFINED;
}
#define spell_ignore spell_add

void bta_spell_cleanup(void)
{
}

#endif

/* ------------------------------------------------------------ the global --- */

static const JSCFunctionListEntry spell_props[] = {
    /* Available
     *   `true` when this build has liblanguage and the language in use is on
     *   the machine. When it is false nothing is underlined and `Scan` and
     *   `Grammar` are empty; assigning `Language` says what is missing
     */
    JS_CGETSET_DEF("Available", spell_get_available, NULL),
    /* Language
     *   the language in use, such as `es_AR` or `en`: the desktop's own until
     *   one is assigned, and `""` goes back to it. **A region needs no
     *   dictionary of its own** when its language is here: `es_MX` is checked
     *   with `es`. Assigning one that is not on the machine throws
     */
    JS_CGETSET_DEF("Language", spell_get_language, spell_set_language),
    /* Languages() -> object[]
     *   the languages on this machine as `{ Code, Name, Group, Grammar }`,
     *   sorted by `Name`, which is what the language calls itself. `Code` is
     *   what every `language` here takes, `Group` the name without the
     *   region, and `Grammar` is `false` when there is only a dictionary: then
     *   `Scan` works and `Grammar` finds nothing. The one in use is always
     *   there
     */
    JS_CFUNC_DEF("Languages", 0, spell_languages),
    /* Supports([language]) -> boolean
     *   whether that language can be used here, also when `Languages` lists it
     *   under another region; with none or `""`, the one in use
     */
    JS_CFUNC_DEF("Supports", 1, spell_supports),
    /* Check(word, [language]) -> boolean
     *   whether the word is right. **No language means `true`**, so a missing
     *   one marks nothing rather than everything; ask `Available` first
     */
    JS_CFUNC_DEF("Check", 2, spell_check),
    /* Corrections(word, [language]) -> string[]
     *   the suggestions for a word, best first, at most ten. Empty when there
     *   are none rather than `null`
     */
    JS_CFUNC_DEF("Corrections", 2, spell_corrections),
    /* Scan(text, [options]) -> object[]
     *   the misspelt words of a text as `{ Word, Start, End }`, in order.
     *   **`Start` and `End` are JavaScript string indices** -- UTF-16 units,
     *   the ones `String.indexOf` and `slice` use -- and the range is
     *   `[Start, End)`. This is the call a surface that draws its own text
     *   uses, and it is quick enough to make while the person types. One
     *   letter alone and a word with a digit in it are never marked. `Skip` is
     *   what is not prose, as `Grammar` takes it, and a string instead of the
     *   options is the `Language`. **The first call loads the
     *   language**, up to a second or two; from a `Task` it does not stop the
     *   window, and the whole program shares what it loads
     *   @options Language, Skip
     */
    JS_CFUNC_DEF("Scan", 2, spell_scan),
    /* WordAt(text, at, [options]) -> object|null
     *   the misspelt word the JavaScript index `at` falls in, with the same
     *   `{ Word, Start, End }` shape, or `null` when that place is not one.
     *   What a right-click asks before `Corrections`. The options are `Scan`'s
     *   @options Language, Skip
     */
    JS_CFUNC_DEF("WordAt", 3, spell_word_at),
    /* Add(word, [language])
     *   adds the word to the person's **own dictionary**, where it stays
     *   across runs and counts in every language and every program that uses
     *   it. The explicit "add to dictionary" of a correction menu; use
     *   `Ignore` for this session only. Throws when it cannot be saved
     */
    JS_CFUNC_DEF("Add", 2, spell_add),
    /* Ignore(word, [language])
     *   stops marking the word, in that language, until the program ends
     */
    JS_CFUNC_DEF("Ignore", 2, spell_ignore),
    /* Grammar(text, [options]) -> { Start, End, Message, Corrections, Rule, Category }[]
     *   what is wrong with the sentences of a text rather than its words:
     *   agreement, tense, punctuation. In order, with `Start` and `End` as
     *   `Scan` answers them, a `Message` for the person and up to ten
     *   `Corrections` for the range. Spelling is left to `Scan`. **`Skip` is
     *   what is not prose**, a list of `{ Start, End }` in order and apart: a
     *   formula or a piece of code keeps its place in the sentence, nothing
     *   inside it is reported and no correction rewrites it; with `Hidden:
     *   true` the sentence reads as if it were not there, as for a footnote
     *   mark. `IgnoreRules` is a list of `Rule` names to leave out, and a name
     *   without its `[2]` is every rule of the group. A string instead of the
     *   options is the `Language`. Empty when the language
     *   has no grammar here. **It costs far more than `Scan`**, about a
     *   quarter of a second for a page: call it after a pause, or from a `Task`
     *   @options Language, Skip, IgnoreRules
     */
    JS_CFUNC_DEF("Grammar", 2, spell_grammar),
};

void bta_spell_init(JSContext *ctx, JSValue global)
{
    JSValue spell_object = JS_NewObject(ctx);

    JS_SetPropertyFunctionList(ctx, spell_object, spell_props,
                               G_N_ELEMENTS(spell_props));
    JS_SetPropertyStr(ctx, global, "Spell", spell_object);
}
