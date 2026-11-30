/*
 * fuzzy.c -- the native half of lib/fuzzy: the same edit distance as
 * Fuzzy.js, in C.
 *
 * A plugin compiles against one header, `bta_plugin.h`, and links nothing:
 * not the runtime, not QuickJS, not GTK. Every JavaScript value it touches
 * comes through the table that header declares (`BtaHost`), so the whole of
 * the contract is a struct of function pointers. `build.sh` beside this file
 * is the build; docs/plugins.md in the runtime's repository is the reference.
 *
 * It installs one global, `FuzzyNative`, with two functions:
 *
 *   FuzzyNative.Distance(a, b)        -> a number
 *   FuzzyNative.Distances(word, list) -> an array of numbers, one per entry
 *
 * The second is why a plugin is worth it here: one call does the whole list,
 * so the price of crossing from JavaScript to C is paid once and not two
 * thousand times.
 *
 * Text arrives as UTF-8 and is decoded to code points first, so a distance
 * counts characters -- the same thing Fuzzy.js counts -- and `café` is one
 * edit from `cafe` in both halves.
 */
#include "bta_plugin.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* UTF-8 to code points. Answers how many; `out` holds at least `strlen(s)`.
 * A malformed byte counts as one character of its own rather than stopping
 * the count: the distance is a measure, and a measure should not refuse. */
static size_t decode(const char *s, uint32_t *out)
{
    const unsigned char *p = (const unsigned char *)s;
    size_t n = 0;

    while (*p) {
        uint32_t c = *p;
        int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;

        if (more) c &= 0x3F >> more;
        p++;
        while (more-- > 0 && (*p & 0xC0) == 0x80)
            c = (c << 6) | (*p++ & 0x3F);
        out[n++] = c;
    }
    return n;
}

/* Levenshtein over two code-point strings, two rows of the table. */
static double distance(const char *a, const char *b)
{
    size_t la = strlen(a), lb = strlen(b);
    uint32_t *s = malloc((la + 1) * sizeof *s);
    uint32_t *t = malloc((lb + 1) * sizeof *t);
    size_t *prev = malloc((lb + 1) * sizeof *prev);
    size_t *row = malloc((lb + 1) * sizeof *row);
    double answer = -1;

    if (s && t && prev && row) {
        size_t ns = decode(a, s), nt = decode(b, t);

        for (size_t j = 0; j <= nt; j++) prev[j] = j;
        for (size_t i = 1; i <= ns; i++) {
            row[0] = i;
            for (size_t j = 1; j <= nt; j++) {
                size_t del = prev[j] + 1, ins = row[j - 1] + 1;
                size_t sub = prev[j - 1] + (s[i - 1] == t[j - 1] ? 0 : 1);
                size_t best = del < ins ? del : ins;
                row[j] = best < sub ? best : sub;
            }
            size_t *swap = prev; prev = row; row = swap;
        }
        answer = (double)prev[nt];
    }
    free(s); free(t); free(prev); free(row);
    return answer;
}

static int is_text(const BtaHost *h, BtaValue v)
{
    return h->kind(h, v) == BTA_KIND_STRING;
}

static BtaValue distance_fn(const BtaHost *h, void *user, int argc,
                            const BtaValue *argv)
{
    (void)user;
    if (argc < 2 || !is_text(h, argv[0]) || !is_text(h, argv[1])) {
        h->fail(h, "FuzzyNative.Distance(a, b) expects two strings");
        return h->undefined(h);
    }
    /* `text` is borrowed until this function returns, so the first one is
     * copied before the second is asked for. */
    char *a = strdup(h->text(h, argv[0]));
    double d = a ? distance(a, h->text(h, argv[1])) : -1;

    free(a);
    if (d < 0) {
        h->fail(h, "FuzzyNative.Distance: out of memory");
        return h->undefined(h);
    }
    return h->number(h, d);
}

static BtaValue distances_fn(const BtaHost *h, void *user, int argc,
                             const BtaValue *argv)
{
    (void)user;
    if (argc < 2 || !is_text(h, argv[0]) || h->kind(h, argv[1]) != BTA_KIND_OBJECT) {
        h->fail(h, "FuzzyNative.Distances(word, list) expects a string and an array");
        return h->undefined(h);
    }
    char *word = strdup(h->text(h, argv[0]));
    BtaValue len = h->get(h, argv[1], "length");
    long n = (long)h->value(h, len);
    BtaValue out = h->array(h);

    h->release(h, len);
    for (long i = 0; word && i < n; i++) {
        char key[24];
        snprintf(key, sizeof key, "%ld", i);

        BtaValue item = h->get(h, argv[1], key);
        const char *text = is_text(h, item) ? h->text(h, item) : NULL;
        h->push(h, out, h->number(h, text ? distance(word, text) : -1));
        h->release(h, item);
    }
    free(word);
    return out;
}

static int fuzzy_init(const BtaHost *h, BtaValue global)
{
    BtaValue api = h->object(h);

    h->set(h, api, "Distance", h->function(h, "Distance", 2, distance_fn, NULL));
    h->set(h, api, "Distances", h->function(h, "Distances", 2, distances_fn, NULL));
    h->set(h, global, "FuzzyNative", api);       /* `set` takes it over */
    h->log(h, "fuzzy: the native half is loaded");
    return 0;
}

static void fuzzy_cleanup(void)
{
}

BTA_PLUGIN_EXPORT BtaPlugin BTA_PLUGIN_ENTRY = {
    BTA_PLUGIN_ABI,
    fuzzy_init,
    fuzzy_cleanup,
};
