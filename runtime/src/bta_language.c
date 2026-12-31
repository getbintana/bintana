/*
 * The language a Bintana program is written in, which every host shares.
 *
 * A context is made by `bta_new_context` and finished by `bta_close_hatches`,
 * and those two -- with the table of names taken away -- are what make the
 * language *this* one rather than quickjs-ng's. They used to live in
 * `bta_runtime.c`, which is the graphical host, and the console host made a
 * context of its own: a `main` run by `bintana` then had `Object.keys`, `eval`
 * and `globalThis` while the same project under `bintana-gui` did not, and a
 * `ReferenceError` for `setTimeout` named no replacement. One file, linked by
 * both hosts and by a `Task` worker in either, is what keeps them one
 * language.
 */
#include "bta.h"
#include "bta_option_keys.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef BTA_META_ONLY
static JSValue js_refuse_options(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv);
static void    options_learn_prelude(JSContext *ctx);
#endif

/*
 * **The names this language took away, and what to write instead.**
 *
 * It used to be a list of names and a paragraph of prose above it, which meant
 * the whole of what a beginner got out of typing `setTimeout` was
 * `ReferenceError: setTimeout is not defined` -- while the replacement was
 * written out in full, a screen away in a comment nobody opens. `rad.js` already
 * refuses `localeCompare` by name, naming `Locale.Compare` in the sentence, and
 * the QuickJS patch in `vendor/` makes a refused property say which property it
 * was. This is the same bargain for the names themselves, and the same bargain
 * `close_hatches` was already paying for at the other end: the *deletion* has to
 * be refused out loud because the silent version is the expensive one.
 *
 * **One table, read by two.** `bta_close_hatches` deletes from it and
 * `Runtime.Replacements` publishes it, so a name that is taken and a name
 * that says what to use instead cannot disagree -- there is no second list to
 * keep in step, which is the whole of why this is a table and not a list plus a
 * getter with the same entries typed again.
 *
 * A `""` replacement is deliberate and says something: **there is no word for
 * that thing in this language**, which is more use to a reader than being
 * pointed at a neighbour that does a different job. Every entry that has a
 * replacement has one that exists -- `Timer` and `Stopwatch` are in `rad.js`,
 * `Namespace` and `Source.Check` and `Regex` are installed here -- and no entry
 * points at a thing this runtime has never heard of.
 */
/* A name that was taken away, and the sentence that says what to use instead.
 * The two halves are one row because the deletion and the sentence must not be
 * able to disagree: `bta_close_hatches` walks this, `reference_hint` reads it
 * when the engine reports a `ReferenceError`, and `Runtime.Replacements`
 * hands it out. */
typedef struct { const char *name; const char *use; } BtaReplacement;

/* The globals, and the raw scheduling primitives with them. */
static const BtaReplacement bta_replacements[] = {
    { "eval",  "Source.Check(text) answers whether text would compile" },
    { "Function", "" },     /* the other way to turn a string into code */
    { "globalThis", "Namespace(\"Name\") publishes into the global scope" },
    { "Reflect", "" },      /* metaprogramming this language has no use for */
    { "Symbol", "" },       /* see the note in bta_close_hatches: no replacement
                             * can be reached without the name it needs */
    { "RegExp", "Regex(text, [options]) builds a pattern out of a string" },
    /* Timer is the published way to schedule: it has a name, a switch and hands
     * itself back, and these are the same thing said worse.  rad.js built Timer
     * out of them and holds what it needs. */
    { "setTimeout",    "Timer.After(delay, tick) — the delay comes first" },
    { "setInterval",   "Timer.Every(delay, tick) — the delay comes first" },
    { "clearTimeout",  "Timer.Stop()" },
    { "clearInterval", "Timer.Stop()" },
    /* And the forward-only clock, for the same reason one step further: a
     * reading of it is meaningless alone, so Stopwatch is not a convenience over
     * it but the only shape in which it says anything. */
    { "monotonic", "new Stopwatch().Start(), and .Elapsed for the answer" },
    /*
     * queueMicrotask goes with setTimeout and for the same sentence: it is
     * scheduling with no name of ours, no switch and no handle.  It does work --
     * bta_drain_jobs runs the queue after every event handler, and it was
     * measured running -- which is exactly what made it worth removing rather
     * than leaving: a second way to defer, undocumented, that nothing in this
     * tree ever asked for.  `Timer.After(0, fn)` is the published word, and the
     * day a program needs *before the next frame* rather than *on the next turn*
     * it gets a name instead of this one.
     */
    { "queueMicrotask", "Timer.After(0, tick) — the delay comes first" },
    /*
     * Annex B, and not even that any more: `escape` is a URL encoding no
     * standard recommends, with no caller anywhere here.  `Text.EscapeMarkup` is markup
     * and `Http` builds its own query strings, so the name is free to mislead and
     * nothing else.
     */
    /* The bare line writer this runtime started with, from before there was a
     * Console to put it in. A line of output is a member of the terminal it
     * goes to, beside the rest of what talks to that terminal. */
    { "print", "Console.WriteLine(...values) -- Console.Write leaves the line open" },
    /* The runtime's version was the one global in capitals with a prefix; it
     * is read beside the project's `Application.Version`, so it is there. */
    { "BTA_VERSION", "Runtime.Version" },
    /*
     * **What a hand trained on the browser or on Node types first**, none of
     * which this language has. They were refused already -- never installed,
     * or taken away above -- but with *is not defined* and nothing else, the
     * silence `print` had before it got its row. A row here does not take
     * anything away that was there; it gives the refusal its sentence, and
     * `bintana check` the same one. `""` where there is no honest neighbour.
     */
    { "Promise", "a callback: every verb that waits takes onDone (and onError) -- Timer.After(0, fn) for the next turn" },
    { "console", "Console.WriteLine for the program's output, Logger.Info/Warning/Error for its diagnosis" },
    { "fetch",   "Http.Get(url, onDone, onError) -- Http.GetWait(url) in a console tool" },
    { "XMLHttpRequest", "Http.Get(url, onDone, onError)" },
    { "atob",    "Bytes.FromBase64(text).ToText()" },
    { "btoa",    "new Bytes(text).ToBase64()" },
    { "performance", "new Stopwatch().Start(), and .Elapsed for the milliseconds" },
    { "require", "export what another file needs and use it by its bare name; a library is named in project.btp's uses" },
    { "process", "Application.Arguments, Environment.Get(name), Application.Quit(code)" },
    { "window",  "a Form -- there is no web page here" },
    { "document", "a Form and its controls -- there is no web page here" },
    { "navigator", "Environment and Locale" },
    { "alert",   "Message.Info(text)" },
    { "localStorage", "Settings.Get(key, fallback) and Settings.Set(key, value)" },
    { "setImmediate", "Timer.After(0, tick)" },
    { "structuredClone", "a Record's Clone(), or JSON.parse(JSON.stringify(value)) for plain data" },
    { "ArrayBuffer", "Bytes" },
    { "DataView", "Bytes -- At(index) reads one byte" },
    { "Uint8Array", "Bytes" },
    { "Uint8ClampedArray", "Bytes" },
    { "Int8Array", "" },
    { "Uint16Array", "" },
    { "Int16Array", "" },
    { "Uint32Array", "" },
    { "Int32Array", "" },
    { "Float32Array", "" },
    { "Float64Array", "" },
    { "BigInt64Array", "" },
    { "BigUint64Array", "" },
    { "SharedArrayBuffer", "a Task's messages are copies; Lock.Hold(name, fn) for taking turns" },
    { "Atomics", "Lock.Hold(name, fn)" },
    { "Proxy", "" },
    { "WeakRef", "" },
    { "FinalizationRegistry", "" },
    { "TextEncoder", "new Bytes(text) -- its UTF-8" },
    { "TextDecoder", "bytes.ToText()" },
    { "escape",   "" },
    { "unescape", "" },
    /*
     * **The global number readers, which answer for text they converted
     * first**: `isNaN("x")` is true and `isFinite(" ")` is true, while
     * `Number.isNaN` and `Number.isFinite` answer about the value they are
     * given. `parseInt` and `parseFloat` are the very functions
     * `Number.parseInt` and `Number.parseFloat` are (the engine installs one
     * object under both names), so those two rows buy one spelling rather than
     * a different answer.
     */
    { "isNaN",      "Number.isNaN(value) -- it does not convert text first" },
    { "isFinite",   "Number.isFinite(value) -- it does not convert text first" },
    { "parseInt",   "Number.parseInt(text, [radix])" },
    { "parseFloat", "Number.parseFloat(text)" },
    /*
     * What `using` disposes through. The parser refuses `using` (fork patch
     * 28): nothing the runtime hands out is disposable, and with `Symbol` gone a
     * program cannot make anything that is -- `using r = port` answered *value
     * is not disposable*. A resource is closed with its `Close()`.
     */
    { "DisposableStack",      "" },
    { "AsyncDisposableStack", "" },
    { "SuppressedError",      "" },
    /*
     * Percent-encoding, under this runtime's name (`Uri`, in rad.js, which
     * captured the engine's two before this). `encodeURI` encodes a whole
     * address and leaves `&`, `=` and `?` alone, which a value must not; an
     * address is built from parts, each encoded, so it has no counterpart.
     */
    { "encodeURIComponent", "Uri.Encode(text)" },
    { "decodeURIComponent", "Uri.Decode(text)" },
    { "encodeURI",          "Uri.Encode(text), on each part of the address" },
    { "decodeURI",          "Uri.Decode(text)" },
};

/*
 * What `Object` gave up, keyed as `Object.name` so the two tables cannot collide
 * on a bare word -- `keys` on its own would say nothing about which object it
 * went from.
 *
 * **Only the ones a person plausibly reaches for.** The rest of the statics are
 * in `bta_close_hatches`' own list with the reasoning; a row saying `""` for
 * every one of them would be a list of names nobody wanted rather than a
 * sentence anybody used. `Object.assign` is here because it is the first thing a
 * JavaScript-trained hand types in this language -- and its absence has cost this
 * repository a silent bug of its own (`examples/clients` built an object with it
 * and the `TypeError` landed in a dialog, on a headless run, with nothing on the
 * terminal).
 */
static const BtaReplacement bta_object_replacements[] = {
    { "Object.keys",     "Dictionary.Keys(bag)" },
    { "Object.values",   "Dictionary.Values(bag)" },
    { "Object.entries",  "Dictionary.Entries(bag), as [{ Key, Value }, …]" },
    { "Object.hasOwn",   "Dictionary.Has(bag, key)" },
    { "Object.fromEntries", "a Map, which Dictionary reads the same way" },
    { "Object.assign",   "{ ...a, ...b }" },
    { "Object.defineProperty", "a get/set pair declared in a class" },
    /* Nothing in this language can be locked, and saying so is the answer:
     * the one object every other inherits from, `Object.prototype`, is closed
     * by the runtime before a project's first line (`bta_close_hatches`). */
    { "Object.freeze",            "" },
    { "Object.seal",              "" },
    { "Object.preventExtensions", "" },
    { "Object.isFrozen",          "" },
    { "Object.isSealed",          "" },
    { "Object.isExtensible",      "" },
    /* And one of `Array`'s, deleted beside them for its own reason (see
     * `bta_close_hatches`): it waits on a promise. */
    { "Array.fromAsync",          "Array.from(items) -- nothing here waits on a promise" },
};

/*
 * **What `Object.prototype` gave up**, which every plain object carried.
 * Matched on the member alone, since the receiver is whatever bag the program
 * named, and published as `Object.prototype.<member>`.
 *
 * `toString` and `valueOf` stay: they are how a value becomes text or a number
 * at all. `constructor` stays: a class's instances read their own class there
 * (the serialiser, the property grid), and a plain object's answer is `Object`,
 * which is true. `toLocaleString` stays as a refusal, with the rest of its
 * family in `rad.js`.
 */
static const BtaReplacement bta_prototype_replacements[] = {
    { "hasOwnProperty",       "Dictionary.Has(bag, key)" },
    { "isPrototypeOf",        "value instanceof Class" },
    { "propertyIsEnumerable", "" },
};

/*
 * **Members this runtime renamed**, keyed `Owner.Member` like the `Object` rows,
 * and what they are called now.
 *
 * A rename with no trace costs whoever had the old name an afternoon: the
 * engine says `Text has no function Escape`, which is true and says nothing
 * about `EscapeMarkup`. These rows are published with the rest by
 * `Runtime.Replacements`, so `bintana check` names the new spelling before
 * a run, and `bta_member_replacement_for` lets the error report name it after
 * one. The old member is **gone**, not kept as an alias: two names for one verb
 * is what the renames were for removing.
 *
 * The 2026-12-01 audit is where these came from; `CHANGELOG.md` says why each.
 * `Toast.Error` is an instance's member -- `Toast.New(text).Error()` -- so the
 * engine has no receiver name to put in front of it, and the row is read by the
 * member alone (see `bta_member_replacement_for`).
 */
static const BtaReplacement bta_renamed_members[] = {
    { "Text.Escape",  "Text.EscapeMarkup(text)" },
    { "Text.Size",    "Text.Measure(text, [font], [options])" },
    { "Csv.Format",   "Csv.Stringify(rows, [options])" },
    { "Csv.Load",     "File.LoadCsv(path, [options])" },
    { "Csv.Save",     "File.SaveCsv(path, rows, [options])" },
    { "File.Open",    "Desktop.OpenFile(path)" },
    { "Desktop.Shortcut.Write",  "Desktop.Shortcut.Install(id, entry)" },
    { "Desktop.Shortcut.Remove", "Desktop.Shortcut.Uninstall(id)" },
    { "Toast.Error",  "AsError(), on the toast: Toast.New(text).AsError()" },
    /* Not renamed but done: the runtime closes `Object.prototype` itself,
     * before any project or library runs, so there is nothing left to ask. */
    { "Application.ProtectPrototype", "" },
    /*
     * The second audit's renames (2026-12-01): a name that says what it
     * answers. `BaseName` is a base name *with* its extension everywhere else
     * (POSIX, Node, .NET's GetFileName), and `File.Directory` read beside the
     * `Directory` global as if it were one. `Locale.Matches` answered a
     * boolean where `Regex.Matches` answers a list. `Task.Max` read with no
     * argument and wrote with one; a state is a property.
     */
    { "File.BaseName",  "Path.Stem(path)" },
    { "File.Directory", "Path.Parent(path)" },
    { "Locale.Matches", "Locale.Contains(text, needle)" },
    { "Task.Max",       "Task.Limit, a property: Task.Limit = 4" },
    /* A conversion is `To…` (`Bytes.ToText`, `ToHex`); an instance's member,
     * so read by the member alone, like `Toast.Error`. */
    { "Decimal.Number", "ToNumber(), on the decimal: d.ToNumber()" },
    /* The four choosers as the desktop names them. */
    { "Dialog.SelectFolder", "Dialog.OpenFolder(title, [options], callback)" },
    /* It builds the line after `Exec=` and runs nothing. */
    { "Desktop.Entries.Exec", "Desktop.Entries.ExecLine(argv)" },
    /* The arithmetic on a path asks nothing of the disk, and has its own
     * global, as .NET's `System.IO.Path` beside `File` and `Directory`. */
    { "File.Join",        "Path.Join(...parts)" },
    { "File.Name",        "Path.Name(path)" },
    { "File.Parent",      "Path.Parent(path)" },
    { "File.Stem",        "Path.Stem(path)" },
    { "File.Extension",   "Path.Extension(path)" },
    { "File.Absolute",    "Path.Absolute(path)" },
    { "File.Relative",    "Path.Relative(path, root)" },
    { "File.Within",      "Path.Within(path, root)" },
    { "File.IsAbsolute",  "Path.IsAbsolute(path)" },
    { "File.IsExtension", "Path.IsExtension(path, ext)" },
    /* What the compiler answers about a text, and what the runtime answers
     * about itself, are neither of them the program: `Application` keeps the
     * program's identity, folders, forms and desktop. */
    { "Application.CheckSource",    "Source.Check(text, [class], [names])" },
    { "Application.Symbols",        "Source.Symbols(text)" },
    { "Application.FreeNames",      "Source.FreeNames(text)" },
    { "Application.FormUses",       "Source.FormUses(text, class, names)" },
    { "Application.RuntimeVersion", "Runtime.Version" },
    { "Application.Globals",        "Runtime.Globals()" },
    { "Application.Parts",          "Runtime.Parts()" },
    { "Application.Replacements",   "Runtime.Replacements()" },
    { "Application.Libraries",      "Runtime.Libraries([project])" },
    { "Application.LibraryPath",    "Runtime.LibraryPath(name, [project])" },
    { "Application.Uses",           "Runtime.Uses([project])" },
};

/*
 * **Properties this runtime renamed**, which a row alone cannot catch: a call
 * to a member that is gone throws and the error report reads the row, but a
 * *read* of one is `undefined`, and `if (port.IsOpen)` is then false for ever
 * with nothing said. So each of these leaves a refusal on the prototype under
 * the old name (`bta_retire_properties`): one native function as both getter
 * and setter, which throws this row's sentence on a read or an assignment.
 *
 * **Getter and setter being the same function is the mark**, and nothing else
 * has it -- an ordinary accessor's two halves are two functions. Whatever
 * lists what a class has (`Widget.Members`, `Member`, `PropertyNames`, the
 * serialiser's walk in forms.js) skips a pair that is one function
 * (`bta_is_retired_accessor`), so a refusal is never offered, documented,
 * designed or saved. Published by `Runtime.Replacements` as
 * `Owner.Old`, the same key a method's row has.
 *
 * `IsOpen` is the one word for "this resource is open now", as .NET and a
 * `SerialPort` say it: a property called `Open` beside methods called
 * `Open()`, and a `WebSocket`'s `Opened` -- which reads as *was opened* -- were
 * the other two spellings. `ColumnSpan` sat beside
 * `GridRowSpan` and `GridColumn`.
 */
typedef struct { const char *owner, *old, *use; } BtaRenamedProperty;

static const BtaRenamedProperty bta_renamed_properties[] = {
    { "Connection",     "Open",       "Connection.IsOpen" },
    { "OdbcConnection", "Open",       "OdbcConnection.IsOpen" },
    { "PdfDocument",    "Open",       "PdfDocument.IsOpen" },
    { "Key",            "Open",       "Key.IsOpen" },
    { "WebSocket",      "Opened",     "WebSocket.IsOpen" },
    { "Widget",         "ColumnSpan", "Widget.GridColumnSpan" },
    /* Not a class: the global object, which each host retires it on. */
    { "Application",    "RuntimeVersion", "Runtime.Version" },
};

static JSValue retired_property(JSContext *ctx, JSValueConst this_val,
                                int argc, JSValueConst *argv, int magic)
{
    (void)this_val; (void)argc; (void)argv;
    const BtaRenamedProperty *r = &bta_renamed_properties[magic];
    return JS_ThrowTypeError(ctx, "%s.%s is not part of this language: use %s",
                             r->owner, r->old, r->use);
}

/* Leave the refusal of every renamed property of `owner` on its prototype.
 * Called by each class beside `JS_SetClassProto`, so a class a host does not
 * build gets nothing, and a module loaded later brings its own. */
void bta_retire_properties(JSContext *ctx, JSValueConst proto, const char *owner)
{
    for (size_t i = 0; i < G_N_ELEMENTS(bta_renamed_properties); i++) {
        const BtaRenamedProperty *r = &bta_renamed_properties[i];
        if (strcmp(r->owner, owner) != 0)
            continue;
        JSValue fn   = JS_NewCFunctionMagic(ctx, retired_property, r->old, 1,
                                            JS_CFUNC_generic_magic, (int)i);
        JSAtom  atom = JS_NewAtom(ctx, r->old);
        /* Takes both halves; the one function is both. */
        JS_DefinePropertyGetSet(ctx, proto, atom, JS_DupValue(ctx, fn), fn,
                                JS_PROP_CONFIGURABLE);
        JS_FreeAtom(ctx, atom);
    }
}

bool bta_is_retired_accessor(JSContext *ctx, JSValueConst getter,
                             JSValueConst setter)
{
    return JS_IsFunction(ctx, getter) && JS_IsStrictEqual(ctx, getter, setter);
}

/* Members of an instance, whose receiver the engine names by the variable that
 * held it (`t has no function Error`) or not at all. Read by member name. */
static const char *const bta_instance_owners[] = { "Toast", "Decimal" };

/* What to write instead of `owner.member`, for a member that went from a
 * global object or was renamed: the row's sentence, `""` when nothing replaces
 * it, NULL when no row names it. `owner` is the engine's expression for the
 * receiver -- `Text`, `Desktop.Shortcut`, `t` -- and an instance's member is
 * matched on the member alone, answered with the owner in front so the reader
 * can tell whether it is theirs. The answer is static or `g_strdup`'d into
 * `*owned`, which the caller frees. */
const char *bta_member_replacement_for(const char *owner, const char *member,
                                       char **owned)
{
    *owned = NULL;
    if (!owner || !member)
        return NULL;

    char *full = g_strconcat(owner, ".", member, NULL);
    const char *use = NULL;
    for (size_t i = 0; !use && i < G_N_ELEMENTS(bta_object_replacements); i++)
        if (!strcmp(full, bta_object_replacements[i].name))
            use = bta_object_replacements[i].use;
    for (size_t i = 0; !use && i < G_N_ELEMENTS(bta_renamed_members); i++)
        if (!strcmp(full, bta_renamed_members[i].name))
            use = bta_renamed_members[i].use;
    g_free(full);
    if (use)
        return use;

    /* Whatever the receiver, a member every plain object used to carry. */
    for (size_t i = 0; i < G_N_ELEMENTS(bta_prototype_replacements); i++)
        if (!strcmp(member, bta_prototype_replacements[i].name))
            return bta_prototype_replacements[i].use;

    for (size_t o = 0; o < G_N_ELEMENTS(bta_instance_owners); o++) {
        char *row = g_strconcat(bta_instance_owners[o], ".", member, NULL);
        for (size_t i = 0; i < G_N_ELEMENTS(bta_renamed_members); i++)
            if (!strcmp(row, bta_renamed_members[i].name)) {
                *owned = g_strdup_printf("%s (if it is a %s)",
                                         bta_renamed_members[i].use,
                                         bta_instance_owners[o]);
                break;
            }
        g_free(row);
        if (*owned)
            return *owned;
    }
    return NULL;
}

/*
 * The suffix a `ReferenceError` carries for a name this language took away.
 *
 * The engine asks it while it builds the error, so a `catch` that shows
 * `e.message` gets the sentence that used to arrive only on the terminal. The
 * table is the same one `Runtime.Replacements` publishes and
 * `bta_close_hatches` deletes from -- a name and what to write instead cannot
 * disagree. A `""` use is a deliberate answer, not a gap.
 */
static bool bta_reference_hint(JSContext *ctx, const char *name,
                               char *buf, size_t len, void *opaque)
{
    (void)ctx;
    (void)opaque;

    const char *use = bta_replacement_for(name);
    if (!use)
        return false;

    if (*use)
        g_snprintf(buf, len, ": use %s", use);
    else
        g_snprintf(buf, len, ", and nothing here replaces it");
    return true;
}

/* What to write instead of a global the language took away: the row's
 * sentence, `""` when nothing here replaces it, and NULL for a name that was
 * never taken. The error dump of each host reads the same rows the engine's
 * hint does. */
const char *bta_replacement_for(const char *name)
{
    if (!name)
        return NULL;
    for (size_t i = 0; i < G_N_ELEMENTS(bta_replacements); i++)
        if (!strcmp(name, bta_replacements[i].name))
            return bta_replacements[i].use;
    return NULL;
}

/* The bag `Runtime.Replacements` answers with, built from the two tables.
 * A **verb** and not a read-only property, and it is the shape every "give me
 * the list this runtime has" answer already has -- `Runtime.Globals()`,
 * `Runtime.Libraries()`, `Widget.Types()`, `Widget.EventNames()`. */
/*
 * **Globals that are no longer called**, only their members: `Exec(argv, …)`
 * is `Exec.Run(argv, …)` since the second audit (2026-12-01). The object is
 * still there, so a row in `bta_replacements` -- whose names are deleted --
 * cannot hold it; the engine's sentence for the call is `Exec is an object,
 * not a function`, and `bta_dump_error` reads this table for it. Published as
 * `"Exec()"`, the call and not the name, so `bintana check` marks the call
 * and leaves `Exec.Wait` alone.
 */
static const BtaReplacement bta_uncalled[] = {
    { "Exec", "Exec.Run(argv, [options], [onLine], [onExit])" },
};

const char *bta_call_replacement_for(const char *name)
{
    if (!name)
        return NULL;
    for (size_t i = 0; i < G_N_ELEMENTS(bta_uncalled); i++)
        if (!strcmp(bta_uncalled[i].name, name))
            return bta_uncalled[i].use;
    return NULL;
}

JSValue bta_application_replacements(JSContext *ctx, JSValueConst this_val,
                                    int argc, JSValueConst *argv)
{
    (void)this_val; (void)argc; (void)argv;
    JSValue out = JS_NewObject(ctx);

    for (size_t i = 0; i < G_N_ELEMENTS(bta_replacements); i++)
        JS_SetPropertyStr(ctx, out, bta_replacements[i].name,
                          JS_NewString(ctx, bta_replacements[i].use));
    for (size_t i = 0; i < G_N_ELEMENTS(bta_object_replacements); i++)
        JS_SetPropertyStr(ctx, out, bta_object_replacements[i].name,
                          JS_NewString(ctx, bta_object_replacements[i].use));
    for (size_t i = 0; i < G_N_ELEMENTS(bta_renamed_members); i++)
        JS_SetPropertyStr(ctx, out, bta_renamed_members[i].name,
                          JS_NewString(ctx, bta_renamed_members[i].use));
    for (size_t i = 0; i < G_N_ELEMENTS(bta_prototype_replacements); i++) {
        char *key = g_strconcat("Object.prototype.",
                                bta_prototype_replacements[i].name, NULL);
        JS_SetPropertyStr(ctx, out, key,
                          JS_NewString(ctx, bta_prototype_replacements[i].use));
        g_free(key);
    }
    for (size_t i = 0; i < G_N_ELEMENTS(bta_renamed_properties); i++) {
        char *key = g_strconcat(bta_renamed_properties[i].owner, ".",
                                bta_renamed_properties[i].old, NULL);
        JS_SetPropertyStr(ctx, out, key,
                          JS_NewString(ctx, bta_renamed_properties[i].use));
        g_free(key);
    }
    for (size_t i = 0; i < G_N_ELEMENTS(bta_uncalled); i++) {
        char *key = g_strconcat(bta_uncalled[i].name, "()", NULL);
        JS_SetPropertyStr(ctx, out, key, JS_NewString(ctx, bta_uncalled[i].use));
        g_free(key);
    }
    return out;
}

/*
 * The ways back into the raw language, closed once rad.js has what it needs.
 *
 * Deleting a global does not take away what it reached -- a project's classes
 * are still there, Namespace still publishes, and rad.js still schedules -- it
 * takes away the *name*.  Whatever needs one of these captured it in a closure
 * while it still existed, which is why this runs after the prelude and before
 * the first line of any project.
 *
 * What goes, and why:
 *
 *   eval, Function   the two ways to turn a string into code.  Nothing in
 *                    Bintana does that; Source.Check covers the one
 *                    honest use, which is asking whether text would compile.
 *                    Function.prototype.constructor is the same function by
 *                    another road, so it goes too.
 *   globalThis       the language's own back door to everything at once.  A
 *                    project publishes with Namespace(), which is the name for
 *                    that here.
 *   Reflect          metaprogramming this language has no use for, and the
 *                    remaining way to poke at objects by name.
 *   setTimeout &c    the raw scheduling primitives, replaced by Timer --
 *                    Timer.After and Timer.Every say the same in one line and
 *                    hand back something that can still be stopped.
 *   monotonic        the forward-only clock, replaced by Stopwatch.  A single
 *                    reading of it counts from the machine's boot and means
 *                    nothing on its own; leaving the name would invite it being
 *                    printed or stored as if it were a time.
 *
 * The compiler itself stays: JS_Eval() is how a project is loaded at all.
 * This is curation of the surface, not a sandbox -- a project still holds every
 * capability the runtime gave it, and Terminal.Run is Exec by another name.
 */
/*
 * A refusal is said out loud, because the silent version is the expensive one.
 * `delete` answers true for a name that was never there, so the only way this
 * comes back false is an engine that made one of these non-configurable -- at
 * which point `close_hatches` is theatre, the hatch is open, and the only
 * alarm left is a list in `tests/widgets` somebody has to keep in step by hand.
 */
static void delete_named(JSContext *ctx, JSValueConst obj, const char *name)
{
    JSAtom atom = JS_NewAtom(ctx, name);
    int    gone = JS_DeleteProperty(ctx, obj, atom, 0);

    JS_FreeAtom(ctx, atom);
    if (gone <= 0) {
        fprintf(stderr, "bintana: '%s' would not be deleted -- the hatch is "
                        "still open\n", name);
        if (gone < 0)
            JS_FreeValue(ctx, JS_GetException(ctx));
    }
}

/*
 * The functions rad.js hands C, because C calls them by name: today the test
 * run (`runTests`). rad.js is one block, like forms.js, so nothing it declares
 * is a global a program could call, replace or collide with -- a project of
 * tests with a `function runTests` of its own replaced the runner, and one
 * with a `const GLOBAL` did not load at all. What C needs comes through this
 * door, which `bta_close_hatches` takes away.
 *
 * **Only the two hosts that run tests install it** (the graphical one and the
 * console one). A `Task` evaluates rad.js too, on its own thread, and finds no
 * door -- so the main thread's hooks are never replaced by a worker's, and the
 * storage can be one per process. Held as a value of the runtime it came
 * from, and freed by `bta_prelude_hooks_free` before that context goes, or
 * `JS_FreeRuntime` aborts on it.
 */
static JSValue    prelude_hooks;
static JSRuntime *prelude_rt;

static JSValue js_prelude_hooks(JSContext *ctx, JSValueConst this_val,
                                int argc, JSValueConst *argv)
{
    (void)this_val;
    if (argc < 1 || !JS_IsObject(argv[0]))
        return JS_ThrowTypeError(ctx, "preludeHooks expects an object");
    bta_prelude_hooks_free();
    prelude_hooks = JS_DupValue(ctx, argv[0]);
    prelude_rt    = JS_GetRuntime(ctx);
    return JS_UNDEFINED;
}

void bta_prelude_hooks_install(JSContext *ctx, JSValueConst global)
{
    JS_SetPropertyStr(ctx, global, "preludeHooks",
                      JS_NewCFunction(ctx, js_prelude_hooks, "preludeHooks", 1));
}

JSValue bta_prelude_hook(JSContext *ctx, const char *name)
{
    if (!prelude_rt)
        return JS_UNDEFINED;
    return JS_GetPropertyStr(ctx, prelude_hooks, name);
}

void bta_prelude_hooks_free(void)
{
    if (prelude_rt)
        JS_FreeValueRT(prelude_rt, prelude_hooks);
    prelude_rt = NULL;
}

void bta_close_hatches(JSContext *ctx)
{
#ifndef BTA_META_ONLY
    /* The preludes have run: what their verbs declared by `@options` is the
     * list they are held to from here on, in this context and every other. */
    options_learn_prelude(ctx);
#endif

    JSValue global = JS_GetGlobalObject(ctx);

    JSValue fn = JS_GetPropertyStr(ctx, global, "Function");
    if (JS_IsObject(fn)) {
        JSValue proto = JS_GetPropertyStr(ctx, fn, "prototype");
        delete_named(ctx, proto, "constructor");
        JS_FreeValue(ctx, proto);
    }
    JS_FreeValue(ctx, fn);

    /*
     * GeneratorFunction is the same hatch by a side door: it has no global name,
     * but every generator's prototype carries it and it compiles strings just as
     * Function does.  (AsyncFunction needs Promise, which is not installed.)
     *
     * That parenthesis is true and answers only half of what the same absence
     * decides.  JS_AddIntrinsicPromise builds the AsyncFunction constructor --
     * so there is no hatch here -- **and** is the only thing that registers the
     * engine's async classes, without which an async function object can never
     * be collected and JS_FreeRuntime aborts at exit.  That is why `async` is
     * refused in the parser now; see patch 5 in AGENTS.md.
     */
    JSValue gen = JS_Eval(ctx, "(function* () {})", 17, "<hatches>",
                          JS_EVAL_TYPE_GLOBAL);
    if (!JS_IsException(gen)) {
        JSValue proto = JS_GetPrototype(ctx, gen);
        delete_named(ctx, proto, "constructor");
        JS_FreeValue(ctx, proto);
    }
    JS_FreeValue(ctx, gen);

    /*
     * Object, emptied.
     *
     * What a control can be asked for is answered by Widget.PropertyNames(),
     * what a plain object holds by Dictionary, and a property is written by
     * declaring `get`/`set` in a class -- so every static here either has a word
     * of its own in this language or is machinery rad.js is built out of, and
     * rad.js captured what it needs before this runs.
     *
     * **Emptied and not trimmed, because trimming it was wrong twice.** The
     * singulars were taken and the *plurals* left behind: `defineProperties`
     * wrote the accessors `defineProperty` was removed to withhold, and
     * `getOwnPropertyDescriptors` read what its singular could not -- enough to
     * replace the setter on a Record's field with one that validates nothing.
     * A list of what to keep is a list somebody has to get right again every
     * time the engine grows a member, and quickjs-ng grew `groupBy` and `hasOwn`
     * after that list was written.  So the rule runs the other way: nothing
     * here, and an equivalent is published when something actually needs one.
     * Nothing in this repository called any of these but `keys`.
     *
     * `prototype` is absent from the list because it cannot be taken: it is
     * non-configurable, and rad.js walks the chain up to it.
     */
    JSValue object = JS_GetPropertyStr(ctx, global, "Object");
    static const char *statics[] = {
        /* Choosing or reading a prototype. */
        "create", "getPrototypeOf", "setPrototypeOf",
        /* Writing properties: what Record does, and only Record. */
        "defineProperty", "defineProperties",
        /* Reading them back, which PropertyNames() answers. */
        "getOwnPropertyNames", "getOwnPropertyDescriptor",
        "getOwnPropertyDescriptors", "getOwnPropertySymbols",
        /* Reading a dictionary, which is Dictionary. */
        "keys", "values", "entries", "hasOwn", "fromEntries", "assign",
        /* And the rest, which nothing here has ever asked for.  When something
         * does, it gets a name in this language rather than this one back. */
        "groupBy", "is", "freeze", "isFrozen", "seal", "isSealed",
        "preventExtensions", "isExtensible",
    };
    for (size_t i = 0; i < G_N_ELEMENTS(statics); i++)
        delete_named(ctx, object, statics[i]);

    /*
     * And the same two capabilities spelled on the prototype, where every object
     * in the program carries them: `__defineGetter__` is defineProperty and
     * `__lookupGetter__` is getOwnPropertyDescriptor walking the chain, so
     * `c.__lookupGetter__("Name")` handed out a Record's own accessor and
     * `__defineSetter__` replaced it.  Leaving these while taking the statics
     * would be theatre -- they reach the same prototype -- which is the reason
     * __proto__ went with getPrototypeOf in the first place.
     *
     * `hasOwnProperty`, `isPrototypeOf` and `propertyIsEnumerable` go too, with
     * rows (`bta_prototype_replacements`): the first is `Dictionary.Has` by a
     * second name, and the other two are reflection, which is what the statics
     * went for. rad.js captured `hasOwnProperty` before this runs. `toString`
     * and `valueOf` stay, because they are how a value becomes text or a number.
     */
    JSValue object_proto = JS_GetPropertyStr(ctx, object, "prototype");
    static const char *proto_hatches[] = {
        "__proto__",
        "__defineGetter__", "__defineSetter__",
        "__lookupGetter__", "__lookupSetter__",
    };
    for (size_t i = 0; i < G_N_ELEMENTS(proto_hatches); i++)
        delete_named(ctx, object_proto, proto_hatches[i]);
    for (size_t i = 0; i < G_N_ELEMENTS(bta_prototype_replacements); i++)
        delete_named(ctx, object_proto, bta_prototype_replacements[i].name);

    /*
     * **And the prototype is closed to new names**, which is what makes
     * `for...in` over a plain object safe: it recites inherited enumerable
     * properties, and the builtins are not enumerable, so the only way one
     * could appear is a program or a library writing `Object.prototype.x = 1`
     * -- after which every loop in the program recited `x`. Project code is
     * strict, so that write now throws a `TypeError` where it is written.
     *
     * `preventExtensions` and not `freeze`: an existing member can still be
     * replaced (`rad.js` replaced `toLocaleString` before this, with the
     * refusal its family has). Done for every program and every worker, which
     * is why `Application.ProtectPrototype()` -- the same thing as a verb a
     * host had to remember -- is gone. The other half of the promise is the
     * parser's: `{ __proto__: p }` gave a plain object a prototype of the
     * program's choosing, and fork patch 28 refuses it.
     */
    int closed = JS_PreventExtensions(ctx, object_proto);
    if (closed <= 0) {
        fprintf(stderr, "bintana: Object.prototype could not be closed -- "
                        "for...in can recite what a program adds to it\n");
        if (closed < 0)
            JS_FreeValue(ctx, JS_GetException(ctx));
    }
    JS_FreeValue(ctx, object_proto);
    JS_FreeValue(ctx, object);

    /*
     * `Array.fromAsync`, which is an async function the engine builds lazily on
     * first read -- and patch 5's reason, arriving by a door the parser cannot
     * guard. Without `JS_AddIntrinsicPromise` the async classes are never
     * registered, so the object that read builds can never be collected: one
     * `typeof Array.fromAsync` (which answered "object") was enough to make
     * `JS_FreeRuntime` abort at exit, 134, after the program had done its work.
     * Found through `Widget.Members("Array")`, which reads every own property
     * of the constructor. It cannot work without promises anyway, so it goes.
     * The async classes are registered now (see bta_new_context), so it would
     * be collected -- and it answers a promise, which is reason enough.
     */
    /*
     * `Promise`, whose intrinsic is installed for one reason -- a module is
     * evaluated through a promise -- and whose name is not part of the
     * language.  Nothing a program writes can reach one: patches 5 and 13
     * refuse `async`, `await` and `import()`, which are the only syntax that
     * makes or hands back a promise.
     */
    delete_named(ctx, global, "Promise");

    JSValue array = JS_GetPropertyStr(ctx, global, "Array");
    if (JS_IsObject(array))
        delete_named(ctx, array, "fromAsync");
    JS_FreeValue(ctx, array);

    /*
     * RegExp, whose name goes the way Function's did -- and this is the half of
     * the bargain Timer's removal needed.  `/x/g` is syntax and still produces
     * one, which is why taking the name was once judged to buy little: what
     * goes is `new RegExp(p, flags)`, so a pattern **built from strings** has
     * exactly one spelling now and it is `Regex` (rad.js captured the
     * constructor before this runs, and `Regex` is built on it).
     *
     * The prototype's own `constructor` goes first, the same side door
     * GeneratorFunction arrived by: `(/(?:)/).constructor` hands the function
     * straight back, and leaving it while deleting the global would be theatre.
     * Nothing here reads it -- `instanceof` walks the prototype chain and does
     * not ask.
     */
    JSValue regexp = JS_GetPropertyStr(ctx, global, "RegExp");
    if (JS_IsObject(regexp)) {
        JSValue proto = JS_GetPropertyStr(ctx, regexp, "prototype");
        delete_named(ctx, proto, "constructor");
        JS_FreeValue(ctx, proto);
    }
    JS_FreeValue(ctx, regexp);

    /*
     * The list the table above replaced, walked for the deletion itself. The
     * second column is not read here: it is published by
     * `Runtime.Replacements`, off the same rows.
     */
    for (size_t i = 0; i < G_N_ELEMENTS(bta_replacements); i++)
        delete_named(ctx, global, bta_replacements[i].name);

    /*
     * And the two hooks `rad.js` captured, which were never language names and
     * so have no row in the table above: where a class's `.record` shape is
     * declared, and what a bare name resolves to.  Gone from here on, which is
     * what keeps them out of `Runtime.Globals()` and out of the published
     * surface. `formsHooks` is the graphical host's: the door forms.js hands C
     * its three hooks through, and a host that has no forms.js deletes a name
     * that is not there, which is not an error.
     */
    delete_named(ctx, global, "recordFile");
    delete_named(ctx, global, "classOfName");
    delete_named(ctx, global, "strictSeal");
    delete_named(ctx, global, "formsHooks");
    delete_named(ctx, global, "bindControl");   /* Form.Bind's, the same terms */
    /* rad.js's door to C, and what it hands forms.js: both are read by the
     * time the hatches close, and neither is a name a program should see. */
    delete_named(ctx, global, "preludeHooks");
    delete_named(ctx, global, "__prelude__");

    JS_FreeValue(ctx, global);
}

/*
 * The JavaScript a Bintana project gets.
 *
 * JS_NewContext() installs the whole standard library; this installs what the
 * language actually uses, which is not the same thing.  Measured on the largest
 * Bintana program there is -- the IDE, its dialogs, its designer and the test
 * projects -- Proxy, Reflect, the typed arrays, Promise, WeakRef, atob/btoa and
 * performance are used exactly zero times.  A smaller language is easier to
 * learn and easier to keep promises about; what is not there cannot drift.
 *
 * Promise is the deliberate one: this is a RAD language with events, not
 * continuations, and leaving it out makes that a fact rather than advice.
 * **Its intrinsic is installed all the same, and the name deleted after boot**
 * (bta_close_hatches): a module is evaluated through a promise, and the
 * intrinsic is the only thing that registers the engine's async classes --
 * without which an object of one of them is never collected and
 * JS_FreeRuntime aborts at exit, the mechanism behind patch 5 and audit D1.
 * The language still has no promise: `async`, `await` and `import()` are
 * refused by the parser (patches 5 and 13), so nothing a program writes can
 * make or receive one.
 *
 * Eval is *not* optional, and not for the reason it looks.  JS_AddIntrinsicEval
 * does not install the global `eval` -- base objects does that -- it sets the
 * compiler that JS_Eval() itself runs on, so without it the runtime could not
 * load a single project file.  The global one is deleted after boot instead;
 * see bta_close_hatches().
 */
JSContext *bta_new_context(JSRuntime *rt)
{
    JSContext *ctx = JS_NewContextRaw(rt);
    if (!ctx)
        return NULL;

    JS_SetReferenceHintHandler(rt, bta_reference_hint, NULL);
    /* `==`/`!=` compile to `===`/`!==`, and a `__proto__` key or member and
     * `using` are SyntaxErrors, on this runtime: fork patch 28, off in a bare QuickJS so its own tests
     * still parse. On the runtime and not the context, so `Source.Check`, the
     * debugger's expressions and a worker's code are the same language. */
    JS_SetCuratedSyntax(rt, true);

    if (JS_AddIntrinsicBaseObjects(ctx) ||
        JS_AddIntrinsicEval(ctx) ||        /* the compiler, not the global */
        JS_AddIntrinsicDate(ctx) ||
        JS_AddIntrinsicRegExp(ctx) ||      /* renaming a control is a regexp */
        JS_AddIntrinsicJSON(ctx) ||        /* a .form is JSON */
        JS_AddIntrinsicMapSet(ctx) ||
        JS_AddIntrinsicPromise(ctx)) {     /* modules; the name goes, see above */
        JS_FreeContext(ctx);
        return NULL;
    }
#ifndef BTA_META_ONLY
    /* The keys a verb written in JavaScript declares, and the door it holds
     * them to. Internal names, so `Runtime.Globals` leaves them out and the
     * documentation surface is not asked to describe them. */
    {
        JSValue global = JS_GetGlobalObject(ctx);

        JS_DefinePropertyValueStr(ctx, global, "__bta_options",
                                  JS_NewObject(ctx), 0);
        JS_DefinePropertyValueStr(ctx, global, "__bta_refuse",
                                  JS_NewCFunction(ctx, js_refuse_options,
                                                  "__bta_refuse", 3), 0);
        JS_FreeValue(ctx, global);
    }
#endif
    return ctx;
}

/* ------------------------------------------------ names, as the language binds them */

/* Every dot-separated segment an identifier, and at least one segment. */
static bool is_class_path(const char *s)
{
    if (!s || !*s)
        return false;

    char **parts = g_strsplit(s, ".", -1);
    bool   ok    = true;

    for (int i = 0; parts[i]; i++)
        if (!bta_is_identifier(parts[i]))
            ok = false;

    g_strfreev(parts);
    return ok;
}

/*
 * A class by name, which is how a .form names a type and how project.btp names
 * the startup form.
 *
 * Two ways a class can be reachable, and both have to work:
 *
 *   Form1            `class Form1 {}` at the top level of a script binds into
 *                    the global lexical scope and *not* onto globalThis, so a
 *                    plain property read misses it.  Evaluating the bare
 *                    identifier is what makes Gambas-style "every class is
 *                    visible everywhere, no imports" work.
 *
 *   Widgets.Stepper  a namespace is an ordinary object on globalThis, so a
 *                    qualified name is a walk down properties -- no eval, which
 *                    is the point: nothing here needs the compiler.
 */
JSValue bta_lookup_global(JSContext *ctx, const char *name)
{
    if (!is_class_path(name))
        return JS_ThrowTypeError(ctx, "'%s' is not a valid class name", name);

    /*
     * **A bare name is evaluated, and that is JavaScript's own order**: the
     * global lexical scope -- where a project's `class Timer {}` lives -- before
     * the global object, where the runtime's `Timer` is a property. Reading the
     * object first made every installed global beat the project's own class:
     * `startup class 'File' not found` for a C global, and a `TypeError: not a
     * function` from inside `Form` for a prelude one (`Timer`, `Record`), with
     * the class there, loaded and evaluated. An identifier that names nothing
     * at all is a ReferenceError, which is what the fallback below always threw.
     */
    if (!strchr(name, '.')) {
        /* A name in a `.form`, a `startup` or a string has no `import` to say
         * whose it is, so the getter's advice would be one nobody can take. */
#ifndef BTA_META_ONLY     /* which loads no project, and links no modules */
        char *rivals = bta_module_rivals(ctx, name);
        if (rivals) {
            JSValue e = bta_throw_text(ctx, "'%s' is exported by %s, and the "
                            "name alone cannot say which: give one of them "
                            "another name", name, rivals);
            g_free(rivals);
            return e;
        }
#endif
        return JS_Eval(ctx, name, strlen(name), "<class-lookup>", JS_EVAL_TYPE_GLOBAL);
    }

    char  **parts = g_strsplit(name, ".", -1);
    JSValue v     = JS_GetGlobalObject(ctx);

    for (int i = 0; parts[i]; i++) {
        JSValue next = JS_GetPropertyStr(ctx, v, parts[i]);
        JS_FreeValue(ctx, v);

        if (JS_IsException(next)) {
            g_strfreev(parts);
            return next;
        }
        /* A qualified name that goes nowhere is an error and not a miss: there
         * is no lexical scope to fall back to for `A.B`, and pretending the
         * class is merely "built in code" would hide the typo. */
        if (JS_IsUndefined(next) || JS_IsNull(next)) {
            JS_FreeValue(ctx, next);
            v = JS_UNDEFINED;
            break;
        }
        v = next;
    }

    g_strfreev(parts);
    return v;
}

static JSValue js_class_of_name(JSContext *ctx, JSValueConst this_val, int argc,
                                JSValueConst *argv);

/*
 * The file a class is written in.
 *
 * The engine keeps it with the bytecode, for a script and a module alike, and
 * publishes it as `Function.prototype.fileName`.  **That accessor is what is
 * called, never the property**: a class may declare a `static fileName` of its
 * own.  A prelude class answers `<rad.js>` and a C one nothing, and neither is
 * a file.
 */
char *bta_class_source(JSContext *ctx, JSValueConst ctor)
{
    if (!JS_IsFunction(ctx, ctor))
        return NULL;

    /* Any C function's prototype is Function.prototype, whatever the language
     * has done to the global names. */
    JSValue fn    = JS_NewCFunction(ctx, js_class_of_name, "", 0);
    JSValue proto = JS_GetPrototype(ctx, fn);
    JSAtom  atom  = JS_NewAtom(ctx, "fileName");
    char   *out   = NULL;

    JSPropertyDescriptor desc;
    if (JS_GetOwnProperty(ctx, &desc, proto, atom) > 0) {
        JSValue v = JS_Call(ctx, desc.getter, ctor, 0, NULL);
        if (JS_IsString(v)) {
            const char *s = JS_ToCString(ctx, v);
            if (s && g_path_is_absolute(s))
                out = g_strdup(s);
            JS_FreeCString(ctx, s);
        }
        JS_FreeValue(ctx, v);
        JS_FreeValue(ctx, desc.value);
        JS_FreeValue(ctx, desc.getter);
        JS_FreeValue(ctx, desc.setter);
    }
    if (JS_HasException(ctx))
        JS_FreeValue(ctx, JS_GetException(ctx));
    JS_FreeAtom(ctx, atom);
    JS_FreeValue(ctx, proto);
    JS_FreeValue(ctx, fn);
    return out;
}

/*
 * The value a bare name resolves to, for `rad.js` and for nothing else.
 *
 * A `.record` file names the classes its fields hold, and a name has to resolve
 * the way the rest of the runtime resolves one -- a project's `class Line`, or
 * a library's -- which is `bta_lookup_global` above.  JavaScript cannot
 * evaluate a name itself (`eval` is not part of this language), so the rule is
 * handed over as this hook; `Record`'s loader captures it and the hatch below
 * takes the name away.
 */
static JSValue js_class_of_name(JSContext *ctx, JSValueConst this_val, int argc,
                                JSValueConst *argv)
{
    if (argc < 1 || !JS_IsString(argv[0]))
        return JS_ThrowTypeError(ctx, "the name lookup needs a name");

    const char *name = JS_ToCString(ctx, argv[0]);
    if (!name)
        return JS_EXCEPTION;

    JSValue out = bta_lookup_global(ctx, name);
    JS_FreeCString(ctx, name);
    return out;
}

/* Installed by the main thread and by every worker; deleted with the hatches. */
void bta_class_of_name_init(JSContext *ctx, JSValueConst global)
{
    JS_SetPropertyStr(ctx, global, "classOfName",
                      JS_NewCFunction(ctx, js_class_of_name, "classOfName", 1));
}

#ifndef BTA_META_ONLY
/* The global object, as a real property enumeration.
 *
 * **The point of it is that nothing else can answer.** The globals are installed
 * one `JS_SetPropertyStr` at a time across this file and four others, and the
 * very same shape builds half the runtime's *return values* -- `Exec`'s handle,
 * `File.Info`'s answer, a table row -- so a list kept beside the installs would
 * be a second list to drift, and the one that drifts is the one no program runs.
 * `tests/api/Check.js` reads those same call sites out of the C to hold the
 * documentation to the same surface; this is the same answer, asked at run time,
 * for a program that wants to know rather than a check that wants to prove.
 *
 * It is deliberately **not** a curated list of the runtime's own names: the answer
 * is what is on the global object, which is also `Math`, `JSON`, `Date`, `Map`,
 * `Timer`, `File` and whatever a library installed. A completion engine wants
 * all of them, and a caller that wanted only the runtime's own can ask
 * `Runtime.Libraries()` beside it.
 */
JSValue bta_application_globals(JSContext *ctx, JSValueConst this_val,
                                int argc, JSValueConst *argv)
{
    JSValue     global = JS_GetGlobalObject(ctx);
    JSPropertyEnum *tab = NULL;
    uint32_t    len = 0;
    JSValue     out  = JS_NewArray(ctx);
    uint32_t    n    = 0;

    if (JS_GetOwnPropertyNames(ctx, &tab, &len, global, JS_GPN_STRING_MASK) == 0) {
        for (uint32_t i = 0; i < len; i++) {
            const char *name = JS_AtomToCString(ctx, tab[i].atom);
            /* `globalThis` went with the hatches, and so did every name they
             * took: what is left here is what a program may actually write.
             * `__bta_` is the runtime's own door (the learned option keys),
             * not a name the language offers. */
            if (name && *name && !g_str_has_prefix(name, "__bta_") &&
                !bta_module_exported(ctx, name))
                JS_SetPropertyUint32(ctx, out, n++, JS_NewString(ctx, name));
            if (name) JS_FreeCString(ctx, name);
        }
        JS_FreePropertyEnum(ctx, tab, len);
    }
    JS_FreeValue(ctx, global);
    return out;
}
#endif /* !BTA_META_ONLY */

/* ------------------------------------------------------------------------
 * **A key a verb's options do not have is refused, by every verb and in one
 * sentence.** The keys are the verb's own `@options` line: the C ones
 * generated into `bta_option_keys`, and the JavaScript ones learned from the
 * source as it loads (`bta_options_learn`) -- both the list the IDE offers
 * inside the `{ }` and the one `bintana check` holds a written key to, so what
 * is offered, what is flagged and what is accepted are one list. Before this
 * it was each verb's business: `Exec`, `Gzip` or `Notification` refused, each
 * in its own words, and `Directory.Files`, a dialog or a `TableView.Add` ran
 * on without the key nobody read, and `{ Recursiv: true }` listed one folder.
 *
 * The sentence is `bintana check`'s: `Exec.Wait has no option Timout: did you
 * mean Timeout?`, or the keys it has when nothing is close. Own enumerable
 * string keys only: a symbol is nobody's option, and an inherited key is not
 * the object's. Answers true when the options are fine -- or are not an
 * object at all, which the verb itself refuses or reads otherwise.
 * ---------------------------------------------------------------------- */

/* How many single edits apart, case folded, capped: a typo is one or two, and
 * a swap of two neighbours is one edit -- `Widht` is `Width`. The same count
 * `bintana check`'s `nearest` makes, so the runtime and the check name the same
 * key for the same mistake. */
static int key_distance(const char *a, const char *b)
{
    size_t la = strlen(a), lb = strlen(b);
    if (la > 40 || lb > 40)
        return 99;
    int prev2[41], prev[41], cur[41];
    for (size_t j = 0; j <= lb; j++) prev[j] = (int)j;
    for (size_t i = 1; i <= la; i++) {
        cur[0] = (int)i;
        for (size_t j = 1; j <= lb; j++) {
            int cost = g_ascii_tolower(a[i - 1]) == g_ascii_tolower(b[j - 1]) ? 0 : 1;
            int best = prev[j] + 1;
            if (cur[j - 1] + 1 < best) best = cur[j - 1] + 1;
            if (prev[j - 1] + cost < best) best = prev[j - 1] + cost;
            if (i > 1 && j > 1 &&
                g_ascii_tolower(a[i - 1]) == g_ascii_tolower(b[j - 2]) &&
                g_ascii_tolower(a[i - 2]) == g_ascii_tolower(b[j - 1]) &&
                prev2[j - 2] + 1 < best)
                best = prev2[j - 2] + 1;
            cur[j] = best;
        }
        for (size_t j = 0; j <= lb; j++) {
            prev2[j] = prev[j];
            prev[j]  = cur[j];
        }
    }
    return prev[lb];
}

const char *bta_options_declared(const char *owner, const char *member)
{
    for (size_t i = 0; i < G_N_ELEMENTS(bta_option_keys); i++)
        if (!strcmp(bta_option_keys[i].owner, owner) &&
            !strcmp(bta_option_keys[i].member, member))
            return bta_option_keys[i].keys;
    return NULL;
}

/* The keys a JavaScript verb declares, as `"A, B"`, or NULL. They live on the
 * context's global object (`__bta_options`, below) so a worker has its own
 * and nothing is shared between threads. */
static char *options_learned(JSContext *ctx, const char *owner,
                             const char *member)
{
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue table  = JS_GetPropertyStr(ctx, global, "__bta_options");
    char   *out    = NULL;

    if (JS_IsObject(table)) {
        char *key = g_strdup_printf("%s.%s", owner, member);
        JSValue arr = JS_GetPropertyStr(ctx, table, key);

        if (JS_IsArray(arr)) {
            JSValue  lv = JS_GetPropertyStr(ctx, arr, "length");
            uint32_t len = 0;

            JS_ToUint32(ctx, &len, lv);
            JS_FreeValue(ctx, lv);
            GString *keys = g_string_new(NULL);
            for (uint32_t i = 0; i < len; i++) {
                JSValue     v = JS_GetPropertyUint32(ctx, arr, i);
                const char *s = JS_ToCString(ctx, v);

                if (s) {
                    if (keys->len)
                        g_string_append(keys, ", ");
                    g_string_append(keys, s);
                    JS_FreeCString(ctx, s);
                } else {
                    JS_FreeValue(ctx, JS_GetException(ctx));
                }
                JS_FreeValue(ctx, v);
            }
            if (keys->len)
                out = g_string_free(keys, false);
            else
                g_string_free(keys, true);
        }
        JS_FreeValue(ctx, arr);
        g_free(key);
    }
    JS_FreeValue(ctx, table);
    JS_FreeValue(ctx, global);
    return out;
}

bool bta_options_refuse(JSContext *ctx, JSValueConst opts, const char *owner,
                        const char *member)
{
    char *what = g_strdup_printf("%s.%s", owner, member);
    bool  ok   = bta_options_refuse_as(ctx, opts, owner, member, what);

    g_free(what);
    return ok;
}

bool bta_options_refuse_as(JSContext *ctx, JSValueConst opts, const char *owner,
                           const char *member, const char *what)
{
    if (!JS_IsObject(opts) || JS_IsArray(opts) || JS_IsFunction(ctx, opts))
        return true;
    const char *native = bta_options_declared(owner, member);
    char       *learned = native ? NULL : options_learned(ctx, owner, member);
    const char *keys = native ? native : learned;
    if (!keys)
        return true;

    JSPropertyEnum *tab = NULL;
    uint32_t        len = 0;
    /* A property name that cannot be read -- a getter on the options object,
     * an out-of-memory -- leaves its exception pending for the caller. */
    if (JS_GetOwnPropertyNames(ctx, &tab, &len, opts,
                               JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0) {
        g_free(learned);
        return false;
    }

    char **known = g_strsplit(keys, ",", -1);
    for (char **k = known; *k; k++) g_strstrip(*k);

    bool ok = true;
    for (uint32_t i = 0; ok && i < len; i++) {
        const char *name = JS_AtomToCString(ctx, tab[i].atom);
        if (!name) { ok = false; break; }
        bool found = false;
        for (char **k = known; *k && !found; k++)
            found = !strcmp(*k, name);
        if (!found) {
            /* `bintana check`'s rule: one edit for a short word and two from
             * five letters on, and a tie says nothing rather than guessing. */
            const char *near = NULL;
            int         best = strlen(name) >= 5 ? 3 : 2;
            bool        tie  = false;

            if (strlen(name) >= 3) {
                for (char **k = known; *k; k++) {
                    if (g_str_equal(*k, name) ||
                        abs((int)strlen(*k) - (int)strlen(name)) >= best)
                        continue;
                    int d = key_distance(name, *k);
                    if (d < best) {
                        best = d;
                        near = *k;
                        tie  = false;
                    } else if (d == best && near && !g_str_equal(*k, near)) {
                        tie = true;
                    }
                }
            }
            if (tie)
                near = NULL;
            char *text = near
                ? g_strdup_printf("%s has no option %s: did you mean %s?",
                                  what, name, near)
                : g_strdup_printf("%s has no option %s: its options are %s",
                                  what, name, keys);
            bta_throw_text(ctx, "%s", text);
            g_free(text);
            ok = false;
        }
        JS_FreeCString(ctx, name);
    }
    g_strfreev(known);
    JS_FreePropertyEnum(ctx, tab, len);
    g_free(learned);
    return ok;
}

bool bta_options_refuse_who(JSContext *ctx, JSValueConst opts, const char *who)
{
    const char *dot = who ? strrchr(who, '.') : NULL;

    if (!dot)
        return true;
    char *owner = g_strndup(who, (gsize)(dot - who));
    bool  ok    = bta_options_refuse(ctx, opts, owner, dot + 1);

    g_free(owner);
    return ok;
}

#ifndef BTA_META_ONLY
/* `GLOBAL.Connection.prototype.Cursor` -> `Connection.Cursor`; a class method
 * comes with its `Parent` already. */
static char *option_key_of(const char *name, const char *parent)
{
    char *key = parent && *parent ? g_strdup_printf("%s.%s", parent, name)
                                  : g_strdup(name);

    if (g_str_has_prefix(key, "GLOBAL."))
        memmove(key, key + strlen("GLOBAL."),
                strlen(key + strlen("GLOBAL.")) + 1);
    char *proto = strstr(key, ".prototype.");
    if (proto)
        memmove(proto + 1, proto + strlen(".prototype."),
                strlen(proto + strlen(".prototype.")) + 1);
    return key;
}

/* Every declaration in `src` that names its options, as key -> "A, B". */
static void learn_rows(JSContext *ctx, const char *src, GHashTable *rows)
{
    if (!src || !strstr(src, "@options"))
        return;

    JSValue list = bta_symbols(ctx, src);
    if (JS_IsException(list)) {
        JS_FreeValue(ctx, JS_GetException(ctx));
        return;
    }
    JSValue  lv  = JS_GetPropertyStr(ctx, list, "length");
    uint32_t len = 0;

    JS_ToUint32(ctx, &len, lv);
    JS_FreeValue(ctx, lv);

    for (uint32_t i = 0; i < len; i++) {
        JSValue     sym = JS_GetPropertyUint32(ctx, list, i);
        JSValue     opt = JS_GetPropertyStr(ctx, sym, "Options");
        JSValue     ovl = JS_GetPropertyStr(ctx, opt, "length");
        uint32_t    n   = 0;

        JS_ToUint32(ctx, &n, ovl);
        JS_FreeValue(ctx, ovl);
        if (n) {
            JSValue     nv = JS_GetPropertyStr(ctx, sym, "Name");
            JSValue     pv = JS_GetPropertyStr(ctx, sym, "Parent");
            const char *name   = JS_ToCString(ctx, nv);
            const char *parent = JS_ToCString(ctx, pv);

            if (!name)
                JS_FreeValue(ctx, JS_GetException(ctx));
            if (!parent)
                JS_FreeValue(ctx, JS_GetException(ctx));
            if (name) {
                char *key = option_key_of(name, parent);
                GString *keys = g_string_new(NULL);

                for (uint32_t k = 0; k < n; k++) {
                    JSValue     v = JS_GetPropertyUint32(ctx, opt, k);
                    const char *s = JS_ToCString(ctx, v);

                    if (s) {
                        if (keys->len)
                            g_string_append(keys, ", ");
                        g_string_append(keys, s);
                        JS_FreeCString(ctx, s);
                    } else {
                        JS_FreeValue(ctx, JS_GetException(ctx));
                    }
                    JS_FreeValue(ctx, v);
                }
                if (keys->len)
                    g_hash_table_replace(rows, key,
                                         g_string_free(keys, false));
                else {
                    g_string_free(keys, true);
                    g_free(key);
                }
                JS_FreeCString(ctx, name);
            }
            if (parent) JS_FreeCString(ctx, parent);
            JS_FreeValue(ctx, nv);
            JS_FreeValue(ctx, pv);
        }
        JS_FreeValue(ctx, opt);
        JS_FreeValue(ctx, sym);
    }
    JS_FreeValue(ctx, list);
}

/* The preludes are the binary's, so their rows are read once for the process
 * and copied into each context -- a `Task` worker would otherwise compile
 * rad.js a second time just to learn what it already knows. */
static GHashTable *prelude_rows;
static GMutex      prelude_rows_lock;

static GHashTable *prelude_option_rows(JSContext *ctx)
{
    g_mutex_lock(&prelude_rows_lock);
    if (!prelude_rows) {
        prelude_rows = g_hash_table_new_full(g_str_hash, g_str_equal,
                                             g_free, g_free);
        const char *rad, *forms;

        bta_prelude_sources(&rad, &forms);
        learn_rows(ctx, rad, prelude_rows);
        learn_rows(ctx, forms, prelude_rows);
    }
    g_mutex_unlock(&prelude_rows_lock);
    return prelude_rows;
}

static void options_rows_apply(JSContext *ctx, GHashTable *rows)
{
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue table  = JS_GetPropertyStr(ctx, global, "__bta_options");

    if (JS_IsObject(table)) {
        GHashTableIter it;
        gpointer       key, val;

        g_hash_table_iter_init(&it, rows);
        while (g_hash_table_iter_next(&it, &key, &val))
            JS_SetPropertyStr(ctx, table, key,
                              bta_options_array(ctx, val));
    }
    JS_FreeValue(ctx, table);
    JS_FreeValue(ctx, global);
}

void bta_options_learn(JSContext *ctx, const char *src)
{
    if (!src || !strstr(src, "@options"))
        return;
    GHashTable *rows = g_hash_table_new_full(g_str_hash, g_str_equal,
                                             g_free, g_free);

    learn_rows(ctx, src, rows);
    options_rows_apply(ctx, rows);
    g_hash_table_destroy(rows);
}

static void options_learn_prelude(JSContext *ctx)
{
    options_rows_apply(ctx, prelude_option_rows(ctx));
}

/* `__bta_refuse(options, owner, member)` -- the door a verb written in
 * JavaScript uses. It is internal: `Runtime.Globals` leaves the `__bta_`
 * names out. */
static JSValue js_refuse_options(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv)
{
    (void)this_val;
    if (argc < 3)
        return JS_UNDEFINED;

    const char *owner = JS_ToCString(ctx, argv[1]);
    if (!owner)
        return JS_EXCEPTION;
    const char *member = JS_ToCString(ctx, argv[2]);
    if (!member) {
        JS_FreeCString(ctx, owner);
        return JS_EXCEPTION;
    }
    bool ok = bta_options_refuse(ctx, argv[0], owner, member);

    JS_FreeCString(ctx, owner);
    JS_FreeCString(ctx, member);
    return ok ? JS_UNDEFINED : JS_EXCEPTION;
}
#endif /* !BTA_META_ONLY */
