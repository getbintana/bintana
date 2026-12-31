/*
 * The two checks that read a name against what the `.form` beside it says, with
 * no editor in sight.
 *
 * They were `Live`'s, and they still run from there on every pause -- but
 * the *file on screen* is one file, and three of the mistakes they catch are
 * just as wrong in a file nobody has open. `Check` walks the project with
 * the same two, which is why they are here and not there: a second copy of
 * *does this control have this member* is a second answer to drift from the
 * first, and this project has said so about `Git`'s commands, about
 * `SOURCE_LINK` and about `Navigator.symbols` already.
 *
 * What they need is a **table** -- `[{ name, type }, …]`, everything one form
 * names, flattened -- and the text of the class beside it. `tableOf` is that
 * walk and it is the only one: `Live` gets its table from `Completion`,
 * which keeps one per form for the completion popup, and `Check` builds one
 * per file as it walks, and both of them go through here.
 *
 * **The third check here asks about no `.form` at all**, and that is deliberate
 * rather than a widening: it reads the language's own answer to *is this a name
 * this language has*, which is `Runtime.Replacements()` -- a table the
 * runtime builds from the very rows `close_hatches` deletes, so what was taken
 * and what to write instead cannot disagree. It is a method of its own and not
 * part of `check()` for the same reason the other two are not `Check`'s: it
 * needs the caret rule below, and a second copy of "is this under the cursor" is
 * a second answer to drift from the first. Both callers add it themselves, which
 * is what stops a form's class being told about it twice.
 *
 * **They did not, and all three had the same hole.** Each walked a `.form`'s
 * `children`, and `menus` and `actions` are not among them -- they are blocks of
 * their own, and the loader binds what they name on the form exactly as it binds
 * a control. So `this.MnuSave.` proposed nothing, `MnuSave_Clik()` went
 * unremarked, and a menu item called `Actions` was a collision nothing looked
 * for. Three copies of *what does this form have*, all drifted to the same wrong
 * answer -- which is the argument for having one, made over again.
 *
 * Neither check parses JavaScript, and that is what makes this possible at all:
 * a `.form` says what every control *is*, which is the type declaration an
 * editor for this language would otherwise have to infer.
 *
 * **This is the library's copy, and it is the one the IDE and `bintana check`
 * both run.** The IDE loads it through `uses: ["check"]`; the command line loads
 * it through `tools/check`. There is no second copy to keep in step.
 */
"use strict";

/* `this.Name.Member`, and a method that looks like a handler -- `Name_Event(` at
 * the start of a line, which is how every handler in every project of this
 * language is written. Compiled once and shared: a `Regex` remembers nothing
 * between calls, so one pass cannot resume where another stopped. */
const NAMES_MEMBER  = new Regex("\\bthis\\.([A-Za-z_$][\\w$]*)\\.([A-Za-z_$][\\w$]*)");
/* `this.Name.` -- a member read off a member of the form, which is how a
 * control is used: what `strangers` asks about. */
const NAMES_THIS    = new Regex("\\bthis\\.([A-Za-z_$][\\w$]*)[ \\t]*\\.");
const NAMES_HANDLER = new Regex(
    "^[ \\t]*([A-Za-z_$][\\w$]*)_([A-Za-z_$][\\w$]*)[ \\t]*\\(", { Multiline: true });

/*
 * A call: the target, dotted or not, and the parenthesis. The guard in front
 * refuses a `.`, so `x.setTimeout(` is somebody else's member and not a name of
 * this language's. Anchored on a character class rather than a lookbehind, which
 * is a thing this dialect of `Regex` has and this tree uses elsewhere.
 */
/*
 * The shapes asked about **at a place** in the text, with `IsMatchAt`.
 *
 * Never `^` on `code.slice(at)` or `$` on `code.slice(0, at)`: that is a copy
 * and a scan of the file per question, and `globalUses` asked it at every use
 * of a global's method -- `bintana check tests/widgets` (40 000 lines) took
 * 5 min 51 s, 340 s of it there, and `Live` runs the same pass on the file
 * being typed in (docs/agents/profiling.md). What follows a place is the
 * pattern from there; what must come before it is a lookbehind.
 */
/* A method declared in a class body: what is before its name ends a line or
 * a member (or says `static`, `async`, `get`, `set`) -- asked of the one line
 * -- and what follows the name is its parameters and the opening brace. */
const METHOD_BEFORE = new Regex("(?:^|[{};]|\\bstatic|\\basync|\\bget|\\bset)$");
const METHOD_DECLARATION = new Regex("[A-Za-z_$][\\w$]*\\s*\\([^)]*\\)\\s*\\{");
/* What follows a method read as a value: a member of it that a function does
 * not answer for (`.length` included, which no program means), or an index. */
const METHOD_READ_AFTER = new Regex("[ \\t]*(?:\\[|\\.(?!(?:call|apply|bind)\\b)[A-Za-z_$])");
/* What stands before the iterable of a `for (… of X)`, and closes it after. */
const FOR_OF_BEFORE = new Regex("(?<=\\bof[ \\t]+)");
const CLOSES_AFTER  = new Regex("[ \\t]*\\)");
/* What follows a member being assigned: `File.Read = …`, and not `==`. */
const ASSIGNED_AFTER = new Regex("[ \\t]*=[^=]");
/* What follows a name that is called, through any members: `(`, or `.log(`. */
const CALLED_AFTER = new Regex("^(?:\\.[A-Za-z_$][\\w$]*)*[ \\t]*\\(");

/* `Owner.Verb(` -- the call an options object can be handed to. */
const VERB_CALL = new Regex(/(^|[^\w$.])([A-Z][\w$]*)\.([A-Z][\w$]*)\s*\(/);
/* `let b = new Button(`, and `b.On("Click"` with or without `this.`. */
/* `Grid.Columns = [` and `this.Grid.CurrentCell = {`: a property given objects. */
const OBJECT_ASSIGN = new Regex(/(?<![\w$.])((this\.)?([A-Za-z_$][\w$]*)\.([A-Z]\w*)\s*=\s*)[\[{]/);
const NEW_WIDGET = new Regex(/\b(?:const|let)\s+([A-Za-z_$][\w$]*)\s*=\s*new\s+([A-Z][\w$]*)\s*\(/);
const ON_EVENT   = new Regex(/(^|[^\w$.])(this\.)?([A-Za-z_$][\w$]*)\.On\(\s*["'`]([A-Za-z]+)["'`]/);
const SPACE     = new Regex(/\s/);
const SPREAD    = new Regex(/^\s*\.\.\./);
const OPTIONAL  = new Regex(/^\[|\]$/);
const PARENS    = new Regex(/^\(|\)$/);

/* What runs a literal: its own method after it, or a string method it is the
 * first argument of. Read on the blanked text, where a literal is spaces. */
const LITERAL_METHOD = new Regex(/^\s*\.\s*(test|exec)\s*\(/);
const STRING_METHOD  = new Regex(/\.\s*(replace|replaceAll|split|match|matchAll|search)\s*\(\s*$/);

const NAMES_CALL = new Regex(
    "(?:^|[^A-Za-z0-9_$.])([A-Za-z_$][\\w$]*(?:\\.[A-Za-z_$][\\w$]*)*)[ \\t]*\\(",
    { Multiline: true });

/*
 * A control built in code and named where it is built.
 *
 * A handler is `Name_Event` on the form, and a control made in a method joins
 * the form by name exactly as one declared in the `.form` does -- `Btn.Name =
 * "Save"` is the line that makes `Save_Click` reachable. The two shapes below
 * are the ones every project in this tree writes; the point of reading them
 * over the **whole project** is that the control and its handler need not live
 * in the same file: `Workspace.js` builds the IDE's `WidgetTree`, and
 * `MainForm.js` handles `WidgetTree_Select`.
 */
const BUILT_NAME = new Regex(
    "\\.Name[ \\t]*=[ \\t]*[\"']([A-Za-z_$][\\w$]*)[\"']", { Multiline: true });
const BUILT_THIS = new Regex(
    "\\bthis\\.([A-Za-z_$][\\w$]*)[ \\t]*=[^=]", { Multiline: true });
/* A member assigned on anything, `x.name = …` or `x.name ??= …`. */
const ASSIGNED = new Regex(
    "\\.([A-Za-z_$][\\w$]*)[ \\t]*(?:=[^=]|\\?\\?=|\\|\\|=)", { Multiline: true });

/*
 * `Global.Member`: a name read off another one, the left side not itself a
 * member of something (`x.File.Load` is somebody's property). Over blanked
 * text; `?.` is not matched, since it already asks whether the member is there.
 */
const NAMES_DOTTED = new Regex(
    "(?:^|[^A-Za-z0-9_$.])([A-Za-z_$][\\w$]*)\\.([A-Za-z_$][\\w$]*)", { Multiline: true });

/* What every function has, and so every class and every global that is one:
 * `Members` lists what the runtime documents, and these it does not. */
const FUNCTION_OWN = new Set(["prototype", "name", "length", "call", "apply", "bind",
                              "constructor", "toString", "valueOf"]);

/*
 * The language's own globals, which the specification fixes and the runtime
 * does not document: `Members("Date")` answers the one member the runtime
 * wrote a line for (`UTC`) and not `now` or `parse`, so asking it about these
 * was 76 false findings over this tree. The runtime's globals are the ones
 * worth the check; these are left to the language.
 */
const LANGUAGE_GLOBALS = new Set([
    "Array", "ArrayBuffer", "Atomics", "BigInt", "BigInt64Array", "BigUint64Array",
    "Boolean", "DataView", "Date", "Error", "EvalError", "FinalizationRegistry",
    "Float16Array", "Float32Array", "Float64Array", "Function", "Int8Array",
    "Int16Array", "Int32Array", "Intl", "Iterator", "JSON", "Map", "Math", "Number",
    "Object", "Promise", "Proxy", "RangeError", "ReferenceError", "Reflect", "RegExp",
    "Set", "SharedArrayBuffer", "String", "Symbol", "SyntaxError", "TypeError",
    "URIError", "Uint8Array", "Uint8ClampedArray", "Uint16Array", "Uint32Array",
    "WeakMap", "WeakRef", "WeakSet", "AggregateError", "SuppressedError",
    "DisposableStack", "AsyncDisposableStack",
]);

/* `typeof X`: the file asks whether a name exists. Over blanked text, so a
 * `typeof` in a comment excuses nothing. */
const TYPEOF_NAME = new Regex("\\btypeof[ \\t(]*([A-Za-z_$][\\w$]*)", { Multiline: true });

/* How many single-character edits turn one word into the other -- insertions,
 * deletions, substitutions and a swap of two neighbours, which is the typo a
 * hand makes most. Two rows at a time; the words are identifiers. */
function editDistance(a, b) {
    let prev2 = null;
    let prev  = Array.from({ length: b.length + 1 }, (_, j) => j);

    for (let i = 1; i <= a.length; i++) {
        const row = [i];
        for (let j = 1; j <= b.length; j++) {
            let d = Math.min(prev[j] + 1, row[j - 1] + 1,
                             prev[j - 1] + (a[i - 1] === b[j - 1] ? 0 : 1));
            if (prev2 && i > 1 && j > 1 && a[i - 1] === b[j - 2] && a[i - 2] === b[j - 1])
                d = Math.min(d, prev2[j - 2] + 1);
            row.push(d);
        }
        prev2 = prev;
        prev  = row;
    }
    return prev[b.length];
}

/* The one name close enough to be what was meant, or `""`. One edit for a
 * short word and two from five letters on -- a three-letter name is one edit
 * away from too many others to suggest any -- and a tie says nothing rather
 * than picking. Case is the cheapest mistake and is tried first. */
function nearest(name, candidates) {
    const lower = name.toLowerCase();
    if (name.length < 3) return "";
    let best = "", bestD = name.length >= 5 ? 3 : 2, tie = false;

    for (const c of candidates) {
        if (c === name || Math.abs(c.length - name.length) >= bestD) continue;
        const d = c.toLowerCase() === lower ? 0 : editDistance(name, c);
        if (d < bestD) { best = c; bestD = d; tie = false; }
        else if (d === bestD && c !== best) tie = true;
    }
    return best && !tie ? best : "";
}

/* The words that make a call-shaped token a declaration rather than a call. A
 * project may define its own `setTimeout`, and the runtime's table knows nothing
 * about that -- so these are asked of the word in front and then ignored. */
const DECLARING  = new Regex(/^(function|class|const|let|var)$/);
/* `import { Job as JobA } from`, and an `export { … } from`: the clause that
 * says whose a name is. */
const CHOOSING   = new Regex(/\b(?:import|export)\b[^;(){}=]*\{[^{}]*\}\s*from\b/);

/* A file as the runtime's messages name it: relative to the project as the
 * tabs already are, and a library's as `<library>/<file>`. */
function shownPath(f) {
    if (!new Regex(/^([A-Za-z]:)?[\\/]/).IsMatch(f))
        return f.replaceAll("\\", "/");
    return Path.Join(Path.Name(Path.Parent(f)), Path.Name(f)).replaceAll("\\", "/");
}

/* "A.js and B.js", "A.js, B.js and C.js": as the runtime lists them. */
function listed(files) {
    const who = files.map(shownPath);
    return who.length === 2 ? who.join(" and ")
         : `${who.slice(0, -1).join(", ")} and ${who[who.length - 1]}`;
}

/* How many characters -- code points, as the editor counts them -- are between
 * two UTF-16 indices. A surrogate pair is one character on screen and two in
 * the string, and a diagnostic on a line with an emoji before it has to say
 * the column the cursor would. */
function charsBetween(text, from, to) {
    let n = 0;

    for (let i = from; i < to; ) {
        const c = text.charCodeAt(i);
        i += (c >= 0xD800 && c <= 0xDBFF && i + 1 < to) ? 2 : 1;
        n++;
    }
    return n;
}

/* Where a match is, in the editor's units: line 1-based, column and length in
 * characters. `Regex` reports UTF-16 indices, which is what `Text.LineOf`
 * takes; `column` is what `Select` and `Diagnostic` take. */
/* The top-level pieces between `open` (a bracket) and its match -- or `end`
 * -- as `[{ start, end }]`, read on blanked code so a string's commas are
 * not commas. */
function topArguments(code, open, end = -1) {
    const close = end >= 0 ? end : matching(code, open);
    if (close < 0) return [];
    const out = [];
    let depth = 0, start = open + 1;
    for (let i = open + 1; i < close; i++) {
        const c = code[i];
        if (c === "(" || c === "[" || c === "{") depth++;
        else if (c === ")" || c === "]" || c === "}") depth--;
        else if (c === "," && depth === 0) { out.push({ start, end: i }); start = i + 1; }
    }
    if (code.slice(start, close).trim()) out.push({ start, end: close });
    return out;
}

/* `bta_options_refuse`'s sentence, in the runtime's words. */
export function noOption(what, key, options) {
    const near = nearest(key, new Set(options));
    return near ? `${what} has no option ${key}: did you mean ${near}?`
                : `${what} has no option ${key}: its options are ${[...options].join(", ")}`;
}

/* Where the bracket at `open` closes, or -1. */
function matching(code, open) {
    let depth = 0;
    for (let i = open; i < code.length; i++) {
        const c = code[i];
        if (c === "(" || c === "[" || c === "{") depth++;
        else if (c === ")" || c === "]" || c === "}") {
            depth--;
            if (depth === 0) return i;
        }
    }
    return -1;
}

/* A signature's parameters at its top level: `(a, [{ B, C }], d)` is three. */
function splitParams(sig) {
    const inner = PARENS.Replace(sig, "");
    const out = [];
    let depth = 0, cur = "";
    for (const ch of inner) {
        if (ch === "[" || ch === "{" || ch === "(") depth++;
        if (ch === "]" || ch === "}" || ch === ")") depth--;
        if (ch === "," && depth === 0) { out.push(cur.trim()); cur = ""; continue; }
        cur += ch;
    }
    if (cur.trim()) out.push(cur.trim());
    return out;
}

function placeAt(text, index, length) {
    const line  = Text.LineOf(text, index);
    const start = text.lastIndexOf("\n", index - 1) + 1;

    return {
        line,
        column: charsBetween(text, start, index) + 1,
        length: charsBetween(text, index, index + length),
    };
}

export class Names {

    /** @param {object} host what this process can answer beyond a widget class:
     * `componentEvents(type)` for a project component, `componentKeys(type,
     * property)` for the keys an object it holds may have, and `owners()` for the
     * names two modules export; `declaredClasses()`, what `Names.declaredClasses`
     * read of the program, and `complete()`, whether `answers()` is every name
     * the program has. All are optional; without them the checks that need them
     * say nothing rather than guess. */
    constructor(host = {}) {
        this.host = host;

        /* The runtime's widget classes. `MenuItem` and `Action` are not in this
         * set -- they are not widgets -- but their classes answer too now, so
         * `runtimeType` is the question the checks ask rather than this set. */
        this.widgets = new Set(Widget.Types());

        /*
         * The names this language took, read once: the runtime's own table, and
         * a set of its keys because the question is asked once per call-shaped
         * token in a file. `Check` builds the same table over the whole
         * project, and the alternative -- a list of taken names written here --
         * would be a second answer that goes stale the moment the runtime takes
         * one more, which is the mistake this whole module is arranged against.
         */
        this.replaced = Runtime.Replacements();
        this.retired  = new Set(Dictionary.Keys(this.replaced));

        /*
         * The names a control built in code gives itself, over the whole
         * project. `Check` hands them in before its pass, and because `Live`
         * shares this instance it reads the same answer -- a handler for a
         * control built in another module is not an orphan.
         */
        this.builtNames = null;
        this.assigned   = null;   /* `setAssigned`; the same-file reading until then */
        this.texts      = null;   /* `setTexts`, on the same terms */
    }

    /*
     * The names a project's text gives a control it builds: `btn.Name = "Save"`
     * and `this.Btn = new Button()`. `Check` calls this once over every `.js`
     * it is about to read; a caller with one file can hand in that file alone,
     * which is the old same-file answer.
     */
    static builtIn(texts) {
        const out = new Set();

        for (const text of texts || []) {
            for (const m of BUILT_NAME.Matches(text)) out.add(m.Group(1));
            for (const m of BUILT_THIS.Matches(text)) out.add(m.Group(1));
        }
        return out;
    }

    /* What `orphan` consults before it calls a handler dead. `null` goes back to
     * the same-file reading, which is what a caller that never walks a project
     * gets. */
    setBuiltNames(names) {
        this.builtNames = names || null;
    }

    /*
     * Every member name the project's text assigns to anything: `dlg.record =
     * …` in a dialog's static `ask`, `this.ide.document = …` in a module. A
     * form is an object a program hangs fields on from outside, and a field
     * set that way is a member `strangers` cannot see in the class itself.
     * `Check` hands it in over every `.js`, as it does `builtIn`.
     */
    static assignedIn(texts) {
        const out = new Set();

        for (const text of texts || [])
            for (const m of ASSIGNED.Matches(text)) out.add(m.Group(1));
        return out;
    }

    setAssigned(names) {
        this.assigned = names || null;
    }

    /* Every class the project's text declares, and what it extends: what
     * `shadowing` walks to find the runtime class under a class declared in
     * another file. `Check` hands in every `.js`; one file is its own answer. */
    static classTree(texts) {
        const out = new Map();
        for (const text of texts || []) {
            let syms;
            try { syms = Source.Symbols(text); } catch (e) { continue; }
            for (const { Name, Super } of Heritage.supers(syms)) out.set(Name, Super);
        }
        return out;
    }

    setClassTree(tree) {
        this.classTree = tree || null;
    }

    /*
     * A member declared twice in one class: `describe(design, widget)` and,
     * forty lines on, `describe(args)`. JavaScript takes the later one without
     * a word, so the earlier is never reached and every call meant for it runs
     * the other -- the IDE's control port lost `ide_state` that way, and the
     * error it threw pointed at a line in neither. A getter beside a setter of
     * the same name is the one pairing that is meant; a static and an instance
     * member live apart. A field and a method of one name are the same
     * collision, the field winning on every instance.
     */
    *twice(text, file, caret) {
        let syms;
        try { syms = Source.Symbols(text); } catch (e) { return; }

        const kinds = { Method: "value", Field: "value", Getter: "get", Setter: "set",
                        Static: "value", StaticGetter: "get", StaticSetter: "set" };
        const words = { Method: "method", Field: "field", Getter: "getter", Setter: "setter",
                        Static: "static method", StaticGetter: "static getter",
                        StaticSetter: "static setter" };
        const seen = new Map();
        for (const sym of syms) {
            if (!sym.Parent || !sym.Name || !Dictionary.Has(kinds, sym.Kind)) continue;
            const side = sym.Kind.startsWith("Static") ? "static" : "instance";
            const key  = `${sym.Parent}\u0000${side}\u0000${sym.Name}`;
            const was  = seen.get(key) || [];

            const slot  = kinds[sym.Kind];
            const clash = was.find((w) => slot === "value" || kinds[w.Kind] === "value" ||
                                          kinds[w.Kind] === slot);
            if (clash) {
                /* A field is set on every instance, so it wins whichever comes
                   first; anything else, the later declaration does. */
                const field = [sym, clash].find((s) => s.Kind === "Field");
                const other = field === sym ? clash : sym;
                const text  = field && other.Kind !== "Field"
                    ? `${sym.Parent}.${sym.Name} is both a field (line ${field.Line}) and a ` +
                      `${words[other.Kind]} (line ${other.Line}): the field is set on every ` +
                      "instance, so the other is never reached -- rename one of them"
                    : `${sym.Parent}.${sym.Name} is declared again: the ${words[sym.Kind]} ` +
                      `here replaces the ${words[clash.Kind]} on line ${clash.Line}, ` +
                      "which is never reached -- rename one of them";
                yield { kind: "Error", file, line: sym.Line, text: text };
            }
            was.push(sym);
            seen.set(key, was);
        }
    }

    /*
     * A script's top-level name that a library the program uses already
     * exports. An export is a binding nobody may declare again, so the program
     * stops at load -- `TypeError: cannot define variable 'McpCall'`, on line
     * 1 -- the day the library is named in `uses`, and nothing before the run
     * said so (`tests/headless/projects/clash` is the case). A module's top
     * level is its own and collides
     * with nothing, so only a script is asked. `host.libraryOwners()` is the
     * libraries' exports (`Owners.of` over their sources); a host without it
     * says nothing.
     */
    *libraryClash(text, file, caret) {
        const exported = this.host.libraryOwners ? this.host.libraryOwners() : null;
        if (!exported || !exported.size) return;

        let syms;
        try { syms = Source.Symbols(text); } catch (e) { return; }
        const published = Owners.published(syms);
        if (published.module) return;

        const said = new Set();
        for (const name of [...published.tops, ...published.classes]) {
            if (said.has(name) || !exported.has(name)) continue;
            said.add(name);
            const sym = syms.find((s) => s.Name === name && !s.Parent &&
                (s.Kind === "Function" || s.Kind === "Class" || s.Kind === "Variable"));
            const line = sym ? sym.Line : 0;
            yield {
                kind: "Error", file, line,
                text: `'${name}' is exported by the library ${shownPath(exported.get(name)[0])}, ` +
                      "and an export cannot be declared again: the program stops at " +
                      `load (cannot define variable '${name}') -- rename this one`,
            };
        }
    }

    /*
     * **A member that hides a control's with another shape.** Every control
     * is one object with one table of names, and a component or a form of
     * the project extends one: declaring `Expand(key)` on it hides the
     * `Expand` every control has, the layout property -- and works, until a
     * `.form` says `Expand: true`, which puts a boolean on that control and
     * the method is gone. A property over a method is the verb the base
     * loses: `Remove(index)` on six controls hid the `Remove()` that takes a
     * control out of its container. The runtime's own classes are held to
     * this by `tests/api.sh`; this is the same rule for the project's.
     *
     * Said when the kinds differ (a method against a property) or a method
     * takes another number of parameters. The same shape is an override and
     * is left alone, and so is an arity the base leaves open (`[x]`,
     * `...rest`) -- the rule is no wider than what a parser can tell.
     */
    *shadowing(text, file, caret) {
        let syms;
        try { syms = Source.Symbols(text); } catch (e) { return; }

        const supers = new Map(this.classTree || []);
        for (const sym of syms)
            if (sym.Kind === "Class" && sym.Name) supers.set(sym.Name, sym.Super || "");

        const known = new Map();
        const membersOf = (name) => {
            if (!known.has(name)) {
                let list = null;
                try { list = Widget.Members(name); } catch (e) { list = null; }
                known.set(name, list);
            }
            return known.get(name);
        };
        /* Up the chain to the first class the runtime answers for. */
        const baseOf = (cls) => {
            let at = supers.get(cls);
            for (let hops = 0; at && hops < 32; hops++) {
                const list = membersOf(at);
                if (list) return { name: at, list };
                at = supers.get(at);
            }
            return null;
        };

        const said = new Set();
        for (const sym of syms) {
            if (!sym.Parent || !(sym.Kind === "Method" || sym.Kind === "Getter" || sym.Kind === "Setter"))
                continue;
            const first = sym.Name.charAt(0);
            if (!(first >= "A" && first <= "Z")) continue;
            if (said.has(`${sym.Parent}.${sym.Name}`)) continue;

            const base = baseOf(sym.Parent);
            const b    = base ? base.list.find((m) => m.Name === sym.Name) : null;
            if (!b) continue;

            const mine   = sym.Kind === "Method" ? "method" : "property";
            const theirs = b.Kind === "Method" ? "method" : "property";
            const sig    = b.Signature || "()";
            let   why    = "";

            if (mine === "method" && theirs === "property")
                why = `${sym.Parent}.${sym.Name}${sym.Params} hides ${base.name}'s ` +
                      `${sym.Name}, a property every control has: a .form or a ` +
                      `program assigning ${sym.Name} puts a value on that control ` +
                      `and the method is gone -- name it for what it does`;
            else if (mine === "property" && theirs === "method")
                why = `${sym.Parent}.${sym.Name} hides ${base.name}.${sym.Name}${sig}, ` +
                      `a method every control has: whatever calls it on this ` +
                      `control gets the property -- name it for what it is`;
            else if (mine === "method" && !sig.includes("[") && !sig.includes("...") &&
                     !(sym.Params || "").includes("...") &&
                     paramCount(sym.Params) !== paramCount(sig))
                why = `${sym.Parent}.${sym.Name}${sym.Params} hides ` +
                      `${base.name}.${sym.Name}${sig} with another signature: code ` +
                      `calling the control's own ${sym.Name} on this one gets ` +
                      `this one -- name it for what it does`;
            if (!why) continue;

            said.add(`${sym.Parent}.${sym.Name}`);
            yield { kind: "Warning", file, line: sym.Line, text: why };
        }
    }

    /* Whether the runtime can answer for this type with no window: every widget,
     * and the two classes a `.form`'s loader makes. */
    runtimeType(type) {
        return this.widgets.has(type) || type === MENU_ITEM_TYPE || type === ACTION_TYPE;
    }

    /*
     * Every problem the text has against that table.
     *
     * `caret` is an offset into the text, or `-1` for *nobody is typing in this*
     * -- which is what a project pass is. A match the caret is inside is never
     * reported: a diagnostic about the token the cursor is in is a diagnostic
     * about something still being typed.
     */
    check(text, controls, file, caret) {
        return [...this.members(text, controls, file, caret),
                ...this.strangers(text, controls, file, caret),
                ...this.handlers(text, controls, file, caret)];
    }

    /*
     * `this.Labl1.Text = ...` in a form whose label is `Label1`: a name the
     * form does not have, which is a `TypeError` (*cannot set property 'Text'
     * of undefined*) the first time the line runs.
     *
     * **It was the first mistake of a fresh project and nothing saw it.**
     * `members` asks only about a name the `.form` declares, so a misspelt
     * control was skipped as *not a control* and went through the whole check,
     * measured 2026-11-25: a new project, one button, one typo, *nothing wrong
     * with the project* and then the error dialog.
     *
     * What `this` can answer to in a form's own class is known here: the
     * controls, menus and actions the `.form` binds, what the runtime's `Form`
     * has, what the class declares (methods, getters, fields), and what the
     * program assigns -- `this.x = …` anywhere in the project, or a control
     * built in code and named `"X"`. **A name in quotes anywhere in the file is
     * excused**, because `this[name]` and `Name = "X"` make members out of
     * strings and a check that cannot follow that should not guess.
     *
     * Asked only inside a class that extends `Form` itself -- one that extends
     * another form of the project has that one's members too, which this file
     * does not show -- and only when the table has any: `Live` asks before
     * the completion has read the `.form`, and an empty table would make every
     * control a stranger.
     */
    *strangers(text, controls, file, caret) {
        if (!controls || !controls.length) return;

        let syms;
        try { syms = Source.Symbols(text); } catch (e) { return; }

        /* The lines of each class that extends `Form`: from its declaration to
         * the next top-level class, since a symbol carries no end. */
        const classes = syms.filter((s) => s.Kind === "Class" && !s.Parent)
                            .sort((a, b) => a.Line - b.Line);
        const ranges = [];
        classes.forEach((c, i) => {
            if (c.Super === "Form")
                ranges.push([c.Line, i + 1 < classes.length ? classes[i + 1].Line - 1
                                                            : Infinity, c.Name]);
        });
        if (!ranges.length) return;

        const known = new Set(controls.map((c) => c.name));
        for (const s of syms) if (s.Name) known.add(s.Name);
        /* The project's answers and **this text's own**: the project pass is
         * the files as they were, and `Live` asks about the text being typed,
         * where `this.cache = {}` two lines up is already an answer. */
        const mine = new Set([...Names.builtIn([text]), ...Names.assignedIn([text])]);
        const answered = (name) => mine.has(name) ||
            (this.builtNames && this.builtNames.has(name)) ||
            (this.assigned && this.assigned.has(name));

        const code = Lex.blank(text);
        const seen = new Set();

        for (const m of NAMES_THIS.Matches(code)) {
            if (underCaret(m, caret)) continue;

            const name = m.Group(1);
            if (known.has(name) || answered(name) || seen.has(name)) continue;
            if (Widget.Member("Form", name) !== "") continue;
            if (new Regex(`["'\`]${Regex.Escape(name)}["'\`]`).IsMatch(text)) continue;

            const at    = placeAt(text, m.Index, m.Value.length);
            const owner = ranges.find((r) => at.line > r[0] && at.line <= r[1]);
            if (!owner) continue;

            /* Said once per name: a typo used on six lines is one mistake. */
            seen.add(name);
            const near = nearest(name, new Set(controls.map((c) => c.name))) ||
                         nearest(name, known);

            yield {
                kind: "Warning",
                file,
                line: at.line,
                column: at.column,
                length: at.length,
                text: `${owner[2]} has no control or member ${name}: this line ` +
                      `fails when it runs` + (near ? ` -- did you mean ${near}?` : ""),
            };
        }
    }

    /*
     * `setTimeout(fn, 100)` and `Object.assign(a, b)`: a name this language
     * has taken, said with the word to write instead.
     *
     * **It is asked of call targets and of nothing else, which is half of the
     * safety of it.** A bare-identifier scan would report a property
     * (`x.setTimeout`), a key (`{ setTimeout: 1 }`), a declaration
     * (`function setTimeout()`) and every mention inside a string or a comment --
     * and a check that says so is a check somebody switches off, which is what
     * `handlers()`'s paragraph is about. A call is the shape every one of these
     * takes when a person reaches for one:
     *
     *     NAMES_CALL  the guard refuses a `.` in front, so a method on somebody
     *             else's object is not ours to complain about -- and a dotted
     *             target is not in the table either, whose keys are a bare
     *             global or an `Object.` one, so `host.setTimeout(0)` cannot
     *             match a row whatever it is called
     *     DECLARING  the five words that make a call-shaped token a *declaration*
     *             instead: a project is allowed to define its own `setTimeout`,
     *             and the table knows nothing about that
     *
     * **And the other half is that the scan is run over `Lex.blank`ed
     * text.** The two guards above read the text, and text is where prose
     * lives: it reported `setTimeout(fn, 1)` out of a comment *and* out of a
     * string, out of the fixture written to prove it would not -- and the
     * assertion that said so was passing because the pass never looked at that
     * file, which is the `p_names` note there. Blanking costs one walk, keeps
     * every offset, and gives the two guards something they can be right about.
     *
     * An `""` replacement is reported too, and differently: there is no word for
     * that thing here, which is worth saying out loud rather than leaving as a
     * bare `ReferenceError` at the next run.
     */
    /*
     * **A literal runs nothing here but a `Regex`.** `/x/.test(s)` and
     * `s.replace(/x/, y)` refuse at run time naming the `Regex` call to write
     * (the end of rad.js); this says the same before the run, where the
     * literal is. A literal handed to `new Regex(` is the pattern and nothing
     * else, and one kept in a variable is only known when it runs.
     */
    *literalRuns(text, file, caret, code) {
        for (const lit of Lex.regexes(text)) {
            if (caret >= lit.Index && caret <= lit.End) continue;
            const shown = text.slice(lit.Index, lit.End);
            const all   = shown.slice(shown.lastIndexOf("/")).includes("g");
            const after = LITERAL_METHOD.Match(code.slice(lit.End, lit.End + 40));
            const before = STRING_METHOD.Match(code.slice(Math.max(0, lit.Index - 40), lit.Index));
            let sentence = "";
            if (after) {
                const use = after.Group(1) === "test" ? "IsMatch(text)" : "Match(text)";
                sentence = `${shown}.${after.Group(1)}(text) is not part of this language: ` +
                           `use new Regex(${shown}).${use}`;
            } else if (before) {
                const verb = before.Group(1);
                const use = verb === "split" ? "Split(text)"
                          : verb === "matchAll" ? "Matches(text)"
                          : verb === "match" ? (all ? "Matches(text)" : "Match(text)")
                          : verb === "search" ? "Match(text), and its Index"
                          : verb === "replaceAll" || all ? "Replace(text, replacement)"
                          : "Replace(text, replacement, 1)";
                const more = verb === "replace" || verb === "replaceAll" ? ", …" : "";
                sentence = `text.${verb}(${shown}${more}) is not part of this language: ` +
                           `use new Regex(${shown}).${use}`;
            }
            if (!sentence) continue;
            const at = placeAt(text, lit.Index, lit.End - lit.Index);
            yield { kind: "Warning", file, line: at.line, column: at.column,
                    length: at.length, text: sentence };
        }
    }

    /*
     * **A key the verb does not take**, in the `{ }` handed where its options
     * go: `Exec.Run(argv, { Timout: 5000 })` runs with no timeout, or is
     * refused when it runs, depending on the verb. The keys are the member's
     * own `@options` (`Widget.Members`' `Options`), the list the IDE offers
     * inside the same braces, so what is offered and what is accepted are one
     * list. A spread, a computed or quoted key and a verb of an instance are
     * left alone: what they hold is only known when the line runs.
     */
    *optionKeys(text, file, caret, code) {
        if (!this.globalNames) this.globalNames = new Set(Runtime.Globals());
        for (const m of VERB_CALL.Matches(code)) {
            const owner = m.Group(2), member = m.Group(3);
            if (!this.globalNames.has(owner) || LANGUAGE_GLOBALS.has(owner)) continue;
            const verb = this.globalOptions(owner).get(member);
            if (!verb) continue;

            const open = m.Index + m.Value.length - 1;
            const args = topArguments(code, open);
            const arg  = args[verb.index];
            if (!arg) continue;
            let at = arg.start;
            while (at < arg.end && SPACE.IsMatch(code[at])) at++;
            if (code[at] !== "{") continue;

            yield* this.keysAt(text, file, caret, code, at, verb.options, `${owner}.${member}`);
        }
    }

    /* The keys written in the `{` at `at` that are none of `options`, said as the
     * runtime says them of `what`. */
    *keysAt(text, file, caret, code, at, options, what) {
        const close = matching(code, at);
        if (close < 0) return;
        const keys = [];
        for (const seg of topArguments(code, at, close)) {
            const piece = code.slice(seg.start, seg.end);
            if (SPREAD.IsMatch(piece)) return;
            const key = new Regex(/^\s*([A-Za-z_$][\w$]*)\s*(:|$)/).Match(piece);
            if (!key) continue;
            keys.push({ name: key.Group(1), index: seg.start + key.Index +
                        key.Value.indexOf(key.Group(1)) });
            /* A menu's items hold items. */
            if (key.Group(1) === "children" && options.has("children")) {
                let list = seg.start + key.Index + key.Value.length;
                while (list < seg.end && SPACE.IsMatch(code[list])) list++;
                if (code[list] === "[")
                    yield* this.objectsAt(text, file, caret, code, list, options, what);
            }
        }
        for (const k of keys) {
            if (options.has(k.name)) continue;
            if (caret >= k.index && caret <= k.index + k.name.length) continue;
            const here = placeAt(text, k.index, k.name.length);
            yield {
                kind: "Warning",
                file,
                line: here.line,
                column: here.column,
                length: here.length,
                text: noOption(what, k.name, options),
            };
        }
    }

    /*
     * **The same of an object assigned to a property**: `Grid.Columns = [{ text:
     * "Name" }]` is refused when the line runs. The keys are the property's own
     * `@options`, of each object of a list written there or of the one object;
     * the control is known where `events` knows it, and a list built elsewhere
     * is left alone.
     */
    *propertyKeys(text, controls, file, caret, code, typeAt) {
        for (const m of OBJECT_ASSIGN.Matches(code)) {
            const type = typeAt(!!m.Group(2), m.Group(3));
            if (!type) continue;
            const options = this.keysOf(type, m.Group(4));
            if (!options) continue;

            const open = m.Index + m.Value.length - 1;
            const what = `${type}.${m.Group(4)}`;
            if (code[open] === "[") yield* this.objectsAt(text, file, caret, code, open, options, what);
            else                    yield* this.keysAt(text, file, caret, code, open, options, what);
        }
    }

    /* `keysAt` of each object written in the list that opens at `open`. */
    *objectsAt(text, file, caret, code, open, options, what) {
        for (const seg of topArguments(code, open)) {
            let at = seg.start;
            while (at < seg.end && SPACE.IsMatch(code[at])) at++;
            if (code[at] === "{") yield* this.keysAt(text, file, caret, code, at, options, what);
        }
    }

    /* The keys an object `type.key` holds may have, or `null`: the class
     * table's, and for a component the ones its own source declares
     * (`componentKeys`, from the host). */
    keysOf(type, key) {
        return FormValues.keysOf(type, key) ||
               (this.host.componentKeys && this.host.componentKeys(type, key)) || null;
    }

    /* Why a class name written with a dot is refused, in the words of the
     * runtime's own lookup, or `""` for a name with none. */
    static dotted(name) {
        const at = name.lastIndexOf(".");
        return at < 0 ? ""
            : `${name} is not a class name, a class goes by its own name with no dot: ` +
              `write ${name.slice(at + 1)}`;
    }

    /*
     * Why a control of a `.form` cannot be made of that type, or `""` when it
     * can -- or when nothing here can say: a library that is not installed or
     * that has a native half may bring the class (`host.complete`).
     */
    notAControl(type) {
        if (this.widgets.has(type)) return "";
        const wont   = "the form will not load";
        const dotted = Names.dotted(type);
        if (dotted) return `${dotted}: ${wont}`;
        const rivals = this.rivals(type);
        if (rivals)
            return `${type} is exported by ${rivals}, and a .form cannot say which: ` +
                   `${wont} until one of them has another name`;

        const answers = this.host.answers ? this.host.answers() : null;
        if (!answers || !this.host.complete || !this.host.complete()) return "";
        if (answers.known.has(type)) return "";

        if (FormPart.Types().includes(type))
            return `${type} is not a control, and ${wont}: it goes in "components"`;
        if (answers.kept && answers.kept.has(type))
            return `${type} is declared in ${answers.kept.get(type).map(shownPath).join(" and ")} ` +
                   `and not exported: ${wont}`;
        const near = nearest(type, new Set([...this.widgets, ...answers.known]));
        return `${type} is not a control of the runtime, of a library in uses or of the ` +
               `project, and ${wont}` + (near ? `: did you mean ${near}?` : "");
    }

    /*
     * The runtime class a property of a control answers from: the control's own
     * type, or the one a component of the project or of a library is built on.
     * `""` when no class in the chain has it, and `null` when nothing here can
     * say: a class that declares the property itself (its setter is the
     * program's), one declared twice, one whose base is not read, and one whose
     * source mentions the word at all -- a component may read `this.Title`
     * with no more declaration than that.
     */
    propertyOwner(type, key) {
        const declared  = this.host.declaredClasses ? this.host.declaredClasses() : null;
        let   mentioned = false;
        let   at        = type;
        for (let hops = 0; at && hops < 32; hops++) {
            if (this.widgets.has(at)) {
                if (Widget.Member(at, key) !== "") return at;
                return mentioned ? null : "";
            }
            const one = declared && declared.get(at);
            if (!one || one.twice || one.members.has(key)) return null;
            if (new Regex(`\\b${Regex.Escape(key)}\\b`).IsMatch(one.text)) mentioned = true;
            at = one.super;
        }
        return null;
    }

    /* Every class these texts declare: its members, its base and its text, for
     * `propertyOwner`. */
    static declaredClasses(texts) {
        const out = new Map();
        for (const text of texts) {
            let syms;
            try { syms = Source.Symbols(text); } catch (e) { continue; }
            for (const s of syms)
                if (s.Kind === "Class")
                    out.set(s.Name, { super: s.Super, text, members: new Set(), twice: out.has(s.Name) });
            for (const s of syms)
                if (s.Parent && s.Kind !== "Export" && out.has(s.Parent))
                    out.get(s.Parent).members.add(s.Name);
        }
        return out;
    }

    /* Every property of a class in these texts that names its keys with
     * `@options`, as `"DataGrid.Columns"` -> the set of them. */
    static declaredKeys(texts) {
        const out = new Map();
        for (const text of texts) {
            if (!text.includes("@options")) continue;
            let syms;
            try { syms = Source.Symbols(text); } catch (e) { continue; }
            for (const s of syms)
                if ((s.Kind === "Getter" || s.Kind === "Setter") && s.Options.length)
                    out.set(`${s.Parent}.${s.Name}`, new Set(s.Options));
        }
        return out;
    }

    /* A global's verbs that declare options: name -> { index of the
     * `options` parameter, the set of keys }. */
    globalOptions(name) {
        if (!this.optionCache) this.optionCache = new Map();
        if (!this.optionCache.has(name)) {
            const out = new Map();
            try {
                for (const x of Widget.Members(name) || []) {
                    if (!x.Options || !x.Options.length) continue;
                    const params = splitParams(x.Signature || "");
                    const index  = params.findIndex((p) => OPTIONAL.Replace(p, "") === "options");
                    if (index >= 0) out.set(x.Name, { index, options: new Set(x.Options) });
                }
            } catch (e) { /* nothing to say */ }
            this.optionCache.set(name, out);
        }
        return this.optionCache.get(name);
    }

    *curated(text, file, caret) {
        /* Blanked once and read twice: the match list and the word in front of
         * a name both come from the same text, and a `function` in a comment
         * must not be the one that saves a declaration. Offsets are the
         * original's, so `caret`, `m.Index` and `Text.LineOf` need no
         * translation -- that is the bargain `Lex.blank` makes. */
        const code = Lex.blank(text);
        yield* this.literalRuns(text, file, caret, code);
        yield* this.optionKeys(text, file, caret, code);

        /*
         * **Only a name that is free where it is used.** A local `const
         * document = new Document()` is the program's own, and `document.names
         * .push(…)` on it is not the browser's (bintana-draw, the day
         * `document` became a row). The runtime's scope analysis answers which
         * names are free on which line; a file it cannot read keeps the old
         * behaviour, every match reported.
         */
        let free = null;
        try {
            free = new Set(Source.FreeNames(text).map((u) => `${u.Name}:${u.Line}`));
        } catch (e) { free = null; }

        for (const m of NAMES_CALL.Matches(code)) {
            if (underCaret(m, caret)) continue;

            /* The whole dotted name first -- `Object.keys` is a row of its
             * own -- and then the object it starts with: `console.log(…)`,
             * `process.exit(…)` and `performance.now()` are calls on a name
             * the language does not have, which is the one being reported. */
            const full = m.Group(1);
            const head = full.split(".")[0];
            /* `"Exec.Run()"` is a row for the *call* of a global that is an object
             * now: `Exec.Run([...])` is `Exec.Run([...])`, and `Exec.Wait(…)` is
             * no call of `Exec`. */
            const name = this.retired.has(full) ? full
                       : head !== full && this.retired.has(head) ? head
                       : this.retired.has(`${full}()`) ? `${full}()` : "";
            if (!name) continue;
            const word = name.endsWith("()") ? name.slice(0, -2) : name;

            /*
             * The word in front of the *name*, not of the match: the match starts
             * on its guard character, and at the start of a line that character
             * is the line break -- so asking the text before the match would read
             * `function` on the line above and miss the declaration, which is the
             * one shape that must not be reported. Both sides of that question
             * come from the blanked text: a `function` in a comment must not be
             * the one that saves a declaration.
             */
            if (DECLARING.IsMatch(wordBefore(code, m.Index + m.Value.indexOf(word))))
                continue;

            /*
             * **A method of a class is declared with no keyword at all**:
             * `alert(text, options) {` in a class body is the IDE's own
             * `alert`, not the browser's. It is a name alone on its line,
             * followed by its parameters and a brace. Rare while the retired
             * names were `eval` and `setTimeout`; common once `alert`,
             * `fetch` and `window` were rows too. What stands before it is
             * the start of a line or the end of something else (`{`, `}`,
             * `;`, a `static`), and what follows is a parameter list and `{`.
             */
            const nameAt = m.Index + m.Value.indexOf(word);
            const before = code.slice(code.lastIndexOf("\n", nameAt) + 1, nameAt).trim();
            if (name === full && METHOD_BEFORE.IsMatch(before) &&
                METHOD_DECLARATION.IsMatchAt(code, nameAt))
                continue;

            const use = this.replaced[name];
            const at  = placeAt(text, m.Index, m.Value.length);
            /* A dotted row (`Object.keys`, `Text.Escape`) is on a global the
             * runtime has, which is never free; the scope question is for a
             * bare name the language took. */
            /* A call row (`Exec.Run()`) is of a global the runtime still has, so
             * it is never free either. */
            if (free && name.indexOf(".") < 0 && !name.endsWith("()") &&
                !free.has(`${name}:${at.line}`)) continue;

            yield {
                kind: "Warning",
                file,
                line: at.line,
                column: at.column,
                length: at.length,
                text: use
                    ? `${name} is not part of this language: use ${use}`
                    : `${name} is not part of this language, and nothing here ` +
                      `replaces it`,
            };
        }
    }

    /** The files that export `name`, listed as the runtime lists them, when
     * more than one does; `""` otherwise. A name in a `.form` or a `startup`
     * has no `import` to choose with, so there it is an error.
     * @returns {string} */
    rivals(name) {
        const files = this.exporters().get(name);
        return files && files.length > 1 ? listed(files) : "";
    }

    /* Every exported name with the files that export it, the project's and its
     * libraries' together: a project's `Stepper` and a library's are two
     * answers to one name like any other two. Kept while both maps are the
     * same ones, since every file of a pass asks. */
    exporters() {
        const own  = (this.host.owners && this.host.owners()) || new Map();
        const libs = (this.host.libraryOwners && this.host.libraryOwners()) || new Map();
        const kept = this._exporters;
        if (kept && kept.own === own && kept.libs === libs) return kept.all;

        const all = new Map(own);
        for (const [name, files] of libs)
            all.set(name, [...(all.get(name) || []), ...files]);
        this._exporters = { own, libs, all };
        return all;
    }

    /*
     * A name two modules export, used here with no `import` to say whose.
     *
     * The runtime refuses to start such a program -- *Main.js:3: 'Parser' is
     * exported by Csv.js and Ini.js: choose one with import* -- so this is the
     * same sentence said while typing, where the word is (modules-plan,
     * stage 4). A file is named as the runtime names it: by its path in the
     * project, or `<library>/<file>`, never by its name alone, which made two
     * `Csv.js` in two folders one word. Who exports what is `Completion`'s per-file reading, kept
     * live over the open tabs; a file that imports the name, or declares one
     * of its own anywhere in it, is skipped whole rather than guessed at, and
     * a member (`x.Parser`) is not the shared name, and nor is the word inside
     * `import { Parser as CsvParser } from`, which is the choice being made.
     */
    *ambiguous(text, file, caret) {
        const owners = this.exporters();
        if (!owners.size) return;

        let syms;
        try { syms = Source.Symbols(text); } catch (e) { return; }
        const mine = new Set(syms.filter((s) => s.Kind === "Import" || s.Kind === "Class" ||
                                                s.Kind === "Function" || s.Kind === "Variable")
                                 .map((s) => s.Name));
        const code = CHOOSING.Replace(Lex.blank(text), (m) => " ".repeat(m.Value.length));

        for (const [name, files] of owners) {
            if (files.length < 2 || mine.has(name)) continue;

            const list = listed(files);
            const re   = new Regex(`(^|[^A-Za-z0-9_$.])${Regex.Escape(name)}(?![A-Za-z0-9_$])`,
                                   { Multiline: true });
            for (const m of re.Matches(code)) {
                if (underCaret(m, caret)) continue;

                const start = m.Index + m.Value.indexOf(name);
                const at    = placeAt(text, start, name.length);

                yield {
                    kind: "Warning",
                    file,
                    line: at.line,
                    column: at.column,
                    length: at.length,
                    text: `'${name}' is exported by ${list}: choose one with import`,
                };
            }
        }
    }

    /*
     * `helpr()`, `undefinedThing.foo`, `totl = 3`: a name nothing in the
     * program declares, which is a `ReferenceError` on the day that line runs.
     *
     * **The compiler says which names are free, and nothing here guesses
     * it.** `Source.FreeNames` is the bytecode's own answer -- a local, a
     * parameter, a class field, an import and the file's own module top level
     * are bound and never listed -- and it has already taken away what the
     * runtime answers (its globals and the builtins; the prelude keeps its helpers to
     * itself, so `hasOwn` is free and reported). What
     * is left has to be answered by the rest of the program, which is
     * `host.answers()`: what every file of the project and of its libraries
     * publishes, out of `Owners.answers` (or the completion's own cache in the
     * IDE). **Nothing else is a source of names**, so a name a program makes
     * some other way -- a native plugin -- is the price.
     *
     * Three things are left alone, each for a reason a person would give:
     *
     *     a call to a name the        `curated` says it, with what to write
     *     language took               (one read and not called is said here)
     *     `typeof X` anywhere in it   the file asks whether X exists; a use
     *                                 behind that guard is the point of it
     *     the word under the caret    still being typed
     *
     * A name another module declares and keeps is said as that, because it is
     * the one mistake whose fix is in another file: the runtime refuses the
     * same use at load, with the same file named. Anything else gets the
     * nearest name the file could have meant, when there is one close enough.
     *
     * A file that does not compile answers no free names, so it says nothing
     * here: the syntax check owns that file until it parses.
     *
     * **A control is a member of the form, not a global.** `Label1.Text` is the
     * first line a person writes after double-clicking a button, and it is a
     * `ReferenceError`: the form's controls are reached through `this`. The
     * project's controls are handed in so this can say *write this.Label1*
     * instead of suggesting the unrelated class `Label` -- measured on a fresh
     * project, 2026-11-25.
     */
    *unresolved(text, file, caret, controls, formFile = false) {
        const answers = this.host.answers ? this.host.answers() : null;
        if (!answers) return;

        const formNames = new Set((controls || []).map((c) => c.name));

        let uses;
        try { uses = Source.FreeNames(text); } catch (e) { return; }

        /* The program's answer first, and the text only for what is left:
         * `Lex.blank` was 1.3 s of a 1.7 s pass over `ide/` (Debug) when it ran
         * on every file, and a file whose every free name is answered -- almost
         * all of them -- has nothing to place. */
        uses = uses.filter((u) => !answers.known.has(u.Name));
        if (!uses.length) return;

        const code   = Lex.blank(text);
        const asked  = new Set();
        for (const m of TYPEOF_NAME.Matches(code)) asked.add(m.Group(1));

        /* Where each line starts, so a row's line becomes an index the caret
         * and `placeAt` read. */
        const starts = [0];
        for (let i = code.indexOf("\n"); i >= 0; i = code.indexOf("\n", i + 1))
            starts.push(i + 1);

        const said  = new Set();
        let   local = null;

        for (const use of uses) {
            const name = use.Name;
            if (answers.known.has(name) || asked.has(name))
                continue;
            const key = `${name}:${use.Line}`;
            if (said.has(key)) continue;
            said.add(key);

            /* The word on its line, in the blanked text so a mention in a
             * comment or a string on the same line is not the one marked. A
             * row the line does not show -- a name in a template hole -- is
             * still said, on the line, with no word. */
            const from = starts[use.Line - 1] || 0;
            const to   = use.Line < starts.length ? starts[use.Line] : code.length;
            const word = new Regex(`(^|[^A-Za-z0-9_$.])(${Regex.Escape(name)})(?![A-Za-z0-9_$])`)
                             .Match(code.slice(from, to));
            const index = word ? from + word.Index + (word.Group(1) || "").length : from;
            if (word && caret >= 0 && caret >= index && caret <= index + name.length)
                continue;

            const at = word ? placeAt(text, index, name.length)
                            : { line: use.Line, column: 0, length: 0 };
            let sentence;

            if (this.retired.has(name)) {
                /* **A name the language took, read rather than called**:
                 * `curated` reads calls, so `fetch(url)` and `console.log(x)`
                 * are its, and `const v = BTA_VERSION` was nobody's -- the
                 * rename's own row unread. A use that is a call is left to it. */
                if (!word || CALLED_AFTER.IsMatch(code.slice(index + name.length, to)))
                    continue;
                const use = this.replaced[name];
                sentence = use ? `${name} is not part of this language: use ${use}`
                               : `${name} is not part of this language, and nothing ` +
                                 `here replaces it`;
            } else if (formNames.has(name)) {
                /* The file is the class that owns the `.form`: its instance
                 * methods have the names in scope, so this is the feature
                 * working and not a missed `this.`.  The compiler is what
                 * decides *where* -- a constructor or a static member still
                 * has no scope -- and this pass has no scope analysis of its
                 * own; the runtime's own compile is the authority there. */
                if (formFile) continue;
                sentence = `${name} is a name of this form, not a global: ` +
                           `write this.${name} to reach it`;
            } else if (answers.kept && answers.kept.has(name)) {
                const where = answers.kept.get(name).map(shownPath).join(" and ");
                sentence = `${name} is declared in ${where} and not exported: ` +
                           `export it there, or this line is a ReferenceError when it runs`;
            } else {
                if (!local) local = this.nearby(text, answers);
                /* The form's own names first: `Labl1` in a form with `Label1`
                 * is that control misspelt, not the unrelated class `Label`. */
                const nearForm = nearest(name, formNames);
                const near = nearForm ? `this.${nearForm}` : nearest(name, local);
                sentence = near
                    ? `${name} is not declared anywhere: did you mean ${near}?`
                    : `${name} is not declared anywhere: this line is a ReferenceError ` +
                      `when it runs`;
            }

            yield {
                kind: "Warning",
                file,
                line: at.line,
                column: at.column,
                length: at.length,
                text: sentence,
            };
        }
    }

    /*
     * `Database.Open(path)`, `File.Read(p)`, `Message.Show("hi")`: a member a
     * global of the runtime does not have.
     *
     * **This is the mistake a person new to the runtime makes first**, because
     * it is the one every other library taught them: the name they reach for
     * is the one it has elsewhere. `unresolved` cannot see it -- `Database` is
     * a name the runtime answers, so it is never free -- and the program only
     * finds out when the line runs (`Database has no function Open`, which
     * the engine says since QuickJS patch 21; `not a function` before it).
     * Measured on a fresh project: `Database.Open` went through the whole
     * check and failed at the first run.
     *
     * The answer is `Widget.Members`, the verb completion asks after `File.`,
     * so what is offered and what is accepted are one list. A name the runtime
     * cannot answer for is left alone rather than guessed at: a global with no
     * documented members (`Math`, `JSON`), one the console host only stubs,
     * and one the project or the file declares itself -- the project's class
     * wins over the runtime's, as it does when the program runs. So is a member
     * the file assigns (`Database.Open = ...` defines it) or asks about
     * (`typeof File.Read`, `"Read" in File`).
     *
     * The sentence names what is there: the nearest member when one is close
     * enough to be a typo, and otherwise the members themselves while they are
     * few, which is the answer to *then what is it called*.
     *
     * **Both hosts answer it.** The graphical host walks the live object; the
     * console host's `Widget` (`runtime/js/widget-meta.js`) reads the globals
     * from the `api.json` beside `widgets.json`, since its own globals are
     * partly stubs. So `Live` underlines the line as it is typed, and `bintana
     * check` -- and the IDE's Check, which runs it as a child -- report it
     * before the first run. A console host whose `api.json` is missing
     * refuses `Members` and this stays quiet, never wrong.
     *
     * Measured 2026-11-23 in the graphical host over the 272 `.js` of this
     * tree: one finding, `Task.Load` in `examples/kanban`, whose `Task` is the
     * project's own class -- which `answers.known` excuses in the IDE.
     */
    *globalUses(text, file, caret) {
        if (!this.globalNames) this.globalNames = new Set(Runtime.Globals());

        const code = Lex.blank(text);
        let mine = null;          // what the file declares, read on the first hit
        const answers = this.host.answers ? this.host.answers() : null;

        for (const m of NAMES_DOTTED.Matches(code)) {
            const owner = m.Group(1), member = m.Group(2);

            if (!this.globalNames.has(owner) || LANGUAGE_GLOBALS.has(owner) ||
                FUNCTION_OWN.has(member)) continue;
            if (underCaret(m, caret)) continue;
            if (answers && answers.known.has(owner)) continue;

            const list = this.globalMembers(owner);
            if (!list) continue;

            const declared = () => {
                if (!mine) {
                    mine = new Set();
                    try {
                        for (const s of Source.Symbols(text)) if (s.Name) mine.add(s.Name);
                    } catch (e) { /* a file that does not compile: Source.Check says so */ }
                }
                return mine.has(owner);
            };

            if (list.has(member)) {
                /*
                 * **A method read as if it were a property**: `Printer.Names
                 * .length`, `Screen.Monitors[0]`, `for (const p of
                 * Printer.Names)`. The member is there, so nothing else says
                 * a word, and the line holds the function instead of its
                 * answer -- `undefined`, or "not iterable", somewhere else.
                 * It is what a property that became a method leaves behind
                 * (`Connection.Tables()`, `Printer.Names()`). Only the shapes
                 * that cannot be meant: a member of the function other than
                 * `call`/`apply`/`bind`, an index, a `for…of`. Handing the
                 * method on (`list.map(Text.EscapeMarkup)`) is left alone.
                 */
                const sig = this.globalMethods(owner).get(member);
                if (sig === undefined || declared()) continue;
                const end    = m.Index + m.Value.length;
                const start  = m.Index + m.Value.indexOf(`${owner}.`);
                const read   = METHOD_READ_AFTER.IsMatchAt(code, end) ||
                               (FOR_OF_BEFORE.IsMatchAt(code, start) && CLOSES_AFTER.IsMatchAt(code, end));
                if (!read) continue;
                const path  = `${owner}.${member}`;
                const at    = placeAt(text, end - path.length, path.length);
                yield {
                    kind: "Warning",
                    file,
                    line: at.line,
                    column: at.column,
                    length: at.length,
                    text: `${path} is a method: write ${path}${sig === "()" ? "()" : `(…)`} ` +
                          `-- without the call this is the function, not what it answers`,
                };
                continue;
            }

            if (declared()) continue;

            const path = `${owner}.${member}`;
            /* A member this runtime renamed is `curated`'s, which says what
             * it is called now; "Text has no Escape" beside it was the same
             * line said twice, the less useful way first. */
            if (this.retired.has(path)) continue;
            if (ASSIGNED_AFTER.IsMatchAt(code, m.Index + m.Value.length)) continue;
            if (new Regex(`\\btypeof[ \\t(]*${Regex.Escape(path)}\\b`).IsMatch(code)) continue;
            if (new Regex(`\\b${Regex.Escape(path)}[ \\t]*=[^=]`).IsMatch(code)) continue;
            if (new Regex(`["']${Regex.Escape(member)}["'][ \\t]*in[ \\t]+${Regex.Escape(owner)}\\b`)
                    .IsMatch(text)) continue;

            const start = m.Index + m.Value.indexOf(path);
            const at    = placeAt(text, start, path.length);
            const near  = nearest(member, list);
            const names = [...list].sort();

            yield {
                kind: "Warning",
                file,
                line: at.line,
                column: at.column,
                length: at.length,
                text: near
                    ? `${owner} has no ${member}: did you mean ${owner}.${near}?`
                    : names.length <= 8
                    ? `${owner} has no ${member}: it has ${names.join(", ")}`
                    : `${owner} has no ${member}: this line fails when it runs ` +
                      `-- completion after "${owner}." lists what it has`,
            };
        }
    }

    /* Which of a global's members are called, by name, with their parameters
     * as `Widget.Members` writes them (`"()"`, `"(type)"`): a `Method`, or a
     * class's `Static` that takes a signature. Empty when the runtime cannot
     * say. */
    globalMethods(name) {
        if (!this.methodCache) this.methodCache = new Map();
        if (!this.methodCache.has(name)) {
            const out = new Map();
            try {
                for (const x of Widget.Members(name) || []) {
                    const sig = typeof x.Signature === "string" ? x.Signature : "";
                    if (x.Kind === "Method" || (x.Kind === "Static" && sig.startsWith("(")))
                        out.set(x.Name, sig || "()");
                }
            } catch (e) { /* nothing to say */ }
            this.methodCache.set(name, out);
        }
        return this.methodCache.get(name);
    }

    /* What a global of the runtime answers to, as a set of names; `null` when
     * the runtime cannot say -- not a class it knows, or nothing documented. */
    globalMembers(name) {
        if (!this.globalCache) this.globalCache = new Map();
        if (!this.globalCache.has(name)) {
            let list = null;
            try {
                const got = Widget.Members(name);
                if (got && got.length) list = new Set(got.map((x) => x.Name));
            } catch (e) {
                list = null;
            }
            this.globalCache.set(name, list);
        }
        return this.globalCache.get(name);
    }

    /* The names a misspelling could have meant: what the program publishes,
     * what the runtime installs, and what this file declares itself --
     * locals included, because `totl` is usually `total` three lines up. */
    nearby(text, answers) {
        const out = new Set(answers.known);

        if (!this.globals) this.globals = Runtime.Globals();
        for (const g of this.globals) out.add(g);
        try {
            for (const s of Source.Symbols(text))
                if (s.Kind === "Variable" || s.Kind === "Function" ||
                    s.Kind === "Class" || s.Kind === "Import")
                    out.add(s.Name);
        } catch (e) { /* no symbols, no suggestions */ }
        return out;
    }

    /*
     * `this.Btn.Txt`: a member the control's class does not have.
     *
     * The test is the `in` operator on a real control of that type, which is
     * exact where a list of property names would not be -- `Click` and
     * `SetFocus` are methods and are on the prototype, so `PropertyNames()`
     * would report every method call in the project as a mistake.
     */
    *members(text, controls, file, caret) {
        /* The same `Lex.blank` as `curated`: `"this.Twice.Txt"` inside a string
         * is text a program prints, not a member somebody assigned, and the
         * check that reports it is the check people switch off. Offsets and
         * lines are the original's, which is what blanking keeps. */
        const code = Lex.blank(text);

        for (const m of NAMES_MEMBER.Matches(code)) {
            if (underCaret(m, caret)) continue;

            const type = typeOf(controls, m.Group(1));
            if (!type) continue;

            /*
             * A class this process can answer for is asked **by name**, with
             * no control built. A component of the project is not a class of
             * *this* process, so there is nothing here to ask and nothing is
             * reported about it, which is a refusal to guess rather than a gap.
             */
            if (this.runtimeType(type)) {
                if (Widget.Member(type, m.Group(2)) !== "") continue;
            } else {
                continue;
            }

            const at = placeAt(text, m.Index, m.Value.length);

            /* **What the line does with it decides the sentence.** It used to
             * say *the assignment would be accepted* of every use, and the
             * walkthrough's `this.MnuImprimir.Emit("Click")` is a call -- a
             * TypeError when it runs, not a write that goes nowhere. The
             * nearest member is offered when there is one close enough. */
            const after  = code.slice(m.Index + m.Value.length);
            const member = m.Group(2);
            let what;
            if (new Regex(/^[ \t]*\(/).IsMatch(after))
                what = "this call is a TypeError when it runs";
            else if (new Regex(/^[ \t]*=[^=]/).IsMatch(after))
                what = "the assignment would be accepted and do nothing";
            else
                what = "reading it gives undefined";
            let near = null;
            try {
                near = nearest(member, new Set(Widget.Members(type).map((x) => x.Name)));
            } catch (e) {
                near = null;
            }

            yield {
                kind: "Warning",
                file,
                line: at.line,
                column: at.column,
                length: at.length,
                text: `${type} has no ${member}: ${what}` +
                      (near ? ` -- did you mean ${near}?` : ""),
            };
        }
    }

    /*
     * `Btn_Clik()`: a handler for an event the control does not raise.
     *
     * Only where the name before the underscore **is** a control of this form:
     * `Btnn_Click` -- the control misspelled rather than the event -- is a
     * method this cannot tell from any other method with an underscore in it,
     * and warning about those is how a check gets switched off.
     *
     * This is the one that found two real ones in the IDE's own dialogs, where
     * a `ComboBox`'s handler was written `_Change` and a `ComboBox` raises
     * `Select`: loaded, never called, and nothing said so.
     */
    *handlers(text, controls, file, caret) {
        /* A handler is code at the start of a line; a line of prose that looks
         * like one is not. `orphan` still gets the raw text, because what it
         * looks for -- the quoted name a control was built with -- is a string
         * on purpose. */
        const code = Lex.blank(text);

        for (const m of NAMES_HANDLER.Matches(code)) {
            if (underCaret(m, caret)) continue;

            const start  = m.Index + m.Value.indexOf(m.Group(1));
            const at     = placeAt(text, start,
                                   m.Group(1).length + 1 + m.Group(2).length);
            const type   = typeOf(controls, m.Group(1));
            const method = `${m.Group(1)}_${m.Group(2)}`;

            if (m.Group(1) === "Form") continue;         /* `ownHandlers`' */
            if (!type) {
                const orphan = this.orphan(text, m.Group(1), m.Group(2));
                if (orphan && !this.isCalled(method, text))
                    yield { kind: "Warning", file, line: at.line,
                            column: at.column, length: at.length,
                            text: orphan };
                continue;
            }
            const events = this.eventsOf(type);
            if (!events || events.includes(m.Group(2)) || this.isCalled(method, text))
                continue;

            yield {
                kind: "Warning",
                file,
                line: at.line,
                column: at.column,
                length: at.length,
                text: `${type} does not raise ${m.Group(2)}: this method will never ` +
                      `be called`,
            };
        }
    }

    /*
     * **`Form_Load()`: a handler of the class's own for an event it does not
     * raise.** The same question `handlers` asks of a control, of the form or
     * the component itself, so it needs no `.form` beside the file: the class
     * says what it is by what it extends, through the project's own classes. One
     * that leads nowhere this can read says nothing, and so does a component
     * whose declared events nobody here can tell.
     */
    *ownHandlers(text, file, caret) {
        const code = Lex.blank(text);
        if (!code.includes("Form_")) return;

        let syms;
        try { syms = Source.Symbols(text); } catch (e) { return; }

        const supers = new Map(this.classTree || []);
        for (const s of syms)
            if (s.Kind === "Class" && s.Name) supers.set(s.Name, s.Super || "");
        const root = (name) => {
            const seen = new Set();
            while (supers.has(name) && !seen.has(name)) {
                seen.add(name);
                name = supers.get(name);
            }
            return name;
        };

        const owners = new Map();
        for (const s of syms)
            if (s.Kind === "Method" && s.Parent) owners.set(`${s.Line} ${s.Name}`, s.Parent);

        for (const m of NAMES_HANDLER.Matches(code)) {
            if (m.Group(1) !== "Form" || underCaret(m, caret)) continue;

            const method = `Form_${m.Group(2)}`;
            const at     = placeAt(text, m.Index + m.Value.indexOf("Form_"), method.length);
            const owner  = owners.get(`${at.line} ${method}`);
            if (!owner) continue;

            const type   = root(owner);
            const events = type === "Form" ? Widget.EventNames("Form")
                         : type === "Component" && this.host.componentEvents
                         ? this.host.componentEvents(owner) : null;
            if (!events || events.includes(m.Group(2)) || this.isCalled(method, text))
                continue;

            yield {
                kind: "Warning", file, line: at.line, column: at.column, length: at.length,
                text: `a ${type} does not raise ${m.Group(2)}: this method will never ` +
                      `be called`,
            };
        }
    }

    /*
     * Whether something says that method's name besides the method itself:
     * `this.List_Refill()`, or `"List_Refill"` in a table of them. A method the
     * program calls is not a handler that waits for an event, whatever its name
     * looks like. Asked of the project's texts (`setTexts`, from `Check`) and of
     * this one, and **only when a warning is about to be said**: reading every
     * file for it first was a third of the pass over the IDE.
     */
    isCalled(method, text) {
        const word   = Regex.Escape(method);
        const member = new Regex(`\\.[ \\t]*${word}(?![\\w$])`);
        const quoted = new Regex(`(["'\`])${word}\\1`);

        return [text, ...(this.texts || [])].some((t) => t.includes(method) &&
            (quoted.IsMatch(t) || member.IsMatch(Lex.blank(t))));
    }

    setTexts(texts) {
        this.texts = texts || null;
    }

    /*
     * `Btn1_Click()` after `Btn1` was renamed or deleted: a handler for a
     * control the form no longer has.
     *
     * The paragraph above refuses `Btnn_Click` as indistinguishable from any
     * method with an underscore in it, and for *any* method it is. What makes
     * this one answerable is the second half: only a word **some control
     * raises** -- `Click`, `Change`, `Select` -- is read as an event, which is
     * the shape no helper method is given by accident. And a name the project
     * spells as a string or assigns as `this.Name =` is a control built in
     * code, which binds by `Name` like a declared one, so it is left alone.
     * `Check` hands in the whole project's set; the same-file pattern below is
     * the answer for a caller that has only the file on screen.
     */
    orphan(text, name, event) {
        if (!this.raisedEvents().has(event)) return "";

        if (this.builtNames && this.builtNames.has(name)) return "";

        const built = new Regex(
            `["'\`]${name}["'\`]|\\bthis\\.${name}[ \\t]*=[^=]`);
        if (built.IsMatch(text)) return "";

        return `no control is named ${name}: ${name}_${event} will never be called`;
    }

    /*
     * `BtnSave.On("Clik", fn)`: an event the control does not raise, which is a
     * `TypeError` when the line runs. **Asked only where the type is known**: a
     * control of the `.form`, by its bare name or through `this`, and a variable
     * whose every declaration in the file is a `new` of the same widget. A name
     * that is also a parameter or is assigned again is left alone, and so is a
     * class of the project that takes a widget's name.
     */
    *events(text, controls, file, caret) {
        const code = Lex.blank(text);
        const said = code.includes(".On("), assigned = OBJECT_ASSIGN.IsMatch(code);
        if (!said && !assigned) return;

        let typeAt;
        try { typeAt = this.typeReader(text, controls, code); } catch (e) { return; }
        if (assigned) yield* this.propertyKeys(text, controls, file, caret, code, typeAt);
        if (said)     yield* this.eventNames(text, file, caret, code, typeAt);
    }

    /* What answers the type of a name written in this file, `""` when it is not
     * known: see `events`. Throws on a file that does not parse. */
    typeReader(text, controls, code) {
        const syms    = Source.Symbols(text);
        const answers = this.host.answers ? this.host.answers() : null;
        const local   = new Map();
        const count   = new Map();
        for (const s of syms)
            if (s.Kind === "Variable") count.set(s.Name, (count.get(s.Name) || 0) + 1);
        for (const m of NEW_WIDGET.Matches(code)) {
            const name = m.Group(1), type = m.Group(2);
            const had  = local.get(name) || { type, times: 0 };
            if (had.type !== type) had.type = "";
            had.times++;
            local.set(name, had);
        }
        const params = syms.filter((s) => s.Kind === "Scope").map((s) => s.Params || "").join(" ");

        const found = (own, name) => {
            if (own) return typeOf(controls, name);

            const word = Regex.Escape(name);
            if (new Regex(`(?<![\\w$])${word}(?![\\w$])`).IsMatch(params)) return "";
            if (!count.has(name)) return typeOf(controls, name);

            const made = local.get(name);
            if (!made || !made.type || made.times !== count.get(name)) return "";
            const assigned = new Regex(`(?<![\\w$.])${word}\\s*=(?![=>])`).Matches(code).length;
            return assigned > made.times ? "" : made.type;
        };
        return (own, name) => {
            const type = found(own, name);
            return answers && answers.known.has(type) && this.runtimeType(type) ? "" : type;
        };
    }

    *eventNames(text, file, caret, code, typeAt) {

        for (const m of ON_EVENT.Matches(text)) {
            /* The quotes are blanked, so the call is what says it is code. */
            const start = m.Index + m.Value.indexOf(m.Group(3));
            if (code.slice(start, start + m.Group(3).length) !== m.Group(3)) continue;

            const name  = m.Group(3), event = m.Group(4);
            const type  = typeAt(!!m.Group(2), name);
            if (!type) continue;
            const events = this.eventsOf(type);
            if (!events || events.includes(event)) continue;

            const index = m.Index + m.Value.length - event.length - 1;
            if (caret >= index && caret <= index + event.length) continue;
            const at   = placeAt(text, index, event.length);
            const near = nearest(event, new Set(events));
            yield {
                kind: "Warning", file, line: at.line, column: at.column, length: at.length,
                text: `${name} is a ${type}, which has no event ${event}: this line ` +
                      `fails when it runs` + (near ? ` -- did you mean ${near}?` : ""),
            };
        }
    }

    /* Every event some runtime class raises, worked out once: the class list
     * does not change while the IDE runs.  A command's `Execute` is the one a
     * widget does not raise. */
    raisedEvents() {
        if (this.allEvents) return this.allEvents;

        const all = new Set(["Execute"]);
        const types = [...this.widgets, MENU_ITEM_TYPE, ACTION_TYPE];

        for (const type of types)
            for (const ev of Widget.EventNames(type) || []) all.add(ev);
        for (const type of FormPart.Types())
            for (const ev of FormPart.Events(type)) all.add(ev);
        this.allEvents = all;
        return all;
    }

    /* --- what a type really has ---------------------------------------------- */

    /* The events a class of that type raises, or null when this process cannot
     * build one. Every runtime class answers by name -- a `MenuItem` and an
     * `Action` included, since the runtime builds their class for this question
     * -- and a component answers from what the host can read of its source. */
    eventsOf(type) {
        if (!type) return null;
        if (this.runtimeType(type)) return Widget.EventNames(type);
        if (FormPart.Types().includes(type)) return FormPart.Events(type);

        return this.host.componentEvents ? this.host.componentEvents(type) : null;
    }

    /*
     * Every name a `.form` puts on its form, flattened, as the table these take.
     *
     * A control is addressed by name whatever it is nested in, because a handler
     * is `Name_Event` on the form and names are unique across it -- and the same
     * mistake two controls of one name is, `Check` reports from this list.
     *
     * **`children` is not the whole of it, and for four flatteners it was not.**
     * A `.form` names something and binds it on the form by that name in four
     * places -- `children`, `menus` (nested again through `children` of its
     * own), `actions`, and a control's own `Menu` property -- and only the first
     * was walked. So `this.MnuSave.` proposed nothing, `MnuSave_Clik()` went
     * unremarked, and a menu item sharing a control's name was a collision
     * nothing looked for. The three blocks carry no `type` in the file because
     * there is only one thing each can be; a control's `Menu` is the same kind
     * of thing -- menu items, one per entry -- which is what `MENU_ITEM_TYPE`
     * says.
     */
    /*
     * A control may not take a name the program or the runtime already
     * publishes. The runtime refuses the `.form` when it loads -- the control
     * would otherwise shadow a class for every bare name in the form's methods
     * -- and this is the same rule said while the file is on screen, before a
     * run has to reach it.
     *
     * Every name the `.form` declares (`tableOf`), as the loader and the form
     * scope do: a control, a part, a menu item and an action alike. The names
     * it may not take are the whole project's (`answers.known`) plus what the runtime installs: its globals
     * and its widget classes.
     */
    *formReserved(root, file) {
        const said = new Set();
        for (const { name, type } of this.tableOf(root)) {
            if (said.has(name)) continue;
            said.add(name);
            const what = type === MENU_ITEM_TYPE ? "menu item"
                       : type === ACTION_TYPE    ? "action" : "control";

            const whose = this.publishedBy(name);
            if (whose)
                yield {
                    kind: "Error", file, line: 0,
                    text: `${name} is also a name of the ${whose}: rename the ${what}`,
                };
        }
    }

    /* Whose name that is -- `"project"`, `"runtime"` -- or `""`: a control may
     * take only one that is nobody's. */
    publishedBy(name) {
        const answers = this.host.answers ? this.host.answers() : null;
        if (!answers) return "";
        if (!this.globals) this.globals = Runtime.Globals();
        return answers.known.has(name) ? "project"
             : this.globals.includes(name) || this.runtimeType(name) ? "runtime" : "";
    }

    tableOf(root) {
        const out = [];
        const walk = (nodes, type) => {
            for (const node of Array.isArray(nodes) ? nodes : []) {
                if (!node) continue;
                if (node.name) out.push({ name: node.name, type: type || node.type });
                walk(node.children, type);
            }
        };
        /* The menu a control shows from its own press, and the one a table's
         * headings show, are properties of the control and not a block of the
         * form, so the walks below cannot see them. They bind by name on the
         * form exactly as a root menu does -- and the form has a `Menu` too. */
        const menus = (nodes) => {
            for (const node of Array.isArray(nodes) ? nodes : []) {
                if (!node) continue;
                for (const property of ["Menu", "HeaderMenu"]) {
                    const items = node.properties && node.properties[property];

                    if (Array.isArray(items)) walk(items, MENU_ITEM_TYPE);
                    else if (items && typeof items === "object") walk([items], MENU_ITEM_TYPE);
                }
                menus(node.children);
            }
        };

        walk(root && root.children, "");
        /* The tray's parts -- a `Timer`, a `Connection`, a `Model` -- bind by
         * name on the form exactly as a control does. */
        walk(root && root.components, "");
        walk(root && root.menus, MENU_ITEM_TYPE);
        walk(root && root.actions, ACTION_TYPE);
        menus(root && [root]);
        return out;
    }
}

/* What the two blocks a `.form` declares beside its controls are made of. Not a
 * `type` anybody writes: `menus` holds menu items and `actions` holds commands,
 * and there is nothing else either could hold. */
const MENU_ITEM_TYPE = "MenuItem";
const ACTION_TYPE    = "Action";

/* The type of the control with that name, or `""` when the form has none. */
function typeOf(controls, name) {
    const found = controls.find((c) => c.name === name);
    return found ? found.type : "";
}

/* Whether the cursor is inside this match, which is what says *still being
 * typed*. One past the end counts: the caret sits there while the last character
 * of a word is the one just pressed. A `caret` of -1 is inside nothing. */
function underCaret(m, caret) {
    return caret >= 0 && caret >= m.Index && caret <= m.Index + m.Value.length;
}

/* The word ending where a match begins, or `""` -- which is how a declaration is
 * told from a call without re-running a pattern over the file.
 *
 * **Trimmed**, because the pattern takes the space between a word and its
 * subject and `DECLARING` is anchored at both ends: `function setTimeout(fn)`
 * answered `"function "`, which is not one of the five words and left the
 * declaration reported as a call. The bug was older than the check that found
 * it -- the assertion that should have caught it was passing against a file the
 * pass never read. */
function wordBefore(text, index) {
    /* Walked back from `index` rather than `$` on `text.slice(0, index)`, which
     * copied and scanned everything before every retired name (see the shapes
     * at the top). The spaces, then the word: as far as they go and no
     * further. */
    let end = index;
    while (end > 0 && (text[end - 1] === " " || text[end - 1] === "\t")) end--;
    let start = end;
    while (start > 0 && new Regex(/[\w$]/).IsMatch(text[start - 1])) start--;
    if (start === end || new Regex(/[0-9]/).IsMatch(text[start])) {
        /* A word starts with a letter, `_` or `$`: `2x` is not one, and the
         * old pattern skipped leading digits to find `x` -- kept. */
        while (start < end && new Regex(/[0-9]/).IsMatch(text[start])) start++;
        if (start === end) return "";
    }
    return text.slice(start, end);
}


/* How many parameters a `(a, b = 1)` list declares: its top-level commas. */
function paramCount(list) {
    let inner = `${list || ""}`.trim();
    if (inner.startsWith("(")) inner = inner.slice(1);
    if (inner.endsWith(")")) inner = inner.slice(0, -1);
    inner = inner.trim();
    if (!inner) return 0;
    let depth = 0, n = 1;
    for (const ch of inner) {
        if (ch === "(" || ch === "[" || ch === "{") depth++;
        else if (ch === ")" || ch === "]" || ch === "}") depth--;
        else if (ch === "," && depth === 0) n++;
    }
    return n;
}
