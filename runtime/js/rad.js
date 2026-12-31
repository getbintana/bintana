/*
 * rad.js -- the JS half of the Bintana runtime.
 *
 * Baked into the binary and evaluated once, after the native widget classes
 * are installed as globals.  Anything expressible in JS belongs here rather
 * than in C.
 */
"use strict";

/*
 * **The whole file is one block**, as forms.js is, and that is what keeps its
 * helpers to itself. In strict code a `function`, `const`, `let` or `class`
 * inside a block is the block's. Before, every helper here was a name of the
 * program's: a project that declared `function regexFlags` broke every
 * `Regex`, one with `function csvDetect` made `Csv.Parse` stop splitting, one
 * with a `const GLOBAL` did not load ("redeclaration of 'GLOBAL'"), and fifty
 * helpers -- `plainData`, `sameValue`, `runTests` -- were in
 * `Runtime.Globals()` for completion to offer. What this file publishes it
 * publishes by assignment (`GLOBAL.Regex = ...`); what forms.js uses of it
 * goes through `__prelude__` and what C calls through `preludeHooks`, both at
 * the end, and the hatches delete both names. The body is not indented one
 * level for the block: it would rewrite every line's history for a brace.
 */
{

/*
 * The global object, held before the name is taken away.
 *
 * `globalThis` is not part of the language a Bintana project sees: it is the
 * back door to everything at once, and Namespace() is the way to publish here.
 * The runtime deletes the name once this file has run, so anything below that
 * still needs the object has to have captured it -- which is what this is.
 */
const GLOBAL = globalThis;

/*
 * The raw scheduling primitives, held for the same reason and on the same terms.
 *
 * Timer is what a project schedules with; these are what Timer is built out of,
 * and once it exists they are the low-level way of saying the same thing worse.
 * The runtime deletes their names too, so this is the last place they are
 * spelled.
 */
const setTimer     = setInterval;
const setOnceTimer = setTimeout;
const clearTimer   = clearInterval;

/*
 * The forward-only clock, held on exactly the same terms.
 *
 * `Stopwatch` below is what a project measures a duration with; this is what it
 * is built out of, and a bare reading of it counts from the machine's boot and
 * means nothing on its own -- so the runtime takes the name away and this is the
 * last place it is spelled.
 */
const monotonicNow = monotonic;

/*
 * The two hooks a `.record` file needs, held on the same terms.
 *
 * A record's shape may live in a file beside its class, the way a form's tree
 * lives in a `.form`, and finding that file is the runtime's own index -- the
 * one that finds a class's `.form`, with the other extension (`bta_form.c`).
 * What the file's `of` names -- another Record class -- has to resolve the way
 * the rest of the runtime resolves a name, and JavaScript cannot evaluate one
 * (`eval` is not part of this language), so the runtime hands both over.
 * `Record.File` is the first one's public face; the names go with the hatches.
 */
const findRecordFile = recordFile;
const resolveName    = classOfName;
const sealObject     = strictSeal;

/*
 * The reflection this file is built out of, held on the same terms.
 *
 * Discovering what a control can be asked for is the runtime's job, and the
 * answer it publishes is Widget.PropertyNames() -- so the poking underneath is
 * an implementation detail, and the names for it are taken away with the rest.
 */
const defineProperty = Object.defineProperty;
const prototypeOf    = Object.getPrototypeOf;
const ownNames       = Object.getOwnPropertyNames;
const ownDescriptor  = Object.getOwnPropertyDescriptor;

/*
 * Reading a dictionary, held on the same terms -- and this one is not
 * reflection.  What a plain object holds is data, which is why `Object.keys` is
 * part of the language while `getOwnPropertyNames` is not; `Dictionary` is the
 * name a project reads a bag with, and these two are what it is built out of and
 * what this file reads its own bags with.  Held so that taking the names away is
 * a line in close_hatches() rather than a rewrite here.
 */
const ownKeys     = Object.keys;
const objectProto = Object.prototype;
const hasOwn      = objectProto.hasOwnProperty;

/* ------------------------------------------------------------------------
 * localeCompare, refused by name.
 *
 * QuickJS is built without ICU, so there is no `Intl` and this falls back to
 * comparing code units -- which is not a rough alphabetical order but a
 * different one, in the language this runtime is commented in.  Measured:
 *
 *     "Álvarez".localeCompare("Zapata")                  ->  1
 *     ["Zapata","Álvarez","acosta","Ñandú"].sort(cmp)    ->  Zapata, acosta,
 *                                                            Álvarez, Ñandú
 *
 * **It answers exactly what no comparator at all answers**, which is what makes
 * it worse than missing: the name is right, the arguments are right, it returns
 * -1/0/1, it never throws, and the list comes out sorted wrongly.  Five
 * documents warned about it and nothing ever argued for keeping it, so it is a
 * refusal now, and the refusal names the answer -- the same bargain as the
 * QuickJS patch that made *"no 'Txt' to assign"* say which property.
 *
 * **Here and not in close_hatches** because a deletion would say only *not a
 * function*, and this can say what to use instead.  Either place would have
 * reached both sides -- a worker evaluates this file entire, and it calls
 * bta_close_hatches too -- so the choice is about the message and nothing else.
 *
 * **One sentence on both sides now.** It used to send a worker to the main
 * thread, because `bta_locale_init` was not called there and `Locale.Compare`
 * was missing along with the catalogue.  `bta_locale_init_for` gives a worker
 * the whole `Locale`, its own catalogue pinned to the language at `Start`, so
 * pointing at `Locale.Compare` -- or at `Locale.Text` -- is right wherever
 * this is read.
 * ---------------------------------------------------------------------- */

defineProperty(String.prototype, "localeCompare", {
    configurable: true,
    writable:     true,
    value() {
        throw new TypeError(
            "localeCompare compares code units on this engine, so it is " +
            "refused -- use Locale.Compare");
    },
});

/*
 * **And the `toLocale…String` family, for the same reason**: the engine has no
 * `Intl`, so each answers in the engine's own format whatever the desktop is.
 * Measured on a desktop in `es_AR`: `(1234.5).toLocaleString()` is `1234.5`
 * (no grouping, a point where the window writes a comma),
 * `toLocaleDateString()` is `12/31/1969` (US order) and `toLocaleTimeString()`
 * is `09:00:00 PM`. They look localised and are not, which is the trap
 * `localeCompare` was; `Locale` is what writes these the desktop's way.
 * `toLocaleUpperCase`/`LowerCase` are left alone: they answer right (`ñ` is
 * `Ñ`), and a case mapping is not a format.
 */
const refuseLocale = (proto, name, use) => defineProperty(proto, name, {
    configurable: true,
    writable:     true,
    value() {
        throw new TypeError(`${name} writes the engine's format, not this desktop's, ` +
                            `so it is refused -- use ${use}`);
    },
});
refuseLocale(Number.prototype, "toLocaleString", "Locale.Number(value)");
refuseLocale(BigInt.prototype, "toLocaleString", "Locale.Number(value)");
refuseLocale(Date.prototype, "toLocaleString", 'Locale.Date(when, "DateTime")');
refuseLocale(Date.prototype, "toLocaleDateString", "Locale.Date(when)");
refuseLocale(Date.prototype, "toLocaleTimeString", 'Locale.Date(when, "Time")');
refuseLocale(Array.prototype, "toLocaleString",
             "the items written with Locale.Number or Locale.Date, then join");
/* And the one every plain object inherited, which answered `[object Object]`
 * under a name that promises the desktop's format. Replaced before
 * `bta_close_hatches` closes `Object.prototype`, which still allows it. */
refuseLocale(objectProto, "toLocaleString",
             "String(value), or Locale.Number / Locale.Date for what it holds");

/*
 * **A property this runtime renamed, refused under its old name**: the half of
 * `bta_retire_properties` (bta_language.c) for a class written here. A read of
 * a property that is gone is `undefined`, and `if (ws.Opened)` would be false
 * for ever with nothing said; this throws the row's sentence on a read or an
 * assignment instead. One function as both getter and setter is the mark the
 * member lists and the serialiser skip, so the refusal is never offered,
 * documented or saved.
 */
function retireProperty(klass, old, use) {
    const refuse = function () {
        throw new TypeError(`${new Regex(/Part$/).Replace(klass.name, "", 1)}.${old} is not part ` +
                            `of this language: use ${use}`);
    };
    defineProperty(klass.prototype, old, { configurable: true, get: refuse, set: refuse });
}

/* ------------------------------------------------------------------------
 * JSON files, which is what JSON is for here.
 *
 * A .form is JSON, project.btp is JSON, settings are JSON: reading one was
 * always `JSON.parse(File.Load(path))` and writing one always the same
 * stringify with the same indent and the same trailing newline.  Two names for
 * the pair, so neither the ceremony nor the choice comes up again.
 *
 * **Here and not in forms.js**, although the .form loader is its heaviest
 * caller: a worker thread runs this file and not that one, and JSON on a disk
 * is not a widget.  `Settings` below is the other caller, and it is right
 * here.
 * ---------------------------------------------------------------------- */

/**
 * the file, parsed. **The error names the file**, which is the whole reason to
 * use it over `JSON.parse(File.Load(p))` — a syntax error in *something* is not
 * an answer. A UTF-8 BOM, or a UTF-16LE/BE file a Windows editor wrote, arrives
 * as the text it looks like: `File.Load` normalizes it before this parses it
 * @returns {any}
 */
File.LoadJson = function (path) {
    const text = File.Load(path);
    try {
        return JSON.parse(text);
    } catch (e) {
        /* Whose fault it is, which a bare SyntaxError never says. */
        throw new SyntaxError(`${path}: ${e.message}`);
    }
};

/*
 * What JSON cannot hold is refused rather than written as something else.
 * `JSON.stringify` turns NaN and both infinities into `null`, and `undefined`
 * in a list into `null` too, and says nothing: a `0 / 0` in a setting came back
 * from the file as a null the program never stored.  The walk is the replacer,
 * so it sees each value after its `toJSON` (a Decimal, a Record) exactly as the
 * text will, and a WeakMap from each holder to its path is what lets the
 * refusal say `items[3].x` rather than `x`.  `JSON.stringify` itself stays the
 * language's, and is the way to write the nulls on purpose.
 *
 * `File.SaveJson` and `Settings.Set` share it: `root` is what the value itself is
 * called, and `refuse(where, what)` throws the caller's sentence.
 */
function jsonText(value, root, refuse) {
    const paths = new WeakMap();

    return JSON.stringify(value, function (key, v) {
        const above = paths.get(this);
        const here  = above === undefined ? root
                    : Array.isArray(this) ? `${above}[${key}]`
                    : above === "" ? key : `${above}.${key}`;

        if (typeof v === "number" && !Number.isFinite(v)) refuse(here, String(v));
        if (v === undefined && Array.isArray(this))       refuse(here, "undefined in a list");
        if (typeof v === "function" && Array.isArray(this)) refuse(here, "a function in a list");
        if (v === null && this[key] instanceof Date)      refuse(here, "a date that is not one");
        if (v !== null && typeof v === "object") paths.set(v, here);
        return v;
    }, 2);
}

/**
 * one canonical shape: indented by two, one trailing newline. Every `.form` and
 * every `project.btp` in this tree is written by it, which is why a file saved
 * by the IDE and one written by hand look the same. **What JSON cannot hold is
 * refused**, naming where it is: `NaN`, `Infinity` and `-Infinity`, an invalid
 * `Date`, and `undefined` or a function inside a list -- all of which `JSON.stringify` writes as `null`
 * without a word. To write those nulls on purpose, `File.Save(path,
 * JSON.stringify(value, null, 2))`
 */
File.SaveJson = function (path, value) {
    const text = jsonText(value, "", (where, what) => {
        const at = where === "" ? "the value itself" : `'${where}'`;
        throw new RangeError(`File.SaveJson: ${path}: ${at} is ${what}, which JSON cannot hold`
                             + ` -- JSON.stringify writes it as null, if that is what is meant`);
    });
    File.Save(path, `${text}\n`);
};

/* ------------------------------------------------------------------------
 * XML files, the same pair one medium over.
 *
 * A `.form` and `project.btp` are JSON; the formats other programs write are
 * XML -- MSPDI, SOAP, SVG -- and reading one was
 * `Xml.ParseBytes(File.LoadBytes(path))` with the path lost from the message.
 * The two names carry the two decisions: the error names the file, and what is
 * written is the canonical shape the DOM defines (declaration, indented by
 * two, one trailing newline).
 *
 * **Bytes and not `File.Load`**, because XML declares its own encoding: reading
 * it as UTF-8 text first would destroy a file written in ISO-8859-1 before the
 * declaration that says so could be honoured.  A worker runs this file and not
 * forms.js, and `Xml` is installed there too; see docs/plans/xml-plan.md.
 * ---------------------------------------------------------------------- */

/**
 * the file as a [`Xml`](docs/reference/globals/Xml.md) document. **The error
 * names the file**, and the document's own declaration says what encoding it is
 * in: this reads bytes, unlike `Load`
 * @returns {XmlDocument}
 */
File.LoadXml = function (path) {
    try {
        return Xml.ParseBytes(File.LoadBytes(path));
    } catch (e) {
        /* Whose fault it is, which the parser never says. */
        throw new SyntaxError(`${path}: ${e.message}`);
    }
};

/**
 * the canonical XML shape, atomically, honouring neither locale nor encoding
 * guesses
 */
File.SaveXml = function (path, node) {
    File.Save(path, Xml.Stringify(node));
};

/* ------------------------------------------------------------------------
 * Csv -- rows of text, the way spreadsheets and other programs exchange them.
 *
 * RFC 4180 and what is written in practice: a value in double quotes may hold
 * the separator, a line break or a quote written twice; a line ends in LF or
 * CRLF; a UTF-8 byte-order mark at the start is not part of the first heading.
 * **The separator is found when it is not given**: the one of `,` `;` tab `|`
 * that the first line holds most of, outside quotes. That is the case that
 * matters here: a spreadsheet in a locale whose decimal comma is the comma
 * writes `;`, and a reader that assumed `,` would see one column per line and
 * say nothing.
 *
 * **Every value is text.** What a column means -- a number, a date, a decimal
 * comma -- is the application's to decide, and a parser that guessed would
 * turn the code "00123" into 123 for everybody. Rows may have different
 * lengths; nothing is padded.
 *
 * Here and not in C because it is a loop over a string, and a worker runs this
 * file too.
 * ---------------------------------------------------------------------- */

const CSV_SEPARATORS = [",", ";", "\t", "|"];
/* What a value is quoted for whatever the separator written: a line break, any
 * separator `csvDetect` could take for the file's, a space at either end, and
 * the byte order mark `Parse` drops from the start. Made when first asked:
 * there is no `Regex` yet while this file loads. */
let csvQuoted = null;

function csvOptions(options, verb) {
    const o = options || {};
    if (typeof o !== "object") throw new TypeError(`Csv.${verb}: options are an object, got ${typeof o}`);
    const sep = o.Separator === undefined ? "" : String(o.Separator);
    if (sep.length > 1) throw new TypeError(`Csv.${verb}: Separator is one character, got ${JSON.stringify(sep)}`);
    const quote = o.Quote === undefined ? "\"" : String(o.Quote);
    if (quote.length !== 1) throw new TypeError(`Csv.${verb}: Quote is one character, got ${JSON.stringify(quote)}`);
    return { Separator: sep, Quote: quote, LineEnd: o.LineEnd === undefined ? "\n" : String(o.LineEnd) };
}

/* The separator the first record uses most, counted outside quotes. */
function csvDetect(text, quote) {
    const count = new Map(CSV_SEPARATORS.map((c) => [c, 0]));
    let quoted = false;
    for (let i = 0; i < text.length; i++) {
        const c = text[i];
        if (c === quote) quoted = !quoted;
        else if (!quoted && (c === "\n" || c === "\r")) break;
        else if (!quoted && count.has(c)) count.set(c, count.get(c) + 1);
    }
    let best = ",", most = 0;
    for (const c of CSV_SEPARATORS) if (count.get(c) > most) { best = c; most = count.get(c); }
    return best;
}

GLOBAL.Csv = {

    /**
     * the rows of a CSV text, each an array of strings. `options`:
     * `Separator` (one character; `""` or absent finds it among comma,
     * semicolon, tab and vertical bar), `Quote` (default `"`). A last line
     * break makes no empty row
     * @options Separator, Quote
     * @returns {string[][]}
     */
    Parse(text, options = undefined) {
        __bta_refuse(options, "Csv", "Parse");
        const o = csvOptions(options, "Parse");
        let t = String(text === undefined || text === null ? "" : text);
        if (t.charCodeAt(0) === 0xFEFF) t = t.slice(1);
        const sep = o.Separator || csvDetect(t, o.Quote);
        const q = o.Quote;
        const n = t.length, rows = [];
        const next = (c, from) => { const at = t.indexOf(c, from); return at < 0 ? n : at; };
        /* Value by value, jumping to the mark that ends it. Where each mark is
         * next is kept until it is passed: looked for again at every value, one
         * that is not in the text would cost the whole text each time. */
        let i = 0, sepAt = -1, lfAt = -1, crAt = -1, row = [];
        while (i < n || row.length) {
            let value = "";
            if (t[i] === q) {
                for (;;) {
                    const close = t.indexOf(q, i + 1);
                    if (close < 0) throw new SyntaxError("Csv.Parse: a quoted value is not closed");
                    value += t.slice(i + 1, close);
                    i = close + 1;
                    if (t[i] !== q) break;
                    value += q;     /* written twice: one, and the value goes on */
                }
            }
            if (sepAt < i) sepAt = next(sep, i);
            if (lfAt < i) lfAt = next("\n", i);
            if (crAt < i) crAt = next("\r", i);
            const end = Math.min(sepAt, lfAt, crAt);
            row.push(value + t.slice(i, end));
            i = end + 1;
            if (end === sepAt && end < n) continue;
            if (end === crAt && lfAt === i) i++;
            rows.push(row);
            row = [];
        }
        return rows;
    },

    /**
     * rows (arrays of values) as CSV text -- the inverse of `Parse`, named the
     * way `JSON.stringify` and `Xml.Stringify` are. A value is quoted when it
     * holds the separator, the quote, a line break, a space at either end or any
     * of the separators `Parse` looks for, so `Parse` with no options reads back
     * what was written;
     * `null` and `undefined` are empty, and a number is written as the
     * language writes it, never in the desktop's format. `options`:
     * `Separator` (default `,`), `Quote`, `LineEnd` (default LF)
     * @options Separator, Quote, LineEnd
     * @returns {string}
     */
    Stringify(rows, options = undefined) {
        __bta_refuse(options, "Csv", "Stringify");
        const o = csvOptions(options, "Stringify");
        if (!Array.isArray(rows)) throw new TypeError(`Csv.Stringify: rows are an array, got ${typeof rows}`);
        const sep = o.Separator || ",", q = o.Quote;
        if (!csvQuoted) csvQuoted = new Regex(/[\r\n,;\t|]|^[ \uFEFF]| $/);
        const one = (v) => {
            const s = v === null || v === undefined ? "" : String(v);
            const needs = s.indexOf(sep) >= 0 || s.indexOf(q) >= 0 || csvQuoted.IsMatch(s);
            return needs ? q + s.split(q).join(q + q) + q : s;
        };
        return rows.map((r, i) => {
            if (!Array.isArray(r)) throw new TypeError(`Csv.Stringify: row ${i} is not an array`);
            return r.map(one).join(sep);
        }).join(o.LineEnd) + (rows.length ? o.LineEnd : "");
    },
};

/*
 * A CSV file is read and written by `File`, beside `LoadJson` and `LoadXml`:
 * `Csv` turns text into rows and rows into text, and a path is `File`'s. These
 * were `Csv.Load` and `Csv.Save` until the 2026-12-01 audit -- the one format
 * whose file verbs lived on the format -- and `Runtime.Replacements` says so
 * to a program that still calls them.
 */

/**
 * the rows of a CSV file, as [`Csv.Parse`](docs/reference/globals/Csv.md)
 * reads them, with the same `options`. **The error names the file**
 * @options Separator, Quote
 * @returns {string[][]}
 */
File.LoadCsv = function (path, options = undefined) {
    __bta_refuse(options, "File", "LoadCsv");
    const text = File.Load(path);
    try {
        return Csv.Parse(text, options);
    } catch (e) {
        throw new SyntaxError(`${path}: ${e.message}`);
    }
};

/**
 * rows as a CSV file, atomically, as `Csv.Stringify` writes them with the same
 * `options`
 * @options Separator, Quote, LineEnd
 */
File.SaveCsv = function (path, rows, options = undefined) {
    __bta_refuse(options, "File", "SaveCsv");
    File.Save(path, Csv.Stringify(rows, options));
};

/* ------------------------------------------------------------------------
 * Locale.Size and Locale.Duration -- a count of bytes and a length of time,
 * written the way a person reads them.
 *
 * **Every example that showed either wrote its own**: five byte formatters
 * (`size` in downloads, backup and recorder, `bytes` in files and usage) and
 * four clocks (convert, camera, recorder, stopwatch), copied from one another
 * -- and one had already drifted, `toFixed(1)` writing "1.5 MB" in a Spanish
 * window where the others wrote "1,5 MB". In JavaScript over `Locale.Number`,
 * which is where the desktop's decimal comma already is.
 */

/* An options bag of known keys, or a refusal naming the verb. */
function localeOptions(options, verb, known) {
    if (options === undefined || options === null) return {};
    if (typeof options !== "object" || Array.isArray(options))
        throw new TypeError(`Locale.${verb}: the options are an object, such as { ${known[0]}: true }`);
    for (const key of ownKeys(options)) {
        if (!known.includes(key))
            throw new RangeError(`Locale.${verb}: '${key}' is not one of its options (${known.join(", ")})`);
    }
    return options;
}

function localeAmount(value, verb, what) {
    if (typeof value !== "number" || !Number.isFinite(value))
        throw new TypeError(`Locale.${verb}: ${what} is a number, not ${
            value === undefined ? "missing"
            : typeof value === "number" ? String(value)      /* NaN, not JSON's "null" */
            : JSON.stringify(value)}`);
    return value;
}

const SIZE_UNITS   = ["kB", "MB", "GB", "TB", "PB", "EB"];
const BINARY_UNITS = ["KiB", "MiB", "GiB", "TiB", "PiB", "EiB"];

/**
 * a count of bytes as a person reads it: `"0 B"`, `"512 B"`, `"1,5 MB"`, with
 * this desktop's decimal comma and one decimal. Units of 1000 (`kB`, `MB` --
 * what file managers show); `{ Binary: true }` is units of 1024 (`KiB`,
 * `MiB`); `{ Decimals: n }` another precision
 * @options Binary, Decimals
 * @returns {string}
 */
Locale.Size = function (bytes, options = undefined) {
    localeAmount(bytes, "Size", "the size");
    if (bytes < 0) throw new RangeError(`Locale.Size: a size is not negative, got ${bytes}`);
    const o        = localeOptions(options, "Size", ["Binary", "Decimals"]);
    const base     = o.Binary ? 1024 : 1000;
    const units    = o.Binary ? BINARY_UNITS : SIZE_UNITS;
    const decimals = o.Decimals === undefined ? 1 : o.Decimals;
    if (!Number.isInteger(decimals) || decimals < 0 || decimals > 6)
        throw new RangeError(`Locale.Size: Decimals is a whole number from 0 to 6, got ${JSON.stringify(decimals)}`);

    /* Bare digits, never grouped: under 1024 there are four at most, and an
     * Argentine "1.023 B" beside "1,0 KiB" reads as a fraction of a byte. */
    if (Math.round(bytes) < base) return `${Math.round(bytes)} B`;

    let value = bytes / base, at = 0;
    while (value >= base && at < units.length - 1) { value /= base; at++; }
    /* 999 950 bytes is 999.95 kB, which rounds to "1000,0 kB": the unit is
     * chosen after the rounding, so it reads "1,0 MB". */
    const step = 10 ** decimals;
    if (Math.round(value * step) / step >= base && at < units.length - 1) { value /= base; at++; }
    return `${Locale.Number(value, decimals)} ${units[at]}`;
};

/**
 * a length of time as a clock shows it: `"0:07"`, `"4:05"`, `"1:02:03"` --
 * minutes and seconds, and hours only when there are some. Rounded to the
 * second; `{ Hundredths: true }` keeps two decimals with this desktop's
 * decimal mark (`"4:05,27"`), cut rather than rounded, as a stopwatch reads.
 * A negative length keeps its sign
 * @options Hundredths
 * @returns {string}
 */
Locale.Duration = function (seconds, options = undefined) {
    localeAmount(seconds, "Duration", "the length in seconds");
    const o    = localeOptions(options, "Duration", ["Hundredths"]);
    const two  = (n) => String(n).padStart(2, "0");

    /* Hundredths are counted whole, so 0.999 s is 0:00,99 and never 0:00,100;
     * the 1e-9 keeps 0.29 s from being 28.999... of them. */
    const hundredths = o.Hundredths ? Math.floor(Math.abs(seconds) * 100 + 1e-9)
                                    : Math.round(Math.abs(seconds)) * 100;
    /* A length that rounds to nothing has no sign: "-0:00" is not a time. */
    const sign = seconds < 0 && hundredths > 0 ? "-" : "";
    const whole = Math.floor(hundredths / 100);
    const h = Math.floor(whole / 3600);
    const m = Math.floor((whole % 3600) / 60);
    const s = whole % 60;

    const clock = h ? `${h}:${two(m)}:${two(s)}` : `${m}:${two(s)}`;
    return sign + clock + (o.Hundredths ? `${Locale.DecimalPoint}${two(hundredths % 100)}` : "");
};

/* ------------------------------------------------------------------------
 * Settings -- what an application remembers between runs.
 *
 * Application.ConfigDirectory is a directory; this is the file everybody was going to
 * write in it anyway.  Values are whatever JSON carries, read once and written
 * on every change: a setting lost because the application crashed before some
 * flush would be a poor trade for the writes it saves.
 *
 * **What is kept in memory is what the file says**: `Set` keeps the value as JSON
 * carries it, so a date is text now and not only after a restart, and refuses
 * what JSON cannot hold.  The whole map is written each time, so one `NaN` in it
 * used to make every later write fail, and `Set`'s `false` was all that said so.
 *
 * A file that cannot be read counts as empty: settings are the last thing that
 * should stop an application from starting.  It is not written over, though --
 * a comma too many cost every preference at the next `Set`.  It is set aside
 * first, as `settings.json.bad`.
 * ---------------------------------------------------------------------- */

const SETTINGS_FILE = Path.Join(Application.ConfigDirectory, "settings.json");

let settingsCache   = null;
let settingsDamaged = false;      /* there is a file, and it is not ours to replace yet */

function settingsAll() {
    if (settingsCache) return settingsCache;

    settingsCache = {};
    if (!File.Exists(SETTINGS_FILE)) return settingsCache;      /* the first run */

    let why = "it is not an object of keys and values";
    try {
        const saved = File.LoadJson(SETTINGS_FILE);
        if (saved && typeof saved === "object" && !Array.isArray(saved))
            return settingsCache = saved;
    } catch (e) {
        why = e.message;
    }
    settingsDamaged = true;
    Logger.Warning(`Settings: ${SETTINGS_FILE} cannot be read, and the program starts without it `
                   + `(${why}). It is kept as ${SETTINGS_FILE}.bad when the next one is written`);
    return settingsCache;
}

function settingsFlush() {
    try {
        const all = settingsAll();

        if (settingsDamaged) {
            const aside = `${SETTINGS_FILE}.bad`;

            if (File.Exists(aside)) File.Delete(aside);
            File.Rename(SETTINGS_FILE, aside);
            settingsDamaged = false;
        }
        File.SaveJson(SETTINGS_FILE, all);
        return true;
    } catch (e) {
        /* A read-only home is not a reason to fall over. */
        return false;
    }
}

/* The value as the file will carry it, or a refusal naming the key. */
function settingsValue(key, value) {
    const refuse = (where, what) => {
        throw new TypeError(`Settings.Set: '${where}' is ${what}, which the file cannot hold`);
    };
    let text;

    if (typeof value === "bigint") refuse(key, "a BigInt");
    try {
        text = jsonText(value, String(key), refuse);
    } catch (e) {
        if (e.message !== "circular reference") throw e;
        refuse(key, "an object that contains itself");
    }
    if (text === undefined)
        refuse(key, typeof value === "function" ? "a function" : "undefined");
    return JSON.parse(text);
}

/* ------------------------------------------------------------------------
 * Uri: percent-encoding, for one part of an address.
 *
 * The engine's `encodeURIComponent` and its three siblings, under a name of
 * this runtime's: they are taken from the global object when the hatches close
 * (`bta_close_hatches`), and their rows name these. `encodeURI` has no
 * counterpart on purpose -- it encodes a whole address and leaves `&`, `=`
 * and `?` as they are, which is exactly what a value put into a query must not
 * keep; an address is built out of parts, each encoded. `Http` encodes its
 * own `{ Query }`, so this is for the address nothing builds for you: a
 * `mailto:` with a subject, a link handed to `Desktop.OpenUri`.
 * ---------------------------------------------------------------------- */
const uriEncode = encodeURIComponent;
const uriDecode = decodeURIComponent;

function uriText(text, verb) {
    if (typeof text === "number") return String(text);
    if (typeof text !== "string")
        throw new TypeError(`Uri.${verb}(text) takes text, got ${typeof text}`);
    return text;
}

GLOBAL.Uri = {

    /**
     * the text percent-encoded as one part of an address: every character
     * but letters, digits and `-_.!~*'()` becomes `%XX` of its UTF-8, so
     * `&`, `=`, `/`, `?` and a space travel as data. A number is taken as its
     * digits
     * @returns {string}
     */
    Encode(text) {
        const t = uriText(text, "Encode");
        try { return uriEncode(t); }
        catch (e) { throw new TypeError("Uri.Encode: the text holds half of a surrogate pair"); }
    },

    /**
     * the text a percent-encoded part stands for: every `%XX` back to its
     * character, UTF-8 read as such. A `%` that is not followed by two hex
     * digits, or bytes that are not UTF-8, are refused rather than passed
     * through. `+` stays `+`: a form's space-as-plus is not this encoding
     * @returns {string}
     */
    Decode(text) {
        const t = uriText(text, "Decode");
        try { return uriDecode(t); }
        catch (e) {
            throw new TypeError(`Uri.Decode: ${JSON.stringify(t.length > 60 ? t.slice(0, 60) + "…" : t)} ` +
                                "is not percent-encoded UTF-8");
        }
    },
};

GLOBAL.Settings = {
    /**
     * the value under `key`, or `fallback` when there is none — which is what
     * tells a missing setting from one that is `false`
     * @returns {any}
     */
    Get(key, fallback) {
        const all = settingsAll();
        return hasOwn.call(all, key) ? all[key] : fallback;
    },

    /**
     * stores `value` under `key` and writes the file at once; `false` when it
     * could not be written. **It is kept as JSON carries it**, so a `Date` or a
     * `Decimal` reads back as text from then on. What JSON cannot hold is refused
     * and nothing changes: `undefined` (`Delete` forgets a key), a function,
     * `NaN`, an infinity, an object that contains itself
     * @returns {boolean}
     */
    Set(key, value) {
        const kept = settingsValue(key, value);
        settingsAll()[key] = kept;
        return settingsFlush();
    },

    /* Own keys only, the same rule and for the same reason as Dictionary.Has:
     * `"toString" in {}` is true, and a settings file nobody wrote a toString
     * into must not answer about Object.prototype. */
    /**
     * whether there is a value under `key`
     * @returns {boolean}
     */
    Has(key)    { return hasOwn.call(settingsAll(), key); },
    /**
     * every key there is a value under
     * @returns {string[]}
     */
    Keys()      { return ownKeys(settingsAll()); },
    /** forgets the value under `key`, and writes the file */
    Delete(key) { delete settingsAll()[key]; return settingsFlush(); },
    /** forgets every value, and writes the file */
    Clear()     { settingsAll(); settingsCache = {}; return settingsFlush(); },

    /** where the settings are kept: `Application.ConfigDirectory/settings.json` */
    get Path()  { return SETTINGS_FILE; },
};

/* ------------------------------------------------------------------------
 * FormPart -- something a form owns that is not a control.
 *
 * A Timer, a connection or a client has no rectangle: it is declared on the
 * form, reached by name from the code like a control, and kept in the form's
 * `components` list in the `.form`.  `FormPart` is the base they share; it is
 * deliberately not a `Widget` -- there is no GTK control behind it, no
 * `Children`, no `Bounds`.
 *
 *   "components": [
 *       { "type": "Timer", "name": "Clock",
 *         "properties": { "Delay": 250, "Enabled": true } }
 *   ]
 *
 *   Clock_Tick() { ... }
 *
 * The event dispatch is the controls' rule said without GTK: the part's own
 * `On` handlers first, then the form's `<Name>_<Event>` method.
 * ---------------------------------------------------------------------- */

/* The form a part was attached to, and the handlers it carries.  Notes off
 * the part for the same reason the widget notes are: a part's own properties
 * are its properties, and `--strict` must not see a table it may not change. */
const partForms     = new WeakMap();
const partHandlers  = new WeakMap();
const partDesigning = new WeakMap();

/* What `FormPart.New` can make.  A built-in part registers itself here; a
 * project's own part would be added by the loader that knows its class. */
const formPartTypes = {};

/*
 * **One `Application` in every host.** The graphical host installs the members
 * that ask the desktop -- its icons, its theme, its title bar, holding off a
 * suspend, a second instance -- in C. A host with no display (a `main`
 * project, a `Task`'s thread) had none of them: `Application.Inhibit` was
 * `undefined`, a `TypeError` where the documentation promised `{ Active: false }`.
 * They are filled in here with the answers the documentation gives for no
 * display, and only where the host did not install them, so the graphical
 * host's are never replaced. Arguments are still checked: a mistake should be
 * found the same in both hosts.
 */
if (typeof Application !== "undefined" && typeof Application.HasIcon === "undefined") {
    const noDisplay = {
        Inhibit(reason, what) {
            if (typeof reason !== "string")
                throw new TypeError("Application.Inhibit(reason, [what]): reason is the text the desktop shows");
            return { Active: false, By: "", Release() {} };
        },
        HasIcon(name) {
            if (typeof name !== "string")
                throw new TypeError("HasIcon(name) expects a name");
            return false;
        },
        Icons(contains) {
            if (contains !== undefined && typeof contains !== "string")
                throw new TypeError("Application.Icons([contains]) expects text to look for");
            return [];
        },
    };
    for (const name of ownKeys(noDisplay))
        defineProperty(Application, name, { value: noDisplay[name], writable: false,
                                            enumerable: true, configurable: false });

    let theme = "", folders = [];
    defineProperty(Application, "Theme", {
        enumerable: true,
        get() { return theme; },
        set(v) {
            if (v !== "" && v !== "dark" && v !== "light")
                throw new RangeError(`Application.Theme: "dark", "light" or "" -- not ${String(v)}`);
            theme = v;
        },
    });
    defineProperty(Application, "DecorationLayout", { enumerable: true, get() { return ""; } });
    defineProperty(Application, "IconFolders", {
        enumerable: true,
        get() { return folders.slice(); },
        set(v) {
            if (!Array.isArray(v) || v.some((f) => typeof f !== "string"))
                throw new TypeError("Application.IconFolders: expected a list of folders");
            folders = v.slice();
        },
    });
}

/*
 * `OnSecondInstance` is the same accessor in both hosts. The graphical host
 * installs it as a plain property holding `null` -- which took a 5 as readily
 * as a function and only found out when a second instance came -- and its C
 * reads it with an ordinary property get, which an accessor answers.
 */
if (typeof Application !== "undefined") {
    const was = ownDescriptor(Application, "OnSecondInstance");
    if (!was || hasOwn.call(was, "value")) {
        let second = was && typeof was.value === "function" ? was.value : null;
        defineProperty(Application, "OnSecondInstance", {
            enumerable: true,
            configurable: true,
            get() { return second; },
            set(fn) {
                if (fn !== null && fn !== undefined && typeof fn !== "function")
                    throw new TypeError("Application.OnSecondInstance: expected a function, or null");
                second = fn || null;
            },
        });
    }
}

GLOBAL.FormPart = class FormPart {

    constructor() {
        this._name = "";
    }

    /*
     * An accessor, as `Delay` is on `Timer`: a field set in the constructor is
     * no part of the class's surface, so `Name` -- the first property every
     * part has -- was missing from `Widget.Members` of every part type.
     */
    /** the name the form reaches it by; the prefix of its handlers */
    get Name() { return this._name; }
    set Name(v) {
        if (typeof v !== "string")
            throw new TypeError(`${this.constructor.name}.Name: expected a name, not ${typeof v}`);
        this._name = v;
    }

    /** the form this part belongs to, or `null` when it is a bare object */
    get Form() { return partForms.get(this) || null; }

    /**
     * every settable property, `Name` first and then what the class declares
     * in `static Properties` -- the list a property grid edits and a `.form`
     * writes
     */
    PropertyNames() {
        return ["Name", ...(this.constructor.Properties || [])];
    }

    /** every event the class declares in `static Events` */
    EventNames() { return (this.constructor.Events || []).slice(); }

    /**
     * the properties that hold prose a person reads -- none by default, and
     * the reason a part's values are not looked up in a catalogue
     */
    TextProperties() { return (this.constructor.TextProperties || []).slice(); }

    /**
     * the exact values a property accepts, or `null` for one written freely;
     * a part with a closed list says it here
     */
    PropertyOptions(name) { return null; }

    /**
     * assign `handler` to `event`; assigning again replaces it and `null`
     * removes it, the way a control's `On` does
     */
    On(event, handler) {
        if (!this.EventNames().includes(event))
            throw new TypeError(`${this.constructor.name}.On: no event '${event}'`);
        let bag = partHandlers.get(this);
        if (handler === null || handler === undefined) {
            if (bag) delete bag[event];
            return this;
        }
        if (typeof handler !== "function")
            throw new TypeError(`${this.constructor.name}.On: '${event}' needs a function`);

        if (!bag) partHandlers.set(this, bag = {});
        bag[event] = handler;
        return this;
    }

    /**
     * raise `event`: this part's own handler first, then the form's
     * `<Name>_<Event>` method, with the arguments the event carries
     */
    Emit(event, ...args) {
        if (!this.EventNames().includes(event))
            throw new TypeError(`${this.constructor.name}.Emit: no event '${event}'`);

        /* A drawing of a form is not the form: a designer's Timer does not run
         * and its handlers belong to the application, not to the IDE. */
        if (partDesigning.get(this)) return;

        const bag = partHandlers.get(this);
        if (bag && bag[event]) bag[event].apply(this, args);

        const form = partForms.get(this);
        if (!form || !this.Name) return;

        const handler = form[`${this.Name}_${event}`];
        if (typeof handler === "function") handler.apply(form, args);
    }

    /* The loader's half.  Underscored because it is not the application's:
     * `Form.AddPart` and `Form.RemovePart` are. */
    __attach(form) { partForms.set(this, form); return this; }
    __detach() {
        partForms.delete(this);
        if (typeof this.Stop === "function") this.Stop();
        return this;
    }
    __setDesigning(on) { partDesigning.set(this, !!on); return this; }

    /*
     * One part as a `.form` node.  The same bargain as a control: what differs
     * from a freshly made one is what is written, so a file says only what was
     * chosen.  Here and not in forms.js: a part is not a widget, and a `main`
     * in the console host -- which has no forms.js -- makes a `Connection` part
     * and writes it as well as the graphical host does.
     */
    /** this part as a `.form` node */
    Serialize() {
        const defaults   = defaultsFor(this.constructor);
        const properties = {};

        for (const key of this.PropertyNames()) {
            if (key === "Name") continue;

            const value = this[key];
            if (!savableValue(value)) continue;
            if (sameValue(value, defaults[key])) continue;

            properties[key] = value;
        }

        return { type: FormPart.TypeName(this), name: this.Name, properties };
    }

    /*
     * The other direction: every property in a node's dictionary, assigned
     * through the real setter.  `Name` is the node's and not a property -- the
     * loader has already set it, and a second spelling would be a name the form
     * does not bind.
     */
    /** applies a property dictionary to the part, refusing a name it has not got */
    Apply(properties) {
        if (properties === undefined || properties === null) return this;
        if (typeof properties !== "object" || Array.isArray(properties))
            throw new TypeError(`${this.constructor.name}.Apply: expected an object`);

        const names = this.PropertyNames();
        for (const key in properties) {
            if (key === "Name")
                throw new TypeError(`${this.constructor.name}.Apply: Name is the node's`);
            if (!names.includes(key))
                throw new TypeError(`${this.constructor.name}.Apply: no property '${key}'`);
        }

        /* In the order the class declares, not the order the file wrote: a
         * Timer's `Delay` has to be in place before `Enabled` starts it. */
        for (const key of names) {
            if (key === "Name" || !hasOwn.call(properties, key)) continue;
            this[key] = properties[key];
        }
        return this;
    }

    /**
     * the names of the part classes this runtime can make, for a palette or a
     * `.form` loader
     */
    static Types() { return ownNames(formPartTypes).sort(); }

    /**
     * the name a part is written under in a `.form` -- the registry's name,
     * which is not always the class's own (`Connection` is a part, the C
     * `Connection` it wraps is a type)
     */
    static TypeName(part) {
        for (const name in formPartTypes)
            if (part && formPartTypes[name] === part.constructor) return name;
        return part && part.constructor ? part.constructor.name : "";
    }

    /**
     * the settable properties of a part class, `Name` first -- the list a
     * palette, a property grid or a `.form` dialog asks for with only a type
     */
    static Properties(type) {
        if (!hasOwn.call(formPartTypes, type))
            throw new TypeError(`FormPart.Properties: no part '${type}'`);
        return ["Name", ...(formPartTypes[type].Properties || [])];
    }

    /** the events a part class declares */
    static Events(type) {
        if (!hasOwn.call(formPartTypes, type))
            throw new TypeError(`FormPart.Events: no part '${type}'`);
        return (formPartTypes[type].Events || []).slice();
    }

    /**
     * a new part of `type` -- `Timer`, `Connection`, `Model`, `HttpClient`,
     * `Socket`, `ServerSocket`, `SerialPort`, `UdpSocket`, `WebSocket` or
     * `SmtpClient`; a name that is not a part is refused by name
     */
    static New(type) {
        if (!hasOwn.call(formPartTypes, type))
            throw new TypeError(`FormPart.New: no part '${type}'`);
        return new formPartTypes[type]();
    }
};

/* ------------------------------------------------------------------------
 * Timer -- scheduling with a name and a switch.
 *
 * The same thing every application was writing around the timer ids: what it
 * does, how often, and whether it is running right now.
 *
 *   const clock = new Timer(1000, () => this.Lbl.Text = new Date().toString());
 *   clock.Start();
 *   ...
 *   clock.Enabled = false;
 *
 * A timer declared in a `.form` is a `FormPart`: `Clock_Tick` is its event,
 * and `Enabled: true` starts it when the form loads.  A timer made in code
 * without a form is the same class and runs exactly as it always did.
 * ---------------------------------------------------------------------- */

GLOBAL.Timer = class Timer extends FormPart {

    /** the event a timer raises: `Tick` */
    static get Events()     { return ["Tick"]; }
    /** what a `.form` may set: how often it fires, and whether it is running */
    static get Properties() { return ["Delay", "Enabled"]; }

    constructor(delay = 1000, tick = null) {
        super();
        this._id   = null;
        this._enabled = false;
        this.Delay = delay;
        this.Tick  = tick;
    }

    /*
     * Accessors and not fields, so they are part of the class's surface:
     * `Widget.Members("Timer")` reads the prototype, and two fields set in the
     * constructor were invisible to it, to `api.json` and to completion while
     * the `.form` wrote `Delay` and the documentation described both.
     */
    /**
     * milliseconds between two ticks -- or before the one tick of `Once` and
     * `After`. A number of 0 or more, `Infinity` included (armed, and never
     * due); anything else is refused. A running timer takes a new `Delay` at
     * its next `Start`
     */
    get Delay() { return this._delay; }
    set Delay(ms) {
        const n = Number(ms);
        if (typeof ms === "boolean" || ms === null || ms === "" || Number.isNaN(n) || n < 0)
            throw new RangeError(`Timer.Delay: expected milliseconds, 0 or more -- not ${String(ms)}`);
        this._delay = n;
    }

    /**
     * the function called on each tick, before the `Tick` event is raised;
     * `null` for none. A timer in a `.form` usually has none and is handled
     * by `<Name>_Tick` instead
     */
    get Tick() { return this._tick; }
    set Tick(fn) {
        if (fn !== null && fn !== undefined && typeof fn !== "function")
            throw new TypeError(`Timer.Tick: expected a function or null, not ${typeof fn}`);
        this._tick = fn || null;
    }

    /** whether it is running; assigning starts or stops it */
    get Enabled() {
        /* In a drawing the timer is not started -- the property grid still
         * shows the value the file declared. */
        return partDesigning.get(this) ? this._enabled === true : this._id !== null;
    }

    set Enabled(on) {
        this._enabled = !!on;
        if (partDesigning.get(this)) return;
        if (on) this.Start();
        else    this.Stop();
    }

    /**
     * starts it, after `delay` when one is given, else after its own `Delay`;
     * answers the timer
     * @returns {Timer}
     */
    Start(delay) {
        if (delay !== undefined) this.Delay = delay;
        this.Stop();
        this._enabled = true;
        this._id = setTimer(() => this.fire(), Math.max(0, this.Delay));
        return this;
    }

    /**
     * stops it; answers the timer
     * @returns {Timer}
     */
    Stop() {
        if (this._id !== null) clearTimer(this._id);
        this._id = null;
        this._enabled = false;
        return this;
    }

    /* Fires once and does not repeat: the other half of what timers are for. */
    /**
     * fire one more time and stop
     * @returns {Timer}
     */
    Once(delay) {
        if (delay !== undefined) this.Delay = delay;
        this.Stop();
        this._enabled = true;
        this._id = setOnceTimer(() => {
            this._id = null;
            this._enabled = false;
            this.fire();
        }, Math.max(0, this.Delay));
        return this;
    }

    fire() {
        if (typeof this.Tick === "function") this.Tick();
        this.Emit("Tick");
    }

    /*
     * The two things anyone actually wants, said in one line.
     *
     *   Timer.After(250, () => this.Lbl.Text = "listo");
     *   const clock = Timer.Every(1000, () => this.tick());
     *
     * Both hand back the Timer, so what was started can still be stopped --
     * which a bare id never let you do without keeping it somewhere.
     */
    /**
     * runs `tick` once after `delay` milliseconds, and answers the `Timer`, so
     * what was started can be stopped. `Timer.After(0, fn)` is how GTK is given
     * a frame
     * @returns {Timer}
     */
    static After(delay, tick) { return new Timer(delay, Timer.ticking(tick, "After")).Once(); }
    /**
     * runs `tick` every `delay` milliseconds until it is stopped, and answers
     * the `Timer`
     * @returns {Timer}
     */
    static Every(delay, tick) { return new Timer(delay, Timer.ticking(tick, "Every")).Start(); }

    /* A timer started with nothing to call is a mistake nothing reports:
     * `fire` skips a tick that is not a function, so `Timer.After(fn, 300)` --
     * the arguments the wrong way round -- ran nothing, forever. */
    static ticking(tick, verb) {
        if (typeof tick !== "function")
            throw new TypeError(`Timer.${verb}(delay, tick) needs a function as its second argument`);
        return tick;
    }
};

/* The first part the loader can make.  A second one registers itself here. */
formPartTypes.Timer = GLOBAL.Timer;

/* ------------------------------------------------------------------------
 * Toast -- a message over the window that asks nothing.
 *
 *   Toast.New("Saved").Show();
 *   Toast.New("Card deleted")
 *        .Action(Locale.Text("Undo"), () => this.undo())
 *        .Show();
 *
 * The newest replaces the previous one in the same form and resets its timer;
 * a message is not a queue. It takes no focus, blocks nothing and leaves on
 * its own -- three seconds, six for an error, or never with `Duration(0)`
 * (closed by its ✕, by `Toast.Dismiss()` or by the action). The action runs
 * on its button and on nothing else: a click elsewhere does not dismiss it.
 *
 * **The form is implicit.** `Show()` uses `Application.CurrentForm()` -- the
 * form whose event is running, `Form_Open` included -- and falls back to the
 * active window for a timer or a library call. `Show(form)` names one for a
 * background window; a program with no window prints the message to stdout,
 * like `Message` does under a `main`.
 *
 * The host is the runtime's: every window has a toast layer over its surface,
 * so the message follows the edge when the window is resized, and the panel a
 * `Show()` answers is measured and styled like any other control.
 * ---------------------------------------------------------------------- */

/* One toast per form, the newest winning.  The form is the key, so a closed
 * one takes its panel and timer with it. */
const toastStates = new WeakMap();

/* The form a call is about: the one named, the one whose event is running, or
 * the one in the active window -- in that order. */
function toastForm(form) {
    return form || Application.CurrentForm() || Application.ActiveForm() || null;
}

/* Stop the timer, take the panel out and forget it.  Answers the panel when
 * there was one.  `__toastHide` is the C half and checks a closed form itself,
 * so a timer that fires after the window went is harmless. */
function toastStop(form) {
    const state = form ? toastStates.get(form) : null;
    if (!state) return null;

    if (state.timer) state.timer.Stop();
    toastStates.delete(form);
    __toastHide(form);
    return state.panel;
}

GLOBAL.Toast = class Toast {

    constructor(text) {
        this.text         = text;
        this.seconds      = null;
        this.error        = false;
        this.position     = "Bottom";
        this.actionLabel  = "";
        this.action       = null;
    }

    /**
     * the toast this builder describes: `text` is a msgid, and the arguments
     * after it fill its `{0}` holes. It is translated here, so a call site
     * needs no `Locale.Text` around it
     */
    static New(text, ...args) {
        if (typeof text !== "string")
            throw new TypeError("Toast.New(text) needs the message as its first argument");
        return new Toast(Locale.Text(text, ...args));
    }

    /**
     * the one button the toast carries: `label` is prose (wrap it in
     * `Locale.Text`) and `handler` runs when it is pressed, after the toast is
     * gone. Answers the toast
     */
    Action(label, handler) {
        if (typeof handler !== "function")
            throw new TypeError("Toast.Action(label, handler) needs a function");
        this.actionLabel = String(label);
        this.action      = handler;
        return this;
    }

    /**
     * how long it stays, in seconds; `0` keeps it until its ✕, its action or
     * `Toast.Dismiss()`. The default is 3, or 6 after `AsError()`. Answers the
     * toast
     */
    Duration(seconds) {
        const n = Number(seconds);
        if (!Number.isFinite(n) || n < 0)
            throw new RangeError("Toast.Duration(seconds) takes zero or more seconds");
        this.seconds = n;
        return this;
    }

    /**
     * the toast as an error: an error icon before the words, and six seconds
     * instead of three; answers the toast. `As` because the builder's other
     * verbs are settings, and `Error` read as a constructor of one
     */
    AsError() {
        this.error = true;
        return this;
    }

    /**
     * where it sits: `"Top"` or `"Bottom"` (the default); answers the toast
     */
    Position(where) {
        const word = String(where).toLowerCase();
        if (word !== "top" && word !== "bottom")
            throw new RangeError("Toast.Position(where) is \"Top\" or \"Bottom\"");
        this.position = word === "top" ? "Top" : "Bottom";
        return this;
    }

    /**
     * show it in `form`, or in the form whose event is running, or in the
     * active window's. Answers the panel -- measured and styled like any
     * control -- or `null` when there is no window to put it in
     */
    Show(form) {
        const target = toastForm(form);
        if (!target) {
            Console.WriteLine(`toast: ${this.text}`);
            return null;
        }

        /* The newest wins: the previous timer goes before its panel does, or
         * it would hide this one when it fired. */
        toastStop(target);

        const panel = new Panel();
        panel.Arrangement = "Horizontal";
        panel.Style       = "osd";
        panel.Padding     = "8 8 8 14";
        panel.Spacing     = 12;
        panel.Radius      = 12;
        panel.Shadow      = "0 2 10 0 rgba(0,0,0,0.35)";

        /* **An error is said with an icon, and the words keep the toast's own
         * colour.** The panel is the theme's `osd` -- Adwaita's dark, see-
         * through ground -- and the words used to wear `error`, a red made for
         * a light page: on that ground "The server did not answer" could not
         * be read (examples/notify), less still with the buttons under it
         * showing through. The theme answers for the contrast of its own
         * `osd` text; the icon says which kind of message it is. */
        if (this.error) {
            const icon = new Image();
            icon.Icon   = "dialog-error-symbolic";
            icon.VAlign = "Center";
            icon.AccessibleName = Locale.Text("Error");
            panel.Add(icon);
        }

        const label = new Label();
        label.Text   = this.text;
        label.VAlign = "Center";
        panel.Add(label);

        if (this.action) {
            const action = new Button();
            action.Text  = this.actionLabel;
            action.Style = "flat";
            action.On("Click", () => {
                toastStop(target);
                this.action();
            });
            panel.Add(action);
        }

        const close = new Button();
        close.Text   = "✕";
        close.Style  = "flat";
        close.Width  = 28;
        close.Height = 28;
        close.On("Click", () => toastStop(target));
        panel.Add(close);

        if (!__toastShow(target, panel, this.position)) {
            /* A closed form: there is nowhere to show it, and the panel never
             * reaches a parent. */
            Console.WriteLine(`toast: ${this.text}`);
            return null;
        }

        const seconds = this.seconds === null ? (this.error ? 6 : 3) : this.seconds;
        const timer = seconds > 0
            ? Timer.After(seconds * 1000, () => toastStop(target))
            : null;

        toastStates.set(target, { panel, timer });
        return panel;
    }

    /**
     * the panel showing in `form` (or in the current/active form), or `null`
     * when there is none
     */
    static Current(form) {
        const target = toastForm(form);
        const state  = target ? toastStates.get(target) : null;
        return state ? state.panel : null;
    }

    /**
     * take the toast out of `form` (or the current/active one) now; answers
     * the panel it took out, or `null`
     */
    static Dismiss(form) {
        const target = toastForm(form);
        return target ? toastStop(target) : null;
    }
};

/* ------------------------------------------------------------------------
 * Connection -- the database a form owns.
 *
 *   "components": [
 *       { "type": "Connection", "name": "Db",
 *         "properties": { "Path": "data/clients.db" } },
 *       { "type": "Connection", "name": "Erp",
 *         "properties": { "Driver": "Odbc", "User": "billing",
 *                         "ConnectionString": "DSN=Ventas" } }
 *   ]
 *
 *   this.Db.Query("select * from clients");
 *
 * `Driver` is `"Sqlite"` unless told, so every `.form` written before there
 * was a second one still loads: `Path` is the sqlite file, relative to the
 * project, or absolute for a database outside it -- the spelling the IDE
 * writes when the chooser leaves the tree. `"Odbc"` takes
 * `ConnectionString` and `User`; **the password is not
 * a property** -- the serialiser never writes it and the grid does not offer
 * it -- and is set in `Form_Open`, from `Keyring` or the environment, the way
 * `SmtpClient`'s is. A part that gives the other driver's properties is
 * refused when it opens rather than choosing one.
 *
 * The database is opened on first use, not while a form is loading or being
 * drawn, and `Close()` (or the form's close, through `Stop`) releases it.
 * ---------------------------------------------------------------------- */

const CONNECTION_DRIVERS = ["Sqlite", "Odbc"];

class ConnectionPart extends FormPart {

    static get Events()     { return []; }
    /** what a `.form` may set, `Driver` first so the rest apply to it */
    static get Properties() { return ["Driver", "Path", "ConnectionString", "User"]; }

    constructor() {
        super();
        this._driver   = "Sqlite";
        this._path     = "";
        this._cs       = "";
        this._user     = "";
        this._password = "";
        this._db       = null;
    }

    /** the closed lists: `Driver` is `"Sqlite"` or `"Odbc"` */
    PropertyOptions(name) {
        return name === "Driver" ? CONNECTION_DRIVERS.slice() : null;
    }

    /** `"Sqlite"`, a file of the project, or `"Odbc"`, a server through a driver */
    get Driver() { return this._driver; }
    set Driver(value) {
        if (!CONNECTION_DRIVERS.includes(value))
            throw new TypeError(`Connection.Driver: ${CONNECTION_DRIVERS.join(" or ")}`);
        this._driver = value;
        this.Close();
    }

    /** the sqlite file, relative to the project or absolute; `""` when it is not set */
    get Path() { return this._path; }
    set Path(value) {
        if (typeof value !== "string")
            throw new TypeError("Connection.Path: expected a file name");
        this._path = value;
        this.Close();
    }

    /** the ODBC connection string, `"DSN=…"` or `"Driver={…};…"`, with no password */
    get ConnectionString() { return this._cs; }
    set ConnectionString(value) {
        if (typeof value !== "string")
            throw new TypeError("Connection.ConnectionString: expected text");
        this._cs = value;
        this.Close();
    }

    /** the ODBC user; `""` leaves it to the connection string or the DSN */
    get User() { return this._user; }
    set User(value) {
        if (typeof value !== "string")
            throw new TypeError("Connection.User: expected text");
        this._user = value;
        this.Close();
    }

    /* Not a `Properties` entry: a secret does not belong in a `.form` under
     * version control. Kept across `Close`, so changing a property does not
     * forget it. */
    /** the ODBC password, set in code; never written to the `.form` */
    get Password() { return this._password; }
    set Password(value) {
        if (typeof value !== "string")
            throw new TypeError("Connection.Password: expected text");
        this._password = value;
        this.Close();
    }

    /** the live `Connection`, opened on first use */
    get Db() {
        if (!this._db) {
            if (this._driver === "Odbc") {
                if (this._path)
                    throw new Error("Connection: Path is sqlite's, and Driver is " +
                                    "Odbc -- give one or the other");
                if (!this._cs)
                    throw new Error("Connection: ConnectionString is empty");
                const options = {};
                if (this._user)     options.User = this._user;
                if (this._password) options.Password = this._password;
                this._db = Database.Odbc(this._cs, options);
            } else {
                if (this._cs || this._user || this._password)
                    throw new Error("Connection: ConnectionString, User and " +
                                    "Password are ODBC's, and Driver is Sqlite -- " +
                                    "set Driver to Odbc, or give only Path");
                if (!this._path)
                    throw new Error("Connection: Path is empty");
                this._db = Database.Sqlite(Path.IsAbsolute(this._path)
                                               ? this._path
                                               : Path.Join(Application.Directory,
                                                           this._path));
            }
        }
        return this._db;
    }

    /** runs a query and answers its rows */
    Query(sql, params)          { return this.Db.Query(sql, params); }
    /** runs a statement and answers what the driver answers */
    Execute(sql, params)        { return this.Db.Execute(sql, params); }
    /** runs several statements */
    Script(sql)                 { return this.Db.Script(sql); }
    /** a record class over a table: `Table("clients", Client)` */
    Table(name, of)             { return this.Db.Table(name, of); }
    /** every table name */
    Tables()                    { return this.Db.Tables(); }
    /** the columns of one table */
    Columns(table)              { return this.Db.Columns(table); }
    /** one transaction around `fn` */
    Transaction(fn)             { return this.Db.Transaction(fn); }
    /** opens it now rather than on the first query */
    Open()                      { this.Db; return this; }
    /** closes it; the next use opens it again */
    Close() {
        if (this._db) {
            this._db.Close();
            this._db = null;
        }
        this._model = null;
        return this;
    }
    /** the form's close, and `RemovePart`, come through here */
    Stop() { return this.Close(); }
}

formPartTypes.Connection = ConnectionPart;

/* ------------------------------------------------------------------------
 * Model -- a record over one table of a connection.
 *
 *   "components": [
 *     { "type": "Connection", "name": "Db",
 *       "properties": { "Path": "uptime.db" } },
 *     { "type": "Model", "name": "Checks",
 *       "properties": { "Connection": "Db", "Record": "Check",
 *                       "TableName": "checks" } }
 *   ]
 *
 * One Connection can own as many Models as the form needs; they share its
 * `Connection` and do not open the file again.  The table is created from the
 * record's shape on first use, and is not migrated when the shape changes.
 * ---------------------------------------------------------------------- */

class ModelPart extends FormPart {

    static get Events()     { return []; }
    static get Properties() { return ["Connection", "Record", "TableName"]; }

    constructor() {
        super();
        this._connection = "";
        this._record     = "";
        this._tableName  = "";
        this._recordClass = null;
        this._table       = null;
        this._tableDb     = null;   /* the handle it was made over */
    }

    /** the name of the `Connection` part this model uses */
    get Connection() { return this._connection; }
    set Connection(value) {
        if (typeof value !== "string")
            throw new TypeError("Model.Connection: expected a part name");
        this._connection = value;
        this._table      = null;
    }

    /** the `.record` class this model maps, by name */
    get Record() { return this._record; }
    set Record(value) {
        if (typeof value !== "string")
            throw new TypeError("Model.Record: expected a class name");
        this._record      = value;
        this._recordClass = null;
        this._table       = null;
    }

    /** the table; the record's name when empty */
    get TableName() { return this._tableName; }
    set TableName(value) {
        if (typeof value !== "string")
            throw new TypeError("Model.TableName: expected a table name");
        this._tableName = value;
        this._table     = null;
    }

    /** the class `Record` names, resolved on first use */
    get RecordClass() {
        if (!this._record) return null;
        if (!this._recordClass) {
            let got;
            try { got = resolveName(this._record); }
            catch (e) { throw new TypeError(`Model: '${this._record}' is not a class`); }
            if (!isRecordClass(got))
                throw new TypeError(`Model: '${this._record}' is not a Record class`);
            this._recordClass = got;
        }
        return this._recordClass;
    }

    /** the Connection part this model names */
    get ConnectionPart() {
        const owner = this.Form;
        if (!owner) throw new Error("Model: not attached to a form");
        const conn = owner[this._connection];
        if (!(conn instanceof ConnectionPart))
            throw new Error(`Model: '${this._connection}' is not a Connection part`);
        return conn;
    }

    /** the shared `Connection` handle */
    get Db() { return this.ConnectionPart.Db; }

    /**
     * the `Table` for the record, creating its table from the shape on first
     * use; one connection serves every model. Asked again once the connection
     * was closed or changed, so read it here and do not keep it
     */
    get Table() {
        if (!this._record)
            throw new Error("Model: no Record is selected");
        /* The connection opens again after a `Close` or another `Path`, and a
         * table made over the handle before that one is over a closed file. */
        if (this._table && this._tableDb !== this.Db)
            this._table = null;
        if (!this._table) {
            this.Ensure();
            this._tableDb = this.Db;
            this._table = this.Db.Table(this._tableName || this._record,
                                        this.RecordClass);
        }
        return this._table;
    }

    /**
     * creates the table this model needs from the record's fields when it is
     * not there; a list or a nested record is refused because it is not a
     * column
     */
    Ensure() {
        if (!this._record) return this;

        const cls     = this.RecordClass;
        const shape   = Record.Shape(cls);
        const naming  = NAMINGS[cls.Naming || "same"];
        const dialect = this.Db.Dialect;
        const quote   = dialect.Quote;
        const table   = this._tableName || this._record;

        if (!new Regex(/^[A-Za-z_][A-Za-z0-9_]*$/).IsMatch(table))
            throw new TypeError(`Model: '${table}' is not a usable table name`);

        /*
         * **The types are the engine's**, from `Dialect.Types`: sqlite keeps
         * a date as TEXT, PostgreSQL has DATE. An engine whose types nobody
         * has run this on answers null, and a guessed CREATE TABLE is worse
         * than a sentence -- docs/plans/odbc-plan.md, stage 4.
         */
        const SQL_TYPE = dialect.Types;
        if (!SQL_TYPE)
            throw new Error(`Model: this connection does not say how to create ` +
                            `a table (${this.Db.Dbms || "its engine"}) -- create ` +
                            `${table} yourself, and the Model will use it`);

        /* There already, under any case: `IF NOT EXISTS` is not every
         * engine's (SQL Server has none), and the catalogue is. */
        const lower = `${table}`.toLowerCase();
        if (this.Db.Tables().some((t) => `${t}`.toLowerCase() === lower))
            return this;

        const columns = [];
        const keys    = [];

        for (const name in shape.fields) {
            const field  = shape.fields[name];
            const column = field.as || naming(name);

            if (field.kind === "list" || field.kind === "record")
                throw new TypeError(`Model: ${cls.name}.${name} is a ${field.kind}, not a column`);
            if (!SQL_TYPE[field.kind])
                throw new TypeError(`Model: ${cls.name}.${name} has no SQL type`);

            let def = `${quote}${column}${quote} ${SQL_TYPE[field.kind]}`;
            if (field.key) keys.push({ at: columns.length, column,
                                       type: SQL_TYPE[field.kind] });
            else if (field.required) def += " NOT NULL";
            columns.push(def);
        }

        /* A single integer key is generated: sqlite's `INTEGER PRIMARY KEY`
         * is a rowid alias (`AutoKey` ""), every other engine says it with
         * its own words before PRIMARY KEY. */
        if (keys.length === 1 && keys[0].type === SQL_TYPE.int)
            columns[keys[0].at] += dialect.AutoKey ? ` ${dialect.AutoKey} PRIMARY KEY`
                                                   : " PRIMARY KEY";
        else if (keys.length)
            columns.push(`PRIMARY KEY (${keys.map((k) =>
                `${quote}${k.column}${quote}`).join(", ")})`);

        this.Db.Execute(`CREATE TABLE ${quote}${table}${quote} ` +
                        `(${columns.join(", ")})`);
        return this;
    }

    /** inserts one record, and tells it its key */
    Insert(record)              { return this.Table.Insert(record); }
    /** every row, as records */
    All()                       { return this.Table.All(); }
    /** a statement and its bound values */
    Where(sql, ...params)       { return this.Table.Where(sql, ...params); }
    /** one record by key */
    Find(...key)                { return this.Table.Find(...key); }
    /** `Insert` or `Update`, by the record's key */
    Save(record)                { return this.Table.Save(record); }
    /** deletes by key */
    Delete(record)              { return this.Table.Delete(record); }
    /** a number, building no records */
    Count(sql, ...params)       { return this.Table.Count(sql, ...params); }
    /** updates one existing row */
    Update(record)              { return this.Table.Update(record); }

    /** the form's close drops the table handle, not the shared connection */
    Stop() { this._table = this._tableDb = null; return this; }
}

formPartTypes.Model = ModelPart;

/* ------------------------------------------------------------------------
 * HttpClient -- a client a form owns, with its own base URL and session.
 *
 *   "components": [
 *       { "type": "HttpClient", "name": "Api",
 *         "properties": { "BaseUrl": "https://example.com", "Timeout": 5000 } }
 *   ]
 *
 *   this.Api.Get("/status", {}, (res) => this.Lbl.Text = res.Body);
 *
 * The client is made on first use, and changing one of the properties below
 * drops it: the next request starts a session with the new settings.  For
 * anything not named here, `this.Api.Client` is the `HttpClient` itself.
 * ---------------------------------------------------------------------- */

class HttpClientPart extends FormPart {

    static get Events()     { return []; }
    static get Properties() {
        return ["BaseUrl", "Timeout", "Http1", "FollowRedirects"];
    }

    constructor() {
        super();
        this._baseUrl = "";
        this._timeout = 10000;
        this._http1   = false;
        this._follow  = true;
        this._client  = null;
    }

    /** what a relative path in a request is relative to */
    get BaseUrl() { return this._baseUrl; }
    set BaseUrl(value) {
        if (typeof value !== "string")
            throw new TypeError("HttpClient.BaseUrl: expected text");
        this._baseUrl = value;
        this._client  = null;
    }

    /** milliseconds a call may take; `0` is the callback spelling's forever */
    get Timeout() { return this._timeout; }
    set Timeout(value) {
        if (typeof value !== "number" || !Number.isFinite(value))
            throw new TypeError("HttpClient.Timeout: expected milliseconds");
        this._timeout = value;
        this._client  = null;
    }

    /** ask for HTTP/1.1; see `Http.Client`'s own `Http1` */
    get Http1() { return this._http1; }
    set Http1(value) { this._http1 = !!value; this._client = null; }

    /** follow a `3xx`; default true */
    get FollowRedirects() { return this._follow; }
    set FollowRedirects(value) { this._follow = !!value; this._client = null; }

    /** the `HttpClient` itself, made on first use */
    get Client() {
        if (!this._client) {
            this._client = Http.Client({
                BaseUrl:         this._baseUrl,
                Timeout:         this._timeout,
                Http1:           this._http1,
                FollowRedirects: this._follow,
            });
        }
        return this._client;
    }

    /** the ordinary read */
    Get(url, options = undefined, onDone, onError = undefined) {
        return this.Client.Get(url, options, onDone, onError);
    }
    /** the ordinary write */
    Post(url, body, options = undefined, onDone, onError = undefined) {
        return this.Client.Post(url, body, options, onDone, onError);
    }
    /** replace one */
    Put(url, body, options = undefined, onDone, onError = undefined) {
        return this.Client.Put(url, body, options, onDone, onError);
    }
    /** change part of one */
    Patch(url, body, options = undefined, onDone, onError = undefined) {
        return this.Client.Patch(url, body, options, onDone, onError);
    }
    /** no body */
    Delete(url, options = undefined, onDone, onError = undefined) {
        return this.Client.Delete(url, options, onDone, onError);
    }
    /** the headers and no body */
    Head(url, options = undefined, onDone, onError = undefined) {
        return this.Client.Head(url, options, onDone, onError);
    }
    /** any method, body and options */
    Request(method, url, body, options = undefined, onDone, onError = undefined) {
        return this.Client.Request(method, url, body, options, onDone, onError);
    }

    /** drops the session; the next request makes a new one */
    Stop() { this._client = null; return this; }
}

formPartTypes.HttpClient = HttpClientPart;

/* ------------------------------------------------------------------------
 * Socket -- a TCP or Unix connection a form owns.
 *
 *   "components": [
 *       { "type": "Socket", "name": "Scale",
 *         "properties": { "Host": "192.168.1.50", "Port": 9100, "Line": true } }
 *   ]
 *
 *   Scale_Connected() { this.Scale.Write("P\n"); }
 *   Scale_Line(line)  { this.Lbl.Text = line; }
 *
 * The part is a form's half of the C `Socket`: the form owns it, the
 * designer's tray lists it, and the allowed close calls `Stop`, which is
 * `Close`.  A part created in code without a form is the same class.
 * ---------------------------------------------------------------------- */

/**
 * a TCP or Unix connection declared on a form, reached by its name, with the
 * events of the C `Socket`
 */
class SocketPart extends FormPart {

    /** the events a socket raises, and the handlers a `.form` may write */
    static get Events() {
        return ["Connected", "Data", "Line", "Closed", "Error", "Writable"];
    }
    /** what a `.form` may set: where it connects, how it reads, and the trust */
    static get Properties() {
        return ["Host", "Port", "Path", "Timeout", "Line", "EndOfLine", "Tls"];
    }

    constructor() {
        super();
        this._host    = "";
        this._port    = 0;
        this._path    = "";
        this._timeout = 10000;
        this._line    = false;
        this._eol     = "\n";
        this._tls     = null;
        this._socket  = null;
    }

    /** the C socket, made on first use with the properties below */
    get Socket() {
        if (!this._socket) {
            const socket = new Socket({ Host: this._host, Port: this._port,
                                        Path: this._path, Timeout: this._timeout,
                                        Line: this._line, EndOfLine: this._eol,
                                        Tls: this._tls });

            socket.OnConnected = () => this.Emit("Connected");
            socket.OnData      = (bytes) => this.Emit("Data", bytes);
            socket.OnLine      = (line) => this.Emit("Line", line);
            socket.OnClosed    = () => this.Emit("Closed");
            socket.OnError     = (err) => this.Emit("Error", err);
            socket.OnWritable  = () => this.Emit("Writable");
            this._socket = socket;
        }
        return this._socket;
    }

    /* Changing where or how it connects drops the live one: the next
     * `Connect` starts from the new settings, which is what a property grid
     * edit means. */
    _drop() {
        if (this._socket) {
            const socket = this._socket;
            this._socket = null;
            socket.Close();
        }
        return this;
    }

    /** the name or address to connect to */
    get Host() { return this._host; }
    set Host(value) {
        if (typeof value !== "string")
            throw new TypeError("Socket.Host: expected text");
        this._host = value;
        this._drop();
    }

    /** the TCP port to connect to */
    get Port() { return this._port; }
    set Port(value) {
        if (typeof value !== "number" || !Number.isFinite(value) || Math.floor(value) !== value)
            throw new TypeError("Socket.Port: expected a whole number");
        if (value < 0 || value > 65535)
            throw new RangeError("Socket.Port: 0 to 65535");
        this._port = value;
        this._drop();
    }

    /** a Unix socket path, instead of Host/Port */
    get Path() { return this._path; }
    set Path(value) {
        if (typeof value !== "string")
            throw new TypeError("Socket.Path: expected text");
        this._path = value;
        this._drop();
    }

    /** how long `Connect` may take, in milliseconds; 0 is none */
    get Timeout() { return this._timeout; }
    set Timeout(value) {
        if (typeof value !== "number" || !Number.isFinite(value) || value < 0)
            throw new TypeError("Socket.Timeout: expected milliseconds");
        this._timeout = value;
        this._drop();
    }

    /** `true` reads complete lines through `Line` instead of raw `Data` */
    get Line() { return this._line; }
    set Line(value) {
        this._line = !!value;
        if (this._socket) this._socket.Line = this._line;
    }

    /** the line separator `Line` splits on */
    get EndOfLine() { return this._eol; }
    set EndOfLine(value) {
        if (typeof value !== "string" || !value)
            throw new TypeError("Socket.EndOfLine: expected non-empty text");
        this._eol = value;
        if (this._socket) this._socket.EndOfLine = this._eol;
    }

    /** `true` for the system's store, `{ Ca, Cert }` for a named one, `null` for plain */
    get Tls() { return this._tls; }
    set Tls(value) { this._tls = value; this._drop(); }

    /** whether the connection is up */
    get Connected() { return this._socket ? this._socket.Connected : false; }
    /** the local address once connected */
    get LocalHost() { return this._socket ? this._socket.LocalHost : ""; }
    /** the local port once connected */
    get LocalPort() { return this._socket ? this._socket.LocalPort : 0; }
    /** the peer's address once connected */
    get RemoteHost() { return this._socket ? this._socket.RemoteHost : ""; }
    /** the peer's port once connected */
    get RemotePort() { return this._socket ? this._socket.RemotePort : 0; }

    /** start connecting; answers the part */
    Connect() { this.Socket.Connect(); return this; }
    /** queue text or `Bytes`; answers the part */
    Write(data) { this.Socket.Write(data); return this; }
    /** close now; answers the part */
    Close() {
        const socket = this._socket;
        this._socket = null;
        if (socket) socket.Close();
        return this;
    }
    /** the form's close, and `RemovePart`, come through here */
    Stop() { return this.Close(); }
}

formPartTypes.Socket = SocketPart;

/* ------------------------------------------------------------------------
 * ServerSocket -- a listener a form owns.
 * ---------------------------------------------------------------------- */

/**
 * a TCP or Unix listener declared on a form: `OnConnection` hands a
 * connected `Socket`, and the form's close stops it and closes what it holds
 */
class ServerSocketPart extends FormPart {

    /** the events a listener raises */
    static get Events() { return ["Connection", "Error"]; }
    /** what a `.form` may set: where it listens, and its certificate */
    static get Properties() { return ["Host", "Port", "Path", "Tls", "Timeout"]; }

    constructor() {
        super();
        this._host   = "local";
        this._port   = 0;
        this._path   = "";
        this._tls    = null;
        this._timeout = 30000;
        this._server = null;
    }

    /** the C listener, made on first use with the properties below */
    get ServerSocket() {
        if (!this._server) {
            const server = new ServerSocket({ Host: this._host, Port: this._port,
                                              Path: this._path, Tls: this._tls,
                                              Timeout: this._timeout });

            server.OnConnection = (client) => this.Emit("Connection", client);
            server.OnError      = (err) => this.Emit("Error", err);
            this._server = server;
        }
        return this._server;
    }

    _drop() {
        if (this._server) {
            const server = this._server;
            this._server = null;
            server.Stop();
        }
        return this;
    }

    /** `"local"` (loopback) or `"any"` */
    get Host() { return this._host; }
    set Host(value) {
        if (value !== "local" && value !== "any")
            throw new TypeError("ServerSocket.Host: expected \"local\" or \"any\"");
        this._host = value;
        this._drop();
    }

    /** the port it listens on; 0 asks the system, and the value after `Listen` is the real one */
    get Port() { return this._server ? this._server.Port : this._port; }
    set Port(value) {
        if (typeof value !== "number" || !Number.isFinite(value) || Math.floor(value) !== value)
            throw new TypeError("ServerSocket.Port: expected a whole number");
        if (value < 0 || value > 65535)
            throw new RangeError("ServerSocket.Port: 0 to 65535");
        this._port = value;
        this._drop();
    }

    /** a Unix socket path, instead of Host/Port */
    get Path() { return this._path; }
    set Path(value) {
        if (typeof value !== "string")
            throw new TypeError("ServerSocket.Path: expected text");
        this._path = value;
        this._drop();
    }

    /** `{ Cert, Key }`, or `null` for a plain listener */
    get Tls() { return this._tls; }
    set Tls(value) { this._tls = value; this._drop(); }

    /** how long a client has to finish its TLS handshake, in milliseconds; 0 is none */
    get Timeout() { return this._timeout; }
    set Timeout(value) {
        if (typeof value !== "number" || Math.floor(value) !== value || value < 0)
            throw new TypeError("ServerSocket.Timeout: expected whole milliseconds, 0 or more");
        this._timeout = value;
        this._drop();
    }

    /** whether it is accepting now */
    get Listening() { return this._server ? this._server.Listening : false; }
    /** the connections alive now */
    get Count() { return this._server ? this._server.Count : 0; }

    /** start accepting; answers the part */
    Listen(port) {
        if (port !== undefined) this.Port = port;
        this.ServerSocket.Listen();
        return this;
    }
    /** stop accepting and close every connection it holds; answers the part */
    Stop() { this._drop(); return this; }
}

formPartTypes.ServerSocket = ServerSocketPart;

/* ------------------------------------------------------------------------
 * UdpSocket -- a datagram port a form owns.
 * ---------------------------------------------------------------------- */

/**
 * a UDP socket declared on a form: `OnData` hands one datagram and its
 * sender, and `Send` writes one; the form's close releases the port
 */
class UdpSocketPart extends FormPart {

    /** the events a datagram socket raises */
    static get Events() { return ["Data", "Error"]; }
    /** what a `.form` may set: where it binds, and whether it may broadcast */
    static get Properties() { return ["Host", "Port", "Broadcast"]; }

    constructor() {
        super();
        this._host      = "local";
        this._port      = 0;
        this._broadcast = false;
        this._socket    = null;
    }

    /** the C socket, made on first use with the properties below */
    get UdpSocket() {
        if (!this._socket) {
            const socket = new UdpSocket({ Host: this._host, Port: this._port,
                                           Broadcast: this._broadcast });

            socket.OnData  = (bytes, from) => this.Emit("Data", bytes, from);
            socket.OnError = (err) => this.Emit("Error", err);
            this._socket = socket;
        }
        return this._socket;
    }

    _drop() {
        if (this._socket) {
            const socket = this._socket;
            this._socket = null;
            socket.Close();
        }
        return this;
    }

    /** `"local"` (loopback) or `"any"` */
    get Host() { return this._host; }
    set Host(value) {
        if (value !== "local" && value !== "any")
            throw new TypeError("UdpSocket.Host: expected \"local\" or \"any\"");
        this._host = value;
        this._drop();
    }

    /** the local port; 0 asks the system, and the value after `Bind` is the real one */
    get Port() { return this._socket ? this._socket.Port : this._port; }
    set Port(value) {
        if (typeof value !== "number" || !Number.isFinite(value) || Math.floor(value) !== value)
            throw new TypeError("UdpSocket.Port: expected a whole number");
        if (value < 0 || value > 65535)
            throw new RangeError("UdpSocket.Port: 0 to 65535");
        this._port = value;
        this._drop();
    }

    /** whether `Send` may reach a broadcast address */
    get Broadcast() { return this._broadcast; }
    set Broadcast(value) {
        this._broadcast = !!value;
        if (this._socket) this._socket.Broadcast = this._broadcast;
    }

    /** whether it holds a local port now */
    get Bound() { return this._socket ? this._socket.Bound : false; }

    /** hold a local port and start receiving; answers the part */
    Bind(port) {
        if (port !== undefined) this.Port = port;
        this.UdpSocket.Bind();
        return this;
    }
    /** send one datagram, to `(host, port)` or to a `from` record; answers the part */
    Send(data, host, port) {
        this.UdpSocket.Send(data, host, port);
        return this;
    }
    /** release the port; answers the part */
    Close() {
        const socket = this._socket;
        this._socket = null;
        if (socket) socket.Close();
        return this;
    }
    /** the form's close, and `RemovePart`, come through here */
    Stop() { return this.Close(); }
}

formPartTypes.UdpSocket = UdpSocketPart;

/* ------------------------------------------------------------------------
 * SerialPort -- a tty a form owns.
 * ---------------------------------------------------------------------- */

/**
 * a serial port declared on a form: `OnLine` or `OnData` receives what the
 * device sends, and the form's close closes the port
 */
class SerialPortPart extends FormPart {

    /** the events a serial port raises */
    static get Events() { return ["Data", "Line", "Error"]; }
    /** what a `.form` may set: the device and how it is configured */
    static get Properties() {
        return ["PortName", "Speed", "DataBits", "Parity", "StopBits",
                "FlowControl", "Line", "EndOfLine"];
    }

    constructor() {
        super();
        this._portName    = "";
        this._speed       = 9600;
        this._dataBits    = 8;
        this._parity      = "None";
        this._stopBits    = 1;
        this._flowControl = "None";
        this._line        = false;
        this._endOfLine   = "\n";
        this._port        = null;
    }

    /** the C port, made on first use with the properties below */
    get SerialPort() {
        if (!this._port) {
            const port = new SerialPort({
                PortName:    this._portName,
                Speed:       this._speed,
                DataBits:    this._dataBits,
                Parity:      this._parity,
                StopBits:    this._stopBits,
                FlowControl: this._flowControl,
                Line:        this._line,
                EndOfLine:   this._endOfLine,
            });

            port.OnData  = (bytes) => this.Emit("Data", bytes);
            port.OnLine  = (line) => this.Emit("Line", line);
            port.OnError = (err) => this.Emit("Error", err);
            this._port = port;
        }
        return this._port;
    }

    _drop() {
        if (this._port) {
            const port = this._port;
            this._port = null;
            port.Close();
        }
        return this;
    }

    /** the device path, `/dev/ttyUSB0` on Linux */
    get PortName() { return this._portName; }
    set PortName(value) {
        if (typeof value !== "string")
            throw new TypeError("SerialPort.PortName: expected text");
        this._portName = value;
        this._drop();
    }

    /** the baud rate */
    get Speed() { return this._speed; }
    set Speed(value) {
        if (typeof value !== "number" || !Number.isFinite(value) || Math.floor(value) !== value)
            throw new TypeError("SerialPort.Speed: expected a whole number");
        if (value < 1 || value > 4000000)
            throw new RangeError("SerialPort.Speed: 1 to 4000000");
        this._speed = value;
        this._drop();
    }

    /** 5 to 8 */
    get DataBits() { return this._dataBits; }
    set DataBits(value) {
        if (typeof value !== "number" || Math.floor(value) !== value)
            throw new TypeError("SerialPort.DataBits: expected a whole number");
        if (value < 5 || value > 8)
            throw new RangeError("SerialPort.DataBits: 5 to 8");
        this._dataBits = value;
        this._drop();
    }

    /** `"None"`, `"Even"`, `"Odd"`, `"Mark"` or `"Space"` */
    get Parity() { return this._parity; }
    set Parity(value) {
        if (value !== "None" && value !== "Even" && value !== "Odd" &&
            value !== "Mark" && value !== "Space")
            throw new TypeError("SerialPort.Parity: \"None\", \"Even\", \"Odd\", " +
                                "\"Mark\" or \"Space\"");
        this._parity = value;
        this._drop();
    }

    /** 1 or 2 */
    get StopBits() { return this._stopBits; }
    set StopBits(value) {
        if (value !== 1 && value !== 2)
            throw new RangeError("SerialPort.StopBits: 1 or 2");
        this._stopBits = value;
        this._drop();
    }

    /** `"None"`, `"Hardware"` or `"Software"` */
    get FlowControl() { return this._flowControl; }
    set FlowControl(value) {
        if (value !== "None" && value !== "Hardware" && value !== "Software")
            throw new TypeError("SerialPort.FlowControl: \"None\", \"Hardware\" " +
                                "or \"Software\"");
        this._flowControl = value;
        this._drop();
    }

    /** `true` pushes whole lines through `Line`, not chunks through `Data` */
    get Line() { return this._port ? this._port.Line : this._line; }
    set Line(value) {
        this._line = !!value;
        if (this._port) this._port.Line = this._line;
    }

    /** the separator `Line` uses, `"\n"` by default */
    get EndOfLine() { return this._port ? this._port.EndOfLine : this._endOfLine; }
    set EndOfLine(value) {
        if (typeof value !== "string" || !value)
            throw new TypeError("SerialPort.EndOfLine: expected text, and not empty");
        this._endOfLine = value;
        if (this._port) this._port.EndOfLine = value;
    }

    /** whether the port is open now */
    get IsOpen() { return this._port ? this._port.IsOpen : false; }

    /** open and configure it; answers the part */
    Open() {
        this.SerialPort.Open();
        return this;
    }
    /** close it; answers the part */
    Close() { return this._drop(); }
    /** queue text or `Bytes`; answers the part */
    Write(data) {
        this.SerialPort.Write(data);
        return this;
    }
    /** queue it followed by `EndOfLine`; answers the part */
    WriteLine(data) {
        this.SerialPort.WriteLine(data);
        return this;
    }
    /** discard what has arrived and anything queued; answers the part */
    Clear() {
        this.SerialPort.Clear();
        return this;
    }
    /** the form's close, and `RemovePart`, come through here */
    Stop() { return this._drop(); }
}

formPartTypes.SerialPort = SerialPortPart;

/* ------------------------------------------------------------------------
 * WebSocket -- a client connection a form owns.
 * ---------------------------------------------------------------------- */

/**
 * a WebSocket client declared on a form: `OnOpen` starts the conversation,
 * `OnMessage` receives one message, and the form's close closes it
 */
class WebSocketPart extends FormPart {

    /** the events a WebSocket raises */
    static get Events() { return ["Open", "Message", "Closed", "Error"]; }
    /** what a `.form` may set: the address to open */
    static get Properties() { return ["Url"]; }

    constructor() {
        super();
        this._url    = "";
        this._socket = null;
    }

    /** the C socket, made on first use */
    get WebSocket() {
        if (!this._socket) {
            const socket = new WebSocket({ Url: this._url });

            socket.OnOpen    = () => this.Emit("Open");
            socket.OnMessage = (bytes, isText) => this.Emit("Message", bytes, isText);
            socket.OnClosed  = (code, reason) => this.Emit("Closed", code, reason);
            socket.OnError   = (err) => this.Emit("Error", err);
            this._socket = socket;
        }
        return this._socket;
    }

    _drop() {
        if (this._socket) {
            const socket = this._socket;
            this._socket = null;
            socket.Close();
        }
        return this;
    }

    /** the `ws://` or `wss://` address */
    get Url() { return this._url; }
    set Url(value) {
        if (typeof value !== "string")
            throw new TypeError("WebSocket.Url: expected text");
        this._url = value;
        this._drop();
    }

    /** whether it is open now. Was `Opened` */
    get IsOpen() { return this._socket ? this._socket.IsOpen : false; }
    /** `"Connecting"`, `"Open"`, `"Closing"` or `"Closed"` */
    get State() { return this._socket ? this._socket.State : "Closed"; }

    /** connect; answers the part */
    Open() { this.WebSocket.Open(); return this; }
    /** one message of text or `Bytes`; answers the part */
    Send(data, text) { this.WebSocket.Send(data, text); return this; }
    /** start the close handshake; answers the part */
    Close() {
        const socket = this._socket;
        this._socket = null;
        if (socket) socket.Close();
        return this;
    }
    /** the form's close, and `RemovePart`, come through here */
    Stop() { return this.Close(); }
}

formPartTypes.WebSocket = WebSocketPart;
retireProperty(WebSocketPart, "Opened", "WebSocket.IsOpen");

/* ------------------------------------------------------------------------
 * SmtpClient -- one message, over the Socket and its TLS.
 *
 * The session is SMTP's own state machine over a line socket: greeting,
 * EHLO, optional AUTH LOGIN, MAIL FROM, RCPT TO for each recipient, DATA,
 * then QUIT. The message is built as MIME here; an attachment is read as
 * bytes and base64 is wrapped at 76 columns.
 * ---------------------------------------------------------------------- */

/**
 * an SMTP client: one `Send` speaks the protocol on a fresh `Socket`, with
 * `Tls` implicit (port 465) or plain (25). Messages are plain values; the
 * connection is opened and closed by `Send`
 */
class SmtpClient {

    constructor(options) {
        if (options !== undefined && (options === null || typeof options !== "object" ||
                                      Array.isArray(options)))
            throw new TypeError("SmtpClient: the options are an object");
        const o = options || {};

        this._host = "";
        this._port = 25;
        this._user = "";
        this._password = "";
        this._from = "";
        this._tls = "None";
        this._timeout = 30000;

        for (const key in o) {
            switch (key) {
            case "Host":     this.Host = o.Host; break;
            case "Port":     this.Port = o.Port; break;
            case "User":     this.User = o.User; break;
            case "Password": this.Password = o.Password; break;
            case "From":     this.From = o.From; break;
            case "Tls":      this.Tls = o.Tls; break;
            case "Timeout":  this.Timeout = o.Timeout; break;
            default:
                throw new TypeError(`SmtpClient: no option called '${key}'; the options are ` +
                                    "Host, Port, User, Password, From, Tls and Timeout");
            }
        }

        this._busy = false;
        this._finished = false;
        this._state = "closed";
        this._sock = null;
        this._timer = null;
        this._onDone = null;
        this._onError = null;
        this._multi = null;
        this._reply = [];
        this._recipients = [];
        this._at = 0;
        this._data = "";
        this._envelopeFrom = "";
    }

    /** the SMTP server's name or address */
    get Host() { return this._host; }
    set Host(value) {
        if (typeof value !== "string")
            throw new TypeError("SmtpClient.Host: expected text");
        this._host = value;
    }

    /** the port; 25 plain, 465 for implicit TLS */
    get Port() { return this._port; }
    set Port(value) {
        if (typeof value !== "number" || !Number.isFinite(value) || Math.floor(value) !== value)
            throw new TypeError("SmtpClient.Port: expected a whole number");
        if (value < 1 || value > 65535)
            throw new RangeError("SmtpClient.Port: 1 to 65535");
        this._port = value;
    }

    /** the AUTH LOGIN user, or "" for a server that needs none */
    get User() { return this._user; }
    set User(value) {
        if (typeof value !== "string")
            throw new TypeError("SmtpClient.User: expected text");
        this._user = value;
    }

    /** the AUTH LOGIN password; keep it out of the `.form` */
    get Password() { return this._password; }
    set Password(value) {
        if (typeof value !== "string")
            throw new TypeError("SmtpClient.Password: expected text");
        this._password = value;
    }

    /** the envelope sender, used when the message does not name one */
    get From() { return this._from; }
    set From(value) {
        if (typeof value !== "string" || new Regex(/[\r\n]/).IsMatch(value))
            throw new TypeError("SmtpClient.From: expected one address");
        this._from = value;
    }

    /** `"None"`, `"Tls"` (implicit), `true`, or a `Socket.Tls` trust object */
    get Tls() { return this._tls; }
    set Tls(value) {
        if (value === undefined || value === null || value === "None") this._tls = "None";
        else if (value === true || value === "Tls") this._tls = "Tls";
        else if (value === "StartTls")
            throw new RangeError("SmtpClient.Tls: STARTTLS needs the connection to upgrade " +
                                 "mid-stream, which is not built; use implicit TLS on 465");
        else if (typeof value === "object") this._tls = value;
        else throw new TypeError("SmtpClient.Tls: \"None\", \"Tls\", true or { Ca, Cert }");
    }

    /** how long one reply may take, in milliseconds; 0 waits for ever */
    get Timeout() { return this._timeout; }
    set Timeout(value) {
        if (typeof value !== "number" || !Number.isFinite(value) || value < 0)
            throw new TypeError("SmtpClient.Timeout: expected milliseconds");
        this._timeout = value;
    }

    _socketTls() {
        if (this._tls === "None") return null;
        if (this._tls === "Tls") return true;
        return this._tls;
    }

    _address(value, who) {
        if (typeof value !== "string" || !value || new Regex(/[\r\n]/).IsMatch(value))
            throw new TypeError(`SmtpClient.Send: ${who} is one address`);
        return value;
    }

    _addresses(value, who) {
        if (value === undefined || value === null) return [];
        const list = typeof value === "string" ? [value] : value;
        if (!Array.isArray(list))
            throw new TypeError(`SmtpClient.Send: ${who} is an address or a list`);
        return list.map((a) => this._address(a, who));
    }

    _body(text) { return new Regex(/\r\n|\r|\n/g).Replace(String(text), "\r\n"); }

    /* RFC 2047: an encoded word is at most 75 characters, so the text is cut
     * into UTF-8 chunks of 45 bytes -- 60 base64 characters and the wrapper --
     * and one character is never split across two words. */
    _subject(text) {
        if (new Regex(/^[\x20-\x7E]*$/).IsMatch(text)) return text;
        const words = [];
        let chunk = "", size = 0;
        for (const ch of text) {
            const cp = ch.codePointAt(0);
            const n = cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
            if (size + n > 45) {
                words.push("=?UTF-8?B?" + new Bytes(chunk).ToBase64() + "?=");
                chunk = "";
                size = 0;
            }
            chunk += ch;
            size += n;
        }
        if (chunk) words.push("=?UTF-8?B?" + new Bytes(chunk).ToBase64() + "?=");
        return words.join(" ");
    }

    _base64(bytes) {
        const s = bytes.ToBase64();
        let out = "";
        for (let i = 0; i < s.length; i += 76)
            out += s.slice(i, i + 76) + "\r\n";
        return out;
    }

    _attachment(a) {
        if (typeof a === "string") a = { Path: a };
        if (!a || typeof a !== "object")
            throw new TypeError("SmtpClient.Send: an attachment is a path or { Name, Path|Bytes, Type }");
        const name = a.Name !== undefined ? String(a.Name) : (a.Path ? Path.Stem(a.Path) : "");
        if (!name || new Regex(/[\r\n"]/).IsMatch(name))
            throw new TypeError("SmtpClient.Send: an attachment needs a name without quotes or newlines");
        let bytes;
        let type = a.Type;
        if (type !== undefined && (typeof type !== "string" || new Regex(/[\r\n"]/).IsMatch(type)))
            throw new TypeError("SmtpClient.Send: an attachment Type is a MIME type without quotes or newlines");
        if (a.Bytes !== undefined) {
            if (!(a.Bytes instanceof Bytes))
                throw new TypeError("SmtpClient.Send: attachment Bytes is a Bytes");
            bytes = a.Bytes;
        } else if (a.Path) {
            bytes = File.LoadBytes(a.Path);
            if (!type) type = File.Info(a.Path).Type;
        } else {
            throw new TypeError("SmtpClient.Send: an attachment needs Path or Bytes");
        }
        return { Name: name, Bytes: bytes, Type: type || "application/octet-stream" };
    }

    /* The message as MIME. `top` is the overall Content-Type, `body` its
     * body; both are already CRLF. */
    _message(message) {
        if (!message || typeof message !== "object" || Array.isArray(message))
            throw new TypeError("SmtpClient.Send: the message is an object");

        const from = this._address(message.From !== undefined ? message.From : this._from, "From");
        this._envelopeFrom = from;
        const to   = this._addresses(message.To, "To");
        const cc   = this._addresses(message.Cc, "Cc");
        const bcc  = this._addresses(message.Bcc, "Bcc");
        const rcpt = [...to, ...cc, ...bcc];
        if (!rcpt.length)
            throw new TypeError("SmtpClient.Send: a message needs at least one recipient");
        if (message.Subject !== undefined && typeof message.Subject !== "string")
            throw new TypeError("SmtpClient.Send: Subject is text");
        if (message.Body !== undefined && typeof message.Body !== "string")
            throw new TypeError("SmtpClient.Send: Body is text");
        if (message.Html !== undefined && typeof message.Html !== "string")
            throw new TypeError("SmtpClient.Send: Html is text");

        const subject = message.Subject === undefined ? "" : message.Subject;
        if (new Regex(/[\r\n]/).IsMatch(subject))
            throw new TypeError("SmtpClient.Send: Subject cannot hold a newline");
        const encoded = this._subject(subject);
        const text = this._body(message.Body === undefined ? "" : message.Body);
        const html = message.Html === undefined ? "" : this._body(message.Html);
        const attachments = (message.Attachments || []).map((a) => this._attachment(a));

        let top, body;
        if (html) {
            const b = "alt-" + Random.Uuid();
            top  = `multipart/alternative; boundary="${b}"`;
            body = `--${b}\r\nContent-Type: text/plain; charset=UTF-8\r\n` +
                   `Content-Transfer-Encoding: 8bit\r\n\r\n${text}\r\n` +
                   `--${b}\r\nContent-Type: text/html; charset=UTF-8\r\n` +
                   `Content-Transfer-Encoding: 8bit\r\n\r\n${html}\r\n` +
                   `--${b}--\r\n`;
        } else {
            top  = "text/plain; charset=UTF-8";
            body = text + "\r\n";
        }

        if (attachments.length) {
            const b = "mix-" + Random.Uuid();
            let mixed = `--${b}\r\nContent-Type: ${top}\r\n\r\n${body}`;

            for (const a of attachments) {
                mixed += `--${b}\r\nContent-Type: ${a.Type}; name="${a.Name}"\r\n` +
                         `Content-Transfer-Encoding: base64\r\n` +
                         `Content-Disposition: attachment; filename="${a.Name}"\r\n\r\n` +
                         this._base64(a.Bytes) + "\r\n";
            }
            mixed += `--${b}--\r\n`;
            top  = `multipart/mixed; boundary="${b}"`;
            body = mixed;
        }

        const headers = [`From: ${from}`];
        if (to.length) headers.push(`To: ${to.join(", ")}`);
        if (cc.length) headers.push(`Cc: ${cc.join(", ")}`);
        headers.push(`Subject: ${encoded}`);
        headers.push(`Date: ${new Date().toUTCString()}`);
        headers.push("MIME-Version: 1.0");
        headers.push(`Content-Type: ${top}`);
        if (!top.startsWith("multipart/"))
            headers.push("Content-Transfer-Encoding: 8bit");
        if (message.Headers !== undefined) {
            if (!message.Headers || typeof message.Headers !== "object")
                throw new TypeError("SmtpClient.Send: Headers is an object");
            for (const name in message.Headers) {
                if (!hasOwn.call(message.Headers, name)) continue;
                const value = message.Headers[name];
                if (!name || new Regex(/[\r\n:]/).IsMatch(name))
                    throw new TypeError("SmtpClient.Send: a header name has no colon or newline");
                if (typeof value !== "string" || new Regex(/[\r\n]/).IsMatch(value))
                    throw new TypeError("SmtpClient.Send: a header is text without newlines");
                headers.push(`${name}: ${value}`);
            }
        }

        const raw = headers.join("\r\n") + "\r\n\r\n" + body;
        if (!raw.endsWith("\r\n"))
            return raw + "\r\n";
        return raw;
    }

    _touch() {
        if (this._timer) { this._timer.Stop(); this._timer = null; }
        if (this._timeout > 0)
            this._timer = Timer.After(this._timeout,
                                      () => this._fail("Timeout", "the SMTP server did not answer"));
    }

    _write(line) { this._sock.Write(line + "\r\n"); }

    _command(line, state) { this._state = state; this._write(line); }

    _finish(err) {
        if (this._finished) return;
        this._finished = true;
        this._busy = false;
        if (this._timer) { this._timer.Stop(); this._timer = null; }
        const sock = this._sock;
        const done = this._onDone;
        const fail = this._onError;
        this._sock = null;
        this._onDone = null;
        this._onError = null;
        this._state = "closed";
        if (sock) {
            sock.OnLine = null;
            sock.OnError = null;
            sock.OnClosed = null;
            sock.Close();
        }
        if (err) { if (fail) fail(err); }
        else if (done) done();
    }

    _fail(kind, message) {
        this._finish({ Message: message, Kind: kind });
    }

    _dispatch() {
        const code = Number(this._reply[0].slice(0, 3));
        const text = this._reply.map((l) => l.slice(4)).join("\n");

        if (code >= 400)
            return this._fail("Smtp", `${code} ${text}`);
        if (this._state === "greeting") {
            if (code !== 220) return this._fail("Smtp", `${code} ${text}`);
            return this._command("EHLO localhost", "ehlo");
        }
        if (this._state === "ehlo") {
            if (code !== 250) return this._fail("Smtp", `${code} ${text}`);
            if (this._user) return this._command("AUTH LOGIN", "auth-user");
            return this._command(`MAIL FROM:<${this._envelopeFrom}>`, "mail");
        }
        if (this._state === "auth-user") {
            if (code !== 334) return this._fail("Smtp", `${code} ${text}`);
            return this._command(new Bytes(this._user).ToBase64(), "auth-pass");
        }
        if (this._state === "auth-pass") {
            if (code !== 334) return this._fail("Smtp", `${code} ${text}`);
            return this._command(new Bytes(this._password).ToBase64(), "auth-done");
        }
        if (this._state === "auth-done") {
            if (code !== 235) return this._fail("Smtp", `${code} ${text}`);
            return this._command(`MAIL FROM:<${this._envelopeFrom}>`, "mail");
        }
        if (this._state === "mail") {
            if (code !== 250) return this._fail("Smtp", `${code} ${text}`);
            this._at = 0;
            return this._command(`RCPT TO:<${this._recipients[this._at++]}>`, "rcpt");
        }
        if (this._state === "rcpt") {
            if (code !== 250 && code !== 251) return this._fail("Smtp", `${code} ${text}`);
            if (this._at < this._recipients.length)
                return this._command(`RCPT TO:<${this._recipients[this._at++]}>`, "rcpt");
            return this._command("DATA", "data");
        }
        if (this._state === "data") {
            if (code !== 354) return this._fail("Smtp", `${code} ${text}`);
            this._sock.Write(this._data + ".\r\n");
            this._state = "body";
            return;
        }
        if (this._state === "body") {
            if (code !== 250) return this._fail("Smtp", `${code} ${text}`);
            return this._command("QUIT", "quit");
        }
        if (this._state === "quit") {
            this._finish(null);
            return;
        }
        this._fail("Smtp", `unexpected reply: ${text}`);
    }

    _line(line) {
        this._touch();
        if (this._multi) {
            this._multi.push(line);
            if (new Regex(/^\d{3} /).IsMatch(line)) {
                this._reply = this._multi;
                this._multi  = null;
                this._dispatch();
            }
            return;
        }
        if (new Regex(/^\d{3}-/).IsMatch(line)) { this._multi = [line]; return; }
        if (!new Regex(/^\d{3} /).IsMatch(line)) return this._fail("Smtp", `unexpected reply: ${line}`);
        this._reply = [line];
        this._dispatch();
    }

    /**
     * send one message. `message` is `{ From, To, Cc, Bcc, Subject, Body,
     * Html, Attachments, Headers }`; `onDone()` or `onError(err)` answers
     * on a later turn. Answers the client
     */
    Send(message, onDone, onError) {
        if (this._busy)
            throw new Error("SmtpClient.Send: a message is already being sent");
        if (!this._host)
            throw new Error("SmtpClient.Send: Host is empty");

        const data = this._message(message);
        this._data = new Regex(/(^|\r\n)\./g).Replace(data, "$1..");
        this._recipients = [
            ...this._addresses(message.To, "To"),
            ...this._addresses(message.Cc, "Cc"),
            ...this._addresses(message.Bcc, "Bcc"),
        ];
        this._at = 0;
        this._finished = false;
        this._busy = true;
        this._state = "greeting";
        this._multi = null;
        this._reply = [];
        this._onDone = typeof onDone === "function" ? onDone : null;
        this._onError = typeof onError === "function" ? onError : null;

        const sock = new Socket({ Host: this._host, Port: this._port, Line: true,
                                  EndOfLine: "\r\n", Timeout: this._timeout,
                                  Tls: this._socketTls() });
        this._sock = sock;
        sock.OnLine = (line) => this._line(line);
        sock.OnError = (e) => this._fail(e.Kind || "Error", e.Message || "the connection failed");
        sock.OnClosed = () => this._fail("Closed", "the SMTP server closed the connection");
        this._touch();
        sock.Connect();
        return this;
    }

    /** stop the message in flight, answering `onError` with `"Cancelled"` */
    Stop() {
        if (this._busy) this._fail("Cancelled", "the send was stopped");
        else if (this._sock) { this._sock.Close(); this._sock = null; }
        return this;
    }
}

GLOBAL.SmtpClient = SmtpClient;

/* ------------------------------------------------------------------------
 * SmtpClient -- a mail client a form owns.  Host, Port, Tls and From are
 * serialised; User and Password are not, because secrets do not belong in a
 * `.form` in version control.
 * ---------------------------------------------------------------------- */

/**
 * an SMTP client declared on a form: `Host`, `Port`, `Tls` and `From` are
 * properties, `User` and `Password` are set in `Form_Open`, and the form's
 * close stops a send in flight
 */
class SmtpClientPart extends FormPart {

    /** an SMTP client raises no events; `Send` answers its callbacks */
    static get Events() { return []; }
    /** what a `.form` may set: no credentials */
    static get Properties() { return ["Host", "Port", "Tls", "From", "Timeout"]; }

    constructor() {
        super();
        this._host = "";
        this._port = 25;
        this._tls = "None";
        this._from = "";
        this._timeout = 30000;
        this._user = "";
        this._password = "";
        this._client = null;
    }

    /** the `SmtpClient` itself, made on first use, credentials and all */
    get Client() {
        if (!this._client) {
            this._client = new SmtpClient({ Host: this._host, Port: this._port,
                                            Tls: this._tls, From: this._from,
                                            Timeout: this._timeout });
            this._client.User = this._user;
            this._client.Password = this._password;
        }
        return this._client;
    }

    _drop() {
        if (this._client) {
            const client = this._client;
            this._client = null;
            client.Stop();
        }
        return this;
    }

    /** the SMTP server's name or address */
    get Host() { return this._host; }
    set Host(value) {
        if (typeof value !== "string")
            throw new TypeError("SmtpClient.Host: expected text");
        this._host = value;
        this._drop();
    }

    /** the port; 25 plain, 465 for implicit TLS */
    get Port() { return this._port; }
    set Port(value) {
        if (typeof value !== "number" || !Number.isFinite(value) || Math.floor(value) !== value)
            throw new TypeError("SmtpClient.Port: expected a whole number");
        if (value < 1 || value > 65535)
            throw new RangeError("SmtpClient.Port: 1 to 65535");
        this._port = value;
        this._drop();
    }

    /** `"None"` or `"Tls"` (implicit), or a `Socket.Tls` trust object */
    get Tls() { return this._tls; }
    set Tls(value) {
        if (value === undefined || value === null || value === "None") this._tls = "None";
        else if (value === true || value === "Tls") this._tls = "Tls";
        else if (typeof value === "object") this._tls = value;
        else throw new TypeError("SmtpClient.Tls: \"None\", \"Tls\", true or { Ca, Cert }");
        this._drop();
    }

    /** the envelope sender used when the message does not name one */
    get From() { return this._from; }
    set From(value) {
        if (typeof value !== "string" || new Regex(/[\r\n]/).IsMatch(value))
            throw new TypeError("SmtpClient.From: expected one address");
        this._from = value;
        this._drop();
    }

    /** how long one reply may take, in milliseconds */
    get Timeout() { return this._timeout; }
    set Timeout(value) {
        if (typeof value !== "number" || !Number.isFinite(value) || value < 0)
            throw new TypeError("SmtpClient.Timeout: expected milliseconds");
        this._timeout = value;
        this._drop();
    }

    /* Credentials are not `Properties`: the serialiser never writes them, and
     * the property grid does not offer them.  They are kept here, so changing
     * `Host` (which drops the client) does not forget them. */
    /** the AUTH LOGIN user */
    get User() { return this._user; }
    set User(value) {
        if (typeof value !== "string")
            throw new TypeError("SmtpClient.User: expected text");
        this._user = value;
        if (this._client) this._client.User = value;
    }
    /** the AUTH LOGIN password; from `Settings` or `Keyring`, never the form */
    get Password() { return this._password; }
    set Password(value) {
        if (typeof value !== "string")
            throw new TypeError("SmtpClient.Password: expected text");
        this._password = value;
        if (this._client) this._client.Password = value;
    }

    /** send one message; answers the part */
    Send(message, onDone, onError) {
        this.Client.Send(message, onDone, onError);
        return this;
    }
    /** stop the send in flight; answers the part */
    Stop() { this._drop(); return this; }
}

formPartTypes.SmtpClient = SmtpClientPart;

/* ------------------------------------------------------------------------
 * Stopwatch -- how long something took.
 *
 * `Timer` says *when*; this says *how long*, and they are not the same question
 * measured on the same clock.
 *
 *   const watch = new Stopwatch();
 *   watch.Start();
 *   ...
 *   watch.Elapsed          // milliseconds, running or not
 *   watch.Stop();          // and Start() again picks up where it left off
 *
 * **`Date` cannot answer this, and the reason is not precision.** A `Date` reads
 * the wall clock, and a wall clock is a setting: NTP steps it, a timezone change
 * moves it, somebody corrects it by hand.  Any of those during a measurement
 * makes the answer wrong, and a step backwards makes it *negative* -- a lap that
 * took minus four seconds.  This reads the clock that only goes forward, which
 * is the one GLib already schedules every `Timer` against.
 *
 * **And counting ticks is the other wrong answer**, the one that looks right:
 * a timer asked for 100 ms fires a little late every time, so a display that
 * adds 100 to a counter drifts away from the truth and never comes back.  A tick
 * is for deciding *when to repaint*; what is painted comes from here.  Set the
 * repaint to once a second and the reading stays exact -- that is the test of
 * whether a stopwatch was written correctly.
 *
 * Milliseconds, with the fraction, so it is the same unit a `Timer` delay is in.
 * ---------------------------------------------------------------------- */

GLOBAL.Stopwatch = class Stopwatch {

    /* What earlier runs added up to, and the reading this run started at.
     * Private because they are the two halves of one number: anything that could
     * set one without the other would make `Elapsed` a lie. */
    #held = 0;
    #from = 0;
    #on   = false;

    /** whether it is going */
    get Running() { return this.#on; }

    /* Running or stopped, the same question and the same answer -- so nothing
     * has to stop the watch in order to read it. */
    /** milliseconds, **with the fraction**, running or not */
    get Elapsed() {
        return this.#on ? this.#held + (monotonicNow() - this.#from) : this.#held;
    }

    /* Starting one that is already running is not an error and must not restart
     * it: a Start button pressed twice is one intention said twice. */
    /**
     * starts measuring, or goes on from where it stopped; answers the watch
     * @returns {Stopwatch}
     */
    Start() {
        if (!this.#on) {
            this.#from = monotonicNow();
            this.#on   = true;
        }
        return this;
    }

    /**
     * stops measuring and keeps `Elapsed`; answers the watch
     * @returns {Stopwatch}
     */
    Stop() {
        if (this.#on) {
            this.#held += monotonicNow() - this.#from;
            this.#on    = false;
        }
        return this;
    }

    /* Back to zero, and stopped -- what the button next to Start means. */
    /**
     * back to zero, running or not; answers the watch
     * @returns {Stopwatch}
     */
    Reset() {
        this.#held = 0;
        this.#from = 0;
        this.#on   = false;
        return this;
    }

    /* All three hand the watch back, so `new Stopwatch().Start()` is one line. */
};

/* ------------------------------------------------------------------------
 * Zone -- what the clock reads in a place at an instant.
 *
 * bta_zone.c installs `Zone` with what only C can ask: where the IANA
 * database is (`Directory`), which zone this machine is set to (`Local`) and
 * which release it is (`Version`). Everything else is here, on top of a
 * reader of the database's compiled files -- TZif, RFC 8536 -- and the POSIX
 * TZ rule at the end of each one, which carries a zone past its last stored
 * transition. Why the runtime reads them itself rather than asking GLib or
 * ICU is the comment at the top of bta_zone.c.
 *
 * **Instants are `Date`s**, the way `File.Info().Modified` is one, and a
 * number of milliseconds is taken too. What a place reads is a `Day` and a
 * `Time` -- text, with no zone in it -- so `Locale.Date(Zone.Day(id, when),
 * "Weekday")` names the weekday in Tokyo in the reader's language, with no
 * `Date` pretending to be local somewhere it is not.
 *
 * **Offsets are minutes east of Greenwich**: Buenos Aires is -180, Kathmandu
 * 345. That is `-getTimezoneOffset()`, whose sign is the one nobody guesses;
 * this one reads like the `-03:00` an ISO date is written with.
 * ---------------------------------------------------------------------- */

const zoneReader = (() => {
    /* Parsed zones by path, and the tables by directory: a zone is read once
     * per process, and a new release lands on the next start. */
    const zones  = new Map();
    let   tables = null;
    let   tablesDir = null;

    /* bta_zone.c's `zone_id_ok`, said again: an id is also a path inside the
     * database, so `..` and a leading `/` are refused before it is joined. */
    function idOk(id) {
        if (typeof id !== "string" || id.length === 0 || id.length > 255 || id[0] === "/")
            return false;
        for (let i = 0; i < id.length; i++) {
            const c = id[i];
            if (c === "/" && (i + 1 === id.length || id[i + 1] === "/"))
                return false;
            if (!((c >= "a" && c <= "z") || (c >= "A" && c <= "Z") || (c >= "0" && c <= "9") ||
                  c === "/" || c === "_" || c === "-" || c === "+"))
                return false;
        }
        return true;
    }

    function directory(who) {
        const dir = Zone.Directory;
        if (!dir)
            throw new Error(who + ": there is no time zone database on this machine -- " +
                            "install tzdata, or point TZDIR at one");
        return dir;
    }

    function checkId(who, id) {
        if (!idOk(id))
            throw new TypeError(who + ": " + JSON.stringify(id) + " is not a time zone id -- " +
                                "an IANA name such as \"America/New_York\"");
    }

    /* ---- TZif -------------------------------------------------------- */

    function u32(b, o) { return ((b.At(o) << 24) >>> 0) + (b.At(o + 1) << 16) + (b.At(o + 2) << 8) + b.At(o + 3); }
    function i32(b, o) { return u32(b, o) | 0; }
    /* Exact while |t| < 2^53 seconds, which every stored transition is; the
     * "big bang" sentinel some builds write (-2^59) is too. */
    function i64(b, o) { return i32(b, o) * 4294967296 + u32(b, o + 4); }

    /*
     * The transitions, the local time types and the footer. A version 1 file
     * has one 32-bit block; a version 2+ file repeats it with 64-bit times
     * and a footer, and the first block is skipped -- it exists for readers
     * that predate 2005, and it stops at 2038.
     */
    function parseTzif(b) {
        if (b.Length < 44 || b.At(0) !== 0x54 || b.At(1) !== 0x5A || b.At(2) !== 0x69 || b.At(3) !== 0x66)
            return null;
        const version = b.At(4);
        const counts = (o) => ({ isut: u32(b, o + 20), isstd: u32(b, o + 24), leap: u32(b, o + 28),
                                 time: u32(b, o + 32), type: u32(b, o + 36), chars: u32(b, o + 40) });
        let c = counts(0), o = 44, size = 4;

        if (version >= 0x32) {
            o += c.time * 5 + c.type * 6 + c.chars + c.leap * 8 + c.isstd + c.isut;
            if (o + 44 > b.Length)
                return null;
            c = counts(o);
            o += 44;
            size = 8;
        }
        const end = o + c.time * (size + 1) + c.type * 6 + c.chars + c.leap * (size + 4) + c.isstd + c.isut;
        if (c.type === 0 || end > b.Length)
            return null;

        const times = [], index = [], types = [];
        for (let i = 0; i < c.time; i++)
            times.push(size === 8 ? i64(b, o + i * 8) : i32(b, o + i * 4));
        o += c.time * size;
        for (let i = 0; i < c.time; i++)
            index.push(b.At(o + i));
        o += c.time;
        const typeAt = o;
        o += c.type * 6;
        let chars = "";
        for (let i = 0; i < c.chars; i++)
            chars += String.fromCharCode(b.At(o + i));
        o += c.chars + c.leap * (size + 4) + c.isstd + c.isut;
        for (let i = 0; i < c.type; i++) {
            const p = typeAt + i * 6, a = b.At(p + 5), stop = chars.indexOf("\0", a);
            types.push({ off: i32(b, p), dst: b.At(p + 4) === 1,
                         abbr: chars.substring(a, stop < 0 ? chars.length : stop) });
        }
        for (const k of index)
            if (k >= types.length)
                return null;

        let footer = "";
        if (size === 8 && o < b.Length && b.At(o) === 10)
            for (o++; o < b.Length && b.At(o) !== 10; o++)
                footer += String.fromCharCode(b.At(o));
        return { times, index, types, rule: footer ? parsePosix(footer) : null };
    }

    /*
     * A POSIX TZ string: `EST5EDT,M3.2.0,M11.1.0`,
     * `<+1030>-10:30<+11>-11,M10.1.0,M4.1.0`, `<-01>1<+00>,M3.5.0/-1,M10.5.0/0`.
     * The sign is POSIX's -- hours *west* -- and is turned round here. The
     * date forms are `Mm.w.d` (what tzdata writes today), `Jn` (1-365, no
     * February 29th) and `n` (0-365, counting it). Null for a string this
     * cannot read, so the zone falls back to its last stored type.
     */
    function parsePosix(s) {
        let i = 0;
        const digit = (ch) => ch >= "0" && ch <= "9";
        function name() {
            if (s[i] === "<") {
                const j = s.indexOf(">", i);
                if (j < 0) return null;
                const n = s.substring(i + 1, j);
                i = j + 1;
                return n;
            }
            const j = i;
            while (i < s.length && ((s[i] >= "A" && s[i] <= "Z") || (s[i] >= "a" && s[i] <= "z")))
                i++;
            return i > j ? s.substring(j, i) : null;
        }
        function int() {
            const j = i;
            while (i < s.length && digit(s[i])) i++;
            return i > j ? +s.substring(j, i) : NaN;
        }
        function hms() {
            let sign = 1;
            if (s[i] === "+" || s[i] === "-") { if (s[i] === "-") sign = -1; i++; }
            const h = int();
            let m = 0, sec = 0;
            if (s[i] === ":") { i++; m = int(); if (s[i] === ":") { i++; sec = int(); } }
            return sign * (h * 3600 + m * 60 + sec);
        }
        function date() {
            let d;
            if (s[i] === "M") {
                i++; const month = int();
                i++; const week = int();
                i++; const wday = int();
                d = { kind: "M", month, week, wday };
            } else if (s[i] === "J") {
                i++; d = { kind: "J", day: int() };
            } else {
                d = { kind: "n", day: int() };
            }
            d.time = 7200;
            if (s[i] === "/") { i++; d.time = hms(); }
            return d;
        }

        const std = name();
        if (std === null) return null;
        const stdOff = -hms();
        if (!Number.isFinite(stdOff)) return null;
        if (i >= s.length) return { std, stdOff };

        const dst = name();
        if (dst === null) return null;
        let dstOff = stdOff + 3600;
        if (s[i] !== ",") dstOff = -hms();
        if (s[i] !== ",") return null;
        i++;
        const start = date();
        if (s[i] !== ",") return null;
        i++;
        const end = date();
        const read = (d) => d.kind === "M"
            ? Number.isFinite(d.month) && Number.isFinite(d.week) && Number.isFinite(d.wday)
            : Number.isFinite(d.day);
        if (!Number.isFinite(dstOff) || !Number.isFinite(start.time) || !Number.isFinite(end.time) ||
            !read(start) || !read(end))
            return null;
        return { std, stdOff, dst, dstOff, start, end };
    }

    const isLeap = (y) => (y % 4 === 0 && y % 100 !== 0) || y % 400 === 0;

    /* The instant a rule date falls on in `year`, given the offset in force
     * until then: the rule's time is local time *before* the change. */
    function ruleUtc(d, year, offBefore) {
        let day;
        if (d.kind === "M") {
            const first = new Date(Date.UTC(year, d.month - 1, 1)).getUTCDay();
            const last  = new Date(Date.UTC(year, d.month, 0)).getUTCDate();
            day = 1 + (d.wday - first + 7) % 7 + (d.week - 1) * 7;
            while (day > last) day -= 7;               /* week 5 is "the last" */
            return Date.UTC(year, d.month - 1, day) / 1000 + d.time - offBefore;
        }
        /* Jn never counts February 29th; n always does. */
        const n = d.kind === "J" ? d.day - 1 + (isLeap(year) && d.day >= 60 ? 1 : 0) : d.day;
        return Date.UTC(year, 0, 1) / 1000 + n * 86400 + d.time - offBefore;
    }

    const yearOf = (t) => new Date(t * 1000).getUTCFullYear();
    const stdType = (r) => ({ off: r.stdOff, dst: false, abbr: r.std });
    const dstType = (r) => ({ off: r.dstOff, dst: true,  abbr: r.dst });

    /* The rule's changes around `t`, in order: three years of them, so that a
     * change on New Year's Eve in local time -- New Year's Day in UTC, or the
     * other way -- is never on the wrong side of a year boundary. */
    function ruleEvents(r, t) {
        const y = yearOf(t), out = [];
        for (const yy of [y - 1, y, y + 1, y + 2]) {
            out.push({ at: ruleUtc(r.start, yy, r.stdOff), dst: true });
            out.push({ at: ruleUtc(r.end,   yy, r.dstOff), dst: false });
        }
        out.sort((a, b) => a.at - b.at);
        return out;
    }

    function ruleAt(r, t) {
        if (!r.dst) return stdType(r);
        let state = null;
        for (const e of ruleEvents(r, t))
            if (e.at <= t) state = e.dst;
        return state ? dstType(r) : stdType(r);
    }

    /* The local time type in force at `t` seconds. Before the first stored
     * transition it is type 0, RFC 8536 3.2; after the last, the footer. */
    function typeAt(z, t) {
        const n = z.times.length;
        if (n === 0) return z.rule ? ruleAt(z.rule, t) : z.types[0];
        if (t < z.times[0]) return z.types[0];
        if (t >= z.times[n - 1] && z.rule) return ruleAt(z.rule, t);
        let lo = 0, hi = n - 1;
        while (lo < hi) {
            const m = (lo + hi + 1) >> 1;
            if (z.times[m] <= t) lo = m; else hi = m - 1;
        }
        return z.types[z.index[lo]];
    }

    /*
     * The first instant after `t` at which the offset changes, or null.
     *
     * **The offset, not the abbreviation**: Grand Turk went from EDT to AST
     * in 2015 at -04:00 both sides, and no clock moved. The stored
     * transitions are tried first; the footer only governs after the last of
     * them, so it is asked from there -- asking it from `t` instead invents a
     * change in a year the file already describes, which is what a slim file
     * (one that stores nothing the footer can say) made visible.
     */
    function nextChange(z, t) {
        const now = typeAt(z, t).off, n = z.times.length;
        let lo = 0, hi = n;
        while (lo < hi) {
            const m = (lo + hi) >> 1;
            if (z.times[m] > t) hi = m; else lo = m + 1;
        }
        for (let i = lo; i < n; i++)
            if (typeAt(z, z.times[i]).off !== now)
                return z.times[i];

        const r = z.rule;
        if (!r || !r.dst) return null;
        const from = n > 0 ? Math.max(t, z.times[n - 1]) : t;
        for (const e of ruleEvents(r, from))
            if (e.at > from && ruleAt(r, e.at).off !== ruleAt(r, e.at - 1).off)
                return e.at;
        return null;
    }

    function load(who, id) {
        checkId(who, id);
        const dir  = directory(who);
        const path = Path.Join(dir, id);
        let z = zones.get(path);
        if (z) return z;

        if (!File.Exists(path) || File.IsDir(path))
            throw new TypeError(who + ": \"" + id + "\" is not a time zone this machine knows");
        z = parseTzif(File.LoadBytes(path));
        if (!z)
            throw new Error(who + ": \"" + id + "\" is not a TZif file -- the database at " + dir +
                            " may be damaged");
        zones.set(path, z);
        return z;
    }

    /* An instant as whole seconds: a valid `Date`, or a finite number of
     * milliseconds. */
    function seconds(who, when) {
        let ms = NaN;
        if (when instanceof Date) ms = when.getTime();
        else if (typeof when === "number") ms = when;
        if (!Number.isFinite(ms))
            throw new TypeError(who + ": " + String(when) + " is not an instant -- a Date, " +
                                "or milliseconds since 1970");
        return Math.floor(ms / 1000);
    }

    const two = (n) => (n < 10 ? "0" : "") + n;

    /* The wall clock `t` reads at offset `off`, as a Day and a Time. */
    function wall(who, t, off) {
        const d = new Date((t + off) * 1000), y = d.getUTCFullYear();
        if (y < 1 || y > 9999)
            throw new RangeError(who + ": the year " + y + " is outside the calendar a Day holds");
        return {
            day:  String(y).padStart(4, "0") + "-" + two(d.getUTCMonth() + 1) + "-" + two(d.getUTCDate()),
            time: two(d.getUTCHours()) + ":" + two(d.getUTCMinutes()) + ":" + two(d.getUTCSeconds()),
        };
    }

    const reading = (type) => ({ Offset: type.off / 60, Abbreviation: type.abbr, Dst: type.dst });

    /* ---- the tables: which zones are places, and where ---------------- */

    /* ISO 6709 as the tables write it: +DDMM[SS]+DDDMM[SS], no separator. */
    function coordinate(text, degreeDigits) {
        const sign = text[0] === "-" ? -1 : 1, digits = text.substring(1);
        const deg = +digits.substring(0, degreeDigits);
        const min = +digits.substring(degreeDigits, degreeDigits + 2);
        const sec = digits.length > degreeDigits + 2 ? +digits.substring(degreeDigits + 2) : 0;
        return sign * (deg + min / 60 + sec / 3600);
    }

    function rows(dir, name) {
        const path = Path.Join(dir, name);
        if (!File.Exists(path)) return [];
        return File.Load(path).split("\n")
            .filter((l) => l.length > 0 && l[0] !== "#")
            .map((l) => l.split("\t"));
    }

    /*
     * zone.tab names one country per zone and is the table every zone has a
     * row in; zone1970.tab is the maintained one, and it leaves out the zones
     * that have agreed with another since 1970 (Europe/Vatican, Africa/Accra),
     * which a person still looks for by their own city. So both, zone.tab
     * first. iso3166.tab spells the codes out, in English: a name to search
     * by, not one to show translated. tzdata.zi's `L` lines are the links --
     * America/Buenos_Aires to America/Argentina/Buenos_Aires.
     */
    function loadTables(dir) {
        if (tables && tablesDir === dir) return tables;
        const countries = new Map(), places = new Map(), links = new Map();

        for (const r of rows(dir, "iso3166.tab"))
            if (r.length >= 2) countries.set(r[0], r[1].trim());

        for (const file of ["zone.tab", "zone1970.tab"])
            for (const r of rows(dir, file)) {
                if (r.length < 3) continue;
                const id = r[2].trim();
                if (places.has(id)) continue;
                const at = r[1], cut = Math.max(at.lastIndexOf("+"), at.lastIndexOf("-"));
                const code = r[0].split(",")[0];
                places.set(id, {
                    Id: id,
                    Country: code,
                    CountryName: (countries.get(code) || ""),
                    Latitude: coordinate(at.substring(0, cut), 2),
                    Longitude: coordinate(at.substring(cut), 3),
                    Comment: r.length > 3 ? r[3].trim() : "",
                });
            }

        const zi = Path.Join(dir, "tzdata.zi");
        if (File.Exists(zi))
            for (const l of File.Load(zi).split("\n"))
                if (l.startsWith("L ")) {
                    const p = l.split(" ");
                    if (p.length >= 3) links.set(p[2], p[1]);
                }

        tables = { places, links };
        tablesDir = dir;
        return tables;
    }

    return {
        load, seconds, wall, reading, typeAt, nextChange, checkId, directory, loadTables,
    };
})();

/**
 * every zone that is a place a person picks -- the rows of `zone.tab` and
 * `zone1970.tab`, about four hundred, sorted. `UTC` and the `Etc/` zones are
 * not places and are not in it, though `At` and the rest take them
 * @returns {string[]}
 */
Zone.List = function () {
    const t = zoneReader.loadTables(zoneReader.directory("Zone.List"));
    const out = [];
    for (const id of t.places.keys()) out.push(id);
    return out.sort();
};

/**
 * where a zone is: `{ Id, Country, CountryName, Latitude, Longitude, Comment }`
 * -- the ISO 3166 code and its English name, the principal city's position in
 * degrees (north and east positive) and the table's note on what the zone
 * covers. A retired name (`America/Buenos_Aires`) answers for the zone it
 * links to, under that zone's `Id`. `null` for a zone that is no place
 * (`UTC`); a refusal for one the machine does not have
 * @returns {{ Id, Country, CountryName, Latitude, Longitude, Comment }}
 */
Zone.Info = function (id) {
    zoneReader.load("Zone.Info", id);
    const t = zoneReader.loadTables(zoneReader.directory("Zone.Info"));
    let name = id;
    for (let hops = 0; hops < 8 && !t.places.has(name) && t.links.has(name); hops++)
        name = t.links.get(name);
    const p = t.places.get(name);
    return p ? { Id: p.Id, Country: p.Country, CountryName: p.CountryName,
                 Latitude: p.Latitude, Longitude: p.Longitude, Comment: p.Comment } : null;
};

/**
 * what the clock in `id` is doing at the instant `when` (a `Date`, or
 * milliseconds): `{ Offset, Abbreviation, Dst }` -- the offset in **minutes
 * east of Greenwich** (Buenos Aires `-180`, Kathmandu `345`), the abbreviation
 * the database gives (`"JST"`, or `"-03"` where there is none in use), and
 * whether it is daylight saving time
 * @returns {{ Offset, Abbreviation, Dst }}
 */
Zone.At = function (id, when) {
    const z = zoneReader.load("Zone.At", id);
    return zoneReader.reading(zoneReader.typeAt(z, zoneReader.seconds("Zone.At", when)));
};

/**
 * the next time the clocks in `id` move after `when`: `{ When, Before, After }`,
 * a `Date` and the two readings `At` gives either side of it -- so "clocks go
 * back an hour, EDT to EST" is `Before` and `After`. Only a change of
 * **offset** counts: a new abbreviation at the same offset moves no clock.
 * `null` for a zone that does not change
 * @returns {{ When, Before, After }}
 */
Zone.Next = function (id, when) {
    const z = zoneReader.load("Zone.Next", id);
    const at = zoneReader.nextChange(z, zoneReader.seconds("Zone.Next", when));
    if (at === null) return null;
    return {
        When: new Date(at * 1000),
        Before: zoneReader.reading(zoneReader.typeAt(z, at - 1)),
        After: zoneReader.reading(zoneReader.typeAt(z, at)),
    };
};

/**
 * the date it is in `id` at the instant `when`, as a [`Day`](docs/llm/library.md#day)
 * (`"YYYY-MM-DD"`) -- what `Locale.Date` writes in the reader's language
 * @returns {string}
 */
Zone.Day = function (id, when) {
    const z = zoneReader.load("Zone.Day", id), t = zoneReader.seconds("Zone.Day", when);
    return zoneReader.wall("Zone.Day", t, zoneReader.typeAt(z, t).off).day;
};

/**
 * the time of day it is in `id` at the instant `when`, as a
 * [`Time`](docs/llm/library.md#time) with seconds (`"21:03:58"`), the way
 * `Time.Now` answers
 * @returns {string}
 */
Zone.Time = function (id, when) {
    const z = zoneReader.load("Zone.Time", id), t = zoneReader.seconds("Zone.Time", when);
    return zoneReader.wall("Zone.Time", t, zoneReader.typeAt(z, t).off).time;
};

/**
 * the instant at which the clock in `id` reads `day` and `time`
 * (`"YYYY-MM-DD"`, `"HH:MM"` or `"HH:MM:SS"`, midnight when left out), as a
 * `Date`. Twice a year a reading is ambiguous and once it does not exist:
 * **an hour that happens twice is the first of them, and one the clocks
 * skipped is moved forward by the gap** (02:30 on the morning New York springs
 * forward is 03:30 EDT) -- the rule Temporal calls `"compatible"`
 * @returns {Date}
 */
Zone.Instant = function (id, day, time = "00:00") {
    const who = "Zone.Instant";
    const z = zoneReader.load(who, id);
    let days, secs;
    try { days = Day.Between("1970-01-01", day); }
    catch (e) { throw new TypeError(who + ": " + String(day) + " is not a date -- YYYY-MM-DD"); }
    try { secs = Time.Seconds(time); }
    catch (e) { throw new TypeError(who + ": " + String(time) + " is not a time -- HH:MM or HH:MM:SS"); }

    const local = days * 86400 + secs;
    const before = zoneReader.typeAt(z, local - 86400).off;
    const after  = zoneReader.typeAt(z, local + 86400).off;
    let best = null;
    for (const off of [before, after, zoneReader.typeAt(z, local - before).off,
                       zoneReader.typeAt(z, local - after).off]) {
        const u = local - off;
        if (zoneReader.typeAt(z, u).off === off && (best === null || u < best))
            best = u;
    }
    return new Date((best === null ? local - before : best) * 1000);
};

/* ------------------------------------------------------------------------
 * UndoStack -- what Edit > Undo takes back.
 *
 * Every editor an application writes -- a drawing, a board of cards, a sheet --
 * needs the same twenty lines, and gets three of them wrong: a redo list that
 * survives a new edit, a step whose undo threw and left half of itself on the
 * list, and "modified" worked out by comparing against a copy of the document.
 * The IDE keeps its own for the designer; this is the same idea for everyone.
 *
 *   const undo = new UndoStack();
 *   undo.Do("Move card", () => card.Move(x, y), () => card.Move(oldX, oldY));
 *   undo.Undo();                 // and Redo()
 *   undo.Group("Paste", () => { ...several Do... });   // one step
 *
 * **A step is two functions, not a snapshot.** A snapshot of the whole
 * document per edit is what the designer pays for, and it costs the size of
 * the document every time; a pair costs what the edit costs.
 *
 * **Undo is honest about failure.** A step whose function throws stays where
 * it was, so the list never says something happened that did not.
 * ---------------------------------------------------------------------- */

GLOBAL.UndoStack = class UndoStack {

    #done    = [];
    #undone  = [];
    #group   = null;      /* the step being gathered by `Group`, or null */
    #limit   = 100;
    #cleanAt = 0;         /* how many steps were done at `MarkClean`; -1: gone */
    #busy    = false;
    #change  = null;

    /** @param {number} [limit] how many steps it keeps, `0` for no limit; default `100` */
    constructor(limit) {
        if (limit !== undefined) this.Limit = limit;
    }

    /** whether there is a step to take back */
    get CanUndo() { return this.#done.length > 0; }
    /** whether there is a step to do again */
    get CanRedo() { return this.#undone.length > 0; }
    /** the text of the step `Undo` takes back, or `""` -- for a menu's "Undo Move card" */
    get UndoText() { return this.#done.length ? this.#done[this.#done.length - 1].text : ""; }
    /** the text of the step `Redo` does again, or `""` */
    get RedoText() { return this.#undone.length ? this.#undone[this.#undone.length - 1].text : ""; }

    /** whether what is done now differs from what it was at `MarkClean` -- the asterisk in a title bar */
    get Modified() { return this.#cleanAt !== this.#done.length; }

    /** how many steps it keeps, the oldest going first; `0` for no limit. Default `100` */
    get Limit() { return this.#limit; }
    set Limit(n) {
        if (typeof n !== "number" || !Number.isInteger(n) || n < 0)
            throw new RangeError(`UndoStack.Limit: expected a whole number of steps, 0 or more, got ${n}`);
        this.#limit = n;
        this.#trim();
    }

    /** assign `() => …`, called after every change to what can be undone or redone; `null` takes it off */
    get OnChange() { return this.#change; }
    set OnChange(fn) {
        if (fn !== null && typeof fn !== "function")
            throw new TypeError("UndoStack.OnChange: expected a function, or null");
        this.#change = fn;
    }

    /**
     * runs `redo` and records the step, so `Undo` runs `undo`. If `redo` throws,
     * nothing is recorded and the error goes on. Answers the stack
     * @param {string} text what the step is called
     * @param {function} redo
     * @param {function} undo
     */
    Do(text, redo, undo) {
        this.#check("Do", text, redo, undo);
        this.#busy = true;
        try { redo(); } finally { this.#busy = false; }
        this.#record({ text, redo, undo });
        return this;
    }

    /**
     * records a step that **has already happened** -- text typed, a drag that
     * ended -- without running it. Answers the stack
     * @param {string} text
     * @param {function} redo
     * @param {function} undo
     */
    Add(text, redo, undo) {
        this.#check("Add", text, redo, undo);
        this.#record({ text, redo, undo });
        return this;
    }

    /**
     * runs `fn`, and every `Do` and `Add` inside it becomes **one** step called
     * `text`, undone last-first. A group inside a group joins the outer one.
     * If `fn` throws, what it had done is taken back and the error goes on
     * @param {string} text
     * @param {function} fn
     */
    Group(text, fn) {
        if (typeof text !== "string")
            throw new TypeError("UndoStack.Group(text, fn): text is what the step is called");
        if (typeof fn !== "function")
            throw new TypeError("UndoStack.Group(text, fn): fn is a function");
        if (this.#group) { fn(); return this; }

        const parts = [];
        this.#group = parts;
        try {
            fn();
        } catch (e) {
            this.#group = null;
            for (let i = parts.length - 1; i >= 0; i--) parts[i].undo();
            throw e;
        }
        this.#group = null;
        if (parts.length)
            this.#record({ text,
                           redo: () => { for (const p of parts) p.redo(); },
                           undo: () => { for (let i = parts.length - 1; i >= 0; i--) parts[i].undo(); } });
        return this;
    }

    /** takes the last step back; `false` when there was none */
    Undo() {
        if (this.#busy) throw new Error("UndoStack.Undo: called from inside a step");
        if (!this.#done.length) return false;
        const step = this.#done[this.#done.length - 1];
        this.#busy = true;
        try { step.undo(); } finally { this.#busy = false; }
        this.#undone.push(this.#done.pop());
        this.#changed();
        return true;
    }

    /** does again the last step taken back; `false` when there was none */
    Redo() {
        if (this.#busy) throw new Error("UndoStack.Redo: called from inside a step");
        if (!this.#undone.length) return false;
        const step = this.#undone[this.#undone.length - 1];
        this.#busy = true;
        try { step.redo(); } finally { this.#busy = false; }
        this.#done.push(this.#undone.pop());
        this.#changed();
        return true;
    }

    /** forgets every step, both ways; what is done now counts as clean */
    Clear() {
        this.#done    = [];
        this.#undone  = [];
        this.#cleanAt = 0;
        this.#changed();
    }

    /** what is done now is what was saved: `Modified` reads `false` until the next step, an `Undo` or a `Redo` */
    MarkClean() {
        this.#cleanAt = this.#done.length;
        this.#changed();
    }

    #check(verb, text, redo, undo) {
        if (this.#busy)
            throw new Error(`UndoStack.${verb}: called from inside a step, which would record the undo itself`);
        if (typeof text !== "string")
            throw new TypeError(`UndoStack.${verb}(text, redo, undo): text is what the step is called`);
        if (typeof redo !== "function" || typeof undo !== "function")
            throw new TypeError(`UndoStack.${verb}(text, redo, undo): redo and undo are functions`);
    }

    #record(step) {
        if (this.#group) { this.#group.push(step); return; }
        this.#done.push(step);
        /* A new step after an undo is a new future: what was undone cannot be
         * redone over it, and a clean point that was among it is gone. */
        if (this.#cleanAt > this.#done.length - 1 && this.#undone.length) this.#cleanAt = -1;
        this.#undone = [];
        this.#trim();
        this.#changed();
    }

    #trim() {
        if (!this.#limit) return;
        const over = this.#done.length - this.#limit;
        if (over <= 0) return;
        this.#done.splice(0, over);
        this.#cleanAt = this.#cleanAt >= over ? this.#cleanAt - over : -1;
    }

    #changed() {
        if (this.#change) this.#change();
    }
};

/* ------------------------------------------------------------------------
 * Test -- what `bintana test` runs.
 *
 * A project's tests live in `tests/`, one class per file named like it,
 * extending this:
 *
 *   class InvoiceTest extends Test {
 *       testTotal()  { this.Eq(new Invoice([10, 5]).Total, 15); }
 *       testRefuse() { this.Throws(() => new Invoice([-1])); }
 *   }
 *
 * `bintana test <project>` loads the project's sources, then every
 * `tests/*Test.js`, and calls each method whose name starts with `test`, in the
 * order written, on a new instance -- `Setup()` before, `Teardown()` after.
 * The run ends `0` when every test passed and `1` when one did not, which is
 * what CI reads; `--json` writes a line per test, which is what the IDE reads.
 *
 * **A test fails alone.** An assertion throws, and so may the code under test;
 * either way that test is marked and the next one runs. An error nobody caught
 * in a callback while a test is running -- a `Timer`, an `Http` answer -- is
 * that test's too, through `Application.OnError`, which the run holds for its
 * length.
 *
 * **Waiting is counted, never assumed.** `Until(cond, then)` asks `cond` every
 * 10 ms and runs `then` when it holds; a test is over when its last wait is.
 * One that never holds fails the test by name -- a smaller total with nothing
 * red is the failure a suite cannot afford, and `tests/widgets`' own `until`
 * says why at length.
 *
 * The folder is fixed: a normal run never loads `tests/`, with or without a
 * `sources` list, and the IDE's check knows it.
 * ---------------------------------------------------------------------- */

/* The test that is running, so an uncaught error and a wait know whose they
 * are. Module-level because there is one run per process. */
let testCurrent = null;

class TestFailure extends Error {
    constructor(message) { super(message); this.name = "TestFailure"; }
}

/* How a value reads in a failure message: what was got, against what was
 * wanted. JSON for data, so `[1,2]` against `[1,3]` says which. */
function testShow(v) {
    if (typeof v === "string") return JSON.stringify(v);
    if (v === undefined) return "undefined";
    if (typeof v === "function") return `function ${v.name || ""}`.trim();
    try { return JSON.stringify(v); } catch (e) { return String(v); }
}

function testPlain(v) {
    const proto = prototypeOf(v);
    return proto === objectProto || proto === null;
}

/* The value type whose text is its value.  The test is by class and not by
 * "has a toString": every class inherits one, and `String(pair)` is
 * `[object Object]` for every instance -- two different pairs would then be
 * the same value, which is the one false green a test framework cannot have.
 * A class of the project's own is compared by identity. */
function testTextValue(v) {
    return GLOBAL.Decimal && typeof GLOBAL.Decimal === "function" &&
           v instanceof GLOBAL.Decimal;
}

function testSame(a, b) {
    if (a === b) return true;
    if (a === null || b === null || typeof a !== "object" || typeof b !== "object")
        return Number.isNaN(a) && Number.isNaN(b);
    if (a instanceof Date && b instanceof Date)
        return a.getTime() === b.getTime();
    if (a.constructor === b.constructor && testTextValue(a) && testTextValue(b))
        return String(a) === String(b);       /* a Decimal: its text */
    if ((Array.isArray(a) && Array.isArray(b)) ||
        (testPlain(a) && testPlain(b))) {
        try { return JSON.stringify(a) === JSON.stringify(b); }
        catch (e) { return false; }
    }
    return false;
}

GLOBAL.Test = class Test {

    /** runs before each test method, on the instance it runs on; override it */
    Setup() {}

    /** runs after each test method, passed or not; override it */
    Teardown() {}

    /**
     * fails the test unless `got` equals `want` -- the same value, or for
     * arrays and plain objects the same JSON, a `Date` with the same instant,
     * or a `Decimal` with the same text (a `Day` is already a string, so it
     * compares as one). A class of the project's own is compared by identity.
     * `what` names the check in the message
     * @param {*} got
     * @param {*} want
     * @param {string} [what]
     */
    Eq(got, want, what) {
        if (!testSame(got, want))
            this.Fail(`${what ? `${what}: ` : ""}expected ${testShow(want)}, got ${testShow(got)}`);
    }

    /**
     * fails the test unless `cond` is true
     * @param {boolean} cond
     * @param {string} [what]
     */
    Check(cond, what) {
        if (cond !== true) this.Fail(what || `expected true, got ${testShow(cond)}`);
    }

    /**
     * fails the test unless `fn` throws, and answers what it threw -- so the
     * message can be checked too
     * @param {function} fn
     * @param {string} [what]
     */
    Throws(fn, what) {
        try {
            fn();
        } catch (e) {
            if (e instanceof TestFailure) throw e;
            return e;
        }
        this.Fail(what || "expected a throw, none happened");
    }

    /** fails the test now, with that message */
    Fail(message) {
        throw new TestFailure(String(message));
    }

    /**
     * waits: asks `cond` every 10 ms and runs `callback` once it holds. The test
     * is not over until it has; if it never holds within `ms` (default
     * `5000`) the test fails, saying `what`
     * @options Ms, What
     * @param {function} cond
     * @param {function} callback
     * @param {{Ms?: number, What?: string}} [options]
     */
    Until(cond, callback, options = undefined) {
        __bta_refuse(options, "Test", "Until");
        const run = testCurrent;
        if (!run) throw new Error("Test.Until: called outside a running test");
        const opts  = options || {};
        const limit = opts.Ms === undefined ? 5000 : opts.Ms;
        const from  = monotonicNow();
        /* Where the wait was asked for, so a wait that never holds points at
         * its own line and not at the timer that gave up on it. */
        const where = new Error().stack;
        run.waits++;
        const step = () => {
            if (run.over) return;
            let held = false;
            try { held = !!cond(); } catch (e) { run.fail(e); return run.waited(); }
            if (!held && monotonicNow() - from < limit) { Timer.After(10, step); return; }
            if (!held) {
                const e = new TestFailure(`${opts.What || "Until"}: never became true in ${limit} ms`);
                e.stack = where;
                run.fail(e);
                return run.waited();
            }
            try { callback(); } catch (e) { run.fail(e); }
            run.waited();
        };
        Timer.After(0, step);
    }
};

/* Where in the test's own file an error was raised: the first frame of the
 * stack that is in it. */
function testLine(e, file) {
    const stack = String((e && e.stack) || "");
    for (const line of stack.split("\n")) {
        const at = line.lastIndexOf(file);
        if (at < 0) continue;
        const m = new Regex(/:(\d+)(?::\d+)?\)?\s*$/).Match(line.slice(at + file.length));
        if (m) return Number(m.Group(1));
    }
    return 0;
}

/* The test methods of a class, in the order written, a base class's after the
 * class's own -- and each name once, so an override runs once. */
function testMethods(klass) {
    const out  = [];
    const seen = new Set();
    for (let p = klass.prototype; p && p !== Test.prototype && p !== objectProto; p = prototypeOf(p)) {
        for (const name of ownNames(p)) {
            if (seen.has(name)) continue;
            seen.add(name);
            const d = ownDescriptor(p, name);
            if (new Regex(/^test/).IsMatch(name) && d && typeof d.value === "function") out.push(name);
        }
    }
    return out;
}

/*
 * The run: called by the runtime with the classes it found, never by a project.
 * A name in the prelude that C looks up, as `showError` is.
 */
function runTests(found, filter, json) {
    const queue  = [];
    let passed   = 0, failed = 0;
    const say    = (o) => Console.WriteLine(JSON.stringify(o));
    /* `Path.Relative`, not a slice: it writes `/` on every platform, which is
     * what the IDE keys its tree by -- the slice kept Windows' `\` and the IDE
     * threw on `tests\InvoiceTest.js` (2026-11-12). */
    const rel    = (f) => Path.Within(f, Application.Directory)
                         ? Path.Relative(f, Application.Directory) : f;

    for (const t of found) {
        if (!t.Class) {
            if (filter && !t.Name.includes(filter)) continue;
            failed++;
            if (json) say({ Event: "Test", Class: t.Name, Name: "", Ok: false, File: rel(t.File),
                            Line: 0, Ms: 0, Message: t.Error });
            else Console.WriteLine(`  FAIL  ${t.Name}: ${t.Error}`);
            continue;
        }
        for (const name of testMethods(t.Class)) {
            const full = `${t.Name}.${name}`;
            if (!filter || full.includes(filter)) queue.push({ ...t, Method: name, Full: full });
        }
    }

    const was = Application.OnError;
    Application.OnError = (message, stack) => {
        if (testCurrent) testCurrent.fail({ message, stack });
        else Console.WriteLine(`uncaught: ${message}`);
    };

    const finish = () => {
        Application.OnError = was;
        if (json) say({ Event: "Done", Passed: passed, Failed: failed });
        else Console.WriteLine(`tests: ${passed} passed, ${failed} failed`);
        Application.Quit(failed ? 1 : 0);
    };

    const next = () => {
        const t = queue.shift();
        if (!t) return finish();

        const run = {
            waits: 0, over: false, error: null, from: monotonicNow(),
            fail(e) { if (!this.error) this.error = e; },
            waited() { this.waits--; if (this.waits === 0) done(); },
        };
        let instance = null;
        let ended = false;
        const done = () => {
            if (ended) return;
            ended = true;
            try { if (instance) instance.Teardown(); } catch (e) { run.fail(e); }
            run.over = true;
            testCurrent = null;

            const ms  = Math.round(monotonicNow() - run.from);
            const e   = run.error;
            const msg = e ? String(e.message || e) : "";
            const line = e ? testLine(e, t.File) : 0;
            if (e) failed++; else passed++;
            if (json) {
                say({ Event: "Test", Class: t.Name, Name: t.Method, Ok: !e, File: rel(t.File),
                      Line: line, Ms: ms, Message: msg });
            } else if (e) {
                Console.WriteLine(`  FAIL  ${t.Full}: ${msg}${line ? ` (${rel(t.File)}:${line})` : ""}`);
            } else {
                Console.WriteLine(`  ok    ${t.Full} (${ms} ms)`);
            }
            Timer.After(0, next);
        };

        testCurrent = run;
        try {
            instance = new t.Class();
            instance.Setup();
            instance[t.Method]();
        } catch (e) {
            run.fail(e);
        }
        if (run.waits === 0) done();
    };

    next();
}

/* ------------------------------------------------------------------------
 * Network.Probe -- finding a captive portal by asking, the way NetworkManager,
 * Android, Apple and Windows do.
 *
 * `Network.Connectivity` can say `"Portal"` only through NetworkManager with
 * its connectivity check on (docs/plans/network-plan.md, stage 0): netlink,
 * Windows and macOS cannot say it at all, and NM with the check off reports
 * FULL. This is the check itself, as a verb: a plain-HTTP request to a URL
 * that answers `204 No Content` and nothing else. A portal answers it with a
 * redirect to its sign-in page, or with that page; the internet answers 204.
 *
 * **A verb the program calls, never something done behind its back**: it
 * costs a request and it asks a third party. Google's `generate_204` is the
 * default because it answered fastest from the machine it was measured on;
 * `Url` takes any other endpoint that answers 204
 * (`http://connectivity-check.ubuntu.com/`, for one). Plain HTTP on purpose:
 * a portal cannot intercept HTTPS without breaking it, which is the point.
 * ---------------------------------------------------------------------- */
const PROBE_URL = "http://connectivitycheck.gstatic.com/generate_204";

/* A `Task` worker runs this file too and has no `Network` -- nor `Http` --
 * so the verb is put on it only where it exists. */
if (typeof Network !== "undefined") {

/**
 * asks whether the internet answers or a captive portal does instead, and
 * calls `callback({ Connectivity, Url, Why })`: `"Full"` (it answered 204),
 * `"Portal"` with `Url` the sign-in page (a redirect, or another page in its
 * place), `"Limited"` (an error status where the internet would have said
 * 204) or `"None"` with `Why` the `Http` error kind (`Dns`, `Timeout`,
 * `Refused`…). A plain-HTTP request to `Url` (default Google's
 * `generate_204`), which must answer `204`; `Timeout` in ms, default `5000`.
 * Needs `Http`. The options come before the callback, as everywhere
 * @options Url, Timeout
 * @param {{Url?: string, Timeout?: number}} [options]
 * @param {function} callback
 */
Network.Probe = function (options = undefined, callback) {
    /* `Probe(callback)` alone, or `Probe(options, callback)`. The old order --
     * the callback first -- was this verb's alone, and is refused by name. */
    if (callback === undefined && typeof options === "function") {
        callback = options;
        options  = undefined;
    } else if (typeof options === "function" && typeof callback !== "function") {
        throw new TypeError("Network.Probe([options], callback): the options come before the callback");
    }
    if (typeof callback !== "function")
        throw new TypeError("Network.Probe([options], callback): callback is a function");
    const opts = options === undefined ? {} : options;
    if (opts === null || typeof opts !== "object")
        throw new TypeError("Network.Probe: options is an object, { Url, Timeout }");
    for (const k of ownKeys(opts))
        if (k !== "Url" && k !== "Timeout")
            throw new TypeError(`Network.Probe: no option called '${k}'; there are Url and Timeout`);
    const url     = opts.Url === undefined ? PROBE_URL : opts.Url;
    const timeout = opts.Timeout === undefined ? 5000 : opts.Timeout;
    if (typeof url !== "string" || !new Regex(/^http:\/\//).IsMatch(url))
        throw new TypeError("Network.Probe: Url is a plain http:// address that answers 204 -- a portal cannot answer https");
    if (typeof timeout !== "number" || !(timeout >= 1))
        throw new RangeError("Network.Probe: Timeout is milliseconds, 1 or more");

    /* Its own client, because the one thing it must not do is follow the
     * redirect: the redirect is the answer. */
    const client = Http.Client({ FollowRedirects: false, Timeout: timeout });
    client.Get(url, {}, (r) => {
        if (r.Status === 204)
            return callback({ Connectivity: "Full", Url: "", Why: "" });
        if (r.Status >= 300 && r.Status < 400)
            return callback({ Connectivity: "Portal", Url: (r.Headers && r.Headers.location) || url, Why: "" });
        if (r.Status >= 200 && r.Status < 300)
            return callback({ Connectivity: "Portal", Url: url, Why: "" });
        callback({ Connectivity: "Limited", Url: "", Why: `HTTP ${r.Status}` });
    }, (e) => {
        callback({ Connectivity: "None", Url: "", Why: e.Kind || "Error" });
    });
};

}

/* ------------------------------------------------------------------------
 * Dictionary -- what a bag of data holds.
 *
 * `Object.keys` is the only member of the curated surface that reads like the
 * language underneath rather than like this one, and it is static for a reason
 * that has nothing to do with taste: **in JavaScript a dictionary and an object
 * are the same thing**, so the keys of the data and the names of the methods
 * share one namespace.  A `Keys` method would be inherited by every object in
 * the program and would collide with a bag that has an entry called `Keys` --
 * which is why Lua answers with `pairs(t)`, Perl with `keys %h`, and Clojure
 * with `(keys m)`.  Every language in which the dictionary *is* the general
 * object arrived at a function rather than a method.  The name is the only part
 * that was ours to choose.
 *
 * So: a module, the way Elixir's `Map.keys/1` and Tcl's `dict keys` are one.
 * `Dictionary` next to `Directory` is .NET's own arrangement -- it ships
 * `System.IO.Directory` and `System.Collections.Generic.Dictionary`, both in
 * view at once, and nobody has ever confused them.
 *
 * **The rule is that `for...in` recites and this counts.**  Reciting needs no
 * intermediary and allocates nothing, and it is what a `.form`'s properties are
 * applied with.  `Object.keys` was only ever written when an *array* was next:
 * a `.sort()`, a `.filter()`, a `.length`, a `new Set`.  Those are what this is
 * for, and `for (const key of Dictionary.Keys(o))` says the same thing twice.
 *
 * It answers about what an object **holds**, which is not what its class
 * declares.  A `Record`'s fields live in a private bag behind accessors on the
 * prototype, so a record holds nothing and answers `PropertyNames()`; the same
 * is true of a control.  That is the distinction a `.form` already makes between
 * `properties` -- held -- and `PropertyNames()` -- declared.
 *
 * Absent is empty, because `for...in` over nothing is already zero turns and
 * `Object.keys(null)` is a `TypeError`.  That asymmetry is where every
 * `Object.keys(node.properties || {})` in this repository came from, and it is
 * the ceremony this ends.  A number or a text, on the other hand, is refused:
 * `Object.keys("hola")` quietly answers `["0","1","2","3"]`, and a dictionary
 * that agreed to that would be wrong further downstream than here.
 *
 * One thing it cannot fix, so it is said out loud: a key that looks like a whole
 * number is not kept where it was put.  `{"10": …, "2": …, "Text": …}` recites
 * as `2, 10, Text` -- integer-like keys sort numerically and come first -- and
 * that happens in the object model, before anything here looks: `JSON.parse`
 * already hands the keys over moved.  When the keys are numbers the dictionary
 * is not the place, and `Map` is.
 * ---------------------------------------------------------------------- */

/*
 * The bag, or `null` for one that is not there -- and a complaint for something
 * that was never a bag at all, naming what it got, as every setter here does.
 *
 * A function passes: a class is an object that holds properties like any other,
 * and the IDE's completion asks exactly that of `File` and of `Timer`.
 */
function dictionaryBag(bag, verb) {
    if (bag === null || bag === undefined) return null;

    if (typeof bag !== "object" && typeof bag !== "function") {
        throw new TypeError(`Dictionary.${verb}: a dictionary is an object, got ` +
                            `${typeof bag} (${JSON.stringify(bag)})`);
    }
    return bag;
}

GLOBAL.Dictionary = {

    /**
     * the keys
     * @returns {string[]}
     */
    Keys(bag) {
        const held = dictionaryBag(bag, "Keys");
        return held ? ownKeys(held) : [];
    },

    /**
     * the values
     * @returns {any[]}
     */
    Values(bag) {
        const held = dictionaryBag(bag, "Values");
        return held ? ownKeys(held).map((key) => held[key]) : [];
    },

    /*
     * The pairs, each with its halves named -- `{ Key, Value }` and not
     * `[key, value]`.
     *
     * Which is what .NET's `KeyValuePair`, Java's `Map.Entry` and Smalltalk's
     * `Association` all are, and what this runtime already does everywhere it
     * hands back more than one thing: `File.Info`, `Bounds()`, `Source.Check`.
     * The cost is that it does not destructure, and it is paid in exactly one
     * place in this repository.
     */
    /**
     * `[{ Key, Value }, …]`
     * @returns {{ Key, Value }[]}
     */
    Entries(bag) {
        const held = dictionaryBag(bag, "Entries");
        if (!held) return [];
        return ownKeys(held).map((key) => ({ Key: key, Value: held[key] }));
    },

    /**
     * how many keys
     * @returns {number}
     */
    Count(bag) {
        const held = dictionaryBag(bag, "Count");
        return held ? ownKeys(held).length : 0;
    },

    /*
     * Own keys only, which `key in bag` is not: `"toString" in {}` is true, and
     * a dictionary that answered that about a bag nobody put a `toString` in
     * would be answering about the prototype instead of about the data.
     */
    /**
     * whether that key is there
     * @returns {boolean}
     */
    Has(bag, key) {
        const held = dictionaryBag(bag, "Has");
        return held ? hasOwn.call(held, key) : false;
    },

    /*
     * The reading half of `Has`. `bag[key]` with a key that came from outside
     * -- a column name, a word typed, a key in a file -- answers what every
     * object inherits for the names `Object.prototype` has: `bag["constructor"]`
     * is a function, and a lookup table read that way hands it to whatever
     * expected a value. Asked of the second audit (2026-12-02) as a
     * null-prototype `Dictionary.New()`, which would have guarded only the
     * bags made with it and none that `JSON.parse` or a `.form` hands over.
     */
    /**
     * the value the bag itself holds under `key`, or `undefined` -- never one
     * every object inherits (`bag["constructor"]`)
     * @returns {any}
     */
    Get(bag, key) {
        const held = dictionaryBag(bag, "Get");
        return held && hasOwn.call(held, key) ? held[key] : undefined;
    },
};

/* ------------------------------------------------------------------------
 * Regex -- a pattern, with nothing remembered between questions.
 *
 * The engine is the engine's own `RegExp` -- `RegularExpression` below is the
 * capture that outlives the name, since `close_hatches` takes `RegExp` out of
 * the language -- and this is the only door to it.  **A literal `/x/` is a way
 * to write the pattern and nothing else**: `new Regex(/\d+/)` takes it, with no
 * backslash doubled, and the literal's own `test`, `exec` and the string
 * methods that would run it (`replace`, `split`, `match`, `matchAll`,
 * `search`) refuse at the end of this file, naming the `Regex` call to write
 * (2026-12-02). Before that the literal was a second contract -- `lastIndex`,
 * a `replace` that did one unless `/g`, a function handed loose groups --
 * kept only because a global's deletion could not reach syntax.
 *
 * Three things change, and each one is a bug this repository has actually
 * written:
 *
 *   No lastIndex.  A `/g` pattern remembers where it stopped, so one object
 *   answers `test` true and then false depending on who asked before, and every
 *   walk over matches is a `while ((m = re.exec(text)))` that only holds
 *   together while nothing else touches the pattern.  `Matches()` hands back
 *   the whole list at once and nothing here remembers anything, which is why the
 *   same Regex can be a `const` at the top of a file -- the shape the IDE keeps
 *   rebuilding inside its loops to stay out of trouble.
 *
 *   Replace replaces all, as .NET's does.  The `g` that had to be remembered is
 *   not a flag any more.
 *
 *   Options are words: `{ IgnoreCase: true }` rather than `"gi"`, in the options
 *   object Exec, Dialog and SourceEditor.Search already take.  Two of them are
 *   not a plain flag.  `IgnorePatternWhitespace` is .NET's free spacing, which
 *   lets a pattern be laid out over several lines with comments in it, and is
 *   the only reason the long ones in the IDE have to be read as one string.
 *   `Unicode` is `u`: without it `\p{L}` does not fail, it matches the literal
 *   text `p{L}`, and `.` matches one half of an emoji -- the two answers worth
 *   having a word for.
 *
 * And `Escape`, which is the one that was missing rather than merely awkward:
 * the IDE builds patterns out of control names -- `\bBtnSave\b` -- and a control
 * is named by whoever draws the form, not by a compiler.
 *
 * What this is not is a second engine.  .NET's balancing groups, conditionals,
 * character-class subtraction and the `\A`/`\z` anchors are grammar RegExp does
 * not have, and inventing them here would be a parser rather than a word.
 * ---------------------------------------------------------------------- */

/* The engine, held the way GLOBAL and the timers are: whatever the language
 * decides to call itself, this file still needs the thing underneath. */
const RegularExpression = RegExp;

/* `exec` as the engine has it, called on the patterns this file compiles. The
 * prototype's own is a refusal by the time a program runs, and the engine's
 * `test` looks `exec` up on the object, so only this one is ever called. */
const regexpExec = RegularExpression.prototype.exec;

/*
 * Compiled once per pattern and flags, and copied for each `Regex`: a copy of
 * a `RegExp` with no new flags **shares the compiled bytecode** (quickjs's
 * constructor), and has its own `lastIndex`, which is the state a copy must
 * not share. So `new Regex(/x/).IsMatch(s)` inside a loop compiles nothing
 * after the first turn. Bounded, since a pattern built around a name -- the
 * IDE's `\bBtnSave\b` -- is a new key per name.
 */
const regexCompiled = new Map();

function compiledPattern(source, flags) {
    const key = `${flags}/${source}`;
    let template = regexCompiled.get(key);
    if (!template) {
        template = new RegularExpression(source, flags);
        if (regexCompiled.size >= 512) regexCompiled.clear();
        regexCompiled.set(key, template);
    }
    return new RegularExpression(template);
}

/* The options that are a flag, and what each one is.  `Unicode` is the `u` the
 * language's own `new RegExp(p, "u")` used to be the only way to reach -- and
 * it matters here beyond `.` on an astral character: `\p{L}` **compiles** in a
 * pattern without it and matches the literal text `p{L}`, which is a wrong
 * answer rather than a missing one. */
const REGEX_FLAGS = {
    IgnoreCase: "i",
    Multiline:  "m",
    Singleline: "s",
    Unicode:    "u",
};

/* ...and the one that is not: RegExp has no free-spacing mode, so it is done
 * here, to the pattern, before it is ever compiled. */
const REGEX_REWRITES = ["IgnorePatternWhitespace"];

/* Everything RegExp reads as syntax.  `/` is in it because a pattern escaped
 * here may well be written into a regular expression literal by hand. */
const REGEX_SYNTAX = ".*+?^$()[]{}|\\/";

/* Asked of one character at a time by Escape, so it carries no state to reset. */
const WHITESPACE = new RegularExpression("\\s");

function regexFlags(options) {
    /* Always global: Matches walks with it and every method resets lastIndex
     * before it reads, so it is an implementation detail rather than a mode. */
    let flags = "g";

    /* `new Regex("x", "i")` is RegExp's spelling, and a string walked by
     * `for...in` is its indices -- so the refusal below used to say that '0'
     * is not an option, which named nothing the program wrote. */
    if (options !== undefined && options !== null
        && (typeof options !== "object" || Array.isArray(options)))
        throw new TypeError(`Regex: the options are an object, such as { IgnoreCase: true }, `
                            + `not ${JSON.stringify(options)}`);

    for (const key in options || {}) {
        /* Own keys: `"constructor" in REGEX_FLAGS` is true through
         * `Object.prototype`, and then `REGEX_FLAGS.constructor` -- which is a
         * function -- got appended to the flags, so the refusal the line below
         * exists for came out as a syntax error about garbage flags. */
        if (!hasOwn.call(REGEX_FLAGS, key) && !REGEX_REWRITES.includes(key)) {
            const takes = ownKeys(REGEX_FLAGS).concat(REGEX_REWRITES).join(", ");
            throw new RangeError(`Regex: '${key}' is not one of its options (${takes})`);
        }
        if (options[key] && REGEX_FLAGS[key]) flags += REGEX_FLAGS[key];
    }
    return flags;
}

/*
 * Free spacing: whitespace and `# comments` dropped from the pattern.
 *
 * Inside a character class a space is a space -- that is what .NET does too,
 * and a class is short enough to read without help.  An escape carries its next
 * character through untouched, so `\ ` and `\#` are how either is meant
 * literally.
 */
function freeSpacing(pattern) {
    let out     = "";
    let inClass = false;

    for (let i = 0; i < pattern.length; i++) {
        const c = pattern[i];

        if (c === "\\" && i + 1 < pattern.length) {
            out += c + pattern[i + 1];
            i++;
            continue;
        }
        if (c === "[") inClass = true;
        else if (c === "]") inClass = false;

        if (!inClass) {
            if (c === " " || c === "\t" || c === "\n" || c === "\r") continue;
            if (c === "#") {
                while (i < pattern.length && pattern[i] !== "\n") i++;
                continue;
            }
        }
        out += c;
    }
    return out;
}

function escapedChar(c) {
    if (REGEX_SYNTAX.includes(c)) return `\\${c}`;

    /*
     * `#` and whitespace as a hex escape rather than a backslash: an escaped
     * name has to survive being dropped into an IgnorePatternWhitespace pattern,
     * where both would otherwise be thrown away -- and `\ ` is not something
     * every position in a pattern accepts.
     */
    const code = c.charCodeAt(0);
    return code < 256 ? `\\x${code.toString(16).padStart(2, "0")}`
                      : `\\u${code.toString(16).padStart(4, "0")}`;
}

/* A group by number, longest run of digits that names one -- `$12` where there
 * are two groups is group 1 followed by a literal 2, which is what .NET reads
 * and what anyone writing it meant. */
function numberedGroup(spec, at, match) {
    let digits = "";
    for (let i = at; i < spec.length && spec[i] >= "0" && spec[i] <= "9"; i++) {
        digits += spec[i];
    }
    while (digits.length > 1 && Number(digits) >= match.GroupCount) {
        digits = digits.slice(0, -1);
    }
    return digits;
}

/*
 * A replacement, filled in: `$1`, `${name}`, `$&`, `` $` ``, `$'` and `$$`.
 *
 * .NET's spelling and not JavaScript's -- `${name}` rather than `$<name>` --
 * which is why this is expanded here rather than handed to String.replace: a
 * translation between the two would be a second syntax to get wrong, and the
 * matches are already in hand.
 */
function expandReplacement(spec, match, subject) {
    let out = "";

    for (let i = 0; i < spec.length; i++) {
        const c    = spec[i];
        const next = spec[i + 1];

        if (c !== "$") { out += c; continue; }

        if (next === "$")  { out += "$";                                    i++; continue; }
        if (next === "&")  { out += match.Value;                            i++; continue; }
        if (next === "`")  { out += subject.slice(0, match.Index);          i++; continue; }
        if (next === "'")  { out += subject.slice(match.Index + match.Length); i++; continue; }

        if (next === "{") {
            const end = spec.indexOf("}", i + 2);
            if (end > 0) {
                out += match.Group(spec.slice(i + 2, end));
                i = end;
                continue;
            }
        }
        if (next >= "0" && next <= "9") {
            const digits = numberedGroup(spec, i + 1, match);
            out += match.Group(Number(digits));
            i += digits.length;
            continue;
        }

        /* A `$` that names nothing is a `$`. */
        out += c;
    }
    return out;
}

/*
 * One match: what was found, where, and what its groups caught.
 *
 * Not a global -- the language gains one name here, and it is `Regex`.  This is
 * what its answers look like, the way `File.Info` hands back a record nobody has
 * to name either.
 *
 * A group that did not take part reads `""`, which is the same answer this
 * runtime gives everywhere else for *there is none* (`Locale.Current`,
 * `Application.Version`, `Path.Extension`).  Telling that apart from a group
 * that matched nothing is a question about the pattern, not about the match.
 */
class Match {

    #groups;
    #named;

    constructor(found) {
        this.Value  = found[0];
        this.Index  = found.index;
        this.Length = found[0].length;

        /* Numbered as .NET numbers them: group 0 is the whole match, so group
         * 1 is the first thing in parentheses. */
        this.#groups = [];
        for (let i = 0; i < found.length; i++) {
            this.#groups.push(found[i] === undefined ? "" : found[i]);
        }
        this.#named = found.groups || {};
    }

    /* By number or by name -- `(?<name>...)` -- since both are groups and a
     * caller should not need a different door for each. It was one of two:
     * a `Groups` array beside it answered the numbered ones too, and the tree
     * used both, by who wrote the line (2026-12-02). One door now, and
     * `GroupCount` for a walk over them. */
    /**
     * a group's text, by number or by name; `""` for one that did not take part
     */
    Group(which) {
        if (typeof which === "number") {
            return which >= 0 && which < this.#groups.length ? this.#groups[which] : "";
        }
        const found = this.#named[which];
        return found === undefined ? "" : found;
    }

    /**
     * how many numbered groups, the whole match included: `Group(0)` up to
     * `Group(GroupCount - 1)`
     * @returns {number}
     */
    get GroupCount() { return this.#groups.length; }

    /* Retired, and said so on a read: an `undefined` here is a `[1]` of
     * nothing, a TypeError with no word about what to write. */
    get Groups() {
        throw new TypeError("Match.Groups is not part of this language: use Group(n), " +
                            "or Group(\"name\"), and GroupCount for how many");
    }
}

/* Whether `at` is between the two halves of a character written as a pair. */
function insidePair(subject, at) {
    const lo = subject.charCodeAt(at);
    if (!(lo >= 0xDC00 && lo <= 0xDFFF)) return false;
    const hi = subject.charCodeAt(at - 1);
    return hi >= 0xD800 && hi <= 0xDBFF;
}

/*
 * The next match from `lastIndex`, but for one of nothing inside a character.
 *
 * `x*` and `\B` match empty between the halves of an emoji, since a pattern
 * without `Unicode` counts in UTF-16 units, and what `Replace` put there left
 * two broken halves that no later step can join. A match that *has* half a
 * character is the pattern's own doing (`.` with no `Unicode`) and stands.
 */
function nextMatch(re, subject) {
    let found = regexpExec.call(re, subject);
    while (found && found[0] === "" && insidePair(subject, found.index)) {
        re.lastIndex = found.index + 1;
        found = regexpExec.call(re, subject);
    }
    return found;
}

GLOBAL.Regex = class Regex {

    #re;
    #sticky;      /* the same pattern anchored, for IsMatchAt; made when asked */
    #source;
    #flags;
    #pattern;

    constructor(pattern, options) {
        /* Text, or a literal for the pattern: `String(/x/)` is "/x/", slashes
         * and all, and that was matched -- silently nothing -- as was
         * "undefined" for a pattern left out. */
        const literal = pattern instanceof RegularExpression;
        if (!literal && typeof pattern !== "string")
            throw new TypeError(`Regex: the pattern is text or a /literal/, not ${
                pattern === null ? "null" : typeof pattern}`);
        let flags = regexFlags(options);
        if (literal) {
            for (const f of pattern.flags) {
                if (f === "y" || f === "v")
                    throw new TypeError(`Regex: /${pattern.source}/${pattern.flags} -- the '${f}' flag ` +
                                        "is not one of its options; IsMatchAt is the anchored question");
                if ("imsu".includes(f) && !flags.includes(f)) flags += f;
            }
        }
        const written = literal ? pattern.source : pattern;
        const source  = options && options.IgnorePatternWhitespace
            ? freeSpacing(written) : written;

        try {
            this.#re = compiledPattern(source, flags);
        } catch (e) {
            /* The pattern as it was *written*: under free spacing the text that
             * failed to compile is not the text anyone can go and look at. */
            throw new SyntaxError(`Regex: ${e.message} -- in ${JSON.stringify(written)}`);
        }
        this.#source  = source;
        this.#flags   = flags;
        this.#pattern = written;
    }

    /* What it was built from, for whoever has to report it. */
    /** the pattern, as it was written */
    get Pattern() { return this.#pattern; }

    /**
     * whether it matches at all
     * @returns {boolean}
     */
    IsMatch(text) {
        this.#re.lastIndex = 0;
        return nextMatch(this.#re, String(text)) !== null;
    }

    /*
     * Whether the pattern matches **starting exactly at** `index`.
     *
     * The question a scanner asks beside a name -- "is what follows `.length`
     * or `[`", "is what comes before `of `" -- and the one the rest of `Regex`
     * could not answer without a copy: `Match(text, start)` searches *from*
     * `start`, and anchoring meant `^` on `text.slice(index)` or `$` on
     * `text.slice(0, index)`, a copy and a scan of the file per question.
     * `bintana check` did exactly that at every use of a global's method and
     * took six minutes over a 40 000-line file (docs/agents/profiling.md).
     * This is RegExp's sticky flag, on a second compiled copy made the first
     * time it is asked, so nothing is copied; what comes *before* `index` is a
     * lookbehind -- `(?<=\bof[ \t]+)` matches empty at the place it is asked.
     *
     * `index` is a position as `Match.Index` gives one (a UTF-16 offset); one
     * outside the text answers false, and one that is not a whole number is
     * refused rather than read as 0.
     */
    /**
     * whether it matches starting exactly at `index` -- the text is not copied,
     * and what must come before is a lookbehind: `(?<=\bof )`
     * @returns {boolean}
     */
    IsMatchAt(text, index) {
        if (typeof index !== "number" || !Number.isInteger(index))
            throw new TypeError(`Regex.IsMatchAt: the index is a whole number, not ${
                index === undefined ? "missing" : JSON.stringify(index)}`);
        const subject = String(text);
        if (index < 0 || index > subject.length) return false;

        if (!this.#sticky) this.#sticky = compiledPattern(this.#source, `${this.#flags}y`);
        this.#sticky.lastIndex = index;
        return regexpExec.call(this.#sticky, subject) !== null;
    }

    /* The first match at or after `start`, or `null`. */
    /**
     * the first match at or after `start`, or `null`
     * @returns {{ Value, Index, Length, Group(n), GroupCount } or null}
     */
    Match(text, start = 0) {
        this.#re.lastIndex = Math.max(0, start);
        const found = nextMatch(this.#re, String(text));
        return found ? new Match(found) : null;
    }

    /**
     * every match, for a `for…of`. A match of nothing is never inside
     * an emoji
     * @returns {{ Value, Index, Length, Group(n), GroupCount }[]}
     */
    Matches(text) {
        const subject = String(text);
        const out     = [];

        this.#re.lastIndex = 0;
        for (let found = nextMatch(this.#re, subject); found;
             found = nextMatch(this.#re, subject)) {
            out.push(new Match(found));

            /* A pattern that can match nothing ("x*") would otherwise never
             * move -- the same step bta_editor.c takes when it counts, and a
             * whole character of it. */
            if (found[0] === "") {
                this.#re.lastIndex += 1;
                if (insidePair(subject, this.#re.lastIndex)) this.#re.lastIndex += 1;
            }
        }
        return out;
    }

    /*
     * Every match replaced, by a text or by what a function makes of each one.
     *
     * All of them by default, with no flag to say so, because a Replace that did
     * one was never what anybody meant by the word -- and `count` when one is
     * exactly what was meant, which is .NET's own overload.  The IDE moves a
     * class between namespaces by rewriting its *declaration*, and a comment
     * further down that happens to name it is not a second declaration.
     *
     * The function is handed the `Match` rather than JavaScript's list of
     * arguments, whose shape depends on how many groups the pattern happens to
     * have.  So a function declaring a second parameter -- `(m, g1) =>`, which
     * is the habit JavaScript teaches -- is refused before anything runs: its
     * `g1` would be `undefined` and the word would be written into the result,
     * once per match and with nothing said.  And an answer that is not text or
     * a number is refused naming the match, for the same reason: `(m) => {}`
     * wrote "undefined" in place of every one.
     */
    /**
     * the text with the matches replaced. **All of them** unless a count says
     * how many. The replacement is a text (`$1`, `${name}`, `$&`, `$$`) or a
     * function handed **one argument, the `Match`** -- a group is
     * `m.Group(1)`, not a second parameter -- that answers text or a number;
     * a function declaring more parameters, or answering anything else, is
     * refused
     * @returns {string}
     */
    Replace(text, replacement, count) {
        const subject = String(text);
        let   matches = this.Matches(subject);
        if (count !== undefined) matches = matches.slice(0, Math.max(0, count));
        if (matches.length === 0) return subject;

        const evaluate = typeof replacement === "function"
            ? replacement : null;
        if (evaluate && evaluate.length > 1)
            throw new TypeError("Regex.Replace: the function is handed one argument, the Match "
                                + "-- a group is m.Group(1), not a second parameter");
        const spec = evaluate ? "" : String(replacement);

        let out = "";
        let at  = 0;

        for (const match of matches) {
            out += subject.slice(at, match.Index);
            if (evaluate) {
                const made = evaluate(match);
                if (typeof made !== "string" && typeof made !== "number")
                    throw new TypeError(`Regex.Replace: the function answered ${made === null ? "null" : typeof made} `
                                        + `for '${match.Value}' at ${match.Index}; it answers text or a number`);
                out += String(made);
            } else {
                out += expandReplacement(spec, match, subject);
            }
            at = match.Index + match.Length;
        }
        return out + subject.slice(at);
    }

    /* What the matches separate.  Captured groups land in the result too, which
     * is .NET's answer and the useful one: it is how a split keeps what it split
     * on. */
    /**
     * the pieces between the matches
     * @returns {string[]}
     */
    Split(text) {
        const subject = String(text);
        const out     = [];
        let   at      = 0;

        for (const match of this.Matches(subject)) {
            out.push(subject.slice(at, match.Index));
            for (let i = 1; i < match.GroupCount; i++) out.push(match.Group(i));
            at = match.Index + match.Length;
        }
        out.push(subject.slice(at));
        return out;
    }

    /*
     * A text as a literal inside a pattern.
     *
     * The one that was missing.  Every pattern built around a name the program
     * did not choose needs this -- the IDE renames a control by looking for
     * `\bButton1\b` in its source, and a control called `a.b` is a pattern that
     * matches something else, while one called `Btn(` does not compile at all.
     */
    /**
     * the text as a **literal** inside a pattern
     * @returns {string}
     */
    static Escape(text) {
        let out = "";
        for (const c of String(text)) {
            out += REGEX_SYNTAX.includes(c) || c === "#" || regexpExec.call(WHITESPACE, c) !== null
                ? escapedChar(c) : c;
        }
        return out;
    }
};

/* ------------------------------------------------------------------------
 * Namespaces -- a folder's worth of classes under one name.
 *
 *   Namespace("Widgets");
 *   Widgets.Stepper = class Stepper extends Component { ... };
 *
 * A namespace is an ordinary object on the global object and nothing more: no module
 * system, no imports, no compile step.  What it buys is that two folders may
 * each have a Stepper, since what a .form names is "Widgets.Stepper" and the
 * loader walks those properties.
 *
 * The namespace is declared by the code and not deduced from the directory:
 * the runtime obeys what the file says.  The IDE keeps folder and namespace in
 * step because that is a sane convention, not because anything requires it.
 * ---------------------------------------------------------------------- */

const IDENTIFIER = new Regex(/^[A-Za-z_$][A-Za-z0-9_$]*$/);

/* Every namespace object ever declared, with the name it goes by.  Small by
 * construction -- one entry per namespace, not per class. */
const namespaces = [];

/**
 * the object at that dotted path, created level by level when it is not there:
 * `Namespace("A.B")` makes both
 */
GLOBAL.Namespace = function (path) {
    const parts = String(path).split(".");
    if (!parts.length || !parts.every((p) => IDENTIFIER.IsMatch(p))) {
        throw new TypeError(`"${path}" is not usable as a namespace`);
    }

    let here = GLOBAL;
    let name = "";

    for (const part of parts) {
        if (!here[part]) here[part] = {};
        here = here[part];
        name = name ? `${name}.${part}` : part;

        /* Every level, not just the last: `Namespace("A.B")` also makes A a
         * place where a class can legitimately be put. */
        if (!namespaces.some((ns) => ns.obj === here)) namespaces.push({ name, obj: here });
    }
    return here;
};

/*
 * One bare instance per class, to compare against.  Keyed by the constructor
 * itself and not by its name: two namespaces may each hold a Stepper, and
 * keying by name would hand one class the other's defaults.
 */
const defaultsByClass = new Map();

function defaultsFor(ctor) {
    let bare = defaultsByClass.get(ctor);
    if (!bare) {
        bare = new ctor();
        defaultsByClass.set(ctor, bare);
    }
    return bare;
}

/*
 * A value a `.form` can carry as JSON: a primitive, an array of them, or a
 * plain object of them.
 *
 * **A plain object is data and a class instance is not**, even one with a
 * `toJSON`: the loader would read the object back as an object, and a setter
 * that expects a `Bytes` or a `Bitmap` would refuse it.  `Decimal` is the one
 * exception and is handled by the serialiser itself, because its setter takes
 * the machine text `JSON.stringify` writes through its own `toJSON`.
 *
 * This is what makes a report's `Sections` -- and a table's `Columns`, and any
 * other spec a control holds -- survive a save: they are plain data, written
 * by hand or by a designer, and the loader assigns the same object back.
 */
function plainData(v) {
    if (v === null) return true;

    const t = typeof v;
    if (t === "string" || t === "number" || t === "boolean") return true;
    if (t !== "object") return false;           /* undefined, function, symbol */
    if (v instanceof Decimal) return true;      /* its own text, read back by its setter */
    if (Array.isArray(v)) return v.every(plainData);

    const proto = prototypeOf(v);
    if (proto !== objectProto && proto !== null) return false;
    for (const k in v) if (!plainData(v[k])) return false;
    return true;
}

/*
 * Whether a property's value is one a `.form` can carry -- the serialiser's
 * question, for a control (forms.js) and for a part (`FormPart.Serialize`
 * above). Beside `plainData`, which it is built on.
 */
function savableValue(v) {
    const t = typeof v;
    /* A `Decimal` is an object and **is** savable: `JSON.stringify` writes it
     * through its own `toJSON`, so a `.form` carries its machine text and the
     * setter reads it back.  Without this a decimal property -- a `DecimalBox`'s
     * `Value` -- was skipped in silence, which is a value the file never had. */
    if (v instanceof Decimal) return true;
    /* A plain object or array is data too -- a report's `Sections`, a table's
     * `Columns` -- and is written as it is.  See `plainData` above for what a
     * class instance is not. */
    return t === "string" || t === "number" || t === "boolean" ||
           (t === "object" && v !== null && plainData(v));
}

function sameValue(a, b) {
    if (a === b) return true;

    if (Array.isArray(a) || Array.isArray(b)) {
        return JSON.stringify(a) === JSON.stringify(b);
    }
    /*
     * Two decimals are the same when they say the same thing.  `===` on them is
     * object identity -- the one operator the engine patch deliberately does not
     * touch, since giving it a meaning would change what identity is for every
     * object -- so the serialiser would otherwise write every decimal field on
     * every save, each one "different" from its own default.
     */
    if (a instanceof Decimal || b instanceof Decimal) {
        return a instanceof Decimal && b instanceof Decimal &&
               `${a}` === `${b}`;
    }
    /*
     * Two plain objects are the same when they write the same JSON.  A spec a
     * form carries -- a report's bands, a table's columns -- is compared against
     * the fresh control's default, and identity would write the empty one on
     * every save.
     */
    if (a && b && typeof a === "object" && typeof b === "object" &&
        plainData(a) && plainData(b))
        return JSON.stringify(a) === JSON.stringify(b);

    return false;
}

/* What a bytes field starts from: no bytes at all, shared because a `Bytes` is
 * immutable. Declared before the table that uses it: a `const` is not hoisted,
 * and `FIELD_KINDS` is built the moment this file is read. */
const EMPTY_BYTES = new Bytes();

const FIELD_KINDS = {
    text:   { def: "",    takes: ["required", "max"] },
    int:    { def: 0,     takes: ["required", "min", "max"] },
    number: { def: 0,     takes: ["required", "min", "max", "decimals"] },
    /* `def` is filled in by Field.Decimal, which is the only one that knows how
     * many places this field has. */
    decimal: { def: null, takes: ["required", "min", "max"] },
    bool:   { def: false, takes: [] },
    date:   { def: "",    takes: ["required"] },
    /*
     * A file, held as bytes. `max` is in bytes, which is what an attachment
     * field means by a limit -- and the default is **one shared empty value**,
     * which is safe because a `Bytes` cannot be changed: there is no `Set`, no
     * resize, and every operation answers a new one. A mutable default would
     * have to be built per field, per record, the way `list` is.
     */
    bytes:  { def: EMPTY_BYTES, takes: ["required", "max"] },
    /* A time of day, and `min`/`max` because a schedule is exactly where a
     * range means something: an appointment field that opens at 08:00 and
     * closes at 20:00 is two options rather than two lines of handwritten
     * validation. They compare as text, which is what "HH:MM" is for. */
    time:   { def: "",    takes: ["required", "min", "max"] },
    /*
     * A date and a time together, which is what an XML `dateTime` is and what
     * neither of the two above can say: `2026-09-01T08:00:00`. It holds
     * `YYYY-MM-DDTHH:MM` or `...:SS`, seconds optional, compared as text the
     * way `time` is; an offset or a fraction is refused rather than half-kept,
     * and arrives with the first format that has one.
     */
    datetime: { def: "",  takes: ["required", "min", "max"] },
    list:   { def: [],    takes: ["required", "max"] },
    enum:   { def: "",    takes: ["required"] },
    /*
     * A record inside a record.  It starts at **null** -- absent -- and not at
     * an empty one, which is what lets a shape contain itself: a menu item
     * whose children are menu items would otherwise build one forever, at the
     * declaration and again at every construction.  Null is also what a file
     * means, where absent and empty are different things: a `.form` node
     * without `children` has none.
     *
     * `def` is how a record that always has one says so, and it is the ordinary
     * common option doing its ordinary job -- see Field.Record.
     */
    record: { def: null,  takes: ["required"] },
};

/*
 * `as` is the name in the file when it differs; `def` the value it starts at;
 * `key` marks a field as the record's identity.
 *
 * `key` is on the **shape** and not on the source, because identity belongs to
 * the customer and not to the table it happens to be stored in: the same
 * `Customer` read from `customers` and from `customers_archive` is identified
 * the same way, and a JSON file of customers has an id too.  More than one
 * marked is a compound key, in declaration order.
 *
 * And one thing falls out of it rather than needing to be said: for `Table`, an
 * `int` key at **0** -- what the kind starts from -- is a row that has not been
 * saved yet, so nothing needs a flag to tell an INSERT from an UPDATE.  XML is
 * the other medium and does not share it: there is no INSERT to assign a key,
 * so `<UID>0</UID>` is an item with key 0 and `#xmlKeyText` matches it.
 */
const FIELD_COMMON = ["as", "def", "key"];

const ISO_DATE = new Regex(/^(\d{4})-(\d{2})-(\d{2})$/);
/* `YYYY-MM-DDTHH:MM` or `...:SS`, with `Z` or `±HH:MM` when the moment has a
 * zone.  A fraction of a second is not accepted: nothing here reads one and
 * half a value is worse than none. */
const ISO_DATETIME = new Regex(
    /^(\d{4})-(\d{2})-(\d{2})T([01]\d|2[0-3]):[0-5]\d(:[0-5]\d)?(Z|[+-](?:[01]\d|2[0-3]):[0-5]\d)?$/);
/* And the zone alone, because min/max compare as text and a text order over
 * moments is a wrong answer that looks right. */
const ZONED = new Regex(/(?:Z|[+-](?:[01]\d|2[0-3]):[0-5]\d)$/);

/* What XML spells a number with: a dot and never the desktop's comma, since
 * this reads a file and not a person. */
const XML_WHOLE = new Regex(/^-?\d+$/);
const XML_DEC   = new Regex(/^-?(\d+(\.\d+)?|\.\d+)([eE][+-]?\d+)?$/);
/* `"HH:MM"` or `"HH:MM:SS"`, and nothing looser: a value that is sometimes five
 * characters and sometimes four does not sort, and sorting is most of what a
 * time held as text is for. The same rule the `Time` global parses by. */
const CLOCK = new Regex(/^([01]\d|2[0-3]):([0-5]\d)(:([0-5]\d))?$/);


/*
 * What a field is called in a file.  One name per field and the *convention* per
 * record: JSON in camelCase and SQL in snake_case is a rule about a codec, not a
 * decision about a field, so it is said once instead of on every line.  `as` is
 * the exception, for the field the rule does not fit.
 *
 * `snake` has no user yet: it is SQL's spelling, and reading records out of a
 * database is designed but not built (docs/plans/data-plan.md).  Kept rather
 * than removed because it is one line of the rule it belongs to, and it is what
 * says the rule was meant to hold more than one codec.
 */
const NAMINGS = {
    same:  (name) => name,
    lower: (name) => name.toLowerCase(),
    snake: (name) => new Regex(/([a-z0-9])([A-Z])/g).Replace(name, "$1_$2").toLowerCase(),
};

/* A fresh array per record: one shared between them is a bug that surfaces as
 * two records quietly editing each other.  A record field's `def` is the same
 * hazard one step further -- it is a *seed*, built into its own record here
 * rather than handed out. */
function freshDefault(field) {
    if (field.kind === "record") {
        return field.def === null || field.def === undefined
             ? null : new (recordClass(field))(field.def);
    }
    return Array.isArray(field.def) ? field.def.slice() : field.def;
}

/* A Record subclass, told apart from anything else by the chain it hangs on --
 * the same walk #fieldsOf makes to merge a subclass's fields into its parent's.
 * A thunk is a function too, and this is what distinguishes the two. */
function isRecordClass(v) {
    if (typeof v !== "function") return false;
    for (let c = v; c; c = prototypeOf(c)) if (c === GLOBAL.Record) return true;
    return false;
}

/*
 * The class a record field holds.
 *
 * Written as the class itself, or as a thunk for a shape that contains itself:
 * inside a class body the class is not bound yet, so `Field.List(MenuItem)`
 * within `MenuItem` is a ReferenceError and `Field.List(() => MenuItem)` is
 * not.  A thunk is resolved the first time the field is used -- always after
 * the declaration finished -- and remembered.
 */
function recordClass(field) {
    if (field.of) return field.of;

    const got = field.make();
    if (!isRecordClass(got))
        throw new TypeError("Field.Record: the thunk answered with something " +
                            "that is not a Record");
    field.of = got;
    return got;
}

function fieldName(kind) {
    return `Field.${kind[0].toUpperCase()}${kind.slice(1)}`;
}

/* The same field minus one of its rules, for the one check that has to ignore
 * `required`: what a field *starts from* is empty by definition, and a required
 * field that complained about its own default could never be declared. */
function fieldWithout(field, rule) {
    const out = {};
    for (const key in field) if (key !== rule) out[key] = field[key];
    return out;
}

function makeField(kind, opts, extra) {
    const spec  = FIELD_KINDS[kind];
    const field = { __field: true, kind, def: spec.def };

    /*
     * The XML mapping's four options live where they can mean something:
     * `attribute` and `always` on a value, and `in`/`element` on a list.  A
     * record's element name is its class's `Xml.Root` (`as` overrides it), and
     * a list of records takes its item name from the same place, so neither is
     * an option here.
     */
    const common = FIELD_COMMON.slice();
    if (kind !== "record" && kind !== "list") common.push("attribute", "always");
    if (kind === "list") common.push("in", "element");

    for (const key in opts || {}) {
        if (!common.includes(key) && !spec.takes.includes(key)) {
            const takes = common.concat(spec.takes).join(", ");
            throw new RangeError(`${fieldName(kind)}: '${key}' is not one of ` +
                                 `its options (${takes})`);
        }
        field[key] = opts[key];
    }

    if (field.attribute !== undefined && field.attribute !== true)
        throw new TypeError(`${fieldName(kind)}: 'attribute' is true or it is ` +
                            `not written`);
    if (field.always !== undefined && field.always !== true)
        throw new TypeError(`${fieldName(kind)}: 'always' is true or it is ` +
                            `not written`);
    if (field.in !== undefined && (typeof field.in !== "string" || !field.in))
        throw new TypeError(`${fieldName(kind)}: 'in' is the wrapper element's ` +
                            `name`);
    if (field.element !== undefined &&
        (typeof field.element !== "string" || !field.element))
        throw new TypeError(`${fieldName(kind)}: 'element' is the item ` +
                            `element's name`);

    for (const key in extra || {}) field[key] = extra[key];
    return field;
}

/*
 * The value a field accepts, or a throw saying what is wrong with the one it was
 * given -- the same bargain every setter in this runtime makes, and the reason a
 * record can be trusted by whoever reads it next.
 */
/*
 * `notes`, when given, collects what was taken and changed on the way in --
 * which is only ever a decimal rounded to its field's places.  Load passes one
 * and reports them; an assignment passes none, since a program that assigns a
 * sum to a two-place field means the rounding, and a file did not decide it.
 */
function fieldValue(field, name, v, mayBeEmpty, notes) {
    /* Absent is not a value: it is the field at what it starts from, which is
     * also what a file without the key means. */
    if (v === undefined || v === null) {
        if (field.required && !mayBeEmpty) throw new RangeError(`${name} is required`);
        return freshDefault(field);
    }
    if (mayBeEmpty) field = fieldWithout(field, "required");

    switch (field.kind) {
    case "text":
        if (typeof v !== "string")
            throw new TypeError(`${name}: expected text, got ${typeof v}`);
        if (field.required && v === "")
            throw new RangeError(`${name} is required`);
        if (field.max !== undefined && v.length > field.max)
            throw new RangeError(`${name}: ${field.max} characters at most, ` +
                                 `got ${v.length}`);
        return v;

    case "int":
    case "number": {
        if (typeof v !== "number" || !Number.isFinite(v))
            throw new TypeError(`${name}: expected a number, got ${JSON.stringify(v)}`);
        if (field.kind === "int" && !Number.isInteger(v))
            throw new RangeError(`${name}: expected a whole number, got ${v}`);

        /* Rounded to what it holds, as a SpinBox is: a value read back has to
         * agree with the value that was set.  The double is what is rounded,
         * on purpose -- 1.005 comes out 1 -- and the JSDoc on Field.Number
         * says so; Field.Decimal is the field that rounds what was written. */
        let out = v;
        if (field.decimals !== undefined) {
            const scale = Math.pow(10, field.decimals);
            out = Math.round(v * scale) / scale;
        }
        if (field.min !== undefined && out < field.min)
            throw new RangeError(`${name}: ${field.min} at least, got ${out}`);
        if (field.max !== undefined && out > field.max)
            throw new RangeError(`${name}: ${field.max} at most, got ${out}`);
        return out;
    }

    case "decimal": {
        /*
         * Text, a number or a decimal, and all three end up exact at the
         * field's own scale.  Text is the one that matters: it is what a
         * `TextBox` hands over and what a file holds, and it is the only road
         * into a decimal that never passes through a double -- which is where
         * `1.005` would stop being 1.005.
         */
        let out;
        try {
            out = new Decimal(v, field.places);
        } catch (e) {
            throw new RangeError(`${name}: ${e.message.replace("Decimal: ", "")}`);
        }
        /* Comparisons on decimals are the operators, which is the whole point of
         * the type: `min` and `max` may be written as text in the declaration
         * and still read as numbers here. */
        if (field.required && out.Sign === 0)
            throw new RangeError(`${name} is required`);
        if (field.min !== undefined && out < new Decimal(field.min))
            throw new RangeError(`${name}: ${field.min} at least, got ${out}`);
        if (field.max !== undefined && out > new Decimal(field.max))
            throw new RangeError(`${name}: ${field.max} at most, got ${out}`);
        /* A value with more places than the field is rounded to them, which
         * is the field's scale doing its job -- and a file that said 19.999
         * now says 20.00 at the next save.  Said, so Problems keeps its
         * promise; kept rounded, since 20.00 is a thousandth away and the
         * default is not.  The exact value can always be made here: what
         * would refuse it (past eighteen places, not a number) refused above. */
        if (notes) {
            const exact = new Decimal(v);
            if ((exact - out).Sign !== 0)
                notes.push(`${name}: ${v} has ${exact.Scale} decimal places, the field `
                           + `${field.places} -- rounded to ${out}`);
        }
        return out;
    }

    case "bool":
        /* The two spellings a boolean really has: JSON writes one, and SQL --
         * which has no boolean at all -- writes the other. */
        if (typeof v === "boolean") return v;
        if (v === 0 || v === 1)     return v === 1;
        throw new TypeError(`${name}: expected true or false, ` +
                            `got ${JSON.stringify(v)}`);

    case "date": {
        if (typeof v !== "string")
            throw new TypeError(`${name}: expected a date as text, got ${typeof v}`);
        if (v === "") {
            if (field.required) throw new RangeError(`${name} is required`);
            return v;
        }
        const found = ISO_DATE.Match(v);
        if (!found)
            throw new RangeError(`${name}: '${v}' is not a date (expected YYYY-MM-DD)`);
        /* A date that reads as one and is not: February the 30th parses and then
         * comes back as March. */
        const y = +found.Group(1), m = +found.Group(2), d = +found.Group(3);
        const when = new Date(y, m - 1, d);
        if (when.getFullYear() !== y || when.getMonth() !== m - 1 ||
            when.getDate() !== d)
            throw new RangeError(`${name}: '${v}' is not a date`);
        return v;
    }

    case "time": {
        if (typeof v !== "string")
            throw new TypeError(`${name}: expected a time as text, got ${typeof v}`);
        if (v === "") {
            if (field.required) throw new RangeError(`${name} is required`);
            return v;
        }
        if (!CLOCK.IsMatch(v))
            throw new RangeError(`${name}: '${v}' is not a time ` +
                                 `(expected HH:MM or HH:MM:SS)`);
        /* Compared as text, which is the whole reason the shape is fixed:
         * "09:30" < "17:00" is true by the same string order a `Day` uses, so
         * `min`/`max` need no parsing and no clock arithmetic. */
        if (field.min !== undefined && v < field.min)
            throw new RangeError(`${name}: ${field.min} at the earliest, got ${v}`);
        if (field.max !== undefined && v > field.max)
            throw new RangeError(`${name}: ${field.max} at the latest, got ${v}`);
        return v;
    }

    case "datetime": {
        if (typeof v !== "string")
            throw new TypeError(`${name}: expected a date and time as text, ` +
                                `got ${typeof v}`);
        if (v === "") {
            if (field.required) throw new RangeError(`${name} is required`);
            return v;
        }

        const found = ISO_DATETIME.Match(v);
        if (!found)
            throw new RangeError(`${name}: '${v}' is not a date and time ` +
                                 `(expected YYYY-MM-DDTHH:MM[:SS], with an ` +
                                 `optional Z or ±HH:MM)`);

        /* A timestamp that reads as one and is not: February the 30th parses
         * and then comes back as March, exactly as `date` says. */
        const y = +found.Group(1), m = +found.Group(2), d = +found.Group(3);
        const when = new Date(y, m - 1, d);
        if (when.getFullYear() !== y || when.getMonth() !== m - 1 ||
            when.getDate() !== d)
            throw new RangeError(`${name}: '${v}' is not a date`);

        /*
         * Text order, and without a zone it holds across the optional
         * seconds: "08:00" is before "08:00:01" as a string and as a moment.
         * **With one it does not** -- 09:00+02:00 is 07:00Z, which is earlier
         * than 08:00Z and later than 08:00 as text -- so a range and a zone
         * are refused together rather than answered wrongly.  Comparing
         * instants is the program's, where the value means something.
         */
        if (field.min !== undefined || field.max !== undefined) {
            if (ZONED.IsMatch(v) ||
                (field.min !== undefined && ZONED.IsMatch(field.min)) ||
                (field.max !== undefined && ZONED.IsMatch(field.max)))
                throw new RangeError(`${name}: min/max compare local text, and ` +
                                     `'${v}' is a moment -- a text order is not ` +
                                     `a time order, so keep the range in the ` +
                                     `program`);
            if (field.min !== undefined && v < field.min)
                throw new RangeError(`${name}: ${field.min} at the earliest, ` +
                                     `got ${v}`);
            if (field.max !== undefined && v > field.max)
                throw new RangeError(`${name}: ${field.max} at the latest, ` +
                                     `got ${v}`);
        }
        return v;
    }

    case "bytes": {
        /*
         * **A string here is base64**, and that is not a convenience: it is what
         * this field wrote. `Serialize` puts a `Bytes` out as base64 because
         * that is the one shape a JSON file can carry, so reading the file back
         * hands a string to the field that produced it, and it has to be the
         * same value again. Anything else is refused rather than coerced --
         * `new Bytes(text)` is how text becomes bytes, and it says so.
         */
        let bytes = v;

        if (typeof v === "string") {
            if (v === "") {
                if (field.required) throw new RangeError(`${name} is required`);
                return EMPTY_BYTES;
            }
            try {
                bytes = Bytes.FromBase64(v);
            } catch (e) {
                throw new RangeError(`${name}: that is not base64`);
            }
        }

        if (!(bytes instanceof Bytes))
            throw new TypeError(`${name}: expected a Bytes, got ${typeof v}`);
        if (field.required && bytes.Length === 0)
            throw new RangeError(`${name} is required`);
        if (field.max !== undefined && bytes.Length > field.max)
            throw new RangeError(`${name}: ${field.max} bytes at most, ` +
                                 `got ${bytes.Length}`);
        return bytes;
    }

    case "enum":
        if (!field.options.includes(v))
            throw new RangeError(`${name}: '${v}' is not one of ` +
                                 `${field.options.join(", ")}`);
        return v;

    case "record": {
        const of = recordClass(field);

        if (v instanceof of) return v;
        if (typeof v === "object" && !Array.isArray(v)) {
            /*
             * A plain object goes in through the child's own setters, so
             * `q.Address = { City: "" }` is refused here with the sentence
             * `City` wrote: **assignment is strict**, one level down exactly as
             * it is one level up.  The lenient road into a child is Load, and
             * it is Load that takes it.
             */
            try {
                return new of(v);
            } catch (e) {
                e.message = `${name}.${e.message}`;
                throw e;
            }
        }
        throw new TypeError(`${name}: expected ${of.name}, got ${typeof v}`);
    }

    default: {                                     /* list */
        if (!Array.isArray(v))
            throw new TypeError(`${name}: expected a list, got ${typeof v}`);
        if (field.required && v.length === 0)
            throw new RangeError(`${name} is required`);
        if (field.max !== undefined && v.length > field.max)
            throw new RangeError(`${name}: ${field.max} entries at most, ` +
                                 `got ${v.length}`);
        return v.map((item, i) => {
            /*
             * A list of records has no absent entries -- it has fewer.  Null
             * would leave a hole in the array that every loop over it trips
             * on, whereas a null *text* is harmless because a text field
             * starts at "".  The asymmetry is not invented here: it falls out
             * of the defaults, since a record field is the one whose own
             * starting value is null.
             */
            if (field.item.kind === "record" && (item === null || item === undefined))
                throw new TypeError(`${name}[${i}]: expected ` +
                                    `${recordClass(field.item).name}, got ` +
                                    `${item === null ? "null" : "nothing"}`);
            return fieldValue(field.item, `${name}[${i}]`, item, false, notes);
        });
    }
    }
}

/*
 * **A field's option keys are lower case** (`required`, `max`, `def`, `as`),
 * where every other options bag of the runtime is PascalCase. On purpose: they
 * are the `.record` file's own keys, and `Field.Spec` reads a file's entry
 * through these very constructors, so a shape in code and one in a file are
 * one vocabulary and move between the two untranslated. Asked in the second
 * language audit (2026-12-01) and kept.
 */
GLOBAL.Field = {
    /*
     * The kinds a field can be, by the name a `.record` file spells: `text`,
     * `int`, `number`, `decimal`, `bool`, `date`, `time`, `datetime`, `bytes`,
     * `list`, `enum`, `record`.  A dialog that edits a shape offers them from
     * here, so a kind added to this table appears there with no other change --
     * and this is the same list a refusal names when a spec misspells one.
     */
    /**
     * every kind a field can be, by name
     * @returns {string[]}
     */
    Kinds: () => ownKeys(FIELD_KINDS).slice(),

    /*
     * A field from the object a `.record` file holds for one -- the same road
     * the file's loader takes (`fieldOfSpec`), published so a program can build
     * or check a spec, and so a dialog that edits a shape asks the runtime
     * rather than keeping a second copy of the rules.
     */
    /**
     * a field from the object a `.record` file holds for one, refusing what a
     * class body refuses
     */
    Spec: (spec) => fieldOfSpec(spec, "Field.Spec"),

    /**
     * a string. Options: `required`, `max` (characters)
     * @options required, max, as, def, key, attribute, always
     */
    Text:     (options = undefined) => makeField("text",     options),
    /**
     * a whole number. Options: `required`, `min`, `max`
     * @options required, min, max, as, def, key, attribute, always
     */
    Int:      (options = undefined) => makeField("int",      options),
    /**
     * a number. Options: `required`, `min`, `max`, `decimals`. **`decimals`
     * rounds the double**, as `Math.round(v * 10^n) / 10^n` does, so a value
     * whose double sits below the half rounds down: `1.005` comes out `1` and
     * `8.575` comes out `8.57`, where `Decimal("1.005").Round(2)` is `1.01`. An
     * amount that has to round the way it is written is a `Field.Decimal`
     * @options required, min, max, decimals, as, def, key, attribute, always
     */
    Number:   (options = undefined) => makeField("number",   options),
    /**
     * `"YYYY-MM-DD"`, checked against the calendar. Options: `required`
     * @options required, as, def, key, attribute, always
     */
    Date:     (options = undefined) => makeField("date",     options),
    /**
     * `"HH:MM"` or `"HH:MM:SS"`. Options: `required`, `min`, `max`
     * @options required, min, max, as, def, key, attribute, always
     */
    Time:     (options = undefined) => makeField("time",     options),
    /**
     * `"YYYY-MM-DDTHH:MM"` or `"...:SS"` — a date and a time — with `Z` or
     * `+HH:MM` when the moment has a zone, kept as written. Options:
     * `required`, `min`, `max` (local time only)
     * @options required, min, max, as, def, key, attribute, always
     */
    DateTime: (options = undefined) => makeField("datetime", options),
    /**
     * a [`Bytes`](docs/reference/globals/Bytes.md) — a file in a record.
     * Options: `required`, `max` (bytes)
     * @options required, max, as, def, key, attribute, always
     */
    Bytes:    (options = undefined) => makeField("bytes",    options),

    /*
     * The default may come first, because it is the whole of what a boolean
     * field says -- `Field.Bool(true)` -- or among the options, as every other
     * field takes it -- `Field.Bool({ def: true, as: "on" })`. Both are read,
     * and what is neither is refused: the options handed first used to be
     * taken for the default (`{...} === true` is false) and lost with it, so
     * `Field.Bool({ as: "singleInstance" })` read a key nobody wrote, in
     * silence; and a `def` among the options was overwritten by the absent
     * first argument.
     */
    /**
     * `true`/`false`, and SQL's `0`/`1`. Where it starts is `def`: the first
     * argument (`Field.Bool(true)`) or an option (`Field.Bool({ def: true })`),
     * not both
     * @options def, as, key, attribute, always
     */
    Bool: (def = undefined, options = undefined) => {
        if (def !== null && typeof def === "object" && !Array.isArray(def) &&
            options === undefined) {
            options = def;
            def = undefined;
        }
        if (def !== undefined && typeof def !== "boolean")
            throw new TypeError("Field.Bool: the default is true or false -- " +
                                "Field.Bool(true), or Field.Bool({ def: true, ... })");
        if (options && options.def !== undefined) {
            if (def !== undefined)
                throw new TypeError("Field.Bool: the default is given twice, " +
                                    "first and as 'def'");
            if (typeof options.def !== "boolean")
                throw new TypeError("Field.Bool: 'def' is true or it is false");
            def = options.def;
        }
        return makeField("bool", options, { def: def === true });
    },

    /* The values it accepts, which is also what PropertyOptions hands to
     * whoever is editing it -- the same thing BTA_CLASS_ENUM does in C, and for
     * the same reason: the list cannot drift from what the setter takes. */
    /**
     * one of `values`, starting at `def`. Options: `required`
     * @options required, as, key, attribute, always
     */
    Enum: (values, def = undefined, options = undefined) => {
        if (!Array.isArray(values) || values.length === 0)
            throw new TypeError("Field.Enum: expected a list of values");
        /* A default outside the list is a field nothing can read without
         * complaining, and it would go unnoticed until something did. */
        if (def !== undefined && !values.includes(def))
            throw new RangeError(`Field.Enum: '${def}' is not one of ` +
                                 `${values.join(", ")}`);
        return makeField("enum", options, {
            options: values.slice(),
            def: def !== undefined ? def : values[0],
        });
    },

    /*
     * A field with a fixed number of decimal places, held exactly.
     *
     * `Field.Decimal({ decimals: 2 })` is a money field -- there is no separate
     * `Money`, because money *is* a decimal with two places and saying so is one
     * word rather than a second name for the same thing.
     *
     * The places are the field's and not the value's: a column of prices all
     * show two, so `19.9` arriving from anywhere becomes `19.90` and a total is
     * not a ragged column.  It is what `NUMERIC(12,2)` means in a database and
     * what the `decimals` of a `.form` will mean when a control is bound to one.
     */
    /**
     * a [`Decimal`](docs/reference/globals/Decimal.md) at a fixed scale.
     * Options: `required`, `min`, `max`, `decimals` (2 by default), `def`
     * (rounded to those places). A value
     * with more places is **rounded** to them, away from zero: an assignment
     * does it in silence, and `Load` says so in `Problems` (`Price: 19.999
     * has 3 decimal places, the field 2 -- rounded to 20.00`), since the next
     * save writes the rounded value over the file's
     * @options required, min, max, decimals, def, as, key, attribute, always
     */
    Decimal: (options = undefined) => {
        const places = options && options.decimals !== undefined ? options.decimals : 2;
        const rest   = {};

        for (const key in options || {})
            if (key !== "decimals" && key !== "def") rest[key] = options[key];

        /*
         * `def` is what it starts from, at its own scale, like every other
         * kind's: `new Decimal(def, places)` rounds the value to those places,
         * which is this field's own rule applied to its start.  It used to be
         * dropped in silence -- the extra below overwrote whatever was given
         * with a zero -- and a `.record` file with a decimal default is what
         * needed it.
         */
        const def = options && options.def !== undefined
                  ? new Decimal(options.def, places)
                  : new Decimal("0", places);

        const field = makeField("decimal", rest, { places, def });
        return field;
    },

    /*
     * A record inside a record: an address in a customer, and -- through
     * `Field.List` -- the lines of an invoice.
     *
     *     Address: Field.Record(Address),                  // starts at null
     *     Billing: Field.Record(Address, { def: {} }),     // starts empty
     *     Origin:  Field.Record(Address, { def: { City: "CABA" } }),
     *     Parent:  Field.Record(() => Category),           // contains itself
     *
     * It starts at **null**, which is what lets a shape contain itself and what
     * a file means by a key that is not there.  `def` is how a record that
     * always has one says so, and it is not a special option -- every kind
     * takes `def`, and a Field.Record that ignored it would be the odd one out.
     * Do not ask for it on a shape that contains itself: that is the forever
     * this default exists to avoid.
     *
     * The class, or a thunk for the recursive case; see recordClass for why the
     * thunk cannot be avoided.
     */
    /**
     * another record: the class, or `() => the class` for a shape that contains
     * itself. Starts at `null`. Options: `required`
     * @options required, as, def, key
     */
    Record: (of, options = undefined) => {
        const field = makeField("record", options);

        if (isRecordClass(of))             field.of   = of;
        else if (typeof of === "function") field.make = of;
        else throw new TypeError("Field.Record: expected a Record class, or " +
                                 "() => the class for a shape that contains " +
                                 "itself");
        return field;
    },

    /**
     * an array, each entry through `item` — a `Field` or a `Record` class.
     * Options: `required`, `max`
     * @options required, max, as, def, key, in, element
     */
    List: (item, options = undefined) => {
        /*
         * A Record class is accepted where a field is expected, so a detail is
         * `Field.List(Line)` and not `Field.List(Field.Record(Line))`.  The
         * long spelling stays legal -- a record field *is* a field, and
         * refusing it here would be arbitrary -- but the short one is the one
         * to write: it loses nothing, since a `def` on the entries of a list
         * means nothing and `max` and `required` belong to the list.
         */
        if (typeof item === "function") item = GLOBAL.Field.Record(item);
        if (!item || item.__field !== true)
            throw new TypeError("Field.List: expected a Field or a Record " +
                                "class for its entries");
        return makeField("list", options, { item });
    },
};

/* ------------------------------------------------------------ .record files
 *
 * **A record's shape as a file**, beside the class, the way a form's tree is a
 * `.form` beside its class: `Customer.record` next to a `Customer.js` that
 * declares `class Customer extends Record {}` and the behaviours, if any.  The
 * `static Fields` block stays the code-only path -- a record with no file is
 * legal and built in code, exactly as a form with no `.form` is -- and a class
 * with **both** is refused: two shapes that can disagree is what the file
 * exists to avoid.
 *
 * The document is a `bta-record/1` object:
 *
 *     { "format": "bta-record/1", "class": "Customer", "naming": "snake",
 *       "fields": {
 *         "Name":     { "kind": "text",   "required": true, "max": 80 },
 *         "Balance":  { "kind": "number", "decimals": 2, "min": 0 },
 *         "Category": { "kind": "enum",   "values": ["Retail", "Wholesale"] },
 *         "Lines":    { "kind": "list",   "of": "Line" },
 *         "Since":    { "kind": "date" }
 *       } }
 *
 * A field's options are the ones its `Field.*` constructor takes, spelled the
 * same -- and they are read **through** those constructors and not beside
 * them, so a file refuses what a class body refuses, with the same sentence.
 * The two arguments that are positional in code are named here: `values` for
 * an enum and `of` for what a record or a list holds -- a Record class's name,
 * or a field of its own for the entries of a list of simple values.  A name
 * resolves the way any name does and **at first use of the class**, which is
 * what lets a shape contain itself: `of` naming the class being declared is
 * legal.
 */
const RECORD_FORMAT = "bta-record/1";

/* The field a spec builds, with `where` in front of whatever it refuses, so
 * the sentence names the file and the field and not only the option. */
function fieldOfSpec(spec, where) {
    try {
        return buildFieldOfSpec(spec, where);
    } catch (e) {
        const said = e && e.message !== undefined ? e.message : String(e);
        const Type = e instanceof TypeError ? TypeError
                   : e instanceof RangeError ? RangeError : Error;
        throw new Type(`${where}: ${said}`);
    }
}

/* Everything that is not the kind or one of the two named arguments: exactly
 * what the constructor's `opts` is.  `values` and `of` are named arguments
 * *only for the kinds that take them* -- on any other kind they are what they
 * are, an option nobody declared, and the constructor refuses them by name. */
function optionsOfSpec(spec, kind) {
    const out = {};
    for (const key in spec) {
        if (key === "kind") continue;
        if (key === "values" && kind === "enum") continue;
        if (key === "of" && (kind === "record" || kind === "list")) continue;
        out[key] = spec[key];
    }
    return out;
}

function withoutDef(opts) {
    const out = {};
    for (const key in opts) if (key !== "def") out[key] = opts[key];
    return out;
}

/* The class a name holds, resolved lazily and checked: `of` is a Record class
 * here, and a typo names the file and the field it was written in. */
function recordOfSpecName(name, where) {
    let got;
    try {
        got = resolveName(name);
    } catch (e) {
        throw new TypeError(`${where}: '${name}' is not a class`);
    }
    if (!isRecordClass(got))
        throw new TypeError(`${where}: '${name}' is not a Record class`);
    return got;
}

function buildFieldOfSpec(spec, where) {
    if (!spec || typeof spec !== "object" || Array.isArray(spec))
        throw new TypeError("expected an object with a kind");

    const kind = spec.kind;
    if (typeof kind !== "string" || !hasOwn.call(FIELD_KINDS, kind))
        throw new RangeError(`'${kind}' is not one of ` +
                             ownKeys(FIELD_KINDS).join(", "));

    const opts = optionsOfSpec(spec, kind);

    const simple = { text: Field.Text, int: Field.Int, number: Field.Number,
                     decimal: Field.Decimal, date: Field.Date, time: Field.Time,
                     datetime: Field.DateTime, bytes: Field.Bytes };
    if (hasOwn.call(simple, kind)) return simple[kind](opts);

    if (kind === "bool") {
        if (opts.def !== undefined && typeof opts.def !== "boolean")
            throw new TypeError("'def' is true or it is false");
        return Field.Bool(opts.def === true, withoutDef(opts));
    }

    if (kind === "enum")
        return Field.Enum(spec.values, opts.def, withoutDef(opts));

    if (kind === "record") {
        if (typeof spec.of !== "string" || !spec.of)
            throw new TypeError("'of' is the class's name");
        return Field.Record(() => recordOfSpecName(spec.of, where), opts);
    }

    /* list */
    if (typeof spec.of === "string" && spec.of)
        return Field.List(() => recordOfSpecName(spec.of, where), opts);
    if (spec.of && typeof spec.of === "object" && !Array.isArray(spec.of))
        return Field.List(buildFieldOfSpec(spec.of, where), opts);
    throw new TypeError("'of' is what the entries are: a Record class's name, " +
                        "or a field for the entries");
}

/* What a kind starts from by itself: what a `def` equal to this is not a
 * decision, and is not written down. */
function specStart(field) {
    if (field.kind === "enum")    return field.options[0];
    if (field.kind === "decimal") return new Decimal("0", field.places);
    return FIELD_KINDS[field.kind].def;
}

function sameSpecValue(a, b) {
    if (a === b) return true;
    if (a instanceof Decimal && b instanceof Decimal) return `${a}` === `${b}`;
    if (Array.isArray(a) && Array.isArray(b))
        return a.length === b.length && a.every((v, i) => sameSpecValue(v, b[i]));
    if (a && b && typeof a === "object" && typeof b === "object")
        return JSON.stringify(a) === JSON.stringify(b);
    return false;
}

/* A `def` as the document writes it: the plain value, and a **refusal** for
 * what a document cannot hold -- a `Bytes` default has no JSON spelling, and a
 * silent `null` would be a shape that changed when it was saved. */
function writableSpecValue(v, where) {
    if (v === null || typeof v === "string" || typeof v === "number" ||
        typeof v === "boolean")
        return v;
    if (Array.isArray(v)) return v.map((x) => writableSpecValue(x, where));
    if (v instanceof Decimal) return `${v}`;
    if (typeof v === "object" && !(v instanceof Bytes)) {
        const out = {};
        for (const key in v) out[key] = writableSpecValue(v[key], where);
        return out;
    }
    throw new TypeError(`${where}: its default cannot be written in a ` +
                        `.record file`);
}

/* The name a document spells a record's class with; an anonymous one cannot be
 * written down, and a shape that cannot be read back is not written. */
function recordNameOf(field, where) {
    const name = recordClass(field).name;
    if (!name)
        throw new TypeError(`${where}: its Record class has no name, so a ` +
                            `.record file cannot name it`);
    return name;
}

/* A field as the document writes it -- the inverse of `fieldOfSpec`, and the
 * reason a shape built in code can become a file. */
function specOfField(field, where) {
    const spec = { kind: field.kind };

    for (const key in field) {
        if (key === "__field" || key === "kind" || key === "def" ||
            key === "places" || key === "options" || key === "item" ||
            key === "of" || key === "make")
            continue;
        spec[key] = field[key];
    }

    if (field.kind === "enum")
        spec.values = field.options.slice();
    else if (field.kind === "record")
        spec.of = recordNameOf(field, where);
    else if (field.kind === "list")
        spec.of = field.item.kind === "record"
                ? recordNameOf(field.item, `${where}.of`)
                : specOfField(field.item, `${where}.of`);
    else if (field.kind === "decimal" && field.places !== 2)
        spec.decimals = field.places;      /* `places` is the field's, `decimals` the file's */

    if (!sameSpecValue(field.def, specStart(field)))
        spec.def = writableSpecValue(field.def, where);
    return spec;
}

GLOBAL.Record = class Record {
    /* The values, by property name.  Private is the point: the setter is the
     * only way in. */
    #d = {};
    /* What Load could not accept... */
    #p = [];
    /* ...and the keys of the file this record does not describe, kept so writing
     * it back does not throw away what it did not understand.  A config file
     * carrying a key from a newer version must survive being saved by an older
     * one. */
    #x = {};

    /* Constructor -> its fields, merged down the class chain.  Prepared on the
     * first construction, because nothing else knows when a class was declared;
     * cached the way defaultsFor caches, and keyed by the constructor for the
     * same reason -- two classes may share a name. */
    static #ready = new Map();

    static #fieldsOf(ctor) {
        const done = Record.#ready.get(ctor);
        if (done) return done;

        /* Parent first, so a subclass *adds* to its parent's fields rather than
         * hiding them, which is what a plain static would do. */
        const chain = [];
        for (let c = ctor; c && c !== Record; c = prototypeOf(c)) chain.unshift(c);

        const fields = {};
        for (const c of chain) {
            const own  = ownDescriptor(c, "Fields");
            let   path = "";

            /* A class that declares its fields in code is only asked whether
             * a file claims it too; two files claiming the name are not its
             * problem, since it reads neither. */
            if (own) {
                try { path = Record.#fileOf(c); } catch (e) { path = ""; }
            } else {
                path = Record.#fileOf(c);
            }

            /* Two shapes that can disagree: the file is where the shape lives
             * when there is one, and a class that declares both is told so
             * rather than one of them silently winning. */
            if (own && path)
                throw new Error(`${c.name} declares Fields and has ${path}: ` +
                                `the shape lives in one place`);

            let declared = null;

            if (own) {
                /* `static get Fields()` used to declare **nothing, silently**:
                 * a getter's descriptor has no `value`, so the loop below ran
                 * over `undefined` and the class came out with no fields at
                 * all.  It is a tempting way to write a shape that contains
                 * itself -- the getter defers the class body's own name until
                 * it is bound -- so it is refused out loud rather than found
                 * later.  The thunk is the way: `Field.List(() => MenuItem)`. */
                if (!own.value || typeof own.value !== "object")
                    throw new TypeError(`${c.name}.Fields must be a static ` +
                                        `object of Fields; a getter (or ` +
                                        `anything else) here declares nothing`);
                declared = own.value;
            } else if (path) {
                declared = Record.#fieldsFromFile(c, path);
            }

            /* Inherited: already taken. */
            if (!declared) continue;

            for (const name in declared) fields[name] = declared[name];
        }

        const naming = ctor.Naming || "same";
        if (typeof naming !== "string" || !hasOwn.call(NAMINGS, naming))
            throw new RangeError(`${ctor.name}.Naming: '${naming}' is not one of ` +
                                 `${ownKeys(NAMINGS).join(", ")}`);

        for (const name in fields) {
            const field = fields[name];
            if (!field || field.__field !== true)
                throw new TypeError(`${ctor.name}.Fields.${name} is not a Field`);

            /* A field declared twice -- once in `Fields` or its `.record`, and
             * once as a hand-written accessor -- would have one of them
             * silently win.  Say so instead. */
            if (ownDescriptor(ctor.prototype, name))
                throw new Error(`${ctor.name}.${name} is declared (Fields or ` +
                                `its .record) and also written by hand: pick one`);

            /*
             * A thunk is resolved **here** and not when data first flows through
             * the field.  `Field.List(() => Nde)` is a typo, and the rule in
             * this class is that a declaration answers for itself when the class
             * is first used; an empty list never touches its entries' shape, so
             * without this a mistyped thunk waited for the first entry.
             *
             * Safe at this point, which is the whole reason the thunk exists:
             * #fieldsOf runs on the first *construction*, so the class body has
             * finished and its own name is bound.
             */
            if (field.kind === "record") recordClass(field);
            if (field.kind === "list" && field.item.kind === "record")
                recordClass(field.item);

            /*
             * A default the field itself would refuse -- `Field.Int({min: 1})`,
             * which starts at 0 -- is a record that is invalid before anyone
             * touches it, and nothing would say so until something read it.
             * `required` is the exception: what a field starts from is empty by
             * definition.
             */
            let start;
            try {
                start = freshDefault(field);
                fieldValue(field, name, start, true);
            } catch (e) {
                /*
                 * Built once and named from `start`, because for a record field
                 * `freshDefault` is where the seed is *constructed* -- so it can
                 * be the very thing that threw, and asking for it a second time
                 * inside this catch threw again and carried the wrapping away.
                 * The raw message came out with no class and no field in it.
                 */
                const said = start === undefined ? "" : ` ${JSON.stringify(start)}`;
                throw new RangeError(`${ctor.name}.${name}: its default${said} ` +
                                     `is not a value it accepts -- ${e.message}`);
            }

            defineProperty(ctor.prototype, name, {
                configurable: true,
                get()  { return this.#d[name]; },
                set(v) { this.#d[name] = fieldValue(field, name, v); },
            });
        }

        Record.#ready.set(ctor, fields);
        return fields;
    }

    /* The class's `.record` file, "" when it is built in code: the one
     * beside the class's own file, then the runtime's index, keyed the way a `.form` is (qualified name, then the bare
     * one), and its own table per thread. */
    static #fileOf(ctor) {
        return ctor.name ? findRecordFile(ctor.name, ctor) : "";
    }

    /*
     * The fields the class's file declares.
     *
     * Everything a document may say wrong is refused here, with the file and
     * the field in the sentence: the format, the class it claims to be, the
     * naming, and then each field -- through the constructors above, which is
     * where a misspelt option is refused by name.
     */
    static #fieldsFromFile(ctor, path) {
        let src;
        try {
            src = File.Load(path);
        } catch (e) {
            throw new Error(`${path}: ${e.message}`);
        }

        let doc;
        try {
            doc = JSON.parse(src);
        } catch (e) {
            throw new Error(`${path}: ${e.message}`);
        }

        if (!doc || typeof doc !== "object" || Array.isArray(doc))
            throw new TypeError(`${path}: expected an object`);

        if (doc.format !== RECORD_FORMAT)
            throw new RangeError(`${path}: format is '${doc.format}', expected ` +
                                 `'${RECORD_FORMAT}'`);
        if (doc.class !== ctor.name)
            throw new RangeError(`${path}: declares class '${doc.class}'`);

        if (doc.naming !== undefined) {
            if (typeof doc.naming !== "string" || !hasOwn.call(NAMINGS, doc.naming))
                throw new RangeError(`${path}: naming '${doc.naming}' is not one ` +
                                     `of ${ownKeys(NAMINGS).join(", ")}`);
            const own = ownDescriptor(ctor, "Naming");
            if (own && own.value !== doc.naming)
                throw new Error(`${ctor.name} declares Naming '${own.value}' and ` +
                                `${path} says '${doc.naming}'`);
            if (!own) ctor.Naming = doc.naming;
        }

        if (!doc.fields || typeof doc.fields !== "object" ||
            Array.isArray(doc.fields))
            throw new TypeError(`${path}: 'fields' is an object of fields`);

        const out = {};
        for (const name in doc.fields)
            out[name] = fieldOfSpec(doc.fields[name], `${path}: ${name}`);
        return out;
    }

    #fields() { return Record.#fieldsOf(this.constructor); }

    #naming() { return NAMINGS[this.constructor.Naming || "same"]; }

    #fileKey(name, field) {
        return field.as || this.#naming()(name);
    }

    constructor(values) {
        const fields = this.#fields();
        for (const name in fields) this.#d[name] = freshDefault(fields[name]);

        /*
         * `--strict`: a record is its shape, so a name the shape does not have
         * is a typo and not a new field. The fields are accessors on the
         * prototype, so `row.Name = "x"` still goes through its setter after
         * this; what it refuses is `row.Nmae = "x"` -- the own property that
         * would be written once and read never. Sealed before `Apply`, so a
         * constructor's own bag is checked too. Off unless the mode is on.
         */
        sealObject(this);
        if (values) this.Apply(values);
    }

    /*
     * A bag of values, assigned -- through the setters, so every one of them is
     * checked.  Keyed by **property** name; `Load` is the one that reads a file's
     * names.
     */
    /**
     * assigns each property of a plain object to the field of the same name,
     * through the fields' own checks
     */
    Apply(values) {
        for (const key in values) this[key] = values[key];
        return this;
    }

    /*
     * The record as a plain object, ready for JSON.  Fields left at what they
     * start from are omitted -- a file records decisions, which is the same rule
     * a .form follows -- and `Serialize(true)` writes every one of them, for the
     * reader who is a contract rather than this class.
     *
     * Keys the file had and this record does not describe come back out, after
     * the ones it does.
     */
    /* The records this serialisation has already passed through.  A record
     * that actually holds itself would recurse forever, and JSON cannot hold a
     * cycle anyway -- so it becomes a sentence.  Here rather than a parameter
     * of Serialize because the public surface is `Serialize(all)` and a
     * bookkeeping argument would be part of it. */
    static #open = null;

    /**
     * a plain object — **what differs from the start**, or everything with
     * `true`
     * @returns {object}
     */
    Serialize(all) {
        const fields = this.#fields();
        const out    = {};
        const top    = !Record.#open;

        if (top) Record.#open = new Set();
        try {
            if (Record.#open.has(this))
                throw new RangeError(`${this.constructor.name} contains itself`);
            Record.#open.add(this);

            for (const name in fields) {
                const field = fields[name];
                const v     = this.#d[name];
                if (!all && Record.#atDefault(v, field)) continue;

                out[this.#fileKey(name, field)] = Record.#plain(v, all);
            }
            for (const key in this.#x) out[key] = this.#x[key];

            Record.#open.delete(this);
            return out;
        } finally {
            if (top) Record.#open = null;
        }
    }

    /*
     * One value, as JSON holds it: a child record serialises itself, keeping
     * its own naming rule and its own unknown keys, and a decimal goes out as
     * its own text -- the one shape it reads back from exactly, since a JSON
     * number would be a double again.
     *
     * A list goes through element by element rather than being copied whole,
     * which it used to be: `slice()` handed a list of decimals out as decimal
     * *objects*, and only a list of plain values ever survived the trip.
     */
    static #plain(v, all) {
        if (v instanceof Record)  return v.Serialize(all);
        if (v instanceof Decimal) return `${v}`;
        /* Base64, because a JSON file has no other way to hold a file -- and
         * because `Field.Bytes` reads that string back as the same bytes.
         * Explicit here for the same reason a decimal is: `Serialize` answers a
         * plain object, and a `Bytes` in it would not be one. */
        if (v instanceof Bytes)   return v.ToBase64();
        if (Array.isArray(v))     return v.map((x) => Record.#plain(x, all));
        return v;
    }

    /* Is this what the field starts from, and so not a decision the file has to
     * record?  Records compare by what they say: `sameValue` would fall to
     * identity on them, and a seeded `def` builds a new record every time it is
     * asked for -- so an untouched child would be written on every save, each
     * one "different" from its own default. */
    static #atDefault(v, field) {
        const def = freshDefault(field);

        if (v instanceof Record || def instanceof Record) {
            return v instanceof Record && def instanceof Record &&
                   JSON.stringify(v) === JSON.stringify(def);
        }
        /* Empty is what a bytes field starts from, whoever built the empty:
         * `sameValue` would fall to identity, so a field assigned its own kind
         * of nothing would be written into every file. */
        if (v instanceof Bytes || def instanceof Bytes)
            return v instanceof Bytes && v.Length === 0;
        /*
         * A list starts empty, and comparing it through `sameValue` would
         * `JSON.stringify` **every item** -- for a plan of eight thousand tasks
         * that was a full `Serialize` of the shape on every save, to answer a
         * question `length` answers. A non-empty `def` is still compared by
         * value below.
         */
        if (Array.isArray(def) && def.length === 0)
            return Array.isArray(v) && v.length === 0;
        return sameValue(v, def);
    }

    /* So JSON.stringify(record) and File.SaveJson(path, record) are the record
     * and not the empty object the private bag would otherwise show. */
    toJSON() { return this.Serialize(); }

    /*
     * A copy, for the dialog that edits one: working on a copy is what makes
     * Cancel cost nothing, and it is what every editor here does with what it was
     * handed.  Written and read back rather than reaching into the bag, so a copy
     * is exactly what saving and loading the file would have produced -- keys this
     * record does not describe included.
     */
    /** a copy, which is what a dialog edits so that Cancel costs nothing */
    Clone() { return this.constructor.Load(this.Serialize(true)); }

    /*
     * What is wrong with what it holds, as a list of complaints, without
     * throwing.  Assigning is checked one field at a time and stops at the first
     * bad one; a file wants all of them at once, and so does anything showing a
     * form's worth of errors.
     */
    /**
     * what is wrong with what the record holds **now** — a different question,
     * and the one a form asks before saving
     * @returns {string[]}
     */
    Validate() { return Record.#complaints(this, ""); }

    /*
     * The recursive half.  `fieldValue` stops at the first bad member, which is
     * what a *setter* should do and the opposite of what a report should: a
     * quote with three bad lines has to answer with three, so a child answers
     * for itself and its complaints arrive with the path in front of them --
     * `Lines[2].Price: 0 at least, got -5`.
     *
     * The path is the **property** name and not the file's spelling, because it
     * is what whoever wrote the record reads, and what a bound control will
     * name.  The shape of it is `Columns[2]` in `bta_table.c`, which validates
     * a list of records by hand for one property; this is that, once.
     */
    static #complaints(rec, path) {
        const fields = rec.#fields();
        const out    = [];

        for (const name in fields) {
            const field = fields[name];
            const v     = rec.#d[name];
            const at    = path + name;

            if (v instanceof Record) {
                out.push(...Record.#complaints(v, `${at}.`));
                continue;
            }
            if (field.kind === "list" && field.item.kind === "record") {
                /* The list's own rules first: they are about the list, and a
                 * complaint about an entry is not one of them. */
                if (field.required && v.length === 0)
                    out.push(`${at} is required`);
                if (field.max !== undefined && v.length > field.max)
                    out.push(`${at}: ${field.max} entries at most, ` +
                             `got ${v.length}`);

                v.forEach((entry, i) => {
                    if (entry instanceof Record)
                        out.push(...Record.#complaints(entry, `${at}[${i}].`));
                    else
                        out.push(`${at}[${i}] is not a ` +
                                 `${recordClass(field.item).name}`);
                });
                continue;
            }
            try {
                fieldValue(field, at, v);
            } catch (e) {
                out.push(e.message);
            }
        }
        return out;
    }

    /*
     * **The report of one `Load`**: what the file said that could not be taken.
     * Read-only, so no serialiser will ever try to write it back.
     *
     * It is not the state of the record and it does not become it. Ask it once,
     * after `Load`, and act on it then -- a value the file lost is a value that
     * gets written over by the next save, and this is the only place that says
     * so. Nothing clears it afterwards: not assigning to the field, not saving,
     * not saving successfully. It is a record of an act of reading, and that act
     * is over.
     *
     * **`Validate()` is the state**, recomputed every time, and it is what a
     * Save button and an error marked beside a field must ask. This used to be
     * `Problems` *plus* `Validate()`, and the two ways that was wrong are worth
     * keeping written down:
     *
     *   - a form that validated with `Problems` refused to save a record the
     *     user had already fixed, and showed `Name is required` against a field
     *     with a name in it;
     *   - and the same complaint arrived twice whenever both halves spoke about
     *     one field, which nesting multiplied -- a hundred bad rows, two hundred
     *     sentences.
     *
     * A caller that wants both says so: `rec.Problems.concat(rec.Validate())`.
     * Two of the three in this tree do, and being able to see which is the point.
     */
    /**
     * **the report of one `Load`**: what the file said that could not be
     * taken, `[]` when everything fit. It stays on the record and nothing
     * clears it; what the record holds *now* is `Validate()`
     */
    get Problems() { return Record.#fileProblems(this, ""); }

    /*
     * The file's half, reaching through children.  A child's `#p` is private to
     * the class and this is inside it, which is the whole reason the mapping
     * lives here rather than in a library: nothing outside `Record` can see
     * what a nested record could not take from its file.
     *
     * The path in front of a child's complaint is what makes it findable at all:
     * `Lines[2].Price: 0 at least, got -5 -- left at "0.00"` says which entry of
     * which field the file could not be read into.
     */
    static #fileProblems(rec, path) {
        const fields = rec.#fields();
        const out    = rec.#p.map((p) => `${path}${p}`);

        for (const name in fields) {
            const v = rec.#d[name];

            if (v instanceof Record) {
                out.push(...Record.#fileProblems(v, `${path}${name}.`));
            } else if (Array.isArray(v)) {
                v.forEach((entry, i) => {
                    if (entry instanceof Record)
                        out.push(...Record.#fileProblems(
                            entry, `${path}${name}[${i}].`));
                });
            }
        }
        return out;
    }

    /**
     * the fields, as a widget answers its properties
     * @returns {string[]}
     */
    PropertyNames() { return ownKeys(this.#fields()); }

    /* The values a field accepts, or none -- the same answer a widget gives, so
     * a property grid can edit a record without being told it is one. */
    /**
     * the values a field accepts, as a widget answers them — an `Enum`'s list
     */
    PropertyOptions(name) {
        const field = this.#fields()[name];
        return field && field.options ? field.options.slice() : [];
    }

    /*
     * What a field is, for whoever has to map it onto something else.
     *
     *   Kind    the field's kind, as `Field.<Kind>` spelled in lower case
     *   Column  what it is called in a file -- and so in a row, which is the
     *           same question: `as`, or the record's `Naming` rule applied
     *   Key     whether it is part of the record's identity
     *
     * Three, because three is what `Table` reads.  It is the generalisation of
     * `PropertyOptions`, and the two coexist rather than one replacing the
     * other: a property grid asks what a field *accepts*, and a mapper asks what
     * it *is*.
     *
     * `undefined` for a name that is not a declared field, which is the honest
     * answer for a hand-written accessor: it is a field a program can read and
     * not one this class knows the shape of.
     */
    /**
     * `{ Kind, Column, Key }`: what a field *is*, for whoever maps it onto
     * something else
     * @returns {{ Kind, Column, Key }}
     */
    PropertyInfo(name) {
        const field = this.#fields()[name];

        if (!field)
            return undefined;
        return {
            Kind:   field.kind,
            Column: this.#fileKey(name, field),
            Key:    field.key === true,
        };
    }

    /* One line per field, for reading with eyes rather than with a parser. */
    /** what it holds, one field per line, as text: `Console.WriteLine(r.Dump())` shows it */
    Dump() {
        const fields = this.#fields();
        const lines  = [`${this.constructor.name}`];

        for (const name in fields) {
            lines.push(`  ${name} = ${JSON.stringify(this.#d[name])}`);
        }
        for (const complaint of this.Problems) lines.push(`  ! ${complaint}`);
        return lines.join("\n");
    }

    /*
     * Where the class's shape is declared, when it is declared in a file: the
     * index is the one that finds a class's `.form`, with the other extension,
     * so a project's folders spell a qualified name the same way in both.
     *
     * It is also what the loader above asks, which is why a `Task` worker
     * installs the same hook: a record whose shape lives in a file is read on
     * whichever thread constructs one.
     */
    /**
     * the `.record` file that declares this type's fields, or `""` when the
     * shape is built in code. **The file**, because it is a document like a
     * `.form`: what the tree shows and a dialog edits. Two files claiming the
     * class refuse by name
     * @returns {string}
     */
    static File(type) {
        if (!isRecordClass(type))
            throw new TypeError("Record.File(type) expects a Record class");
        return Record.#fileOf(type);
    }

    /*
     * The shape as the document a `.record` file holds -- the inverse of what
     * a file loads, so a class built in code can be written to a file, and a
     * file read back, without either losing anything.
     *
     * A `def` equal to what its kind starts from is left out, the way the
     * serialiser leaves out a field at its start: the document records the
     * decisions.
     */
    /**
     * the type's shape as the document a `.record` file holds, ready for
     * `JSON.stringify`
     * @returns {object}
     */
    static Shape(type) {
        if (!isRecordClass(type))
            throw new TypeError("Record.Shape(type) expects a Record class");

        const fields = Record.#fieldsOf(type);
        const out    = { format: RECORD_FORMAT, class: type.name };
        const naming = type.Naming || "same";

        if (naming !== "same")
            out.naming = naming;

        out.fields = {};
        for (const name in fields)
            out.fields[name] = specOfField(fields[name], name);
        return out;
    }

    /*
     * A file, read.  Lenient on purpose: a value it cannot accept leaves the
     * field at what it starts from and goes on the record's Problems, so one bad
     * key does not cost the other twenty -- and a project.btp with a broken
     * `startup` can still be opened and fixed.
     *
     * This is the only door past the setters, and it is in here: an application
     * holds no key to the bag.
     */
    /**
     * a record from a file's object, read **leniently**: what fits is taken and
     * what does not is reported in the record's `Problems`. **Nothing throws
     * for a field that does not fit** -- a file an older version of the
     * program wrote still opens -- so read `Problems` right after, when what
     * the file lost matters
     */
    static Load(json) {
        const rec = new this();

        if (!json || typeof json !== "object" || Array.isArray(json)) {
            const got = json === null ? "null" : typeof json;
            rec.#p.push(`expected an object, got ${got}`);
            return rec;
        }

        const fields = rec.#fields();
        const taken  = {};

        for (const name in fields) {
            const field = fields[name];
            const key   = rec.#fileKey(name, field);

            taken[key] = true;
            /* Own keys only: a field whose file key is `toString` would
             * otherwise read Object.prototype's function for a file that does
             * not carry the key, and complain about one nobody wrote. */
            if (!hasOwn.call(json, key)) continue;

            /*
             * A child is **loaded and not assigned**: assigning would go through
             * its setters and stop at its first bad member, so one bad price
             * would cost the rest of that line -- the same leniency this method
             * exists for, one level down.  A child that could not take
             * something keeps its own complaint, and Problems reaches it.
             */
            const v = json[key];

            if (field.kind === "record") {
                if (v === null || v === undefined) continue;
                if (typeof v !== "object" || Array.isArray(v)) {
                    rec.#p.push(`${name}: expected an object, got ${typeof v}`);
                    continue;
                }
                rec.#d[name] = recordClass(field).Load(v);
                continue;
            }
            if (field.kind === "list" && field.item.kind === "record") {
                if (!Array.isArray(v)) {
                    rec.#p.push(`${name}: expected a list, got ${typeof v}`);
                    continue;
                }
                const of = recordClass(field.item);

                /* An entry that is not an object is answered here rather than
                 * inside the child, so every sentence in `#p` is already
                 * `Something: complaint` and the parent can put a path in front
                 * of it without producing `Lines[1].expected an object`. */
                rec.#d[name] = v.map((entry, i) => {
                    if (!entry || typeof entry !== "object" ||
                        Array.isArray(entry)) {
                        rec.#p.push(`${name}[${i}]: expected an object, got ` +
                                    `${entry === null ? "null" : typeof entry}`);
                        return new of();
                    }
                    return of.Load(entry);
                });
                continue;
            }

            try {
                const notes = [];
                rec.#d[name] = fieldValue(field, name, v, false, notes);
                rec.#p.push(...notes);
            } catch (e) {
                rec.#p.push(`${e.message} -- left at ` +
                            `${JSON.stringify(rec.#d[name])}`);
            }
        }

        /* `taken` is a plain object, so a plain read of it answers about
         * Object.prototype too: `taken["toString"]` is a function, which is
         * truthy, which dropped every unknown key named after one of those --
         * exactly the keys this loop exists to carry through untouched. */
        for (const key in json)
            if (!hasOwn.call(taken, key)) rec.#x[key] = json[key];
        return rec;
    }

    /* --------------------------------------------------------------- XML
     *
     * A shape and an element, declared once.  `static Xml` names the element
     * this record is, and every field names its own -- the same `as`/`Naming`
     * pair a column uses, plus three options for the places XML differs:
     * `attribute` for a value kept as one, `in` for the wrapper a list lives
     * under, and `element` for the item name of a list of values.
     *
     * Three verbs, and the difference between them is the difference between
     * JSON and XML.  `ToXml` is `Serialize`: a new element, what differs from
     * the field's start (or everything, with `true`).  `LoadXml` is `Load`: a
     * document read leniently, with `Problems`.  `SaveXml` is neither -- it
     * writes into the element it is handed and touches **only** what it
     * models, which is the road an interchange round trip needs: everything
     * the shape does not know about stays exactly where it was.
     *
     * What is not modelled is **reported and left alone**: `LoadXml` puts it
     * in `Problems`, `ToXml` does not write it, and `SaveXml` does not see it.
     * There is no raw-node bag, because re-emitting an unknown element at the
     * end of an `xsd:sequence` is a wrong answer that looks right.
     *
     * **A shape that models only part of an `xsd:sequence` declares `Order`**:
     * the type's element names in the schema's order, anchors included, with
     * **every element the shape writes** among them.  Without it the order is
     * the fields' declaration order, which can only place a new element
     * relative to the modelled siblings -- one whose successors are all
     * unmodelled lands at the end, past elements the schema puts later, and
     * the document stops validating with nothing said.  With it, `SaveXml`
     * inserts before the first sibling the sequence puts after the new
     * element, modelled or not, and `ToXml` writes in that order rather than
     * in declaration order.
     *
     * `static Xml` merges down the class chain the way `Fields` does, a string
     * `Namespace` or a list: the first is written, all of them are accepted on
     * read -- an official schema and the files it describes can disagree about
     * the URI and both be right, which is exactly what MSPDI does.
     */

    static #xmlReady = new Map();
    static #xmlOrderReady = new Map();
    static #xmlNamesReady = new Map();

    static #namingOf(ctor) {
        return NAMINGS[ctor.Naming || "same"];
    }

    static #xmlOf(ctor) {
        let shape = Record.#xmlReady.get(ctor);
        if (shape) return shape;

        const chain = [];
        for (let c = ctor; c && c !== Record; c = prototypeOf(c)) chain.unshift(c);

        const out = {};
        for (const c of chain) {
            const own = ownDescriptor(c, "Xml");
            if (!own) continue;
            if (!own.value || typeof own.value !== "object" ||
                Array.isArray(own.value))
                throw new TypeError(`${c.name}.Xml must be a static object of ` +
                                    `{ Root, Namespace, Order, Booleans }`);

            for (const key in own.value) {
                if (key !== "Root" && key !== "Namespace" && key !== "Order" &&
                    key !== "Booleans")
                    throw new RangeError(`${c.name}.Xml: '${key}' is not an ` +
                                         `XML option (Root, Namespace, Order, ` +
                                         `Booleans)`);
                out[key] = own.value[key];
            }
        }

        if (out.Root !== undefined &&
            (typeof out.Root !== "string" || !out.Root))
            throw new TypeError(`${ctor.name}.Xml.Root must be an element name`);

        /* **How a boolean is spelled** when this shape writes one: the XML
         * Schema's `true`/`false` unless it says `"digits"`, which is `1`/`0`
         * -- MS Project's spelling, and the only one Project 2108 reads right:
         * it took `<IsNull>false</IsNull>` for a blank row.  Both are read
         * either way. */
        if (out.Booleans !== undefined && out.Booleans !== "digits")
            throw new RangeError(`${ctor.name}.Xml.Booleans is "digits" (1/0) ` +
                                 `or left out (true/false)`);

        if (out.Order !== undefined) {
            if (!Array.isArray(out.Order) || !out.Order.length)
                throw new TypeError(`${ctor.name}.Xml.Order must be a non-empty ` +
                                    `list of the type's element names, in the ` +
                                    `schema's order`);

            const seen = new Set();

            for (let i = 0; i < out.Order.length; i++) {
                const entry = out.Order[i];

                if (typeof entry !== "string" || !entry)
                    throw new TypeError(`${ctor.name}.Xml.Order[${i}] must be an ` +
                                        `element name`);
                if (seen.has(entry))
                    throw new RangeError(`${ctor.name}.Xml.Order names '${entry}' ` +
                                         `twice, so where an element goes cannot ` +
                                         `be answered`);
                seen.add(entry);
            }
        }

        const uris = out.Namespace === undefined ? []
                   : Array.isArray(out.Namespace) ? out.Namespace
                   : [out.Namespace];
        if (!uris.length && out.Namespace !== undefined)
            throw new TypeError(`${ctor.name}.Xml.Namespace must be a URI or a ` +
                                `list of them`);
        if (!uris.every((u) => typeof u === "string" && u))
            throw new TypeError(`${ctor.name}.Xml.Namespace must be a URI or a ` +
                                `list of them`);
        out.Uris = uris;

        Record.#xmlReady.set(ctor, out);
        return out;
    }

    /* The element a field is written as: `as` first, then the class's own Root
     * for a record, then the naming rule for a value. */
    static #xmlFieldName(ctor, name, field) {
        if (field.as) return field.as;
        if (field.kind === "record") return Record.#xmlRootOf(recordClass(field));
        return Record.#namingOf(ctor)(name);
    }

    static #xmlRootOf(of) {
        const root = Record.#xmlOf(of).Root;
        if (!root)
            throw new RangeError(`${of.name} has no Xml.Root, so there is no ` +
                                 `element to write it as -- declare one, or ` +
                                 `give the field an 'as'`);
        return root;
    }

    static #xmlItemName(field) {
        if (field.element) return field.element;
        if (field.item.kind === "record")
            return Record.#xmlRootOf(recordClass(field.item));
        throw new RangeError(`Field.List needs { element: "Name" } for a list ` +
                             `of values: only a record knows its own element`);
    }

    /* The element a field is written as, or `null` for an attribute -- which
     * is not an element and has no place in an order.  One place, so the order
     * the fields declare and the order `ToXml` writes in cannot disagree. */
    static #xmlEntry(ctor, name, field) {
        if (field.attribute) return null;
        if (field.kind === "list")
            return field.in || Record.#xmlItemName(field);
        return Record.#xmlFieldName(ctor, name, field);
    }

    /* The child element names a parent writes, in the order it writes them --
     * what `SaveXml` keeps a missing element's insertion in step with.  Built
     * once per class: it depends on the declaration and not on the record, and
     * a save of eight thousand tasks asked for it eight thousand times.
     *
     * `Xml.Order` replaces the derived list with the type's own sequence, so
     * an element added among children the shape does **not** model still lands
     * before the first sibling the sequence puts after it.  Every element the
     * shape writes has to be in it: an anchor list missing one of those would
     * place that field by accident, and nothing would say so. */
    static #xmlOrder(ctor, fields) {
        const done = Record.#xmlOrderReady.get(ctor);

        if (done) return done;

        const write = [];

        for (const name in fields) {
            const entry = Record.#xmlEntry(ctor, name, fields[name]);

            if (entry !== null) write.push(entry);
        }

        const shape = Record.#xmlOf(ctor);

        if (shape.Order)
            for (const entry of write)
                if (!shape.Order.includes(entry))
                    throw new RangeError(`${ctor.name}.Xml.Order does not name ` +
                                         `'${entry}', which the shape writes -- ` +
                                         `the sequence has to name every element ` +
                                         `it places`);

        const out = shape.Order || write;

        Record.#xmlOrderReady.set(ctor, out);
        return out;
    }

    /* The fields' own names in the order their elements are written: the
     * declaration's order, or `Order`'s when the shape declares one.  Cached
     * like the order it comes from -- `ToXml` asks once per record. */
    static #xmlNames(ctor, fields) {
        const done = Record.#xmlNamesReady.get(ctor);

        if (done) return done;

        const names = [];

        for (const name in fields) names.push(name);

        const shape = Record.#xmlOf(ctor);

        if (shape.Order) {
            const rank = new Map();

            Record.#xmlOrder(ctor, fields);   /* and its check, once */
            for (const name of names) {
                const entry = Record.#xmlEntry(ctor, name, fields[name]);

                rank.set(name, entry === null ? -1 : shape.Order.indexOf(entry));
            }
            names.sort((a, b) => rank.get(a) - rank.get(b));
        }

        Record.#xmlNamesReady.set(ctor, names);
        return names;
    }

    /* One value as XML spells it.  A boolean is `true`/`false`, which is the
     * XML Schema spelling, or `1`/`0` in a shape that declares `Booleans:
     * "digits"` (MS Project's); both are read back either way. `shape` is
     * the record's, from `#xmlOf`. */
    static #xmlText(field, v, shape) {
        switch (field.kind) {
        case "bool":    return shape && shape.Booleans === "digits"
                             ? (v ? "1" : "0") : (v ? "true" : "false");
        case "int":
        case "number":
        case "decimal": return `${v}`;
        case "bytes":   return v.ToBase64();
        default:        return v;
        }
    }

    /* And the other way: what XML spells, as the type the field's setter
     * takes.  A value this cannot read is handed over as the text it was, so
     * the field's own check writes the sentence -- one place composes them. */
    static #xmlValue(field, text) {
        switch (field.kind) {
        case "int":    return XML_WHOLE.IsMatch(text) ? Number(text) : text;
        case "number": return XML_DEC.IsMatch(text) ? Number(text) : text;
        case "bool":
            if (text === "true" || text === "1")  return true;
            if (text === "false" || text === "0") return false;
            return text;
        default:
            return text;
        }
    }

    static #xmlSource(source, who) {
        const el = source && typeof source === "object" &&
                   typeof source.Name === "string"
                 ? source
                 : source && typeof source === "object" && source.Root
                 ? source.Root : null;

        if (!el)
            throw new TypeError(`${who}: expected an XML document or element, ` +
                                `from Xml.Parse or File.LoadXml`);
        return el;
    }

    /*
     * One element, as the plain object `Load` reads -- recursively, so a child
     * keeps its own mapping and its own problems.  `unknown` collects what the
     * shape does not model, with the path in front of it; `Load` is what
     * validates every value.
     */
    static #xmlRead(ctor, el, path, unknown) {
        const fields = Record.#fieldsOf(ctor);
        const naming = Record.#namingOf(ctor);
        const values = {};
        const seen   = new Set();

        for (const name in fields) {
            const field = fields[name];
            /* The object `Load` reads is keyed by the **file's** spelling and
             * not by the property name -- `Load` looks a field up by
             * `as`/`Naming` -- and the element name is a third thing for a
             * record or a list, where the class or the option names it. */
            const fileKey = field.as || naming(name);

            if (field.attribute) {
                seen.add(`@${fileKey}`);
                const v = el.Attr(fileKey);
                if (v !== null) values[fileKey] = Record.#xmlValue(field, v);
                continue;
            }

            if (field.kind === "list") {
                const itemName = Record.#xmlItemName(field);
                const holder   = field.in ? el.Find(field.in) : el;

                if (field.in) {
                    seen.add(field.in);
                    if (!holder) continue;
                    for (const c of holder.Children)
                        if (c.Name !== itemName)
                            unknown.push(`${path}${name}: <${c.Name}> is not ` +
                                         `modelled`);
                } else {
                    seen.add(itemName);
                }

                values[fileKey] = holder.FindAll(itemName).map((item, i) =>
                    field.item.kind === "record"
                        ? Record.#xmlRead(recordClass(field.item), item,
                                          `${path}${name}[${i}].`, unknown)
                        : Record.#xmlValue(field.item, item.Text));
                continue;
            }

            if (field.kind === "record") {
                const childName = Record.#xmlFieldName(ctor, name, field);
                const kids      = el.FindAll(childName);

                seen.add(childName);
                if (kids.length > 1)
                    unknown.push(`${path}<${el.Name}>: ${kids.length} ` +
                                 `<${childName}> elements, and the shape reads one`);
                if (kids.length)
                    values[fileKey] = Record.#xmlRead(recordClass(field), kids[0],
                                                      `${path}${name}.`, unknown);
                continue;
            }

            /*
             * A scalar field reads its element's **text**, so anything else
             * that element carries is content the shape is dropping -- and it
             * is said rather than lost: a repetition (two `<Name>` elements,
             * which is how a prefixed name in another namespace looks from
             * here), attributes (`<guid isPermaLink="false">`, whose own text
             * is the value), and child elements (`<description>` with real
             * markup inside, which is read as the text between the tags).
             */
            seen.add(fileKey);
            const kids = el.FindAll(fileKey);

            if (kids.length > 1)
                unknown.push(`${path}<${el.Name}>: ${kids.length} <${fileKey}> ` +
                             `elements, and the shape reads one`);
            if (!kids.length) continue;

            if (kids[0].Children.length)
                unknown.push(`${path}<${fileKey}>: mixed content is read as ` +
                             `its text`);
            for (const a of kids[0].AttributeNames())
                unknown.push(`${path}<${fileKey}>: attribute '${a}' is not ` +
                             `modelled`);
            values[fileKey] = Record.#xmlValue(field, kids[0].Text);
        }

        for (const a of el.AttributeNames())
            if (!seen.has(`@${a}`))
                unknown.push(`${path}<${el.Name}>: attribute '${a}' is not ` +
                             `modelled`);
        for (const c of el.Children)
            if (!seen.has(c.Name))
                unknown.push(`${path}<${el.Name}>: <${c.Name}> is not modelled`);
        return values;
    }

    /*
     * A document or element, read leniently -- `Load`'s bargain one medium
     * over.  The root's element and namespace are checked, everything the
     * shape does not model is reported, and nothing throws: an element read
     * from somebody else's file is a file.
     */
    /**
     * the same as `Load`, from an XML document or element, by the shape's
     * `static Xml`
     */
    static LoadXml(source) {
        const el    = Record.#xmlSource(source, "LoadXml");
        const ctor  = this;
        const shape = Record.#xmlOf(ctor);
        const pre   = [];

        if (!shape.Root)
            pre.push(`${ctor.name} has no Xml.Root, so there is no element it ` +
                     `reads from`);
        else if (el.Name !== shape.Root)
            pre.push(`expected <${shape.Root}>, got <${el.Name}>`);
        if (shape.Uris.length && !shape.Uris.includes(el.Namespace))
            pre.push(`expected namespace ${shape.Uris.join(" or ")}, got ` +
                     `'${el.Namespace}'`);

        const unknown = [];
        const values  = Record.#xmlRead(ctor, el, "", unknown);
        const rec     = ctor.Load(values);

        rec.#p.unshift(...pre);
        for (const u of unknown) rec.#p.push(u);
        return rec;
    }

    /*
     * A new element, the way `Serialize` is a new object: what differs from
     * the field's start, or every field with `true` -- which is what a schema
     * with elements that are not `minOccurs="0"` needs.  A `key` is written
     * either way: identity is not a value the file may drop.
     */
    /**
     * a new element: what differs from the start, or every field
     * @returns {XmlNode}
     */
    ToXml(all) {
        const shape = Record.#xmlOf(this.constructor);

        if (!shape.Root)
            throw new RangeError(`${this.constructor.name} has no Xml.Root, ` +
                                 `so there is no element to write it as`);
        const el = Xml.Element(shape.Root);

        Record.#xmlWrite(this, el, all === true);
        return el;
    }

    static #xmlWrite(rec, el, all) {
        const ctor   = rec.constructor;
        const shape  = Record.#xmlOf(ctor);
        const fields = Record.#fieldsOf(ctor);

        if (shape.Uris.length) el.SetNamespace(shape.Uris[0]);

        for (const name of Record.#xmlNames(ctor, fields)) {
            const field = fields[name];
            const v     = rec.#d[name];

            /* A key, and a field declared `always`, are written either way --
             * see `#xmlWritten`. */
            if (!all && !Record.#xmlWritten(field) &&
                Record.#atDefault(v, field)) continue;

            if (field.attribute) {
                el.SetAttr(Record.#xmlFieldName(ctor, name, field),
                           Record.#xmlText(field, v, shape));
                continue;
            }

            if (field.kind === "list") {
                const itemName = Record.#xmlItemName(field);
                const holder   = field.in ? el.Add(field.in) : el;

                for (const item of v) {
                    if (field.item.kind === "record") {
                        const child = Xml.Element(itemName);

                        Record.#xmlWrite(item, child, all);
                        holder.Add(child);
                    } else {
                        holder.Add(itemName).Text =
                            Record.#xmlText(field.item, item, shape);
                    }
                }
                continue;
            }

            if (field.kind === "record") {
                if (v === null) continue;
                const child = Xml.Element(Record.#xmlFieldName(ctor, name, field));

                Record.#xmlWrite(v, child, all);
                el.Add(child);
                continue;
            }

            el.Add(Record.#xmlFieldName(ctor, name, field)).Text =
                Record.#xmlText(field, v, shape);
        }
    }

    /*
     * The record's state, written **into** an element: only what it models,
     * with everything else -- unknown elements, foreign namespaces, comments
     * -- exactly where it was.
     *
     * A field at what it starts from is removed rather than written, which is
     * `ToXml`'s omission with a tree to keep in step -- except a `key`, which
     * is identity and is written whatever it holds.  A list is reconciled:
     * an item is matched to an element by the record's `key` (declared as
     * ever) where there is one and by position where there is not, unmatched
     * elements are taken out, new ones are added, and the order of the list is
     * the order of the elements afterwards.
     */
    /** writes into that element, touching **only** what the shape models */
    SaveXml(source) {
        const el    = Record.#xmlSource(source, "SaveXml");
        const ctor  = this.constructor;
        const shape = Record.#xmlOf(ctor);

        if (!shape.Root)
            throw new RangeError(`${ctor.name} has no Xml.Root, so there is no ` +
                                 `element to write into`);
        if (el.Name !== shape.Root)
            throw new TypeError(`SaveXml: expected <${shape.Root}>, got ` +
                                `<${el.Name}>`);

        Record.#xmlSave(this, el);
        return el;
    }

    static #xmlSave(rec, el) {
        const ctor   = rec.constructor;
        const fields = Record.#fieldsOf(ctor);
        const order  = Record.#xmlOrder(ctor, fields);
        const shape  = Record.#xmlOf(ctor);

        for (const name in fields) {
            const field = fields[name];
            const v     = rec.#d[name];
            const dflt  = !Record.#xmlWritten(field) &&
                          Record.#atDefault(v, field);

            if (field.attribute) {
                const key  = Record.#xmlFieldName(ctor, name, field);
                const text = Record.#xmlText(field, v, shape);

                if (dflt)             el.RemoveAttr(key);
                else if (el.Attr(key) !== text) el.SetAttr(key, text);
                continue;
            }

            if (field.kind === "list") {
                if (dflt) Record.#xmlDropList(el, field);
                else      Record.#xmlSaveList(el, field, v, order, shape);
                continue;
            }

            if (field.kind === "record") {
                const childName = Record.#xmlFieldName(ctor, name, field);
                const child     = el.Find(childName);

                if (v === null) {
                    if (child) child.Remove();
                    continue;
                }
                Record.#xmlSave(v, child || Record.#xmlInsert(el, childName, order));
                continue;
            }

            const key   = Record.#xmlFieldName(ctor, name, field);
            const child = el.Find(key);

            if (dflt) {
                if (child) child.Remove();
                continue;
            }

            const text = Record.#xmlText(field, v, shape);

            /*
             * **An edit that changes nothing is not an edit**, here as in the
             * property grid: writing the text the element already holds would
             * orphan the old text node -- `Text =` sends the children to the
             * tree's orphan list so a wrapper keeps answering -- and
             * `xml_orphan` walks that list, so a save of an unchanged document
             * made the next save slower, without bound. Measured on an
             * 8000-task plan: four identical saves took 458, 1388, 2347 and
             * 3807 ms. A child with element children is still written, because
             * its text is a reading of them.
             */
            if (child && child.Children.length === 0 && child.Text === text)
                continue;
            (child || Record.#xmlInsert(el, key, order)).Text = text;
        }
    }

    /* A missing element goes where the declaration says it goes, relative to
     * the modelled siblings -- before the first one declared after it -- and
     * never moves anything the shape does not know about. */
    static #xmlInsert(el, name, order) {
        const at = Record.#xmlSlot(el, name, order);

        /* The answer is the node that is **in this tree**: a `Xml.Element` is
         * detached, so `Insert`/`Add` copy it in and the caller writing the
         * value has to write the copy -- the original stays where it was. */
        const made = Xml.Element(name);
        return at >= 0 ? el.Insert(at, made) : el.Add(made);
    }

    /* Where an element of `name` goes when there is none: before the first
     * child the declaration puts after it, -1 for the end. */
    static #xmlSlot(el, name, order) {
        const later = order.slice(order.indexOf(name) + 1);
        const kids  = el.Children;

        for (let i = 0; i < kids.length; i++)
            if (later.includes(kids[i].Name)) return i;
        return -1;
    }

    /* An empty list takes its items out -- and the wrapper with them when
     * nothing else is left in it, since the wrapper was modelled too.  A
     * wrapper holding something the shape does not know about stays. */
    static #xmlDropList(el, field) {
        const itemName = Record.#xmlItemName(field);

        if (field.in) {
            const holder = el.Find(field.in);

            if (!holder) return;
            for (const child of holder.Children)
                if (child.Name === itemName) child.Remove();
            if (!holder.Children.length) holder.Remove();
            return;
        }

        for (const child of el.FindAll(itemName)) child.Remove();
    }

    static #xmlSaveList(el, field, v, order, shape) {
        const itemName = Record.#xmlItemName(field);
        const holder   = field.in
                       ? (el.Find(field.in) || Record.#xmlInsert(el, field.in, order))
                       : el;
        const existing = holder.FindAll(itemName);
        const key      = field.item.kind === "record"
                       ? Record.#xmlKeyName(recordClass(field.item)) : null;
        const used     = new Array(existing.length).fill(false);
        const wanted   = [];
        const where    = [];   /* the `existing` index each item matched, or -1 */

        /*
         * Matching is a map when the list is keyed and a cursor when it is not,
         * and **neither asks the document a question per item**. The first
         * version looked for each item's key among the unmatched elements --
         * `Find` builds a wrapper and walks the holder's children every call --
         * and the positional road asked `used.indexOf(false)` per item, so both
         * were the square in `ISSUE-xml-list-cost`: an 8000-task plan was a
         * two-and-a-half-minute save against a 3-second read. The key of each
         * existing element is read **once**, here.
         */
        let byKey = null;
        let next  = 0;

        if (key) {
            byKey = new Map();
            for (let i = 0; i < existing.length; i++) {
                const got = key.attribute
                          ? existing[i].Attr(key.name)
                          : (existing[i].Find(key.name) || {}).Text;

                /* An element with no key of its own matches nothing -- its
                 * `undefined` is not a key text, which is always a string. */
                if (got === null || got === undefined) continue;
                const queue = byKey.get(got);

                if (queue) queue.push(i); else byKey.set(got, [i]);
            }
        }

        for (const item of v) {
            let found = null;
            let at    = -1;

            if (key) {
                const queue = byKey.get(Record.#xmlKeyText(item, key));

                if (queue && queue.length) {
                    at = queue.shift();
                    found = existing[at];
                    used[at] = true;
                }
            } else {
                while (next < existing.length && used[next]) next++;
                if (next < existing.length) {
                    at = next++;
                    found = existing[at];
                    used[at] = true;
                }
            }

            if (!found)
                found = Xml.Element(itemName);
            wanted.push(found);
            where.push(at);

            if (field.item.kind === "record") Record.#xmlSave(item, found);
            else found.Text = Record.#xmlText(field.item, item, shape);
        }

        existing.forEach((node, i) => { if (!used[i]) node.Remove(); });

        /*
         * **The items that survived, renumbered**, which is what lets the
         * placement compare positions instead of wrappers: `FindAll` and
         * `Children` hand out *different wrappers for the same node*, so the
         * first version of this fix asked `nodes[i] === wanted[i]` and was
         * false for every item already in place -- every save paid a move per
         * item and the square came back. What is the same across the two walks
         * is the **order**, so an item's place is an index and not an object.
         */
        const alive = [];
        let   k     = 0;

        for (let i = 0; i < existing.length; i++)
            if (used[i]) alive[i] = k++;
        Record.#xmlPlace(holder, itemName, wanted,
                         field.in ? null : order,
                         where.map((i) => (i < 0 ? -1 : alive[i])));
    }

    /*
     * The list's order is the array's order afterwards.  New items are
     * detached elements, and `Insert` copies what comes from another tree,
     * which is exactly what putting one here means; an item already in
     * position is a no-op at the C level.
     *
     * An item past the last one there is goes **after** that one, never to
     * the end of the holder: with no `in` the holder is the record's own
     * element, and its end is past every field declared later and everything
     * the shape does not model -- `<Line/><Total/><Line/>`, which an
     * `xsd:sequence` refuses.  With none there at all, `order` (the record's
     * own element only) says where the first one goes.
     */
    static #xmlPlace(holder, itemName, wanted, order, from) {
        /*
         * The ordinary save is the round trip: every item matched the element
         * in the same place, so `from[i] === i` and there is nothing to place
         * -- the children are not even read. That is the case
         * `ISSUE-xml-list-cost` measured at two and a half minutes, and it is
         * a comparison per item now.
         */
        let same = true;

        for (let i = 0; i < from.length; i++)
            if (from[i] !== i) { same = false; break; }
        if (same)
            return;

        /*
         * The children are read **once**, and the arrays that describe the
         * tree are kept in step with what each `Insert` does. The first version
         * asked `holder.Children` inside the loop -- a fresh array with a fresh
         * wrapper per child, per item -- which was the other half of the square
         * in `ISSUE-xml-list-cost`.
         *
         * `nodes` is the items there now and `from` says, per wanted item,
         * which of those it is (`-1` for one being added). Both walks see the
         * same nodes **in the same order**, which is the fact this rests on:
         * wrappers are not unique, so position is what can be compared.
         */
        const kids  = holder.Children;
        const nodes = [];

        for (const child of kids)
            if (child.Name === itemName) nodes.push(child);

        const cur = nodes.slice();      /* the items in the tree, in order */

        for (let i = 0; i < wanted.length; i++) {
            const item = from[i] >= 0 ? nodes[from[i]] : wanted[i];

            if (cur[i] === item)
                continue;               /* already where it belongs */

            /* Before the item at position `i` if there is one, after the last
             * one otherwise; with none there at all, where the declaration
             * says. `-1` is the end. */
            let at;

            if (i < cur.length)
                at = kids.indexOf(cur[i]);
            else if (cur.length)
                at = kids.indexOf(cur[cur.length - 1]) + 1;
            else
                at = order ? Record.#xmlSlot(holder, itemName, order) : -1;

            if (at < 0) holder.Add(item);
            else        holder.Insert(at, item);

            /* The same move, in the arrays: a node already in the list leaves
             * its place first, and everything after it shifts down by one. */
            const old = kids.indexOf(item);

            if (old >= 0) {
                kids.splice(old, 1);
                if (old < at) at--;
            }
            if (at < 0) kids.push(item);
            else        kids.splice(at, 0, item);

            const seen = cur.indexOf(item);

            if (seen >= 0) cur.splice(seen, 1);
            cur.splice(i, 0, item);
        }
    }

    /* A scalar `key` is identity and not a value: both XML verbs write it
     * whatever it holds, because `<UID>0</UID>` is a UID.  `Table`'s "an int
     * key of 0 is a row never saved" is a statement about having an INSERT
     * that assigns one, and XML has none -- which is also why a key at its
     * default still matches its element. */
    static #xmlKeyed(field) {
        return field.key === true &&
               field.kind !== "record" && field.kind !== "list";
    }

    /* **What is written even at its default**: a key, and a value declared
     * `always: true`.  Everything else at its default has its element removed,
     * which is right for a format whose absent element *means* the default --
     * and wrong for one where it means something else: MSPDI's resource
     * `<Type>` absent is Work, so a Material one (0, the int's default) lost
     * its element and came back Work, and Project refused the file.  `def`
     * says what an absent element reads as; `always` says the field is written
     * all the same. */
    static #xmlWritten(field) {
        return Record.#xmlKeyed(field) ||
               (field.always === true &&
                field.kind !== "record" && field.kind !== "list");
    }

    /* The field a list is keyed by, if the item shape declares one: the same
     * `key` `Table` reads.  Unlike `Table`, a key at what it starts from is
     * matched like any other value -- an XML key of 0 is an item whose key is
     * 0 -- because no INSERT here assigns one. */
    static #xmlKeyName(ctor) {
        const fields = Record.#fieldsOf(ctor);
        const naming = Record.#namingOf(ctor);

        for (const name in fields) {
            const field = fields[name];

            if (field.key !== true) continue;
            if (field.kind === "record" || field.kind === "list") continue;
            return {
                prop:      name,
                name:      field.as || naming(name),
                attribute: field.attribute === true,
                field,
            };
        }
        return null;
    }

    /* The key as the file spells it -- never `null`, because the default is a
     * value like any other here: `<UID>0</UID>` is a key of 0.  `Table`'s "an
     * int key at 0 is a row never saved" is about having an INSERT to assign
     * one, and `#xmlSave` is what writes it. */
    static #xmlKeyText(item, key) {
        return Record.#xmlText(key.field, item.#d[key.prop],
                               Record.#xmlOf(item.constructor));
    }
};

/*
 * A declared column type as the affinity sqlite gives it.
 *
 * Sqlite's own five rules, in sqlite's own order -- the order is the whole of
 * it, since `INT` is checked before `TEXT` and so `INTEGER` is not a text
 * column, and an unrecognised type is `NUMERIC` rather than an error. Written
 * out because `Table` has one question that depends on it: a decimal is held as
 * text, and a column that converts text to a number loses the exactness without
 * saying so.
 */
function sqliteAffinity(declared) {
    const t = `${declared || ""}`.toUpperCase();

    if (t.includes("INT"))                             return "INTEGER";
    if (t.includes("CHAR") || t.includes("CLOB") ||
        t.includes("TEXT"))                            return "TEXT";
    if (t === "" || t.includes("BLOB"))                return "BLOB";
    if (t.includes("REAL") || t.includes("FLOA") ||
        t.includes("DOUB"))                            return "REAL";
    return "NUMERIC";
}

/*
 * Table -- a shape, a place to keep it, and the statements between them.
 *
 * This is the **portable half** of the data story, and it is here rather than in
 * C for two reasons.  `docs/extending.md`'s rule -- *"prefer JS: if it can go in
 * rad.js, it should"* -- and a harder one: a record's values live in a private
 * bag scoped to `Record`, so nothing outside this file can read what a record
 * holds.  A driver is C (`bta_sqlite.c`); what a row *means* is here.
 *
 * ## What it needs from a connection, and nothing more
 *
 *     Query(sql, params)   Execute(sql, params)   Transaction(fn)
 *     Dialect -> { Placeholder, Quote, NewKey, KeyQuery, Page, Decimal,
 *                  Types, AutoKey }
 *
 * and `Each(sql, params, fn)` for `Cursor.Each`, the one place a row at a time
 * is the point.
 *
 * So a second engine changes nothing in this class: what differs between
 * engines -- how a bound value is spelled, how a name is quoted, how the key
 * of a new row comes back, how a cursor pages, where a decimal is exact, which
 * types a Model creates -- is read off `Dialect` instead of assumed. The
 * first three were sqlite's alone; the rest arrived with `Database.Odbc`
 * (docs/plans/odbc-plan.md, stage 4).
 *
 * ## The two things it does not have to invent
 *
 * **A row is a file.** `Record.Load` reads an object keyed by whatever the
 * record's `Naming` rule spells, and a row is exactly that -- which is what
 * `Naming = "snake"` was written for, years of a plan before there was any SQL.
 * So reading is `Load(row)`, leniently, and a column today's rules would refuse
 * lands on `Problems` instead of costing the other nineteen.
 *
 * **And `Serialize` is a row.** It answers a plain object keyed the same way,
 * with decimals already text. So writing is `Serialize(true)` and **nothing in
 * here converts a value** -- a `Table` uses sqlite's own types and no format of
 * its own.
 *
 * ## The one thing sqlite cannot do, said as sqlite's limitation
 *
 * A decimal is held as **TEXT**, because that is the standard type that keeps it
 * exactly: `NUMERIC` and `DECIMAL(12,2)` are *affinities*, and a column declared
 * either turns `'19.90'` into the REAL `19.9` -- measured, and it is what every
 * ORM that declares a `decimal` column gets.
 *
 * The consequence is that **sqlite cannot order or total such a column**, since
 * text compares byte by byte and `'9.00'` follows `'10.00'`. That is a
 * limitation of sqlite and not of this runtime, and the answer is the one this
 * runtime already gives everywhere else: **the program filters and orders**, the
 * way `Locale.Compare` already has to for names. A second driver over an engine
 * with a real `NUMERIC` maps the same field to a real numeric column and none of
 * this applies -- which is why the driver is named for the library it is.
 *
 * There is an opt-in [extension](../src/bta_sqlite.c) -- a `DECIMAL` collation
 * and `decimal_sum`, and for names `COLLATE LOCALE` and `locale_key` -- for a
 * program that wants the database to do it anyway.
 * Naming it in a **schema** makes the file unreadable by every client that has
 * not registered it, so it is documented as the trade it is rather than
 * recommended.
 *
 * A key the record does not describe survives both trips, and here that earns
 * its keep twice: a column this shape says nothing about is read, kept and
 * written back rather than being emptied by the first program that saves a row.
 *
 * ## What it is not
 *
 * No lazy loading, no identity map, no session.  A detail is loaded when its
 * master is or not at all: the machinery those things exist for is machinery to
 * make lazy loading safe, and lazy loading is what turns one screen into a
 * thousand statements and hides it.  See `docs/plans/data-plan.md`.
 */
/*
 * **What a row was when a `Table` read it**, so an `Update` writes only what
 * changed. Two windows editing different fields of one row both keep their
 * edit -- the last writer replaced every column before (stage 2 of
 * `docs/plans/data-plan.md`). Kept beside the record, never in it: a
 * `WeakMap` from the record to the table's name and the row as `Serialize(true)`
 * spelled it, renewed by every read and every write that goes through a
 * `Table`.
 */
const tableRowSeen = new WeakMap();

/* A cursor's way of turning a row into what it hands out, not offered to
 * programs: `Table.Cursor` passes one that loads a record and notes the row. */
const CURSOR_LOAD = Symbol("load");

GLOBAL.Table = class Table {
    #conn;
    #name;
    #of;
    /* Whether the shape has been checked against the table. Once, lazily: see
     * #fit. */
    #fitted = false;
    /* The columns SQL treats as the same name in another case, as
     * `[what the table says, what the shape says]`: a row is translated
     * through this on the way into `Load`. */
    #spellings = null;

    constructor(conn, name, of) {
        if (!conn || typeof conn.Query !== "function")
            throw new TypeError("Table: expected a connection -- one a driver " +
                                "opened, like Database.Sqlite(path)");
        if (typeof name !== "string" || name === "")
            throw new TypeError("Table: expected the name of a table");
        if (!isRecordClass(of))
            throw new TypeError("Table: expected a Record class for its shape");

        this.#conn = conn;
        this.#name = name;
        this.#of   = of;
    }

    /** the table's name */
    get Name()       { return this.#name; }
    /** the connection it came from */
    get Connection() { return this.#conn; }
    /* The class, so `table.Shape` is what a program constructs a fresh row
     * from without having to have imported the name a second time. */
    /** the record class it maps */
    get Shape()      { return this.#of; }

    /* --- the dialect, applied ------------------------------------------- */

    /* An identifier, quoted the way this engine quotes one -- doubled inside,
     * which is how every SQL dialect escapes its own quote. */
    #quote(name) {
        const q = this.#conn.Dialect.Quote;
        return q + `${name}`.split(q).join(q + q) + q;
    }

    /* One placeholder. `%d` in it is the one-based position, so sqlite's `?`
     * ignores it and PostgreSQL's `$%d` uses it. */
    #mark(at) {
        const p = this.#conn.Dialect.Placeholder;
        return p.includes("%d") ? p.replace("%d", `${at}`) : p;
    }

    /*
     * Does this shape fit this table?  Asked by the first statement, and by
     * every one after it until the answer is yes.
     *
     * **This exists because of a silent failure that is worth the paragraph.**
     * SQL identifiers are case-insensitive, so a record whose `Naming` produces
     * `Code` against a column called `code` *writes perfectly* -- sqlite accepts
     * `"Code"` as naming the same column -- and *reads empty*: `Load` matches a
     * file's keys exactly, so `code` is a key the shape does not describe and
     * goes into the bag of unknown keys, where it is faithfully kept and handed
     * back on the next save.  The record comes out at every default with the
     * real values hidden inside it, nothing throws, and the first thing anybody
     * notices is a form full of blanks.
     *
     * **A difference of case alone is the same column to SQL, so the table
     * translates instead of refusing.** `Code` against `code` is accepted and
     * the row is spelled the shape's way on the way into `Load`; the record
     * needs no `Naming` line for the common `Id`/`id`. A spelling that differs
     * by more than case is a sentence: `customer_name` against
     * `CustomerName` is a `Naming = "snake"` or an `as`, and guessing it would
     * bring the silent empty read back.
     *
     * It catches two more things on the way, for nothing: a field with no
     * column at all, and a table that is not there -- which is a better message
     * than sqlite's `no such table` arriving from the middle of a generated
     * statement.
     *
     * A column the *shape* says nothing about is not a complaint: that is the
     * round trip working, and keeping it is the point.
     *
     * Lazily, and not in the constructor, so building a Table costs nothing and
     * a program may declare one before the schema exists.
     */
    #fit() {
        if (this.#fitted)
            return;
        this.#spellings = [];

        const blank = this.#blank();

        /*
         * The shape on its own, first, because it is the true diagnosis: a
         * nested record and a list both serialise to something a column cannot
         * hold, and comparing them against the table would report a *missing
         * column* -- which sends whoever reads it looking for the wrong thing.
         */
        for (const name of blank.PropertyNames()) {
            const kind = blank.PropertyInfo(name).Kind;

            if (kind === "record" || kind === "list")
                throw new TypeError(
                    `${this.#of.name}.${name} is a ${kind} and a column holds ` +
                    `one value: a detail is its own table, and saving one with ` +
                    `its master is not built yet (docs/plans/data-plan.md)`);
        }

        const columns = this.#conn.Columns(this.#name);
        if (!columns.length)
            throw new Error(`there is no table called ${this.#name} in ` +
                            `${this.#conn.Path || this.#conn.Dbms || "this database"}`);

        const lower = {}, declared = {};
        for (const col of columns) {
            lower[`${col.Name}`.toLowerCase()]    = col.Name;
            declared[`${col.Name}`.toLowerCase()] = `${col.Type}`;
        }

        for (const name of blank.PropertyNames()) {
            const info  = blank.PropertyInfo(name);
            const want  = info.Column;
            const found = lower[`${want}`.toLowerCase()];

            if (found === undefined)
                throw new Error(
                    `${this.#of.name}.${name} wants a column '${want}' and ` +
                    `${this.#name} has ${columns.map((c) => c.Name).join(", ")}`);

            if (found !== want) {
                if (found.toLowerCase() === want.toLowerCase()) {
                    /* SQL's own rule: the same identifier. The row is spelled
                     * the shape's way in #load. */
                    this.#spellings.push([found, want]);
                } else {
                    throw new Error(
                        `${this.#of.name}.${name} spells its column '${want}' and ` +
                        `${this.#name} spells it '${found}'. SQL would accept ` +
                        `either and reading would silently find neither -- fix ` +
                        `the record's Naming rule, or give the field ` +
                        `as: "${found}"`);
                }
            }

            /*
             * **A decimal needs a column that keeps text, and getting this
             * wrong loses the exactness in silence.**
             *
             * sqlite has no exact numeric type. `NUMERIC` and `DECIMAL(12,2)`
             * are *affinities*, not types, and a column declared either turns
             * `'19.90'` into the REAL `19.9` -- the scale gone and the value
             * binary, which is the one thing `Decimal` exists to prevent.
             * Nothing throws; the money is simply approximate from then on.
             *
             * So the column has to have TEXT affinity (or none at all). Judged
             * by sqlite's own rules, in sqlite's own order.
             */
            const declaredType = declared[`${want}`.toLowerCase()] || "";
            /*
             * An engine with an exact numeric type (`Dialect.Decimal` is
             * "Exact") keeps a decimal in NUMERIC, DECIMAL or text; what loses
             * the cent there is a binary float, refused the same way.
             */
            if (info.Kind === "decimal" && this.#conn.Dialect.Decimal === "Exact") {
                const t = declaredType.toLowerCase();
                if (t.includes("float") || t.includes("double") || t.includes("real"))
                    throw new Error(
                        `${this.#of.name}.${name} is a decimal and ` +
                        `${this.#name}.${found} is declared '${declaredType}', a ` +
                        `binary float that would store 19.90 as 19.899999... -- ` +
                        `declare it NUMERIC or DECIMAL`);
            } else if (info.Kind === "decimal") {
                const affinity = sqliteAffinity(declaredType);

                if (affinity !== "TEXT" && affinity !== "BLOB")
                    throw new Error(
                        `${this.#of.name}.${name} is a decimal, which sqlite ` +
                        `can only hold exactly as text -- and ` +
                        `${this.#name}.${found} is declared ` +
                        `'${declaredType}', which has ${affinity} affinity, so ` +
                        `sqlite would store 19.90 as the double 19.9. Declare ` +
                        `the column TEXT`);
            }
        }

        /* Last, and only a yes is remembered: set before the asking, the first
         * statement threw and the second stored the money as a double. Asking
         * again costs a PRAGMA to a statement that was going to fail, and finds
         * the table a program has put right since. */
        this.#fitted = true;
    }

    /* --- the shape, asked once per call --------------------------------- */

    /*
     * A blank record of this shape, for the questions that are about the class
     * and not about a value. `PropertyInfo` is an instance member because that
     * is the family it belongs to (`PropertyNames`, `PropertyOptions`), and a
     * record with no values is what a class looks like from here.
     */
    #blank() { return new this.#of(); }

    /* The properties that are the identity, and what they are called in a row.
     * Refused rather than answered when there are none: a record with no key
     * can be read and cannot be written, and that is a sentence rather than an
     * `UPDATE` with no `WHERE`. */
    #keys() {
        const blank = this.#blank();
        const out   = [];

        for (const name of blank.PropertyNames()) {
            const info = blank.PropertyInfo(name);
            if (info && info.Key)
                out.push(info);
        }
        if (!out.length)
            throw new Error(`${this.#of.name} has no key, so a row of it cannot ` +
                            `be found, changed or removed -- mark one field ` +
                            `\'key: true\'`);
        return out;
    }

    /* --- reading -------------------------------------------------------- */

    /*
     * The rows a filter matches, as records.
     *
     * The filter is **SQL**, because SQL is the filter language and sqlite
     * already says what is wrong with one -- a grammar of our own inside a value
     * is what `docs/plans/data-plan.md` refused twice. Values are parameters
     * and are never pasted in; there is no way from here to ask for that.
     *
     *     customers.Where("balance > ? ORDER BY name", 0)
     *
     * Anything that follows the filter follows it into the statement, so
     * ordering and a limit need no words of their own.
     */
    /**
     * the filter is **SQL**; anything after it (`ORDER BY`, `LIMIT`) goes too
     * @returns {Record[]}
     */
    Where(sql, ...params) {
        this.#fit();

        const where = sql ? ` WHERE ${sql}` : "";
        const rows  = this.#conn.Query(
            `SELECT * FROM ${this.#quote(this.#name)}${where}`, params);

        return rows.map((row) => this.#load(row));
    }

    /*
     * The same rows as `Where`, **a window at a time**: a `Cursor` whose rows
     * are records of this table, for a grid over a table bigger than a screen
     * and a loop over one bigger than memory.
     */
    /**
     * a [`Cursor`](docs/reference/globals/Database.md) over the rows a filter
     * matches, each a record; the filter is `Where`'s, `ORDER BY` included
     * @returns {Cursor}
     */
    Cursor(sql, ...params) {
        this.#fit();

        const where = sql ? ` WHERE ${sql}` : "";
        return new GLOBAL.Cursor(this.#conn,
            `SELECT * FROM ${this.#quote(this.#name)}${where}`, params,
            { [CURSOR_LOAD]: (row) => this.#load(row) });
    }

    /* The row's keys as the shape spells them, for a column SQL treats as the
     * same name in another case. */
    #spell(row) {
        if (!this.#spellings.length)
            return row;

        const out = {};
        for (const key in row)
            if (hasOwn.call(row, key)) out[key] = row[key];
        for (const [from, to] of this.#spellings) {
            out[to] = row[from];
            delete out[from];
        }
        return out;
    }

    /* A row into a record of this shape, noting what it was. */
    #load(row) {
        const rec = this.#of.Load(this.#spell(row));

        tableRowSeen.set(rec, { table: this.#name, conn: this.#conn, row: rec.Serialize(true) });
        return rec;
    }

    /**
     * every row, as records
     * @returns {Record[]}
     */
    All() { return this.Where(null); }

    /*
     * One row by its key, or `null`.
     *
     * Several arguments for a compound key, in the order the fields are
     * declared -- which is the order `#keys` answers in, so the two cannot
     * disagree.
     */
    /**
     * one record or `null`; one value per key field, in declaration order
     * @returns {Record or null}
     */
    Find(...key) {
        this.#fit();

        const keys = this.#keys();

        if (key.length !== keys.length)
            throw new RangeError(
                `${this.#of.name} is identified by ${keys.length} ` +
                `field${keys.length === 1 ? "" : "s"} ` +
                `(${keys.map((k) => k.Column).join(", ")}), ` +
                `and Find was given ${key.length}`);

        const where = keys.map((k, i) => `${this.#quote(k.Column)} = ${this.#mark(i + 1)}`)
                          .join(" AND ");
        const rows  = this.#conn.Query(
            `SELECT * FROM ${this.#quote(this.#name)} WHERE ${where}`, key);

        return rows.length ? this.#load(rows[0]) : null;
    }

    /* How many, which is a number and not a list of records nobody asked to
     * build. The same filter `Where` takes. */
    /**
     * a number, building no records
     * @returns {number}
     */
    Count(sql, ...params) {
        this.#fit();

        const where = sql ? ` WHERE ${sql}` : "";
        const rows  = this.#conn.Query(
            `SELECT count(*) AS n FROM ${this.#quote(this.#name)}${where}`,
            params);

        return rows[0].n;
    }

    /* --- writing -------------------------------------------------------- */

    /*
     * A new row, and **the record is told its key**.
     *
     * The key columns are left out of the statement when they are at what the
     * field starts from, so the engine assigns one; a key the program chose is
     * written like any other column.
     */
    /** INSERT, and tells the record its new key */
    Insert(rec) {
        this.#fit();
        this.#mine(rec);

        const keys    = this.#keys();
        const row     = rec.Serialize(true);
        const decided = rec.Serialize();
        const blanks  = keys.filter((k) => !hasOwn.call(decided, k.Column));

        for (const k of blanks) delete row[k.Column];

        const cols = ownKeys(row);
        if (!cols.length)
            throw new Error(`${rec.constructor.name} has nothing to insert: ` +
                            `every field is at what it starts from`);

        /*
         * The generated key, back into the record -- through its setter, so it
         * is checked like anything else. Only when the engine reports one and
         * only for a single key it was asked to generate: a compound key or one
         * the program chose has nothing to learn here.
         *
         * How it comes back is the engine's (`Dialect.NewKey`): sqlite reports
         * it beside the change (`LastId`), PostgreSQL answers it as a row of
         * the INSERT itself (`Returning`), SQL Server too but with the clause
         * before VALUES (`Output`), and MySQL or sqlite through ODBC are asked
         * right after on the same connection (`Select`, with `KeyQuery`).
         */
        const marks  = cols.map((c, i) => this.#mark(i + 1)).join(", ");
        const target = `INSERT INTO ${this.#quote(this.#name)} ` +
                       `(${cols.map((c) => this.#quote(c)).join(", ")})`;
        const values = this.#bind(cols, row);
        const wants  = blanks.length === 1 && keys.length === 1;
        const how    = this.#conn.Dialect.NewKey;

        if (wants && how !== "LastId" && how !== "Returning" && how !== "Output" &&
            !(how === "Select" && this.#conn.Dialect.KeyQuery))
            throw new Error(
                `this driver reports a new key by '${how}', which Table does ` +
                `not do -- give ${rec.constructor.name} its key before ` +
                `inserting`);

        let key;
        if (wants && how === "Returning") {
            const got = this.#conn.Query(
                `${target} VALUES (${marks}) RETURNING ${this.#quote(blanks[0].Column)}`,
                values);
            key = got.length ? got[0][blanks[0].Column] : undefined;
        } else if (wants && how === "Output") {
            const got = this.#conn.Query(
                `${target} OUTPUT INSERTED.${this.#quote(blanks[0].Column)} ` +
                `VALUES (${marks})`, values);
            key = got.length ? got[0][blanks[0].Column] : undefined;
        } else {
            const done = this.#conn.Execute(`${target} VALUES (${marks})`, values);
            if (wants && how === "LastId")
                key = done.LastId;
            else if (wants) {
                const got = this.#conn.Query(this.#conn.Dialect.KeyQuery);
                const first = got.length ? got[0] : null;
                key = first ? first[ownKeys(first)[0]] : undefined;
            }
        }
        if (wants) {
            if (key === undefined || key === null)
                throw new Error(`${this.#name}: the INSERT ran and the engine ` +
                                `answered no new key`);
            rec[this.#property(blanks[0])] = key;
        }
        this.#seen(rec);
        return rec;
    }

    /* What the row is now, after a write that went through here. */
    /*
     * The values of a row as they are bound. A row is `Serialize(true)`, where
     * a `Bytes` field is base64 -- the shape a JSON file needs, and the one
     * `Update` compares -- but a column is BLOB or BYTEA, and base64 text in
     * it is the wrong bytes (sqlite kept it as TEXT and read it back, which hid
     * it; a BYTEA cannot). So a bytes field is bound as `Bytes`. Reading takes
     * either: `Field.Bytes` reads base64 text from a row written before.
     */
    #bind(cols, row) {
        const blank = this.#blank();
        const bytes = new Set(), typed = new Set();
        /* An engine with real column types (not sqlite's "Text" dialect)
         * refuses `""` as a DATE, a TIME, a TIMESTAMP or a NUMERIC (PostgreSQL:
         * 22007), and `""` is what an unset field of those kinds serializes
         * to. It is NULL there, which a field reads back as its default --
         * the same `""`. sqlite keeps storing `""`, as it always has. */
        const empties = this.#conn.Dialect.Decimal !== "Text";
        for (const name of blank.PropertyNames()) {
            const info = blank.PropertyInfo(name);
            if (!info) continue;
            if (info.Kind === "bytes") bytes.add(info.Column);
            if (empties && (info.Kind === "date" || info.Kind === "time" ||
                            info.Kind === "datetime" || info.Kind === "decimal"))
                typed.add(info.Column);
        }
        return cols.map((c) =>
            bytes.has(c) && typeof row[c] === "string" ? Bytes.FromBase64(row[c])
            : typed.has(c) && row[c] === "" ? null
            : row[c]);
    }

    #seen(rec) {
        tableRowSeen.set(rec, { table: this.#name, conn: this.#conn, row: rec.Serialize(true) });
    }

    /*
     * An existing row, by its key.
     *
     * A statement that matched nothing is a **throw** and not a quiet zero: a
     * save that saved nothing and said so is the shape of bug that is found
     * days later by somebody looking for the value they typed.
     */
    /**
     * UPDATE by key, **only the columns that changed** since this table read
     * or wrote the record; **throws** when it matched no row
     */
    Update(rec) {
        this.#fit();
        this.#mine(rec);

        const keys = this.#keys();
        const row  = rec.Serialize(true);
        let   cols = ownKeys(row).filter(
            (c) => !keys.some((k) => k.Column === c));

        if (!cols.length)
            throw new Error(`${rec.constructor.name} is all key, so there is ` +
                            `nothing to update`);

        /*
         * **Only what changed**, when this table knows what the row was: read
         * by it, or written by it since. A record built by the program and
         * given a key has no such past, and every column is written. Nothing
         * changed is no statement at all -- and so no check that the row is
         * still there, since there is nothing to lose.
         */
        const was = tableRowSeen.get(rec);
        if (was && was.table === this.#name && was.conn === this.#conn &&
            keys.every((k) => sameColumnValue(was.row[k.Column], row[k.Column]))) {
            cols = cols.filter((c) => !hasOwn.call(was.row, c) || !sameColumnValue(was.row[c], row[c]));
            if (!cols.length)
                return rec;
        }

        let at    = 0;
        const set = cols.map((c) => `${this.#quote(c)} = ${this.#mark(++at)}`)
                        .join(", ");
        const on  = keys.map((k) => `${this.#quote(k.Column)} = ${this.#mark(++at)}`)
                        .join(" AND ");
        const done = this.#conn.Execute(
            `UPDATE ${this.#quote(this.#name)} SET ${set} WHERE ${on}`,
            this.#bind(cols, row).concat(this.#bind(keys.map((k) => k.Column), row)));

        if (!done.Changes)
            throw new Error(
                `no row in ${this.#name} with ` +
                `${keys.map((k) => `${k.Column} = ${row[k.Column]}`).join(" and ")}`);
        this.#seen(rec);
        return rec;
    }

    /*
     * Insert or update, decided by the key.
     *
     * **A key at what its field starts from is a row that was never saved** --
     * an `int` key at 0 -- so nothing needs a flag. The corollary is worth
     * knowing: a key the *program* chooses (a code somebody types) is never at
     * its starting value once it is filled, so `Save` will try to update a row
     * that is not there and say so. Insert that one with `Insert`.
     */
    /** `Insert` when the key is at its starting value, else `Update` */
    Save(rec) {
        this.#fit();
        this.#mine(rec);

        const decided = rec.Serialize();
        const fresh   = this.#keys().some((k) => !hasOwn.call(decided, k.Column));

        return fresh ? this.Insert(rec) : this.Update(rec);
    }

    /* By key, and a row that was not there is a throw for the same reason an
     * Update that changed nothing is. */
    /** DELETE by key; **throws** when it matched no row */
    Delete(rec) {
        this.#fit();
        this.#mine(rec);

        const keys = this.#keys();
        const row  = rec.Serialize(true);
        const on   = keys.map((k, i) => `${this.#quote(k.Column)} = ${this.#mark(i + 1)}`)
                         .join(" AND ");
        const done = this.#conn.Execute(
            `DELETE FROM ${this.#quote(this.#name)} WHERE ${on}`,
            keys.map((k) => row[k.Column]));

        if (!done.Changes)
            throw new Error(
                `no row in ${this.#name} with ` +
                `${keys.map((k) => `${k.Column} = ${row[k.Column]}`).join(" and ")}`);
        return rec;
    }

    /* --- the two small ones --------------------------------------------- */

    /* The property a column belongs to, which is the map read the other way
     * round. Only ever asked about a key, so a scan of a handful of names. */
    #property(info) {
        const blank = this.#blank();

        for (const name of blank.PropertyNames()) {
            const it = blank.PropertyInfo(name);
            if (it && it.Column === info.Column)
                return name;
        }
        /* Unreachable: `info` came from this same walk. */
        throw new Error(`${this.#of.name} has no field for ${info.Column}`);
    }

    /* A record of some other shape, caught before its fields become a
     * statement about the wrong table. */
    #mine(rec) {
        if (!(rec instanceof this.#of))
            throw new TypeError(
                `${this.#name} holds ${this.#of.name}, and that is ` +
                `${rec && rec.constructor ? `a ${rec.constructor.name}`
                                          : `${typeof rec}`}`);
    }
};

/*
 * `conn.Table(name, of)` -- on the prototype from here, because a Table is JS
 * and a connection is C, and this is the seam.  Hung on `Connection` itself
 * rather than on the sqlite driver's own object, so every driver gets it for
 * nothing.
 */
if (GLOBAL.Connection) {
    /**
     * a [`Table`](docs/reference/globals/Database.md): the rows of `name` as
     * records of `Shape`
     * @returns {Table}
     */
    GLOBAL.Connection.prototype.Table = function (name, of) {
        return new GLOBAL.Table(this, name, of);
    };

    /**
     * a [`Cursor`](docs/reference/globals/Database.md): the rows a statement
     * answers, counted, and read a window at a time
     * @options Window
     * @returns {Cursor}
     */
    GLOBAL.Connection.prototype.Cursor = function (sql, params = undefined, options = undefined) {
        __bta_refuse(options, "Connection", "Cursor");
        return new GLOBAL.Cursor(this, sql, params, options);
    };
}

/* Two row values the same, for `Update`: text, numbers, booleans and null by
 * value; anything else (a `Bytes`) only when it is the same object, so a
 * column holding one is written whenever it is there. Not `sameValue`, which
 * is the serialiser's (above): a second declaration of that name replaced the
 * first for the whole file, and `.form` files began writing defaults. */
function sameColumnValue(a, b) {
    return a === b;
}

/*
 * Cursor -- the rows a statement answers, **without all of them at once**.
 *
 * Stage 3 of `docs/plans/data-plan.md`: a grid over a table bigger than a
 * screen (`TableView`'s on-demand `Count` and `Data`) and a loop over one
 * bigger than memory. Three ways in:
 *
 *   Count       how many rows, by `SELECT count(*)` over the statement
 *   Row(i)      one row, from a **window** of `Window` rows read with
 *               `LIMIT`/`OFFSET` around it -- `Data(row, column)` runs while
 *               the row is drawn, so it has to be a lookup, and a window is a
 *               few dozen lookups per statement
 *   Each(fn)    every row, one at a time, never an array (the driver's `Each`)
 *
 * **The statement says its order.** `LIMIT`/`OFFSET` over a statement with no
 * `ORDER BY` is undefined in SQL, so two windows could overlap or miss a row;
 * nothing here can add one to a statement it does not parse. Order by a key,
 * and for names by `locale_key(name)`, which is the language's order and not
 * the bytes'.
 *
 * **What it has read, it keeps until `Refresh()`**: the count and the window.
 * A grid that wrote a row asks again.
 *
 * Portable: it asks a connection for `Query`, `Each` and `Dialect` and nothing
 * else, so a second driver has it for nothing. The statement is wrapped as a
 * subquery, after a newline -- a `--` comment at its end would otherwise take
 * the `LIMIT` with it -- and without a trailing `;`.
 */
GLOBAL.Cursor = class Cursor {
    #conn;
    #sql;
    #params;
    #window;
    #load;
    #count = -1;
    #from  = -1;
    #rows  = [];

    constructor(conn, sql, params, options) {
        if (!conn || typeof conn.Query !== "function")
            throw new TypeError("Cursor: expected a connection -- one a driver " +
                                "opened, like Database.Sqlite(path)");
        if (typeof sql !== "string" || !sql.trim())
            throw new TypeError("Cursor: expected a statement");
        if (params !== undefined && params !== null && !Array.isArray(params))
            throw new TypeError("Cursor: the parameters are an array");
        const opts   = options || {};
        const window = opts.Window === undefined ? 200 : Number(opts.Window);
        if (!Number.isInteger(window) || window < 1)
            throw new RangeError("Cursor: Window is a count of rows, 1 or more");

        this.#conn   = conn;
        let end = sql.length;
        while (end > 0 && (sql[end - 1] === ";" || sql[end - 1].trim() === "")) end--;
        this.#sql    = sql.slice(0, end);
        this.#params = params ? params.slice() : [];
        this.#window = window;
        this.#load   = typeof opts[CURSOR_LOAD] === "function" ? opts[CURSOR_LOAD]
                                                               : (row) => row;
    }

    /** how many rows a window reads at once */
    get Window() { return this.#window; }

    /** how many rows the statement answers, asked once until `Refresh()` */
    get Count() {
        if (this.#count < 0) {
            const rows = this.#conn.Query(
                `SELECT count(*) AS n FROM (\n${this.#sql}\n)`, this.#params);
            this.#count = Number(rows[0].n);
        }
        return this.#count;
    }

    /**
     * one row by its position, `0` to `Count - 1`, from the window around it
     * -- a plain object as `Query` answers, or a record from `Table.Cursor`
     */
    Row(index) {
        if (!Number.isInteger(index) || index < 0 || index >= this.Count)
            throw new RangeError(`Cursor: ${index} is not a row -- there are ${this.Count}`);
        if (this.#from < 0 || index < this.#from || index >= this.#from + this.#rows.length) {
            const from = index - (index % this.#window);
            this.#rows = this.#read(from, this.#window).map(this.#load);
            this.#from = from;
        }
        return this.#rows[index - this.#from];
    }

    /**
     * `count` rows from `start`, fewer at the end; read in one statement
     * @returns {object[]}
     */
    Rows(start, count) {
        if (!Number.isInteger(start) || start < 0)
            throw new RangeError("Cursor: Rows(start, count) starts at a row, 0 or more");
        if (!Number.isInteger(count) || count < 0)
            throw new RangeError("Cursor: Rows(start, count) takes a count, 0 or more");
        return count ? this.#read(start, count).map(this.#load) : [];
    }

    /**
     * every row, one at a time, `fn(row)` for each; `false` from `fn` stops.
     * Answers how many were handed over. Never holds them all
     * @returns {number}
     */
    Each(fn) {
        if (typeof fn !== "function")
            throw new TypeError("Cursor: Each(fn) is called with each row");
        if (typeof this.#conn.Each !== "function")
            throw new TypeError("Cursor: this connection cannot read row by row");
        return this.#conn.Each(this.#sql, this.#params, (row) => fn(this.#load(row)));
    }

    /** forgets the count and the window, so the next question reads again */
    Refresh() {
        this.#count = -1;
        this.#from  = -1;
        this.#rows  = [];
        return this;
    }

    /* `LIMIT`/`OFFSET` around the statement, its placeholders numbered on. */
    #read(from, count) {
        const dialect = this.#conn.Dialect;
        const p  = dialect.Placeholder;
        const at = this.#params.length;
        const mark = (n) => (p.includes("%d") ? p.replace("%d", `${n}`) : p);

        /* `LIMIT … OFFSET` is not every engine's: SQL Server pages with
         * `OFFSET … FETCH` and an outer `ORDER BY`, which nobody has run
         * here yet. Said, rather than sent and refused by the server. */
        if (dialect.Page !== undefined && dialect.Page !== "Limit")
            throw new Error(`Cursor: this engine (${this.#conn.Dbms || "?"}) has ` +
                            `no LIMIT/OFFSET, and its way of paging is not built ` +
                            `-- use Each, or Query with the engine's own paging`);

        /* The alias is PostgreSQL's before 16, which refuses a subquery in
         * FROM without one; sqlite takes it as well. */
        return this.#conn.Query(
            `SELECT * FROM (\n${this.#sql}\n) AS bta_page LIMIT ${mark(at + 1)} ` +
            `OFFSET ${mark(at + 2)}`,
            this.#params.concat([count, from]));
    }
};

/*
 * What leaves the block.
 *
 * forms.js is the other half of the prelude and is evaluated next, before the
 * hatches close: it builds on the reflection captured at the top of this file
 * and on the record helpers, and it reads them from here -- the two files used
 * to share them through the global lexical scope, which is the scope a program
 * shares too. `__prelude__` is not enumerable and is deleted with the hatches;
 * a `Task` evaluates this file and not forms.js, and its hatches delete it all
 * the same.
 *
 * C calls the test run by name, through the door the hosts that run tests
 * install. A worker's thread has none, so its rad.js hands nothing over.
 */
/*
 * **A literal is a pattern for `Regex`, and nothing runs it but `Regex`.** Its
 * own `test` and `exec`, and the hooks `String.prototype.replace`, `split`,
 * `match`, `matchAll` and `search` call, are refusals that name the `Regex`
 * call to write -- installed last, after everything above captured
 * `regexpExec`. A hook is replaced and not deleted: without one the string
 * method reads the pattern as the text "/x/" and answers nothing, silently.
 * `Symbol.match` stays a function, so the engine still knows a literal for a
 * pattern (`IsRegExp`) and `startsWith(/x/)` still refuses it.
 */
{
    const proto = RegularExpression.prototype;
    const shown = (re) => (re instanceof RegularExpression
        ? `/${re.source}/${re.flags}` : "pattern");
    const all   = (re) => re instanceof RegularExpression && re.flags.includes("g");
    const refuse = (asked, use) => function () {
        throw new TypeError(`${asked(this)} is not part of this language: ` +
                            `use new Regex(${shown(this)}).${use(this)}`);
    };
    proto.test = refuse((re) => `${shown(re)}.test(text)`, () => "IsMatch(text)");
    proto.exec = refuse((re) => `${shown(re)}.exec(text)`, () => "Match(text)");
    proto[Symbol.replace] = refuse((re) => `text.replace(${shown(re)}, …)`,
        (re) => (all(re) ? "Replace(text, replacement)" : "Replace(text, replacement, 1)"));
    proto[Symbol.split] = refuse((re) => `text.split(${shown(re)})`, () => "Split(text)");
    proto[Symbol.match] = refuse((re) => `text.match(${shown(re)})`,
        (re) => (all(re) ? "Matches(text)" : "Match(text)"));
    proto[Symbol.matchAll] = refuse((re) => `text.matchAll(${shown(re)})`, () => "Matches(text)");
    proto[Symbol.search] = refuse((re) => `text.search(${shown(re)})`, () => "Match(text), and its Index");
}

defineProperty(GLOBAL, "__prelude__", {
    configurable: true,
    value: { defineProperty, prototypeOf, ownNames, ownDescriptor, objectProto,
             hasOwn, defaultsFor, sameValue, savableValue, namespaces },
});
if (typeof preludeHooks === "function") preludeHooks({ runTests });
}
