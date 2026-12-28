/*
 * Does the runtime still say what it publishes?
 *
 * The surface is meant to be complete: an application author -- a person or a
 * language model -- should never have to open the project tree to find out
 * whether a property exists. A claim like that is worth nothing unless something
 * fails when it stops being true, which is this, and `tests/api.sh` lists what
 * it checks.
 *
 * A console project (`"main"`, no display), because it reads C and JavaScript
 * off the disk and asking GTK would tell it nothing. It parses rather than
 * links, so it works when the runtime does not build -- the same bargain
 * `tests/icons` and `tests/styles` make.
 *
 * **The pages are not checked here any more.** `docs/llm/controls.md`,
 * `library.md`, `<library>.md` and `docs/reference/` live in `bintana-docs`,
 * whose `check.sh` holds them to `api.json`. What is left is what only the C
 * and the prelude can answer: every member has a signature and a description
 * beside it, every global with members is in the manifest, no two libraries
 * claim one top-level name, and the pages that stayed link to files that exist.
 *
 * **And the whole surface is also `api.json`**, the manifest the documentation
 * repositories read. It is built by `tools/apijson/Catalog.js` -- sourced here,
 * so the file and the check cannot drift -- and held to the same tables, events
 * and types, because a repository that has only the file cannot ask it about
 * anything.
 */
"use strict";

/* JS_CGETSET_DEF("Name", getter, setter) and its _MAGIC_ variant. A NULL setter
 * is a read-only property, which the loader can never assign. */
const GETSET = new Regex(
    "JS_CGETSET(?:_MAGIC)?_DEF\\(\\s*\"([A-Za-z_]\\w*)\"\\s*,\\s*([A-Za-z_]\\w*|NULL)\\s*,\\s*([A-Za-z_]\\w*|NULL)");
/* JS_CFUNC_DEF("Name", nargs, fn) -- a method, with the arity C declares. */
const CFUNC  = new Regex("JS_CFUNC(?:_MAGIC)?_DEF\\s*\\(\\s*\"([A-Za-z_]\\w*)\"\\s*,\\s*(\\d+)");
/* The tables themselves, so a name outside one is not mistaken for a member.
 * The body is lazy to the `};` that ends a table and not `[^}]*`: a signature
 * comment declares an options object with braces in it -- `Search(text,
 * [{CaseSensitive, …}])` -- and a body that stopped at the first `}` would
 * silently lose every member of that table, which is a check that stops
 * checking without failing. */
const TABLE  = new Regex("static const JSCFunctionListEntry (\\w+)\\[\\]\\s*=\\s*\\{([\\s\\S]*?)\\n\\};");
/* bta_emit(w, "Change", 0, NULL) -- an event and how many arguments it carries.
 * `_ok` too: an exporter emits `Draw` through the variant that answers whether
 * the handler threw, and an event that stopped being scanned is an event whose
 * arity stops being checked -- silently, which is how three documents came to
 * say `MouseWheel(dx, dy, ctrl, shift)`.
 *
 * **The list of spellings is the load-bearing part**, and it has already been
 * short by one: `bta_emit_answer` arrived with `Paginate` and this pattern did
 * not know the name, so the event was raised by the runtime, handled by two
 * libraries, and counted by nothing. A suffix that is not here is a whole event
 * that is not checked. `\w*` rather than the three known suffixes now, so the
 * next one is scanned the day it is written. */
const EMIT   = new Regex("bta_emit\\w*\\s*\\(\\s*[^;\"]*\"([A-Z][A-Za-z]*)\"\\s*,\\s*(\\d+)");

/*
 * The one table that is not surface at all.
 *
 * `widget_notes` is what the runtime keeps *about* a widget -- `__declared`,
 * `__children`, `__menus`, `__actions` -- accessors on the root prototype so
 * that the values can live on the struct and not as own properties of the
 * control (`docs/notes/strict-checks.md`). Nothing outside the runtime may touch
 * them, so demanding a documented row for each would be demanding that they be
 * published, which is the opposite of what they are. Written down here rather
 * than hidden from the scan, so the exception is one line and visible.
 */
const NOT_PUBLISHED = ["widget_notes"];

/* Events built through a helper rather than a literal emit, and the arity the
 * helper passes. `emit_mouse` hands five to each of them. */
const HELPER_EVENTS = { MouseDown: 5, MouseUp: 5, MouseMove: 5, DblClick: 5 };

/*
 * Every library in `lib/`, against its page. A library with no page at all is a
 * failure of its own: it ships with the runtime, so somebody will use it.
 */
/* ------------------------------------------------------- one global scope
 *
 * **Two libraries may not declare the same top-level name.**
 *
 * A project's libraries are evaluated into the one global scope the project
 * itself runs in, so a `const` at the top of `lib/report/Report.js` and a
 * `const` of that name at the top of `lib/markdown/Markdown.js` are a
 * redeclaration -- and it is not a warning. A project that named both did not
 * start: `SyntaxError: redeclaration of 'PAPERS'`, on line 1 of a file its
 * author never wrote, with no way to tell from the message which two libraries
 * were arguing.
 *
 * **Nothing could have caught it**, which is why this is here rather than a
 * note: no project in this tree names two libraries, so the suite proved every
 * library works and never that any two work together. `PAPERS` was the same
 * three paper sizes written out twice; it is `Printer.Papers` now, and neither
 * library declares one.
 *
 * Only the top level counts -- what is inside a class or a function is that
 * scope's and collides with nothing. **And of a module, only what it exports**:
 * a library file with an `export` keeps the rest to itself
 * (docs/plans/modules-plan.md), which is the fix this check used to stand in
 * for. Two libraries exporting one name still start, and the name then answers
 * neither -- which is still a problem for a library that ships.
 */
const TOP_LEVEL = new Regex("^(?:const|let|var|function|class)\\s+([A-Za-z_$][\\w$]*)",
                            { Multiline: true });
const EXPORTED  = new Regex("^export\\s+(?:const|let|var|function|class)\\s+([A-Za-z_$][\\w$]*)",
                            { Multiline: true });
const IS_MODULE = new Regex("^\\s*(?:export|import)\\s", { Multiline: true });

function checkLibraryScopes(root, problems) {
    const owners = {};        /* name -> the libraries that declare it */
    let   names  = 0;

    for (const dir of Directory.Folders(Path.Join(root, "lib"))) {
        const lib  = Path.Name(dir);
        const mine = new Set();

        for (const src of Directory.Files(dir, "*.js")) {
            const text = File.Load(src);
            const read = IS_MODULE.IsMatch(text) ? EXPORTED : TOP_LEVEL;
            for (const m of read.Matches(text))
                mine.add(m.Group(1));
        }

        for (const n of mine) {
            if (!owners[n]) owners[n] = [];
            owners[n].push(lib);
            names++;
        }
    }

    let clashes = 0;
    for (const n in owners) {
        if (owners[n].length > 1) {
            clashes++;
            problems.push(`${owners[n].join(" and ")} both declare a top-level ` +
                          `\`${n}\` -- a project naming both cannot use it`);
        }
    }
    return { names, clashes };
}

/*
 * **The prelude may not declare one top-level name twice either.**
 *
 * `rad.js` and `forms.js` run as scripts into one global scope, where a second
 * `function` of a name is not an error: it *replaces* the first, for the
 * whole of both files, from before the first line runs. A `sameValue` written
 * for `Table.Update` replaced the serialiser's own, and `.form` files began
 * writing every default -- four assertions away from the change, in `report`
 * and `widgets`. A second `const` would at least have refused to start.
 */
function checkPreludeScope(root, problems) {
    const owners = {};
    let   names  = 0;

    for (const file of ["runtime/js/rad.js", "runtime/js/forms.js"]) {
        for (const m of TOP_LEVEL.Matches(File.Load(Path.Join(root, file)))) {
            const n = m.Group(1);
            if (!owners[n]) owners[n] = [];
            owners[n].push(Path.Name(file));
            names++;
        }
    }
    for (const n in owners)
        if (owners[n].length > 1)
            problems.push(`the prelude declares a top-level \`${n}\` ` +
                          `${owners[n].length} times (${owners[n].join(", ")}) -- ` +
                          `the last one replaces the others everywhere`);
    return names;
}

/*
 * The C this reads.
 *
 * **A name starting with a dot is not a source.** An editor open on a file
 * leaves a lock beside it -- Emacs writes `.#bta_sys.c`, a dangling symlink --
 * and `*.c` matches it, so the check died reading a file that was never there,
 * in the middle of somebody's editing session. It is the same class of thing as
 * a backup file, and none of them is what this is reading.
 */
function sources(root) {
    return Directory.Files(Path.Join(root, "runtime/src"), "*.c")
                    .filter((path) => !Path.Name(path).startsWith("."));
}

/* Every source the repositories' libraries are written in. The pages that
 * document them live in `bintana-docs` now and are checked there against
 * `api.json`; what is still here is their descriptions, which are JavaScript
 * and have nobody to be checked against but `checkDocs`. */
function librarySources(root) {
    const out = [];

    for (const lib of Directory.Folders(Path.Join(root, "lib")))
        for (const f of Directory.Files(lib, "*.js").sort())
            out.push(File.Load(f));
    return out;
}

/* The names the C puts on the global object -- `JS_SetPropertyStr(ctx,
 * global, "X", ...)`.  A global built entirely in JavaScript (rad.js's
 * `Timer`, `Settings`) is not one of these and is answered by the class table,
 * so this is the set whose members are registered outside a class and are
 * asked about on their own. */
const GLOBAL_INSTALL = new Regex(
    "JS_SetPropertyStr\\(\\s*ctx,\\s*global,\\s*\"([A-Za-z_]\\w*)\"");

/*
 * ------------------------------------------------- every global, named once
 *
 * **The check above this one asks whether what is *declared* is documented. It
 * cannot ask whether what is *installed* is declared**, and that is a different
 * question with a worse failure: a global nobody listed is invisible to every
 * list here, so nothing fails, and its documentation is free to be absent or to
 * rot. Six were in that state when this was written -- `BTA_VERSION`, `Field`,
 * `Multipart`, `Namespace`, `Painter` and `Record` are installed and were not
 * named anywhere in this file.
 *
 * **The runtime answers it now.** `Runtime.Globals()` is what is installed
 * -- read off the global object rather than parsed out of the C and the
 * prelude, so a name added in either place is in it by construction -- and
 * `Widget.Members` says whether anything public hangs off it. What is left for
 * the manifest is the half that matters: every one of them must be in
 * `api.json`, because that is the only description the documentation
 * repositories can see. A name with **no** members is not part of the surface:
 * the language's builtins, the prelude's helpers and the scalars are names an
 * application cannot call, and deciding that by asking is what keeps this from
 * being a list the next intrinsic is missing from.
 */
function checkGlobalsListed(problems, catalog) {
    const listed  = new Set(catalog.Globals.map((g) => g.Name));
    const widgets = new Set(Widget.Types());
    const globals = new Set(Runtime.Globals());
    let   counted = 0;

    for (const name of Runtime.Globals()) {
        if (widgets.has(name) || LANGUAGE_GLOBALS.has(name))
            continue;
        let members = [];
        try { members = Widget.Members(name); } catch (e) { continue; }
        if (!members.length)
            continue;
        counted++;
        if (!listed.has(name))
            problems.push(`global ${name} has public members and is not in ` +
                          `api.json -- run tools/apijson.sh`);
    }
    for (const g of catalog.Globals)
        if (!globals.has(g.Name) && g.Name.indexOf(".") < 0)
            problems.push(`api.json names the global ${g.Name}, which the ` +
                          `runtime does not install`);
    return counted;
}

/*
 * **A member that takes options says which**: an `@options A, B` line in its
 * description, beside it in the C or in its JSDoc. A signature with an
 * `options` parameter and no keys is a member whose `{ }` the IDE offers
 * nothing in and `bintana check` cannot hold a misspelt key to -- which is
 * what every one of them was before this, the keys known only to the prose
 * and to whoever had read it. Answers how many were checked.
 */
const OPTIONS_PARAM = new Regex(/(^|[(,\s[])options\]?(?=[,)\s]|$)/);

function checkOptionsDeclared(catalog, problems) {
    let checked = 0;
    const walk = (owners, where) => {
        for (const o of owners)
            for (const m of o.Members || []) {
                if (!OPTIONS_PARAM.IsMatch(m.Signature || "")) continue;
                checked++;
                if (!m.Options || !m.Options.length)
                    problems.push(`${where}${o.Name}.${m.Name}${m.Signature} takes options and ` +
                                  `declares none -- an @options line in its description`);
            }
    };
    walk(catalog.Globals, "");
    walk(catalog.Types || [], "");
    walk(catalog.Widgets, "");
    for (const lib of catalog.Libraries) walk(lib.Classes, `${lib.Name}: `);
    return checked;
}

/* The first place two JSON values disagree, as a path: `api.json.Widgets[3].Members[7].Doc`. */
function firstDifference(a, b, path) {
    if (a === b)
        return path;
    if (Array.isArray(a) && Array.isArray(b)) {
        if (a.length !== b.length)
            return `${path}: ${a.length} entries against ${b.length}`;
        for (let i = 0; i < a.length; i++) {
            if (JSON.stringify(a[i]) === JSON.stringify(b[i]))
                continue;
            return firstDifference(a[i], b[i], `${path}[${i}]`);
        }
        return path;
    }
    if (a && b && typeof a === "object" && typeof b === "object") {
        const keys = [...new Set([...Dictionary.Keys(a), ...Dictionary.Keys(b)])].sort();

        for (const key of keys)
            if (JSON.stringify(a[key]) !== JSON.stringify(b[key]))
                return firstDifference(a[key], b[key], `${path}.${key}`);
        return path;
    }
    return `${path}: ${JSON.stringify(a)} against ${JSON.stringify(b)}`;
}

/*
 * **`api.json` against the runtime that answers and the C that declares.** The
 * file is the contract every documentation repository reads, so the two
 * questions that cannot be asked from there are asked here: that it is what
 * `Catalog.js` would write -- the same builder `tools/apijson.sh` uses, sourced
 * by this project too -- and that the answer agrees with the C. A repository
 * that only has the file can check a page against it; it cannot check the file
 * against the code, which is why the second half is not going anywhere.
 */
function checkApiJson(root, problems, members, events) {
    const path = Path.Join(root, "api.json");
    const none = { catalog: { Widgets: [], Globals: [], Types: [], Libraries: [] },
                   checked: 0, ok: false };

    if (!File.Exists(path)) {
        problems.push("api.json is missing -- run tools/apijson.sh");
        return none;
    }
    let onDisk = null;
    try { onDisk = File.LoadJson(path); }
    catch (e) {
        problems.push(`api.json: ${e.message}`);
        return none;
    }
    /* The file's own `Commit` is kept, so a checkout generated at a tag checks
     * green: the documentation repositories pin a ref and not a hash. */
    const catalog = apiCatalog(root, onDisk.Commit || "");

    if (JSON.stringify(onDisk) !== JSON.stringify(catalog)) {
        /* **Which piece differs, and not only that one does.** A CI log that
         * says *api.json is stale* sends the reader to regenerate a file that
         * may be right except for one list; naming the path makes the answer
         * the log. */
        problems.push("api.json is not what the runtime says -- " +
                      firstDifference(onDisk, catalog, "api.json") +
                      " -- run tools/apijson.sh");
    }

    /* **Every native member a registration table declares is in its class's
     * own list**, which is the one thing a page is written around and the one
     * thing the file could get quietly wrong. */
    const own = {};
    for (const w of catalog.Widgets) {
        own[w.Name] = {};
        for (const m of w.Members)
            own[w.Name][m.Name] = m.Kind;
    }
    const KIND = { "method": "Method", "property": "Property",
                   "read-only property": "ReadOnly" };
    const owner = tableClasses(root);
    let   checked = 0;

    for (const m of members) {
        const cls = owner[m.table];
        if (!cls || !own[cls])
            continue;
        checked++;
        if (own[cls][m.name] !== KIND[m.kind])
            problems.push(`api.json: ${cls}.${m.name} is a ${m.kind} in the C ` +
                          `and ${own[cls][m.name] || "nothing"} there`);
    }

    /* Every event the runtime raises is somewhere in it, and the names the C
     * gives a type or a nested global are in it too. */
    const raised = new Set();
    for (const w of catalog.Widgets)
        for (const e of w.Events) raised.add(e.Name);
    for (const l of catalog.Libraries)
        for (const c of l.Classes)
            for (const e of c.Events) raised.add(e.Name);
    for (const t of catalog.Types)
        for (const e of t.Events || []) raised.add(e.Name);
    for (const name in events)
        if (!raised.has(name))
            problems.push(`api.json: event ${name} is raised and nowhere in it`);

    const named = new Set();
    for (const c of sources(root))
        for (const m of NAMED_TYPE.Matches(File.Load(c))) named.add(m.Group(1));
    const types = new Set(catalog.Types.map((t) => t.Name));
    for (const n of named)
        if (!types.has(n))
            problems.push(`api.json: the type ${n} is declared and not in it`);

    /* **And whatever reached the manifest says what it is for**, whichever
     * road it came by. The checks above ask the owners they know how to find;
     * this asks the file every documentation page is written from, so an
     * owner none of them finds still cannot arrive in it blank. It is the
     * check that would have caught `Desktop.Entries`, `MenuItem`, `Action`
     * and `AudioPlayer`, thirty-seven members with no description at all, and
     * `Date.UTC`, which is the language's and not this runtime's. */
    for (const section of ["Widgets", "Globals", "Types"])
        for (const owner of catalog[section])
            for (const m of owner.Members || [])
                if (!String(m.Doc || "").trim())
                    problems.push(`api.json: ${owner.Name}.${m.Name} says nothing about what it is for`);
    for (const g of catalog.Globals)
        if (LANGUAGE_GLOBALS.has(g.Name))
            problems.push(`api.json: ${g.Name} is the language's, not this runtime's surface`);

    const namedGlobals = new Set(catalog.Globals.map((g) => g.Name));
    for (const v of NESTED_OWNERS)
        if (!namedGlobals.has(v))
            problems.push(`api.json: the nested global ${v} is not in it`);

    /* And the two objects a table describes and nothing owns -- a menu item
     * and a command, which the manifest carries so `forms.md`'s prose can be
     * held to the code. Their tables are named with a `type` line now, so the
     * manifest has them by the road every named type takes; this still holds
     * the C's entries to it, one by one. */
    const forms   = { menuitem_props: "MenuItem", action_props: "Action" };
    const ofType  = {};
    for (const t of catalog.Types)
        ofType[t.Name] = new Set(t.Members.map((m) => m.Name));

    for (const c of sources(root)) {
        const src = File.Load(c);

        for (const t of TABLE.Matches(src)) {
            const type = forms[t.Group(1)];
            if (!type)
                continue;
            checked++;
            for (const g of GETSET.Matches(t.Group(2)))
                if (!ofType[type] || !ofType[type].has(g.Group(1)))
                    problems.push(`api.json: ${type}.${g.Group(1)} is in the C ` +
                                  `and not in it`);
            for (const f of CFUNC.Matches(t.Group(2)))
                if (!ofType[type] || !ofType[type].has(f.Group(1)))
                    problems.push(`api.json: ${type}.${f.Group(1)} is in the C ` +
                                  `and not in it`);
        }
    }

    return { catalog: catalog, checked: checked, ok: true };
}

/*
 * ------------------------------------------------------------ the classes
 *
 * The reference pages this block was written for moved to `bintana-docs`; what
 * stays is the map from a member table to its class, which `checkShadows` and
 * `checkApiJson` need.
 *
 * Which members belong to which class is read out of the **class registration**
 * and not from a list kept here: `BTA_CLASS_ENUM_TEXT("TableView", "Control",
 * build_table, table_props, ...)` names the class and its table of members in
 * one line, which is the only place those two facts are already together. A
 * variant with no table (`BTA_CLASS_BARE`) names a boolean in that position and
 * simply matches nothing.
 *
 */
const CLASS_NAME = new Regex("BTA_CLASS(?:_\\w+)?\\s*\\(\\s*\"(\\w+)\"");
const CLASS_REG = new Regex(
    "BTA_CLASS(?:_\\w+)?\\s*\\(\\s*\"(\\w+)\"\\s*,\\s*(?:\"\\w+\"|NULL)\\s*,\\s*\\w+\\s*,\\s*(\\w+)");
const CLASS_PARENT = new Regex(
    "BTA_CLASS(?:_\\w+)?\\s*\\(\\s*\"(\\w+)\"\\s*,\\s*(?:\"(\\w+)\"|NULL)");

/*
 * table -> class, off the registrations: the only place those two facts are
 * already together.
 *
 * **One class does not name its table in the registration**: `Widget`'s members
 * are handed over by `bta_widget_base_props()` and arrive there as a local
 * called `base`, so the line says `base` where every other says `label_props`.
 * One alias, which is cheaper than either teaching this to follow a C function
 * or leaving the root class of the whole set unchecked.
 */
const TABLE_ALIAS = { base: "widget_props" };

function tableClasses(root) {
    const owner = {};

    for (const c of sources(root)) {
        const src = File.Load(c);
        for (const m of CLASS_REG.Matches(src))
            owner[TABLE_ALIAS[m.Group(2)] || m.Group(2)] = m.Group(1);
    }
    return owner;
}

/*
 * A subclass member that shadows one of its base's, and **says something
 * different**.
 *
 * The `Expand`/`ExpandNode` and `Remove`/`RemoveRow` traps: a method on a
 * subclass hides the base's on the prototype, and this check could not see it
 * because the base's row documents the name *somewhere* -- `api.sh` asks
 * whether a name is documented, not under which class.
 *
 * Two kinds are checkable, and the check is deliberately no wider than that:
 * a property answered by a method (or the reverse), and two methods declaring a
 * different number of parameters. **A property overridden by a property is
 * legitimate** -- `Split.Arrangement` narrows what its `Fixed` slot accepts on
 * purpose -- and a method overridden by a method with the same signature is an
 * override, not a shadow. What is left out is a subclass that redefines the
 * same name with the same shape and a different *meaning*, which no parser can
 * tell; the signature comments are what make even this much mechanical.
 */
/*
 * A shadow that is deliberate, named with the sentence that argues it.
 *
 * None today. The one it had was `Popover.Visible`, a read-only property over
 * `Widget`'s settable one, which existed because the popover was a control
 * whose open state a program could not be allowed to assign; the control went
 * and the verb that replaced it (`Popover.Show`) has no property to shadow. A
 * name that comes back here needs the same kind of argument -- a read-only
 * property over a settable one is a name a program will try to assign and
 * cannot -- which is why this is a list and not a rule.
 */
const SHADOW_INTENDED = [];

function checkShadows(root, members, problems) {
    const parent = {};
    const owner  = tableClasses(root);

    for (const c of sources(root)) {
        const src = File.Load(c);
        for (const m of CLASS_PARENT.Matches(src))
            parent[m.Group(1)] = m.Group(2) || null;
    }

    const mine = {};
    for (const m of members) {
        const cls = owner[m.table];
        if (!cls) continue;
        if (!mine[cls]) mine[cls] = [];
        if (!mine[cls].some((one) => one.name === m.name && one.kind === m.kind))
            mine[cls].push(m);
    }

    let checked = 0;

    for (const cls in mine) {
        for (let up = parent[cls]; up; up = parent[up]) {
            const base = mine[up];
            if (!base) continue;

            for (const m of mine[cls]) {
                const b = base.find((one) => one.name === m.name);
                if (!b) continue;
                if (SHADOW_INTENDED.includes(`${cls}.${m.name}`)) continue;

                checked++;
                if (b.kind !== m.kind) {
                    problems.push(`${cls}.${m.name} is a ${m.kind} and shadows ` +
                                  `${up}.${b.name}, a ${b.kind}`);
                    continue;
                }
                if (m.kind !== "method") continue;

                const a = Widget.Signature(cls, m.name);
                const z = Widget.Signature(up, b.name);

                if (a !== null && z !== null &&
                    signatureParams(a).length !== signatureParams(z).length)
                    problems.push(`${cls}.${m.name}${a} shadows ` +
                                  `${up}.${b.name}${z}`);
            }
        }
    }
    return checked;
}

/* A parameter list split at its **top-level** commas, so `[{A, B}]` is one
 * argument and not three. */
function splitTop(text) {
    const out = [];
    let   depth = 0;
    let   cur   = "";

    for (const ch of text) {
        if (ch === "[" || ch === "{" || ch === "(") depth++;
        if (ch === "]" || ch === "}" || ch === ")") depth--;
        if (ch === "," && depth === 0) {
            out.push(cur.trim());
            cur = "";
            continue;
        }
        cur += ch;
    }
    if (cur.trim()) out.push(cur.trim());
    return out;
}

/* The parameter names a declared signature has: `([container])` is
 * `container`, `(...args)` is `args`, and a `{…}` shape is `options`. */
function signatureParams(sig) {
    return splitTop(sig.slice(1, -1)).map((part) => {
        let arg = part;
        if (arg.startsWith("[") && arg.endsWith("]")) arg = arg.slice(1, -1);
        if (arg.startsWith("{")) return "options";
        return arg.startsWith("...") ? arg.slice(3) : arg;
    });
}

/*
 * ------------------------------------------------ what a class answers
 *
 * The questions a class answers by **name** -- `Widget.PropertyNames(type)`,
 * `Methods`, `EventNames`, `TextProperties`, `PropertyOptions`, `Member`, and
 * the `New`/`Types`/`Available` they joined -- are built by
 * `JS_SetPropertyStr` on the root constructor, which is in no
 * `JSCFunctionListEntry` table. So the scan above cannot see them: measured
 * when this was written, `New`, `Types` and `Available` were public and called
 * by the IDE, and nothing here would have failed had any of them lost its row.
 *
 * They are read from where they are installed and held to the same rule, with
 * the qualified spelling -- `` `Widget.Types(` `` -- because that is what tells
 * a static from the instance method of the same name.
 */
const WIDGET_STATIC = new Regex(
    "JS_SetPropertyStr\\(\\s*ctx,\\s*ctor,\\s*\"([A-Za-z_]\\w*)\"");

function checkWidgetStatics(root, problems) {
    const src = File.Load(Path.Join(root, "runtime/src/bta_widget.c"));
    let   count = 0;

    /* **The row is the documentation repository's now.** `bintana-docs`'
     * `check/` holds every native static of every class to one, out of
     * `api.json`; what stays here is that they answer without a display and
     * that every method and event declares its parameters. */
    for (const m of WIDGET_STATIC.Matches(src))
        count++;

    /*
     * And it has to answer **here**, where there is no display at all: the
     * point of asking a class is that no control is built, and a query that
     * reached GTK would make this the project it cannot run in.
     */
    try {
        if (!Widget.EventNames("Button").includes("Click"))
            problems.push("Widget.EventNames(\"Button\") answers without Click");
    } catch (e) {
        problems.push(`Widget.EventNames("Button") failed in a project with ` +
                      `no display: ${e.message}`);
    }

    /*
     * **And every method and event declares its parameters.** A signature lives
     * beside the member -- a comment above its C entry, or a `static
     * Signatures` on a class of the project's own -- and one that is missing is
     * a method the IDE's completion cannot hint. Asked of
     * the runtime rather than of the comments, so it is the same answer a
     * caller gets.
     */
    for (const type of Widget.Types()) {
        for (const method of Widget.Methods(type))
            if (Widget.Signature(type, method) === null)
                problems.push(`${type}.${method} declares no signature -- a ` +
                              `comment above its entry, or static Signatures ` +
                              `on the class`);

        for (const event of Widget.EventNames(type))
            if (Widget.EventSignature(type, event) === null)
                problems.push(`${type}.${event} declares no signature -- a ` +
                              `comment above the class row that lists it`);
    }
    return count;
}

/*
 * ------------------------------------------ what a global's verbs are called
 *
 * **Every native verb of a global declares its parameters**, the rule the
 * widgets' methods have been held to -- and it was not, for the half of the
 * language a program uses most: `File.Load`, `Locale.Text`, `Widget.New` and
 * a hundred and sixty more are registered with `JS_SetPropertyStr` or in a
 * table no class row owns, and the extractor only read comments above a class
 * table's entries. So the completion popup said `(...)` for every one of them.
 *
 * Asked of the runtime, as `Widget.Members` answers the IDE: a `Method` or a
 * `Static` with no `Signature` is the failure. A verb written in JavaScript is
 * answered by the parser out of its own source and needs nothing written; one
 * written in C needs the one-line comment above its entry. Only the globals
 * the C installs are asked, because those are the ones whose parameters exist
 * nowhere else.
 */
const NAMED_TYPE = new Regex("^\\s*/\\*\\s*type\\s+([A-Za-z_][\\w.]*)\\s*\\*/", { Multiline: true });

/*
 * **A global that a build leaves out still has its names**, from a table of
 * `{ name, arity }` in the branch without the library -- `http_missing_names`
 * when libsoup is absent -- so a program fails where it calls rather than where
 * it looks. That table is a second list of what the real one declares, and it
 * drifted: the `*Wait` verbs gained a `[cancellable]` and the list kept the old
 * arity, which only a build without libsoup (CI's macOS job) saw, as api.json
 * disagreeing with the runtime. So each `X_missing_names` is held to `X_props`,
 * name for name and arity for arity. Answers how many names were compared.
 */
const MISSING_TABLE = new Regex(
    "static const struct \\{[^}]*\\} (\\w+)_missing_names\\[\\]\\s*=\\s*\\{([\\s\\S]*?)\\n\\};");
const MISSING_ROW = new Regex("\\{\\s*\"([A-Za-z_]\\w*)\"\\s*,\\s*(\\d+)\\s*\\}");

function checkUnbuiltNames(root, problems) {
    let compared = 0;
    for (const c of sources(root)) {
        const src = File.Load(c);
        for (const missing of MISSING_TABLE.Matches(src)) {
            const prefix = missing.Group(1);
            const real = TABLE.Matches(src).find((t) => t.Group(1) === `${prefix}_props`);
            if (!real) {
                problems.push(`${Path.Name(c)}: ${prefix}_missing_names has no ${prefix}_props to follow`);
                continue;
            }
            const arity = new Map();
            for (const f of CFUNC.Matches(real.Group(2))) arity.set(f.Group(1), Number(f.Group(2)));
            const listed = new Set();
            for (const row of MISSING_ROW.Matches(missing.Group(2))) {
                const name = row.Group(1), n = Number(row.Group(2));
                listed.add(name);
                compared++;
                if (!arity.has(name))
                    problems.push(`${Path.Name(c)}: ${prefix}_missing_names has ${name}, ` +
                                  `which ${prefix}_props does not`);
                else if (arity.get(name) !== n)
                    problems.push(`${Path.Name(c)}: ${prefix}_missing_names gives ${name} ` +
                                  `${n} parameters and ${prefix}_props ${arity.get(name)} -- ` +
                                  `a build without the library would publish the wrong one`);
            }
            for (const name of arity.keys())
                if (!listed.has(name))
                    problems.push(`${Path.Name(c)}: ${prefix}_props has ${name}, which ` +
                                  `${prefix}_missing_names leaves out`);
        }
    }
    return compared;
}

function checkGlobalSignatures(root, problems) {
    /* And the owners hung off a global -- `Desktop.Entries` -- which no line
     * installs on the global object: the scan below cannot find them, and
     * that is how six verbs went without a signature or a word for as long
     * as they did. */
    const names = new Set(["Widget", ...NESTED_OWNERS]);
    for (const c of sources(root)) {
        const src = File.Load(c);
        for (const m of GLOBAL_INSTALL.Matches(src)) names.add(m.Group(1));
        /* A prototype no global holds, named where its table is, is asked the
         * same question: its table is the whole of what an editor knows. */
        for (const m of NAMED_TYPE.Matches(src)) names.add(m.Group(1));
    }

    let checked = 0;
    for (const name of [...names].sort()) {
        let members;
        try { members = Widget.Members(name); } catch (e) { continue; }
        for (const m of members) {
            if (m.Kind !== "Method" && m.Kind !== "Static") continue;
            /* A static *accessor* (`Task.Limit`) has no parameters to
             * declare: `Params` is -1 for it, as for any property. */
            if (m.Kind === "Static" && m.Params === -1) continue;
            checked++;
            if (!m.Signature)
                problems.push(`${name}.${m.Name} declares no signature -- a ` +
                              `one-line /* ${m.Name}(...) */ above the line that ` +
                              `installs it`);
        }
    }
    return checked;
}

/*
 * ------------------------------------------------ what a member is for
 *
 * **Every native member says what it is for, beside itself.** The description
 * is written once, in the comment above the member's C entry -- the lines after
 * its signature -- and everything else reads it: `Widget.Members` hands it to
 * the IDE's completion, and `tools/docs` writes it into the rows of `docs/llm`
 * and `docs/reference`. So a member with none is a hole in all three at once,
 * and this names it.
 *
 * Asked of the runtime, the way the IDE asks: the members of every widget
 * class, of every global the C installs and of every prototype a `type X`
 * comment names, and every event of every widget class -- and the members
 * written in JavaScript the same way: rad.js's and forms.js's, asked of the
 * same classes, and every class a library under `lib/` declares, asked through
 * its sources. Those say what they are for in the JSDoc comment above the
 * declaration, which the parser reads and `Doc` carries.
 *
 * A `<control>_<event>` method is a handler the class wrote for itself and
 * not something a caller writes, so it is not asked about.
 */
function checkDocs(root, problems) {
    const owners = new Set(["Widget", ...Widget.Types(), ...NESTED_OWNERS]);
    for (const c of sources(root)) {
        const src = File.Load(c);
        for (const m of GLOBAL_INSTALL.Matches(src)) owners.add(m.Group(1));
        for (const m of NAMED_TYPE.Matches(src)) owners.add(m.Group(1));
    }
    /* Counted once per description and not once per class: a control
     * inherits a hundred members, and each is one thing written once. */
    const libSources = librarySources(root);
    for (const src of libSources)
        for (const s of Source.Symbols(src))
            if (s.Kind === "Class") owners.add(s.Name);
    const written = new Set();
    const seen = new Set();
    for (const name of [...owners].sort()) {
        let members;
        try { members = Widget.Members(name, { Sources: libSources }); } catch (e) { continue; }
        for (const m of members) {
            if (m.Name.includes("_")) continue;
            const key = `${name}.${m.Name}`;
            if (seen.has(key)) continue;
            seen.add(key);
            if (!m.Doc)
                problems.push(`${key} says nothing about what it is for -- ` +
                              (m.Native ? `the lines after its signature comment`
                                        : `a JSDoc comment above its declaration`));
            else written.add(`${m.Name}\u0000${m.Doc}`);
        }
    }
    for (const type of Widget.Types()) {
        for (const ev of Widget.EventNames(type)) {
            const doc = Widget.EventDoc(type, ev);
            if (!doc)
                problems.push(`${type}.${ev} (event) says nothing about what it is ` +
                              `for -- the lines after its comment above the class row`);
            else written.add(`event ${ev}\u0000${doc}`);
        }
    }
    return written.size;
}

/*
 * **Who answers an event is one question, asked in one place.** A control is
 * answered by its own `On` or by `<name>_<event>` on its form, and
 * `bta_emit`/`bta_has_handler` (`bta_widget.c`) know both. A file that spells
 * the name and looks on the form by itself forgets the `On`: the editor's
 * completion did, and an `On("Complete")` was taken and never asked. A menu
 * item is not a control and has no `On`, so `bta_menu.c` may spell one.
 */
const LOOKUP = new Regex(/g_strdup_printf\(\s*"%s_(?:%s|[A-Z][A-Za-z]*)"/g);

function checkHandlerLookups(root, problems) {
    let files = 0;
    for (const src of sources(root)) {
        files++;
        const name = Path.Name(src);
        if (name === "bta_widget.c" || name === "bta_menu.c") continue;
        for (const m of LOOKUP.Matches(File.Load(src)))
            problems.push(`${name} looks a handler up by name (${m.Value}): ask ` +
                          `bta_has_handler, which knows the control's On too`);
    }
    return files;
}

/* ------------------------------------------------------------------- links
 *
 * **Does every relative link in the documentation still land on a file?**
 * The other checks here ask whether what exists is written down; this one asks
 * whether what is written down still exists. It is the failure a reorganisation
 * leaves behind and nothing notices: `docs/issues/ISSUE-printing.md` was deleted
 * the day printing arrived, and two pages went on pointing at it -- still saying
 * there was no printer, in prose that read as current. The bookkeeping in
 * `docs/issues/README.md` was updated by hand and the two paragraphs were not,
 * which is the whole argument for this being a check and not a habit.
 *
 * **The documentation and not the examples.** `docs/` and the Markdown at the
 * root are the pages somebody reads by following links; a `.md` under
 * `examples/` is that project's own data -- `examples/markdown/Guide.md` points
 * at a picture that is deliberately not there, which is what the example is
 * demonstrating.
 *
 * **Code spans are not links.** `` `[text](href)` `` in a table of Markdown
 * syntax is prose about the format, and so is a regular expression with
 * brackets in it. Everything between backticks is taken out before the links
 * are read -- the same way the reader takes it.
 */
const LINK = new Regex("(!?)\\[[^\\]]*\\]\\(([^)\\s]+)\\)");
const CODE = new Regex("```[^]*?```|`[^`\\n]*`");

/* The path as the reader would name it: `docs/llm/markdown.md` and not the
 * whole of this machine, since the same basename is four files here. */
function relative(root, path) {
    return Path.Relative(path, root);
}

function docFiles(root) {
    const out = Directory.Files(root, { Pattern: "*.md" });
    out.push(Path.Join(root, "examples", "README.md"));

    for (const f of Directory.Files(Path.Join(root, "docs"),
                                    { Pattern: "*.md", Recursive: true }))
        out.push(f);
    return out;
}

function checkLinks(root, problems) {
    const files = docFiles(root);
    let   links = 0;

    for (const path of files) {
        const text = CODE.Replace(File.Load(path), "");
        const dir  = Path.Parent(path);

        for (const m of LINK.Matches(text)) {
            /* The fragment is the heading and not the file; an address with a
             * scheme is somebody else's to keep, and a bare `#anchor` is this
             * page's own. */
            const target = m.Group(2).split("#")[0];

            if (target === "" || new Regex(/^(?:https?|mailto):/).IsMatch(target))
                continue;

            links++;
            if (!File.Exists(Path.Join(dir, target)))
                problems.push(`${relative(root, path)}: ` +
                              `${m.Group(1) ? "picture" : "link"} to ${target}, ` +
                              `which is not there`);
        }
    }
    return { links, pages: files.length };
}

/*
 * **Every example is in the tour, and the page that lists them is current.**
 * `examples/tour.json` is the order the examples are read in, which the IDE's
 * *Open an example* and `examples/README.md` both follow; an example added and
 * left out of it would be offered nowhere in order, and a description edited
 * and not carried to the page reads one thing on GitHub and another in the
 * IDE. `tools/examples.sh` rewrites the page.
 */
function checkTour(root, problems) {
    for (const p of tourProblems(root)) problems.push(p);
    const path = Path.Join(root, "examples", "README.md");
    try {
        if (!File.Exists(path) || File.Load(path) !== tourReadme(root))
            problems.push("examples/README.md: not what the tour says -- run tools/examples.sh");
    } catch (e) {
        problems.push(`examples/README.md: ${e.message}`);
    }
    return tourCount(root);
}

/*
 * **A refusal a program can catch is never an `InternalError`.** Upstream
 * QuickJS made that class uncatchable from JavaScript (quickjs-ng `db0fe52`),
 * because it means the engine is in a state nobody should carry on from -- and
 * the runtime used to throw one 122 times for ordinary failures: `File.Load`'s
 * *cannot read*, a refused Zip, a database that would not open. Under that
 * engine every `try { File.Load(p) } catch` stops catching, and nothing fails
 * to build. `JS_ThrowPlainError` is the spelling, or a `TypeError` or
 * `RangeError` where that is what the refusal is.
 */
function uncatchable(root, path, src, problems) {
    if (!src.includes("JS_ThrowInternalError")) return;
    src.split("\n").forEach((line, i) => {
        if (line.includes("JS_ThrowInternalError"))
            problems.push(`${relative(root, path)}:${i + 1}: JS_ThrowInternalError ` +
                          `is a throw JavaScript cannot catch -- JS_ThrowPlainError`);
    });
}

function Main() {
    const root = Application.Arguments[0] || Path.Parent(Application.Directory);
    const problems = [];
    const members  = [];          /* { name, kind, table } */
    const events   = {};          /* name -> arity */

    /*
     * The runtime's half of the surface check.
     *
     * The documentation's half -- pages against `api.json`, the rows, the
     * links between them -- lives in `bintana-docs`, where the pages are. What
     * is left here is what only the C and the prelude can answer: that every
     * member has a signature and a description beside it, that `api.json` is
     * what the runtime says and what the C declares, and that the pages which
     * stayed do not point at a file that is gone.
     */
    for (const c of sources(root)) {
        const src = File.Load(c);

        for (const t of TABLE.Matches(src)) {
            if (NOT_PUBLISHED.includes(t.Group(1))) continue;
            const body = t.Group(2);

            for (const g of GETSET.Matches(body))
                members.push({ name: g.Group(1), table: t.Group(1),
                               kind: g.Group(3) === "NULL" ? "read-only property" : "property" });
            for (const f of CFUNC.Matches(body))
                members.push({ name: f.Group(1), table: t.Group(1), kind: "method" });
        }
        for (const e of EMIT.Matches(src)) {
            const n = Number(e.Group(2));
            events[e.Group(1)] = Math.max(events[e.Group(1)] || 0, n);
        }
        uncatchable(root, c, src, problems);
    }
    for (const name in HELPER_EVENTS)
        events[name] = Math.max(events[name] || 0, HELPER_EVENTS[name]);

    const statics = checkWidgetStatics(root, problems);
    const verbs   = checkGlobalSignatures(root, problems);
    const unbuilt = checkUnbuiltNames(root, problems);
    const docs    = checkDocs(root, problems);
    const libs    = checkLibraryScopes(root, problems);
    const prelude = checkPreludeScope(root, problems);
    const shadows = checkShadows(root, members, problems);
    const api     = checkApiJson(root, problems, members, events);
    const named   = api.ok ? checkGlobalsListed(problems, api.catalog) : 0;
    const options = api.ok ? checkOptionsDeclared(api.catalog, problems) : 0;
    const links   = checkLinks(root, problems);
    const tour    = checkTour(root, problems);
    const lookups = checkHandlerLookups(root, problems);

    for (const p of problems) Console.WriteLine(`  ${p}`);
    Console.WriteLine(problems.length
        ? `api: ${problems.length} wrong, of ${statics} class statics, ` +
          `${Dictionary.Count(events)} events, ${verbs} global verbs and ` +
          `${libs.names} names in lib/`
        : `api: ${statics} class statics, ${verbs} global verbs with their ` +
          `parameters named, ${docs} members and events saying what they are for, ` +
          `in C and in JavaScript, ${options} taking options with their keys declared, ` +
          `${shadows} member${shadows === 1 ? "" : "s"} ` +
          `checked for shadowing a base one, ${api.checked} members held to ` +
          `api.json, ${libs.names} top-level names in lib/ with no two ` +
          `libraries claiming one and ${prelude} in the prelude with none ` +
          `declared twice, ${unbuilt} names a build without a library keeps ` +
          `as the real tables declare them, and all ${named} globals the runtime ` +
          `installs accounted for, ${tour.examples} examples in the ${tour.chapters} ` +
          `chapters of the tour,  C files with no handler looked up beside the dispatch -- and ${links.links} link${links.links === 1 ? "" : "s"} ` +
          `over the ${links.pages} pages of docs/ that stayed land somewhere`);
    Application.Quit(problems.length ? 1 : 0);
}
