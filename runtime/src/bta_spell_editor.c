/*
 * The wavy underlines of `TextEditor` and `SourceEditor`.
 *
 * What is wrong comes from bta_spell.c, the same answers `Spell.Scan` and
 * `Spell.Grammar` give. This file draws them: two `GtkTextTag`s over the
 * buffer either editor has, red for a word and blue for a sentence, and the
 * menu a right-click opens on one of them.
 *
 * **The words are scanned here and the sentences in a thread.** A pass over
 * the words of a page takes a millisecond, so it runs 300 ms after the last
 * key; the sentences take a hundred times more, so they are read after a
 * longer pause, in a thread, and an edit cancels them. A language is always
 * loaded in a thread: its words first, so that they are underlined at once, and
 * its rules by the first pass over the sentences.
 *
 * **A job never touches a tagger.** It has its own copy of the text and
 * answers in the main loop, where a tagger that is gone, or whose text has
 * changed, is told apart by the pointer and the serial the job kept.
 */
#include "bta.h"

#include <string.h>

static int view_flag(GtkWidget *view, const char *key)
{
    return GPOINTER_TO_INT(g_object_get_data(G_OBJECT(view), key));
}

static const char *view_language(GtkWidget *view)
{
    const char *language = g_object_get_data(G_OBJECT(view), "bta-spell-language");

    return language != NULL ? language : "";
}

bool bta_spell_editor_enabled(BtaWidget *w, bool grammar)
{
    return w != NULL && w->inner != NULL &&
           view_flag(w->inner, grammar ? "bta-grammar-enabled"
                                       : "bta-spell-enabled") != 0;
}

const char *bta_spell_editor_language(BtaWidget *w)
{
    return w != NULL && w->inner != NULL ? view_language(w->inner) : "";
}

static void remember(BtaWidget *w, bool grammar, bool on)
{
    g_object_set_data(G_OBJECT(w->inner),
                      grammar ? "bta-grammar-enabled" : "bta-spell-enabled",
                      GINT_TO_POINTER(on ? 1 : 0));
}

static void remember_language(BtaWidget *w, const char *language)
{
    g_object_set_data_full(G_OBJECT(w->inner), "bta-spell-language",
                           language != NULL && *language != '\0'
                               ? g_strdup(language) : NULL, g_free);
}

#ifdef BTA_HAVE_LIBLANGUAGE

#define WORDS_DELAY     300
#define SENTENCES_DELAY 1000

typedef struct SpellJob SpellJob;

typedef struct {
    GtkTextBuffer *buffer;        /* its owner: it outlives the tagger */
    GtkTextTag    *word_tag;      /* the tag table's; NULL when that half is off */
    GtkTextTag    *sentence_tag;
    char          *language;      /* "" follows Spell.Language */
    guint          words_timer;
    guint          sentences_timer;
    guint          serial;        /* of the text */
    SpellJob      *job;           /* the one in flight, or NULL */
    GArray        *issues;        /* BtaGrammarIssue, of `issues_serial` */
    guint          issues_serial;
} SpellTagger;

struct SpellJob {
    SpellTagger *tagger;          /* NULL once the tagger is gone */
    char        *code;
    char        *text;            /* NULL: only load the language */
    char       **rules;
    guint        serial;
    int          cancel;          /* atomic */
    GArray      *issues;
};

static GPtrArray *taggers;         /* SpellTagger*, owned by their buffers */
static GPtrArray *ignored_rules;   /* until the program ends */

static void schedule_words(SpellTagger *tagger, guint delay);
static void schedule_sentences(SpellTagger *tagger, guint delay);

/* --------------------------------------------------------------- jobs --- */

static void job_free(gpointer data)
{
    SpellJob *job = data;

    g_free(job->code);
    g_free(job->text);
    g_strfreev(job->rules);
    g_clear_pointer(&job->issues, g_array_unref);
    g_free(job);
}

static void job_run(GTask *task, gpointer source, gpointer data,
                    GCancellable *cancellable)
{
    SpellJob *job = data;

    (void)source; (void)cancellable;
    if (job->text == NULL)
        bta_spell_load(job->code);
    else
        job->issues = bta_spell_grammar(job->code, job->text, strlen(job->text),
                                        (const char *const *)job->rules,
                                        g_strv_length(job->rules), &job->cancel);
    g_task_return_boolean(task, TRUE);
}

static void job_done(GObject *source, GAsyncResult *result, gpointer data)
{
    SpellJob    *job    = g_task_get_task_data(G_TASK(result));
    SpellTagger *tagger = job->tagger;

    (void)source; (void)data;
    if (tagger == NULL)
        return;
    tagger->job = NULL;
    if (job->text == NULL) {
        schedule_words(tagger, 0);
        schedule_sentences(tagger, 0);
        return;
    }
    /* Cancelled by an edit, or by a change of language: read it again. */
    if (g_atomic_int_get(&job->cancel) || job->serial != tagger->serial ||
        tagger->sentence_tag == NULL) {
        schedule_sentences(tagger, SENTENCES_DELAY);
        return;
    }
    {
        GtkTextIter begin, end;

        gtk_text_buffer_get_bounds(tagger->buffer, &begin, &end);
        gtk_text_buffer_remove_tag(tagger->buffer, tagger->sentence_tag,
                                   &begin, &end);
        g_clear_pointer(&tagger->issues, g_array_unref);
        tagger->issues        = g_steal_pointer(&job->issues);
        tagger->issues_serial = job->serial;
        for (guint i = tagger->issues->len; i-- > 0; ) {
            BtaGrammarIssue *issue = &g_array_index(tagger->issues,
                                                    BtaGrammarIssue, i);

            gtk_text_buffer_get_iter_at_offset(tagger->buffer, &begin,
                                               (int)issue->char_start);
            gtk_text_buffer_get_iter_at_offset(tagger->buffer, &end,
                                               (int)issue->char_end);
            gtk_text_buffer_apply_tag(tagger->buffer, tagger->sentence_tag,
                                      &begin, &end);
        }
    }
}

/* `text` is taken; NULL only loads the language. */
static void job_start(SpellTagger *tagger, const char *code, char *text)
{
    SpellJob *job  = g_new0(SpellJob, 1);
    GTask    *task = g_task_new(NULL, NULL, job_done, NULL);

    job->tagger = tagger;
    job->code   = g_strdup(code);
    job->text   = text;
    job->serial = tagger->serial;
    job->rules  = g_new0(char *, ignored_rules->len + 1);
    for (guint i = 0; i < ignored_rules->len; i++)
        job->rules[i] = g_strdup(g_ptr_array_index(ignored_rules, i));
    tagger->job = job;
    g_task_set_task_data(task, job, job_free);
    g_task_run_in_thread(task, job_run);
    g_object_unref(task);
}

static void job_cancel(SpellTagger *tagger)
{
    if (tagger->job != NULL && tagger->job->text != NULL)
        g_atomic_int_set(&tagger->job->cancel, 1);
}

/* ------------------------------------------------------------- tagger --- */

static char *tagger_text(SpellTagger *tagger)
{
    GtkTextIter begin, end;

    gtk_text_buffer_get_bounds(tagger->buffer, &begin, &end);
    /* A slice has one character for a picture, so no offset moves. */
    return gtk_text_buffer_get_slice(tagger->buffer, &begin, &end, TRUE);
}

static void clear_tag(SpellTagger *tagger, GtkTextTag *tag)
{
    GtkTextIter begin, end;

    gtk_text_buffer_get_bounds(tagger->buffer, &begin, &end);
    gtk_text_buffer_remove_tag(tagger->buffer, tag, &begin, &end);
}

/* The code to check with, or NULL when there is none or it is not loaded yet;
 * then a job is loading it and ends in another scan. */
static char *ready_code(SpellTagger *tagger)
{
    char *code = bta_spell_code(tagger->language);

    if (code != NULL && !bta_spell_loaded(code)) {
        if (tagger->job == NULL)
            job_start(tagger, code, NULL);
        g_clear_pointer(&code, g_free);
    }
    return code;
}

static gboolean scan_words(gpointer data)
{
    SpellTagger *tagger = data;
    char        *code, *text;
    GArray      *ranges;

    tagger->words_timer = 0;
    if (tagger->word_tag == NULL)
        return G_SOURCE_REMOVE;
    code = ready_code(tagger);
    if (code == NULL && tagger->job != NULL && tagger->job->text != NULL) {
        /* A grammar pass in flight keeps its place, and this waits for it with
         * its marks on: it may be the one that loads the rules. */
        schedule_words(tagger, WORDS_DELAY);
        return G_SOURCE_REMOVE;
    }
    clear_tag(tagger, tagger->word_tag);
    if (code == NULL)
        return G_SOURCE_REMOVE;
    text   = tagger_text(tagger);
    ranges = bta_spell_scan(code, text, strlen(text));
    /* From the last one back: GTK walks the paragraph up to each, and a tag
     * already there is one more piece to walk. Six times faster on a page. */
    for (guint i = ranges->len; i-- > 0; ) {
        BtaSpellRange *r = &g_array_index(ranges, BtaSpellRange, i);
        GtkTextIter    a, b;

        gtk_text_buffer_get_iter_at_offset(tagger->buffer, &a, (int)r->char_start);
        gtk_text_buffer_get_iter_at_offset(tagger->buffer, &b, (int)r->char_end);
        gtk_text_buffer_apply_tag(tagger->buffer, tagger->word_tag, &a, &b);
    }
    g_array_unref(ranges);
    g_free(text);
    g_free(code);
    return G_SOURCE_REMOVE;
}

static gboolean scan_sentences(gpointer data)
{
    SpellTagger *tagger = data;
    char        *code;

    tagger->sentences_timer = 0;
    /* A job in flight schedules this again when it ends. */
    if (tagger->sentence_tag == NULL || tagger->job != NULL)
        return G_SOURCE_REMOVE;
    code = bta_spell_code(tagger->language);
    if (code == NULL)
        clear_tag(tagger, tagger->sentence_tag);
    else
        job_start(tagger, code, tagger_text(tagger));
    g_free(code);
    return G_SOURCE_REMOVE;
}

static void schedule(SpellTagger *tagger, guint *timer, guint delay,
                     GSourceFunc scan)
{
    if (*timer != 0)
        g_source_remove(*timer);
    *timer = g_timeout_add_full(G_PRIORITY_LOW, delay, scan, tagger, NULL);
}

static void schedule_words(SpellTagger *tagger, guint delay)
{
    if (tagger->word_tag != NULL)
        schedule(tagger, &tagger->words_timer, delay, scan_words);
}

static void schedule_sentences(SpellTagger *tagger, guint delay)
{
    if (tagger->sentence_tag != NULL)
        schedule(tagger, &tagger->sentences_timer, delay, scan_sentences);
}

/* A word was added or ignored, or the language in use is another. */
static void rescan_all(void)
{
    for (guint i = 0; taggers != NULL && i < taggers->len; i++) {
        SpellTagger *tagger = g_ptr_array_index(taggers, i);

        job_cancel(tagger);
        schedule_words(tagger, 0);
        schedule_sentences(tagger, 0);
    }
}

static void set_tag(SpellTagger *tagger, GtkTextTag **tag, const char *colour,
                    bool on)
{
    GdkRGBA rgba;

    if (on == (*tag != NULL))
        return;
    if (!on) {
        gtk_text_tag_table_remove(gtk_text_buffer_get_tag_table(tagger->buffer),
                                  *tag);
        *tag = NULL;
        return;
    }
    gdk_rgba_parse(&rgba, colour);
    *tag = gtk_text_buffer_create_tag(tagger->buffer, NULL,
                                      "underline", PANGO_UNDERLINE_ERROR_LINE,
                                      "underline-rgba", &rgba, NULL);
}

static void tagger_free(gpointer data)
{
    SpellTagger *tagger = data;

    if (tagger->words_timer != 0)
        g_source_remove(tagger->words_timer);
    if (tagger->sentences_timer != 0)
        g_source_remove(tagger->sentences_timer);
    if (tagger->job != NULL) {
        g_atomic_int_set(&tagger->job->cancel, 1);
        tagger->job->tagger = NULL;
    }
    g_ptr_array_remove_fast(taggers, tagger);
    g_clear_pointer(&tagger->issues, g_array_unref);
    g_free(tagger->language);
    g_free(tagger);
}

static SpellTagger *tagger_of(GtkTextBuffer *buffer)
{
    return g_object_get_data(G_OBJECT(buffer), "bta-spell-tagger");
}

static SpellTagger *tagger_new(GtkTextBuffer *buffer)
{
    SpellTagger *tagger = g_new0(SpellTagger, 1);

    if (taggers == NULL) {
        taggers       = g_ptr_array_new();
        ignored_rules = g_ptr_array_new_with_free_func(g_free);
        bta_spell_on_changed(rescan_all);
    }
    tagger->buffer   = buffer;
    tagger->language = g_strdup("");
    g_ptr_array_add(taggers, tagger);
    g_object_set_data_full(G_OBJECT(buffer), "bta-spell-tagger", tagger,
                           tagger_free);
    return tagger;
}

/* ----------------------------------------------------- the correction menu --- */

typedef enum {
    SPELL_REPLACE,
    SPELL_ADD,
    SPELL_IGNORE,
    SPELL_IGNORE_RULE
} SpellActionKind;

typedef struct {
    GtkTextBuffer  *buffer;
    guint           start;
    guint           end;
    char           *code;
    char           *word;     /* the replacement, the word or the rule */
    SpellActionKind kind;
} SpellAction;

static void action_free(gpointer data, GClosure *closure)
{
    SpellAction *action = data;

    (void)closure;
    g_object_unref(action->buffer);
    g_free(action->code);
    g_free(action->word);
    g_free(action);
}

static void action_clicked(GtkButton *button, gpointer data)
{
    SpellAction *action = data;
    GtkWidget   *popover;

    if (action->kind == SPELL_REPLACE) {
        GtkTextIter begin, end;

        gtk_text_buffer_get_iter_at_offset(action->buffer, &begin,
                                           (int)action->start);
        gtk_text_buffer_get_iter_at_offset(action->buffer, &end,
                                           (int)action->end);
        gtk_text_buffer_begin_user_action(action->buffer);
        gtk_text_buffer_delete(action->buffer, &begin, &end);
        gtk_text_buffer_insert(action->buffer, &begin, action->word, -1);
        gtk_text_buffer_end_user_action(action->buffer);
    } else if (action->kind == SPELL_IGNORE_RULE) {
        g_ptr_array_add(ignored_rules, g_strdup(action->word));
        rescan_all();
    } else {
        char *why = bta_spell_learn(action->code, action->word,
                                    action->kind == SPELL_ADD);

        if (why != NULL)
            g_warning("Spell: %s", why);
        g_free(why);
    }

    popover = gtk_widget_get_ancestor(GTK_WIDGET(button), GTK_TYPE_POPOVER);
    if (popover != NULL)
        gtk_popover_popdown(GTK_POPOVER(popover));
}

/* What a menu is about: a word, or an issue of a sentence. */
typedef struct {
    GtkWidget  *view;
    const char *code;
    guint       start, end;
    const char *title;       /* the word, or the message */
    const char *rule;        /* NULL for a word */
    char      **corrections;
} SpellMenu;

static GtkWidget *menu_button(const SpellMenu *menu, const char *label,
                              const char *word, SpellActionKind kind)
{
    GtkWidget   *button = gtk_button_new_with_label(label);
    SpellAction *action = g_new0(SpellAction, 1);

    action->buffer = g_object_ref(gtk_text_view_get_buffer(
                                      GTK_TEXT_VIEW(menu->view)));
    action->start  = menu->start;
    action->end    = menu->end;
    action->code   = g_strdup(menu->code);
    action->word   = g_strdup(word);
    action->kind   = kind;
    gtk_button_set_has_frame(GTK_BUTTON(button), FALSE);
    gtk_widget_set_halign(button, GTK_ALIGN_START);
    g_signal_connect_data(button, "clicked", G_CALLBACK(action_clicked),
                          action, action_free, 0);
    return button;
}

/* Built for the click and gone when it closes: no menu outlives what it was
 * about. */
static void show_menu(const SpellMenu *menu, double x, double y)
{
    GtkWidget   *popover = gtk_popover_new();
    GtkWidget   *box     = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    GtkWidget   *label   = gtk_label_new(NULL);
    GdkRectangle at      = { (int)x, (int)y, 1, 1 };
    char        *markup  = g_markup_printf_escaped(
                               menu->rule != NULL ? "%s" : "<b>%s</b>",
                               menu->title);

    gtk_widget_set_margin_start(box, 6);
    gtk_widget_set_margin_end(box, 6);
    gtk_widget_set_margin_top(box, 6);
    gtk_widget_set_margin_bottom(box, 6);
    gtk_popover_set_child(GTK_POPOVER(popover), box);

    gtk_label_set_markup(GTK_LABEL(label), markup);
    g_free(markup);
    gtk_label_set_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(label), 44);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    gtk_widget_set_halign(label, GTK_ALIGN_START);
    gtk_widget_set_margin_bottom(label, 4);
    gtk_box_append(GTK_BOX(box), label);

    if (menu->corrections == NULL || menu->corrections[0] == NULL) {
        GtkWidget *none = gtk_label_new("No suggestions");

        gtk_widget_set_halign(none, GTK_ALIGN_START);
        gtk_widget_set_sensitive(none, FALSE);
        gtk_box_append(GTK_BOX(box), none);
    } else {
        for (char **c = menu->corrections; *c != NULL; c++)
            gtk_box_append(GTK_BOX(box),
                           /* An empty one takes the text out. */
                           menu_button(menu, **c != '\0' ? *c : "Delete", *c,
                                       SPELL_REPLACE));
    }

    gtk_box_append(GTK_BOX(box), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
    if (menu->rule != NULL) {
        gtk_box_append(GTK_BOX(box),
                       menu_button(menu, "Ignore this rule", menu->rule,
                                   SPELL_IGNORE_RULE));
    } else {
        gtk_box_append(GTK_BOX(box),
                       menu_button(menu, "Add to dictionary", menu->title,
                                   SPELL_ADD));
        gtk_box_append(GTK_BOX(box),
                       menu_button(menu, "Ignore", menu->title, SPELL_IGNORE));
    }

    gtk_widget_set_parent(popover, menu->view);
    gtk_popover_set_position(GTK_POPOVER(popover), GTK_POS_BOTTOM);
    gtk_popover_set_pointing_to(GTK_POPOVER(popover), &at);
    g_signal_connect_swapped(popover, "closed",
                             G_CALLBACK(gtk_widget_unparent), popover);
    gtk_popover_popup(GTK_POPOVER(popover));
}

/* The misspelt word at an offset opens its menu; answers whether there was. */
static bool word_menu(SpellTagger *tagger, SpellMenu *menu, guint offset,
                      double x, double y)
{
    char   *text   = tagger_text(tagger);
    GArray *ranges = bta_spell_scan(menu->code, text, strlen(text));
    bool    found  = false;

    for (guint i = 0; !found && i < ranges->len; i++) {
        BtaSpellRange *r = &g_array_index(ranges, BtaSpellRange, i);

        if (offset >= r->char_start && offset <= r->char_end) {
            char *word = g_strndup(text + r->byte_start, r->byte_len);

            menu->start       = r->char_start;
            menu->end         = r->char_end;
            menu->title       = word;
            menu->corrections = bta_spell_corrections(menu->code, word);
            show_menu(menu, x, y);
            g_strfreev(menu->corrections);
            g_free(word);
            found = true;
        }
    }
    g_array_unref(ranges);
    g_free(text);
    return found;
}

/* The same for what is wrong with a sentence. */
static bool sentence_menu(SpellTagger *tagger, SpellMenu *menu, guint offset,
                          double x, double y)
{
    /* After an edit the offsets are of another text. */
    if (tagger->issues == NULL || tagger->issues_serial != tagger->serial)
        return false;
    for (guint i = 0; i < tagger->issues->len; i++) {
        BtaGrammarIssue *issue = &g_array_index(tagger->issues,
                                                BtaGrammarIssue, i);

        if (offset >= issue->char_start && offset <= issue->char_end) {
            menu->start       = issue->char_start;
            menu->end         = issue->char_end;
            menu->title       = issue->message;
            menu->rule        = issue->rule;
            menu->corrections = issue->corrections;
            show_menu(menu, x, y);
            return true;
        }
    }
    return false;
}

static void on_right_click(GtkGestureClick *gesture, int n_press,
                           double x, double y, gpointer data)
{
    GtkWidget   *view   = data;
    SpellTagger *tagger = tagger_of(gtk_text_view_get_buffer(GTK_TEXT_VIEW(view)));
    GtkTextIter  iter;
    int          bx, by;
    guint        offset;
    char        *code;

    (void)n_press;
    if (tagger == NULL)
        return;
    gtk_text_view_window_to_buffer_coords(GTK_TEXT_VIEW(view),
                                          GTK_TEXT_WINDOW_WIDGET,
                                          (int)x, (int)y, &bx, &by);
    gtk_text_view_get_iter_at_location(GTK_TEXT_VIEW(view), &iter, bx, by);
    offset = (guint)gtk_text_iter_get_offset(&iter);

    code = bta_spell_code(tagger->language);
    if (code != NULL && bta_spell_loaded(code)) {
        SpellMenu menu = { .view = view, .code = code };

        /* Claimed, or the editor's own menu opens on top of this one. */
        if ((tagger->word_tag != NULL &&
             word_menu(tagger, &menu, offset, x, y)) ||
            (tagger->sentence_tag != NULL &&
             sentence_menu(tagger, &menu, offset, x, y)))
            gtk_gesture_set_state(GTK_GESTURE(gesture),
                                  GTK_EVENT_SEQUENCE_CLAIMED);
    }
    g_free(code);
}

static void install_click(GtkWidget *view)
{
    GtkGesture *click;

    if (g_object_get_data(G_OBJECT(view), "bta-spell-click") != NULL)
        return;
    click = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click),
                                  GDK_BUTTON_SECONDARY);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(click),
                                               GTK_PHASE_CAPTURE);
    g_signal_connect(click, "pressed", G_CALLBACK(on_right_click), view);
    gtk_widget_add_controller(view, GTK_EVENT_CONTROLLER(click));
    g_object_set_data(G_OBJECT(view), "bta-spell-click", click);
}

/* --------------------------------------------------- what an editor asks --- */

void bta_spell_editor_set(BtaWidget *w, bool grammar, bool on)
{
    GtkTextBuffer *buffer;
    SpellTagger   *tagger;

    if (w == NULL || w->inner == NULL || !GTK_IS_TEXT_VIEW(w->inner))
        return;
    remember(w, grammar, on);
    buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(w->inner));
    tagger = tagger_of(buffer);
    if (tagger == NULL) {
        if (!on)
            return;
        tagger = tagger_new(buffer);
        g_free(tagger->language);
        tagger->language = g_strdup(view_language(w->inner));
        install_click(w->inner);
    }
    if (grammar) {
        set_tag(tagger, &tagger->sentence_tag, "#1c71d8", on);
        if (!on)
            job_cancel(tagger);
        schedule_sentences(tagger, 0);
    } else {
        set_tag(tagger, &tagger->word_tag, "#e01b24", on);
        schedule_words(tagger, 0);
    }
    if (tagger->word_tag == NULL && tagger->sentence_tag == NULL)
        g_object_set_data(G_OBJECT(buffer), "bta-spell-tagger", NULL);
}

void bta_spell_editor_set_language(BtaWidget *w, const char *language)
{
    SpellTagger *tagger;

    if (w == NULL || w->inner == NULL || !GTK_IS_TEXT_VIEW(w->inner))
        return;
    remember_language(w, language);
    tagger = tagger_of(gtk_text_view_get_buffer(GTK_TEXT_VIEW(w->inner)));
    if (tagger == NULL || strcmp(tagger->language, view_language(w->inner)) == 0)
        return;
    g_free(tagger->language);
    tagger->language = g_strdup(view_language(w->inner));
    /* What was underlined and opened came from the other language. */
    tagger->serial++;
    if (tagger->word_tag != NULL)
        clear_tag(tagger, tagger->word_tag);
    if (tagger->sentence_tag != NULL)
        clear_tag(tagger, tagger->sentence_tag);
    g_clear_pointer(&tagger->issues, g_array_unref);
    job_cancel(tagger);
    schedule_words(tagger, 0);
    schedule_sentences(tagger, 0);
}

void bta_spell_buffer_changed(GtkTextBuffer *buffer)
{
    SpellTagger *tagger = buffer != NULL ? tagger_of(buffer) : NULL;

    if (tagger == NULL)
        return;
    tagger->serial++;
    job_cancel(tagger);
    schedule_words(tagger, WORDS_DELAY);
    schedule_sentences(tagger, SENTENCES_DELAY);
}

#else /* no liblanguage at build time: the switches are kept, nothing is drawn */

void bta_spell_editor_set(BtaWidget *w, bool grammar, bool on)
{
    if (w != NULL && w->inner != NULL)
        remember(w, grammar, on);
}

void bta_spell_editor_set_language(BtaWidget *w, const char *language)
{
    if (w != NULL && w->inner != NULL)
        remember_language(w, language);
}

void bta_spell_buffer_changed(GtkTextBuffer *buffer)
{
    (void)buffer;
}

#endif
