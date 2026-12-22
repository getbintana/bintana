/*
 * Spell -- libspelling's checker, as a global and as the editor's underline.
 *
 * **The checker and the underline are two different things.** libspelling's
 * `SpellingChecker` answers whether a word is in a dictionary, what its
 * corrections are, and how to add or ignore it; it needs no widget at all.
 * That half is what a canvas with its own text -- Math Paper's prose is drawn
 * by Pango, not by a `GtkTextView` -- uses through `Spell.Scan`. The underline
 * is the other half, and this file draws it with one `GtkTextTag` over either
 * editor's buffer: `TextEditor`'s plain `GtkTextView` and `SourceEditor`'s
 * `GtkSourceView` both have a `GtkTextBuffer`, and both get the same words
 * from the same scanner.
 *
 * **Why not `SpellingTextBufferAdapter`?** It is a `GtkSourceBuffer` object,
 * so a plain `TextEditor` would have to change its buffer to use it; and in
 * libspelling 0.4.10/0.4.11 its scanner stops at `attrslen - 1`, which leaves
 * the last word of a buffer that does not end in whitespace unchecked. The
 * scanner below includes that last attribute, and the tagger is the same code
 * `Spell.Scan` publishes. The adapter's incremental, threaded engine is the
 * better tool for a very large source file; a full pass here costs about
 * 160 ms on 315 000 characters (measured), after a 300 ms pause, which is the
 * right trade for one implementation that agrees with the global.
 *
 * **Optional at build time** (`BTA_HAVE_SPELLING`), the sqlite mould: without
 * libspelling every name still exists. `Spell.Available` is false, the query
 * verbs answer "nothing is misspelt", and assigning `Spell.Language` says
 * which package is missing. The console host and a worker build this file
 * without the library -- so `Spell` is there for `check` and for a test that
 * asks `Available` first -- and only `bintana-gui` links it.
 *
 * **Offsets are the caller's.** `Spell.Scan` answers JavaScript string indices
 * (UTF-16 units), which is what `String.indexOf` and Math Paper's `TextEdit`
 * count. The tagger needs character offsets instead, because
 * `gtk_text_buffer_get_iter_at_offset` counts characters; the scanner records
 * both while it walks, so neither side converts after the fact.
 */
#include "bta.h"

#include <string.h>

#ifdef BTA_HAVE_SPELLING
#include <libspelling.h>
#include <pango/pango.h>
#endif

/* --------------------------------------------------------------- state --- */

#ifdef BTA_HAVE_SPELLING

typedef struct {
    guint char_start;
    guint char_end;
    guint u16_start;
    guint u16_end;
    guint byte_start;
    guint byte_len;
} SpellRange;

typedef struct {
    GWeakRef         buffer;
    GtkTextTag      *tag;       /* owned by the buffer's tag table */
    SpellingChecker *checker;   /* owned when `language` names one, else NULL */
    char            *language;  /* "" follows Spell.Language */
    guint            timeout;
} SpellTagger;

typedef struct {
    bool              initialized;
    SpellingProvider *provider;       /* borrowed singleton */
    SpellingChecker  *default_checker;/* owned */
    GHashTable       *checkers;       /* code -> SpellingChecker* (owned) */
    GPtrArray        *taggers;        /* SpellTagger* (owned by their buffers) */
} SpellState;

static SpellState spell;

static void spell_tagger_schedule(SpellTagger *tagger, guint delay);

static void spell_state_init(void)
{
    if (spell.initialized)
        return;

    spelling_init();
    spell.initialized     = true;
    spell.provider        = spelling_provider_get_default();
    spell.default_checker = spelling_checker_new(spell.provider, NULL);
    spell.checkers        = g_hash_table_new_full(g_str_hash, g_str_equal,
                                                  g_free, g_object_unref);
    spell.taggers         = g_ptr_array_new();
}

static SpellingChecker *spell_default_checker(void)
{
    spell_state_init();
    return spell.default_checker;
}

/* A checker for an explicit dictionary code, or NULL when no dictionary of
 * that exact name is installed. Cached: a language menu may ask for the same
 * code on every keystroke, and loading a dictionary is not free. */
static SpellingChecker *spell_checker_for_code(const char *code)
{
    SpellingChecker *checker;

    spell_state_init();
    if (code == NULL || *code == '\0')
        return spell.default_checker;
    if (spell.provider == NULL ||
        !spelling_provider_supports_language(spell.provider, code))
        return NULL;

    checker = g_hash_table_lookup(spell.checkers, code);
    if (checker == NULL) {
        checker = spelling_checker_new(spell.provider, code);
        if (checker != NULL)
            g_hash_table_insert(spell.checkers, g_strdup(code), checker);
    }
    return checker;
}

static bool spell_has_dictionary(SpellingChecker *checker)
{
    return checker != NULL &&
           spelling_checker_get_language(checker) != NULL;
}

/* The scanner both `Spell.Scan` and the tagger use. It records a word's
 * byte range, its character range (for the buffer) and its UTF-16 range (for
 * JavaScript), so no caller has to convert one unit into another.
 *
 * The loop includes the final log attribute at `chars`, which is where the
 * last word of a buffer without trailing whitespace ends. That is the one
 * difference from libspelling's `spelling-job.c`, and the reason the editor
 * does not use its adapter. */
static GArray *spell_scan_ranges(const char *text, gsize len,
                                 SpellingChecker *checker)
{
    GArray       *out;
    PangoLogAttr *attrs;
    const char   *extra;
    const char   *p;
    int           chars;
    int           i;
    guint         u16;

    out = g_array_new(FALSE, FALSE, sizeof(SpellRange));
    if (text == NULL || len == 0 || !spell_has_dictionary(checker))
        return out;
    if (len > G_MAXINT)
        return out;

    chars = (int)g_utf8_strlen(text, len);
    attrs = g_new0(PangoLogAttr, (gsize)chars + 1);
    {
        const char    *code = spelling_checker_get_language(checker);
        PangoLanguage *lang = code && *code
                            ? pango_language_from_string(code)
                            : pango_language_get_default();

        pango_get_log_attrs(text, (int)len, -1, lang, attrs, chars + 1);
    }
    extra = spelling_checker_get_extra_word_chars(checker);
    p     = text;
    i     = 0;
    u16   = 0;

    while (i < chars) {
        const char *start_p;
        int         start_i;
        guint       start_u16;
        SpellRange  range;

        /* A word start, or a character the dictionary calls part of one
         * (`'` in English, the digits in `en_US`). */
        for (;;) {
            gunichar ch;

            if (i >= chars)
                break;
            if (attrs[i].is_word_start)
                break;
            ch = g_utf8_get_char(p);
            if (!attrs[i].is_white && extra != NULL &&
                g_utf8_strchr(extra, -1, ch) != NULL)
                break;
            p = g_utf8_next_char(p);
            u16 += ch > 0xFFFF ? 2u : 1u;
            i++;
        }
        if (i >= chars)
            break;

        start_p   = p;
        start_i   = i;
        start_u16 = u16;

        /* The word end, including the extra characters the dictionary joins
         * to the word (`words's` is one word, not two). */
        for (;;) {
            if (i <= chars && attrs[i].is_word_end) {
                bool skipped = false;

                while (i < chars && !attrs[i].is_white) {
                    gunichar ch = g_utf8_get_char(p);

                    if (extra == NULL || g_utf8_strchr(extra, -1, ch) == NULL)
                        break;
                    skipped = true;
                    p = g_utf8_next_char(p);
                    u16 += ch > 0xFFFF ? 2u : 1u;
                    i++;
                }
                if (skipped && i < chars && attrs[i].is_word_start)
                    continue;   /* the `s` after `words'` starts another run */
                break;
            }
            if (i >= chars)
                break;
            {
                gunichar ch = g_utf8_get_char(p);

                p = g_utf8_next_char(p);
                u16 += ch > 0xFFFF ? 2u : 1u;
                i++;
            }
        }

        if (i <= start_i) {
            /* A boundary at the same character would loop forever. */
            if (i < chars) {
                gunichar ch = g_utf8_get_char(p);

                p = g_utf8_next_char(p);
                u16 += ch > 0xFFFF ? 2u : 1u;
                i++;
            }
            continue;
        }

        range.byte_start = (guint)(start_p - text);
        range.byte_len   = (guint)(p - start_p);
        range.char_start = (guint)start_i;
        range.char_end   = (guint)i;
        range.u16_start  = start_u16;
        range.u16_end    = u16;

        if (!spelling_checker_check_word(checker, start_p, range.byte_len))
            g_array_append_val(out, range);
    }

    g_free(attrs);
    return out;
}

/* ------------------------------------------------------------- tagger --- */

static void spell_tagger_free(gpointer data)
{
    SpellTagger *tagger = data;
    GtkTextBuffer *buffer;

    if (tagger == NULL)
        return;
    if (tagger->timeout != 0) {
        g_source_remove(tagger->timeout);
        tagger->timeout = 0;
    }
    if (spell.taggers != NULL)
        g_ptr_array_remove_fast(spell.taggers, tagger);

    buffer = g_weak_ref_get(&tagger->buffer);
    if (buffer != NULL) {
        if (tagger->tag != NULL) {
            GtkTextTagTable *table = gtk_text_buffer_get_tag_table(buffer);

            if (table != NULL)
                gtk_text_tag_table_remove(table, tagger->tag);
        }
        g_object_unref(buffer);
    }
    tagger->tag = NULL;
    g_clear_object(&tagger->checker);
    g_free(tagger->language);
    g_weak_ref_clear(&tagger->buffer);
    g_free(tagger);
}

static void spell_tagger_scan(SpellTagger *tagger)
{
    GtkTextBuffer *buffer;
    GtkTextIter    begin, end;
    char          *text;
    gsize          len;
    GArray        *ranges;
    SpellingChecker *checker;

    buffer = g_weak_ref_get(&tagger->buffer);
    if (buffer == NULL || tagger->tag == NULL) {
        if (buffer != NULL)
            g_object_unref(buffer);
        return;
    }

    gtk_text_buffer_get_bounds(buffer, &begin, &end);
    gtk_text_buffer_remove_tag(buffer, tagger->tag, &begin, &end);

    text = gtk_text_buffer_get_text(buffer, &begin, &end, TRUE);
    if (text == NULL) {
        g_object_unref(buffer);
        return;
    }
    len = strlen(text);
    checker = tagger->checker != NULL ? tagger->checker
                                      : spell_default_checker();
    ranges = spell_scan_ranges(text, len, checker);

    for (guint i = 0; i < ranges->len; i++) {
        SpellRange *r = &g_array_index(ranges, SpellRange, i);
        GtkTextIter a, b;

        gtk_text_buffer_get_iter_at_offset(buffer, &a, (int)r->char_start);
        gtk_text_buffer_get_iter_at_offset(buffer, &b, (int)r->char_end);
        gtk_text_buffer_apply_tag(buffer, tagger->tag, &a, &b);
    }

    g_array_free(ranges, TRUE);
    g_free(text);
    g_object_unref(buffer);
}

static gboolean spell_tagger_timeout(gpointer data)
{
    SpellTagger *tagger = data;

    tagger->timeout = 0;
    spell_tagger_scan(tagger);
    return G_SOURCE_REMOVE;
}

static void spell_tagger_schedule(SpellTagger *tagger, guint delay)
{
    if (tagger == NULL)
        return;
    if (tagger->timeout != 0) {
        g_source_remove(tagger->timeout);
        tagger->timeout = 0;
    }
    tagger->timeout = g_timeout_add_full(G_PRIORITY_LOW, delay,
                                          spell_tagger_timeout, tagger, NULL);
}

static SpellTagger *spell_tagger_new(GtkTextBuffer *buffer)
{
    SpellTagger *tagger;
    GdkRGBA      colour;

    spell_state_init();
    tagger = g_new0(SpellTagger, 1);
    g_weak_ref_init(&tagger->buffer, buffer);
    gdk_rgba_parse(&colour, "#e01b24");
    tagger->tag = gtk_text_buffer_create_tag(buffer, NULL,
                                             "underline",
                                             PANGO_UNDERLINE_ERROR_LINE,
                                             "underline-rgba", &colour,
                                             NULL);
    g_ptr_array_add(spell.taggers, tagger);
    g_object_set_data_full(G_OBJECT(buffer), "bta-spell-tagger",
                           tagger, spell_tagger_free);
    return tagger;
}

static void spell_tagger_set_language(SpellTagger *tagger, const char *code)
{
    const char *want = code != NULL ? code : "";

    if (g_strcmp0(tagger->language, want) == 0)
        return;

    g_free(tagger->language);
    tagger->language = g_strdup(want);
    g_clear_object(&tagger->checker);
    if (want[0] != '\0') {
        /* The cache owns one reference; this tagger needs its own. */
        tagger->checker = spell_checker_for_code(want);
        if (tagger->checker != NULL)
            g_object_ref(tagger->checker);
    }
    spell_tagger_schedule(tagger, 0);
}

/* Every tagger whose language follows `Spell.Language` has to be rescanned
 * when it changes; one with an explicit code keeps its own dictionary. */
static void spell_taggers_rescan(bool only_default)
{
    if (spell.taggers == NULL)
        return;
    for (guint i = 0; i < spell.taggers->len; i++) {
        SpellTagger *tagger = g_ptr_array_index(spell.taggers, i);

        if (tagger == NULL)
            continue;
        if (only_default && tagger->language != NULL && tagger->language[0] != '\0')
            continue;
        spell_tagger_schedule(tagger, 0);
    }
}

/* ----------------------------------------------------- the correction menu --- */

typedef enum {
    SPELL_REPLACE,
    SPELL_ADD,
    SPELL_IGNORE
} SpellActionKind;

typedef struct {
    GtkTextBuffer   *buffer;
    SpellingChecker *checker;
    guint            start;
    guint            end;
    char            *word;
    SpellActionKind  kind;
} SpellAction;

static void spell_action_free(gpointer data, GClosure *closure)
{
    SpellAction *action = data;

    (void)closure;
    if (action == NULL)
        return;
    g_clear_object(&action->buffer);
    g_clear_object(&action->checker);
    g_free(action->word);
    g_free(action);
}

static void spell_action_clicked(GtkButton *button, gpointer data)
{
    SpellAction *action = data;
    SpellTagger *tagger;
    GtkWidget   *popover;

    if (action->kind == SPELL_REPLACE) {
        GtkTextIter begin, end;

        gtk_text_buffer_get_iter_at_offset(action->buffer, &begin,
                                           (int)action->start);
        gtk_text_buffer_get_iter_at_offset(action->buffer, &end,
                                           (int)action->end);
        gtk_text_buffer_begin_user_action(action->buffer);
        gtk_text_buffer_delete(action->buffer, &begin, &end);
        gtk_text_buffer_insert(action->buffer, &begin,
                               action->word, -1);
        gtk_text_buffer_end_user_action(action->buffer);
    } else if (action->checker != NULL) {
        /* `Add` is written to the person's word list, `Ignore` is the
         * session's. */
        if (action->kind == SPELL_ADD)
            spelling_checker_add_word(action->checker, action->word);
        else
            spelling_checker_ignore_word(action->checker, action->word);
        spell_taggers_rescan(false);
    }

    tagger = g_object_get_data(G_OBJECT(action->buffer), "bta-spell-tagger");
    if (tagger != NULL)
        spell_tagger_schedule(tagger, 0);

    popover = gtk_widget_get_ancestor(GTK_WIDGET(button), GTK_TYPE_POPOVER);
    if (popover != NULL)
        gtk_popover_popdown(GTK_POPOVER(popover));
}

static SpellAction *spell_action_new(GtkTextBuffer *buffer,
                                     SpellingChecker *checker,
                                     guint start, guint end,
                                     const char *word, SpellActionKind kind)
{
    SpellAction *action = g_new0(SpellAction, 1);

    action->buffer  = g_object_ref(buffer);
    action->checker = checker != NULL ? g_object_ref(checker) : NULL;
    action->start   = start;
    action->end     = end;
    action->word    = g_strdup(word);
    action->kind    = kind;
    return action;
}

static GtkWidget *spell_menu_button(const char *label, SpellAction *action)
{
    GtkWidget *button = gtk_button_new_with_label(label);

    gtk_button_set_has_frame(GTK_BUTTON(button), FALSE);
    gtk_widget_set_halign(button, GTK_ALIGN_START);
    g_signal_connect_data(button, "clicked",
                          G_CALLBACK(spell_action_clicked), action,
                          spell_action_free, 0);
    return button;
}

/* The menu a right-click opens on a misspelt word. It is built for the click
 * and goes when it closes: no menu outlives the word it was about. */
static void spell_show_menu(GtkWidget *view, guint start, guint end,
                            const char *word, SpellingChecker *checker,
                            char **corrections, double x, double y)
{
    GtkWidget  *popover = gtk_popover_new();
    GtkWidget  *box     = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    GtkWidget  *label;
    char       *markup;
    GdkRectangle at = { (int)x, (int)y, 1, 1 };
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));

    gtk_widget_set_margin_start(box, 6);
    gtk_widget_set_margin_end(box, 6);
    gtk_widget_set_margin_top(box, 6);
    gtk_widget_set_margin_bottom(box, 6);
    gtk_popover_set_child(GTK_POPOVER(popover), box);

    markup = g_markup_printf_escaped("<b>%s</b>", word);
    label  = gtk_label_new(NULL);
    gtk_label_set_markup(GTK_LABEL(label), markup);
    gtk_widget_set_halign(label, GTK_ALIGN_START);
    gtk_widget_set_margin_bottom(label, 4);
    gtk_box_append(GTK_BOX(box), label);
    g_free(markup);

    if (corrections != NULL && corrections[0] != NULL) {
        for (guint i = 0; corrections[i] != NULL && i < 10; i++) {
            SpellAction *action = spell_action_new(buffer, checker, start, end,
                                                   corrections[i], SPELL_REPLACE);
            gtk_box_append(GTK_BOX(box),
                           spell_menu_button(corrections[i], action));
        }
    } else {
        GtkWidget *none = gtk_label_new("No suggestions");
        gtk_widget_set_halign(none, GTK_ALIGN_START);
        gtk_widget_set_sensitive(none, FALSE);
        gtk_box_append(GTK_BOX(box), none);
    }

    gtk_box_append(GTK_BOX(box), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
    gtk_box_append(GTK_BOX(box),
                   spell_menu_button("Add to dictionary",
                                     spell_action_new(buffer, checker, start, end,
                                                      word, SPELL_ADD)));
    gtk_box_append(GTK_BOX(box),
                   spell_menu_button("Ignore",
                                     spell_action_new(buffer, checker, start, end,
                                                      word, SPELL_IGNORE)));

    gtk_widget_set_parent(popover, view);
    gtk_popover_set_position(GTK_POPOVER(popover), GTK_POS_BOTTOM);
    gtk_popover_set_pointing_to(GTK_POPOVER(popover), &at);
    g_signal_connect_swapped(popover, "closed",
                             G_CALLBACK(gtk_widget_unparent), popover);
    gtk_popover_popup(GTK_POPOVER(popover));
}

static void spell_on_right_click(GtkGestureClick *gesture, int n_press,
                                 double x, double y, gpointer data)
{
    GtkWidget     *view = data;
    GtkTextBuffer *buffer;
    SpellTagger   *tagger;
    SpellingChecker *checker;
    GtkTextIter    iter;
    int            bx, by;
    guint          offset;
    GtkTextIter    begin, end;
    char          *text;
    GArray        *ranges;
    guint          start = 0, stop = 0;
    char          *word = NULL;

    (void)n_press;
    if (view == NULL ||
        !GPOINTER_TO_INT(g_object_get_data(G_OBJECT(view), "bta-spell-enabled")))
        return;
    buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
    tagger = g_object_get_data(G_OBJECT(buffer), "bta-spell-tagger");
    if (tagger == NULL)
        return;
    checker = tagger->language != NULL && tagger->language[0] != '\0'
            ? tagger->checker : spell_default_checker();
    if (!spell_has_dictionary(checker))
        return;

    gtk_text_view_window_to_buffer_coords(GTK_TEXT_VIEW(view),
                                          GTK_TEXT_WINDOW_WIDGET,
                                          (int)x, (int)y, &bx, &by);
    gtk_text_view_get_iter_at_location(GTK_TEXT_VIEW(view), &iter, bx, by);
    offset = (guint)gtk_text_iter_get_offset(&iter);

    gtk_text_buffer_get_bounds(buffer, &begin, &end);
    text = gtk_text_buffer_get_text(buffer, &begin, &end, TRUE);
    if (text == NULL)
        return;
    ranges = spell_scan_ranges(text, strlen(text), checker);
    for (guint i = 0; i < ranges->len; i++) {
        SpellRange *r = &g_array_index(ranges, SpellRange, i);

        if (offset >= r->char_start && offset <= r->char_end) {
            start = r->char_start;
            stop  = r->char_end;
            word  = g_strndup(text + r->byte_start, r->byte_len);
            break;
        }
    }
    g_array_free(ranges, TRUE);
    g_free(text);
    if (word == NULL)
        return;

    {
        char **corrections = spelling_checker_list_corrections(checker, word);

        spell_show_menu(view, start, stop, word, checker, corrections, x, y);
        g_strfreev(corrections);
    }
    g_free(word);
}

/* ---------------------------------------------------- JS: the scanner --- */

static JSValue spell_get_available(JSContext *ctx, JSValueConst this_val)
{
    (void)this_val;
    return JS_NewBool(ctx, spell_has_dictionary(spell_default_checker()));
}

static JSValue spell_get_language(JSContext *ctx, JSValueConst this_val)
{
    SpellingChecker *checker = spell_default_checker();
    const char      *code    = checker ? spelling_checker_get_language(checker)
                                       : NULL;

    (void)this_val;
    return JS_NewString(ctx, code ? code : "");
}

/* Resolve the optional language argument. On failure an exception is pending
 * and NULL is returned; otherwise `*owned` is a string the caller frees, or
 * NULL when the default checker was used. */
static SpellingChecker *spell_argument_checker(JSContext *ctx, JSValueConst value,
                                               const char **owned)
{
    const char *code;
    SpellingChecker *checker;

    *owned = NULL;
    if (JS_IsUndefined(value) || JS_IsNull(value))
        return spell_default_checker();

    code = JS_ToCString(ctx, value);
    if (code == NULL)
        return NULL;
    if (*code == '\0') {
        JS_FreeCString(ctx, code);
        return spell_default_checker();
    }
    checker = spell_checker_for_code(code);
    if (checker == NULL) {
        JS_ThrowPlainError(ctx,
            "Spell: no dictionary for \"%s\"; Spell.Languages lists the installed ones",
            code);
        JS_FreeCString(ctx, code);
        return NULL;
    }
    *owned = code;
    return checker;
}

static JSValue spell_set_language(JSContext *ctx, JSValueConst this_val,
                                  JSValueConst value)
{
    const char *code;
    const char *want;
    SpellingChecker *checker = spell_default_checker();

    (void)this_val;
    code = JS_ToCString(ctx, value);
    if (code == NULL)
        return JS_EXCEPTION;

    spell_state_init();
    want = *code != '\0' ? code
                         : spelling_provider_get_default_code(spell.provider);
    if (want == NULL || *want == '\0' ||
        !spelling_provider_supports_language(spell.provider, want)) {
        JSValue error = JS_ThrowPlainError(ctx,
            "Spell.Language: no dictionary for \"%s\"; install one or choose a code from Spell.Languages",
            want != NULL && *want != '\0' ? want : code);
        JS_FreeCString(ctx, code);
        return error;
    }
    if (g_strcmp0(spelling_checker_get_language(checker), want) != 0) {
        spelling_checker_set_language(checker, want);
        spell_taggers_rescan(true);
    }
    JS_FreeCString(ctx, code);
    return JS_UNDEFINED;
}

static void spell_push_language(JSContext *ctx, JSValue array, guint index,
                                const char *code, const char *name,
                                const char *group)
{
    JSValue object = JS_NewObject(ctx);

    JS_SetPropertyStr(ctx, object, "Code", JS_NewString(ctx, code ? code : ""));
    JS_SetPropertyStr(ctx, object, "Name", JS_NewString(ctx, name ? name : ""));
    JS_SetPropertyStr(ctx, object, "Group", JS_NewString(ctx, group ? group : ""));
    JS_SetPropertyUint32(ctx, array, index, object);
}

/*
 * **The dictionary in use is listed even when libspelling leaves it out.**
 * Below 0.4.5 its Enchant provider lists a dictionary only when ICU can name
 * it in the first of `g_get_language_names()`, and it took ICU's *warning* for
 * a failure (`status == U_ZERO_ERROR`, made `U_SUCCESS (status)` in 0.4.5):
 * under `C` -- a CI runner, `LANGUAGE=C` -- every name is a warning, so
 * Ubuntu 24.04's 0.2.0 listed nothing while `en_US` was installed, in use and
 * checking words. A program that builds its menu from `Languages` then had
 * no language and an `Available` of `true`. The list cannot be rebuilt from
 * here, but the one dictionary the checker holds is known, so it is added,
 * named by its code. docs/issues/UPSTREAM-libspelling-unnamed-languages.md.
 */
static void spell_push_in_use(JSContext *ctx, JSValue array, guint index,
                              GHashTable *listed)
{
    SpellingChecker *checker = spell_default_checker();
    const char      *code    = checker ? spelling_checker_get_language(checker)
                                       : NULL;

    if (code == NULL || *code == '\0' || g_hash_table_contains(listed, code) ||
        !spelling_provider_supports_language(spell.provider, code))
        return;
    spell_push_language(ctx, array, index, code, code, "");
}

static JSValue spell_languages(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv)
{
    JSValue     array = JS_NewArray(ctx);
    guint       index = 0;
    GHashTable *listed;

    (void)this_val; (void)argc; (void)argv;
    spell_state_init();
    if (spell.provider == NULL)
        return array;
    listed = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);

#if SPELLING_CHECK_VERSION(0,3,0)
    {
        GListModel *model = spelling_provider_list_languages(spell.provider);

        if (model != NULL) {
            guint n = g_list_model_get_n_items(model);

            for (guint i = 0; i < n; i++) {
                SpellingLanguage *language = g_list_model_get_item(model, i);

                if (language == NULL)
                    continue;
                spell_push_language(ctx, array, index++,
                                    spelling_language_get_code(language),
                                    spelling_language_get_name(language),
                                    spelling_language_get_group(language));
                if (spelling_language_get_code(language))
                    g_hash_table_add(listed,
                                     g_strdup(spelling_language_get_code(language)));
                g_object_unref(language);
            }
            g_object_unref(model);
        }
    }
#else
    {
        GPtrArray *languages = spelling_provider_list_languages(spell.provider);

        if (languages != NULL) {
            for (guint i = 0; i < languages->len; i++) {
                SpellingLanguageInfo *language = g_ptr_array_index(languages, i);

                spell_push_language(ctx, array, index++,
                                    spelling_language_info_get_code(language),
                                    spelling_language_info_get_name(language),
                                    spelling_language_info_get_group(language));
                if (spelling_language_info_get_code(language))
                    g_hash_table_add(listed,
                                     g_strdup(spelling_language_info_get_code(language)));
            }
            g_ptr_array_unref(languages);
        }
    }
#endif
    spell_push_in_use(ctx, array, index, listed);
    g_hash_table_destroy(listed);
    return array;
}

static JSValue spell_supports(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv)
{
    const char *code;
    bool        supported;

    (void)this_val;
    if (argc < 1)
        return JS_NewBool(ctx, spell_has_dictionary(spell_default_checker()));
    code = JS_ToCString(ctx, argv[0]);
    if (code == NULL)
        return JS_EXCEPTION;
    spell_state_init();
    supported = *code == '\0'
              ? spell_has_dictionary(spell.default_checker)
              : spell.provider != NULL &&
                spelling_provider_supports_language(spell.provider, code);
    JS_FreeCString(ctx, code);
    return JS_NewBool(ctx, supported);
}

static JSValue spell_check(JSContext *ctx, JSValueConst this_val,
                           int argc, JSValueConst *argv)
{
    const char *word;
    const char *owned = NULL;
    SpellingChecker *checker;
    bool ok;

    (void)this_val;
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "Spell.Check(word, [language]): expected a word");
    word = JS_ToCString(ctx, argv[0]);
    if (word == NULL)
        return JS_EXCEPTION;
    checker = spell_argument_checker(ctx, argc > 1 ? argv[1] : JS_UNDEFINED,
                                     &owned);
    if (checker == NULL) {
        JS_FreeCString(ctx, word);
        return JS_EXCEPTION;
    }
    ok = !spell_has_dictionary(checker) ||
         spelling_checker_check_word(checker, word, -1);
    JS_FreeCString(ctx, word);
    if (owned != NULL)
        JS_FreeCString(ctx, owned);
    return JS_NewBool(ctx, ok);
}

static JSValue spell_corrections(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv)
{
    const char *word;
    const char *owned = NULL;
    SpellingChecker *checker;
    char **list;
    JSValue array = JS_NewArray(ctx);

    (void)this_val;
    if (argc < 1)
        return JS_ThrowTypeError(ctx,
            "Spell.Corrections(word, [language]): expected a word");
    word = JS_ToCString(ctx, argv[0]);
    if (word == NULL) {
        JS_FreeValue(ctx, array);
        return JS_EXCEPTION;
    }
    checker = spell_argument_checker(ctx, argc > 1 ? argv[1] : JS_UNDEFINED,
                                     &owned);
    if (checker == NULL) {
        JS_FreeCString(ctx, word);
        JS_FreeValue(ctx, array);
        return JS_EXCEPTION;
    }
    list = spell_has_dictionary(checker)
         ? spelling_checker_list_corrections(checker, word) : NULL;
    if (list != NULL) {
        for (guint i = 0; list[i] != NULL && i < 10; i++)
            JS_SetPropertyUint32(ctx, array, i, JS_NewString(ctx, list[i]));
        g_strfreev(list);
    }
    JS_FreeCString(ctx, word);
    if (owned != NULL)
        JS_FreeCString(ctx, owned);
    return array;
}

static JSValue spell_scan(JSContext *ctx, JSValueConst this_val,
                          int argc, JSValueConst *argv)
{
    const char *text;
    const char *owned = NULL;
    size_t      len;
    SpellingChecker *checker;
    GArray     *ranges;
    JSValue     array;

    (void)this_val;
    if (argc < 1 || (JS_IsNull(argv[0]) || JS_IsUndefined(argv[0])))
        return JS_ThrowTypeError(ctx,
            "Spell.Scan(text, [language]): expected text");
    text = JS_ToCStringLen(ctx, &len, argv[0]);
    if (text == NULL)
        return JS_EXCEPTION;
    checker = spell_argument_checker(ctx, argc > 1 ? argv[1] : JS_UNDEFINED,
                                     &owned);
    if (checker == NULL) {
        JS_FreeCString(ctx, text);
        return JS_EXCEPTION;
    }

    array  = JS_NewArray(ctx);
    ranges = spell_scan_ranges(text, len, checker);
    for (guint i = 0; i < ranges->len; i++) {
        SpellRange *r = &g_array_index(ranges, SpellRange, i);
        JSValue     object = JS_NewObject(ctx);

        JS_SetPropertyStr(ctx, object, "Word",
                          JS_NewStringLen(ctx, text + r->byte_start, r->byte_len));
        JS_SetPropertyStr(ctx, object, "Start", JS_NewInt32(ctx, (int)r->u16_start));
        JS_SetPropertyStr(ctx, object, "End",   JS_NewInt32(ctx, (int)r->u16_end));
        JS_SetPropertyUint32(ctx, array, i, object);
    }
    g_array_free(ranges, TRUE);
    JS_FreeCString(ctx, text);
    if (owned != NULL)
        JS_FreeCString(ctx, owned);
    return array;
}

static JSValue spell_word_at(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv)
{
    const char *text;
    const char *owned = NULL;
    size_t      len;
    int         at;
    SpellingChecker *checker;
    GArray     *ranges;
    JSValue     answer = JS_NULL;

    (void)this_val;
    if (argc < 2 || (JS_IsNull(argv[0]) || JS_IsUndefined(argv[0])))
        return JS_ThrowTypeError(ctx,
            "Spell.WordAt(text, at, [language]): expected text and an index");
    if (!bta_to_int(ctx, argv[1], "Spell.WordAt", &at))
        return JS_EXCEPTION;
    text = JS_ToCStringLen(ctx, &len, argv[0]);
    if (text == NULL)
        return JS_EXCEPTION;
    if (at < 0) {
        JS_FreeCString(ctx, text);
        return JS_NULL;
    }
    checker = spell_argument_checker(ctx, argc > 2 ? argv[2] : JS_UNDEFINED,
                                     &owned);
    if (checker == NULL) {
        JS_FreeCString(ctx, text);
        return JS_EXCEPTION;
    }

    ranges = spell_scan_ranges(text, len, checker);
    for (guint i = 0; i < ranges->len; i++) {
        SpellRange *r = &g_array_index(ranges, SpellRange, i);

        if ((guint)at >= r->u16_start && (guint)at <= r->u16_end) {
            JSValue object = JS_NewObject(ctx);

            JS_SetPropertyStr(ctx, object, "Word",
                              JS_NewStringLen(ctx, text + r->byte_start, r->byte_len));
            JS_SetPropertyStr(ctx, object, "Start", JS_NewInt32(ctx, (int)r->u16_start));
            JS_SetPropertyStr(ctx, object, "End",   JS_NewInt32(ctx, (int)r->u16_end));
            answer = object;
            break;
        }
    }
    g_array_free(ranges, TRUE);
    JS_FreeCString(ctx, text);
    if (owned != NULL)
        JS_FreeCString(ctx, owned);
    return answer;
}

static JSValue spell_add(JSContext *ctx, JSValueConst this_val,
                         int argc, JSValueConst *argv)
{
    const char *word;
    const char *owned = NULL;
    SpellingChecker *checker;

    (void)this_val;
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "Spell.Add(word, [language]): expected a word");
    word = JS_ToCString(ctx, argv[0]);
    if (word == NULL)
        return JS_EXCEPTION;
    checker = spell_argument_checker(ctx, argc > 1 ? argv[1] : JS_UNDEFINED,
                                     &owned);
    if (checker == NULL) {
        JS_FreeCString(ctx, word);
        return JS_EXCEPTION;
    }
    if (spell_has_dictionary(checker)) {
        spelling_checker_add_word(checker, word);
        spell_taggers_rescan(false);
    }
    JS_FreeCString(ctx, word);
    if (owned != NULL)
        JS_FreeCString(ctx, owned);
    return JS_UNDEFINED;
}

static JSValue spell_ignore(JSContext *ctx, JSValueConst this_val,
                            int argc, JSValueConst *argv)
{
    const char *word;
    const char *owned = NULL;
    SpellingChecker *checker;

    (void)this_val;
    if (argc < 1)
        return JS_ThrowTypeError(ctx,
            "Spell.Ignore(word, [language]): expected a word");
    word = JS_ToCString(ctx, argv[0]);
    if (word == NULL)
        return JS_EXCEPTION;
    checker = spell_argument_checker(ctx, argc > 1 ? argv[1] : JS_UNDEFINED,
                                     &owned);
    if (checker == NULL) {
        JS_FreeCString(ctx, word);
        return JS_EXCEPTION;
    }
    if (spell_has_dictionary(checker)) {
        spelling_checker_ignore_word(checker, word);
        spell_taggers_rescan(false);
    }
    JS_FreeCString(ctx, word);
    if (owned != NULL)
        JS_FreeCString(ctx, owned);
    return JS_UNDEFINED;
}

/* ------------------------------------------------------- editor plumbing --- */

static void spell_install_click(GtkWidget *view)
{
    GtkGesture *click;

    if (g_object_get_data(G_OBJECT(view), "bta-spell-click") != NULL)
        return;
    click = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click),
                                  GDK_BUTTON_SECONDARY);
    g_signal_connect(click, "pressed", G_CALLBACK(spell_on_right_click), view);
    gtk_widget_add_controller(view, GTK_EVENT_CONTROLLER(click));
    g_object_set_data(G_OBJECT(view), "bta-spell-click", click);
}

bool bta_spell_editor_enabled(BtaWidget *w)
{
    if (w == NULL || w->inner == NULL)
        return false;
    return GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w->inner),
                                             "bta-spell-enabled")) != 0;
}

void bta_spell_editor_set(BtaWidget *w, bool on)
{
    GtkTextBuffer *buffer;
    SpellTagger   *tagger;
    const char    *language;

    if (w == NULL || w->inner == NULL || !GTK_IS_TEXT_VIEW(w->inner))
        return;

    g_object_set_data(G_OBJECT(w->inner), "bta-spell-enabled",
                      GINT_TO_POINTER(on ? 1 : 0));
    buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(w->inner));
    if (!on) {
        g_object_set_data(G_OBJECT(buffer), "bta-spell-tagger", NULL);
        return;
    }

    tagger = g_object_get_data(G_OBJECT(buffer), "bta-spell-tagger");
    if (tagger == NULL)
        tagger = spell_tagger_new(buffer);
    spell_install_click(w->inner);
    language = g_object_get_data(G_OBJECT(w->inner), "bta-spell-language");
    spell_tagger_set_language(tagger, language != NULL ? language : "");
}

void bta_spell_editor_set_language(BtaWidget *w, const char *language)
{
    SpellTagger *tagger;

    if (w == NULL || w->inner == NULL)
        return;
    g_object_set_data_full(G_OBJECT(w->inner), "bta-spell-language",
                           language != NULL && *language != '\0'
                               ? g_strdup(language) : NULL, g_free);

    if (!bta_spell_editor_enabled(w))
        return;
    tagger = g_object_get_data(G_OBJECT(gtk_text_view_get_buffer(
                                   GTK_TEXT_VIEW(w->inner))),
                               "bta-spell-tagger");
    if (tagger != NULL)
        spell_tagger_set_language(tagger, language != NULL ? language : "");
}

const char *bta_spell_editor_language(BtaWidget *w)
{
    const char *language;

    if (w == NULL || w->inner == NULL)
        return "";
    language = g_object_get_data(G_OBJECT(w->inner), "bta-spell-language");
    return language != NULL ? language : "";
}

void bta_spell_buffer_changed(GtkTextBuffer *buffer)
{
    SpellTagger *tagger;

    if (buffer == NULL)
        return;
    tagger = g_object_get_data(G_OBJECT(buffer), "bta-spell-tagger");
    if (tagger != NULL)
        spell_tagger_schedule(tagger, 300);
}

#else /* no libspelling at build time */

/* The same surface, with no checker behind it. The query verbs say the honest
 * thing -- nothing is misspelt, there are no corrections -- and the one verb
 * that would silently do nothing, assigning a language, says why. */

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
        "Spell.Language: this runtime was built without libspelling; install "
        "its development package (libspelling-1-dev or libspelling-devel) and build again");
}

static JSValue spell_languages(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv)
{
    (void)this_val; (void)argc; (void)argv;
    return JS_NewArray(ctx);
}

static JSValue spell_supports(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv)
{
    (void)this_val; (void)argc; (void)argv;
    return JS_FALSE;
}

static JSValue spell_check(JSContext *ctx, JSValueConst this_val,
                           int argc, JSValueConst *argv)
{
    (void)this_val; (void)argc; (void)argv;
    return JS_TRUE;
}

static JSValue spell_corrections(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv)
{
    (void)this_val; (void)argc; (void)argv;
    return JS_NewArray(ctx);
}

static JSValue spell_scan(JSContext *ctx, JSValueConst this_val,
                          int argc, JSValueConst *argv)
{
    (void)this_val; (void)argc; (void)argv;
    return JS_NewArray(ctx);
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

static JSValue spell_ignore(JSContext *ctx, JSValueConst this_val,
                            int argc, JSValueConst *argv)
{
    (void)ctx; (void)this_val; (void)argc; (void)argv;
    return JS_UNDEFINED;
}

bool bta_spell_editor_enabled(BtaWidget *w)
{
    if (w == NULL || w->inner == NULL)
        return false;
    return GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w->inner),
                                             "bta-spell-enabled")) != 0;
}

void bta_spell_editor_set(BtaWidget *w, bool on)
{
    if (w == NULL || w->inner == NULL)
        return;
    g_object_set_data(G_OBJECT(w->inner), "bta-spell-enabled",
                      GINT_TO_POINTER(on ? 1 : 0));
}

void bta_spell_editor_set_language(BtaWidget *w, const char *language)
{
    if (w == NULL || w->inner == NULL)
        return;
    g_object_set_data_full(G_OBJECT(w->inner), "bta-spell-language",
                           language != NULL && *language != '\0'
                               ? g_strdup(language) : NULL, g_free);
}

const char *bta_spell_editor_language(BtaWidget *w)
{
    const char *language;

    if (w == NULL || w->inner == NULL)
        return "";
    language = g_object_get_data(G_OBJECT(w->inner), "bta-spell-language");
    return language != NULL ? language : "";
}

void bta_spell_buffer_changed(GtkTextBuffer *buffer)
{
    (void)buffer;
}

#endif

/* ------------------------------------------------------------ the global --- */

static const JSCFunctionListEntry spell_props[] = {
    /* Available
     *   `true` when this build has libspelling and the current language has a
     *   dictionary. When it is false nothing is underlined and `Scan` is
     *   empty; assigning `Language` says what is missing
     */
    JS_CGETSET_DEF("Available", spell_get_available, NULL),
    /* Language
     *   the dictionary code in use, such as `es_AR` or `en_US`. It is an
     *   **exact code from `Languages`**, not a bare language: `es` is not a
     *   dictionary even when `es_AR` is. Assigning a code with no installed
     *   dictionary throws; assigning `""` asks for the desktop's own
     */
    JS_CGETSET_DEF("Language", spell_get_language, spell_set_language),
    /* Languages() -> object[]
     *   every installed dictionary as `{ Code, Name, Group }`, where `Code`
     *   is what `Language` and the optional `language` arguments take. What a
     *   language menu is built from; the order is the provider's. **The one
     *   in use is always there when `Available` is true**: libspelling below
     *   0.4.5 lists none under `LANGUAGE=C`, and then that one is the list,
     *   named by its code
     */
    JS_CFUNC_DEF("Languages", 0, spell_languages),
    /* Supports(language) -> boolean
     *   whether that exact dictionary code is installed. `false` for `es` on
     *   a machine that only has `es_AR`; `""` asks about the current one
     */
    JS_CFUNC_DEF("Supports", 1, spell_supports),
    /* Check(word, [language]) -> boolean
     *   whether the dictionary has the word. **No dictionary means `true`**,
     *   so a missing language marks nothing rather than everything; ask
     *   `Available` first. `language` is one `Code` from `Languages`
     */
    JS_CFUNC_DEF("Check", 2, spell_check),
    /* Corrections(word, [language]) -> string[]
     *   the dictionary's suggestions, best first, at most ten. Empty when
     *   there are none rather than `null`
     */
    JS_CFUNC_DEF("Corrections", 2, spell_corrections),
    /* Scan(text, [language]) -> object[]
     *   the misspelt words of a text as `{ Word, Start, End }`, in order.
     *   **`Start` and `End` are JavaScript string indices** -- UTF-16 units,
     *   the ones `String.indexOf` and `slice` use -- and the range is
     *   `[Start, End)`. This is the call a surface that draws its own text
     *   uses: Math Paper maps the ranges through `Pdf.textSelection` and
     *   draws the wavy line itself. The last word of a text is included
     */
    JS_CFUNC_DEF("Scan", 2, spell_scan),
    /* WordAt(text, at, [language]) -> object|null
     *   the misspelt word the JavaScript index `at` falls in, with the same
     *   `{ Word, Start, End }` shape, or `null` when that place is not one.
     *   What a right-click asks before `Corrections`
     */
    JS_CFUNC_DEF("WordAt", 3, spell_word_at),
    /* Add(word, [language])
     *   adds the word to the user's **personal dictionary**, where it stays
     *   across runs. The explicit "add to dictionary" of a correction menu;
     *   use `Ignore` for this session only
     */
    JS_CFUNC_DEF("Add", 2, spell_add),
    /* Ignore(word, [language])
     *   stops marking the word until the program ends. It is not written to
     *   the personal dictionary; `Add` is what survives a restart
     */
    JS_CFUNC_DEF("Ignore", 2, spell_ignore),
};

void bta_spell_init(JSContext *ctx, JSValue global)
{
    JSValue spell_object = JS_NewObject(ctx);

    JS_SetPropertyFunctionList(ctx, spell_object, spell_props,
                               G_N_ELEMENTS(spell_props));
    JS_SetPropertyStr(ctx, global, "Spell", spell_object);
}

void bta_spell_cleanup(void)
{
#ifdef BTA_HAVE_SPELLING
    if (!spell.initialized)
        return;

    /* The taggers belong to buffers, and the widgets that own them are gone
     * by the time this runs. Stop any timer still queued before the loop
     * goes; the table itself is the buffers' to free. */
    if (spell.taggers != NULL) {
        for (guint i = 0; i < spell.taggers->len; i++) {
            SpellTagger *tagger = g_ptr_array_index(spell.taggers, i);

            if (tagger != NULL && tagger->timeout != 0) {
                g_source_remove(tagger->timeout);
                tagger->timeout = 0;
            }
        }
        g_ptr_array_free(spell.taggers, TRUE);
        spell.taggers = NULL;
    }
    g_clear_pointer(&spell.checkers, g_hash_table_destroy);
    g_clear_object(&spell.default_checker);
    spell.provider    = NULL;
    spell.initialized = false;
#endif
}
