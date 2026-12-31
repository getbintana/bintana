/*
 * The .form loader.
 *
 * A .form file is JSON describing the widget tree.  Properties are applied by
 * ordinary JS assignment, so the file format needs no knowledge of any
 * particular control -- whatever a widget exposes as a property is settable
 * from the designer, and the designer can read it back the same way.
 */
#include "bta.h"

#include <stdio.h>
#include <string.h>

#ifndef BTA_HEADLESS
static int apply_properties(JSContext *ctx, JSValueConst target,
                            JSValueConst props, const char *where,
                            const BtaClass *cls, bool deferred);

static int build_children(JSContext *ctx, JSValueConst form_obj,
                          BtaWidget *parent, JSValueConst children, int depth);

#endif

/*
 * How deeply a `.form` may nest. A form is a window, and one eleven levels
 * deep is already the deepest this tree has; the limit is not about memory but
 * about the walk being recursive in C and in the check, where a file of twenty
 * thousand nested panels otherwise ends in a `RangeError` that says nothing
 * about which file it came from.
 *
 * **128 and not 512**: the check's walk is one JavaScript frame per level, and
 * under `tests/asan.sh` a 513-deep file reached QuickJS's stack check before
 * the guard did -- the row was *Maximum call stack size exceeded* instead of
 * the sentence. 128 leaves room under the sanitized stack and is still an
 * order of magnitude past any real form. `lib/check/Check.js` carries the same
 * number, because the two have to refuse the same file.
 */
#define BTA_FORM_MAX_DEPTH 128

/* An object and not an array: JSON's array is an object to QuickJS, and a
 * `properties` that is a list would be applied by index. */
#ifndef BTA_HEADLESS
static bool is_json_object(JSValueConst v)
{
    return JS_IsObject(v) && !JS_IsArray(v);
}

/*
 * The shape of one optional key, `0` when it is there and right.
 *
 * `array` says which of the two a key is; absent and `null` are both "not
 * written", which is how the serialiser leaves a form with no menus.
 */
static int shape_of(JSContext *ctx, JSValueConst v, const char *where,
                    const char *key, bool array)
{
    if (JS_IsUndefined(v) || JS_IsNull(v))
        return 0;

    bool ok = array ? JS_IsArray(v) : is_json_object(v);
    if (!ok) {
        JS_ThrowTypeError(ctx, "form: %s: \"%s\" is not %s", where, key,
                          array ? "a list" : "an object");
        return -1;
    }
    return 0;
}

/* ---------------------------------------------------------------- helpers */

static char *spec_string(JSContext *ctx, JSValueConst spec, const char *key)
{
    JSValue v = JS_GetPropertyStr(ctx, spec, key);
    char   *out = NULL;

    if (JS_IsString(v)) {
        const char *s = JS_ToCString(ctx, v);
        out = g_strdup(s);
        JS_FreeCString(ctx, s);
    }
    JS_FreeValue(ctx, v);
    return out;
}

#endif

/*
 * A string the catalogue has something to say about, or JS_UNDEFINED when it
 * does not.  Arrays go through element by element, which is what `Items` and
 * `Tabs` are: a list of strings a person reads.
 *
 * Only the properties the class declares as prose (BtaClass.texts) get here, so
 * a `Style` that happens to match an entry, or the source file in a
 * SourceEditor's `Text`, is never looked up.
 */
/*
 * `field` is the member of an object that holds prose, for a declaration like
 * `TableView`'s `"Columns.Text"`; NULL when the value is prose all the way
 * down. Nothing else in an object is looked at -- a column's `Alignment` is the
 * word `Right`, and a catalogue that reached it would translate a keyword.
 */
#ifndef BTA_HEADLESS
static JSValue translate_value(JSContext *ctx, JSValueConst v, const char *field)
{
    if (JS_IsString(v)) {
        const char *s = JS_ToCString(ctx, v);
        if (!s)
            return JS_UNDEFINED;

        const char *found = bta_locale_lookup(NULL, s);
        JSValue     out   = found ? JS_NewString(ctx, found) : JS_UNDEFINED;

        JS_FreeCString(ctx, s);
        return out;
    }

    /*
     * An object, and a member named: a *copy* with that member translated. A
     * copy because the serialiser reads the current value back, so mutating
     * what the file handed us would write the translation into the .form on the
     * next save -- the trap that already cost this codebase a form saved in
     * Spanish with its msgids gone.
     */
    if (field && JS_IsObject(v) && !JS_IsArray(v)) {
        JSValue     inner = JS_GetPropertyStr(ctx, v, field);
        JSValue     t     = translate_value(ctx, inner, NULL);

        if (JS_IsUndefined(t)) {
            JS_FreeValue(ctx, inner);
            return JS_UNDEFINED;
        }
        JS_FreeValue(ctx, inner);

        JSPropertyEnum *tab = NULL;
        uint32_t        len = 0;
        JSValue         out = JS_NewObject(ctx);

        if (JS_GetOwnPropertyNames(ctx, &tab, &len, v,
                                   JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) == 0) {
            for (uint32_t i = 0; i < len; i++)
                JS_SetProperty(ctx, out, JS_DupAtom(ctx, tab[i].atom),
                               JS_GetProperty(ctx, v, tab[i].atom));
            JS_FreePropertyEnum(ctx, tab, len);
        }
        JS_SetPropertyStr(ctx, out, field, t);
        return out;
    }

    if (!JS_IsArray(v))
        return JS_UNDEFINED;

    JSValue  lenv = JS_GetPropertyStr(ctx, v, "length");
    uint32_t n    = 0;
    JS_ToUint32(ctx, &n, lenv);
    JS_FreeValue(ctx, lenv);

    JSValue out   = JS_NewArray(ctx);
    bool    any   = false;

    for (uint32_t i = 0; i < n; i++) {
        JSValue item = JS_GetPropertyUint32(ctx, v, i);
        JSValue t    = translate_value(ctx, item, field);

        if (JS_IsUndefined(t)) {
            JS_SetPropertyUint32(ctx, out, i, item);
        } else {
            any = true;
            JS_SetPropertyUint32(ctx, out, i, t);
            JS_FreeValue(ctx, item);
        }
    }

    /* A list nothing was translated in stays the list the file wrote, so
     * nothing downstream has to tell a rebuilt array from the original. */
    if (any)
        return out;
    JS_FreeValue(ctx, out);
    return JS_UNDEFINED;
}

/*
 * What the file said, against what was applied.
 *
 * The serialiser reads the *current* value of a property, which is what makes
 * translation dangerous in a way that has bitten this codebase before: a form
 * loaded in Spanish and saved would come back with the Spanish in it, and the
 * original would be gone -- the same shape as writing an allocation down as a
 * size request.  So a substitution leaves a note of both values, and
 * collectProperties in rad.js writes the declared one back **as long as the
 * applied one is still what is there**.  Anything that assigned since -- the
 * property grid, application code -- makes the note stale, and being able to
 * see that is the point of keeping `applied` rather than only the original.
 */
static void record_declared(JSContext *ctx, JSValueConst target, JSAtom key,
                            JSValueConst declared, JSValueConst applied)
{
    JSValue bag = JS_GetPropertyStr(ctx, target, "__declared");

    if (!JS_IsObject(bag)) {
        JS_FreeValue(ctx, bag);
        bag = JS_NewObject(ctx);

        /*
         * Assigned, and it lands on the widget's own struct: `__declared` is an
         * accessor on `Widget.prototype`, so nothing here becomes an own
         * property of the control.
         *
         * It used to be a `JS_DefinePropertyValueStr` with the enumerable bit
         * off, which kept it out of `Dictionary.Keys(control)` and out of
         * `for...in` -- everything that *looked*. What it could not be kept out
         * of was the count of what the widget has, which is what
         * `preventExtensions` and honest introspection both read. See
         * `bta_widget.c`, where the note now lives, and
         * `docs/notes/strict-checks.md`.
         */
        JS_SetPropertyStr(ctx, target, "__declared", JS_DupValue(ctx, bag));
    }

    JSValue pair = JS_NewArray(ctx);
    JS_SetPropertyUint32(ctx, pair, 0, JS_DupValue(ctx, declared));
    JS_SetPropertyUint32(ctx, pair, 1, JS_DupValue(ctx, applied));

    /* JS_SetProperty consumes the value but not the atom, which is the
     * caller's -- it frees the whole table when the walk is done. */
    JS_SetProperty(ctx, bag, key, pair);
    JS_FreeValue(ctx, bag);
}

/*
 * The same note by name rather than by atom, for whoever is not the loader.
 *
 * `bta_action_dress` is the caller: a control that takes its label from a
 * command has to serialise as having declared **nothing**, or the command's
 * label is baked into all four copies on the first save and the command stops
 * being the one place it lives.
 */
void bta_note_declared(JSContext *ctx, JSValueConst target, const char *key,
                       JSValueConst declared, JSValueConst applied)
{
    JSAtom atom = JS_NewAtom(ctx, key);

    record_declared(ctx, target, atom, declared, applied);
    JS_FreeAtom(ctx, atom);
}

/* Whether this class's `.form` node applies `prop` after its children are
 * built. The list is comma separated, the shape `texts` and `events` use. */
static bool class_defers(const BtaClass *cls, const char *prop)
{
    if (!cls || !cls->deferred || !*cls->deferred || !prop)
        return false;

    const char *p = cls->deferred;
    size_t      n = strlen(prop);

    while (*p) {
        const char *comma = strchr(p, ',');
        size_t      len   = comma ? (size_t)(comma - p) : strlen(p);

        while (len && g_ascii_isspace(*p)) {
            p++;
            len--;
        }
        while (len && g_ascii_isspace(p[len - 1]))
            len--;

        if (len == n && !strncmp(p, prop, n))
            return true;
        if (!comma)
            break;
        p = comma + 1;
    }
    return false;
}

/*
 * The class whose deferred properties a node built as `type` follows: the
 * nearest one, walking from the instance up its prototypes, whose row defers
 * something.
 *
 * A class of the project has no row, and used to defer nothing -- so
 * `MyList extends ListBox` had its `Index` applied before `Items` brought a
 * row, and opened with nothing selected, while the same node built by
 * `AddNode` selected it.  This is the walk `forms.js`'s `deferredProperties`
 * makes, so a node defers the same whichever loader builds it.
 */
static const BtaClass *deferring_class(JSContext *ctx, JSValueConst obj,
                                       const char *type)
{
    const BtaClass *own = bta_class_find(type);

    /*
     * A runtime class answers by its parents' names, once: the table does not
     * change while the process lives, and every node of every form -- a
     * `Label`, a `Button` -- asked this, scanning the whole table at each
     * level of its prototype chain.  The walk below is for a class of the
     * project, which has no row and no parent name to follow.
     */
    if (own) {
        /* By name, never by row: the table is a GArray a plugin can grow,
         * and a row's address moves with it.  The names are static. */
        static GHashTable *answered;            /* name -> name, main thread */
        gpointer           hit;

        if (!answered)
            answered = g_hash_table_new(g_str_hash, g_str_equal);
        if (g_hash_table_lookup_extended(answered, own->name, NULL, &hit))
            return bta_class_find(hit);

        const BtaClass *found = own;

        for (const BtaClass *c = own; c;
             c = c->parent ? bta_class_find(c->parent) : NULL) {
            if (c->deferred && *c->deferred) {
                found = c;
                break;
            }
        }
        g_hash_table_insert(answered, (gpointer)own->name, (gpointer)found->name);
        return found;
    }

    int       n;
    BtaClass *table = bta_class_table(&n);
    JSValue   p     = JS_GetPrototype(ctx, obj);

    while (JS_IsObject(p)) {
        for (int i = 0; i < n; i++) {
            if (JS_IsObject(table[i].proto) &&
                JS_VALUE_GET_PTR(table[i].proto) == JS_VALUE_GET_PTR(p) &&
                table[i].deferred && *table[i].deferred) {
                JS_FreeValue(ctx, p);
                return &table[i];
            }
        }

        JSValue up = JS_GetPrototype(ctx, p);

        JS_FreeValue(ctx, p);
        p = up;
    }
    /* A proxy's trap can throw here; the answer is then the class's own row,
     * and the throw is not left pending for the next call into JS. */
    if (JS_IsException(p))
        JS_FreeValue(ctx, JS_GetException(ctx));
    JS_FreeValue(ctx, p);
    return own;
}

static int apply_properties(JSContext *ctx, JSValueConst target,
                            JSValueConst props, const char *where,
                            const BtaClass *cls, bool deferred)
{
    if (!JS_IsObject(props))
        return 0;

    JSPropertyEnum *tab = NULL;
    uint32_t        len = 0;

    if (JS_GetOwnPropertyNames(ctx, &tab, &len, props,
                               JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0)
        return -1;

    /*
     * **`Action` is applied last**, whatever order the file lists it in.
     *
     * A command lends its label and its icon to a control that declared
     * neither, so binding before the control's own `Icon` had been set made a
     * 34-pixel toolbar button take the command's *words* as well -- and it grew
     * until it pushed the tab strip under half the window. Found exactly that
     * way, by the IDE's own layout test, the first time three of its buttons
     * were converted: the serialiser writes properties sorted, and `Action`
     * sorts before `Icon`.
     *
     * The mirror of `Arrangement`, which is applied *first* for the same reason
     * turned around: a container refuses to be re-arranged once it has
     * children. Both are properties whose meaning depends on what has been set
     * already, and the loader is where that is settled rather than in every
     * file.
     *
     * **And a class may say a property waits for its children**, which is the
     * other half of the same rule: `ListBox.Index` selects a row, and the rows
     * arrive with `Items` -- while the serialiser writes `Index` first because
     * it sorts. `deferred` says which phase this call is; the loader makes two
     * of them, one before `build_children` and one after.
     */
    int rc = 0;
    uint32_t passes = deferred ? 1 : 2;

    for (uint32_t pass = 0; pass < passes && rc == 0; pass++)
    for (uint32_t i = 0; i < len; i++) {
        const char *nm          = JS_AtomToCString(ctx, tab[i].atom);
        bool        is_action   = nm && !strcmp(nm, "Action");
        bool        is_deferred = class_defers(cls, nm);

        JS_FreeCString(ctx, nm);

        if (is_deferred != deferred)
            continue;
        if (!deferred && is_action != (pass == 1))
            continue;

        JSValue v = JS_GetProperty(ctx, props, tab[i].atom);
        if (JS_IsException(v)) {
            rc = -1;
            break;
        }

        /*
         * Prose goes through the catalogue on its way in.  Nothing is written
         * in the file to ask for this -- a `.form` cannot call a function, so
         * the alternative would be no translated forms at all -- and which
         * properties are prose is the class's own declaration.
         */
        JSValue     applied = JS_UNDEFINED;
        const char *k       = JS_AtomToCString(ctx, tab[i].atom);
        char       *field   = NULL;
        bool        is_text = k && bta_widget_text_prop_field(ctx, target, k, &field);

        if (is_text)
            applied = translate_value(ctx, v, field);
        g_free(field);

        bool substituted = !JS_IsUndefined(applied);

        /* JS_SetProperty consumes what it is given, and runs the real setter. */
        if (JS_SetProperty(ctx, target, tab[i].atom,
                           substituted ? JS_DupValue(ctx, applied)
                                       : JS_DupValue(ctx, v)) < 0) {
            fprintf(stderr, "bintana: %s: cannot set property '%s'\n", where,
                    k ? k : "?");
            JS_FreeCString(ctx, k);
            JS_FreeValue(ctx, applied);
            JS_FreeValue(ctx, v);
            rc = -1;
            break;
        }
        /*
         * Every declared piece of prose leaves a note, translated or not.  It
         * is not only the serialiser that needs one: `Declared()` has to be
         * able to answer *what the file said* for a control whose text has
         * since been filled in, which is what `Fill()` re-reads its template
         * from -- and with no note, a second Fill would take the first one's
         * output as the template.
         */
        if (is_text)
            record_declared(ctx, target, tab[i].atom, v,
                            substituted ? applied : v);

        JS_FreeCString(ctx, k);
        JS_FreeValue(ctx, applied);
        JS_FreeValue(ctx, v);
    }

    for (uint32_t i = 0; i < len; i++)
        JS_FreeAtom(ctx, tab[i].atom);
    js_free(ctx, tab);
    return rc;
}

/* ----------------------------------------------------------------- children */

static int build_one(JSContext *ctx, JSValueConst form_obj,
                     BtaWidget *parent, JSValueConst spec, int depth)
{
    char *type = spec_string(ctx, spec, "type");
    char *name = spec_string(ctx, spec, "name");
    int   rc   = -1;

    if (depth > BTA_FORM_MAX_DEPTH) {
        JS_ThrowRangeError(ctx, "form: the tree nests deeper than %d",
                           BTA_FORM_MAX_DEPTH);
        goto out;
    }
    if (!type) {
        JS_ThrowTypeError(ctx, "form: a child is missing its \"type\"");
        goto out;
    }
    if (name && !bta_is_identifier(name)) {
        JS_ThrowTypeError(ctx, "form: '%s' is not a usable control name", name);
        goto out;
    }

    JSValue obj = bta_widget_new(ctx, type);
    if (JS_IsException(obj))
        goto out;

    BtaWidget *w = bta_widget_of(obj);
    if (!w) {
        JS_FreeValue(ctx, obj);
        JS_ThrowPlainError(ctx, "form: '%s' did not produce a widget", type);
        goto out;
    }

    bta_widget_bind(w, form_obj, name);

    /*
     * `strip` puts the control in a Notebook's tab strip instead of making it a
     * page.  A notebook's children *are* its pages, so without a word for it
     * there is no way to declare the one other thing a notebook can hold -- and
     * a strip widget put there from code was lost by the next save.
     */
    char *strip = spec_string(ctx, spec, "strip");
    bool  ok;

    if (strip && *strip) {
        /* Through the public method, so the loader gains no way of its own to
         * put a control there: whatever SetAction does about adoption and
         * lifetimes it does here too. */
        JSValue fn = JS_GetPropertyStr(ctx, parent->self, "SetAction");

        if (!JS_IsFunction(ctx, fn)) {
            JS_ThrowTypeError(ctx,
                "form: \"strip\" needs a container with a tab strip, and %s has none",
                parent->name ? parent->name : "that one");
            ok = false;
        } else {
            JSValue      where   = JS_NewString(ctx, strip);
            JSValueConst args[2] = { obj, where };
            JSValue      r       = JS_Call(ctx, fn, parent->self, 2, args);

            ok = !JS_IsException(r);
            JS_FreeValue(ctx, r);
            JS_FreeValue(ctx, where);
        }
        JS_FreeValue(ctx, fn);
    } else {
        /* Parent it before applying properties, so X/Y reach a live layout. */
        ok = bta_container_attach(ctx, parent, w);

        /* The container keeps it, as on every other road: the name on the form
         * below is a property, which a second control of that name takes and
         * the program may assign. */
        if (ok)
            bta_widget_adopt(ctx, parent->self, parent, obj, w);
    }
    g_free(strip);

    if (!ok) {
        JS_FreeValue(ctx, obj);
        goto out;
    }

    /* The class row says which properties wait for the children -- the
     * nearest row that says any, so a project's subclass of a control that
     * defers something defers it too. */
    const BtaClass *cls = deferring_class(ctx, obj, type);
    JSValue   props = JS_GetPropertyStr(ctx, spec, "properties");

    if (shape_of(ctx, props, name ? name : type, "properties", false) < 0) {
        JS_FreeValue(ctx, props);
        JS_FreeValue(ctx, obj);
        goto out;
    }

    int prc = apply_properties(ctx, obj, props, name ? name : type, cls, false);
    if (prc < 0) {
        JS_FreeValue(ctx, props);
        JS_FreeValue(ctx, obj);
        goto out;
    }

    JSValue kids = JS_GetPropertyStr(ctx, spec, "children");
    int crc = 0;
    if (shape_of(ctx, kids, name ? name : type, "children", true) < 0) {
        crc = -1;
    } else if (!JS_IsUndefined(kids) && !JS_IsNull(kids)) {
        if (!w->slot) {
            JS_ThrowTypeError(ctx, "form: %s is not a container but has children",
                              type);
            crc = -1;
        } else {
            crc = build_children(ctx, form_obj, w, kids, depth + 1);
        }
    }
    JS_FreeValue(ctx, kids);
    if (crc < 0) {
        JS_FreeValue(ctx, props);
        JS_FreeValue(ctx, obj);
        goto out;
    }

    /* The phase the class declared: `ListBox.Index` after `Items`, whatever
     * order the file wrote them in. */
    prc = apply_properties(ctx, obj, props, name ? name : type, cls, true);
    JS_FreeValue(ctx, props);
    if (prc < 0) {
        JS_FreeValue(ctx, obj);
        goto out;
    }

    /*
     * Built, which under `--strict` is the moment it stops being extensible.
     *
     * **Here and not in the constructor**, because a component of the project is
     * an ordinary class whose constructor sets its own fields, and a subclass
     * body runs after `super()`. By this line the class is built, its `.form`
     * has loaded, its properties are applied and its children are in: whatever
     * it meant to put on itself, it has.
     *
     * The *form* is never sealed -- it is not built here, it is built by
     * `bta_form_build`, and it is the application's own object: `Form_Open`
     * assigning `this.anything` is what every program in this tree does.
     */
    bta_strict_seal(ctx, obj);

    /*
     * form.Button1 = <widget>: how handlers reach it.
     *
     * **And the answer is looked at**, which it was not -- the one difference
     * between this line and the property loop a hundred lines up, which has
     * checked its own since it was written.
     *
     * A control whose name is already a member of `Form` binds to *nothing*:
     * `Actions`, `Menus`, `Controls`, `DefaultButton` and `CancelButton` are
     * getters with no setter, so the assignment fails and the form went on
     * loading with a control that no handler could reach and nothing said a
     * word. Found in this repository's own `examples/clients`, which had a
     * `Panel` named `Actions` -- `this.Actions` there answered the *form's*
     * action list, and the panel had no name at all.
     *
     * Fatal, like a property the class refuses, and for the better reason: a
     * form that cannot bind its own controls is not a form that half works. The
     * exception QuickJS raises travels too, so the dialog says *no setter for
     * property* under this line's plainer sentence.
     *
     * **A method's name lands here too** -- `Close`, `Show`, `On`. It used to
     * be shadowed rather than refused: the assignment succeeded and that form
     * lost the verb. A control's public methods are not writable now
     * (`bta_seal_methods`), so the assignment fails like a getter's and says
     * so; the suite's own gesture test had a label named `On` and never knew.
     *
     * `JS_SetPropertyStr` consumes `obj` whichever way it goes, so there is
     * nothing to free on this path.
     */
    if (name) {
        if (JS_SetPropertyStr(ctx, form_obj, name, obj) < 0) {
            fprintf(stderr, "bintana: %s '%s': a Form already has a member of "
                            "that name, so nothing can reach this control\n",
                    type, name);
            goto out;
        }
    } else {
        JS_FreeValue(ctx, obj);
    }

    rc = 0;
out:
    g_free(type);
    g_free(name);
    return rc;
}

static int build_children(JSContext *ctx, JSValueConst form_obj,
                          BtaWidget *parent, JSValueConst children, int depth)
{
    JSValue  lenv = JS_GetPropertyStr(ctx, children, "length");
    uint32_t n    = 0;
    JS_ToUint32(ctx, &n, lenv);
    JS_FreeValue(ctx, lenv);

    for (uint32_t i = 0; i < n; i++) {
        JSValue spec = JS_GetPropertyUint32(ctx, children, i);
        int     rc;

        /* A list of children is a list of nodes. A `null` or a string in it
         * used to be skipped, which turned a corrupted file into a window with
         * fewer controls and nothing said. */
        if (!JS_IsObject(spec) || JS_IsArray(spec)) {
            JS_ThrowTypeError(ctx, "form: children[%u] is not a control", i);
            JS_FreeValue(ctx, spec);
            return -1;
        }

        rc = build_one(ctx, form_obj, parent, spec, depth);
        JS_FreeValue(ctx, spec);
        if (rc < 0)
            return -1;
    }
    return 0;
}

/*
 * The non-visual half of a form: `components` is a list of part nodes, and
 * `Form.BuildParts` is the JavaScript that knows what a part is.  It lives
 * there and not here because the classes are the prelude's -- a `Timer` is a
 * class in `rad.js`, and nothing about it is a GTK widget.
 *
 * Called after the controls, so a part's handler can name one; a part with a
 * declared `Enabled: true` starts on the next turn of the loop, not here.
 */
static int build_parts(JSContext *ctx, JSValueConst form_obj, JSValueConst root)
{
    JSValue fn = JS_GetPropertyStr(ctx, form_obj, "BuildParts");
    if (JS_IsUndefined(fn) || JS_IsNull(fn)) {
        JS_FreeValue(ctx, fn);
        return 0;
    }
    if (!JS_IsFunction(ctx, fn)) {
        JS_FreeValue(ctx, fn);
        JS_ThrowTypeError(ctx, "form: this Form cannot build its components");
        return -1;
    }

    JSValueConst args[1] = { root };
    JSValue      r       = JS_Call(ctx, fn, form_obj, 1, args);
    JS_FreeValue(ctx, fn);

    if (JS_IsException(r)) {
        JS_FreeValue(ctx, r);
        return -1;
    }
    JS_FreeValue(ctx, r);
    return 0;
}

#endif

/* ------------------------------------------------------- the form scope
 *
 * A form owns its controls, and its methods should be able to name them the
 * way the `.form` does: `Btn1.Text = "x"`, not `this.Btn1.Text = "x"`.  The
 * compiler gets there by putting the form in a hidden local of every instance
 * method and compiling a bare name from the `.form` as a property read on it;
 * this section is where the names come from.
 *
 * **Read once, before the first source is compiled.**  The loader only reads a
 * class's `.form` when the form is instantiated, which is after every `.js` has
 * been compiled; a scope that arrived then would be a scope the compiler had
 * already finished without.  So the project and its libraries are walked once,
 * every `.form` is read, and the answer is a table from class name to the names
 * its methods may use.  A form added while the program runs is not in the table
 * and its controls are `this.` -- the same rule the plan states for the `.form`
 * that changes in runtime.
 *
 * The walk is deliberately the whole project and not the project's `sources`:
 * a `.form` names its class and a class names no path, so the file a class is
 * built from is found by the same kind of walk the loader already does.
 */

/* One `.form`: the names it puts in scope, and the file they came from.  The
 * path is what tells two forms of one short class name apart -- a root
 * `Stepper.form` and `Gadgets/Stepper.form` both answer `class Stepper`. */
typedef struct {
    GPtrArray *names;
    char      *path;
} BtaForm;

/* What a class extends, read from its source: `super` by the name its own file
 * declares, and the folder an `import` brought it from, NULL when it is a bare
 * name. */
typedef struct {
    char *super;
    char *dir;
} FormHeritage;

typedef struct {
    GPtrArray  *forms;      /* owns every BtaForm */
    GHashTable *by_class;   /* class name -> GPtrArray of BtaForm* (borrowed) */
    GHashTable *beside;     /* <folder>/<Class>, canonical -> BtaForm* (borrowed) */
    GHashTable *heritage;   /* <folder>/<Class>, canonical -> FormHeritage */
    GHashTable *home;       /* class name -> its key in `heritage` */
    GHashTable *read;       /* sources whose heritage is known, canonical */
    GHashTable *reserved;   /* name -> why it cannot be a control (char *) */
} BtaFormScopes;

static BtaFormScopes *g_form_scopes;   /* the process's project, read-only after install */

/*
 * **Every name a `.form` declares, in one walk.** The compiler's table and the
 * loader's refusal both ask for them, and two walks of the same file is how one
 * of them comes to know a name the other does not. `see` answers false to stop,
 * with its exception pending.
 */
typedef enum { NAMES_CONTROL, NAMES_MENU, NAMES_ACTION } FormNameKind;

typedef bool (*FormNameFn)(JSContext *ctx, const char *name, FormNameKind kind,
                           void *data);

static bool form_names_in(JSContext *ctx, JSValueConst node, FormNameKind kind,
                          FormNameFn see, void *data, int depth);

/* The nodes under one key of `owner`: a list of them, or one alone, which is
 * what a control's `Menu` may be. */
static bool form_names_under(JSContext *ctx, JSValueConst owner, const char *key,
                             FormNameKind kind, FormNameFn see, void *data,
                             int depth)
{
    JSValue list = JS_GetPropertyStr(ctx, owner, key);
    bool    ok   = true;

    if (JS_IsArray(list)) {
        JSValue  lenv = JS_GetPropertyStr(ctx, list, "length");
        uint32_t n    = 0;

        JS_ToUint32(ctx, &n, lenv);
        JS_FreeValue(ctx, lenv);
        for (uint32_t i = 0; ok && i < n; i++) {
            JSValue node = JS_GetPropertyUint32(ctx, list, i);

            ok = form_names_in(ctx, node, kind, see, data, depth);
            JS_FreeValue(ctx, node);
        }
    } else {
        ok = form_names_in(ctx, list, kind, see, data, depth);
    }
    JS_FreeValue(ctx, list);
    return ok;
}

/* The menus a node's properties carry: the one its secondary click shows, and
 * the one a table's headings do. Their items bind on the form by name. */
static bool form_names_menus(JSContext *ctx, JSValueConst node, FormNameFn see,
                             void *data, int depth)
{
    JSValue props = JS_GetPropertyStr(ctx, node, "properties");
    bool    ok    = !JS_IsObject(props) ||
        (form_names_under(ctx, props, "Menu", NAMES_MENU, see, data, depth) &&
         form_names_under(ctx, props, "HeaderMenu", NAMES_MENU, see, data, depth));

    JS_FreeValue(ctx, props);
    return ok;
}

static bool form_names_in(JSContext *ctx, JSValueConst node, FormNameKind kind,
                          FormNameFn see, void *data, int depth)
{
    if (depth > BTA_FORM_MAX_DEPTH || !JS_IsObject(node) || JS_IsArray(node))
        return true;

    JSValue nm = JS_GetPropertyStr(ctx, node, "name");
    bool    ok = true;

    if (JS_IsString(nm)) {
        const char *s = JS_ToCString(ctx, nm);

        ok = !s || see(ctx, s, kind, data);
        JS_FreeCString(ctx, s);
    }
    JS_FreeValue(ctx, nm);

    /* A panel's children are names too, at any depth, and a submenu's. */
    return ok &&
        (kind != NAMES_CONTROL ||
         form_names_menus(ctx, node, see, data, depth + 1)) &&
        form_names_under(ctx, node, "children", kind, see, data, depth + 1);
}

static bool form_names_each(JSContext *ctx, JSValueConst root, FormNameFn see,
                            void *data)
{
    return form_names_under(ctx, root, "children",   NAMES_CONTROL, see, data, 0) &&
           form_names_under(ctx, root, "components", NAMES_CONTROL, see, data, 0) &&
           form_names_under(ctx, root, "menus",      NAMES_MENU,    see, data, 0) &&
           form_names_under(ctx, root, "actions",    NAMES_ACTION,  see, data, 0) &&
           form_names_menus(ctx, root, see, data, 0);
}

typedef struct {
    GPtrArray  *names;
    GHashTable *seen;
} FormScopeNames;

static bool form_scope_collect(JSContext *ctx, const char *name,
                               FormNameKind kind, void *data)
{
    FormScopeNames *to = data;

    (void)ctx;
    (void)kind;
    /* The loader refuses a name that is not an identifier when the form is
     * built; a fixture the loader never reaches must not put something in the
     * table the compiler would then treat as a name. */
    if (bta_is_identifier(name) && !g_hash_table_contains(to->seen, name)) {
        g_hash_table_add(to->seen, g_strdup(name));
        g_ptr_array_add(to->names, g_strdup(name));
    }
    return true;
}

/* A function's span, for telling a top-level declaration from a local: the
 * symbol pass reports every `let`/`const`/`var`, and only the ones outside a
 * function are names the project publishes.  A declaration on the same line
 * as the scope it opens is treated as top-level -- over-reserving a name is a
 * lost rewrite, under-reserving it is a shadowed class. */
typedef struct {
    int line;
    int end;
} FormSpan;

static bool form_scope_is_local(const GArray *spans, int line)
{
    for (guint i = 0; i < spans->len; i++) {
        const FormSpan *s = &g_array_index(spans, FormSpan, i);

        if (line > s->line && s->end > 0 && line <= s->end)
            return true;
    }
    return false;
}

static char *form_scope_string(JSContext *ctx, JSValueConst row, const char *key)
{
    JSValue     v = JS_GetPropertyStr(ctx, row, key);
    char       *out = NULL;

    if (JS_IsString(v)) {
        const char *s = JS_ToCString(ctx, v);

        if (s) {
            out = g_strdup(s);
            JS_FreeCString(ctx, s);
        }
    }
    JS_FreeValue(ctx, v);
    return out;
}

static int form_scope_int(JSContext *ctx, JSValueConst row, const char *key)
{
    JSValue v = JS_GetPropertyStr(ctx, row, key);
    int32_t n = 0;

    JS_ToInt32(ctx, &n, v);
    JS_FreeValue(ctx, v);
    return n;
}

static void form_scope_form_free(gpointer p)
{
    BtaForm *form = p;

    g_ptr_array_unref(form->names);
    g_free(form->path);
    g_free(form);
}

static void form_heritage_free(gpointer p)
{
    FormHeritage *h = p;

    g_free(h->super);
    g_free(h->dir);
    g_free(h);
}

/* `<folder>/<Class>`, which is where the loader looks for a class's own file,
 * whatever platform's variant the source is. */
static char *form_scope_key(const char *source, const char *class_name)
{
    char *here = g_path_get_dirname(source);
    char *dir  = g_canonicalize_filename(here, NULL);
    char *full = g_canonicalize_filename(class_name, dir);

    g_free(dir);
    g_free(here);
    return full;
}

/*
 * **What each class of a source extends**, so that one with no `.form` has the
 * names of its parent's in scope -- the loader builds it from that one.  Read
 * off the text and not off the compile, because the compiler meets a class
 * before the file its parent is in.
 *
 * An `import` says which file the parent is in and may call it something else;
 * the rows carry both.  A file only an import names is not in `sources`, and is
 * read here too: a grandparent may be in it.
 */
static void form_scope_heritage(JSContext *ctx, JSValueConst list, uint32_t n,
                                const char *path)
{
    GHashTable *from = g_hash_table_new_full(g_str_hash, g_str_equal, g_free,
                                             form_heritage_free);
    GPtrArray  *more = g_ptr_array_new_with_free_func(g_free);

    for (int pass = 0; pass < 2; pass++) {
        for (uint32_t i = 0; i < n; i++) {
            JSValue row  = JS_GetPropertyUint32(ctx, list, i);
            char   *kind = form_scope_string(ctx, row, "Kind");
            char   *name = form_scope_string(ctx, row, "Name");

            if (pass == 0 && kind && name && !strcmp(kind, "Import")) {
                char *file = form_scope_string(ctx, row, "From");
                char *real = form_scope_string(ctx, row, "Parent");

                if (file && real && (g_str_has_prefix(file, "./") ||
                                     g_str_has_prefix(file, "../") ||
                                     g_path_is_absolute(file))) {
                    char         *here = g_path_get_dirname(path);
                    char         *dir  = g_canonicalize_filename(here, NULL);
                    char         *full = g_canonicalize_filename(file, dir);
                    FormHeritage *h    = g_new0(FormHeritage, 1);

                    h->dir = g_path_get_dirname(full);
                    if (!strcmp(real, "default")) {
                        h->super = g_path_get_basename(full);
                        h->super[strcspn(h->super, ".")] = '\0';
                    } else {
                        h->super = g_strdup(real);
                    }
                    g_hash_table_insert(from, g_strdup(name), h);
                    g_ptr_array_add(more, full);
                    g_free(dir);
                    g_free(here);
                } else if (real && strcmp(real, "default") && strcmp(real, "*")) {
                    FormHeritage *h = g_new0(FormHeritage, 1);

                    h->super = g_strdup(real);
                    g_hash_table_insert(from, g_strdup(name), h);
                }
                g_free(file);
                g_free(real);
            } else if (pass == 1 && kind && name && *name && !strcmp(kind, "Class")) {
                char *super = form_scope_string(ctx, row, "Super");
                char *key   = form_scope_key(path, name);

                if (super && *super &&
                    !g_hash_table_contains(g_form_scopes->heritage, key)) {
                    FormHeritage *known = g_hash_table_lookup(from, super);
                    FormHeritage *h     = g_new0(FormHeritage, 1);

                    h->super = g_strdup(known ? known->super : super);
                    h->dir   = g_strdup(known ? known->dir : NULL);
                    if (!g_hash_table_contains(g_form_scopes->home, name))
                        g_hash_table_insert(g_form_scopes->home, g_strdup(name),
                                            g_strdup(key));
                    g_hash_table_insert(g_form_scopes->heritage, g_strdup(key), h);
                }
                g_free(key);
                g_free(super);
            }
            g_free(kind);
            g_free(name);
            JS_FreeValue(ctx, row);
        }
    }
    g_hash_table_unref(from);

    for (guint i = 0; i < more->len; i++) {
        const char *file = g_ptr_array_index(more, i);
        char       *src  = NULL;
        size_t      len;

        if (g_hash_table_add(g_form_scopes->read, g_strdup(file)))
            src = bta_read_file(file, &len);
        if (!src)
            continue;

        JSValue rows = bta_symbols(ctx, src);

        g_free(src);
        if (JS_IsArray(rows)) {
            JSValue  lenv = JS_GetPropertyStr(ctx, rows, "length");
            uint32_t m    = 0;

            JS_ToUint32(ctx, &m, lenv);
            JS_FreeValue(ctx, lenv);
            form_scope_heritage(ctx, rows, m, file);
        }
        JS_FreeValue(ctx, rows);
    }
    g_ptr_array_unref(more);
}

static void form_scope_note(GHashTable *reserved, const char *name,
                            const char *kind, const char *path,
                            const char *root)
{
    if (!name || !*name || g_hash_table_contains(reserved, name))
        return;

    const char *shown = path;

    if (root && g_str_has_prefix(path, root) &&
        (path[strlen(root)] == '/' || path[strlen(root)] == '\\'))
        shown = path + strlen(root) + 1;

    g_hash_table_insert(reserved, g_strdup(name),
                        g_strdup_printf("%s in %s", kind, shown));
}

/*
 * **The names the program itself publishes, so a control cannot shadow one.**
 * The parser already answers what a text declares (`bta_symbols`); this reads
 * the answer once per source and keeps the top-level names.  A class, a
 * function and an `import` are top-level by their rows; a variable is top-level
 * when its line is not inside a function's span.  The set is the plan's
 * precedence table row *a file-level declaration wins*, and it is what lets the
 * loader refuse a `.form` that would take the name instead of silently
 * compiling `Config.All()` against the control.
 *
 * The scan runs with the form-scope handler **out** (the caller cleared it):
 * the names are the same whether a bare form name would be rewritten, and the
 * compile should not depend on what the scan is about to build.
 */
static void form_scope_reserve(JSContext *ctx, const char *path, const char *root)
{
    size_t  len;
    char   *src = bta_read_file(path, &len);

    if (!src)
        return;

    JSValue list = bta_symbols(ctx, src);

    g_free(src);
    if (!JS_IsArray(list)) {
        JS_FreeValue(ctx, list);
        return;
    }

    JSValue  lenv = JS_GetPropertyStr(ctx, list, "length");
    uint32_t n    = 0;

    JS_ToUint32(ctx, &n, lenv);
    JS_FreeValue(ctx, lenv);

    GArray *spans = g_array_new(FALSE, FALSE, sizeof(FormSpan));

    for (uint32_t i = 0; i < n; i++) {
        JSValue    row  = JS_GetPropertyUint32(ctx, list, i);
        char      *kind = form_scope_string(ctx, row, "Kind");

        if (kind && !strcmp(kind, "Scope")) {
            FormSpan span = {
                form_scope_int(ctx, row, "Line"),
                form_scope_int(ctx, row, "End"),
            };

            if (span.line > 0 && span.end >= span.line)
                g_array_append_val(spans, span);
        }
        g_free(kind);
        JS_FreeValue(ctx, row);
    }

    for (uint32_t i = 0; i < n; i++) {
        JSValue row    = JS_GetPropertyUint32(ctx, list, i);
        char   *kind   = form_scope_string(ctx, row, "Kind");
        char   *name   = form_scope_string(ctx, row, "Name");
        char   *parent = form_scope_string(ctx, row, "Parent");
        int     line   = form_scope_int(ctx, row, "Line");

        if (kind && name && *name) {
            if ((!strcmp(kind, "Class") || !strcmp(kind, "Function") ||
                 !strcmp(kind, "Assigned")) && (!parent || !*parent) &&
                !form_scope_is_local(spans, line)) {
                form_scope_note(g_form_scopes->reserved, name,
                                !strcmp(kind, "Class") ? "a class" :
                                !strcmp(kind, "Function") ? "a function" :
                                "a top-level function", path, root);
            } else if (!strcmp(kind, "Import")) {
                form_scope_note(g_form_scopes->reserved, name, "an import",
                                path, root);
            } else if (!strcmp(kind, "Export")) {
                form_scope_note(g_form_scopes->reserved, name, "an export",
                                path, root);
                if (parent && *parent && strcmp(parent, "default") &&
                    strcmp(parent, "*"))
                    form_scope_note(g_form_scopes->reserved, parent,
                                    "an export", path, root);
            } else if (!strcmp(kind, "Variable") &&
                       !form_scope_is_local(spans, line)) {
                form_scope_note(g_form_scopes->reserved, name,
                                "a top-level name", path, root);
            }
        }
        g_free(kind);
        g_free(name);
        g_free(parent);
        JS_FreeValue(ctx, row);
    }

    g_array_free(spans, TRUE);
    form_scope_heritage(ctx, list, n, path);
    JS_FreeValue(ctx, list);
}

/* A candidate under one class name.  The list borrows the BtaForm, which
 * `forms` owns; a path already under this key is the scan meeting one file
 * twice, not a second form. */
static void form_scope_index(const char *key, BtaForm *form)
{
    GPtrArray *list = g_hash_table_lookup(g_form_scopes->by_class, key);

    if (!list) {
        list = g_ptr_array_new();
        g_hash_table_insert(g_form_scopes->by_class, g_strdup(key), list);
    }
    for (guint i = 0; i < list->len; i++)
        if (!g_strcmp0(((BtaForm *)list->pdata[i])->path, form->path))
            return;
    g_ptr_array_add(list, form);
}

static void form_scope_read(JSContext *ctx, const char *path)
{
    size_t  len;
    char   *src = bta_read_file(path, &len);

    if (!src)
        return;

    JSValue root = JS_ParseJSON(ctx, src, len, path);

    g_free(src);
    if (JS_IsException(root)) {
        /* The loader will report it, with the line, when the form is used.  A
         * broken file here must not stop the map for every other form. */
        JS_FreeValue(ctx, JS_GetException(ctx));
        return;
    }

    JSValue cls = JS_GetPropertyStr(ctx, root, "class");

    if (JS_IsString(cls)) {
        const char *class_name = JS_ToCString(ctx, cls);

        if (class_name && *class_name) {
            GPtrArray  *names = g_ptr_array_new_with_free_func(g_free);
            GHashTable *seen  = g_hash_table_new_full(g_str_hash, g_str_equal,
                                                      g_free, NULL);

            form_names_each(ctx, root, form_scope_collect,
                            &(FormScopeNames){ names, seen });
            g_hash_table_unref(seen);

            /*
             * **A reserved name is not a form name.**  The loader refuses a
             * `.form` control that would take one (see `check_form_names`),
             * and this is the compiler's half of the same rule: a form built
             * in code, or a context that never runs the loader, must not have
             * `Config` compiled as a property and shadow the project's class.
             * The runtime names and the project's top-level names are both in
             * `reserved`; `bta_form_scope_reserved` answers the sentence.
             */
            for (guint i = 0; i < names->len; ) {
                const char *nm = g_ptr_array_index(names, i);

                if (g_hash_table_contains(g_form_scopes->reserved, nm) ||
                    bta_module_runtime_owns(ctx, nm))
                    g_ptr_array_remove_index(names, i);
                else
                    i++;
            }

            /* One that names nothing counts: its class has a form of its own,
             * and not its parent's names. */
            BtaForm *form = g_new0(BtaForm, 1);
            char    *stem = g_strndup(path, strlen(path) - strlen(".form"));

            form->names = names;
            form->path  = g_strdup(path);
            g_ptr_array_add(g_form_scopes->forms, form);

            /* Every form of the name is a candidate: the file being
             * compiled chooses between them. */
            form_scope_index(class_name, form);
            g_hash_table_replace(g_form_scopes->beside,
                                 g_canonicalize_filename(stem, NULL), form);
            g_free(stem);
        }
        JS_FreeCString(ctx, class_name);
    }
    JS_FreeValue(ctx, cls);
    JS_FreeValue(ctx, root);
}

static void form_scope_scan(JSContext *ctx, const char *dir, int depth)
{
    GDir *d = g_dir_open(dir, 0, NULL);

    if (!d)
        return;

    const char *name;
    while ((name = g_dir_read_name(d))) {
        if (name[0] == '.')
            continue;

        char *path = g_build_filename(dir, name, NULL);

        if (g_file_test(path, G_FILE_TEST_IS_DIR)) {
            if (depth < BTA_FORM_MAX_DEPTH)
                form_scope_scan(ctx, path, depth + 1);
        } else if (g_str_has_suffix(name, ".form")) {
            form_scope_read(ctx, path);
        }
        g_free(path);
    }
    g_dir_close(d);
}

/* Whether a `.form` has a `.js` of its name beside it: then it is that file's
 * class's, and never another's of the same name (`index_class_files`). */
static bool form_scope_owned(const BtaForm *form)
{
    char *stem  = g_strndup(form->path, strlen(form->path) - strlen(".form"));
    char *js    = g_strconcat(stem, ".js", NULL);
    bool  owned = g_file_test(js, G_FILE_TEST_EXISTS);

    g_free(js);
    g_free(stem);
    return owned;
}

/*
 * The form a class is built from, found the way `form_build` finds it: the one
 * beside its file, one that no other file owns, and then its parent's.
 */
static BtaForm *form_scope_of(const char *class_name, const char *filename)
{
    char    *name = g_strdup(class_name);
    char    *key  = form_scope_key(filename ? filename : "", name);
    BtaForm *form = NULL;

    /* A text that is no file (`Source.Check`, a method the debugger replaces: a
     * name in brackets) sits beside nothing: the class's name is all there is
     * to go by. */
    if (!filename || *filename == '<') {
        GPtrArray  *list = g_hash_table_lookup(g_form_scopes->by_class, name);
        const char *home = g_hash_table_lookup(g_form_scopes->home, name);

        if (list && list->len) {
            form = list->pdata[0];
        } else if (home) {
            g_free(key);
            key = g_strdup(home);
        }
    }

    for (int hops = 0; !form && key && hops < BTA_FORM_MAX_DEPTH; hops++) {
        GPtrArray *list = g_hash_table_lookup(g_form_scopes->by_class, name);

        form = g_hash_table_lookup(g_form_scopes->beside, key);
        for (guint i = 0; !form && list && i < list->len; i++)
            if (!form_scope_owned(list->pdata[i]))
                form = list->pdata[i];
        if (form)
            break;

        const FormHeritage *up = g_hash_table_lookup(g_form_scopes->heritage, key);
        char               *next = NULL;

        if (up && up->dir) {
            next = g_canonicalize_filename(up->super, up->dir);
        } else if (up) {
            /* A bare name is the file's own class or what one file exports. */
            char *dir = g_path_get_dirname(key);

            next = g_canonicalize_filename(up->super, dir);
            g_free(dir);
            if (!g_hash_table_contains(g_form_scopes->beside, next) &&
                !g_hash_table_contains(g_form_scopes->heritage, next)) {
                const char *home = g_hash_table_lookup(g_form_scopes->home, up->super);

                if (home) {
                    g_free(next);
                    next = g_strdup(home);
                }
            }
        }
        if (up) {
            g_free(name);
            name = g_strdup(up->super);
        }
        g_free(key);
        key = next;
    }
    g_free(key);
    g_free(name);
    return form;
}

/* The parser asks this, once per class, with the class name as written and the
 * file being compiled. */
static const char *const *form_scope_lookup(JSContext *ctx, JSAtom class_name,
                                            const char *filename,
                                            int *count, void *opaque)
{
    (void)opaque;
    *count = 0;
    if (!g_form_scopes)
        return NULL;

    const char *name = JS_AtomToCString(ctx, class_name);

    if (!name) {
        /* Out of memory leaves an exception where the parser is not expecting
         * one; the answer is "no scope", which is the old language. */
        JS_FreeValue(ctx, JS_GetException(ctx));
        return NULL;
    }

    BtaForm *chosen = form_scope_of(name, filename);

    JS_FreeCString(ctx, name);
    if (!chosen)
        return NULL;

    *count = chosen->names->len;
    return (const char *const *)chosen->names->pdata;
}

/* A one-class scope for one compile, on top of the project's.  The editor's
 * rename compiles the form's text under the names of the `.form` it is editing
 * -- which are not the project this process is running -- and asks the parser
 * where each bare name is. */
typedef struct {
    char  *class_name;
    char **names;
    int    count;
} FormScopeTemp;

static GPtrArray *g_form_scope_temps;   /* stack, last is current */

static void form_scope_temp_free(gpointer p)
{
    FormScopeTemp *t = p;
    int            i;

    g_free(t->class_name);
    for (i = 0; i < t->count; i++)
        g_free(t->names[i]);
    g_free(t->names);
    g_free(t);
}

static const char *const *form_scope_temp_lookup(JSContext *ctx, JSAtom class_name,
                                                 const char *filename,
                                                 int *count, void *opaque)
{
    if (g_form_scope_temps && g_form_scope_temps->len) {
        FormScopeTemp *t = g_ptr_array_index(g_form_scope_temps,
                                             g_form_scope_temps->len - 1);
        const char    *s = JS_AtomToCString(ctx, class_name);

        if (s) {
            bool same = !strcmp(s, t->class_name);

            JS_FreeCString(ctx, s);
            if (same) {
                *count = t->count;
                return (const char *const *)t->names;
            }
        }
    }
    return form_scope_lookup(ctx, class_name, filename, count, opaque);
}

void bta_form_scope_push(JSContext *ctx, const char *class_name,
                         const char *const *names, int count)
{
    FormScopeTemp *t = g_new0(FormScopeTemp, 1);
    int            i;

    t->class_name = g_strdup(class_name);
    t->count      = count > 0 ? count : 0;
    t->names      = g_new0(char *, t->count > 0 ? t->count : 1);
    for (i = 0; i < t->count; i++)
        t->names[i] = g_strdup(names[i]);

    if (!g_form_scope_temps)
        g_form_scope_temps = g_ptr_array_new_with_free_func(form_scope_temp_free);
    g_ptr_array_add(g_form_scope_temps, t);
    JS_SetFormScopeHandler(JS_GetRuntime(ctx), form_scope_temp_lookup, NULL);
}

void bta_form_scope_pop(JSContext *ctx)
{
    if (!g_form_scope_temps || !g_form_scope_temps->len)
        return;

    g_ptr_array_remove_index(g_form_scope_temps, g_form_scope_temps->len - 1);
    if (g_form_scope_temps->len)
        JS_SetFormScopeHandler(JS_GetRuntime(ctx), form_scope_temp_lookup, NULL);
    else
        JS_SetFormScopeHandler(JS_GetRuntime(ctx),
                               g_form_scopes ? form_scope_lookup : NULL, NULL);
}

#ifndef BTA_META_ONLY
/* One bare use, as the compiler saw it. */
typedef struct {
    char *name;
    int   line;
    int   column;
} FormUseRow;

typedef struct {
    GPtrArray *rows;
} FormUseSink;

static void form_use_row_free(gpointer p)
{
    FormUseRow *row = p;

    g_free(row->name);
    g_free(row);
}

static void form_use_collect(JSContext *ctx, void *opaque, JSAtom name,
                             int line, int column)
{
    FormUseSink *sink = opaque;
    const char  *s    = JS_AtomToCString(ctx, name);

    if (!s)
        return;

    FormUseRow *row = g_new0(FormUseRow, 1);

    row->name   = g_strdup(s);
    row->line   = line;
    row->column = column;
    g_ptr_array_add(sink->rows, row);
    JS_FreeCString(ctx, s);
}

/*
 * `Source.FormUses(text, class, names)`: where the compiler resolved a
 * bare name to the `.form`'s scope.
 *
 * The editor's rename cannot answer this with a pattern: a local, a parameter,
 * a static member, a constructor, a string and a comment all look like a name,
 * and only the compiler knows which ones are the control.  This compiles the
 * text under a **temporary** one-class scope -- the names the caller passes --
 * and the parser's use handler records every rewrite.
 */
JSValue bta_application_form_uses(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv)
{
    (void)this_val;

    if (argc < 2 || !JS_IsString(argv[0]) || !JS_IsString(argv[1]))
        return JS_ThrowTypeError(ctx,
            "Source.FormUses(text, class, names) needs the text and the class");

    const char *text = JS_ToCString(ctx, argv[0]);
    const char *cls  = JS_ToCString(ctx, argv[1]);
    if (!text || !cls) {
        JS_FreeCString(ctx, text);
        JS_FreeCString(ctx, cls);
        return JS_EXCEPTION;
    }

    GPtrArray *names = g_ptr_array_new_with_free_func(g_free);
    if (argc > 2 && JS_IsArray(argv[2])) {
        JSValue  lenv = JS_GetPropertyStr(ctx, argv[2], "length");
        uint32_t n    = 0;

        JS_ToUint32(ctx, &n, lenv);
        JS_FreeValue(ctx, lenv);
        for (uint32_t i = 0; i < n; i++) {
            JSValue     v = JS_GetPropertyUint32(ctx, argv[2], i);
            const char *s = JS_IsString(v) ? JS_ToCString(ctx, v) : NULL;

            if (s) {
                if (bta_is_identifier(s))
                    g_ptr_array_add(names, g_strdup(s));
                JS_FreeCString(ctx, s);
            }
            JS_FreeValue(ctx, v);
        }
    }

    FormUseSink sink = { g_ptr_array_new_with_free_func(form_use_row_free) };

    bta_form_scope_push(ctx, cls, (const char *const *)names->pdata,
                        names->len);
    JS_SetFormUseHandler(JS_GetRuntime(ctx), form_use_collect, &sink);
    bta_modules_checking(ctx, true);

    bool    is_module;
    JSValue compiled = bta_compile(ctx, text, strlen(text), "<form-uses>",
                                   &is_module);

    bta_modules_checking(ctx, false);
    JS_SetFormUseHandler(JS_GetRuntime(ctx), NULL, NULL);
    bta_form_scope_pop(ctx);

    if (JS_IsException(compiled))
        JS_FreeValue(ctx, JS_GetException(ctx));
    else
        JS_FreeUnevaluatedModule(ctx, compiled);

    JSValue out = JS_NewArray(ctx);

    for (guint i = 0; i < sink.rows->len; i++) {
        FormUseRow *row = g_ptr_array_index(sink.rows, i);
        JSValue     obj = JS_NewObject(ctx);

        JS_SetPropertyStr(ctx, obj, "Name", JS_NewString(ctx, row->name));
        JS_SetPropertyStr(ctx, obj, "Line", JS_NewInt32(ctx, row->line));
        JS_SetPropertyStr(ctx, obj, "Column", JS_NewInt32(ctx, row->column));
        JS_SetPropertyUint32(ctx, out, i, obj);
    }

    g_ptr_array_unref(sink.rows);
    g_ptr_array_unref(names);
    JS_FreeCString(ctx, text);
    JS_FreeCString(ctx, cls);
    return out;
}
#endif /* !BTA_META_ONLY */

void bta_form_scope_install(JSContext *ctx, const char *dir, GPtrArray *libs,
                            GPtrArray *sources)
{
    bta_form_scope_clear(ctx);

    g_form_scopes = g_new0(BtaFormScopes, 1);
    g_form_scopes->forms = g_ptr_array_new_with_free_func(form_scope_form_free);
    g_form_scopes->by_class =
        g_hash_table_new_full(g_str_hash, g_str_equal, g_free,
                              (GDestroyNotify)g_ptr_array_unref);
    g_form_scopes->beside =
        g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    g_form_scopes->heritage =
        g_hash_table_new_full(g_str_hash, g_str_equal, g_free, form_heritage_free);
    g_form_scopes->home =
        g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    g_form_scopes->read =
        g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    g_form_scopes->reserved =
        g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);

    /* The program's names first: the forms are filtered against them, and the
     * loader refuses a form that tries to take one.  `bta_symbols` runs with
     * `bta_modules_checking` up, so its compile does not leave a second
     * `Uses` row for a file the load compiles again. */
    for (guint i = 0; sources && i < sources->len; i++)
        g_hash_table_add(g_form_scopes->read,
                         g_canonicalize_filename(g_ptr_array_index(sources, i), NULL));
    for (guint i = 0; sources && i < sources->len; i++)
        form_scope_reserve(ctx, g_ptr_array_index(sources, i), dir);

    form_scope_scan(ctx, dir, 0);
    for (guint i = 0; libs && i < libs->len; i++)
        form_scope_scan(ctx, g_ptr_array_index(libs, i), 0);

    JS_SetFormScopeHandler(JS_GetRuntime(ctx), form_scope_lookup, NULL);
}

/* Why `name` cannot be a control of a `.form`, or NULL when it can.  The
 * loader calls it for every name a form declares, before building anything. */
const char *bta_form_scope_reserved(JSContext *ctx, const char *name)
{
    if (!name || !*name)
        return NULL;
    if (g_form_scopes) {
        const char *why = g_hash_table_lookup(g_form_scopes->reserved, name);

        if (why)
            return why;
    }
    if (bta_module_runtime_owns(ctx, name))
        return "a name of the runtime";
    return NULL;
}

void bta_form_scope_clear(JSContext *ctx)
{
    JS_SetFormScopeHandler(JS_GetRuntime(ctx), NULL, NULL);
    if (g_form_scope_temps) {
        g_ptr_array_unref(g_form_scope_temps);
        g_form_scope_temps = NULL;
    }
    if (g_form_scopes) {
        g_hash_table_unref(g_form_scopes->by_class);
        g_hash_table_unref(g_form_scopes->beside);
        g_hash_table_unref(g_form_scopes->heritage);
        g_hash_table_unref(g_form_scopes->home);
        g_hash_table_unref(g_form_scopes->read);
        g_hash_table_unref(g_form_scopes->reserved);
        g_ptr_array_unref(g_form_scopes->forms);
        g_free(g_form_scopes);
        g_form_scopes = NULL;
    }
}

/* --------------------------------------------------- where a class's file lives
 *
 * A project may organise its classes in directories, so <Class>.form is not
 * simply a file in the project root.  The tree is indexed once, by name: a
 * class declaration and a .form node both name a class and neither carries a
 * path, so the name is what there is to look up.  A `.record` file is the same
 * question with the other extension -- where the class's *shape* is declared --
 * which is why the walk and the lookup are shared and only the suffix changes.
 *
 * **The file beside the class comes first** (`class_file_beside`): two modules
 * may each export a `Stepper` with a Stepper.form next to it, and `import` is
 * how code says which.  By the name alone, the one picked was drawn with the
 * other's form -- in silence when one sat nearer the root.  The index is what
 * is left: a class whose file is somewhere else.
 *
 * There, two files with the same name are an error and not a choice, but only
 * when one of them is asked for: a project with an unused leftover somewhere
 * still runs.
 */

/* `<Name><suffix>` in the folder of the file the class is written in, or NULL
 * when there is none there. */
static char *class_file_beside(JSContext *ctx, JSValueConst ctor,
                               const char *class_name, const char *suffix)
{
    char *source = bta_class_source(ctx, ctor);
    if (!source)
        return NULL;

    char *dir  = g_path_get_dirname(source);
    char *base = g_strconcat(class_name, suffix, NULL);
    char *path = g_build_filename(dir, base, NULL);

    g_free(base);
    g_free(dir);
    g_free(source);
    if (!g_file_test(path, G_FILE_TEST_IS_REGULAR))
        g_clear_pointer(&path, g_free);
    return path;
}

typedef struct {
    char *path;    /* NULL once more than one file claims this name */
    int   depth;   /* how many directories below the project root it sits */
} ClassFile;

static void class_file_free(gpointer p)
{
    ClassFile *e = p;
    g_free(e->path);
    g_free(e);
}

/*
 * Takes ownership of `key`; `path` is copied.
 *
 * Nearer the root wins: a `Stepper.form` left in some folder does not stop the
 * one at the top from being the answer.
 *
 * Two files at the same depth is a genuine ambiguity: neither is "the" one.
 */
static void index_add(GHashTable *out, char *key, const char *path, int depth)
{
    ClassFile *have = g_hash_table_lookup(out, key);

    if (!have) {
        ClassFile *e = g_new0(ClassFile, 1);
        e->path  = g_strdup(path);
        e->depth = depth;
        g_hash_table_insert(out, key, e);
        return;
    }
    g_free(key);   /* the table keeps the key it already has */

    if (!have->path)
        return;                        /* already ambiguous; nothing wins */

    if (depth < have->depth) {
        g_free(have->path);
        have->path  = g_strdup(path);
        have->depth = depth;
    } else if (depth == have->depth) {
        g_clear_pointer(&have->path, g_free);
    }
}

/*
 * `suffix` is ".form" or ".record": one walk, one lookup, and the file a class
 * is built from and the file its shape is declared in cannot resolve
 * differently.
 */
static void index_class_files(GHashTable *out, const char *dir, int depth,
                              const char *suffix)
{
    GDir *d = g_dir_open(dir, 0, NULL);
    if (!d)
        return;

    const char *name;
    while ((name = g_dir_read_name(d))) {
        /* .git, .cache and whatever else a project keeps to itself. */
        if (name[0] == '.')
            continue;

        char *path = g_build_filename(dir, name, NULL);

        if (g_file_test(path, G_FILE_TEST_IS_DIR)) {
            index_class_files(out, path, depth + 1, suffix);
            g_free(path);
            continue;
        }
        if (!g_str_has_suffix(name, suffix)) {
            g_free(path);
            continue;
        }

        char *base = g_strndup(name, strlen(name) - strlen(suffix));

        /* With a `.js` of its name beside it, it is that file's class's, which
         * finds it there; answering it to another class of the name is how one
         * was drawn with the other's form. */
        char *js    = g_strconcat(base, ".js", NULL);
        char *owner = g_build_filename(dir, js, NULL);
        bool  owned = g_file_test(owner, G_FILE_TEST_EXISTS);
        g_free(owner);
        g_free(js);
        if (owned)
            g_free(base);
        else
            index_add(out, base, path, depth);
        g_free(path);
    }
    g_dir_close(d);
}

/*
 * The file, "" when the name is ambiguous, NULL when there is none.
 *
 * A miss is not believed until the index has been rebuilt: it means either a
 * class built entirely in code -- which is legal -- or a file that appeared
 * since, which is the normal state of affairs while an IDE is writing forms in
 * the same directory it is running from.  Walking a project costs far less than
 * a form that does not load.
 *
 * **What that costs, since the first half of the `or` never stops missing.** A
 * class built in code walks the whole project and every library on *every*
 * instantiation, so the price scales with the project rather than with the
 * program: a form of 200 such components is 7.3 ms in a six-file project and
 * **67.8 ms** in a three-hundred-file one, while the same form built from
 * runtime classes stays at 5.4 ms either way.  Measured, weighed, and left --
 * the argument above still wins at these sizes.  `AGENTS.md` carries the
 * numbers and what would reopen it, and `task_class_file` in `bta_task.c` makes
 * the same trade for a cheaper reason.
 *
 * A `.record` miss costs one walk per *class* and not per instantiation, since
 * `Record` prepares its fields once; `record_files_lookup` below makes the same
 * trade for that reason.
 */
static const ClassFile *form_path(BtaApp *app, const char *class_name)
{
    if (!app->forms) {
        app->forms = g_hash_table_new_full(g_str_hash, g_str_equal,
                                           g_free, class_file_free);
    } else {
        const ClassFile *hit = g_hash_table_lookup(app->forms, class_name);
        if (hit)
            return hit;
        g_hash_table_remove_all(app->forms);
    }

    /*
     * **A library's forms are indexed with the project's**, which is what lets a
     * library keep a form in another folder than its class.
     */
    index_class_files(app->forms, app->dir, 0, ".form");
    for (guint i = 0; app->libs && i < app->libs->len; i++)
        index_class_files(app->forms, g_ptr_array_index(app->libs, i), 0,
                          ".form");

    return g_hash_table_lookup(app->forms, class_name);
}

/* -------------------------------------------------------- where a .record lives */

/*
 * `Record.File(type)`, which the `.record` loader in `rad.js` is built on.
 *
 * It is its own index and not `app->forms` with another suffix: a `Task` worker
 * evaluates `rad.js` in a thread of its own, and the same question there must
 * not read a table the main thread is writing.  The hook is one C closure per
 * context -- `bta_record_init` builds it -- holding the directories it resolves
 * against and the index it builds lazily, freed with the closure.
 */
typedef struct {
    GPtrArray  *dirs;      /* the project first, then each library */
    GHashTable *by_name;   /* NULL until the first ask; rebuilt on a miss */
} RecordFiles;

static void record_files_free(gpointer p)
{
    RecordFiles *rf = p;

    if (rf->by_name)
        g_hash_table_unref(rf->by_name);
    g_ptr_array_unref(rf->dirs);
    g_free(rf);
}

static void record_files_rebuild(RecordFiles *rf)
{
    if (!rf->by_name)
        rf->by_name = g_hash_table_new_full(g_str_hash, g_str_equal,
                                            g_free, class_file_free);
    else
        g_hash_table_remove_all(rf->by_name);

    for (guint i = 0; i < rf->dirs->len; i++)
        index_class_files(rf->by_name, g_ptr_array_index(rf->dirs, i), 0,
                          ".record");
}

/*
 * The path of the class's `.record` file: "" when it is built in code, and a
 * refusal when more than one file claims the name.
 */
static const ClassFile *record_files_lookup(RecordFiles *rf, const char *name)
{
    if (!rf->by_name)
        record_files_rebuild(rf);
    else if (!g_hash_table_lookup(rf->by_name, name))
        record_files_rebuild(rf);   /* a file may have appeared since */

    return g_hash_table_lookup(rf->by_name, name);
}

static JSValue record_file_js(JSContext *ctx, JSValueConst this_val, int argc,
                              JSValueConst *argv, int magic, void *opaque)
{
    RecordFiles *rf = opaque;

    if (argc < 2 || !JS_IsString(argv[0]))
        return JS_ThrowTypeError(ctx, "the record-file lookup needs a class and "
                                      "its name");

    const char *name = JS_ToCString(ctx, argv[0]);
    if (!name)
        return JS_EXCEPTION;

    char *beside = class_file_beside(ctx, argv[1], name, ".record");
    if (beside) {
        JSValue out = JS_NewString(ctx, beside);
        g_free(beside);
        JS_FreeCString(ctx, name);
        return out;
    }

    const ClassFile *found = record_files_lookup(rf, name);

    if (!found) {
        JS_FreeCString(ctx, name);
        return JS_NewString(ctx, "");
    }
    if (!found->path) {
        JSValue e = JS_ThrowPlainError(ctx, "more than one %s.record in the project",
                                       name);
        JS_FreeCString(ctx, name);
        return e;
    }

    JSValue out = JS_NewString(ctx, found->path);
    JS_FreeCString(ctx, name);
    return out;
}

/*
 * The hook `Record.File` is written on, installed before `rad.js` runs --
 * which captures it and deletes the name with the rest of the scaffolding
 * (`bta_close_hatches`).  `dirs` is copied, so a worker may hand over arrays
 * that outlive this call.
 */
void bta_record_init(JSContext *ctx, JSValueConst global, const char *dir,
                     GPtrArray *libs)
{
    RecordFiles *rf = g_new0(RecordFiles, 1);
    rf->dirs = g_ptr_array_new_with_free_func(g_free);
    g_ptr_array_add(rf->dirs, g_strdup(dir));
    for (guint i = 0; libs && i < libs->len; i++)
        g_ptr_array_add(rf->dirs, g_strdup(g_ptr_array_index(libs, i)));

    JSValue fn = JS_NewCClosure(ctx, record_file_js, "recordFile",
                                record_files_free, 2, 0, rf);
    JS_SetPropertyStr(ctx, global, "recordFile", fn);
}

/* -------------------------------------------------------------------- entry */

#ifndef BTA_HEADLESS
/*
 * **A `.form` cannot take a name the program already publishes.**  A control
 * named `Config` in a form next to a `class Config` would shadow the class for
 * every bare use in the form's methods -- `Config.All()` would compile to
 * `<form>.Config.All()` -- and the failure would be at runtime, far from the
 * `.form`.  The plan's precedence table says the file-level declaration wins;
 * the loud half of that rule is this refusal, before anything is built.
 *
 * The names a form declares are `form_names_each`'s: controls, parts, menu
 * items and actions.  A control made in code is a property and never
 * reaches here, which is the distinction the plan draws between a declared
 * name and a variable.
 */
static bool check_name(JSContext *ctx, const char *name, FormNameKind kind,
                       void *data)
{
    const char *why = bta_form_scope_reserved(ctx, name);

    if (!why)
        return true;
    JS_ThrowPlainError(ctx, "%s: '%s' is also %s: rename the %s",
                       (const char *)data, name, why,
                       kind == NAMES_MENU   ? "menu item" :
                       kind == NAMES_ACTION ? "action" : "control");
    return false;
}

static int check_form_names(JSContext *ctx, JSValueConst root, const char *path)
{
    return form_names_each(ctx, root, check_name, (void *)path) ? 0 : -1;
}

/*
 * The `.form` a class is built from: 1 with `*path`, 0 when there is none, -1
 * with an exception.
 *
 * **Its own, or else the nearest its parents have.**  A class inherits the
 * methods that use the controls, so it inherits the controls; one of its own
 * replaces the parent's whole.  A `.record` always went this way, through the
 * fields of the class above.
 */
static int form_of_class(JSContext *ctx, BtaApp *app, JSValueConst ctor,
                         const char *class_name, char **path)
{
    JSValue at   = JS_DupValue(ctx, ctor);
    char   *name = g_strdup(class_name);
    int     got  = 0;

    /* The two the runtime has are where the chain of the program's ends. */
    while (name && strcmp(name, "Form") && strcmp(name, "Component")) {
        /* A class with no name has no file, and may still extend one that has. */
        if (*name) {
            *path = class_file_beside(ctx, at, name, ".form");
            if (*path) {
                got = 1;
                break;
            }

            const ClassFile *found = form_path(app, name);
            if (found && !found->path) {
                JS_ThrowPlainError(ctx, "more than one %s.form in the project",
                                   name);
                got = -1;
                break;
            }
            if (found) {
                *path = g_strdup(found->path);
                got   = 1;
                break;
            }
        }

        JSValue up = JS_GetPrototype(ctx, at);
        JS_FreeValue(ctx, at);
        at = up;
        g_free(name);
        name = NULL;
        if (JS_IsException(at)) {
            got = -1;
            break;
        }
        if (!JS_IsObject(at))
            break;

        JSValue     nv = JS_GetPropertyStr(ctx, at, "name");
        const char *s  = JS_IsException(nv) ? NULL : JS_ToCString(ctx, nv);
        name = s ? g_strdup(s) : NULL;
        JS_FreeCString(ctx, s);
        JS_FreeValue(ctx, nv);
        if (!name)
            got = -1;
    }
    g_free(name);
    JS_FreeValue(ctx, at);
    return got;
}

/*
 * **Every control of a `.form` has a name, and one the file left without is
 * given one**: its class and the first number free -- `Separator1` -- which is
 * the name the IDE writes when it opens that file (`FormFiles.nameUnnamed`), so
 * the two are changed together.
 *
 * Free is: no node of the file has it, nothing the program publishes does
 * (`check_name`), the form has no member of that name, and no method is already
 * a handler for it, which is there for a control made in code.
 */
typedef struct {
    GHashTable *names;      /* what the file declares */
    GPtrArray  *members;    /* every member of the form and its classes */
} TakenNames;

static bool taken_note(JSContext *ctx, const char *name, FormNameKind kind,
                       void *data)
{
    (void)ctx;
    (void)kind;
    g_hash_table_add(((TakenNames *)data)->names, g_strdup(name));
    return true;
}

static bool taken_members(JSContext *ctx, JSValueConst form_obj, GPtrArray *into)
{
    JSValue at = JS_DupValue(ctx, form_obj);
    bool    ok = true;

    while (ok && JS_IsObject(at)) {
        JSPropertyEnum *tab = NULL;
        uint32_t        n   = 0;

        ok = JS_GetOwnPropertyNames(ctx, &tab, &n, at, JS_GPN_STRING_MASK) >= 0;
        for (uint32_t i = 0; ok && i < n; i++) {
            const char *s = JS_AtomToCString(ctx, tab[i].atom);

            ok = s != NULL;
            if (s)
                g_ptr_array_add(into, g_strdup(s));
            JS_FreeCString(ctx, s);
        }
        JS_FreePropertyEnum(ctx, tab, n);

        JSValue up = JS_GetPrototype(ctx, at);
        JS_FreeValue(ctx, at);
        at = up;
    }
    if (JS_IsException(at))
        ok = false;
    JS_FreeValue(ctx, at);
    return ok;
}

static bool name_is_taken(JSContext *ctx, const TakenNames *taken, const char *name)
{
    size_t len = strlen(name);

    if (g_hash_table_contains(taken->names, name) ||
        bta_form_scope_reserved(ctx, name))
        return true;
    for (guint i = 0; i < taken->members->len; i++) {
        const char *m = taken->members->pdata[i];

        /* `Btn_Ok_Click` is `Btn_Ok`'s and not `Btn`'s. */
        if (!strncmp(m, name, len) &&
            (!m[len] || (m[len] == '_' && m[len + 1] && !strchr(m + len + 1, '_'))))
            return true;
    }
    return false;
}

static bool name_the_nameless(JSContext *ctx, JSValueConst form_obj,
                              JSValueConst root, JSValueConst owner,
                              TakenNames *taken, int depth)
{
    JSValue  list = JS_GetPropertyStr(ctx, owner, "children");
    uint32_t n    = 0;
    bool     ok   = !JS_IsException(list);

    /* A shape that is wrong is refused where the control is built. */
    if (ok && depth <= BTA_FORM_MAX_DEPTH && JS_IsArray(list)) {
        JSValue lenv = JS_GetPropertyStr(ctx, list, "length");
        JS_ToUint32(ctx, &n, lenv);
        JS_FreeValue(ctx, lenv);
    }
    for (uint32_t i = 0; ok && i < n; i++) {
        JSValue node = JS_GetPropertyUint32(ctx, list, i);

        if (is_json_object(node)) {
            char *name = spec_string(ctx, node, "name");
            char *type = spec_string(ctx, node, "type");

            if ((!name || !*name) && type && bta_is_identifier(type)) {
                /* Read for the first one: most files have none. */
                if (!taken->names) {
                    taken->names   = g_hash_table_new_full(g_str_hash, g_str_equal,
                                                           g_free, NULL);
                    taken->members = g_ptr_array_new_with_free_func(g_free);
                    ok = form_names_each(ctx, root, taken_note, taken) &&
                         taken_members(ctx, form_obj, taken->members);
                }
                g_free(name);
                name = NULL;
                for (unsigned k = 1; ok && !name; k++) {
                    name = g_strdup_printf("%s%u", type, k);
                    if (name_is_taken(ctx, taken, name))
                        g_clear_pointer(&name, g_free);
                }
                if (ok) {
                    g_hash_table_add(taken->names, g_strdup(name));
                    ok = JS_SetPropertyStr(ctx, node, "name",
                                           JS_NewString(ctx, name)) >= 0;
                }
            }
            g_free(name);
            g_free(type);
            ok = ok && name_the_nameless(ctx, form_obj, root, node, taken, depth + 1);
        }
        JS_FreeValue(ctx, node);
    }
    JS_FreeValue(ctx, list);
    return ok;
}

/* The body, wrapped below by the profiler's span. */
static int form_build(JSContext *ctx, JSValueConst form_obj,
                      JSValueConst ctor, const char *class_name)
{
    BtaApp *app = bta_current_app();
    if (!app)
        return 0;

    char *path = NULL;
    int   found = form_of_class(ctx, app, ctor, class_name, &path);

    /* A form with no .form file is legal: it is simply built in code. */
    if (found <= 0)
        return found;

    size_t len;
    char  *src = bta_read_file(path, &len);
    if (!src) {
        bta_throw_text(ctx, "cannot read %s", path);
        g_free(path);
        return -1;
    }

    JSValue root = JS_ParseJSON(ctx, src, len, path);
    g_free(src);
    if (JS_IsException(root)) {
        g_free(path);
        return -1;
    }

    /*
     * The file is an object or it is not a `.form`. Everything below reads keys
     * off it, and a `null` or a list used to answer "no properties, no
     * children" and load an empty window -- a truncated save, a file of the
     * wrong kind, and nothing said.
     */
    if (!is_json_object(root)) {
        JS_ThrowTypeError(ctx, "%s: a .form is a JSON object", path);
        JS_FreeValue(ctx, root);
        g_free(path);
        return -1;
    }

    if (check_form_names(ctx, root, path) < 0) {
        JS_FreeValue(ctx, root);
        g_free(path);
        return -1;
    }

    TakenNames taken = { NULL, NULL };
    bool       named = name_the_nameless(ctx, form_obj, root, root, &taken, 1);

    if (taken.names) {
        g_hash_table_unref(taken.names);
        g_ptr_array_unref(taken.members);
    }
    if (!named) {
        JS_FreeValue(ctx, root);
        g_free(path);
        return -1;
    }

    int rc = -1;
    /* Exact, because a component with a `.form` of its own nests one of these
     * inside another and only the outermost may rebuild. */
    bool held = false;
    BtaWidget *w = bta_widget_of(form_obj);
    if (!w) {
        JS_ThrowPlainError(ctx, "%s: not a form", class_name);
        goto out;
    }

    held = true;
    w->loading++;

    JSValue props = JS_GetPropertyStr(ctx, root, "properties");
    /* The form's own properties, before its children: a form has no class row
     * with a deferred property, and its children are the window's controls. */
    if (shape_of(ctx, props, class_name, "properties", false) < 0) {
        JS_FreeValue(ctx, props);
        rc = -1;
        goto out;
    }
    rc = apply_properties(ctx, form_obj, props, class_name, NULL, false);
    JS_FreeValue(ctx, props);
    if (rc < 0)
        goto out;

    /* Commands first: a menu item and a control may both name one, and a name
     * that is not there is refused where it is written. */
    JSValue actions = JS_GetPropertyStr(ctx, root, "actions");
    if (shape_of(ctx, actions, class_name, "actions", true) < 0) {
        JS_FreeValue(ctx, actions);
        rc = -1;
        goto out;
    }
    rc = bta_actions_build(ctx, form_obj, w, actions);
    JS_FreeValue(ctx, actions);
    if (rc < 0)
        goto out;

    /* Menus before children: the bar takes its place at the top of the window
     * and the slot keeps whatever room is left. */
    JSValue menus = JS_GetPropertyStr(ctx, root, "menus");
    if (shape_of(ctx, menus, class_name, "menus", true) < 0) {
        JS_FreeValue(ctx, menus);
        rc = -1;
        goto out;
    }
    rc = bta_menus_build(ctx, form_obj, w, menus);
    JS_FreeValue(ctx, menus);
    if (rc < 0)
        goto out;

    JSValue kids = JS_GetPropertyStr(ctx, root, "children");
    if (shape_of(ctx, kids, class_name, "children", true) < 0) {
        JS_FreeValue(ctx, kids);
        rc = -1;
        goto out;
    }
    if (!JS_IsUndefined(kids) && !JS_IsNull(kids))
        rc = build_children(ctx, form_obj, w, kids, 1);
    JS_FreeValue(ctx, kids);

    /* Every control is built: a caption's `For` that named a sibling declared
     * after it can now find it. */
    if (rc >= 0)
        bta_labels_resolve(ctx, form_obj, w);

    /* ...and the parts, which have no rectangle and are the prelude's. */
    if (rc >= 0)
        rc = build_parts(ctx, form_obj, root);

    /*
     * The size the file drew against, before any code can have changed it.
     *
     * This is the moment it is knowable and the only one: the properties have
     * been applied, so `w`/`h` are what the `.form` said, and `Form_Open` has
     * not run yet -- so an application restoring a remembered window size has
     * not yet overwritten them. Every coordinate in this file was measured
     * against these two numbers, whatever size the window is later shown at.
     */
    w->drawn_w = w->w;
    w->drawn_h = w->h;

out:
    if (held) {
        w->loading--;
    }
    JS_FreeValue(ctx, root);
    g_free(path);
    return rc;
}

int bta_form_build(JSContext *ctx, JSValueConst form_obj, JSValueConst ctor,
                   const char *class_name)
{
    int64_t prof = bta_profile_begin();
    int     rc   = form_build(ctx, form_obj, ctor, class_name);

    /* The class name is the message and not the mark's name, which is fixed:
     * which form cost what is what a capture of a project is read for. */
    if (prof)
        bta_profile_end(prof, "Bintana", "Form", class_name);
    return rc;
}

#endif
