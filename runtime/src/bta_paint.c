/*
 * DrawingArea and Painter -- where the ink goes when no control puts it there.
 *
 * Until this file there was no way to draw a line: `Image` shows an icon,
 * `Picture` shows a photograph, and that was the whole of what reached the screen
 * without being a control.  What that ruled out was a category rather than a
 * control -- a chart, a gauge, a ruler, a schematic -- and the design, the
 * measurements it turns on and the chart set it was built for are in
 * [docs/widgets.md](../../docs/widgets.md#drawingarea-and-painter).
 *
 * Two classes:
 *
 *   DrawingArea   a control like any other, with a `Draw` event and `Redraw()`
 *   Painter       what that event hands you: a cairo context with names
 *
 * **The painter is valid only while the frame lasts.**  It wraps the `cairo_t`
 * GTK hands the draw function and destroys on the way out, so every call goes
 * through `painter_of`, which refuses once the frame is over.  That refusal is
 * the point: the natural mistake is to keep the painter in `this` and draw from a
 * timer later, which without it is a write into freed memory some frames after
 * the fact -- the kind of bug that lands in whatever test happens to run next.
 *
 * It is **one painter per surface, reused**, kept on the widget's own JS object
 * as `__painter` so the collector holds it for exactly as long as the widget:
 * allocating a wrapper sixty times a second to throw it away is a cost that is
 * invisible until something animates.
 *
 * Cairo and not GSK, which is a decision with reasons in the plan: the primitive
 * set is complete and old, and `Save()` is the same calls against an image
 * surface, so there are two targets from the first day.
 */
#include "bta.h"

#include <cairo.h>
#include <cairo-pdf.h>
#include <glib/gstdio.h>
#include <errno.h>
#include <math.h>
#include <string.h>
#include <hb.h>
#include <pango/pangocairo.h>

/* ---------------------------------------------------------------- Painter */

static JSClassID bta_painter_class_id;

/* What one frame's worth of calls may grow to before it stops being recorded.
 * A `Dump()` is read by a person or asserted by a test; a drawing that makes a
 * hundred thousand calls has already said what it is. */
#define DUMP_CAP 64000

typedef struct {
    BtaWidget   *w;         /* the surface, for its font and its ink colour */
    cairo_t     *cr;        /* NULL between frames: the whole lifetime rule */
    PangoLayout *layout;    /* one, reused -- measuring is 40% of drawing */
    PangoFontDescription *base;  /* the font it started with, under every `Font` */
    GString     *dump;      /* what this frame was asked to do */
    char        *color;     /* what Color was last set to: cairo has no getter */
    GPtrArray   *pushed;    /* a `Pushed` for each `Push` still open */
    int          width, height;
} BtaPainter;

/* What cairo does not keep for us between a `Push` and its `Pop`. */
typedef struct {
    char                 *color;    /* NULL for the ink */
    PangoFontDescription *font;     /* NULL for the one the frame started with */
} Pushed;

static void pushed_free(gpointer data)
{
    Pushed *s = data;

    g_free(s->color);
    if (s->font)
        pango_font_description_free(s->font);
    g_free(s);
}

static void painter_finalizer(JSRuntime *rt, JSValue val)
{
    BtaPainter *p = JS_GetOpaque(val, bta_painter_class_id);

    if (!p)
        return;
    /* Never the cairo_t: it belongs to whoever opened the frame. */
    if (p->layout)
        g_object_unref(p->layout);
    if (p->base)
        pango_font_description_free(p->base);
    if (p->dump)
        g_string_free(p->dump, TRUE);
    g_free(p->color);
    if (p->pushed)
        g_ptr_array_free(p->pushed, TRUE);
    g_free(p);
}

/* The frame is over: every call on the painter refuses from here on. What it left
 * pushed is popped, or the caller's own `cairo_restore` would undo that instead --
 * and the next page of a PDF would begin with it. */
static void painter_close(BtaPainter *p)
{
    while (p->pushed && p->pushed->len) {
        cairo_restore(p->cr);
        g_ptr_array_set_size(p->pushed, p->pushed->len - 1);
    }
    p->cr = NULL;
}

static JSClassDef painter_class = {
    "Painter",
    .finalizer = painter_finalizer,
};

/*
 * The painter, or a throw.  Everything below goes through here, which is what
 * makes the lifetime rule one line rather than a convention.
 */
static BtaPainter *painter_of(JSContext *ctx, JSValueConst this_val)
{
    BtaPainter *p = JS_GetOpaque2(ctx, this_val, bta_painter_class_id);

    if (!p)
        return NULL;                       /* GetOpaque2 has thrown */
    if (!p->cr) {
        JS_ThrowTypeError(ctx, "Painter: the frame is over -- a painter is only "
                               "valid inside the Draw it came from");
        return NULL;
    }
    return p;
}

/* A live painter's cairo context, for another file that draws onto it
 * (`PdfDocument.Draw`). The same refusals as every painter method. */
cairo_t *bta_painter_cairo(JSContext *ctx, JSValueConst painter)
{
    BtaPainter *p = painter_of(ctx, painter);
    return p ? p->cr : NULL;
}

/* One line of `Dump()`.  Recorded always: it is some tens of nanoseconds a call
 * against a frame budget of tens of thousands, and a Dump that only answers when
 * something was turned on is a Dump nobody reaches for. */
static void note(BtaPainter *p, const char *fmt, ...) G_GNUC_PRINTF(2, 3);
static void note(BtaPainter *p, const char *fmt, ...)
{
    if (!p->dump || p->dump->len > DUMP_CAP)
        return;

    va_list args;
    va_start(args, fmt);
    g_string_append_vprintf(p->dump, fmt, args);
    va_end(args);
    g_string_append_c(p->dump, '\n');

    if (p->dump->len > DUMP_CAP)
        g_string_append(p->dump, "...\n");
}

/*
 * A number for a `Dump()` line: `12`, not `12.000000` and **never** `12,5`.
 *
 * `%g` through printf follows `LC_NUMERIC`, so a dump formatted that way says
 * `(380,142,449)` on this machine for the point `(380, 142.449)` -- the decimal
 * comma, in the middle of a comma-separated pair, in the one output a test
 * asserts on. `g_ascii_formatd` is the locale-independent one, and it is the same
 * trap the JSON patch in `vendor/` exists for.
 */
#define NUMLEN G_ASCII_DTOSTR_BUF_SIZE

static const char *num(char *buf, double v)
{
    return g_ascii_formatd(buf, NUMLEN, "%g", v);
}

static void note_num(GString *out, double v)
{
    char buf[NUMLEN];
    g_string_append(out, num(buf, v));
}

/*
 * A coordinate, refused if it is not a finite number.
 *
 * **A NaN is worse than a refusal**, and it is the one a chart hands over: a
 * series with a missing reading makes `p.LineTo(x, undefined)` an ordinary
 * line, cairo records the call, puts the context in an error state, and the
 * *rest of the frame draws nothing* -- with no throw and nothing to see. So
 * every argument names the call it belongs to, the way `bta_to_number` names
 * the property, and the frame that broke says which call broke it.
 */
static double arg_num(JSContext *ctx, JSValueConst v, const char *where, bool *bad)
{
    double d = 0;
    if (JS_ToFloat64(ctx, &d, v)) {
        *bad = true;
        return 0;                      /* it threw on the way; that stands */
    }
    if (!isfinite(d)) {
        JS_ThrowRangeError(ctx, "%s: %s is not a finite number", where,
                           isnan(d) ? "NaN" : "Infinity");
        *bad = true;
    }
    return d;
}

/* -------------------------------------------------------------- the colours
 *
 * **`Foreground` is the theme's, resolved, and there is no `Background`.**
 *
 * `gtk_widget_get_color()` answers what colour this widget's text is drawn in,
 * which is the one fact a drawing needs and cannot otherwise have: a chart in
 * `#000000` is invisible on a dark desktop.  GTK4 has no per-widget answer for
 * the *ground* -- the supported way to paint one is to let the widget's own CSS
 * do it -- so rather than invent one, `Background` is the widget's ordinary
 * `Background` property and the drawing simply does not paint over it.
 *
 * `Dark` is the other half, and it is a derivation stated plainly: if the ink is
 * light, the ground is dark.  That is enough to choose a palette, and it is
 * honest about being computed from the foreground rather than asked of the theme.
 * It lives in `bta_widget.c` now, because every widget answers it as
 * `Widget.Dark` and a second copy of the arithmetic here would be a second
 * answer to one question.
 *
 * **The ink comes through `bta_style_root`, and that is the load-bearing line.**
 * `gtk_widget_get_color` on a control that is in no window answers white in
 * every theme, and `Save()` -- the call whose whole purpose is to draw with no
 * frame -- is exactly where that happens: a `Chart` built for a document came
 * out with a white title, a white legend and white axis labels over a
 * transparent ground, the slices and bars drawn correctly. It reads as a chart
 * without words rather than as an error, and every caller had to write
 * `Foreground = "#222222"` to avoid it. `Widget.Dark` already asked the
 * application's first window when a control had no root; this asks it too,
 * which is why it is one function and not two fallbacks. A control *inside* a
 * window that is merely hidden was measured drawing correctly, so the condition
 * is *in no window* and not *in no shown window*.
 */
static void painter_ink(BtaPainter *p, GdkRGBA *rgba)
{
    *rgba = (GdkRGBA){ 0, 0, 0, 1 };
#ifndef BTA_HEADLESS
    if (p->w && p->w->inner)
        gtk_widget_get_color(bta_style_root(p->w->inner), rgba);
#else
    (void)p;
#endif
}

static char *rgba_text(const GdkRGBA *c)
{
    int r = (int)(c->red * 255 + 0.5), g = (int)(c->green * 255 + 0.5),
        b = (int)(c->blue * 255 + 0.5);

    if (c->alpha >= 1.0)
        return g_strdup_printf("rgb(%d,%d,%d)", r, g, b);

    /* The alpha through `g_ascii_formatd` and not through `%g`, or a desktop
     * that writes a decimal comma hands back `rgba(32,64,96,0,5)` -- a string
     * the colour syntax refuses, so assigning it to `Color` throws from inside
     * a `Draw`.  The same trap the JSON patch in `vendor/` exists for. */
    char alpha[NUMLEN];

    return g_strdup_printf("rgba(%d,%d,%d,%s)", r, g, b,
                           g_ascii_formatd(alpha, NUMLEN, "%.3g", c->alpha));
}

static JSValue painter_get_foreground(JSContext *ctx, JSValueConst this_val)
{
    BtaPainter *p = painter_of(ctx, this_val);
    if (!p)
        return JS_EXCEPTION;

    GdkRGBA ink;
    painter_ink(p, &ink);

    char   *text = rgba_text(&ink);
    JSValue out  = JS_NewString(ctx, text);
    g_free(text);
    return out;
}

static JSValue painter_get_dark(JSContext *ctx, JSValueConst this_val)
{
    BtaPainter *p = painter_of(ctx, this_val);
    if (!p)
        return JS_EXCEPTION;

    /* The widget's own, through the same function `Widget.Dark` answers with:
     * one derivation, so a drawing and the form around it can never disagree
     * about which way the desktop is -- and through the same *resolution* of
     * which widget to ask, or a control in no window would say "light ink" and
     * the drawing would pick a palette for paper. */
#ifndef BTA_HEADLESS
    return JS_NewBool(ctx, bta_widget_dark(p->w ? bta_style_root(p->w->inner) : NULL));
#else
    (void)ctx;
    return JS_FALSE;
#endif
}

/* ----------------------------------------------------------------- Color */

static JSValue painter_get_color(JSContext *ctx, JSValueConst this_val)
{
    BtaPainter *p = painter_of(ctx, this_val);
    if (!p)
        return JS_EXCEPTION;

    if (p->color)
        return JS_NewString(ctx, p->color);
    return painter_get_foreground(ctx, this_val);
}

/*
 * The colour syntax `Painter.Color` takes, in both hosts.
 *
 * The graphical host used `gdk_rgba_parse` and the core a parser of its own,
 * and they disagreed on eleven of forty strings measured
 * (`tests/headless/projects/colors`): the core took `#ff0000zz` and
 * `rgb(255,0,0) x`, a space before a `#`, `transparent` and a percentage
 * alpha, and refused every `hsl()`. GDK's answer also moves with the GTK
 * version, and a report's palette should not. So the syntax is written down
 * here, as GDK answered it on 2026-11-13 (GTK 4.20), and both hosts read it:
 *
 *   - a name or a `#` colour is Pango's (`pango_color_parse_with_alpha`):
 *     the X11 names in any case, and 3, 4, 6, 8, 9 or 12 hex digits, with
 *     nothing before or after -- so not `transparent`, and not `" red"`;
 *   - `rgb(r, g, b)` and `rgba(r, g, b, a)`: a channel is a number of 0-255
 *     or a percentage, clamped; spaces around every part, including before
 *     the parenthesis; the alpha is a number of 0-1, clamped, never a
 *     percentage;
 *   - `hsl(h, s, l)` and `hsla(h, s, l, a)`: the hue in degrees, any number,
 *     turned around the circle; saturation and lightness are percentages
 *     with or without the `%`, clamped;
 *   - lower case only (`RGB(...)` is refused, as GDK refuses it), and nothing
 *     after the closing parenthesis but spaces.
 */
static const char *color_spaces(const char *s)
{
    while (g_ascii_isspace(*s))
        s++;
    return s;
}

/* A number, as `g_ascii_strtod` reads one, and refused when it is not one. */
static bool color_number(const char **s, double *out)
{
    char *end = NULL;

    errno = 0;
    *out = g_ascii_strtod(*s, &end);
    if (end == *s || errno == ERANGE || isinf(*out) || isnan(*out))
        return false;
    *s = end;
    return true;
}

/* An rgb channel: 0-255, or a percentage of it, as a fraction. */
static bool color_channel(const char **s, double *out)
{
    if (!color_number(s, out))
        return false;
    *s = color_spaces(*s);
    if (**s == '%') {
        (*s)++;
        *out /= 100.0;
    } else {
        *out /= 255.0;
    }
    *out = CLAMP(*out, 0.0, 1.0);
    return true;
}

/* A saturation or a lightness: a percentage, the sign optional. */
static bool color_percent(const char **s, double *out)
{
    if (!color_number(s, out))
        return false;
    *s = color_spaces(*s);
    if (**s == '%')
        (*s)++;
    *out = CLAMP(*out / 100.0, 0.0, 1.0);
    return true;
}

static double color_hue_value(double m1, double m2, double hue)
{
    while (hue >= 360)
        hue -= 360;
    while (hue < 0)
        hue += 360;
    if (hue < 60)
        return m1 + (m2 - m1) * hue / 60;
    if (hue < 180)
        return m2;
    if (hue < 240)
        return m1 + (m2 - m1) * (240 - hue) / 60;
    return m1;
}

static bool bta_color_parse(const char *spec, double rgba[4])
{
    const char *s = spec;
    bool        alpha, hsl;

    if (g_str_has_prefix(s, "rgba"))      { alpha = true;  hsl = false; s += 4; }
    else if (g_str_has_prefix(s, "rgb"))  { alpha = false; hsl = false; s += 3; }
    else if (g_str_has_prefix(s, "hsla")) { alpha = true;  hsl = true;  s += 4; }
    else if (g_str_has_prefix(s, "hsl"))  { alpha = false; hsl = true;  s += 3; }
    else {
        PangoColor pc;
        guint16    a = 65535;

        if (!pango_color_parse_with_alpha(&pc, &a, spec))
            return false;
        rgba[0] = pc.red / 65535.0;
        rgba[1] = pc.green / 65535.0;
        rgba[2] = pc.blue / 65535.0;
        rgba[3] = a / 65535.0;
        return true;
    }

    double v[4] = { 0, 0, 0, 1 };

    s = color_spaces(s);
    if (*s++ != '(')
        return false;
    for (int i = 0; i < 3; i++) {
        s = color_spaces(s);
        bool ok = !hsl         ? color_channel(&s, &v[i])
                : i == 0       ? color_number(&s, &v[i])
                               : color_percent(&s, &v[i]);
        if (!ok)
            return false;
        s = color_spaces(s);
        if (i < 2 && *s++ != ',')
            return false;
    }
    if (alpha) {
        if (*s++ != ',')
            return false;
        s = color_spaces(s);
        if (!color_number(&s, &v[3]))
            return false;
        v[3] = CLAMP(v[3], 0.0, 1.0);
        s = color_spaces(s);
    }
    if (*s++ != ')')
        return false;
    if (*color_spaces(s))
        return false;

    if (hsl) {
        double l = v[2], sat = v[1];
        if (sat == 0) {
            v[0] = v[1] = v[2] = l;
        } else {
            double m2 = l <= 0.5 ? l * (1 + sat) : l + sat - l * sat;
            double m1 = 2 * l - m2, hue = v[0];

            v[0] = color_hue_value(m1, m2, hue + 120);
            v[1] = color_hue_value(m1, m2, hue);
            v[2] = color_hue_value(m1, m2, hue - 120);
        }
    }
    memcpy(rgba, v, sizeof v);
    return true;
}

static JSValue painter_set_color(JSContext *ctx, JSValueConst this_val,
                                 JSValueConst val)
{
    BtaPainter *p = painter_of(ctx, this_val);
    if (!p)
        return JS_EXCEPTION;

    const char *s = bta_to_text(ctx, val, "Color");
    if (!s)
        return JS_EXCEPTION;

    double c[4];
    if (!bta_color_parse(s, c)) {
        JSValue e = JS_ThrowRangeError(ctx, "Color: '%s' is not a colour", s);
        JS_FreeCString(ctx, s);
        return e;
    }

    cairo_set_source_rgba(p->cr, c[0], c[1], c[2], c[3]);
    g_free(p->color);
    p->color = g_strdup(s);
    note(p, "Color %s", s);
    JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}

/* ------------------------------------------------------------ the pen */

enum { PEN_WIDTH, PEN_ANTIALIAS };

static JSValue painter_get_pen(JSContext *ctx, JSValueConst this_val, int magic)
{
    BtaPainter *p = painter_of(ctx, this_val);
    if (!p)
        return JS_EXCEPTION;

    if (magic == PEN_WIDTH)
        return JS_NewFloat64(ctx, cairo_get_line_width(p->cr));
    return JS_NewBool(ctx, cairo_get_antialias(p->cr) != CAIRO_ANTIALIAS_NONE);
}

static JSValue painter_set_pen(JSContext *ctx, JSValueConst this_val,
                               JSValueConst val, int magic)
{
    BtaPainter *p = painter_of(ctx, this_val);
    if (!p)
        return JS_EXCEPTION;

    if (magic == PEN_WIDTH) {
        double v;
        if (JS_ToFloat64(ctx, &v, val))
            return JS_EXCEPTION;
        if (!(v >= 0) || !isfinite(v))
            return JS_ThrowRangeError(ctx, "LineWidth: %g is not a width", v);
        cairo_set_line_width(p->cr, v);
        char nb[NUMLEN];
        note(p, "LineWidth %s", num(nb, v));
        
        return JS_UNDEFINED;
    }

    int b = JS_ToBool(ctx, val);
    if (b < 0)
        return JS_EXCEPTION;
    /*
     * **The one performance knob this API needs**, and it is measured:
     * `tests/manual/cairo-cost.c` puts a jagged 5000-point line at 109 ms
     * antialiased and 7.8 ms without.  The cost is in pixels covered, not in
     * points, so a drawing that crosses its own height on every segment is the
     * one shape that wants this off.
     */
    cairo_set_antialias(p->cr, b ? CAIRO_ANTIALIAS_DEFAULT : CAIRO_ANTIALIAS_NONE);
    note(p, "Antialias %s", b ? "true" : "false");
    return JS_UNDEFINED;
}

/* A dash pattern as an array of lengths; `[]` is a solid line. */
static JSValue painter_get_dash(JSContext *ctx, JSValueConst this_val)
{
    BtaPainter *p = painter_of(ctx, this_val);
    if (!p)
        return JS_EXCEPTION;

    int     n   = cairo_get_dash_count(p->cr);
    JSValue arr = JS_NewArray(ctx);

    if (n > 0) {
        double *dashes = g_new0(double, n);
        double  offset = 0;
        cairo_get_dash(p->cr, dashes, &offset);
        for (int i = 0; i < n; i++)
            JS_SetPropertyUint32(ctx, arr, i, JS_NewFloat64(ctx, dashes[i]));
        g_free(dashes);
    }
    return arr;
}

static JSValue painter_set_dash(JSContext *ctx, JSValueConst this_val,
                                JSValueConst val)
{
    BtaPainter *p = painter_of(ctx, this_val);
    if (!p)
        return JS_EXCEPTION;
    if (!JS_IsArray(val))
        return JS_ThrowTypeError(ctx, "LineDash expects an array of lengths "
                                      "([] for a solid line)");

    JSValue  lenv = JS_GetPropertyStr(ctx, val, "length");
    uint32_t n    = 0;
    JS_ToUint32(ctx, &n, lenv);
    JS_FreeValue(ctx, lenv);

    double *dashes = n ? g_new0(double, n) : NULL;
    GString *shown = g_string_new("LineDash [");
    double   total = 0;

    for (uint32_t i = 0; i < n; i++) {
        JSValue e  = JS_GetPropertyUint32(ctx, val, i);
        bool    no = false;
        dashes[i]  = arg_num(ctx, e, "LineDash", &no);
        JS_FreeValue(ctx, e);
        if (no || dashes[i] < 0) {
            /* Read before the free: the message used to quote the array after
             * releasing it, which came out right only because g_free does not
             * poison and is a use-after-free under a sanitizer. */
            double bad = dashes[i];

            g_free(dashes);
            g_string_free(shown, TRUE);
            return no ? JS_EXCEPTION
                      : JS_ThrowRangeError(ctx, "LineDash: %g is not a length",
                                           bad);
        }
        if (i)
            g_string_append_c(shown, ',');
        note_num(shown, dashes[i]);
        total += dashes[i];
    }

    if (n && !(total > 0)) {
        g_free(dashes);
        g_string_free(shown, TRUE);
        return JS_ThrowRangeError(ctx, "LineDash: every length is 0, which is no "
                                       "pattern ([] is a solid line)");
    }

    cairo_set_dash(p->cr, dashes, (int)n, 0);
    g_string_append_c(shown, ']');
    note(p, "%s", shown->str);
    g_string_free(shown, TRUE);
    g_free(dashes);
    return JS_UNDEFINED;
}

/*
 * `LineCap` and `LineJoin`: the words GTK's own CSS uses, spelled as this
 * language spells an enumerated value -- refused by name, since a cap nobody
 * meant is a drawing that looks almost right.
 */
static const struct { const char *name; cairo_line_cap_t cap; } CAPS[] = {
    { "Butt", CAIRO_LINE_CAP_BUTT }, { "Round", CAIRO_LINE_CAP_ROUND },
    { "Square", CAIRO_LINE_CAP_SQUARE },
};
static const struct { const char *name; cairo_line_join_t join; } JOINS[] = {
    { "Miter", CAIRO_LINE_JOIN_MITER }, { "Round", CAIRO_LINE_JOIN_ROUND },
    { "Bevel", CAIRO_LINE_JOIN_BEVEL },
};

static JSValue painter_get_cap(JSContext *ctx, JSValueConst this_val)
{
    BtaPainter *p = painter_of(ctx, this_val);
    if (!p)
        return JS_EXCEPTION;

    cairo_line_cap_t cap = cairo_get_line_cap(p->cr);
    for (guint i = 0; i < G_N_ELEMENTS(CAPS); i++)
        if (CAPS[i].cap == cap)
            return JS_NewString(ctx, CAPS[i].name);
    return JS_NewString(ctx, CAPS[0].name);
}

static JSValue painter_set_cap(JSContext *ctx, JSValueConst this_val,
                               JSValueConst val)
{
    BtaPainter *p = painter_of(ctx, this_val);
    if (!p)
        return JS_EXCEPTION;

    const char *s = JS_ToCString(ctx, val);
    if (!s)
        return JS_EXCEPTION;

    for (guint i = 0; i < G_N_ELEMENTS(CAPS); i++)
        if (!strcmp(s, CAPS[i].name)) {
            cairo_set_line_cap(p->cr, CAPS[i].cap);
            note(p, "LineCap %s", s);
            JS_FreeCString(ctx, s);
            return JS_UNDEFINED;
        }

    JSValue e = JS_ThrowRangeError(ctx, "LineCap: '%s' is not one of "
                                       "Butt, Round, Square", s);
    JS_FreeCString(ctx, s);
    return e;
}

static JSValue painter_get_join(JSContext *ctx, JSValueConst this_val)
{
    BtaPainter *p = painter_of(ctx, this_val);
    if (!p)
        return JS_EXCEPTION;

    cairo_line_join_t join = cairo_get_line_join(p->cr);
    for (guint i = 0; i < G_N_ELEMENTS(JOINS); i++)
        if (JOINS[i].join == join)
            return JS_NewString(ctx, JOINS[i].name);
    return JS_NewString(ctx, JOINS[0].name);
}

static JSValue painter_set_join(JSContext *ctx, JSValueConst this_val,
                                JSValueConst val)
{
    BtaPainter *p = painter_of(ctx, this_val);
    if (!p)
        return JS_EXCEPTION;

    const char *s = JS_ToCString(ctx, val);
    if (!s)
        return JS_EXCEPTION;

    for (guint i = 0; i < G_N_ELEMENTS(JOINS); i++)
        if (!strcmp(s, JOINS[i].name)) {
            cairo_set_line_join(p->cr, JOINS[i].join);
            note(p, "LineJoin %s", s);
            JS_FreeCString(ctx, s);
            return JS_UNDEFINED;
        }

    JSValue e = JS_ThrowRangeError(ctx, "LineJoin: '%s' is not one of "
                                       "Miter, Round, Bevel", s);
    JS_FreeCString(ctx, s);
    return e;
}

/* ------------------------------------------------------------------- text */

/*
 * What a caller may say about a run of text, on the painter and on `Text` alike:
 * `{ Width, Markup, Align }`.
 *
 * **`Markup` is the one that is not a convenience.** A paragraph whose font
 * changes mid-line -- a word in bold, a name in italic, a code span in a
 * monospace -- cannot be laid out by measuring a string and breaking it: the
 * break has to be decided by whatever knows how wide each piece is, and that is
 * Pango. `Label` has had `Markup` since the beginning for exactly this reason;
 * this is the same answer where the text is *drawn* rather than packed, and it
 * is what `lib/markdown` renders a paragraph with.
 *
 * `Width` wraps (the same wrap `Text.Measure` has always measured with) and `Align`
 * is what the wrapped lines are aligned to inside it -- a right-aligned column
 * of numbers, a centred caption -- which is the one thing a caller could not do
 * for itself once Pango, and not the caller, is breaking the lines.
 */
typedef struct {
    int            width;        /* wrap to this many pixels; 0 for no wrap */
    bool           markup;       /* the text is Pango markup */
    PangoAlignment align;
} TextOpts;

static bool text_opts(JSContext *ctx, JSValueConst v, const char *where,
                      TextOpts *o)
{
    o->width  = 0;
    o->markup = false;
    o->align  = PANGO_ALIGN_LEFT;

    if (JS_IsUndefined(v) || JS_IsNull(v))
        return true;
    if (!JS_IsObject(v) || JS_IsArray(v)) {
        JS_ThrowTypeError(ctx, "%s: the options are { Width, Markup, Align }", where);
        return false;
    }

    JSValue w = JS_GetPropertyStr(ctx, v, "Width");
    if (!JS_IsUndefined(w) && JS_ToInt32(ctx, &o->width, w)) {
        JS_FreeValue(ctx, w);
        return false;
    }
    JS_FreeValue(ctx, w);

    JSValue m = JS_GetPropertyStr(ctx, v, "Markup");
    if (!JS_IsUndefined(m)) {
        /* `JS_ToBool` answers -1 for a conversion that threw -- a getter on the
         * options object, which is a thing a caller may hand us -- and -1 into a
         * `bool` is `true`, so the failure would have been a markup run laid out
         * with an exception already pending. Every other option here checks; so
         * does this one. */
        int on = JS_ToBool(ctx, m);

        JS_FreeValue(ctx, m);
        if (on < 0)
            return false;
        o->markup = on != 0;
    } else {
        JS_FreeValue(ctx, m);
    }

    JSValue a = JS_GetPropertyStr(ctx, v, "Align");
    if (!JS_IsUndefined(a) && !JS_IsNull(a)) {
        const char *s = JS_ToCString(ctx, a);
        JS_FreeValue(ctx, a);
        if (!s)
            return false;

        bool ok = true;
        if      (!strcmp(s, "Left"))   o->align = PANGO_ALIGN_LEFT;
        else if (!strcmp(s, "Center")) o->align = PANGO_ALIGN_CENTER;
        else if (!strcmp(s, "Right"))  o->align = PANGO_ALIGN_RIGHT;
        else {
            JS_ThrowRangeError(ctx, "%s: Align '%s' is not Left, Center or Right",
                               where, s);
            ok = false;
        }
        JS_FreeCString(ctx, s);
        return ok;
    }
    JS_FreeValue(ctx, a);
    return true;
}

/*
 * The text into the layout, with everything the options say -- and with
 * everything they do not say **put back**, because both layouts here are kept
 * and reused: a width, an alignment or an attribute list left over from the last
 * call is a paragraph that wraps where nobody asked it to.
 *
 * Markup goes through `pango_parse_markup` rather than
 * `pango_layout_set_markup`, which swallows a parse error as a warning on the
 * console and lays out nothing. A `<b>` that was never closed -- or a `&` that
 * should have been escaped -- is a mistake in the caller's string, and it throws
 * where it was written.
 */
static bool layout_text(JSContext *ctx, PangoLayout *l, const char *s,
                        const TextOpts *o, const char *where)
{
    if (o->markup) {
        PangoAttrList *attrs = NULL;
        char          *plain = NULL;
        GError        *err   = NULL;

        if (!pango_parse_markup(s, -1, 0, &attrs, &plain, NULL, &err)) {
            JS_ThrowTypeError(ctx, "%s: the markup is not valid -- %s", where,
                              err ? bta_gerror_text(err) : "parse error");
            g_clear_error(&err);
            return false;
        }
        pango_layout_set_text(l, plain, -1);
        pango_layout_set_attributes(l, attrs);
        pango_attr_list_unref(attrs);
        g_free(plain);
    } else {
        pango_layout_set_attributes(l, NULL);
        pango_layout_set_text(l, s, -1);
    }

    /* **`WORD_CHAR` and not `WORD`**: a word wider than the box has to go
     * somewhere, and breaking it is the only answer that stays inside the width
     * the caller asked about. Wrapping that silently overflows would make the
     * measurement a lie. */
    pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
    pango_layout_set_width(l, o->width > 0 ? o->width * PANGO_SCALE : -1);
    pango_layout_set_alignment(l, o->align);
    return true;
}

/* What a `Dump()` line says about the options, or nothing when there are none:
 * a drawing asserted off its dump is asserted on the wrap and the markup too,
 * and a line that read the same either way could not be. */
static void note_opts(GString *out, const TextOpts *o)
{
    if (o->width > 0)                  g_string_append_printf(out, " width %d", o->width);
    if (o->align == PANGO_ALIGN_CENTER) g_string_append(out, " center");
    if (o->align == PANGO_ALIGN_RIGHT)  g_string_append(out, " right");
    if (o->markup)                      g_string_append(out, " markup");
}


/*
 * One `PangoLayout`, kept and reused.  Measured: 200 labels laid out and drawn
 * cost 1.84 ms, and measuring alone 0.75 ms -- so measuring is 40% of drawing
 * and a layout built per call would be most of a chart's text budget.
 */
static char *metrics_default_font(void);
static void  metrics_resolution(PangoLayout *layout);

/*
 * A font description said over another: what `spec` names wins, and what it
 * leaves out comes from `base`. **A partial description is a change, not a
 * font** -- `"Bold 11"` is the surface's own family in bold at 11, as a
 * control's `Font` is -- where taking it alone handed the missing family to
 * Pango's own default, which drew serif beside a sans interface. A `spec`
 * that names its family is what it always was. The answer is the caller's.
 */
static PangoFontDescription *font_over(const PangoFontDescription *base,
                                       const char *spec)
{
    PangoFontDescription *said = pango_font_description_from_string(spec);

    if (!base)
        return said;
    PangoFontDescription *out = pango_font_description_copy(base);
    pango_font_description_merge(out, said, TRUE);
    pango_font_description_free(said);
    return out;
}

/*
 * Every frame starts at its surface's font. The layout is the painter's, kept
 * for the frame's calls -- measuring is 40% of drawing -- and was kept across
 * frames too, so a frame that set no `Font` drew in the last frame's, and the
 * control's own font was read once, on its first frame: a `Font` assigned to
 * the control later, a theme or a text scale did not reach the drawing. One
 * layout a frame keeps the first and costs nothing the second needs.
 */
static void painter_fresh_text(BtaPainter *p)
{
    if (p->layout) {
        g_object_unref(p->layout);
        p->layout = NULL;
    }
    if (p->base) {
        pango_font_description_free(p->base);
        p->base = NULL;
    }
}

static PangoLayout *painter_layout(BtaPainter *p)
{
    if (!p->layout) {
        p->layout = pango_cairo_create_layout(p->cr);
        /* The widget's own font, so a drawing follows the desktop's font and its
         * text scale the way every control does. */
#ifndef BTA_HEADLESS
        if (p->w && p->w->inner) {
            PangoContext *pc = gtk_widget_get_pango_context(p->w->inner);
            if (pc)
                pango_layout_set_font_description(
                    p->layout, pango_context_get_font_description(pc));
        } else
#endif
        {
            /* A painter `Drawing` made has no widget, so it draws with what
             * `Text` measures with -- the same default font and the same
             * resolution -- or a report measured by one is drawn by the other
             * in a different size. */
            char *name = metrics_default_font();
            if (name && *name) {
                PangoFontDescription *fd = pango_font_description_from_string(name);
                pango_layout_set_font_description(p->layout, fd);
                pango_font_description_free(fd);
            }
            g_free(name);
            metrics_resolution(p->layout);
        }
        /* Kept apart from the layout's, which every `Font` replaces: each one is
         * said over this, never over the last -- `"Italic 9"` then `"Bold 11"`
         * is bold at 11, not a bold italic nobody asked for. */
        const PangoFontDescription *start = pango_layout_get_font_description(p->layout);
        if (start)
            p->base = pango_font_description_copy(start);
    } else {
        pango_cairo_update_layout(p->cr, p->layout);
    }
    return p->layout;
}

static JSValue painter_get_font(JSContext *ctx, JSValueConst this_val)
{
    BtaPainter *p = painter_of(ctx, this_val);
    if (!p)
        return JS_EXCEPTION;

    const PangoFontDescription *fd =
        pango_layout_get_font_description(painter_layout(p));
    if (!fd)
        return JS_NewString(ctx, "");

    char   *text = pango_font_description_to_string(fd);
    JSValue out  = JS_NewString(ctx, text ? text : "");
    g_free(text);
    return out;
}

static JSValue painter_set_font(JSContext *ctx, JSValueConst this_val,
                                JSValueConst val)
{
    BtaPainter *p = painter_of(ctx, this_val);
    if (!p)
        return JS_EXCEPTION;

    const char *s = bta_to_text(ctx, val, "Font");
    if (!s)
        return JS_EXCEPTION;

    PangoLayout          *layout = painter_layout(p);
    PangoFontDescription *fd     = font_over(p->base, s);
    pango_layout_set_font_description(layout, fd);
    pango_font_description_free(fd);

    note(p, "Font %s", s);
    JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}

/* The text laid out, and the two numbers a caller wants from it.  Both measure
 * the string given: a chart asking for the height of a line passes "0".
 *
 * The options are the same ones `Text` draws with, so a wrapped run is measured
 * at the width it will be drawn at and a markup run measures what the markup
 * really lays out as -- the alternative being the caller measuring the tags. */
static bool painter_measure(JSContext *ctx, BtaPainter *p, JSValueConst v,
                            JSValueConst opts, const char *where,
                            int *width, int *height)
{
    TextOpts o;
    if (!text_opts(ctx, opts, where, &o))
        return false;

    const char *s = JS_ToCString(ctx, v);
    if (!s)
        return false;

    PangoLayout *l  = painter_layout(p);
    bool         ok = layout_text(ctx, l, s, &o, where);

    if (ok)
        pango_layout_get_pixel_size(l, width, height);
    JS_FreeCString(ctx, s);
    return ok;
}

enum { MEASURE_WIDTH, MEASURE_HEIGHT };

static JSValue painter_measure_js(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv, int magic)
{
    BtaPainter *p = painter_of(ctx, this_val);
    if (!p)
        return JS_EXCEPTION;

    int w = 0, h = 0;
    const char *where = magic == MEASURE_WIDTH ? "TextWidth" : "TextHeight";

    if (argc < 1)
        return JS_ThrowTypeError(ctx, "%s(text, [options]) needs text", where);
    if (!bta_options_refuse(ctx, argc > 1 ? argv[1] : JS_UNDEFINED,
                            "Painter", where))
        return JS_EXCEPTION;
    if (!painter_measure(ctx, p, argv[0],
                         argc > 1 ? argv[1] : JS_UNDEFINED,
                         where, &w, &h))
        return JS_EXCEPTION;
    return JS_NewInt32(ctx, magic == MEASURE_WIDTH ? w : h);
}

static JSValue painter_text(JSContext *ctx, JSValueConst this_val,
                            int argc, JSValueConst *argv)
{
    BtaPainter *p = painter_of(ctx, this_val);
    if (!p)
        return JS_EXCEPTION;
    if (argc < 3)
        return JS_ThrowTypeError(ctx, "Text expects (text, x, y, [options])");

    bool   bad = false;
    double x   = arg_num(ctx, argv[1], "Text", &bad);
    double y   = arg_num(ctx, argv[2], "Text", &bad);
    if (bad)
        return JS_EXCEPTION;

    if (!bta_options_refuse(ctx, argc > 3 ? argv[3] : JS_UNDEFINED,
                            "Painter", "Text"))
        return JS_EXCEPTION;

    TextOpts o;
    if (!text_opts(ctx, argc > 3 ? argv[3] : JS_UNDEFINED, "Text", &o))
        return JS_EXCEPTION;

    const char *s = JS_ToCString(ctx, argv[0]);
    if (!s)
        return JS_EXCEPTION;

    char         nb[NUMLEN], nb2[NUMLEN];
    PangoLayout *l = painter_layout(p);

    if (!layout_text(ctx, l, s, &o, "Text")) {
        JS_FreeCString(ctx, s);
        return JS_EXCEPTION;
    }
    cairo_move_to(p->cr, x, y);
    pango_cairo_show_layout(p->cr, l);
    /*
     * **And the path is cleared afterwards**, which cairo does not do on its own.
     * Drawing text leaves a current point, so the next `Arc` -- which appends,
     * because that is what a pie slice wants -- joined it with a line from
     * wherever the label was. That was a stray diagonal across the first drawing
     * this file ever made, and it is nobody's idea of what `Text` does: it puts
     * ink down like `Fill` and `Stroke`, and those leave no path behind either.
     */
    cairo_new_path(p->cr);

    GString *line = g_string_new(NULL);
    g_string_append_printf(line, "Text \"%s\" at (%s,%s)", s, num(nb, x), num(nb2, y));
    note_opts(line, &o);
    note(p, "%s", line->str);
    g_string_free(line, TRUE);

    JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}

/* ----------------------------------------------------------------- images
 *
 * `Image(path, x, y, [width], [height])`: a file, decoded once, put down at a
 * point.
 *
 * The decoding is GTK's own -- `gdk_texture_new_from_filename`, the same call
 * `Picture.File` makes, so the two agree about what counts as an image and say
 * the same thing about a file that is not one. The pixels are then downloaded
 * into a cairo surface, because a `Painter` is a cairo context and nothing else;
 * `gdk_texture_download` writes exactly the ARGB32 cairo wants, which is why
 * there is no format conversion here to get wrong.
 *
 * **That download is the expensive part and a drawing paints every frame**, so
 * it is cached: a 1200x600 logo is 2.8 MB of ARGB and re-reading it sixty times
 * a second is the whole frame budget. The cache is keyed by path and holds the
 * file's mtime and size beside it, so a logo replaced on disk is read again
 * instead of being the old one until the program restarts.
 */

typedef struct {
    cairo_surface_t *surface;
    gint64           mtime;
    gint64           size;
} BtaImage;

static void image_free(gpointer data)
{
    BtaImage *img = data;

    cairo_surface_destroy(img->surface);
    g_free(img);
}

static bool image_stat(const char *path, gint64 *mtime, gint64 *size)
{
    GStatBuf st;

    if (g_stat(path, &st) != 0)
        return false;
    *mtime = (gint64)st.st_mtime;
    *size  = (gint64)st.st_size;
    return true;
}

/*
 * Bounded by count, and emptied whole rather than by age: a drawing uses a
 * handful of images -- a logo, a signature, a few icons -- and the caller that
 * walks ten thousand photographs is the one this must not grow without end for.
 * An LRU for a table that holds four things is more code than it saves.
 */
#define IMAGE_CACHE_MAX 32

#ifdef BTA_HEADLESS
/*
 * The core's picture: GdkPixbuf rows are straight RGBA, cairo's ARGB32 is
 * premultiplied. Converting here is what lets `Drawing` and `Painter.Image`
 * paint a logo without GDK, which is a toolkit this host does not link.
 */
static cairo_surface_t *surface_of_pixbuf(JSContext *ctx, GdkPixbuf *pb,
                                          const char *what)
{
    GdkPixbuf *alpha = NULL;

    if (!gdk_pixbuf_get_has_alpha(pb)) {
        alpha = gdk_pixbuf_add_alpha(pb, FALSE, 0, 0, 0);
        if (!alpha) {
            JS_ThrowPlainError(ctx, "Image: cannot read %s", what);
            return NULL;
        }
        pb = alpha;
    }

    int w = gdk_pixbuf_get_width(pb);
    int h = gdk_pixbuf_get_height(pb);
    cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);

    if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
        JS_ThrowRangeError(ctx, "Image: %s is %dx%d, which is too big to draw (%s)",
                           what, w, h,
                           cairo_status_to_string(cairo_surface_status(surface)));
        cairo_surface_destroy(surface);
        if (alpha)
            g_object_unref(alpha);
        return NULL;
    }

    unsigned char *dst = cairo_image_surface_get_data(surface);
    int            dstride = cairo_image_surface_get_stride(surface);
    int            sstride = gdk_pixbuf_get_rowstride(pb);
    const guchar  *src     = gdk_pixbuf_get_pixels(pb);

    for (int y = 0; y < h; y++) {
        /* `size_t` before the multiply: a 32767-pixel-wide picture passes
         * INT_MAX at row 16384, and an `int` product would land before `dst`. */
        guint32       *row = (guint32 *)(dst + (size_t)y * (size_t)dstride);
        const guchar  *p   = src + (size_t)y * (size_t)sstride;

        for (int x = 0; x < w; x++, p += 4) {
            guint a = p[3];
            guint r = (p[0] * a + 127) / 255;
            guint g = (p[1] * a + 127) / 255;
            guint b = (p[2] * a + 127) / 255;

            row[x] = (a << 24) | (r << 16) | (g << 8) | b;
        }
    }
    cairo_surface_mark_dirty(surface);
    if (alpha)
        g_object_unref(alpha);
    return surface;
}

static GdkPixbuf *pixbuf_from_bytes(JSContext *ctx, JSValueConst val,
                                    const char *what)
{
    size_t         len  = 0;
    const uint8_t *data = bta_bytes_get(val, &len);
    GError        *error = NULL;
    GdkPixbufLoader *loader = gdk_pixbuf_loader_new();
    GdkPixbuf     *pb    = NULL;

    if (!gdk_pixbuf_loader_write(loader, data, len, &error) ||
        !gdk_pixbuf_loader_close(loader, &error)) {
        JS_ThrowTypeError(ctx, "Image: cannot read %s: %s", what,
                          error ? bta_gerror_text(error) : "not an image");
        g_clear_error(&error);
        g_object_unref(loader);
        return NULL;
    }
    pb = gdk_pixbuf_loader_get_pixbuf(loader);
    if (pb)
        g_object_ref(pb);
    g_object_unref(loader);
    if (!pb)
        JS_ThrowTypeError(ctx, "Image: cannot read %s: not an image", what);
    return pb;
}
#endif

/*
 * A texture, downloaded into a cairo surface cairo can paint from.
 *
 * Shared by the two roads into `Painter.Image` -- a path and a `Bytes` -- so the
 * ceiling check and the `mark_dirty` that the first one learned the hard way
 * apply to the second without being written twice. `what` only names the thing
 * in the complaint: a file name, or how many bytes there were.
 */
#ifndef BTA_HEADLESS
static cairo_surface_t *surface_of_texture(JSContext *ctx, GdkTexture *texture,
                                           const char *what)
{
    int w = gdk_texture_get_width(texture);
    int h = gdk_texture_get_height(texture);

    cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);

    /* A surface cairo refused -- a picture too big for the allocator, most of
     * them -- has no data to write into, and downloading into that NULL is a
     * crash rather than a bad drawing. */
    if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
        JS_ThrowRangeError(ctx, "Image: %s is %dx%d, which is too big to draw (%s)",
                           what, w, h,
                           cairo_status_to_string(cairo_surface_status(surface)));
        cairo_surface_destroy(surface);
        return NULL;
    }

    gdk_texture_download(texture, cairo_image_surface_get_data(surface),
                         cairo_image_surface_get_stride(surface));
    /* Written behind cairo's back, so it has to be told. Without this the first
     * paint shows whatever the surface was allocated with, which is nothing. */
    cairo_surface_mark_dirty(surface);
    return surface;
}
#endif

static cairo_surface_t *image_surface(JSContext *ctx, const char *path)
{
    static GHashTable *cache;

    gint64 mtime = 0, size = 0;
    bool   known = image_stat(path, &mtime, &size);

    if (!cache)
        cache = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, image_free);

    BtaImage *have = g_hash_table_lookup(cache, path);
    if (have && known && have->mtime == mtime && have->size == size)
        return have->surface;

    GError *error = NULL;
    cairo_surface_t *surface = NULL;

#ifdef BTA_HEADLESS
    GdkPixbuf *pixbuf = gdk_pixbuf_new_from_file(path, &error);

    if (!pixbuf) {
        JS_ThrowTypeError(ctx, "Image: cannot read %s: %s", path,
                          error ? bta_gerror_text(error) : "not an image");
        g_clear_error(&error);
        return NULL;
    }
    surface = surface_of_pixbuf(ctx, pixbuf, path);
    g_object_unref(pixbuf);
#else
    GdkTexture *texture = gdk_texture_new_from_filename(path, &error);

    if (!texture) {
        JS_ThrowTypeError(ctx, "Image: cannot read %s: %s", path,
                          error ? bta_gerror_text(error) : "not an image");
        g_clear_error(&error);
        return NULL;
    }
    surface = surface_of_texture(ctx, texture, path);
    g_object_unref(texture);
#endif
    if (!surface)
        return NULL;

    if (g_hash_table_size(cache) >= IMAGE_CACHE_MAX)
        g_hash_table_remove_all(cache);

    BtaImage *img = g_new0(BtaImage, 1);
    img->surface = surface;
    img->mtime   = mtime;
    img->size    = size;
    g_hash_table_insert(cache, g_strdup(path), img);
    return surface;
}

static JSValue painter_image(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv)
{
    BtaPainter *p = painter_of(ctx, this_val);
    if (!p)
        return JS_EXCEPTION;
    if (argc < 3)
        return JS_ThrowTypeError(ctx,
            "Image expects (path or bytes, x, y, [width], [height])");

    bool   bad = false;
    double x   = arg_num(ctx, argv[1], "Image", &bad);
    double y   = arg_num(ctx, argv[2], "Image", &bad);
    double ww  = (argc > 3 && !JS_IsUndefined(argv[3]))
                     ? arg_num(ctx, argv[3], "Image", &bad) : -1;
    double hh  = (argc > 4 && !JS_IsUndefined(argv[4]))
                     ? arg_num(ctx, argv[4], "Image", &bad) : -1;
    if (bad)
        return JS_EXCEPTION;

    /*
     * A path, the bytes themselves or a `Bitmap`, which are the same picture
     * arriving by three roads: `Http` answers `Bytes` and `File.LoadBytes`
     * reads them, and `Bitmap` is the value a scale or a crop already made. A
     * drawing that had to write a temporary file to paint a downloaded logo was
     * the gap. The argument decides, because there is nothing to configure: a
     * string is a file, `Bytes` are the image, and a `Bitmap` is the picture
     * already decoded.
     *
     * **Bytes are decoded on every call and the cache is the path's alone.** A
     * path is a stable key with an mtime behind it; bytes are a pointer that can
     * be freed and another allocated at the same address, so a cache keyed on
     * them would eventually paint the wrong picture -- the one failure this is
     * not worth risking. Measured on this machine, a 640x480 PNG decodes in
     * about 1.5 ms, so a report drawing a logo per page pays nothing worth
     * naming; a handler that paints the same bytes sixty times a second wants a
     * `Picture` with `LoadBytes` instead, which decodes once.
     */
    size_t           blen  = 0;
    const char      *path  = NULL;
    cairo_surface_t *img   = NULL;
    cairo_surface_t *owned = NULL;
    bool             named_bitmap = false;

    GdkPixbuf *bitmap = bta_bitmap_pixbuf(argv[0]);
    if (bitmap) {
#ifdef BTA_HEADLESS
        owned = img = surface_of_pixbuf(ctx, bitmap, "Bitmap");
#else
        G_GNUC_BEGIN_IGNORE_DEPRECATIONS
        GdkTexture *texture = gdk_texture_new_for_pixbuf(bitmap);
        G_GNUC_END_IGNORE_DEPRECATIONS
        owned = img = surface_of_texture(ctx, texture, "Bitmap");
        g_object_unref(texture);
#endif
        named_bitmap = true;
        if (!img)
            return JS_EXCEPTION;
    } else if (bta_bytes_get(argv[0], &blen)) {
        char bnamed[32];

        g_snprintf(bnamed, sizeof bnamed, "%zu bytes", blen);
#ifdef BTA_HEADLESS
        GdkPixbuf *pb = pixbuf_from_bytes(ctx, argv[0], bnamed);

        if (!pb)
            return JS_EXCEPTION;
        owned = img = surface_of_pixbuf(ctx, pb, bnamed);
        g_object_unref(pb);
#else
        GdkTexture *texture = bta_texture_from_bytes(ctx, argv[0], "Image");

        if (!texture)
            return JS_EXCEPTION;
        owned = img = surface_of_texture(ctx, texture, bnamed);
        g_object_unref(texture);
#endif
        if (!img)
            return JS_EXCEPTION;
    } else {
        /* Only a string is a file: `Image(undefined)` or a number is a
         * mistake, not a file called "undefined" in the current folder. */
        path = bta_file_path(ctx, argv[0], "Painter.Image");
        if (!path)
            return JS_EXCEPTION;

        img = image_surface(ctx, path);
        if (!img) {
            JS_FreeCString(ctx, path);
            return JS_EXCEPTION;
        }
    }

    double iw = cairo_image_surface_get_width(img);
    double ih = cairo_image_surface_get_height(img);
    if (iw <= 0 || ih <= 0) {
        if (owned) cairo_surface_destroy(owned);
        JS_FreeCString(ctx, path);
        return JS_UNDEFINED;
    }

    /* **One side given scales the other with it.** A logo is placed by its
     * height and its width is whatever the picture is -- asking a caller to
     * work the second number out from the first is asking it to know the file's
     * proportions, which is the one thing it read the file to avoid. */
    double dw = ww > 0 ? ww : (hh > 0 ? iw * (hh / ih) : iw);
    double dh = hh > 0 ? hh : (ww > 0 ? ih * (ww / iw) : ih);

    cairo_save(p->cr);
    cairo_translate(p->cr, x, y);
    cairo_scale(p->cr, dw / iw, dh / ih);
    cairo_set_source_surface(p->cr, img, 0, 0);
    /* `Paint` and not a rectangle and a fill: a fill would run over whatever
     * path the handler had already started, and the source's own extent is
     * what bounds the ink -- outside the picture it is transparent. */
    cairo_pattern_set_filter(cairo_get_source(p->cr), CAIRO_FILTER_GOOD);
    cairo_paint(p->cr);
    cairo_restore(p->cr);

    char nb[NUMLEN], nb2[NUMLEN], nb3[NUMLEN], nb4[NUMLEN], named[32];

    if (named_bitmap)
        g_snprintf(named, sizeof named, "Bitmap");
    else if (!path)
        g_snprintf(named, sizeof named, "%zu bytes", blen);

    /* The dump names the source the caller gave: a file by its path, and bytes
     * by how many -- which is what a test can assert and a person can recognise
     * without the picture. */
    note(p, "Image \"%s\" at (%s,%s) %sx%s", path ? path : named,
         num(nb, x), num(nb2, y), num(nb3, dw), num(nb4, dh));

    if (owned)
        cairo_surface_destroy(owned);
    JS_FreeCString(ctx, path);
    return JS_UNDEFINED;
}

/* --------------------------------------------------- Text: what it measures
 *
 * The same two questions `Painter.TextWidth` and `TextHeight` answer, asked
 * where there is no painter -- which is everywhere a layout is *decided* rather
 * than drawn.
 *
 * A painter is valid only inside the `Draw` it came from, and that is not a
 * restriction to be worked around: it wraps a cairo context GTK owns for the
 * length of one frame. But the thing that needs a measurement usually needs it
 * *before* the frame: a report that must answer how many pages it has before a
 * preview has drawn anything, a band that grows to fit its text, a column sized
 * to the widest value in it. Reported by an application that had to declare
 * every band height and hope, and granted here.
 *
 * **The numbers are the ones a `Painter` would give**, which is the whole point
 * of it: the same font map, and the desktop's own resolution off `gtk-xft-dpi`,
 * so a text scale of 125% moves both. `tests/widgets` asserts that equality
 * rather than trusting it.
 */

/* One context and one layout, kept. Building either per call is what makes a
 * measuring API cost more than the drawing it was meant to save -- measured for
 * the painter's own: a layout per call would be most of a chart's text budget. */
static PangoLayout *metrics_layout(void)
{
    static PangoLayout *layout;

    if (!layout) {
        PangoContext *pc =
            pango_font_map_create_context(pango_cairo_font_map_get_default());
        layout = pango_layout_new(pc);
        g_object_unref(pc);
    }

    metrics_resolution(layout);
    return layout;
}

/* The desktop's resolution, off `gtk-xft-dpi`, on the layout's context. Shared
 * with a painter that has no widget, which must measure what `Text` measures. */
static void metrics_resolution(PangoLayout *layout)
{
    /* Asked every time rather than once: the text scale can change while the
     * program runs, and a cached resolution would answer for the old one. */
#ifndef BTA_HEADLESS
    GtkSettings *settings = gtk_settings_get_default();
    if (settings) {
        int dpi = -1;
        g_object_get(settings, "gtk-xft-dpi", &dpi, NULL);

        PangoContext *pc = pango_layout_get_context(layout);
        if (dpi > 0 && pango_cairo_context_get_resolution(pc) != dpi / 1024.0) {
            pango_cairo_context_set_resolution(pc, dpi / 1024.0);
            /* A layout caches what it worked out from its context, so the
             * context changing under it has to be said out loud or the first
             * measurement after a text-scale change is the old one. */
            pango_layout_context_changed(layout);
        }
    }
#else
    (void)layout;                  /* Pango's 96 dpi is the console's answer */
#endif
}

/*
 * The desktop's UI font, which is what a control draws with unless CSS says
 * otherwise -- and where there is no desktop to ask, a console project, GTK's
 * own default for `gtk-font-name`, which is what a window would have.
 *
 * **It used to answer `""` there**, and an empty font is not "the default", it
 * is Pango's: a serif. Nothing showed while nothing drew in a console project;
 * the first chart drawn through `Drawing` came out in Times beside a report in
 * a sans, because the report names its fonts and the chart does not.
 */
#define BTA_FALLBACK_FONT "Sans 10"

static char *metrics_default_font(void)
{
#ifdef BTA_HEADLESS
    return g_strdup(BTA_FALLBACK_FONT);
#else
    GtkSettings *settings = gtk_settings_get_default();
    char        *name     = NULL;

    if (settings)
        g_object_get(settings, "gtk-font-name", &name, NULL);
    if (!name || !*name) {
        g_free(name);
        name = g_strdup(BTA_FALLBACK_FONT);
    }
    return name;
#endif
}

/* The layout, loaded with the text, the font and the wrap width -- or NULL with
 * an exception pending. `font` and `options` are both optional and either may
 * be undefined. */
static PangoLayout *metrics_prepare(JSContext *ctx, const char *who,
                                    int argc, JSValueConst *argv)
{
    if (argc < 1) {
        JS_ThrowTypeError(ctx, "%s(text, [font], [options]) needs the text", who);
        return NULL;
    }

    const char *text = JS_ToCString(ctx, argv[0]);
    if (!text)
        return NULL;

    /* The font given is said over the default one, as a painter's is over its
     * surface's: a `Drawing` painter starts at this same default, so `"Bold
     * 11"` measured here and drawn there is one font. */
    char *chosen = NULL;
    if (argc > 1 && !JS_IsUndefined(argv[1]) && !JS_IsNull(argv[1])) {
        const char *given = JS_ToCString(ctx, argv[1]);
        if (!given) {
            JS_FreeCString(ctx, text);
            return NULL;
        }
        chosen = g_strdup(given);
        JS_FreeCString(ctx, given);
    }
    char *fallback = metrics_default_font();
    if (!chosen || !*chosen) {
        g_free(chosen);
        chosen = fallback;
        fallback = NULL;
    }

    if (!bta_options_refuse_who(ctx, argc > 2 ? argv[2] : JS_UNDEFINED, who)) {
        JS_FreeCString(ctx, text);
        g_free(chosen);
        g_free(fallback);
        return NULL;
    }

    TextOpts o;
    if (!text_opts(ctx, argc > 2 ? argv[2] : JS_UNDEFINED, who, &o)) {
        JS_FreeCString(ctx, text);
        g_free(chosen);
        g_free(fallback);
        return NULL;
    }

    PangoLayout *l = metrics_layout();

    /* **The layout is shared, so no font has to be said too.** With nothing
     * chosen and no desktop to ask -- a console project -- it used to keep the
     * font of the call before it, so `Text.Height("x")` after
     * `Text.Height("x", "Bold 18")` measured in Bold 18. */
    if (chosen && *chosen) {
        PangoFontDescription *base = fallback && *fallback
            ? pango_font_description_from_string(fallback) : NULL;
        PangoFontDescription *fd = font_over(base, chosen);
        pango_layout_set_font_description(l, fd);
        pango_font_description_free(fd);
        if (base)
            pango_font_description_free(base);
    } else {
        pango_layout_set_font_description(l, NULL);
    }
    g_free(chosen);
    g_free(fallback);

    bool ok = layout_text(ctx, l, text, &o, who);
    JS_FreeCString(ctx, text);
    return ok ? l : NULL;
}

enum { TEXT_WIDTH, TEXT_HEIGHT, TEXT_MEASURE, TEXT_LINES };

static JSValue js_text_measure(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv, int magic)
{
    static const char *const NAMES[] = { "Text.Width", "Text.Height",
                                         "Text.Measure", "Text.Lines" };

    /*
     * **`Lines` and `Markup` are refused together**, and it is not a gap.
     * The lines of a styled paragraph are runs and not strings: what comes back
     * is the text with the tags already consumed, so drawing them one by one
     * would draw a paragraph that had lost its bold. A caller that reached for
     * this wants `Painter.Text(markup, x, y, { Width, Markup: true })`, which
     * draws the whole block in one call -- broken by the same Pango that
     * measured it.
     */
    if (magic == TEXT_LINES && argc > 2 && JS_IsObject(argv[2])) {
        JSValue m  = JS_GetPropertyStr(ctx, argv[2], "Markup");
        bool    on = !JS_IsUndefined(m) && JS_ToBool(ctx, m);

        JS_FreeValue(ctx, m);
        if (on)
            return JS_ThrowTypeError(ctx, "Text.Lines: markup lays out as one "
                                          "block -- draw it with Painter.Text "
                                          "(text, x, y, { Width, Markup: true })");
    }

    PangoLayout *l = metrics_prepare(ctx, NAMES[magic], argc, argv);
    if (!l)
        return JS_EXCEPTION;

    int width = 0, height = 0;
    pango_layout_get_pixel_size(l, &width, &height);

    if (magic == TEXT_WIDTH)
        return JS_NewInt32(ctx, width);
    if (magic == TEXT_HEIGHT)
        return JS_NewInt32(ctx, height);

    if (magic == TEXT_MEASURE) {
        JSValue out = JS_NewObject(ctx);
        JS_SetPropertyStr(ctx, out, "Width",  JS_NewInt32(ctx, width));
        JS_SetPropertyStr(ctx, out, "Height", JS_NewInt32(ctx, height));
        JS_SetPropertyStr(ctx, out, "Lines",
                          JS_NewInt32(ctx, pango_layout_get_line_count(l)));
        return out;
    }

    /* The lines themselves, which is what a caller that will *draw* them needs:
     * measuring how many there are and then breaking the text some other way is
     * two answers to one question, and they disagree on the day it matters. */
    const char *laid = pango_layout_get_text(l);
    int         n    = pango_layout_get_line_count(l);
    JSValue     arr  = JS_NewArray(ctx);

    for (int i = 0; i < n; i++) {
        PangoLayoutLine *line = pango_layout_get_line_readonly(l, i);
        JS_SetPropertyUint32(ctx, arr, i,
                             JS_NewStringLen(ctx, laid + line->start_index,
                                             line->length));
    }
    return arr;
}

/* ------------------------------------------------------- where a character is
 *
 * The two questions a *selection* asks, and the two this surface could not
 * answer: **which character is under the pointer**, and **which rectangles
 * cover a range of them**. Everything else a drawn document needs was already
 * here -- it could measure a paragraph and draw it -- and neither of these can
 * be worked out by a caller: the layout knows where the lines broke, which run
 * is in which font, and which way the text is going, and none of that survives
 * being handed back as a list of strings.
 *
 * **The offsets are JS string indices**, not bytes and not code points, because
 * what the caller does with one is `plain.slice(from, to)`. Pango counts bytes,
 * so both directions are converted here rather than in every caller -- and the
 * conversion is UTF-16, so a document with an emoji in it still slices where it
 * was clicked.
 */

/* Byte index into a UTF-8 string -> JS string index. */
static int utf16_of_byte(const char *s, int at)
{
    const char *p   = s;
    const char *end = s + at;
    int         out = 0;

    while (p < end && *p) {
        out += g_utf8_get_char(p) > 0xFFFF ? 2 : 1;
        p = g_utf8_next_char(p);
    }
    return out;
}

/* And back: a JS string index -> byte index, clamped to the string. */
static int byte_of_utf16(const char *s, int at)
{
    const char *p   = s;
    int         out = 0;

    while (*p && out < at) {
        out += g_utf8_get_char(p) > 0xFFFF ? 2 : 1;
        p = g_utf8_next_char(p);
    }
    return (int) (p - s);
}

/* `metrics_prepare` reads (text, font, options); these two carry two numbers in
 * between, so the arguments it wants are handed to it in the order it wants
 * them. A second copy of that function would be a second place for the font
 * defaulting and the markup to drift. */
static PangoLayout *metrics_prepare_at(JSContext *ctx, const char *who,
                                       int argc, JSValueConst *argv)
{
    JSValueConst shifted[3] = {
        argv[0],
        argc > 3 ? argv[3] : JS_UNDEFINED,
        argc > 4 ? argv[4] : JS_UNDEFINED,
    };
    return metrics_prepare(ctx, who, 3, shifted);
}

/*
 * The character at a point, as a JS string index into the text as it was laid
 * out -- the *plain* text, with a markup run's tags already consumed.
 *
 * A point past the end of a line answers the end of that line and a point below
 * the last one answers the end of the text: a drag that leaves the paragraph
 * selects to where it left, which is what every text view does and what a
 * caller cannot do for itself without knowing where the lines are.
 *
 * The trailing half of a character counts as the next one, which is what makes
 * clicking between two letters land between them.
 */
static JSValue js_text_index_at(JSContext *ctx, JSValueConst this_val,
                                int argc, JSValueConst *argv)
{
    if (argc < 3)
        return JS_ThrowTypeError(ctx, "Text.IndexAt(text, x, y, [font], [options]) "
                                      "needs the text and a point");

    bool   bad = false;
    double x   = arg_num(ctx, argv[1], "Text.IndexAt", &bad);
    double y   = arg_num(ctx, argv[2], "Text.IndexAt", &bad);
    if (bad)
        return JS_EXCEPTION;

    PangoLayout *l = metrics_prepare_at(ctx, "Text.IndexAt", argc, argv);
    if (!l)
        return JS_EXCEPTION;

    const char *laid = pango_layout_get_text(l);

    /* **Above and below the text are the two ends of it**, and that is this
     * call's own answer rather than Pango's: `xy_to_index` clamps a point below
     * the last line onto that line at the given x, so a drag that left the
     * paragraph downwards on the left-hand side selected *backwards*. What a
     * pointer past the bottom means is "and all the rest of this one". */
    int width = 0, height = 0;
    pango_layout_get_pixel_size(l, &width, &height);

    if (y < 0)
        return JS_NewInt32(ctx, 0);
    if (y >= height)
        return JS_NewInt32(ctx, utf16_of_byte(laid, (int) strlen(laid)));

    int index = 0, trailing = 0;
    pango_layout_xy_to_index(l, (int) (x * PANGO_SCALE), (int) (y * PANGO_SCALE),
                             &index, &trailing);

    const char *at   = laid + index;

    for (int i = 0; i < trailing && *at; i++)
        at = g_utf8_next_char(at);

    return JS_NewInt32(ctx, utf16_of_byte(laid, (int) (at - laid)));
}

/*
 * The rectangles that cover the characters `from`..`to` -- one per line the
 * range crosses, and more than one on a line whose text changes direction.
 * This is what a selection is painted with, and it is the reason the range is
 * a pair of offsets rather than a pair of points: the offsets survive a resize
 * and a re-measure, and the rectangles do not.
 */
static JSValue js_text_bounds(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv)
{
    if (argc < 3)
        return JS_ThrowTypeError(ctx, "Text.Bounds(text, from, to, [font], [options]) "
                                      "needs the text and a range");

    int32_t from = 0, to = 0;
    if (JS_ToInt32(ctx, &from, argv[1]) || JS_ToInt32(ctx, &to, argv[2]))
        return JS_EXCEPTION;

    PangoLayout *l = metrics_prepare_at(ctx, "Text.Bounds", argc, argv);
    if (!l)
        return JS_EXCEPTION;

    if (to < from) { int32_t swap = from; from = to; to = swap; }

    const char *laid  = pango_layout_get_text(l);
    int         start = byte_of_utf16(laid, from < 0 ? 0 : from);
    int         end   = byte_of_utf16(laid, to   < 0 ? 0 : to);

    JSValue out = JS_NewArray(ctx);
    uint32_t n  = 0;

    PangoLayoutIter *iter = pango_layout_get_iter(l);
    do {
        PangoLayoutLine *line = pango_layout_iter_get_line_readonly(iter);
        int y0 = 0, y1 = 0;

        pango_layout_iter_get_line_yrange(iter, &y0, &y1);

        int a = MAX(start, line->start_index);
        int b = MIN(end,   line->start_index + line->length);
        if (a >= b)
            continue;

        int *ranges = NULL, count = 0;
        pango_layout_line_get_x_ranges(line, a, b, &ranges, &count);

        for (int i = 0; i < count; i++) {
            JSValue box = JS_NewObject(ctx);

            JS_SetPropertyStr(ctx, box, "X", JS_NewInt32(ctx, ranges[2 * i] / PANGO_SCALE));
            JS_SetPropertyStr(ctx, box, "Y", JS_NewInt32(ctx, y0 / PANGO_SCALE));
            JS_SetPropertyStr(ctx, box, "Width",
                              JS_NewInt32(ctx, (ranges[2 * i + 1] - ranges[2 * i]) / PANGO_SCALE));
            JS_SetPropertyStr(ctx, box, "Height", JS_NewInt32(ctx, (y1 - y0) / PANGO_SCALE));
            JS_SetPropertyUint32(ctx, out, n++, box);
        }
        g_free(ranges);
    } while (pango_layout_iter_next_line(iter));

    pango_layout_iter_free(iter);
    return out;
}

/*
 * Where the caret is drawn before the character at `index`: the third
 * question a text drawn by its program asks, after which character is under
 * the pointer and which rectangles a selection covers.  `Bounds` cannot answer
 * it -- an empty range covers nothing, and an empty line or the end of the
 * text has no character to take a rectangle from -- and a guess from the
 * neighbouring glyph lands on the wrong line at a wrap.  Pango's own cursor
 * position answers it, the strong one: where text typed in the paragraph's
 * direction appears.
 *
 * An index at a soft line break is the start of the next line, which is where
 * a typed character would go.  Doubles, not whole pixels as `Bounds` answers:
 * a layout whose glyphs do not fall on whole pixels keeps its fractions.
 */
static JSValue js_text_caret(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv)
{
    if (argc < 2)
        return JS_ThrowTypeError(ctx, "Text.Caret(text, index, [font], [options]) "
                                      "needs the text and an index");

    int32_t index = 0;
    if (!bta_to_int(ctx, argv[1], "Text.Caret", &index))
        return JS_EXCEPTION;

    JSValueConst shifted[3] = {
        argv[0],
        argc > 2 ? argv[2] : JS_UNDEFINED,
        argc > 3 ? argv[3] : JS_UNDEFINED,
    };
    PangoLayout *l = metrics_prepare(ctx, "Text.Caret", 3, shifted);
    if (!l)
        return JS_EXCEPTION;

    const char    *laid = pango_layout_get_text(l);
    PangoRectangle strong;

    pango_layout_get_cursor_pos(l, byte_of_utf16(laid, index < 0 ? 0 : index),
                                &strong, NULL);

    JSValue out = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, out, "X", JS_NewFloat64(ctx, (double) strong.x / PANGO_SCALE));
    JS_SetPropertyStr(ctx, out, "Y", JS_NewFloat64(ctx, (double) strong.y / PANGO_SCALE));
    JS_SetPropertyStr(ctx, out, "Height",
                      JS_NewFloat64(ctx, (double) strong.height / PANGO_SCALE));
    return out;
}

/*
 * The text as markup that says exactly it: `&`, `<` and `>` are what a document
 * carries and what a tag is made of, and the difference is one call.
 *
 * It is here rather than in the caller for the same reason the measurement is:
 * a library that escapes with three `replace`s of its own is a library whose
 * idea of markup and Pango's agree until they do not, and the failure is a
 * paragraph that throws -- or worse, one that quietly loses a `<` somebody
 * wrote. `lib/markdown` builds every paragraph through this.
 */
static JSValue js_text_escape(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv)
{
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "Text.EscapeMarkup(text) needs the text");

    const char *s = JS_ToCString(ctx, argv[0]);
    if (!s)
        return JS_EXCEPTION;

    char   *out = g_markup_escape_text(s, -1);
    JSValue v   = JS_NewString(ctx, out);

    g_free(out);
    JS_FreeCString(ctx, s);
    return v;
}

/*
 * ---------------------------------------------------------------- lines
 *
 * Two string questions that are not measurements, and that live here because
 * this is where a question about a string with no widget is asked: **which
 * line a search position falls on**, and **the position of a line and a
 * column**.  `Editor` answers both over its own buffer and shares the walk.
 *
 * **The units are the two the runtime has, and they are not the same number.**
 * `LineOf` receives a **JavaScript string index** -- the number `Regex.Index`
 * and `indexOf` give -- while `OffsetAt` receives a column in **characters**,
 * the unit `Column` and `Select` count in.  `bta_line_of_utf16` is the walk
 * that makes the first exact; see it for the emoji that separates them.
 *
 * **Not `Text.Lines`.**  That lays the string out and answers Pango's lines,
 * which wrap at a width and break U+2028; these answer the lines the editor
 * draws, which is the one a `GotoLine` will land on.
 */
static JSValue js_text_offset_at(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv)
{
    if (argc < 2)
        return JS_ThrowTypeError(ctx, "Text.OffsetAt(text, line, [column]) "
                                      "needs the text and a line");

    const char *s = JS_ToCString(ctx, argv[0]);
    if (!s)
        return JS_EXCEPTION;

    int32_t line = 1, column = 1;
    if (JS_ToInt32(ctx, &line, argv[1]) ||
        (argc > 2 && !JS_IsUndefined(argv[2]) &&
         JS_ToInt32(ctx, &column, argv[2]))) {
        JS_FreeCString(ctx, s);
        return JS_EXCEPTION;
    }

    int   at = bta_chars_at_position(s, line, column);
    JS_FreeCString(ctx, s);
    return JS_NewInt32(ctx, at);
}

static JSValue js_text_get_font(JSContext *ctx, JSValueConst this_val)
{
    char   *name = metrics_default_font();
    JSValue out  = JS_NewString(ctx, name ? name : "");

    g_free(name);
    return out;
}

/* ------------------------------------------------------------- one glyph */

/*
 * `Glyph` -- one glyph's outline as the commands `Painter` draws, for a caller
 * that sets its own type: a math font's radical variant, a music font's
 * notehead.  `Text` measures a *run* of text; this is the single glyph a run
 * is made of, which Pango addresses by character and not by name.
 *
 * `name` is an OpenType glyph name (`parenleft`, `uni221A.s2`), or one
 * character -- how a font read by codepoint is asked, as SMuFL's music
 * glyphs are (they live in the private use area).  The font is the one
 * `Text` measures with: the description given over the desktop's own, at
 * Pango's resolution, so a glyph and the text beside it come out the same
 * size.  HarfBuzz draws the outline, from the same `PangoFont` the layout
 * would use; the plugin this replaces resolved a family through Fontconfig
 * and could disagree with the text around it.
 *
 * The answer is in pixels with the baseline at the origin and `y` pointing
 * down, the direction `Painter` draws: `Commands` is a flat array -- 1 x y
 * (move), 2 x y (line), 3 x1 y1 x2 y2 x y (cubic), 4 (close) -- and the
 * four metrics are the **ink's**, which is what places a notehead or a
 * radical part, not the advance box's.
 */

typedef struct {
    GArray *values;      /* the flat Commands array, as doubles */
    double  per_unit;    /* pixels per HarfBuzz unit (Pango's is 1/1024) */
} GlyphPath;

static void glyph_number(GlyphPath *g, double value)
{
    g_array_append_val(g->values, value);
}

static void glyph_at(GlyphPath *g, double x, double y)
{
    glyph_number(g, x * g->per_unit);
    glyph_number(g, -y * g->per_unit);
}

static void glyph_move(hb_draw_funcs_t *funcs, void *data, hb_draw_state_t *st,
                       float x, float y, void *user)
{
    (void)funcs; (void)st; (void)user;
    glyph_number(data, 1);
    glyph_at(data, x, y);
}

static void glyph_line(hb_draw_funcs_t *funcs, void *data, hb_draw_state_t *st,
                       float x, float y, void *user)
{
    (void)funcs; (void)st; (void)user;
    glyph_number(data, 2);
    glyph_at(data, x, y);
}

static void glyph_cubic(hb_draw_funcs_t *funcs, void *data, hb_draw_state_t *st,
                        float c1x, float c1y, float c2x, float c2y,
                        float x, float y, void *user)
{
    (void)funcs; (void)st; (void)user;
    glyph_number(data, 3);
    glyph_at(data, c1x, c1y);
    glyph_at(data, c2x, c2y);
    glyph_at(data, x, y);
}

static void glyph_close(hb_draw_funcs_t *funcs, void *data, hb_draw_state_t *st,
                        void *user)
{
    (void)funcs; (void)st; (void)user;
    glyph_number(data, 4);
}

/* One table for every call: HarfBuzz asks for no per-call state here.  No
 * quadratic handler is set on purpose -- HarfBuzz turns a TrueType glyph's
 * quadratics into cubics when the caller only knows cubics, which is what
 * `Painter` has. */
static hb_draw_funcs_t *glyph_draw_funcs(void)
{
    static hb_draw_funcs_t *funcs;

    if (!funcs) {
        funcs = hb_draw_funcs_create();
        hb_draw_funcs_set_move_to_func(funcs, glyph_move, NULL, NULL);
        hb_draw_funcs_set_line_to_func(funcs, glyph_line, NULL, NULL);
        hb_draw_funcs_set_cubic_to_func(funcs, glyph_cubic, NULL, NULL);
        hb_draw_funcs_set_close_path_func(funcs, glyph_close, NULL, NULL);
    }
    return funcs;
}

static JSValue js_text_glyph(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv)
{
    (void)this_val;
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "Glyph(name, [font]) needs a glyph name");

    const char *name = JS_ToCString(ctx, argv[0]);
    if (!name)
        return JS_EXCEPTION;

    /* The font is said over the default one, exactly as `Text.Measure` reads
     * its own: `"Bold 11"` is the desktop's family in bold, and nothing is
     * the desktop's font, so a glyph and its text are one size. */
    char *fallback = metrics_default_font();
    PangoFontDescription *base = fallback && *fallback
        ? pango_font_description_from_string(fallback) : NULL;
    PangoFontDescription *fd = NULL;

    if (argc > 1 && !JS_IsUndefined(argv[1]) && !JS_IsNull(argv[1])) {
        const char *given = JS_ToCString(ctx, argv[1]);
        if (!given) {
            JS_FreeCString(ctx, name);
            if (base)
                pango_font_description_free(base);
            g_free(fallback);
            return JS_EXCEPTION;
        }
        if (*given)
            fd = font_over(base, given);
        JS_FreeCString(ctx, given);
    }
    if (!fd)
        fd = base ? pango_font_description_copy(base)
                  : pango_font_description_new();
    if (base)
        pango_font_description_free(base);
    g_free(fallback);

    PangoLayout  *layout = metrics_layout();
    PangoContext *pc     = pango_layout_get_context(layout);
    PangoFont    *font   = pango_context_load_font(pc, fd);
    pango_font_description_free(fd);

    if (!font) {
        JS_FreeCString(ctx, name);
        return JS_ThrowTypeError(ctx, "Glyph: no font to read a glyph from");
    }
    hb_font_t *hb = pango_font_get_hb_font(font);
    if (!hb) {
        g_object_unref(font);
        JS_FreeCString(ctx, name);
        return JS_ThrowTypeError(ctx, "Glyph: the font has no HarfBuzz face");
    }

    /* A name first, then one character: `parenleft` is how a math font's
     * post table spells it, while a music font is addressed by codepoint and
     * leaves its glyphs unnamed.  Glyph 0 is `.notdef`, which is the font
     * saying the same as "no". */
    hb_codepoint_t glyph = 0;
    bool found = hb_font_get_glyph_from_name(hb, name, -1, &glyph) && glyph;

    if (!found && g_utf8_validate(name, -1, NULL) &&
        g_utf8_strlen(name, -1) == 1) {
        gunichar ch = g_utf8_get_char(name);
        found = hb_font_get_nominal_glyph(hb, ch, &glyph) && glyph;
    }

    if (!found) {
        JS_ThrowTypeError(ctx, "Glyph: the font has no glyph \"%s\"", name);
        g_object_unref(font);
        JS_FreeCString(ctx, name);
        return JS_EXCEPTION;
    }
    JS_FreeCString(ctx, name);

    GlyphPath path;
    path.values   = g_array_new(FALSE, FALSE, sizeof(double));
    path.per_unit = 1.0 / PANGO_SCALE;
    hb_font_draw_glyph(hb, glyph, glyph_draw_funcs(), &path);

    hb_glyph_extents_t ext;
    bool               inked = hb_font_get_glyph_extents(hb, glyph, &ext);

    JSValue out = JS_NewObject(ctx);
    JSValue commands = JS_NewArray(ctx);

    for (guint i = 0; i < path.values->len; i++)
        JS_SetPropertyUint32(ctx, commands, i,
            JS_NewFloat64(ctx, g_array_index(path.values, double, i)));
    g_array_free(path.values, TRUE);

    const double per = 1.0 / PANGO_SCALE;

    JS_SetPropertyStr(ctx, out, "Commands", commands);
    JS_SetPropertyStr(ctx, out, "Advance",
        JS_NewFloat64(ctx, hb_font_get_glyph_h_advance(hb, glyph) * per));
    JS_SetPropertyStr(ctx, out, "XMin",
        JS_NewFloat64(ctx, inked ? ext.x_bearing * per : 0));
    JS_SetPropertyStr(ctx, out, "XMax",
        JS_NewFloat64(ctx, inked ? (ext.x_bearing + ext.width) * per : 0));
    JS_SetPropertyStr(ctx, out, "YMin",
        JS_NewFloat64(ctx, inked ? -ext.y_bearing * per : 0));
    JS_SetPropertyStr(ctx, out, "YMax",
        JS_NewFloat64(ctx, inked ? -(ext.y_bearing + ext.height) * per : 0));

    g_object_unref(font);
    return out;
}

static const JSCFunctionListEntry text_props[] = {
    /* Width(text, [font], [options]) -> number
     *   how wide it lays out, in pixels
     *   @options Width, Markup, Align
     */
    JS_CFUNC_MAGIC_DEF("Width",  3, js_text_measure, TEXT_WIDTH),
    /* Height(text, [font], [options]) -> number
     *   how tall — one line's height, or the whole block's when it wraps
     *   @options Width, Markup, Align
     */
    JS_CFUNC_MAGIC_DEF("Height", 3, js_text_measure, TEXT_HEIGHT),
    /* Measure(text, [font], [options]) -> { Width, Height, Lines }
     *   `{ Width, Height, Lines }` in **one** measurement, which is one
     *   layout instead of three
     *   @options Width, Markup, Align
     */
    JS_CFUNC_MAGIC_DEF("Measure", 3, js_text_measure, TEXT_MEASURE),
    /* Lines(text, [font], [options]) -> string[]
     *   the lines it breaks into, as an array — for a caller that will draw
     *   them one by one. **Refused with `Markup`** — see below
     *   @options Width, Markup, Align
     */
    JS_CFUNC_MAGIC_DEF("Lines",  3, js_text_measure, TEXT_LINES),
    /* Glyph(name, [font]) -> { Commands, Advance, XMin, YMin, XMax, YMax }
     *   one glyph's outline, for a caller that sets its own type: a math
     *   font's radical variant, a music font's notehead. `name` is an
     *   OpenType glyph name (`parenleft`, `uni221A.s2`) or one character, how
     *   a font read by codepoint is asked. `Commands` is a flat array — 1 x y
     *   move, 2 x y line, 3 x1 y1 x2 y2 x y cubic, 4 close — in pixels with
     *   the baseline at the origin and `y` down, as `Painter` draws; the
     *   metrics are the **ink's**. `font` is read as `Measure` reads it
     */
    JS_CFUNC_DEF("Glyph", 2, js_text_glyph),
    /* EscapeMarkup(text) -> string
     *   the text as markup that says exactly it: `&`, `<` and `>` escaped
     */
    JS_CFUNC_DEF("EscapeMarkup", 1, js_text_escape),
    /* IndexAt(text, x, y, [font], [options]) -> number
     *   which character is at that point, as an index into the text **as it
     *   was laid out** — a markup run's tags already consumed. Above the text
     *   is `0` and below it is the end
     *   @options Width, Markup, Align
     */
    JS_CFUNC_DEF("IndexAt", 5, js_text_index_at),
    /* Bounds(text, from, to, [font], [options]) -> { X, Y, Width, Height }[]
     *   the rectangles covering those characters: `{ X, Y, Width, Height }`,
     *   one per line the range crosses and more than one on a line that
     *   changes direction
     *   @options Width, Markup, Align
     */
    JS_CFUNC_DEF("Bounds",  5, js_text_bounds),
    /* Caret(text, index, [font], [options]) -> { X, Y, Height }
     *   where a caret before the character at `index` is drawn: `{ X, Y,
     *   Height }`, in the same pixels as `Bounds` but not rounded. It answers
     *   where `Bounds` cannot — on an empty line and at the end of the text —
     *   and an index at a line's wrap is the start of the next line. `index`
     *   is into the text as laid out, as for `IndexAt`
     *   @options Width, Markup, Align
     */
    JS_CFUNC_DEF("Caret",   4, js_text_caret),
    /* LineOf(text, index) -> number
     *   the line an index falls on, 1-based and clamped — `index` is the
     *   number a **search** gave, so it is counted in UTF-16 units
     */
    JS_CFUNC_DEF("LineOf",  2, bta_text_line_of),
    /* OffsetAt(text, line, [column]) -> number
     *   the **character** offset of that line and column, clamped the way an
     *   editor's `Select` clamps
     */
    JS_CFUNC_DEF("OffsetAt", 3, js_text_offset_at),
    /* Font
     *   the desktop's UI font, which is what a control draws with unless CSS
     *   says otherwise. Where there is no desktop to ask — a `main` project —
     *   GTK's own default, `"Sans 10"`, which is what `Drawing` draws in
     */
    JS_CGETSET_DEF("Font", js_text_get_font, NULL),
};

void bta_metrics_init(JSContext *ctx, JSValue global)
{
    /* **Add to the `Text` that is there**, not replace it: the core installs
     * `LineOf` before this module loads, and a second object would take it
     * away. In the graphical host there is no `Text` yet, so one is made. */
    JSValue text = JS_GetPropertyStr(ctx, global, "Text");

    if (!JS_IsObject(text)) {
        JS_FreeValue(ctx, text);
        text = JS_NewObject(ctx);
    } else {
        /* The core installs `LineOf` before the module loads; the module's
         * table declares it too, and redefining a property that is there
         * aborts the engine. Drop the one and install the table whole. */
        JSAtom line = JS_NewAtom(ctx, "LineOf");
        JS_DeleteProperty(ctx, text, line, 0);
        JS_FreeAtom(ctx, line);
    }

    /* The extractor ties `text_props` to `Text` through these two lines; the
     * first hands the reference over, the second takes it back. */
    JS_SetPropertyStr(ctx, global, "Text", text);
    text = JS_GetPropertyStr(ctx, global, "Text");
    JS_SetPropertyFunctionList(ctx, text, text_props, G_N_ELEMENTS(text_props));
    JS_FreeValue(ctx, text);
}

/* ------------------------------------------------------------------ paths */

enum { PATH_MOVE, PATH_LINE, PATH_CLOSE, PATH_FILL, PATH_STROKE, PATH_CLIP };

static JSValue painter_path(JSContext *ctx, JSValueConst this_val,
                            int argc, JSValueConst *argv, int magic)
{
    BtaPainter *p = painter_of(ctx, this_val);
    if (!p)
        return JS_EXCEPTION;

    bool   bad = false;
    double x = 0, y = 0;
    char   nb[NUMLEN], nb2[NUMLEN];

    if (magic == PATH_MOVE || magic == PATH_LINE) {
        const char *where = magic == PATH_MOVE ? "MoveTo" : "LineTo";

        if (argc < 2)
            return JS_ThrowTypeError(ctx, "%s(x, y) expects (x, y)", where);
        x = arg_num(ctx, argv[0], where, &bad);
        y = arg_num(ctx, argv[1], where, &bad);
        if (bad)
            return JS_EXCEPTION;
    }

    switch (magic) {
    case PATH_MOVE:
        cairo_move_to(p->cr, x, y);
        note(p, "MoveTo (%s,%s)", num(nb, x), num(nb2, y));
        break;
    case PATH_LINE:
        cairo_line_to(p->cr, x, y);
        note(p, "LineTo (%s,%s)", num(nb, x), num(nb2, y));
        break;
    case PATH_CLOSE:  cairo_close_path(p->cr);    note(p, "ClosePath");            break;
    case PATH_FILL:   cairo_fill(p->cr);          note(p, "Fill");                 break;
    case PATH_STROKE: cairo_stroke(p->cr);        note(p, "Stroke");               break;
    default:          cairo_clip(p->cr);          note(p, "Clip");                 break;
    }
    return JS_UNDEFINED;
}

static JSValue painter_curve(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv)
{
    BtaPainter *p = painter_of(ctx, this_val);
    if (!p)
        return JS_EXCEPTION;
    if (argc < 6)
        return JS_ThrowTypeError(ctx, "CurveTo expects (x1, y1, x2, y2, x, y)");

    bool   bad = false;
    double v[6];
    for (int i = 0; i < 6; i++)
        v[i] = arg_num(ctx, argv[i], "CurveTo", &bad);
    if (bad)
        return JS_EXCEPTION;

    char b[6][NUMLEN];
    cairo_curve_to(p->cr, v[0], v[1], v[2], v[3], v[4], v[5]);
    note(p, "CurveTo (%s,%s) (%s,%s) (%s,%s)",
         num(b[0], v[0]), num(b[1], v[1]), num(b[2], v[2]),
         num(b[3], v[3]), num(b[4], v[4]), num(b[5], v[5]));
    return JS_UNDEFINED;
}

enum { RECT_PATH, RECT_CLIP };

static JSValue painter_rectangle(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv, int magic)
{
    BtaPainter *p = painter_of(ctx, this_val);
    if (!p)
        return JS_EXCEPTION;
    if (argc < 4)
        return JS_ThrowTypeError(ctx, "expects (x, y, width, height)");

    const char *where = magic == RECT_CLIP ? "ClipRectangle" : "Rectangle";
    bool   bad = false;
    double x = arg_num(ctx, argv[0], where, &bad), y = arg_num(ctx, argv[1], where, &bad);
    double w = arg_num(ctx, argv[2], where, &bad), h = arg_num(ctx, argv[3], where, &bad);
    if (bad)
        return JS_EXCEPTION;

    char b[4][NUMLEN];
    cairo_rectangle(p->cr, x, y, w, h);
    if (magic == RECT_CLIP) {
        cairo_clip(p->cr);
        note(p, "ClipRectangle (%s,%s) %sx%s",
             num(b[0], x), num(b[1], y), num(b[2], w), num(b[3], h));
    } else {
        note(p, "Rectangle (%s,%s) %sx%s",
             num(b[0], x), num(b[1], y), num(b[2], w), num(b[3], h));
    }
    return JS_UNDEFINED;
}

/*
 * `Arc(x, y, radius, from, to)` -- **in degrees**, clockwise, zero at three
 * o'clock.
 *
 * Cairo takes radians and this does not, which is a deliberate translation at
 * the edge: this is a language where a person writes a form, and a pie chart's
 * slice or a gauge's sweep is written in degrees by everybody who is not a
 * graphics library.  `Rotate` says degrees for the same reason, and the two
 * would be a trap if they disagreed.
 */
/*
 * `ArcNegative` is the same arc the other way round, and it exists because a
 * ring cannot be drawn without it.
 *
 * A doughnut's segment is: the inner start, out to the outer radius, the outer
 * arc **forwards**, in to the inner radius, and the inner arc **backwards** to
 * where it began -- one path, closed once, filled once.  With only a forward arc
 * the way back has to be a `MoveTo`, and a `MoveTo` starts a new subpath: the
 * fill then runs the winding rule over two of them and produces wedges through
 * the middle of the chart.  That is not a hypothesis -- it is what the first
 * doughnut in `examples/charts` looked like, and it is why this call is here.
 *
 * Approximating the way back with two dozen `LineTo`s does work and is what a
 * chart would have had to do: twenty-four calls and a visible polygon at any size
 * worth looking at, for something cairo has always been able to do in one.
 */
static JSValue painter_arc(JSContext *ctx, JSValueConst this_val,
                           int argc, JSValueConst *argv, int magic)
{
    BtaPainter *p = painter_of(ctx, this_val);
    if (!p)
        return JS_EXCEPTION;
    if (argc < 5)
        return JS_ThrowTypeError(ctx, "expects (x, y, radius, from, to) "
                                      "-- the angles in degrees");

    const char *where = magic ? "ArcNegative" : "Arc";
    bool   bad = false;
    double x = arg_num(ctx, argv[0], where, &bad), y  = arg_num(ctx, argv[1], where, &bad);
    double r = arg_num(ctx, argv[2], where, &bad), a1 = arg_num(ctx, argv[3], where, &bad);
    double a2 = arg_num(ctx, argv[4], where, &bad);
    if (bad)
        return JS_EXCEPTION;
    if (!(r >= 0)) {
        char nb[NUMLEN];

        return JS_ThrowRangeError(ctx, "%s: %s is not a radius", where,
                                  g_ascii_formatd(nb, NUMLEN, "%g", r));
    }

    char b[5][NUMLEN];
    if (magic)
        cairo_arc_negative(p->cr, x, y, r, a1 * G_PI / 180.0, a2 * G_PI / 180.0);
    else
        cairo_arc(p->cr, x, y, r, a1 * G_PI / 180.0, a2 * G_PI / 180.0);

    note(p, "%s (%s,%s) r%s %s..%s", magic ? "ArcNegative" : "Arc",
         num(b[0], x), num(b[1], y), num(b[2], r), num(b[3], a1), num(b[4], a2));
    return JS_UNDEFINED;
}

/*
 * `Polyline(points)` and `Polygon(points)`: a flat array, `[x, y, x, y, ...]`.
 *
 * **This is what a batched call is worth, measured.** Filling a JS array costs
 * ~405 ns an element and a two-argument call into C ~465 ns, so one call for two
 * thousand points buys about 2x -- not the hundredfold one expects, because
 * QuickJS is an interpreter and the interpreter is the floor. It is still the
 * right shape for the one thing charts do most, and the honest budget either way
 * is tens of thousands of primitives a frame.
 */
enum { POLY_OPEN, POLY_CLOSED };

static JSValue painter_polyline(JSContext *ctx, JSValueConst this_val,
                                int argc, JSValueConst *argv, int magic)
{
    BtaPainter *p = painter_of(ctx, this_val);
    if (!p)
        return JS_EXCEPTION;
    if (argc < 1 || !JS_IsArray(argv[0]))
        return JS_ThrowTypeError(ctx, "expects a flat array of coordinates "
                                      "[x, y, x, y, ...]");

    JSValue  lenv = JS_GetPropertyStr(ctx, argv[0], "length");
    uint32_t n    = 0;
    JS_ToUint32(ctx, &n, lenv);
    JS_FreeValue(ctx, lenv);

    if (n % 2)
        return JS_ThrowRangeError(ctx, "a flat array of coordinates has an even "
                                       "length; this one has %u", n);
    if (!n)
        return JS_UNDEFINED;        /* a series with no points draws nothing */

    double first[2] = { 0, 0 }, last[2] = { 0, 0 };
    const char *where = magic == POLY_OPEN ? "Polyline" : "Polygon";

    for (uint32_t i = 0; i < n; i += 2) {
        JSValue xv = JS_GetPropertyUint32(ctx, argv[0], i);
        JSValue yv = JS_GetPropertyUint32(ctx, argv[0], i + 1);
        bool    bad = false;
        double  x = arg_num(ctx, xv, where, &bad), y = arg_num(ctx, yv, where, &bad);

        JS_FreeValue(ctx, xv);
        JS_FreeValue(ctx, yv);
        if (bad)
            return JS_EXCEPTION;

        if (i == 0) { cairo_move_to(p->cr, x, y); first[0] = x; first[1] = y; }
        else          cairo_line_to(p->cr, x, y);
        last[0] = x; last[1] = y;
    }
    if (magic == POLY_CLOSED)
        cairo_close_path(p->cr);

    char b[4][NUMLEN];

    note(p, "%s %u points (%s,%s)..(%s,%s)",
         magic == POLY_CLOSED ? "Polygon" : "Polyline", n / 2,
         num(b[0], first[0]), num(b[1], first[1]),
         num(b[2], last[0]),  num(b[3], last[1]));
    return JS_UNDEFINED;
}

/* --------------------------------------------------------------- the state
 *
 * `Push()` and `Pop()`, which are `cairo_save`/`cairo_restore` under names that
 * do not collide: `Save` in this language writes a file -- `File.Save`, and
 * `DrawingArea.Save` two screens down -- and a `Save` that pushes a clip onto a
 * stack would be the third meaning of the word in one API.
 *
 * **A cairo context that met an error draws nothing more and says nothing**, so
 * what would put it in one is refused before it gets there: a `Pop` with nothing
 * pushed here, a dash of zeros and an endless width above, and a scale to nothing
 * below.
 */
enum { STATE_PUSH, STATE_POP };

static JSValue painter_state(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv, int magic)
{
    BtaPainter *p = painter_of(ctx, this_val);
    if (!p)
        return JS_EXCEPTION;

    if (!p->pushed)
        p->pushed = g_ptr_array_new_with_free_func(pushed_free);

    if (magic == STATE_PUSH) {
        const PangoFontDescription *fd =
            p->layout ? pango_layout_get_font_description(p->layout) : NULL;
        Pushed *s = g_new0(Pushed, 1);

        s->color = g_strdup(p->color);
        s->font  = fd ? pango_font_description_copy(fd) : NULL;
        cairo_save(p->cr);
        g_ptr_array_add(p->pushed, s);
        note(p, "Push");
        return JS_UNDEFINED;
    }
    if (!p->pushed->len)
        return JS_ThrowPlainError(ctx, "Pop: there is no Push to go back to");

    Pushed *s = p->pushed->pdata[p->pushed->len - 1];

    cairo_restore(p->cr);
    g_free(p->color);
    p->color = g_steal_pointer(&s->color);
    /* No layout, no `Font` said and nothing measured: it is made at the start's. */
    if (p->layout)
        pango_layout_set_font_description(p->layout, s->font ? s->font : p->base);
    g_ptr_array_set_size(p->pushed, p->pushed->len - 1);
    note(p, "Pop");
    return JS_UNDEFINED;
}

#ifndef BTA_HEADLESS
static bool    paint_frame_page(BtaWidget *w, cairo_t *cr, int width, int height,
                                int page);
static JSValue area_painter(JSContext *ctx, BtaWidget *w, BtaPainter **out);

/*
 * `Render(area, page, width, height)` -- **another control's page, drawn
 * here**, through that control's own handler: `DrawPage(painter, page, w, h)`
 * for a page of 1 or more, else `Draw` -- the rule `Printer` follows, so what
 * this shows is what a printer would get. Under this painter's transform: a
 * print preview scales a page to the screen with `Scale` and asks for it, and
 * a thumbnail is the same call smaller.
 *
 * The other control gets a painter of its own over this frame's surface, with
 * the colour, the pen and the transform put back afterwards. Refused for the
 * control this painter belongs to, and for one already drawing a frame: one
 * painter per control, and a handler cannot be inside itself twice.
 */
static JSValue painter_render(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv)
{
    BtaPainter *p = painter_of(ctx, this_val);
    if (!p)
        return JS_EXCEPTION;

    BtaWidget *w = argc > 0 ? bta_this(ctx, argv[0]) : NULL;
    if (!w || !bta_paint_draws(w)) {
        if (w == NULL)
            JS_FreeValue(ctx, JS_GetException(ctx));
        return JS_ThrowTypeError(ctx, "Render(area, page, width, height): area is "
                                      "a control that draws -- a DrawingArea, or "
                                      "the Canvas of a Report or a Markdown");
    }

    int32_t page = 0, width = 0, height = 0;
    if (argc < 4 || !bta_to_int(ctx, argv[1], "Render", &page) ||
        !bta_to_int(ctx, argv[2], "Render", &width) ||
        !bta_to_int(ctx, argv[3], "Render", &height)) {
        if (!JS_HasException(ctx))
            JS_ThrowTypeError(ctx, "Render(area, page, width, height) takes a "
                                   "control, a page (0 for the screen's Draw) and "
                                   "a size");
        return JS_EXCEPTION;
    }
    if (page < 0 || width < 1 || height < 1)
        return JS_ThrowRangeError(ctx, "Render: page is 0 or more, and the size "
                                       "at least 1 by 1");

    BtaPainter *theirs = NULL;
    JSValue     held   = area_painter(ctx, w, &theirs);
    bool        self   = theirs == p;
    bool        busy   = theirs && theirs->cr;

    JS_FreeValue(ctx, held);
    if (self)
        return JS_ThrowTypeError(ctx, "Render: a control cannot draw itself into "
                                      "its own frame");
    if (busy)
        return JS_ThrowTypeError(ctx, "Render: that control is drawing a frame "
                                      "of its own already");

    note(p, "Render %s %d %dx%d", w->name ? w->name : "", page, width, height);
    cairo_save(p->cr);
    bool ok = paint_frame_page(w, p->cr, width, height, page);
    cairo_restore(p->cr);
    return ok ? JS_UNDEFINED : JS_EXCEPTION;
}
#endif

enum { XFORM_TRANSLATE, XFORM_SCALE, XFORM_ROTATE };

/*
 * `Scale`, where the size may be none. Zero is what a thing growing from nothing
 * starts at, and cairo cannot hold a transform it cannot undo: the context went into
 * error, and `Pop` did not bring it back. So nothing is drawn, which is what that
 * size looks like, and it is said with a clip, which `Pop` does undo. False for one
 * past what a number holds, with nothing changed.
 */
static bool painter_scale(BtaPainter *p, double a, double b)
{
    cairo_matrix_t m;

    cairo_get_matrix(p->cr, &m);
    cairo_matrix_scale(&m, a, b);

    double area = m.xx * m.yy - m.xy * m.yx;

    if (!isfinite(area))
        return false;
    if (area != 0) {
        cairo_scale(p->cr, a, b);
        return true;
    }

    cairo_path_t *path = cairo_copy_path(p->cr);    /* a clip takes it */

    cairo_new_path(p->cr);
    cairo_rectangle(p->cr, 0, 0, 0, 0);
    cairo_clip(p->cr);
    cairo_append_path(p->cr, path);
    cairo_path_destroy(path);

    /* A path begun in here and painted after the `Pop` has to be as small as it was
     * asked to be, so it is shrunk to a point, by the least cairo can still undo. */
    double sa = fabs(a) < 1e-6 ? 1e-6 : a;
    double sb = fabs(b) < 1e-6 ? 1e-6 : b;

    cairo_get_matrix(p->cr, &m);
    cairo_matrix_scale(&m, sa, sb);
    area = m.xx * m.yy - m.xy * m.yx;
    if (area != 0 && isfinite(area))
        cairo_scale(p->cr, sa, sb);
    return true;
}

static JSValue painter_transform(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv, int magic)
{
    BtaPainter *p = painter_of(ctx, this_val);
    if (!p)
        return JS_EXCEPTION;

    const char *where = magic == XFORM_TRANSLATE ? "Translate"
                      : magic == XFORM_SCALE     ? "Scale" : "Rotate";
    bool   bad = false;
    double a   = argc > 0 ? arg_num(ctx, argv[0], where, &bad) : 0;
    double b   = argc > 1 ? arg_num(ctx, argv[1], where, &bad) : a;
    char   nb[NUMLEN], nb2[NUMLEN];

    if (bad)
        return JS_EXCEPTION;

    switch (magic) {
    case XFORM_TRANSLATE:
        cairo_translate(p->cr, a, b);
        note(p, "Translate (%s,%s)", num(nb, a), num(nb2, b));
        break;
    case XFORM_SCALE:
        if (!painter_scale(p, a, b))
            return JS_ThrowRangeError(ctx, "Scale: %g by %g is past what can be "
                                           "drawn", a, b);
        note(p, "Scale (%s,%s)", num(nb, a), num(nb2, b));
        break;
    default:
        /* Degrees, like Arc. */
        cairo_rotate(p->cr, a * G_PI / 180.0);
        note(p, "Rotate %s", num(nb, a));
        break;
    }
    return JS_UNDEFINED;
}

static const JSCFunctionListEntry painter_props[] = {
    /* Color
     *   a colour name (`"red"`), `#rgb` or `#rrggbb` with an optional alpha,
     *   `rgb()`/`rgba()` or `hsl()`/`hsla()` (`"rgba(53,132,228,0.2)"`) --
     *   read the same way in every host and on every GTK. Reads back the
     *   string it was given; before anything is set, the theme's ink
     */
    JS_CGETSET_DEF("Color",      painter_get_color,      painter_set_color),
    /* LineDash
     *   an array of lengths, `[]` for solid. Lengths that are all 0 are refused
     */
    JS_CGETSET_DEF("LineDash",   painter_get_dash,       painter_set_dash),
    /* LineCap
     *   `Butt` `Round` `Square`
     */
    JS_CGETSET_DEF("LineCap",    painter_get_cap,        painter_set_cap),
    /* LineJoin
     *   `Miter` `Round` `Bevel`
     */
    JS_CGETSET_DEF("LineJoin",   painter_get_join,       painter_set_join),
    /* Font
     *   a Pango description (`"Cantarell Bold 10"`), or a partial one said
     *   over the widget's: `"Bold 11"` is the widget's family in bold at 11.
     *   Every frame starts at the widget's, so a drawing follows the desktop's
     *   font and text scale
     */
    JS_CGETSET_DEF("Font",       painter_get_font,       painter_set_font),
    /* Foreground
     *   the colour this widget's text is drawn in, resolved — the theme's, or
     *   the control's own `Foreground` if a form set one. The one fact a
     *   drawing cannot work out for itself. A *change* to it reaches the
     *   painter a turn later
     */
    JS_CGETSET_DEF("Foreground", painter_get_foreground, NULL),
    /* Dark
     *   whether the ground is dark, derived from the ink's luminance. What a
     *   palette is chosen by
     */
    JS_CGETSET_DEF("Dark",       painter_get_dark,       NULL),
    /* LineWidth
     *   in pixels. Default `1`
     */
    JS_CGETSET_MAGIC_DEF("LineWidth", painter_get_pen, painter_set_pen, PEN_WIDTH),
    /* Antialias
     *   smooth edges. Default `true`. **The one performance knob**: a line
     *   that crosses its own height on every segment costs 109 ms antialiased
     *   and 7.8 ms without, measured — the cost is in pixels covered, not in
     *   points
     */
    JS_CGETSET_MAGIC_DEF("Antialias", painter_get_pen, painter_set_pen, PEN_ANTIALIAS),
    /* MoveTo(x, y)
     *   start somewhere
     */
    JS_CFUNC_MAGIC_DEF("MoveTo",    2, painter_path, PATH_MOVE),
    /* LineTo(x, y)
     *   a segment
     */
    JS_CFUNC_MAGIC_DEF("LineTo",    2, painter_path, PATH_LINE),
    /* ClosePath()
     *   back to where the path started
     */
    JS_CFUNC_MAGIC_DEF("ClosePath", 0, painter_path, PATH_CLOSE),
    /* Fill()
     *   fill the path, and clear it
     */
    JS_CFUNC_MAGIC_DEF("Fill",      0, painter_path, PATH_FILL),
    /* Stroke()
     *   stroke the path, and clear it
     */
    JS_CFUNC_MAGIC_DEF("Stroke",    0, painter_path, PATH_STROKE),
    /* Clip()
     *   clip to the current path
     */
    JS_CFUNC_MAGIC_DEF("Clip",      0, painter_path, PATH_CLIP),
    /* CurveTo(x1, y1, x2, y2, x, y)
     *   a cubic Bézier: two control points and the end
     */
    JS_CFUNC_DEF("CurveTo", 6, painter_curve),
    /* Rectangle(x, y, width, height)
     *   into the path
     */
    JS_CFUNC_MAGIC_DEF("Rectangle",     4, painter_rectangle, RECT_PATH),
    /* ClipRectangle(x, y, width, height)
     *   the common case of it
     */
    JS_CFUNC_MAGIC_DEF("ClipRectangle", 4, painter_rectangle, RECT_CLIP),
    /* Arc(x, y, radius, from, to)
     *   **angles in degrees**, clockwise, zero at three o'clock. Appends to
     *   the path, so a pie slice is `MoveTo` the centre, `Arc`, `ClosePath`,
     *   `Fill`
     */
    JS_CFUNC_MAGIC_DEF("Arc",         5, painter_arc, 0),
    /* ArcNegative(x, y, radius, from, to)
     *   the same arc counter-clockwise. **A ring needs it**: a doughnut
     *   segment is the inner start, `Arc` out and round, then `ArcNegative`
     *   back along the inner radius — one path. Going back with a `MoveTo`
     *   makes a second subpath, and filling two subpaths cuts wedges through
     *   the shape
     */
    JS_CFUNC_MAGIC_DEF("ArcNegative", 5, painter_arc, 1),
    /* Polyline(points)
     *   a flat array — `[x, y, x, y, …]` — as one call. Worth about 2× over a
     *   loop of `LineTo`, measured, because filling the array costs what the
     *   calls would
     */
    JS_CFUNC_MAGIC_DEF("Polyline", 1, painter_polyline, POLY_OPEN),
    /* Polygon(points)
     *   the same, closed
     */
    JS_CFUNC_MAGIC_DEF("Polygon",  1, painter_polyline, POLY_CLOSED),
    /* Text(text, x, y, [options])
     *   the text with its top-left corner there, in `Font`. Leaves no path
     *   behind. `options` is `{ Width, Markup, Align }` — see below
     *   @options Width, Markup, Align
     */
    JS_CFUNC_DEF("Text", 4, painter_text),
    /* Image(source, x, y, [width], [height])
     *   a picture, put down with its top-left corner there. **One of
     *   `width`/`height` is enough** — the other follows the image's own
     *   proportions. With neither it is drawn at its natural size, one image
     *   pixel to one. A **string** is a file, absolute or relative to the
     *   working directory; **`Bytes`** are the image itself, which is what
     *   `Http` answers with; a **`Bitmap`** is a picture already decoded and
     *   transformed, and its pixels are what get drawn. Missing, or not an
     *   image, **throws** and ends the frame. A path is decoded once and
     *   cached, so a drawing may paint the same logo every frame; **bytes and
     *   a Bitmap are downloaded into cairo on every call** — the cache is
     *   keyed on the path, and neither has a key that stays true. A `Bitmap`
     *   is the one to reach for when the picture is scaled, cropped or turned
     *   first: the work happens once, in the value. Measured: 2.7 ms a call
     *   for a 640×480 PNG against 0.045 ms for the same file cached. A handler
     *   painting the same bytes every frame wants a `Picture` with `LoadBytes`
     *   instead
     */
    JS_CFUNC_DEF("Image", 5, painter_image),
    /* TextWidth(text, [options]) -> number
     *   how wide it would be, which is how a label is right-aligned
     *   @options Width, Markup, Align
     */
    JS_CFUNC_MAGIC_DEF("TextWidth",  2, painter_measure_js, MEASURE_WIDTH),
    /* TextHeight(text, [options]) -> number
     *   how tall it would be. A chart asking for a line's height passes
     *   `"0"`; the same options, so a wrapped or styled run measures as what
     *   it will be
     *   @options Width, Markup, Align
     */
    JS_CFUNC_MAGIC_DEF("TextHeight", 2, painter_measure_js, MEASURE_HEIGHT),
    /* Push()
     *   remember the colour, the font, the pen, the transform and the clip
     */
    JS_CFUNC_MAGIC_DEF("Push", 0, painter_state, STATE_PUSH),
    /* Pop()
     *   back to the last `Push`: `Color` and `Font` read what they were then.
     *   Throws with none to go back to
     */
    JS_CFUNC_MAGIC_DEF("Pop",  0, painter_state, STATE_POP),
    /* Translate(x, y)
     *   move the origin
     */
    JS_CFUNC_MAGIC_DEF("Translate", 2, painter_transform, XFORM_TRANSLATE),
    /* Scale(x, [y])
     *   one argument scales both. By 0, nothing is drawn until the `Pop` that
     *   undoes it
     */
    JS_CFUNC_MAGIC_DEF("Scale",     2, painter_transform, XFORM_SCALE),
    /* Rotate(degrees)
     *   degrees, like `Arc`
     */
    JS_CFUNC_MAGIC_DEF("Rotate",    1, painter_transform, XFORM_ROTATE),
#ifndef BTA_HEADLESS
    /* Render(area, page, width, height)
     *   another control's page drawn here, at `width` by `height`, through
     *   its own `DrawPage` -- or `Draw` for page 0, or for a control that
     *   declares none -- as `Printer` would draw it. Under this painter's
     *   transform, so `Scale` first makes a preview or a thumbnail
     */
    JS_CFUNC_DEF("Render", 4, painter_render),
#endif
};

/* A painter comes from a `Draw`, and there is nothing a constructor could make:
 * the object is a cairo context with names, and only the surface has one. The
 * class is global anyway, so `p instanceof Painter` answers. */
static JSValue painter_construct(JSContext *ctx, JSValueConst new_target,
                                 int argc, JSValueConst *argv)
{
    return JS_ThrowTypeError(ctx, "a Painter cannot be constructed: it is what a "
                                  "DrawingArea's Draw event hands you");
}

void bta_painter_init(JSContext *ctx, JSValue global)
{
    JSRuntime *rt = JS_GetRuntime(ctx);

    JS_NewClassID(rt, &bta_painter_class_id);
    JS_NewClass(rt, bta_painter_class_id, &painter_class);

    JSValue proto = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, proto, painter_props,
                               G_N_ELEMENTS(painter_props));
    JS_SetClassProto(ctx, bta_painter_class_id, proto);

    JSValue ctor = JS_NewCFunction2(ctx, painter_construct, "Painter", 0,
                                    JS_CFUNC_constructor, 0);
    JS_SetConstructor(ctx, ctor, proto);
    JS_SetPropertyStr(ctx, global, "Painter", ctor);
}

typedef bool (*BtaFrameFn)(void *data, cairo_t *cr, int width, int height, int page);

/* A picture of that size, drawn -- or NULL with an exception pending. The sizes
 * are the caller's, checked here, so a widget and `Drawing` refuse alike. */
static cairo_surface_t *image_frame(JSContext *ctx, const char *who,
                                    int32_t width, int32_t height,
                                    BtaFrameFn frame, void *data)
{
    if (width <= 0 || height <= 0) {
        JS_ThrowRangeError(ctx, "%s: %dx%d is not a size -- a surface that has "
                                "not been drawn yet has none, so pass one",
                           who, width, height);
        return NULL;
    }
    /* Refused rather than attempted: cairo's own ceiling is 32767 a side, and a
     * transposed digit would otherwise ask the allocator for gigabytes before
     * failing. 16384 square is a 1 GB surface, which is already past anything a
     * chart in a report is. */
    if (width > 16384 || height > 16384) {
        JS_ThrowRangeError(ctx, "%s: %dx%d is too big to draw (16384 a side)",
                           who, width, height);
        return NULL;
    }

    cairo_surface_t *surface =
        cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height);
    cairo_t *cr = cairo_create(surface);

    int64_t prof  = bta_profile_begin();
    bool    drawn = frame(data, cr, width, height, 0);
    if (prof)
        bta_profile_end(prof, "Bintana", who, "");

    cairo_destroy(cr);
    cairo_surface_flush(surface);

    if (!drawn) {
        cairo_surface_destroy(surface);
        return NULL;        /* the drawing's exception is the one to report */
    }
    return surface;
}

/* The surface as a PNG file, or a throw naming it. */
static bool png_write(JSContext *ctx, const char *who, cairo_surface_t *surface,
                      const char *path)
{
    cairo_status_t status = cairo_surface_write_to_png(surface, path);

    if (status != CAIRO_STATUS_SUCCESS) {
        bta_throw_text(ctx, "%s: cannot write '%s': %s",
                       who, path, cairo_status_to_string(status));
        return false;
    }
    return true;
}

/* Where `ToPng` puts the bytes cairo hands it, one chunk at a time. */
static cairo_status_t png_chunk(void *closure, const unsigned char *data,
                                unsigned int length)
{
    g_byte_array_append(closure, data, length);
    return CAIRO_STATUS_SUCCESS;
}

/* The surface as PNG `Bytes`, or a throw. */
static JSValue png_bytes(JSContext *ctx, const char *who, cairo_surface_t *surface)
{
    GByteArray    *out    = g_byte_array_new();
    cairo_status_t status = cairo_surface_write_to_png_stream(surface, png_chunk, out);

    if (status != CAIRO_STATUS_SUCCESS) {
        g_byte_array_unref(out);
        return JS_ThrowPlainError(ctx, "%s: %s", who,
                                  cairo_status_to_string(status));
    }

    JSValue bytes = bta_bytes_new(ctx, out->data, out->len);
    g_byte_array_unref(out);
    return bytes;
}

/* The surface as a `Bitmap`, or a throw.  This is the same frame as
 * `ToPng` without the PNG: cairo writes ARGB32 premultiplied, the pixbuf
 * wants RGBA straight, so the copy also unpremultiplies.  No display is
 * involved; a `main` project gets a `Bitmap` like a window does. */
static JSValue surface_to_bitmap(JSContext *ctx, const char *who,
                                 cairo_surface_t *surface)
{
    if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS)
        return JS_ThrowPlainError(ctx, "%s: %s", who,
                                  cairo_status_to_string(cairo_surface_status(surface)));
    cairo_surface_flush(surface);

    const int width  = cairo_image_surface_get_width(surface);
    const int height = cairo_image_surface_get_height(surface);
    const unsigned char *src = cairo_image_surface_get_data(surface);
    const int stride = cairo_image_surface_get_stride(surface);
    if (!src || width <= 0 || height <= 0)
        return JS_ThrowPlainError(ctx, "%s: the surface has no pixels", who);

    GdkPixbuf *pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, width, height);
    if (!pixbuf)
        return JS_ThrowPlainError(ctx, "%s: could not make a %dx%d bitmap",
                                  who, width, height);
    guchar *dst = gdk_pixbuf_get_pixels(pixbuf);
    const int dstride = gdk_pixbuf_get_rowstride(pixbuf);

    for (int y = 0; y < height; y++) {
        const unsigned char *srow = src + y * stride;
        guchar *drow = dst + y * dstride;
        for (int x = 0; x < width; x++, drow += 4) {
            unsigned char b, g, r, a;
#if G_BYTE_ORDER == G_LITTLE_ENDIAN
            b = srow[x * 4]; g = srow[x * 4 + 1];
            r = srow[x * 4 + 2]; a = srow[x * 4 + 3];
#else
            a = srow[x * 4]; r = srow[x * 4 + 1];
            g = srow[x * 4 + 2]; b = srow[x * 4 + 3];
#endif
            if (a == 0) {
                r = g = b = 0;
            } else if (a != 255) {
                /* cairo stores premultiplied colour; a pixbuf does not */
                r = (unsigned char)((r * 255 + a / 2) / a);
                g = (unsigned char)((g * 255 + a / 2) / a);
                b = (unsigned char)((b * 255 + a / 2) / a);
            }
            drow[0] = r; drow[1] = g; drow[2] = b; drow[3] = a;
        }
    }
    return bta_bitmap_new(ctx, pixbuf);
}

/* A string property of an options object: absent is NULL, not an error. */
static bool pdf_option_string(JSContext *ctx, JSValueConst object,
                              const char *key, char **out)
{
    *out = NULL;
    JSValue value = JS_GetPropertyStr(ctx, object, key);
    if (JS_IsException(value))
        return false;
    if (!JS_IsUndefined(value) && !JS_IsNull(value)) {
        const char *text = JS_ToCString(ctx, value);
        if (!text) {
            JS_FreeValue(ctx, value);
            return false;
        }
        *out = g_strdup(text);
        JS_FreeCString(ctx, text);
    }
    JS_FreeValue(ctx, value);
    return true;
}

/* A number property, with the value to use when it is absent. */
static bool pdf_option_number(JSContext *ctx, JSValueConst object,
                              const char *key, double fallback, double *out)
{
    *out = fallback;
    JSValue value = JS_GetPropertyStr(ctx, object, key);
    if (JS_IsException(value))
        return false;
    if (!JS_IsUndefined(value) && !JS_IsNull(value) &&
        !bta_to_number(ctx, value, "SavePdf", out)) {
        JS_FreeValue(ctx, value);
        return false;
    }
    JS_FreeValue(ctx, value);
    return true;
}

/* `options.metadata`: the title, author and the other strings a PDF keeps
 * about itself.  Missing keys leave cairo's own defaults alone. */
static bool pdf_apply_metadata(JSContext *ctx, cairo_surface_t *surface,
                               JSValueConst options)
{
    JSValue metadata = JS_GetPropertyStr(ctx, options, "Metadata");
    if (JS_IsException(metadata))
        return false;
    if (!JS_IsUndefined(metadata) && !JS_IsNull(metadata)) {
        static const struct {
            const char        *key;
            cairo_pdf_metadata_t which;
        } fields[] = {
            { "Title",    CAIRO_PDF_METADATA_TITLE },
            { "Author",   CAIRO_PDF_METADATA_AUTHOR },
            { "Subject",  CAIRO_PDF_METADATA_SUBJECT },
            { "Keywords", CAIRO_PDF_METADATA_KEYWORDS },
            { "Creator",  CAIRO_PDF_METADATA_CREATOR },
            { "Created",  CAIRO_PDF_METADATA_CREATE_DATE },
            { "Modified", CAIRO_PDF_METADATA_MOD_DATE }
        };
        for (size_t i = 0; i < G_N_ELEMENTS(fields); i++) {
            char *text = NULL;
            if (!pdf_option_string(ctx, metadata, fields[i].key, &text)) {
                JS_FreeValue(ctx, metadata);
                return false;
            }
            if (text && *text)
                cairo_pdf_surface_set_metadata(surface, fields[i].which, text);
            g_free(text);
        }
    }
    JS_FreeValue(ctx, metadata);
    return true;
}

/* One outline item, then its children under the id it came back with. */
static bool pdf_apply_outline_item(JSContext *ctx, cairo_surface_t *surface,
                                   JSValueConst item, int parent,
                                   int32_t pages)
{
    char *title = NULL;
    if (!pdf_option_string(ctx, item, "Title", &title))
        return false;
    if (!title || !*title) {
        g_free(title);
        JS_ThrowTypeError(ctx, "SavePdf: every outline item needs a "
                               "non-empty `title`");
        return false;
    }

    double page = 1, x = 0, y = 0;
    if (!pdf_option_number(ctx, item, "Page", 1, &page) ||
        !pdf_option_number(ctx, item, "X", 0, &x) ||
        !pdf_option_number(ctx, item, "Y", 0, &y)) {
        g_free(title);
        return false;
    }
    int32_t at = (int32_t) page;
    if (at < 1)
        at = 1;
    if (at > pages)
        at = pages;

    cairo_pdf_outline_flags_t flags = 0;
    JSValue open = JS_GetPropertyStr(ctx, item, "Open");
    if (JS_IsException(open)) {
        g_free(title);
        return false;
    }
    if (!JS_IsUndefined(open) && JS_ToBool(ctx, open))
        flags |= CAIRO_PDF_OUTLINE_FLAG_OPEN;
    JS_FreeValue(ctx, open);

    char attribs[192];
    g_snprintf(attribs, sizeof attribs, "page=%d pos=[%g %g]", at, x, y);
    int id = cairo_pdf_surface_add_outline(surface, parent, title, attribs,
                                           flags);
    g_free(title);

    JSValue children = JS_GetPropertyStr(ctx, item, "Children");
    if (JS_IsException(children))
        return false;
    if (!JS_IsUndefined(children) && !JS_IsNull(children) &&
        JS_IsArray(children)) {
        JSValue lengthv = JS_GetPropertyStr(ctx, children, "length");
        int32_t length = 0;
        bool ok = !JS_IsException(lengthv) &&
                  JS_ToInt32(ctx, &length, lengthv) == 0;
        JS_FreeValue(ctx, lengthv);
        for (int32_t i = 0; ok && i < length; i++) {
            JSValue child = JS_GetPropertyUint32(ctx, children, i);
            if (JS_IsException(child)) {
                ok = false;
                break;
            }
            ok = pdf_apply_outline_item(ctx, surface, child, id, pages);
            JS_FreeValue(ctx, child);
        }
        JS_FreeValue(ctx, children);
        return ok;
    }
    JS_FreeValue(ctx, children);
    return true;
}

/* `options.outline`: the document's own navigation, one item per bookmark. */
static bool pdf_apply_outline(JSContext *ctx, cairo_surface_t *surface,
                              JSValueConst options, int32_t pages)
{
    JSValue outline = JS_GetPropertyStr(ctx, options, "Outline");
    if (JS_IsException(outline))
        return false;
    if (JS_IsUndefined(outline) || JS_IsNull(outline)) {
        JS_FreeValue(ctx, outline);
        return true;
    }
    if (!JS_IsArray(outline)) {
        JS_FreeValue(ctx, outline);
        JS_ThrowTypeError(ctx, "SavePdf: `outline` is an array of "
                               "{ title, page, x, y, open, children }");
        return false;
    }
    JSValue lengthv = JS_GetPropertyStr(ctx, outline, "length");
    int32_t length = 0;
    bool ok = !JS_IsException(lengthv) &&
              JS_ToInt32(ctx, &length, lengthv) == 0;
    JS_FreeValue(ctx, lengthv);
    for (int32_t i = 0; ok && i < length; i++) {
        JSValue item = JS_GetPropertyUint32(ctx, outline, i);
        if (JS_IsException(item)) {
            ok = false;
            break;
        }
        ok = pdf_apply_outline_item(ctx, surface, item, CAIRO_PDF_OUTLINE_ROOT,
                                    pages);
        JS_FreeValue(ctx, item);
    }
    JS_FreeValue(ctx, outline);
    return ok;
}

/* Cairo writes a tag when the page stream is flushed, and a destination or a
 * link with no drawing inside it is not part of the page yet.  A transparent
 * rectangle gives it an extent without putting ink on the paper. */
static void pdf_tag_mark(cairo_t *cr, double x, double y,
                         double width, double height)
{
    cairo_save(cr);
    cairo_set_source_rgba(cr, 0, 0, 0, 0);
    cairo_rectangle(cr, x, y, width, height);
    cairo_fill(cr);
    cairo_restore(cr);
}

static bool pdf_tag_ok(JSContext *ctx, const char *who, cairo_surface_t *surface)
{
    cairo_status_t status = cairo_surface_status(surface);
    if (status == CAIRO_STATUS_SUCCESS)
        return true;
    bta_throw_text(ctx, "%s: the PDF tags are not valid: %s",
                   who, cairo_status_to_string(status));
    return false;
}

/* `options.destinations` and `options.links`, for this page: cairo tags go
 * into the page stream, so they have to be written before `show_page`. */
static bool pdf_page_tags(JSContext *ctx, const char *who, cairo_t *cr,
                          cairo_surface_t *surface, int32_t page,
                          JSValueConst options)
{
    JSValue destinations = JS_GetPropertyStr(ctx, options, "Destinations");
    if (JS_IsException(destinations))
        return false;
    if (!JS_IsUndefined(destinations) && !JS_IsNull(destinations) &&
        JS_IsArray(destinations)) {
        JSValue lengthv = JS_GetPropertyStr(ctx, destinations, "length");
        int32_t length = 0;
        bool ok = !JS_IsException(lengthv) &&
                  JS_ToInt32(ctx, &length, lengthv) == 0;
        JS_FreeValue(ctx, lengthv);
        for (int32_t i = 0; ok && i < length; i++) {
            JSValue item = JS_GetPropertyUint32(ctx, destinations, i);
            if (JS_IsException(item)) {
                ok = false;
                break;
            }
            double at = 0, x = 0, y = 0;
            char *name = NULL;
            ok = pdf_option_number(ctx, item, "Page", 0, &at) &&
                 pdf_option_number(ctx, item, "X", 0, &x) &&
                 pdf_option_number(ctx, item, "Y", 0, &y) &&
                 pdf_option_string(ctx, item, "Name", &name);
            if (ok && (int32_t) at == page && name && *name) {
                char attribs[256];
                g_snprintf(attribs, sizeof attribs, "name='%s' x=%g y=%g",
                           name, x, y);
                cairo_tag_begin(cr, CAIRO_TAG_DEST, attribs);
                pdf_tag_mark(cr, x, y, 1, 1);
                cairo_tag_end(cr, CAIRO_TAG_DEST);
                ok = pdf_tag_ok(ctx, who, surface);
            }
            g_free(name);
            JS_FreeValue(ctx, item);
        }
        JS_FreeValue(ctx, destinations);
        if (!ok)
            return false;
    } else {
        JS_FreeValue(ctx, destinations);
    }

    JSValue links = JS_GetPropertyStr(ctx, options, "Links");
    if (JS_IsException(links))
        return false;
    if (!JS_IsUndefined(links) && !JS_IsNull(links) && JS_IsArray(links)) {
        JSValue lengthv = JS_GetPropertyStr(ctx, links, "length");
        int32_t length = 0;
        bool ok = !JS_IsException(lengthv) &&
                  JS_ToInt32(ctx, &length, lengthv) == 0;
        JS_FreeValue(ctx, lengthv);
        for (int32_t i = 0; ok && i < length; i++) {
            JSValue item = JS_GetPropertyUint32(ctx, links, i);
            if (JS_IsException(item)) {
                ok = false;
                break;
            }
            double at = 0, x = 0, y = 0, width = 0, height = 0;
            double toPage = 0, toX = 0, toY = 0;
            char *uri = NULL, *dest = NULL;
            ok = pdf_option_number(ctx, item, "Page", 0, &at) &&
                 pdf_option_number(ctx, item, "X", 0, &x) &&
                 pdf_option_number(ctx, item, "Y", 0, &y) &&
                 pdf_option_number(ctx, item, "Width", 0, &width) &&
                 pdf_option_number(ctx, item, "Height", 0, &height) &&
                 pdf_option_number(ctx, item, "ToPage", 0, &toPage) &&
                 pdf_option_number(ctx, item, "ToX", 0, &toX) &&
                 pdf_option_number(ctx, item, "ToY", 0, &toY) &&
                 pdf_option_string(ctx, item, "Uri", &uri) &&
                 pdf_option_string(ctx, item, "Dest", &dest);
            if (ok && (int32_t) at == page && width > 0 && height > 0) {
                GString *attribs = g_string_new(NULL);
                g_string_append_printf(attribs,
                                       "rect=[%g %g %g %g]", x, y, width, height);
                if (uri && *uri)
                    g_string_append_printf(attribs, " uri='%s'", uri);
                else if (dest && *dest)
                    g_string_append_printf(attribs, " dest='%s'", dest);
                else if (toPage >= 1)
                    g_string_append_printf(attribs, " page=%d pos=[%g %g]",
                                           (int32_t) toPage, toX, toY);
                else
                    g_string_append(attribs, " uri=''");
                cairo_tag_begin(cr, CAIRO_TAG_LINK, attribs->str);
                pdf_tag_mark(cr, x, y, width, height);
                cairo_tag_end(cr, CAIRO_TAG_LINK);
                g_string_free(attribs, TRUE);
                ok = pdf_tag_ok(ctx, who, surface);
            }
            g_free(uri);
            g_free(dest);
            JS_FreeValue(ctx, item);
        }
        JS_FreeValue(ctx, links);
        if (!ok)
            return false;
    } else {
        JS_FreeValue(ctx, links);
    }
    return true;
}

/*
 * A document of `pages` sheets, each one frame -- what `DrawingArea.SavePdf` and
 * `Drawing.SavePdf` both are once their arguments are read. False with an
 * exception pending, and then **no file**.
 */
static bool pdf_write(JSContext *ctx, const char *who, const char *path,
                      int32_t width, int32_t height, int32_t pages,
                      JSValueConst before, BtaFrameFn frame, void *data,
                      JSValueConst options)
{
    if (width <= 0 || height <= 0) {
        JS_ThrowRangeError(ctx, "%s: %dx%d is not a page -- the size is in "
                                "points, 72 to the inch (A4 is 595x842)",
                           who, width, height);
        return false;
    }
    /* PDF's own ceiling is 200 inches a side, and cairo silently clamps past
     * it -- a document that came out the wrong size with no error is worse than
     * one that was refused. */
    if (width > 14400 || height > 14400) {
        JS_ThrowRangeError(ctx, "%s: %dx%d points is past PDF's 200 inches a "
                                "side", who, width, height);
        return false;
    }
    if (pages < 1 || pages > 10000) {
        JS_ThrowRangeError(ctx, "%s: %d pages is not a document (1 to 10000)",
                           who, pages);
        return false;
    }

    cairo_surface_t *surface = cairo_pdf_surface_create(path, width, height);
    cairo_status_t   status  = cairo_surface_status(surface);

    if (status != CAIRO_STATUS_SUCCESS) {
        bta_throw_text(ctx, "%s: cannot write '%s': %s",
                       who, path, cairo_status_to_string(status));
        cairo_surface_destroy(surface);
        return false;
    }

    cairo_t *cr = cairo_create(surface);
    bool     ok = true;

    int64_t prof = bta_profile_begin();

    for (int32_t page = 1; page <= pages && ok; page++) {
        if (JS_IsFunction(ctx, before)) {
            JSValueConst args[1] = { JS_NewInt32(ctx, page) };
            JSValue      r       = JS_Call(ctx, before, JS_UNDEFINED, 1, args);

            ok = !JS_IsException(r);
            JS_FreeValue(ctx, r);
        }
        if (ok)
            ok = frame(data, cr, width, height, page);
        /* Destinations and links are page content: they go between the
         * drawing and `show_page`, which is what closes the page stream. */
        if (ok && !JS_IsUndefined(options) && !JS_IsNull(options))
            ok = pdf_page_tags(ctx, who, cr, surface, page, options);
        if (ok)
            cairo_show_page(cr);
    }

    /* The outline and the document's own metadata are surface-wide, and
     * cairo reads them until the surface is finished. */
    if (ok && !JS_IsUndefined(options) && !JS_IsNull(options)) {
        ok = pdf_apply_metadata(ctx, surface, options) &&
             pdf_apply_outline(ctx, surface, options, pages) &&
             pdf_tag_ok(ctx, who, surface);
    }

    /* The whole document, from the first page to the last: `who` is
     * `SavePdf`, and the per-page `DrawPage` spans sit inside it. */
    if (prof)
        bta_profile_end(prof, "Bintana", who, "");

    cairo_destroy(cr);
    cairo_surface_finish(surface);
    if (status == CAIRO_STATUS_SUCCESS)
        status = cairo_surface_status(surface);
    cairo_surface_destroy(surface);

    /*
     * A page that threw is not a document. Cairo has already written part of
     * the file by then -- it streams as it goes -- so the half of it that exists
     * is removed rather than left looking like an export that worked, which is
     * the same bargain `Save` makes about a PNG it did not finish.
     */
    if (!ok) {
        g_unlink(path);
        return false;
    }
    if (status != CAIRO_STATUS_SUCCESS) {
        bta_throw_text(ctx, "%s: cannot write '%s': %s",
                       who, path, cairo_status_to_string(status));
        return false;
    }
    return true;
}

#ifndef BTA_HEADLESS
/* ------------------------------------------------------------ DrawingArea */

/*
 * The painter lives on the widget's own struct, beside the other five notes the
 * runtime keeps about a widget.
 *
 * It used to be an own property of the wrapper called `__painter`, not
 * enumerable, the way `__children` was not. **It is the latest-created of the
 * six**: a drawing area gets one on the first frame it paints, which is later
 * than anything else here and later than any moment a loader could be said to
 * have finished -- so it is the note that decides the answer to *when is a
 * widget built*. See `docs/notes/strict-checks.md`.
 */
static JSValue area_painter(JSContext *ctx, BtaWidget *w, BtaPainter **out)
{
    JSValue held = *bta_widget_note(w, BTA_NOTE_PAINTER);

    if (JS_IsObject(held)) {
        *out = JS_GetOpaque(held, bta_painter_class_id);
        return JS_DupValue(ctx, held);
    }

    JSValue proto = JS_GetClassProto(ctx, bta_painter_class_id);
    JSValue obj   = JS_NewObjectProtoClass(ctx, proto, bta_painter_class_id);
    JS_FreeValue(ctx, proto);
    if (JS_IsException(obj))
        return obj;

    BtaPainter *p = g_new0(BtaPainter, 1);
    p->w    = w;
    p->dump = g_string_new(NULL);
    JS_SetOpaque(obj, p);

    JSValue *slot = bta_widget_note(w, BTA_NOTE_PAINTER);
    JS_FreeValue(ctx, *slot);
    *slot = JS_DupValue(ctx, obj);

    *out = p;
    return obj;
}

/*
 * One frame, whoever opened it: the on-screen draw function and `Save()` both
 * come through here, which is what makes the file a test harness for the screen.
 *
 * **A painter arrives with the theme's ink**, a line one wide and no dashes, so
 * a handler that draws without setting anything is visible on a light desktop and
 * on a dark one.  Cairo's own default is opaque black, which is invisible on
 * half the desktops there are.
 */
/* False when it threw instead of drawing, which only `Save` can act on: the
 * on-screen draw function has nobody to return to. */
/*
 * One frame of the handler, against whatever surface it was handed.
 *
 * **`page` is which sheet of paper this is, and 0 means the screen.** A frame
 * on paper raises `DrawPage(painter, page, width, height)` -- the page arrives
 * as an argument, which is the whole reason the event exists: it used to travel
 * through a field of the form, written by a `before` callback and read back in
 * `Draw`, and two callbacks talking through `this` was the only place in this
 * runtime where that was the arrangement.
 *
 * A form that declared no `DrawPage` gets `Draw`, which is the right answer for
 * a drawing that is one page and the reason nothing had to change when this
 * arrived. `bta_has_handler` is asked and not guessed, because "the form did
 * not declare it" and "the form declared it and it does nothing" are different
 * statements and only the first may fall back.
 */
static bool paint_frame_page(BtaWidget *w, cairo_t *cr, int width, int height,
                             int page)
{
    JSContext  *ctx = w->ctx;
    BtaPainter *p   = NULL;
    JSValue     obj = area_painter(ctx, w, &p);

    if (JS_IsException(obj) || !p) {
        JS_FreeValue(ctx, obj);
        return false;
    }

    /*
     * **One frame at a time, because there is one painter.** `Save()` runs a
     * frame of its own, so calling it from inside a `Draw` would hand the
     * handler's own painter a second context and take it away again on the way
     * out -- leaving the outer frame's remaining calls refusing with "the frame
     * is over", which is true and unhelpful. Refused here, where the reason can
     * be said.
     */
    if (p->cr) {
        JS_FreeValue(ctx, obj);
        JS_ThrowTypeError(ctx, "Save: a frame is already being drawn -- a Draw "
                               "handler cannot ask for another one");
        return false;
    }

    p->cr     = cr;
    p->width  = width;
    p->height = height;
    g_string_truncate(p->dump, 0);
    g_free(p->color);
    p->color = NULL;
    painter_fresh_text(p);

    GdkRGBA ink;
    painter_ink(p, &ink);
    cairo_set_source_rgba(cr, ink.red, ink.green, ink.blue, ink.alpha);
    cairo_set_line_width(cr, 1);

    bool onpaper = page >= 1 && bta_has_handler(w, "DrawPage");
    bool ok;
    int64_t prof = bta_profile_begin();
    /* Copied before the handler, which may rename the control: the span's
     * message is read after it (see `emit_on`). */
    char   *said = prof ? g_strdup(w->name ? w->name : "") : NULL;

    if (onpaper) {
        JSValueConst argv[4] = { obj, JS_NewInt32(ctx, page),
                                 JS_NewInt32(ctx, width), JS_NewInt32(ctx, height) };
        ok = bta_emit_ok(w, "DrawPage", 4, argv);
    } else {
        JSValueConst argv[3] = { obj, JS_NewInt32(ctx, width),
                                 JS_NewInt32(ctx, height) };
        ok = bta_emit_ok(w, "Draw", 3, argv);
    }

    /* One span per frame, however it was asked for: a screen frame, a
     * `Printer` sheet, and `Save`/`SavePdf` all come through here. The control
     * is the message, since the name is what the capture filters on. */
    if (prof)
        bta_profile_end(prof, "Bintana", onpaper ? "DrawPage" : "Draw", said);
    g_free(said);

    painter_close(p);
    JS_FreeValue(ctx, obj);

    /* The handler's own error has been reported already and consumed; what an
     * exporter needs is something to fail *with*, and the on-screen draw
     * function throws this away -- see `on_draw`. */
    if (!ok)
        JS_ThrowPlainError(ctx, "the %s handler threw: nothing was drawn "
                                "past the error above",
                           onpaper ? "DrawPage" : "Draw");
    return ok;
}

/*
 * **Does this control draw at all?**
 *
 * `Printer` takes a control and runs its handler, and every widget has a
 * painter note it could be asked for -- so without this a `Button` handed to
 * `Printer.ToFile` came back with a one-page PDF of nothing, reported as a
 * document that was written. Accepting something and producing an empty answer
 * is the failure this runtime refuses everywhere else.
 *
 * The question is GTK's own, because that is what the class is made of: the
 * `Canvas` of a `Report` or a `Markdown` is a `DrawingArea` and passes, and the
 * component wrapping it is not one and does not -- which is right, since the
 * component has no `Draw` of its own to run.
 */
bool bta_paint_draws(BtaWidget *w)
{
    return w && w->gtk && GTK_IS_DRAWING_AREA(w->gtk);
}

/*
 * **Is a frame being drawn right now?**  There is one painter per control, so a
 * verb that runs a frame of its own cannot be called from inside one -- and the
 * useful moment to say so is before the print dialog is on the screen rather
 * than one page after it. `Printer` asks this; `paint_frame_page` refuses it
 * again underneath, which is where a frame started by anything else would be
 * caught.
 */
bool bta_paint_busy(JSContext *ctx, BtaWidget *w)
{
    BtaPainter *live = NULL;
    JSValue     held = area_painter(ctx, w, &live);

    JS_FreeValue(ctx, held);
    return live && live->cr;
}

/* The screen's frame, and every export that is not paginated: one page, and the
 * handler is `Draw`. */
static bool paint_frame(BtaWidget *w, cairo_t *cr, int width, int height)
{
    return paint_frame_page(w, cr, width, height, 0);
}

/* What `Printer` runs, from bta_printer.c: one sheet, numbered. */
bool bta_paint_page(BtaWidget *w, cairo_t *cr, int width, int height, int page)
{
    return paint_frame_page(w, cr, width, height, page);
}

static void on_draw(GtkDrawingArea *area, cairo_t *cr, int width, int height,
                    gpointer user_data)
{
    BtaWidget *w = (BtaWidget *)user_data;

    /* Nothing to hand a failure to: the handler's throw has already been
     * reported, the same as every other event. **But the exception `paint_frame`
     * leaves for an exporter has to go**, or it is still pending the next time
     * anything calls into JS and surfaces there, half a program away from the
     * frame that made it. */
    if (!paint_frame(w, cr, width, height))
        JS_FreeValue(w->ctx, JS_GetException(w->ctx));
}

static void build_drawing_area(BtaWidget *w)
{
    w->gtk = gtk_drawing_area_new();
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(w->gtk), on_draw, w, NULL);
}

/* "The drawing may have changed": ask again.  `Redraw` and not `Invalidate`,
 * because what one wants is the verb and not GTK's word for the cache -- the
 * same call `RowList.Refilter` is. */
static JSValue area_redraw(JSContext *ctx, JSValueConst this_val,
                           int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    gtk_widget_queue_draw(w->gtk);
    return JS_UNDEFINED;
}

/*
 * `Dump()`: the last frame as text, one call per line.
 *
 * The same answer `Widget.Dump()` gives about a tree, for the same reason -- a
 * picture proves nothing twice and cannot be diffed.  This is what
 * `tests/widgets` asserts a drawing with: that a bar chart with three values
 * draws three rectangles, that the grid is dashed, that a series with no points
 * draws nothing at all.
 *
 * Empty until something has been drawn, which is a fact and not an error: a
 * surface that has never had a frame has nothing to say.
 */
static JSValue area_dump(JSContext *ctx, JSValueConst this_val,
                         int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    JSValue     held = *bta_widget_note(w, BTA_NOTE_PAINTER);
    BtaPainter *p    = JS_IsObject(held)
                           ? JS_GetOpaque(held, bta_painter_class_id) : NULL;

    return JS_NewString(ctx, p && p->dump ? p->dump->str : "");
}

/*
 * `Save(path, [width], [height])`: the same `Draw`, against an image surface.
 *
 * Two things at once, which is why it is in the first version rather than the
 * fourth: a chart in a report or an attachment is what people ask for, and a
 * frame that can be rendered without a screen is what makes the whole feature
 * testable -- the suite calls this and then asserts what was drawn, with no
 * waiting for GTK to decide to paint.
 *
 * Without a size it uses the widget's own, and a surface that has never been
 * allocated has none, so a size is required then rather than guessed at.
 */
/*
 * One frame, drawn into an image surface of the size asked for.
 *
 * The whole of `Save` except what becomes of the pixels, because `ToPng` wants
 * exactly the same frame and none of the file: the size defaulting to the
 * widget's, the two refusals, and the rule that **a frame whose handler threw is
 * not an answer** -- a picture of whatever had been drawn before the throw,
 * reported as a success, is the bug that made `bta_emit_ok` exist.
 *
 * `who` names the caller in the complaints, and the size arguments are read
 * from `argv + at` so the two verbs can take them in the places they take them.
 */
/*
 * One frame of *somebody's* drawing, whoever that is: the control's own handler
 * or the function `Drawing` was handed. `page` is 0 for a picture and the
 * 1-based sheet for a document. False with an exception pending when the
 * drawing threw.
 */
static bool area_frame_fn(void *data, cairo_t *cr, int width, int height, int page)
{
    return paint_frame_page(data, cr, width, height, page);
}

static cairo_surface_t *area_frame(JSContext *ctx, BtaWidget *w, const char *who,
                                   int argc, JSValueConst *argv, int at)
{
    int32_t width  = gtk_widget_get_width(w->gtk);
    int32_t height = gtk_widget_get_height(w->gtk);

    if (argc > at && !JS_IsUndefined(argv[at]) && JS_ToInt32(ctx, &width, argv[at]))
        return NULL;
    if (argc > at + 1 && !JS_IsUndefined(argv[at + 1]) &&
        JS_ToInt32(ctx, &height, argv[at + 1]))
        return NULL;

    return image_frame(ctx, who, width, height, area_frame_fn, w);
}

static JSValue area_save(JSContext *ctx, JSValueConst this_val,
                         int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "Save expects (path, [width], [height])");

    const char *path = bta_file_path(ctx, argv[0], "Save");
    if (!path)
        return JS_EXCEPTION;

    cairo_surface_t *surface = area_frame(ctx, w, "Save", argc, argv, 1);
    if (!surface) {
        JS_FreeCString(ctx, path);
        return JS_EXCEPTION;
    }

    bool ok = png_write(ctx, "Save", surface, path);
    cairo_surface_destroy(surface);
    JS_FreeCString(ctx, path);
    return ok ? JS_UNDEFINED : JS_EXCEPTION;
}

/*
 * `ToPng([width], [height])`: the same frame as `Save`, as `Bytes`.
 *
 * The other half of the circle this runtime had open. `Http` answers `Bytes`,
 * `File.LoadBytes` reads them and `File.SaveBytes` writes them, and the only way
 * out of a drawing was a file name -- so a chart that had to be *posted*, mailed
 * or put in a reply was a temporary file written and deleted around the one call
 * that mattered. `LoadBytes` on a `Picture` is the way in; this is the way out.
 *
 * `To`-something is what this tree already calls "the same thing in another
 * form" (`Bytes.ToText`, `ToBase64`, `ToHex`), and PNG is in the name because it
 * is a decision and not an implementation detail: it is lossless, it keeps the
 * alpha a drawing has, and every reader takes it.
 */
static JSValue area_to_png(JSContext *ctx, JSValueConst this_val,
                           int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    cairo_surface_t *surface = area_frame(ctx, w, "ToPng", argc, argv, 0);
    if (!surface)
        return JS_EXCEPTION;

    JSValue bytes = png_bytes(ctx, "ToPng", surface);
    cairo_surface_destroy(surface);
    return bytes;
}

/* `ToBitmap([width], [height])`: the same frame as `ToPng`, as a `Bitmap`
 * instead of PNG bytes, so a picture can be drawn again without encoding and
 * decoding it in between. */
static JSValue area_to_bitmap(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    cairo_surface_t *surface = area_frame(ctx, w, "ToBitmap", argc, argv, 0);
    if (!surface)
        return JS_EXCEPTION;

    JSValue bitmap = surface_to_bitmap(ctx, "ToBitmap", surface);
    cairo_surface_destroy(surface);
    return bitmap;
}

/*
 * `SavePdf(path, width, height, [pages], [before])`: the same `Draw`, once per
 * page, into one file.
 *
 * `Save` writes **one** frame as a PNG, and a document is not one frame. A
 * report knows it has fourteen pages before it draws any of them, and what it
 * wants is to leave the application as fourteen pages of one file rather than as
 * fourteen files somebody has to keep together. The paper half of the same wish
 * -- a print dialog, a printer, copies -- is `Printer`, in bta_printer.c, over
 * these same frames.
 *
 * **The size is in points, 72 to the inch**, because that is what a PDF page is:
 * A4 is 595x842 and Letter 612x792, and the handler is told those numbers as its
 * frame size, so a drawing that fits its frame fits the paper with nothing to
 * convert. It is a vector surface, so the text in the file is text and the lines
 * are lines -- the same `Draw` that rasterises to a PNG.
 *
 * **`before` is how the handler knows which page it is drawing.** The `Draw`
 * event's three arguments are documented and asserted, and growing a fourth for
 * this would change every handler's signature; a callback run before each page,
 * with the page number, is the same information without touching the event. It
 * is what `Report.SavePdf` uses to move its own page along.
 */
static JSValue area_save_pdf(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    if (argc < 3)
        return JS_ThrowTypeError(ctx, "SavePdf expects "
                                      "(path, width, height, [pages], [before])");

    const char *path = bta_file_path(ctx, argv[0], "SavePdf");
    if (!path)
        return JS_EXCEPTION;

    int32_t width = 0, height = 0, pages = 1;
    if (!bta_to_int(ctx, argv[1], "SavePdf", &width) ||
        !bta_to_int(ctx, argv[2], "SavePdf", &height) ||
        (argc > 3 && !JS_IsUndefined(argv[3]) &&
         !bta_to_int(ctx, argv[3], "SavePdf", &pages))) {
        JS_FreeCString(ctx, path);
        return JS_EXCEPTION;
    }

    JSValueConst before = argc > 4 ? argv[4] : JS_UNDEFINED;
    if (!JS_IsUndefined(before) && !JS_IsNull(before) && !JS_IsFunction(ctx, before)) {
        JS_FreeCString(ctx, path);
        return JS_ThrowTypeError(ctx, "SavePdf: `before` is a function called with "
                                      "the page number, or nothing");
    }

    bool ok = pdf_write(ctx, "SavePdf", path, width, height, pages, before,
                        area_frame_fn, w, argc > 5 ? argv[5] : JS_UNDEFINED);
    JS_FreeCString(ctx, path);
    return ok ? JS_UNDEFINED : JS_EXCEPTION;
}

/* ---------------------------------------------------------- typed text
 *
 * **A drawing that is typed into.**  `KeyPress` hands over a key's *name*
 * ("a", "aacute", "dead_acute"), which is what a shortcut is written in terms
 * of and not what a person typed: a dead key and the letter after it are two
 * presses and one character, a compose sequence is three, and an input method
 * (Chinese, Japanese, a phonetic keyboard) answers with text no key is named
 * after.  A `TextBox` gets all of that from GTK's own entry.  A `DrawingArea`
 * that draws its own text -- a formula editor, a page edited where it prints --
 * had no way to it.
 *
 * `InputMethod = true` puts the desktop's input method (a `GtkIMMulticontext`,
 * the one every GTK entry uses) in front of the control's key controller.
 * What it composes arrives as `TextInput(text)`; what it is still composing as
 * `Preedit(text, cursor)`; and `SetCaret` tells it where the caret is drawn,
 * so a candidate window opens beside it.  The cost is the point: **a key the
 * input method turns into text is not a `KeyPress`** -- letters, digits,
 * punctuation and Space go to `TextInput`, while Return, Tab, BackSpace, the
 * arrows and anything with Ctrl still arrive as keys.
 *
 * Off by default, because a canvas that reads `KeyPress` for letters (a game,
 * a designer's arrows, a formula editor written before this) would go quiet.
 */
#define IM_KEY       "bta-input-method"
#define IM_FOCUS_KEY "bta-input-method-focus"

static void im_release(gpointer data)
{
    GtkIMContext *im = data;

    gtk_im_context_set_client_widget(im, NULL);
    g_object_unref(im);
}

static GtkIMContext *area_im(BtaWidget *w)
{
    return w && w->gtk ? g_object_get_data(G_OBJECT(w->gtk), IM_KEY) : NULL;
}

static void on_im_commit(GtkIMContext *im, const char *text, gpointer user_data)
{
    BtaWidget *w   = user_data;
    JSValue    arg = JS_NewString(w->ctx, text ? text : "");

    bta_emit(w, "TextInput", 1, &arg);
    JS_FreeValue(w->ctx, arg);
}

/* The cursor GTK reports is in characters; the caller slices a JS string, so
 * it is handed over in UTF-16 units like every other offset on `Text`. */
static void on_im_preedit(GtkIMContext *im, gpointer user_data)
{
    BtaWidget *w      = user_data;
    char      *text   = NULL;
    int        cursor = 0;

    gtk_im_context_get_preedit_string(im, &text, NULL, &cursor);

    const char *s     = text ? text : "";
    const char *at    = s;
    int         units = 0;
    for (int i = 0; i < cursor && *at; i++) {
        units += g_utf8_get_char(at) > 0xFFFF ? 2 : 1;
        at = g_utf8_next_char(at);
    }

    JSValue argv[2] = { JS_NewString(w->ctx, s), JS_NewInt32(w->ctx, units) };
    bta_emit(w, "Preedit", 2, argv);
    JS_FreeValue(w->ctx, argv[0]);
    JS_FreeValue(w->ctx, argv[1]);
    g_free(text);
}

static void on_im_focus_in(GtkEventControllerFocus *c, gpointer user_data)
{
    GtkIMContext *im = area_im(user_data);
    if (im)
        gtk_im_context_focus_in(im);
}

/* Leaving drops a half-composed sequence: a dead key pressed here must not
 * put its accent on the first letter typed somewhere else. */
static void on_im_focus_out(GtkEventControllerFocus *c, gpointer user_data)
{
    GtkIMContext *im = area_im(user_data);
    if (im) {
        gtk_im_context_focus_out(im);
        gtk_im_context_reset(im);
    }
}

static JSValue area_get_input_method(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewBool(ctx, area_im(w) != NULL);
}

static JSValue area_set_input_method(JSContext *ctx, JSValueConst this_val,
                                     JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int on = JS_ToBool(ctx, val);
    if (on < 0)
        return JS_EXCEPTION;

    GtkEventController *keys = bta_widget_keys(w);
    GtkIMContext       *im   = area_im(w);

    if (on && !im && keys) {
        im = gtk_im_multicontext_new();
        gtk_im_context_set_client_widget(im, w->gtk);
        g_signal_connect(im, "commit", G_CALLBACK(on_im_commit), w);
        g_signal_connect(im, "preedit-changed", G_CALLBACK(on_im_preedit), w);
        bta_widget_watch(w, im);
        g_object_set_data_full(G_OBJECT(w->gtk), IM_KEY, im, im_release);
        gtk_event_controller_key_set_im_context(GTK_EVENT_CONTROLLER_KEY(keys), im);

        /* Its own focus controller, added and taken away with it, so the
         * widget's `GotFocus`/`LostFocus` controller is left alone. */
        GtkEventController *focus = gtk_event_controller_focus_new();
        g_signal_connect(focus, "enter", G_CALLBACK(on_im_focus_in), w);
        g_signal_connect(focus, "leave", G_CALLBACK(on_im_focus_out), w);
        gtk_widget_add_controller(w->gtk, focus);
        g_object_set_data(G_OBJECT(w->gtk), IM_FOCUS_KEY, focus);

        if (gtk_widget_has_focus(w->gtk))
            gtk_im_context_focus_in(im);
    } else if (!on && im) {
        if (keys)
            gtk_event_controller_key_set_im_context(GTK_EVENT_CONTROLLER_KEY(keys),
                                                    NULL);
        gtk_im_context_focus_out(im);
        gtk_im_context_reset(im);
        bta_widget_forget(w, im);

        GtkEventController *focus = g_object_get_data(G_OBJECT(w->gtk), IM_FOCUS_KEY);
        if (focus) {
            g_object_set_data(G_OBJECT(w->gtk), IM_FOCUS_KEY, NULL);
            gtk_widget_remove_controller(w->gtk, focus);
        }
        /* Last: the data's destructor unhooks the client and drops it. */
        g_object_set_data(G_OBJECT(w->gtk), IM_KEY, NULL);
    }
    return JS_UNDEFINED;
}

/*
 * `SetCaret(x, y, width, height)`: where the caret is drawn, in the control's
 * pixels -- what an input method opens its candidate window beside.  Nothing
 * else reads it, and with `InputMethod` off it does nothing.
 */
static JSValue area_set_caret(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    if (argc < 2)
        return JS_ThrowTypeError(ctx, "SetCaret(x, y, [width], [height]) "
                                      "needs a point");

    double v[4] = { 0, 0, 1, 1 };
    for (int i = 0; i < 4 && i < argc; i++) {
        if (i >= 2 && JS_IsUndefined(argv[i]))
            continue;
        if (!bta_to_number(ctx, argv[i], "SetCaret", &v[i]))
            return JS_EXCEPTION;
    }

    GtkIMContext *im = area_im(w);
    if (im) {
        GdkRectangle r = { (int) v[0], (int) v[1],
                           MAX(1, (int) v[2]), MAX(1, (int) v[3]) };
        gtk_im_context_set_cursor_location(im, &r);
    }
    return JS_UNDEFINED;
}

static const JSCFunctionListEntry area_props[] = {
    /* Redraw()
     *   the drawing may have changed: ask again
     */
    JS_CFUNC_DEF("Redraw", 0, area_redraw),
    /* Dump() -> string
     *   the last frame as text, one call per line — empty until something has
     *   been drawn
     */
    JS_CFUNC_DEF("Dump",   0, area_dump),
    /* Save(path, [width], [height])
     *   run the same `Draw` against an image surface and write it as a PNG.
     *   Without a size it uses the widget's own, and a surface that has never
     *   been allocated has none — so pass one. Refused from inside a `Draw`
     *   (one painter, one frame at a time) and above 16384 a side. **A `Draw`
     *   that throws writes no file** and the throw reaches the caller
     */
    JS_CFUNC_DEF("Save",    3, area_save),
    /* ToPng([width], [height])
     *   the same frame as `Save`, answered as `Bytes` instead of written: a
     *   chart to be posted, attached or put in a reply, with nothing on disk.
     *   Same sizes, same refusals, same rule that a `Draw` which throws
     *   answers nothing
     */
    JS_CFUNC_DEF("ToPng",   2, area_to_png),
    /* ToBitmap([width], [height])
     *   the same frame as `ToPng`, kept as a `Bitmap` instead of PNG bytes
     */
    JS_CFUNC_DEF("ToBitmap", 2, area_to_bitmap),
    /* SavePdf(path, width, height, [pages], [before], [options])
     *   the same `Draw`, once per page, into one **PDF**. The size is in
     *   **points**, 72 to the inch (A4 is 595×842, Letter 612×792) and is
     *   what the handler is given as its frame size; the surface is vector,
     *   so text stays text. `pages` defaults to 1. `before(page)` is called
     *   before each page — that is how the handler knows which one it is
     *   drawing, since `Draw`'s own arguments do not say. `options` adds the
     *   document's metadata, outline, named destinations and link
     *   annotations; see `Drawing.SavePdf`. A page that throws leaves **no
     *   file**
     *   @options Metadata, Outline, Destinations, Links
     */
    JS_CFUNC_DEF("SavePdf", 6, area_save_pdf),
    /* InputMethod -> boolean
     *   **typed text through the desktop's input method**: a dead key and its
     *   letter, a compose sequence or an input method's answer arrive as one
     *   `TextInput(text)`, and what is still being composed as `Preedit`.
     *   **A key that becomes text is then not a `KeyPress`** — letters,
     *   digits, punctuation and Space go to `TextInput`; Return, Tab,
     *   BackSpace, the arrows and anything with Ctrl stay keys. Off by
     *   default. For a drawing that edits text of its own; a `TextBox` has
     *   all of this already
     */
    JS_CGETSET_DEF("InputMethod", area_get_input_method, area_set_input_method),
    /* SetCaret(x, y, [width], [height])
     *   where the caret is drawn, in the control's pixels: an input method
     *   opens its candidate window beside it. Does nothing while
     *   `InputMethod` is off
     */
    JS_CFUNC_DEF("SetCaret", 4, area_set_caret),
};

void bta_paint_register(void)
{
    const BtaClass rows[] = {
        /*
         * No `texts`: a drawing has no prose of its own -- what it puts on the
         * screen came from the handler, and whatever prose that handler drew was
         * already translated where it was written.
         */
        /* Draw(painter, width, height)
         *   paint it. The size is the frame's, in logical pixels
         */
        /* DrawPage(painter, page, width, height)
         *   paint one **sheet of paper**, raised by
         *   [`Printer`](docs/llm/library.md#printer) and by `SavePdf` in
         *   place of `Draw`. `page` is 1-based and the size is the printable
         *   area in **points**, 72 to the inch. A form that declares no
         *   `DrawPage` gets `Draw`, which is right for a drawing that is one
         *   page — and is why nothing had to change when this arrived
         */
        /* Paginate(width, height)
         *   **how many sheets this document is at that size**, answered back.
         *   Raised by [`Printer`](docs/llm/library.md#printer) once the
         *   dialog has settled the paper — the only moment it can be known,
         *   and the moment the count that was declared may be wrong.
         *   `width`/`height` are the printable area in points, which is the
         *   sheet **less the printer's own margins**. A control that declares
         *   none keeps the `Pages` it was given, and one whose layout does
         *   not move with the paper should declare none: `lib/report` scales
         *   to fit and does not, `lib/markdown` re-flows and does. It runs
         *   inside the print operation, so measure freely but **raise no
         *   events of your own** — one that re-entered the drawing hung the
         *   suite
         */
        /* TextInput(text)
         *   what the input method composed — a letter, an accented letter
         *   from a dead key, a compose sequence's result or an input method's
         *   whole answer. Raised only with `InputMethod` on; the text is to be
         *   inserted at the caret, replacing any selection
         */
        /* Preedit(text, cursor)
         *   what the input method is **still composing**, to be drawn at the
         *   caret and not inserted: the text so far and the cursor inside it,
         *   in string indices. An empty `text` ends it — the next
         *   `TextInput` is the result, or nothing if it was cancelled
         */
        BTA_CLASS("DrawingArea", "Control", build_drawing_area, area_props, false,
                  "Draw,DrawPage,Paginate,TextInput,Preedit"),
    };
    bta_register_classes(rows, (int)G_N_ELEMENTS(rows));
}

#endif

/* ---------------------------------------------------------------- Drawing */

/*
 * **A drawing with no control: `Drawing`.**
 *
 * Every way out of a `Painter` used to go through a `DrawingArea` -- `Save`,
 * `ToPng`, `SavePdf` and `Printer` all take the control and run its handler --
 * and a control needs a display. So a `main` project, which never initialises
 * GTK, could measure a report's text (`Text`) and lay out its pages and then
 * had nothing to draw them with: a report that has to go out at six in the
 * morning from a timer had to be run under `xvfb-run` to put a window nobody
 * sees on a display nobody has. Reported by `bintana-zabbix`, whose batch mode
 * died with `Failed to open display` from exactly there.
 *
 * The three verbs are `DrawingArea`'s three, with the same names, the same
 * arguments and the same refusals, and **the handler is passed where the
 * control was**: `(painter, width, height)` for a picture, and
 * `(painter, page, width, height)` for each sheet of a document -- `Draw` and
 * `DrawPage`'s own arguments. So a drawing written for one is the drawing for
 * the other, and a library can draw on paper with or without its control.
 *
 * **What the painter has, with no control behind it**: ink black and a line
 * one wide (a control's ink is its theme's, and a document has none -- see
 * `painter_ink`), and the font `Text` measures with, at the resolution `Text`
 * measures at, so a page measured by one is drawn by the other at the same
 * size. A new painter per call: it is a cairo context with names, and nothing
 * is kept between two drawings that a caller could want.
 *
 * **A throw from the drawing is the call's throw**, unlike a control's, whose
 * handler is an event and is reported as one: here the caller is the one who
 * passed it, and is on the stack.
 */

typedef struct {
    JSContext   *ctx;
    JSValueConst draw;
    JSValue      obj;
    BtaPainter  *p;
} FreeFrame;

static bool free_frame(void *data, cairo_t *cr, int width, int height, int page)
{
    FreeFrame  *f   = data;
    BtaPainter *p   = f->p;
    JSContext  *ctx = f->ctx;

    p->cr     = cr;
    p->width  = width;
    p->height = height;
    g_string_truncate(p->dump, 0);
    g_free(p->color);
    p->color = NULL;
    painter_fresh_text(p);

    GdkRGBA ink;
    painter_ink(p, &ink);
    cairo_set_source_rgba(cr, ink.red, ink.green, ink.blue, ink.alpha);
    cairo_set_line_width(cr, 1);

    JSValue r;
    if (page >= 1) {
        JSValueConst argv[4] = { f->obj, JS_NewInt32(ctx, page),
                                 JS_NewInt32(ctx, width), JS_NewInt32(ctx, height) };
        r = JS_Call(ctx, f->draw, JS_UNDEFINED, 4, argv);
    } else {
        JSValueConst argv[3] = { f->obj, JS_NewInt32(ctx, width),
                                 JS_NewInt32(ctx, height) };
        r = JS_Call(ctx, f->draw, JS_UNDEFINED, 3, argv);
    }

    painter_close(p);

    bool ok = !JS_IsException(r);
    JS_FreeValue(ctx, r);
    return ok;
}

/* A painter with no control, for one call -- or false with a throw. */
static bool free_painter(JSContext *ctx, const char *who, JSValueConst draw,
                         FreeFrame *f)
{
    if (!JS_IsFunction(ctx, draw)) {
        JS_ThrowTypeError(ctx, "Drawing.%s: the drawing is a function that is "
                               "handed the painter", who);
        return false;
    }

    JSValue proto = JS_GetClassProto(ctx, bta_painter_class_id);
    JSValue obj   = JS_NewObjectProtoClass(ctx, proto, bta_painter_class_id);
    JS_FreeValue(ctx, proto);
    if (JS_IsException(obj))
        return false;

    BtaPainter *p = g_new0(BtaPainter, 1);
    p->dump = g_string_new(NULL);
    JS_SetOpaque(obj, p);

    *f = (FreeFrame){ ctx, draw, obj, p };
    return true;
}

/* The width and the height at `at` and `at + 1`, which `Drawing` always
 * needs: there is no control to have a size of its own. */
static bool drawing_size(JSContext *ctx, const char *who, int argc,
                         JSValueConst *argv, int at, int32_t *w, int32_t *h)
{
    if (argc < at + 2) {
        JS_ThrowTypeError(ctx, "Drawing.%s needs a width and a height: there is "
                               "no control to take them from", who);
        return false;
    }
    return bta_to_int(ctx, argv[at], who, w) && bta_to_int(ctx, argv[at + 1], who, h);
}

static JSValue drawing_save(JSContext *ctx, JSValueConst this_val,
                            int argc, JSValueConst *argv)
{
    int32_t w = 0, h = 0;
    if (!drawing_size(ctx, "Save", argc, argv, 1, &w, &h))
        return JS_EXCEPTION;

    const char *path = bta_file_path(ctx, argv[0], "Save");
    if (!path)
        return JS_EXCEPTION;

    FreeFrame f;
    if (!free_painter(ctx, "Save", argc > 3 ? argv[3] : JS_UNDEFINED, &f)) {
        JS_FreeCString(ctx, path);
        return JS_EXCEPTION;
    }

    cairo_surface_t *surface = image_frame(ctx, "Save", w, h, free_frame, &f);
    bool ok = surface && png_write(ctx, "Save", surface, path);

    if (surface)
        cairo_surface_destroy(surface);
    JS_FreeValue(ctx, f.obj);
    JS_FreeCString(ctx, path);
    return ok ? JS_UNDEFINED : JS_EXCEPTION;
}

static JSValue drawing_to_png(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv)
{
    int32_t w = 0, h = 0;
    if (!drawing_size(ctx, "ToPng", argc, argv, 0, &w, &h))
        return JS_EXCEPTION;

    FreeFrame f;
    if (!free_painter(ctx, "ToPng", argc > 2 ? argv[2] : JS_UNDEFINED, &f))
        return JS_EXCEPTION;

    cairo_surface_t *surface = image_frame(ctx, "ToPng", w, h, free_frame, &f);
    JSValue out = surface ? png_bytes(ctx, "ToPng", surface) : JS_EXCEPTION;

    if (surface)
        cairo_surface_destroy(surface);
    JS_FreeValue(ctx, f.obj);
    return out;
}

static JSValue drawing_to_bitmap(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv)
{
    int32_t w = 0, h = 0;
    if (!drawing_size(ctx, "ToBitmap", argc, argv, 0, &w, &h))
        return JS_EXCEPTION;

    FreeFrame f;
    if (!free_painter(ctx, "ToBitmap", argc > 2 ? argv[2] : JS_UNDEFINED, &f))
        return JS_EXCEPTION;

    cairo_surface_t *surface = image_frame(ctx, "ToBitmap", w, h, free_frame, &f);
    JSValue out = surface ? surface_to_bitmap(ctx, "ToBitmap", surface) : JS_EXCEPTION;

    if (surface)
        cairo_surface_destroy(surface);
    JS_FreeValue(ctx, f.obj);
    return out;
}

static JSValue drawing_save_pdf(JSContext *ctx, JSValueConst this_val,
                                int argc, JSValueConst *argv)
{
    int32_t w = 0, h = 0, pages = 1;
    if (!drawing_size(ctx, "SavePdf", argc, argv, 1, &w, &h))
        return JS_EXCEPTION;
    if (argc > 3 && !JS_IsUndefined(argv[3]) &&
        !bta_to_int(ctx, argv[3], "SavePdf", &pages))
        return JS_EXCEPTION;

    const char *path = bta_file_path(ctx, argv[0], "SavePdf");
    if (!path)
        return JS_EXCEPTION;

    FreeFrame f;
    if (!free_painter(ctx, "SavePdf", argc > 4 ? argv[4] : JS_UNDEFINED, &f)) {
        JS_FreeCString(ctx, path);
        return JS_EXCEPTION;
    }

    bool ok = pdf_write(ctx, "SavePdf", path, w, h, pages, JS_UNDEFINED,
                        free_frame, &f, argc > 5 ? argv[5] : JS_UNDEFINED);

    JS_FreeValue(ctx, f.obj);
    JS_FreeCString(ctx, path);
    return ok ? JS_UNDEFINED : JS_EXCEPTION;
}

static const JSCFunctionListEntry drawing_props[] = {
    /* Save(path, width, height, draw)
     *   `draw(painter, width, height)` against an image of that size, written
     *   as a PNG — `DrawingArea.Save` with the handler passed in place of the
     *   control, so it needs **no widget and no display**. Ink black, the font
     *   `Text` measures with. A `draw` that throws writes no file, and the
     *   throw is this call's
     */
    JS_CFUNC_DEF("Save",    4, drawing_save),
    /* ToPng(width, height, draw) -> Bytes
     *   the same picture as `Save`, answered as `Bytes` instead of written
     */
    JS_CFUNC_DEF("ToPng",   3, drawing_to_png),
    /* ToBitmap(width, height, draw) -> Bitmap
     *   the same picture as `ToPng`, kept as a `Bitmap` instead of encoded as
     *   PNG: the frame can be drawn again with `Painter.Image` with no file
     *   and no encode/decode in between
     */
    JS_CFUNC_DEF("ToBitmap", 3, drawing_to_bitmap),
    /* SavePdf(path, width, height, pages, draw, [options])
     *   `draw(painter, page, width, height)` once per page into one **PDF** —
     *   `DrawingArea.SavePdf` with the drawing passed in place of the
     *   control, and `DrawPage`'s own arguments. The size is in **points**,
     *   72 to the inch (A4 is 595×842); `pages` may be `undefined` for one.
     *   What a `main` project prints with: **no widget and no display**. A
     *   page that throws leaves **no file**.
     *
     *   `options` is where a document's own facts go, all optional:
     *   `Metadata` is `{ Title, Author, Subject, Keywords, Creator,
     *   Created, Modified }`; `Outline` is `[{ Title, Page, X, Y, Open,
     *   Children }]`; `Destinations` is `[{ Name, Page, X, Y }]`; and
     *   `Links` is `[{ Page, X, Y, Width, Height, Uri, Dest, ToPage, ToX,
     *   ToY }]`, one link per rectangle. Coordinates are page points from
     *   the top-left, the same frame `draw` uses. A link with `Uri` opens
     *   outside, `Dest` goes to a named destination and `ToPage` to a page.
     *   @options Metadata, Outline, Destinations, Links
     */
    JS_CFUNC_DEF("SavePdf", 6, drawing_save_pdf),
};

void bta_drawing_init(JSContext *ctx, JSValue global)
{
    JSValue drawing = JS_NewObject(ctx);

    JS_SetPropertyFunctionList(ctx, drawing, drawing_props,
                               G_N_ELEMENTS(drawing_props));
    JS_SetPropertyStr(ctx, global, "Drawing", drawing);
}
