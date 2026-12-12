/*
 * BigFloat -- binary floating point at the precision asked for, rounded the way
 * asked for.
 *
 * A double has 53 bits, about sixteen digits, and a formula that subtracts two
 * close numbers loses most of them: `1 - cos(1e-8)` is 0 in a double and
 * 5e-17 in fact, and `(1 + 1e-15)^(1e15)` misses e in the second digit.  A
 * calculation paper, a statistics routine or a unit test that wants the digits
 * a person would check by hand needs the same operations with more bits.
 *
 * The arithmetic is libbf, Fabrice Bellard's arbitrary precision library (MIT,
 * vendor/libbf).  QuickJS carried it for its BigFloat until quickjs-ng
 * replaced the BigInt it also served, in 2025; the name here is the one it had
 * there.  What it brings is **correct rounding**: every operation, `Exp`,
 * `Sin` and `Pow` included, answers the exact result rounded once, in the
 * mode named.  Rounding `Down` and `Up` therefore gives a lower and an upper
 * bound of the true value, which is what makes interval arithmetic possible
 * on top of it, and why each method takes the mode.
 *
 * ## Values, bits and modes
 *
 * A value is immutable and remembers the bits it was made with (`Bits`, 128
 * unless asked).  An operation answers a new value at the larger of its
 * operands' bits, rounded to nearest-even, unless its own `bits` and `how`
 * say otherwise -- the five names `Decimal` already uses: `Even`, `Away`,
 * `Zero`, `Up`, `Down`.  A number is read exactly (every double is a binary
 * fraction), a text at the bits and mode asked.
 *
 * ## No operators
 *
 * `Decimal` has them through the engine's arithmetic hook; this type does not,
 * yet.  So that `x + 1` is not silently the text of `x` with a `1` after it,
 * the conversion to a primitive refuses everything but a string: the
 * operations are methods.
 *
 * ## One libbf context per runtime
 *
 * libbf keeps caches (pi, log 2) in a context that is not thread safe, and a
 * `Task` runs its own runtime on its own thread.  Each runtime gets a context,
 * reached by the constructor through its function data and by a value through
 * its own `bf_t`.  It is freed by a runtime finalizer, which QuickJS runs
 * after the last object, so no value outlives it.
 */
#include "bta.h"

#include "libbf.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* Bits when none are asked: twice a double's, more than enough for the
 * digits a person reads, and cheap (an `Exp` and a `Sin` in microseconds). */
#define BF_DEFAULT_BITS 128

/* A ceiling, so a mistyped size is an error and not minutes of work: 65536
 * bits are about 19,700 digits. */
#define BF_MAX_BITS 65536

/* And on the digits `ToText` writes. */
#define BF_MAX_DIGITS 20000

typedef struct {
    bf_t  v;
    limb_t bits;     /* what an operation on it uses, unless told otherwise */
} BtaBigFloat;

static JSClassID bta_bigfloat_class_id;
static JSClassID bta_bigfloat_context_class_id;

/* ------------------------------------------------------------ the context */

static void *bf_realloc_cb(void *opaque, void *ptr, size_t size)
{
    (void)opaque;
    if (size == 0) {
        free(ptr);
        return NULL;
    }
    return realloc(ptr, size);
}

static void bf_context_free(JSRuntime *rt, void *arg)
{
    (void)rt;
    bf_context_t *s = arg;
    bf_context_end(s);
    g_free(s);
}

/* The holder only carries the pointer; the runtime finalizer frees it. */
static JSClassDef bf_context_class = { .class_name = "BigFloatContext" };

static bf_context_t *bf_context_of(JSValueConst holder)
{
    return JS_GetOpaque(holder, bta_bigfloat_context_class_id);
}

/* ------------------------------------------------------------ the values */

static void bf_finalizer(JSRuntime *rt, JSValue val)
{
    BtaBigFloat *b = JS_GetOpaque(val, bta_bigfloat_class_id);
    if (b) {
        bf_delete(&b->v);
        js_free_rt(rt, b);
    }
}

static JSClassDef bf_class = {
    .class_name = "BigFloat",
    .finalizer = bf_finalizer,
};

static BtaBigFloat *bf_of(JSValueConst v)
{
    return JS_GetOpaque(v, bta_bigfloat_class_id);
}

/* A new value that takes `r` over; `r` is left empty either way. */
static JSValue bf_new(JSContext *ctx, bf_t *r, limb_t bits)
{
    JSValue obj = JS_NewObjectClass(ctx, bta_bigfloat_class_id);
    if (JS_IsException(obj)) {
        bf_delete(r);
        return obj;
    }
    BtaBigFloat *b = js_mallocz(ctx, sizeof *b);
    if (!b) {
        bf_delete(r);
        JS_FreeValue(ctx, obj);
        return JS_EXCEPTION;
    }
    bf_init(r->ctx, &b->v);
    bf_move(&b->v, r);
    b->bits = bits;
    JS_SetOpaque(obj, b);
    return obj;
}

static JSValue bf_status(JSContext *ctx, int status, bf_t *r, limb_t bits)
{
    if (status & BF_ST_MEM_ERROR) {
        bf_delete(r);
        return JS_ThrowOutOfMemory(ctx);
    }
    return bf_new(ctx, r, bits);
}

/* --------------------------------------------------- arguments by name */

/*
 * Rounding, by the names `Decimal` uses.  `Even` and `Away` go to the
 * nearest value and differ on a tie; `Zero` truncates; `Up` goes to
 * +infinity and `Down` to -infinity, which is what an interval's two ends
 * are computed with.
 */
static const struct {
    const char *name;
    bf_rnd_t    mode;
} bf_round_names[] = {
    { "Even", BF_RNDN  },
    { "Away", BF_RNDNA },
    { "Zero", BF_RNDZ  },
    { "Up",   BF_RNDU  },
    { "Down", BF_RNDD  },
};

static bool bf_how(JSContext *ctx, JSValueConst v, bf_rnd_t fallback, bf_rnd_t *out)
{
    if (JS_IsUndefined(v)) {
        *out = fallback;
        return true;
    }
    const char *asked = JS_ToCString(ctx, v);
    if (!asked)
        return false;
    for (unsigned i = 0; i < G_N_ELEMENTS(bf_round_names); i++) {
        if (g_str_equal(asked, bf_round_names[i].name)) {
            *out = bf_round_names[i].mode;
            JS_FreeCString(ctx, asked);
            return true;
        }
    }
    JS_ThrowRangeError(ctx, "BigFloat: '%s' is not one of Even, Away, Zero, Up, Down",
                       asked);
    JS_FreeCString(ctx, asked);
    return false;
}

static bool bf_bits(JSContext *ctx, JSValueConst v, limb_t fallback, limb_t *out)
{
    if (JS_IsUndefined(v)) {
        *out = fallback;
        return true;
    }
    double d;
    if (JS_ToFloat64(ctx, &d, v))
        return false;
    if (!(d >= BF_PREC_MIN && d <= BF_MAX_BITS) || d != floor(d)) {
        JS_ThrowRangeError(ctx, "BigFloat: bits must be a whole number from %d to %d",
                           BF_PREC_MIN, BF_MAX_BITS);
        return false;
    }
    *out = (limb_t)d;
    return true;
}

/* An operand: a BigFloat, borrowed, or a number, read exactly into `tmp`.
 * `bits` is what it brings to the default precision: its own, or 53. */
static const bf_t *bf_operand(JSContext *ctx, JSValueConst v, bf_t *tmp,
                              limb_t *bits, const char *verb)
{
    BtaBigFloat *b = bf_of(v);
    if (b) {
        *bits = b->bits;
        return &b->v;
    }
    if (JS_IsNumber(v)) {
        double d;
        JS_ToFloat64(ctx, &d, v);
        bf_set_float64(tmp, d);
        *bits = 53;
        return tmp;
    }
    JS_ThrowTypeError(ctx, "BigFloat: %s takes a BigFloat or a number", verb);
    return NULL;
}

/* Text into a value: decimal, with an exponent, or hexadecimal (0x1.8p+1),
 * and Infinity or NaN; spaces around it are allowed, anything else is not. */
static bool bf_parse(JSContext *ctx, const char *text, bf_t *r, limb_t bits,
                     bf_rnd_t how)
{
    const char *p = text;
    while (*p == ' ' || *p == '\t')
        p++;
    const char *next = p;
    int status = 0;

    if (g_str_has_prefix(p, "Infinity") || g_str_has_prefix(p, "+Infinity")) {
        bf_set_inf(r, 0);
        next = p + (*p == '+' ? 9 : 8);
    } else if (g_str_has_prefix(p, "-Infinity")) {
        bf_set_inf(r, 1);
        next = p + 9;
    } else if (g_str_has_prefix(p, "NaN")) {
        bf_set_nan(r);
        next = p + 3;
    } else {
        /* Radix 0: ten, or sixteen after `0x`, which is how a value is
         * written exactly (`0x1.8p+1` is 3). */
        status = bf_atof(r, p, &next, 0, bits, how | BF_ATOF_NO_NAN_INF);
    }
    while (*next == ' ' || *next == '\t')
        next++;
    if (next == p || *next || (status & BF_ST_INVALID_OP)) {
        JS_ThrowRangeError(ctx, "BigFloat: '%s' is not a number", text);
        return false;
    }
    if (status & BF_ST_MEM_ERROR) {
        JS_ThrowOutOfMemory(ctx);
        return false;
    }
    return true;
}

/* ------------------------------------------------------------ construction */

static JSValue bf_construct(JSContext *ctx, JSValueConst new_target, int argc,
                            JSValueConst *argv, int magic, JSValueConst *data)
{
    (void)new_target;
    (void)magic;
    bf_context_t *s = bf_context_of(data[0]);
    JSValueConst value = argc > 0 ? argv[0] : JS_UNDEFINED;
    BtaBigFloat *from = bf_of(value);
    limb_t bits;
    bf_rnd_t how;

    if (!bf_bits(ctx, argc > 1 ? argv[1] : JS_UNDEFINED,
                 from ? from->bits : BF_DEFAULT_BITS, &bits) ||
        !bf_how(ctx, argc > 2 ? argv[2] : JS_UNDEFINED, BF_RNDN, &how))
        return JS_EXCEPTION;

    bf_t r;
    bf_init(s, &r);
    int status = 0;

    if (from) {
        status = bf_set(&r, &from->v);
        if (argc > 1 && !JS_IsUndefined(argv[1]))
            status |= bf_round(&r, bits, how);
    } else if (JS_IsNumber(value)) {
        double d;
        JS_ToFloat64(ctx, &d, value);
        status = bf_set_float64(&r, d);
        status |= bf_round(&r, bits, how);
    } else if (JS_IsString(value)) {
        const char *text = JS_ToCString(ctx, value);
        if (!text) {
            bf_delete(&r);
            return JS_EXCEPTION;
        }
        bool ok = bf_parse(ctx, text, &r, bits, how);
        JS_FreeCString(ctx, text);
        if (!ok) {
            bf_delete(&r);
            return JS_EXCEPTION;
        }
    } else if (JS_IsUndefined(value)) {
        bf_set_zero(&r, 0);
    } else {
        bf_delete(&r);
        return JS_ThrowTypeError(ctx, "BigFloat: makes a value of a number, a text "
                                      "or another BigFloat");
    }
    return bf_status(ctx, status, &r, bits);
}

/* ------------------------------------------------------------ operations */

typedef int (*bf_binary_fn)(bf_t *, const bf_t *, const bf_t *, limb_t, bf_flags_t);
typedef int (*bf_unary_fn)(bf_t *, const bf_t *, limb_t, bf_flags_t);

static const struct {
    const char  *name;
    bf_binary_fn fn;
} bf_binaries[] = {
    { "Add",   bf_add   },
    { "Sub",   bf_sub   },
    { "Mul",   bf_mul   },
    { "Div",   bf_div   },
    { "Pow",   bf_pow   },
    { "Atan2", bf_atan2 },
};

static int bf_sqrt_fn(bf_t *r, const bf_t *a, limb_t prec, bf_flags_t flags)
{
    return bf_sqrt(r, a, prec, flags);
}

static const struct {
    const char *name;
    bf_unary_fn fn;
} bf_unaries[] = {
    { "Sqrt", bf_sqrt_fn },
    { "Exp",  bf_exp  },
    { "Log",  bf_log  },
    { "Sin",  bf_sin  },
    { "Cos",  bf_cos  },
    { "Tan",  bf_tan  },
    { "Asin", bf_asin },
    { "Acos", bf_acos },
    { "Atan", bf_atan },
};

static JSValue bf_binary(JSContext *ctx, JSValueConst this_val, int argc,
                         JSValueConst *argv, int magic)
{
    BtaBigFloat *a = bf_of(this_val);
    if (!a)
        return JS_ThrowTypeError(ctx, "not a BigFloat");

    bf_t tmp, r;
    bf_init(a->v.ctx, &tmp);
    limb_t other_bits, bits;
    bf_rnd_t how;
    const bf_t *b = bf_operand(ctx, argc > 0 ? argv[0] : JS_UNDEFINED, &tmp,
                               &other_bits, bf_binaries[magic].name);
    if (!b || !bf_bits(ctx, argc > 1 ? argv[1] : JS_UNDEFINED,
                       a->bits > other_bits ? a->bits : other_bits, &bits) ||
        !bf_how(ctx, argc > 2 ? argv[2] : JS_UNDEFINED, BF_RNDN, &how)) {
        bf_delete(&tmp);
        return JS_EXCEPTION;
    }
    bf_init(a->v.ctx, &r);
    int status = bf_binaries[magic].fn(&r, &a->v, b, bits, how);
    bf_delete(&tmp);
    return bf_status(ctx, status, &r, bits);
}

static JSValue bf_unary(JSContext *ctx, JSValueConst this_val, int argc,
                        JSValueConst *argv, int magic)
{
    BtaBigFloat *a = bf_of(this_val);
    if (!a)
        return JS_ThrowTypeError(ctx, "not a BigFloat");

    limb_t bits;
    bf_rnd_t how;
    if (!bf_bits(ctx, argc > 0 ? argv[0] : JS_UNDEFINED, a->bits, &bits) ||
        !bf_how(ctx, argc > 1 ? argv[1] : JS_UNDEFINED, BF_RNDN, &how))
        return JS_EXCEPTION;

    bf_t r;
    bf_init(a->v.ctx, &r);
    int status = bf_unaries[magic].fn(&r, &a->v, bits, how);
    return bf_status(ctx, status, &r, bits);
}

/* Neg and Abs are exact: the sign is all that changes. */
static JSValue bf_sign_op(JSContext *ctx, JSValueConst this_val, int argc,
                          JSValueConst *argv, int magic)
{
    (void)argc;
    (void)argv;
    BtaBigFloat *a = bf_of(this_val);
    if (!a)
        return JS_ThrowTypeError(ctx, "not a BigFloat");

    bf_t r;
    bf_init(a->v.ctx, &r);
    int status = bf_set(&r, &a->v);
    if (!bf_is_nan(&r)) {
        if (magic == 0)
            bf_neg(&r);
        else
            r.sign = 0;
    }
    return bf_status(ctx, status, &r, a->bits);
}

static JSValue bf_round_op(JSContext *ctx, JSValueConst this_val, int argc,
                           JSValueConst *argv)
{
    BtaBigFloat *a = bf_of(this_val);
    if (!a)
        return JS_ThrowTypeError(ctx, "not a BigFloat");

    bf_rnd_t how;
    if (!bf_how(ctx, argc > 0 ? argv[0] : JS_UNDEFINED, BF_RNDNA, &how))
        return JS_EXCEPTION;

    bf_t r;
    bf_init(a->v.ctx, &r);
    int status = bf_set(&r, &a->v);
    status |= bf_rint(&r, how);
    return bf_status(ctx, status, &r, a->bits);
}

static JSValue bf_pi(JSContext *ctx, JSValueConst this_val, int argc,
                     JSValueConst *argv, int magic, JSValueConst *data)
{
    (void)this_val;
    (void)magic;
    bf_context_t *s = bf_context_of(data[0]);
    limb_t bits;
    bf_rnd_t how;
    if (!bf_bits(ctx, argc > 0 ? argv[0] : JS_UNDEFINED, BF_DEFAULT_BITS, &bits) ||
        !bf_how(ctx, argc > 1 ? argv[1] : JS_UNDEFINED, BF_RNDN, &how))
        return JS_EXCEPTION;

    bf_t r;
    bf_init(s, &r);
    int status = bf_const_pi(&r, bits, how);
    return bf_status(ctx, status, &r, bits);
}

/* ------------------------------------------------------- what comes out */

static JSValue bf_compare(JSContext *ctx, JSValueConst this_val, int argc,
                          JSValueConst *argv, int magic)
{
    BtaBigFloat *a = bf_of(this_val);
    if (!a)
        return JS_ThrowTypeError(ctx, "not a BigFloat");

    bf_t tmp;
    bf_init(a->v.ctx, &tmp);
    limb_t ignored;
    const bf_t *b = bf_operand(ctx, argc > 0 ? argv[0] : JS_UNDEFINED, &tmp,
                               &ignored, magic ? "Equals" : "Compare");
    if (!b) {
        bf_delete(&tmp);
        return JS_EXCEPTION;
    }
    int c = bf_cmp(&a->v, b);   /* 2 when either is NaN */
    bf_delete(&tmp);
    if (magic)
        return JS_NewBool(ctx, c == 0);
    return c == 2 ? JS_NewFloat64(ctx, NAN) : JS_NewInt32(ctx, c);
}

static JSValue bf_number(JSContext *ctx, JSValueConst this_val, int argc,
                         JSValueConst *argv)
{
    BtaBigFloat *a = bf_of(this_val);
    if (!a)
        return JS_ThrowTypeError(ctx, "not a BigFloat");

    bf_rnd_t how;
    if (!bf_how(ctx, argc > 0 ? argv[0] : JS_UNDEFINED, BF_RNDN, &how))
        return JS_EXCEPTION;
    double d;
    bf_get_float64(&a->v, &d, how);
    return JS_NewFloat64(ctx, d);
}

static JSValue bf_text(JSContext *ctx, JSValueConst this_val, int argc,
                       JSValueConst *argv)
{
    BtaBigFloat *a = bf_of(this_val);
    if (!a)
        return JS_ThrowTypeError(ctx, "not a BigFloat");

    bf_rnd_t how;
    limb_t digits = 0;
    if (argc > 0 && !JS_IsUndefined(argv[0])) {
        double d;
        if (JS_ToFloat64(ctx, &d, argv[0]))
            return JS_EXCEPTION;
        if (!(d >= 1 && d <= BF_MAX_DIGITS) || d != floor(d))
            return JS_ThrowRangeError(ctx, "BigFloat: digits must be a whole number "
                                           "from 1 to %d", BF_MAX_DIGITS);
        digits = (limb_t)d;
    }
    if (!bf_how(ctx, argc > 1 ? argv[1] : JS_UNDEFINED, BF_RNDN, &how))
        return JS_EXCEPTION;

    /* With no digits, the fewest that read back as this value at its bits. */
    char *text = digits
        ? bf_ftoa(NULL, &a->v, 10, digits, BF_FTOA_FORMAT_FIXED | BF_FTOA_JS_QUIRKS | how)
        : bf_ftoa(NULL, &a->v, 10, a->bits,
                  BF_FTOA_FORMAT_FREE_MIN | BF_FTOA_JS_QUIRKS | BF_RNDN);
    if (!text)
        return JS_ThrowOutOfMemory(ctx);
    JSValue out = JS_NewString(ctx, text);
    bf_free(a->v.ctx, text);
    return out;
}

static JSValue bf_to_string(JSContext *ctx, JSValueConst this_val, int argc,
                            JSValueConst *argv)
{
    (void)argc;
    (void)argv;
    return bf_text(ctx, this_val, 0, NULL);
}

/* A string is the only primitive it becomes: `x + 1` would otherwise be the
 * text of x with a 1 after it. */
static JSValue bf_to_primitive(JSContext *ctx, JSValueConst this_val, int argc,
                               JSValueConst *argv)
{
    const char *hint = argc > 0 ? JS_ToCString(ctx, argv[0]) : NULL;
    bool text = hint && g_str_equal(hint, "string");
    if (hint)
        JS_FreeCString(ctx, hint);
    if (text)
        return bf_text(ctx, this_val, 0, NULL);
    return JS_ThrowTypeError(ctx, "BigFloat has no operators: use Add, Sub, Mul, Div, "
                                  "Compare, or ToNumber()");
}

static JSValue bf_get_bits(JSContext *ctx, JSValueConst this_val)
{
    BtaBigFloat *a = bf_of(this_val);
    if (!a)
        return JS_ThrowTypeError(ctx, "not a BigFloat");
    return JS_NewInt64(ctx, (int64_t)a->bits);
}

static JSValue bf_get_sign(JSContext *ctx, JSValueConst this_val)
{
    BtaBigFloat *a = bf_of(this_val);
    if (!a)
        return JS_ThrowTypeError(ctx, "not a BigFloat");
    if (bf_is_nan(&a->v))
        return JS_NewFloat64(ctx, NAN);
    if (bf_is_zero(&a->v))
        return JS_NewInt32(ctx, 0);
    return JS_NewInt32(ctx, a->v.sign ? -1 : 1);
}

static JSValue bf_get_finite(JSContext *ctx, JSValueConst this_val)
{
    BtaBigFloat *a = bf_of(this_val);
    if (!a)
        return JS_ThrowTypeError(ctx, "not a BigFloat");
    return JS_NewBool(ctx, bf_is_finite(&a->v));
}

static JSValue bf_get_nan(JSContext *ctx, JSValueConst this_val)
{
    BtaBigFloat *a = bf_of(this_val);
    if (!a)
        return JS_ThrowTypeError(ctx, "not a BigFloat");
    return JS_NewBool(ctx, bf_is_nan(&a->v));
}

static const JSCFunctionListEntry bf_proto_funcs[] = {
    JS_CFUNC_DEF("toString", 0, bf_to_string),
    JS_CFUNC_DEF("toJSON",   0, bf_to_string),
    JS_CFUNC_DEF("[Symbol.toPrimitive]", 1, bf_to_primitive),
    /* Add(x, [bits], [how]) -> BigFloat
     *   the sum, rounded once. `x` is a `BigFloat` or a number (read
     *   exactly); `bits` defaults to the larger of the two's, `how` to
     *   `"Even"` -- `"Away"`, `"Zero"`, `"Up"` and `"Down"` are the others,
     *   and `Down` and `Up` give the two ends of an interval that holds the
     *   exact sum
     */
    JS_CFUNC_MAGIC_DEF("Add",   3, bf_binary, 0),
    /* Sub(x, [bits], [how]) -> BigFloat
     *   the difference, rounded once, as `Add` rounds
     */
    JS_CFUNC_MAGIC_DEF("Sub",   3, bf_binary, 1),
    /* Mul(x, [bits], [how]) -> BigFloat
     *   the product, rounded once, as `Add` rounds
     */
    JS_CFUNC_MAGIC_DEF("Mul",   3, bf_binary, 2),
    /* Div(x, [bits], [how]) -> BigFloat
     *   the quotient, rounded once; by zero it is an infinity, and zero by
     *   zero `NaN`, as in a double
     */
    JS_CFUNC_MAGIC_DEF("Div",   3, bf_binary, 3),
    /* Pow(x, [bits], [how]) -> BigFloat
     *   this to the power `x`, correctly rounded; a negative base with a
     *   power that is not whole is `NaN`
     */
    JS_CFUNC_MAGIC_DEF("Pow",   3, bf_binary, 4),
    /* Atan2(x, [bits], [how]) -> BigFloat
     *   the angle of the point (x, this), as `Math.atan2(this, x)`, in
     *   radians, correctly rounded
     */
    JS_CFUNC_MAGIC_DEF("Atan2", 3, bf_binary, 5),
    /* Sqrt([bits], [how]) -> BigFloat
     *   the square root, correctly rounded; of a negative number, `NaN`
     */
    JS_CFUNC_MAGIC_DEF("Sqrt", 2, bf_unary, 0),
    /* Exp([bits], [how]) -> BigFloat
     *   e to this power, correctly rounded
     */
    JS_CFUNC_MAGIC_DEF("Exp",  2, bf_unary, 1),
    /* Log([bits], [how]) -> BigFloat
     *   the natural logarithm, correctly rounded; of zero `-Infinity`, of a
     *   negative number `NaN`
     */
    JS_CFUNC_MAGIC_DEF("Log",  2, bf_unary, 2),
    /* Sin([bits], [how]) -> BigFloat
     *   the sine of this many radians, correctly rounded, however large
     */
    JS_CFUNC_MAGIC_DEF("Sin",  2, bf_unary, 3),
    /* Cos([bits], [how]) -> BigFloat
     *   the cosine, as `Sin`
     */
    JS_CFUNC_MAGIC_DEF("Cos",  2, bf_unary, 4),
    /* Tan([bits], [how]) -> BigFloat
     *   the tangent, as `Sin`
     */
    JS_CFUNC_MAGIC_DEF("Tan",  2, bf_unary, 5),
    /* Asin([bits], [how]) -> BigFloat
     *   the arcsine in radians; outside -1..1, `NaN`
     */
    JS_CFUNC_MAGIC_DEF("Asin", 2, bf_unary, 6),
    /* Acos([bits], [how]) -> BigFloat
     *   the arccosine in radians; outside -1..1, `NaN`
     */
    JS_CFUNC_MAGIC_DEF("Acos", 2, bf_unary, 7),
    /* Atan([bits], [how]) -> BigFloat
     *   the arctangent in radians
     */
    JS_CFUNC_MAGIC_DEF("Atan", 2, bf_unary, 8),
    /* Neg() -> BigFloat
     *   the same value with the other sign, exactly
     */
    JS_CFUNC_MAGIC_DEF("Neg",  0, bf_sign_op, 0),
    /* Abs() -> BigFloat
     *   its magnitude, exactly
     */
    JS_CFUNC_MAGIC_DEF("Abs",  0, bf_sign_op, 1),
    /* Round([how]) -> BigFloat
     *   a whole number: `"Away"` (the default, a half away from zero, as
     *   `Decimal.Round`), `"Even"`, `"Zero"` (truncate), `"Up"` (ceiling),
     *   `"Down"` (floor)
     */
    JS_CFUNC_DEF("Round",    1, bf_round_op),
    /* Compare(x) -> number
     *   `-1`, `0` or `1` as this is below, equal to or above `x` (a
     *   `BigFloat` or a number); `NaN` when either is
     */
    JS_CFUNC_MAGIC_DEF("Compare", 1, bf_compare, 0),
    /* Equals(x) -> boolean
     *   whether the two are the same number, at any bits. **`===` compares
     *   two objects by identity**, so this is the comparison; `NaN` equals
     *   nothing
     */
    JS_CFUNC_MAGIC_DEF("Equals",  1, bf_compare, 1),
    /* ToNumber([how]) -> number
     *   the double it rounds to: `"Even"` by default, `"Down"` and `"Up"` for
     *   a double that is surely below or above it
     */
    JS_CFUNC_DEF("ToNumber", 1, bf_number),
    /* ToText([digits], [how]) -> string
     *   the value in decimal. With no `digits`, the fewest that read back as
     *   this value at its `Bits`; with them, that many significant digits,
     *   rounded by `how` (`"Even"` by default), and an exponent (`1.5e-30`)
     *   when zeros would otherwise fill them. `String(x)` and
     *   `JSON.stringify` write the first form
     */
    JS_CFUNC_DEF("ToText",   2, bf_text),
    /* Bits
     *   the precision it was made with, and what an operation on it uses
     *   unless told otherwise: 128 unless asked
     */
    JS_CGETSET_DEF("Bits",     bf_get_bits, NULL),
    /* Sign
     *   `-1`, `0` or `1`, and `NaN` for `NaN`
     */
    JS_CGETSET_DEF("Sign",     bf_get_sign, NULL),
    /* IsFinite
     *   whether it is a number, neither an infinity nor `NaN`
     */
    JS_CGETSET_DEF("IsFinite", bf_get_finite, NULL),
    /* IsNaN
     *   whether it is `NaN`: a square root or a logarithm of a negative number
     *   and an arcsine past 1 answer it, rather than throwing
     */
    JS_CGETSET_DEF("IsNaN",    bf_get_nan, NULL),
};

void bta_bigfloat_init(JSContext *ctx, JSValue global)
{
    JSRuntime *rt = JS_GetRuntime(ctx);

    JS_NewClassID(rt, &bta_bigfloat_class_id);
    JS_NewClass(rt, bta_bigfloat_class_id, &bf_class);
    JS_NewClassID(rt, &bta_bigfloat_context_class_id);
    JS_NewClass(rt, bta_bigfloat_context_class_id, &bf_context_class);

    bf_context_t *s = g_new0(bf_context_t, 1);
    bf_context_init(s, bf_realloc_cb, NULL);
    JS_AddRuntimeFinalizer(rt, bf_context_free, s);

    JSValue holder = JS_NewObjectClass(ctx, bta_bigfloat_context_class_id);
    JS_SetOpaque(holder, s);

    JSValue proto = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, proto, bf_proto_funcs,
                               G_N_ELEMENTS(bf_proto_funcs));
    JS_SetClassProto(ctx, bta_bigfloat_class_id, proto);

    JSValue ctor = JS_NewCFunctionData(ctx, bf_construct, 3, 0, 1,
                                       (JSValueConst *)&holder);
    JS_SetConstructorBit(ctx, ctor, true);
    /* A function made with its data has no name of its own. */
    JS_DefinePropertyValueStr(ctx, ctor, "name", JS_NewString(ctx, "BigFloat"),
                              JS_PROP_CONFIGURABLE);
    JSValue pi = JS_NewCFunctionData(ctx, bf_pi, 2, 0, 1, (JSValueConst *)&holder);
    JS_DefinePropertyValueStr(ctx, pi, "name", JS_NewString(ctx, "Pi"),
                              JS_PROP_CONFIGURABLE);
    /* Pi([bits], [how]) -> BigFloat
     *   π at `bits` (128 unless asked), rounded by `how`: `"Down"` and `"Up"`
     *   are the two ends of an interval that holds it
     */
    JS_SetPropertyStr(ctx, ctor, "Pi", pi);
    JS_FreeValue(ctx, holder);
    JS_SetConstructor(ctx, ctor, proto);
    JS_SetPropertyStr(ctx, global, "BigFloat", ctor);
}
