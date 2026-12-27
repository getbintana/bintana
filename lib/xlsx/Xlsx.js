/*
 * A workbook, read from somebody else's file and written for somebody else's.
 *
 *     const sheets = Xlsx.Read("budget.xlsx");
 *     sheets[0].Rows[2][1]                  // "1234.50", as the file holds it
 *
 *     Xlsx.Write("clients.xlsx", [{
 *         Name:    "Clients",
 *         Columns: [{ Text: "Name" }, { Text: "Balance", Kind: "money" }, { Text: "Since", Kind: "date" }],
 *         Rows:    [["Álvarez", new Decimal("120.50"), "2024-03-01"]],
 *     }]);
 *
 * An `.xlsx` is a zip of XML parts, so both directions are two jobs: `Zip` is the
 * container and `Xml` the parts. Reading has one more: the sheet is not
 * self-contained. Which `worksheets/sheetN.xml` is "the second sheet" is in
 * `workbook.xml` and its relationships; a cell's text may be an index into
 * `sharedStrings.xml`; whether a number is a date is a style in `styles.xml`; and
 * a date may count from 1904. Writing builds the parts it needs and nothing more.
 *
 * Nothing here is a spreadsheet engine: no formulas (a cell answers the value the
 * program that saved it cached), no merged cells, no colours, no images, and
 * styles only as far as "is this number a date". It is what an application needs
 * to hand a table to somebody who will open it in a spreadsheet program, and to
 * take one from somebody who already did.
 *
 * **The name is the format and not the program**: `xlsx` is the extension of
 * ECMA-376, and a class called after a vendor would promise its product.
 *
 * ## What a read answers
 *
 * `Read(path)` answers every sheet, in the workbook's order, and
 * `ReadSheet(path, which)` one of them, by position or by name; `Sheets(path)`
 * answers the tab names. A sheet is
 *
 *     { Name, Rows, Width, Truncated, Merges, HiddenRows, HiddenColumns, Formulas }
 *
 * **A cell is the value the file holds, typed**: text is a string (`01234` is
 * still the postal code), a number is a `number` -- Excel keeps one as a double,
 * so `1234.50` arrives `1234.5` -- a boolean is `true` or `false`, and a date,
 * which is a serial number whose meaning is a style, is text: `YYYY-MM-DD`,
 * `YYYY-MM-DD HH:MM[:SS]` or `HH:MM` -- and a length of time (`[h]:mm`) is its
 * hours, however many: `36:00`. An error keeps its own text (`#DIV/0!`)
 * and an empty cell is `""`. Nothing is guessed from how a value looks: the
 * cell's own type decides, which is the one thing this can do and the text of a
 * CSV cannot.
 *
 * A row is as long as its last cell: a hole inside it is `""`, and the cells
 * after it are simply not there, so `Width` is how many columns the widest row
 * has. A row that the file omits is an empty row, because its number is the
 * truth of where the next one goes.
 *
 * **Merges, hidden rows and columns, and formulas are reported, not applied.**
 * `Merges` is `[{ Ref, Top, Left, Bottom, Right }]` (0-based, inclusive) and
 * `FillMerges: true` copies the top-left value across each range in `Rows`;
 * `HiddenRows` and `HiddenColumns` are the indices the file hides, so an
 * importer can leave them out; `Formulas` maps a cell reference to the formula
 * the file carries, because `Rows` has the value the saver cached and nothing
 * here recalculates.
 *
 * **Reading is synchronous**, and a big sheet is seconds of parsing, so an
 * application with a window reads it in a `Task` -- a worker reaches this
 * library like any other, `import { Xlsx } from "xlsx"` -- and shows the rows it
 * gets. `MaxRows` and `MaxColumns` are there for that caller: a viewer that
 * holds a ceiling asks for it and draws *only the first part* from `Truncated`,
 * while an importer that wants everything leaves them at the format's own limits
 * (1,048,576 by 16,384, which is where Excel stops too). **A trailing
 * `Cancellable` stops a read between rows**, which is what a `Task` hands `Run`
 * as `this.Cancellable`: a sheet nobody is waiting for stops at once.
 *
 * ## What each kind of cell is, because Excel holds them as different things
 *
 * A cell is **text**, a **number**, a **date** or a **boolean**, and which one is not
 * decided by how it looks: `01234` is a postal code and must stay text, or Excel turns
 * it into 1234 and a customer in Córdoba is somewhere else. So a column says its `Kind`
 * and the value is held to it, and a value that cannot be that kind is *refused naming
 * the cell*, not written as something near it.
 *
 *   text    the default. Held as an inline string, with its spaces kept and every
 *           character XML cannot carry taken out -- see `clean` below for why that
 *           is this file's decision and not `Xml`'s.
 *   number  a number as it is. A `Decimal` goes in by its own digits (`120.50`), since
 *           `"120.50"` as text is the one thing a column of money must not be.
 *   money   a number shown with two decimals (`0.00`).
 *   date    `"YYYY-MM-DD"`, which is what `Field.Date` holds. Written as a serial
 *           number with a date format, because that is what a date *is* in this format.
 *           One before 1900-03-01 is written as text: the numbers count a 29 February
 *           1900 that was not, and have none for what came before that January.
 *   bool    `true` or `false`.
 *
 * An empty value (`null`, `undefined`, `""`) is no cell at all, which is how an empty
 * cell is written, and not an empty string that a formula would count.
 *
 * ## Money, and the limit it has
 *
 * Excel keeps a number as a double, so a `Decimal` of more than fifteen significant
 * digits does not survive the trip: that is Excel's limit and not this file's, and the
 * alternative -- writing the digits as text -- would be a column nobody can sum.
 *
 * ## The container
 *
 * `Zip.Create` writes to a temporary and `Finish()` puts it at the path, so an export
 * that fails half way leaves the old file where it was and nothing beside it. The
 * parts are added in the order the format's own writers use, and every name is a
 * fixed one -- nothing here builds a path out of data.
 *
 * It needs libxml2, which is optional when the runtime is built: `Available` is the
 * build's answer, and without it `Read`, `ReadSheet`, `Sheets` and `Write` refuse
 * with a sentence naming the package instead of reading or writing anything.
 */
"use strict";

const SPREADSHEET = "http://schemas.openxmlformats.org/spreadsheetml/2006/main";
const OFFICE_REL  = "http://schemas.openxmlformats.org/officeDocument/2006/relationships";
const PACKAGE_REL = "http://schemas.openxmlformats.org/package/2006/relationships";
const CONTENT     = "http://schemas.openxmlformats.org/package/2006/content-types";
const XML_NS      = "http://www.w3.org/XML/1998/namespace";

/* `r:id` on a sheet: the workbook's own relationship to the sheet's part. */
const RELS = OFFICE_REL;

/* The format's grid, which is also Excel's: a file with a cell outside it is one
 * Excel offers to repair, and a request for more than it is refused rather than
 * quietly answered with less. */
const MAX_ROWS = 1048576, MAX_COLS = 16384;

/* The cell styles, by the index a cell names with `s=`. They have to agree with
 * the order `Xlsx.styles()` writes the `xf` elements in, and nothing checks. */
const STYLE_DEFAULT = 0, STYLE_HEADER = 1, STYLE_DATE = 2, STYLE_MONEY = 3;

/* 1900-03-01, the first day every program reads the same number for. */
const FIRST_DATE = 61;

export class Xlsx {

    /**
     * whether this build can read and write a workbook: libxml2 is optional, and
     * it is what the parts are parsed and written with
     */
    static get Available() { return Xml.Available; }

    /**
     * reads every sheet of the workbook at `path`, in the workbook's order, as
     * `[{ Name, Rows, Width, Truncated, Merges, HiddenRows, HiddenColumns,
     * Formulas }]`; a cell is the value the file holds, typed, and a date is
     * text as `YYYY-MM-DD`. `options.MaxRows` (1,048,576 unless told) and
     * `options.MaxColumns` (16,384) cap the read and `Truncated` says the sheet
     * had more; `options.FillMerges` copies a merged range's value across it. A
     * trailing `Cancellable` stops the read between rows. **Throws** naming the
     * file for one that is not a zip, is not a workbook, or is malformed
     * @options MaxRows, MaxColumns, FillMerges
     */
    static Read(path, options, cancellable) {
        const where  = "Xlsx.Read";
        const args   = Xlsx.args(options, cancellable, where);
        const limits = Xlsx.limits(args.options, where);
        const zip    = Xlsx.open(path, where);

        try {
            const book   = Xlsx.book(zip, path, where);
            const ctx    = Xlsx.context(zip, path, book, where);
            const sheets = [];

            for (let i = 0; i < book.names.length; i++) {
                Xlsx.stopped(args.stop, where);
                sheets.push(Xlsx.sheetAt(zip, path, ctx, i, limits, where, args.stop));
            }
            return sheets;
        } finally {
            zip.Close();
        }
    }

    /**
     * reads one sheet of the workbook at `path`: `which` is its position (0 for
     * the first, the default) or its name. Answers one item of `Read`. The
     * options are `Read`'s, a trailing `Cancellable` stops it between rows, and
     * it **throws** naming the sheet when `which` is neither there nor in range
     * @options MaxRows, MaxColumns, FillMerges
     */
    static ReadSheet(path, which, options, cancellable) {
        const where  = "Xlsx.ReadSheet";
        const args   = Xlsx.args(options, cancellable, where);
        const limits = Xlsx.limits(args.options, where);
        const zip    = Xlsx.open(path, where);

        try {
            const book  = Xlsx.book(zip, path, where);
            const index = Xlsx.position(book.names, which, path, where);
            const ctx   = Xlsx.context(zip, path, book, where);

            return Xlsx.sheetAt(zip, path, ctx, index, limits, where, args.stop);
        } finally {
            zip.Close();
        }
    }

    /**
     * the workbook's sheet names, in the order the workbook lists them -- what a
     * window puts in a list before reading one. Throws as `Read` does
     */
    static Sheets(path) {
        const where = "Xlsx.Sheets";
        const zip   = Xlsx.open(path, where);

        try {
            return Xlsx.book(zip, path, where).names;
        } finally {
            zip.Close();
        }
    }

    /**
     * writes `sheets` as an `.xlsx` at `path`; answers the number of sheets. Each
     * sheet is `{ Name, Columns, Rows }`, a column's `Kind` being `text` (the
     * default), `number`, `money`, `date` or `bool`. **Throws** naming the cell for
     * a value that cannot be its kind, and naming the package when the build has no
     * libxml2
     */
    static Write(path, sheets) {
        if (!Xml.Available)
            throw new Error("Xlsx.Write: this build of Bintana has no libxml2, which writing a workbook needs");
        if (!Array.isArray(sheets) || !sheets.length)
            throw new Error("Xlsx.Write: there is nothing to write -- give it at least one sheet");

        Xlsx.checkNames(sheets);

        /* Every part is built before the archive is opened, so a value refused
         * half way through the third sheet writes nothing at all. */
        const parts = [
            ["[Content_Types].xml",        Xlsx.contentTypes(sheets.length)],
            ["_rels/.rels",                Xlsx.packageRels()],
            ["xl/workbook.xml",            Xlsx.workbook(sheets)],
            ["xl/_rels/workbook.xml.rels", Xlsx.workbookRels(sheets.length)],
            ["xl/styles.xml",              Xlsx.styles()],
        ];

        sheets.forEach((sheet, i) => parts.push([`xl/worksheets/sheet${i + 1}.xml`, Xlsx.sheet(sheet)]));

        const zip = Zip.Create(path);

        try {
            for (const [name, tree] of parts)
                zip.Add(name, Xml.Stringify(tree));
            zip.Finish();
        } catch (e) {
            zip.Abort();
            throw e;
        }
        return sheets.length;
    }

    /* --- reading: the container and the book -------------------------------- */

    static open(path, where) {
        if (!Xml.Available)
            throw new Error(`${where}: this build of Bintana has no libxml2, which reading a workbook needs`);

        try {
            return Zip.Open(path);
        } catch (e) {
            const said = Xlsx.notAZip(path);

            if (said)
                throw new Error(`${where}: ${said}`);
            throw e;
        }
    }

    /*
     * What a file is when `Zip.Open` says it is not a zip: **identifying the
     * workbook's family is this library's job and not the container's.** Zip is
     * a reader of a format that has nothing to do with spreadsheets, and putting
     * Excel's names in it would make every other caller of `Zip.Open` carry
     * them.
     *
     * An `.xls`, a workbook protected with a password and a Word document are
     * all OLE containers, and the desktop's content type names the family. It
     * is a type and not a guessed suffix: GIO sniffs the bytes when the name
     * does not say, which is why a file with no extension is recognised too.
     * Answers a sentence, or `null` when there is nothing better to say than
     * Zip's own.
     */
    static notAZip(path) {
        if (typeof path !== "string" || !path)
            return null;

        const info = File.Info(path);

        if (!info || info.IsDir)
            return null;

        switch (Xlsx.contentType(info.Type)) {
        case "application/vnd.ms-excel":
            return `'${path}' is an Excel 97-2003 workbook (.xls), which is an OLE container and not a zip; save it as .xlsx`;

        case "application/msword":
        case "application/vnd.ms-word":
            return `'${path}' is a Word document, not a workbook`;

        case "application/x-ole-storage":
        case "application/x-ms-ole-storage":
            return `'${path}' is an OLE container, not a zip: an .xls, a workbook protected with a password, or a Word document -- save an .xls as .xlsx, and a protected workbook without its password`;

        case "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet":
        case "application/vnd.openxmlformats-officedocument.spreadsheetml.template":
        case "application/vnd.ms-excel.sheet.macroEnabled.12":
        case "application/vnd.ms-excel.template.macroEnabled.12":
            return `'${path}' is not a readable zip: it is damaged, or protected with a password (an unprotected workbook is a zip)`;

        default:
            return null;
        }
    }

    /* The content type, with the suffix a platform with no MIME database answers
     * turned into the type: `File.Info` reports `.xls` there, and this is the
     * one place that knows which type an `.xls` is. */
    static contentType(type) {
        const known = [
            [".xls",  "application/vnd.ms-excel"],
            [".xlsx", "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet"],
            [".xlsm", "application/vnd.ms-excel.sheet.macroEnabled.12"],
            [".doc",  "application/msword"],
        ];
        const lower = String(type || "").toLowerCase();

        for (const [suffix, mime] of known)
            if (lower === suffix)
                return mime;
        return type;
    }

    /* A part, parsed, with the file and the part named when it is not XML. A
     * corrupted entry is `Zip`'s refusal and keeps its own sentence. */
    static parse(zip, path, part, where) {
        const bytes = zip.Read(part);

        try {
            return Xml.ParseBytes(bytes).Root;
        } catch (e) {
            throw new Error(`${where}: '${path}' has ${part}, which is not readable XML: ${e.message}`);
        }
    }

    /* The workbook's shape: what its parts are called, the tab names, and the
     * epoch its dates count from. */
    static book(zip, path, where) {
        const entries = zip.Entries.map((e) => e.Name);

        if (!entries.includes("xl/workbook.xml"))
            throw new Error(`${where}: '${path}' is a zip, but not a spreadsheet: it has no xl/workbook.xml`);

        const root  = Xlsx.parse(zip, path, "xl/workbook.xml", where);
        const list  = root.Find("sheets");
        const nodes = list ? list.FindAll("sheet") : [];

        if (!nodes.length)
            throw new Error(`${where}: '${path}' has no sheets`);

        const names = nodes.map((node, i) => {
            const name = node.Attr("name");

            if (!name)
                throw new Error(`${where}: sheet ${i + 1} of '${path}' has no name`);
            return name;
        });

        const pr = root.Find("workbookPr");

        return {
            entries,
            nodes,
            names,
            epoch1904: !!pr && new Regex(/^(1|true)$/i).IsMatch(pr.Attr("date1904") || ""),
        };
    }

    /* Everything the cells of any sheet need besides the sheet itself: where each
     * part is, the shared strings, and which styles are dates. Parsed once for a
     * whole `Read`, so twenty sheets parse `sharedStrings.xml` once. */
    static context(zip, path, book, where) {
        const rels = Xlsx.rels(zip, path, book.entries, where);

        return {
            entries:    book.entries,
            names:      book.names,
            parts:      book.nodes.map((node, i) => Xlsx.partOf(rels, node, i)),
            shared:     Xlsx.sharedStrings(zip, path, book.entries, where),
            dateStyles: Xlsx.dateStyles(zip, path, book.entries, where),
            epoch1904:  book.epoch1904,
        };
    }

    /* `rId` -> target, from the workbook's relationships. The keys are prefixed
     * and read with `Dictionary.Has`: an id comes from the file, and `__proto__`
     * is one it could carry. */
    static rels(zip, path, entries, where) {
        const out = {};

        if (!entries.includes("xl/_rels/workbook.xml.rels"))
            return out;

        for (const r of Xlsx.parse(zip, path, "xl/_rels/workbook.xml.rels", where).FindAll("Relationship")) {
            const id = r.Attr("Id"), target = r.Attr("Target");

            if (id && target)
                out["$" + id] = target;
        }
        return out;
    }

    /* Which file is sheet number `index`: the workbook names it by a relationship
     * id and the relationships say where that is, relative to `xl/`. A file with no
     * relationships at all is read by the numbering every producer uses. */
    static partOf(rels, sheet, index) {
        const rid = sheet.AttrNS(RELS, "id");
        const key = rid === null ? "" : "$" + rid;
        const target = key && Dictionary.Has(rels, key) ? rels[key] : null;

        if (!target)
            return `xl/worksheets/sheet${index + 1}.xml`;
        if (target.startsWith("/"))
            return Xlsx.resolve("", target.slice(1));
        return Xlsx.resolve("xl/", target);
    }

    /* "xl/" and "../worksheets/x.xml" -> "worksheets/x.xml": `.` and `..` are
     * resolved here so the name is the zip's own, never a path on disk. */
    static resolve(base, target) {
        const parts = [];

        for (const part of (base + target).split("/")) {
            if (part === "" || part === ".")
                continue;
            if (part === "..") {
                parts.pop();
                continue;
            }
            parts.push(part);
        }
        return parts.join("/");
    }

    /* Every `<si>` as its text: `<t>` directly, and inside runs (`<r><t>`) when
     * the text is formatted. Phonetic hints (`rPh`) are deliberately not read:
     * they are the reading of the text, not the text. */
    static sharedStrings(zip, path, entries, where) {
        if (!entries.includes("xl/sharedStrings.xml"))
            return [];

        const sst = Xlsx.parse(zip, path, "xl/sharedStrings.xml", where);

        return sst.FindAll("si").map((si) => Xlsx.textOf(si));
    }

    static textOf(si) {
        if (!si)
            return "";

        let out = "";

        for (const child of si.Children) {
            if (child.Name === "t")
                out += child.Text;
            else if (child.Name === "r")
                for (const t of child.FindAll("t"))
                    out += t.Text;
        }
        return out;
    }

    /* The cell styles (`s="1"`) that are dates, by index: `"date"`, or
     * `"elapsed"` for a length of time. */
    static dateStyles(zip, path, entries, where) {
        const out = {};

        if (!entries.includes("xl/styles.xml"))
            return out;

        const styles = Xlsx.parse(zip, path, "xl/styles.xml", where);
        const codes  = {};
        const fmts   = styles.Find("numFmts");

        for (const f of fmts ? fmts.FindAll("numFmt") : [])
            codes[Number(f.Attr("numFmtId"))] = f.Attr("formatCode");

        const xfs = styles.Find("cellXfs");
        let   i = 0;

        for (const xf of xfs ? xfs.FindAll("xf") : []) {
            const id = Number(xf.Attr("numFmtId"));

            if (Xlsx.isElapsedFormat(id, codes[id]))
                out[i] = "elapsed";
            else if (Xlsx.isDateFormat(id, codes[id]))
                out[i] = "date";
            i++;
        }
        return out;
    }

    /* Whether a number format shows a date or a time. The built-in ids are the
     * specification's table (14-22, 27-36, 45-47, 50-58); a custom one is a date
     * if, once what is quoted, escaped or in brackets is taken out, a letter that
     * means a year, month, day, hour or second is left. */
    static isDateFormat(id, code) {
        if ((id >= 14 && id <= 22) || (id >= 27 && id <= 36) || (id >= 45 && id <= 47) ||
            (id >= 50 && id <= 58))
            return true;
        if (!code)
            return false;

        let bare = new Regex(/"[^"]*"/).Replace(code, "");
        bare = new Regex(/\[[^\]]*\]/).Replace(bare, "");
        bare = new Regex(/\\./).Replace(bare, "");

        return new Regex(/[ymdhs]/i).IsMatch(bare);
    }

    /* Whether a format counts hours, minutes or seconds past their turn: the unit
     * in brackets, `[h]:mm`, or the built-in 46. It is a length of time and no
     * date, however many days the serial has. */
    static isElapsedFormat(id, code) {
        if (id === 46)
            return true;
        return !!code && new Regex(/\[(h+|m+|s+)\]/i)
            .IsMatch(new Regex(/"[^"]*"/).Replace(code, ""));
    }

    /* A length of time as text, `36:00` or `36:00:05`: hours, as many as there
     * are, whichever unit the cell shows it in. */
    static elapsedText(serial) {
        const all = Math.round(Math.abs(serial) * 86400);
        const pad = (n) => String(n).padStart(2, "0");
        const s   = all % 60;

        return (serial < 0 && all ? "-" : "") + pad(Math.floor(all / 3600))
             + `:${pad(Math.floor(all / 60) % 60)}` + (s ? `:${pad(s)}` : "");
    }

    /* A date serial as text. Day 0 is 1899-12-30 -- not 12-31, because the format
     * inherits a leap year 1900 never had, which only matters before March of it --
     * or 1904-01-01 in the workbooks that say so. */
    static dateText(serial, epoch1904) {
        const base = epoch1904 ? Date.UTC(1904, 0, 1) : Date.UTC(1899, 11, 30);
        const days = Math.floor(serial);
        const secs = Math.round((serial - days) * 86400);
        const when = new Date(base + days * 86400000 + secs * 1000);
        const pad  = (n) => String(n).padStart(2, "0");
        const time = `${pad(when.getUTCHours())}:${pad(when.getUTCMinutes())}`
                   + (when.getUTCSeconds() ? `:${pad(when.getUTCSeconds())}` : "");

        if (days === 0)
            return time;

        const day = `${when.getUTCFullYear()}-${pad(when.getUTCMonth() + 1)}-${pad(when.getUTCDate())}`;

        return secs ? `${day} ${time}` : day;
    }

    /* "AB" -> 27, with A = 0, for a cell's column. */
    static columnOf(letters) {
        let n = 0;

        for (const ch of letters.toUpperCase())
            n = n * 26 + (ch.charCodeAt(0) - 64);
        return n - 1;
    }

    /* A sheet's position from what the caller asked for: a position or a name. */
    static position(names, which, path, where) {
        if (which === undefined || which === null)
            return 0;

        if (typeof which === "number") {
            if (!Number.isInteger(which) || which < 0 || which >= names.length)
                throw new Error(`${where}: '${path}' has ${names.length} sheet${names.length === 1 ? "" : "s"}, and there is no sheet ${which}`);
            return which;
        }

        if (typeof which === "string") {
            for (let i = 0; i < names.length; i++)
                if (names[i] === which)
                    return i;
            throw new Error(`${where}: '${path}' has no sheet called '${which}'; it has ${names.map((n) => `'${n}'`).join(", ")}`);
        }

        throw new Error(`${where}: a sheet is named or numbered, not ${JSON.stringify(which)}`);
    }

    /* `options` and the trailing token, whichever way they were given: a
     * `Cancellable` as the second argument is a caller who has no options. */
    static args(options, cancellable, where) {
        if (Xlsx.isCancellable(options) && cancellable === undefined) {
            cancellable = options;
            options = undefined;
        }
        if (cancellable !== undefined && cancellable !== null && !Xlsx.isCancellable(cancellable))
            throw new Error(`${where}: a Cancellable is the last argument, after the options`);
        return { options, stop: cancellable || null };
    }

    /* The token is the runtime's class; this asks what it does, so a wrapper
     * from another host -- a worker's -- is accepted just the same. */
    static isCancellable(value) {
        return value !== null && typeof value === "object" &&
               typeof value.Cancel === "function" && typeof value.Cancelled === "boolean";
    }

    static stopped(stop, where) {
        if (stop && stop.Cancelled)
            throw new Error(`${where}: cancelled`);
    }

    /* The limits a caller may put on a read, the format's own unless told. */
    static limits(options, where) {
        const out = { rows: MAX_ROWS, cols: MAX_COLS, fill: false };

        if (options === undefined || options === null)
            return out;
        if (typeof options !== "object" || Array.isArray(options))
            throw new Error(`${where}: options are an object with MaxRows, MaxColumns and FillMerges, not ${JSON.stringify(options)}`);

        for (const pair of Dictionary.Entries(options)) {
            if (pair.Key === "FillMerges") {
                if (typeof pair.Value !== "boolean")
                    throw new Error(`${where}: FillMerges is true or false, not ${JSON.stringify(pair.Value)}`);
                out.fill = pair.Value;
                continue;
            }

            if (pair.Key !== "MaxRows" && pair.Key !== "MaxColumns")
                throw new Error(`${where}: '${pair.Key}' is not an option; they are MaxRows, MaxColumns and FillMerges`);

            const most = pair.Key === "MaxRows" ? MAX_ROWS : MAX_COLS;

            if (!Number.isInteger(pair.Value) || pair.Value < 1 || pair.Value > most)
                throw new Error(`${where}: ${pair.Key} is a whole number from 1 to ${most}, not ${JSON.stringify(pair.Value)}`);

            if (pair.Key === "MaxRows")
                out.rows = pair.Value;
            else
                out.cols = pair.Value;
        }
        return out;
    }

    /* --- reading: a sheet ---------------------------------------------------- */

    /* One sheet, as the answers `Read` promises. A row's `r` is where it is, so an
     * omitted row is an empty one; a cell without `r` falls where it comes. A row
     * or a cell the caller's ceiling leaves out is `truncated`, while one outside
     * the format's grid is a file to refuse. */
    static sheetAt(zip, path, ctx, index, limits, where, stop) {
        const part = ctx.parts[index];
        const name = ctx.names[index];

        if (!ctx.entries.includes(part))
            throw new Error(`${where}: '${path}' lists the sheet '${name}' as ${part}, which the file does not hold`);

        const root = Xlsx.parse(zip, path, part, where);
        const data = root.Find("sheetData");
        const rows = [], hiddenRows = [], formulas = {};
        let   width = 0, truncated = false, after = 0;

        for (const row of data ? data.FindAll("row") : []) {
            Xlsx.stopped(stop, where);

            const r = row.Attr("r");
            let   at;

            if (r === null) {
                at = after;
            } else {
                const n = Number(r);

                if (!Number.isInteger(n) || n < 1 || n > MAX_ROWS)
                    throw new Error(`${where}: '${path}' has a row numbered '${r}', and the format's rows are 1 to ${MAX_ROWS}`);
                at = n - 1;
            }
            after = at + 1;

            if (at >= limits.rows) {
                truncated = true;
                continue;
            }
            if (Xlsx.hidden(row))
                hiddenRows.push(at);
            while (rows.length < at)
                rows.push([]);

            const cells = [];
            let   col = 0, next = 0;

            for (const c of row.FindAll("c")) {
                const ref = c.Attr("r");

                if (ref === null) {
                    col = next;
                } else {
                    const m = new Regex(/^([A-Za-z]+)[0-9]+$/).Match(ref);

                    if (!m)
                        throw new Error(`${where}: '${path}' has a cell called '${ref}', which is not a cell reference`);
                    col = Xlsx.columnOf(m.Group(1));
                }
                next = col + 1;

                if (col >= MAX_COLS)
                    throw new Error(`${where}: '${path}' has a cell in column ${col + 1}, and the format's columns are 1 to ${MAX_COLS}`);
                if (col >= limits.cols) {
                    truncated = true;
                    continue;
                }
                while (cells.length < col)
                    cells.push("");
                cells[col] = Xlsx.value(c, ctx);

                /* The formula the file carries, beside the value it cached. */
                const f = c.Find("f");

                if (f && f.Text)
                    formulas[`${Xlsx.letters(col)}${at + 1}`] = f.Text;
            }

            width = Math.max(width, cells.length);
            rows[at] = cells;
        }

        /* A row set out of order left holes where none was written; they are
         * empty rows, which is what a hole between two numbered rows means. */
        for (let i = 0; i < rows.length; i++)
            if (rows[i] === undefined)
                rows[i] = [];

        const merges = Xlsx.merges(root);

        if (limits.fill) {
            Xlsx.fillMerges(rows, merges, limits);
            for (const row of rows)
                width = Math.max(width, row.length);
        }

        return {
            Name: name,
            Rows: rows,
            Width: width,
            Truncated: truncated,
            Merges: merges,
            HiddenRows: hiddenRows.sort((a, b) => a - b),
            HiddenColumns: Xlsx.hiddenColumns(root).sort((a, b) => a - b),
            Formulas: formulas,
        };
    }

    /* `<row hidden="1">` and `<col hidden="1">`: the file's way of saying a row
     * or a column is there and folded away. */
    static hidden(node) {
        return new Regex(/^(1|true)$/i).IsMatch(node.Attr("hidden") || "");
    }

    static hiddenColumns(root) {
        const out  = [];
        const cols = root.Find("cols");

        for (const col of cols ? cols.FindAll("col") : []) {
            if (!Xlsx.hidden(col))
                continue;

            const min = Number(col.Attr("min")), max = Number(col.Attr("max"));

            if (!Number.isInteger(min) || !Number.isInteger(max))
                continue;
            for (let i = Math.max(1, min); i <= Math.min(MAX_COLS, max); i++)
                out.push(i - 1);
        }
        return out;
    }

    /* `<mergeCells><mergeCell ref="A1:C2"/>`: the ranges, with their bounds. A
     * reference that is not one is ignored -- a merge is metadata, not a cell. */
    static merges(root) {
        const list = root.Find("mergeCells");
        const out  = [];

        for (const m of list ? list.FindAll("mergeCell") : []) {
            const ref = m.Attr("ref");
            const box = ref ? Xlsx.boxOf(ref) : null;

            if (box) {
                box.Ref = ref;
                out.push(box);
            }
        }
        return out;
    }

    /* "A1:C2" -> its corners, 0-based and inclusive; "A1" is one cell. */
    static boxOf(ref) {
        const m = new Regex(/^([A-Za-z]+)([0-9]+)(?::([A-Za-z]+)([0-9]+))?$/).Match(ref);

        if (!m)
            return null;

        const left   = Xlsx.columnOf(m.Group(1));
        const top    = Number(m.Group(2)) - 1;
        const toCol  = m.Group(3), toRow = m.Group(4);
        const right  = toCol === "" ? left : Xlsx.columnOf(toCol);
        const bottom = toRow === "" ? top : Number(toRow) - 1;

        if (left < 0 || right < left || right >= MAX_COLS ||
            !Number.isInteger(top) || top < 0 || top >= MAX_ROWS ||
            !Number.isInteger(bottom) || bottom < top || bottom >= MAX_ROWS)
            return null;
        return { Top: top, Left: left, Bottom: bottom, Right: right };
    }

    /* `FillMerges`: the top-left cell of a range is the value of the whole range,
     * and this copies it where there is room. A range whose top-left is empty
     * stays as it is, and one that reaches past the caller's ceiling is filled
     * only as far as the ceiling. */
    static fillMerges(rows, merges, limits) {
        for (const m of merges) {
            if (m.Bottom === m.Top && m.Right === m.Left)
                continue;

            const top = rows[m.Top], value = top ? top[m.Left] : undefined;

            if (value === undefined || value === "")
                continue;

            const last = Math.min(m.Bottom, rows.length - 1, limits.rows - 1);

            for (let r = m.Top; r <= last; r++) {
                const row = rows[r];

                if (!row)
                    continue;
                for (let c = m.Left; c <= m.Right && c < limits.cols; c++) {
                    while (row.length < c)
                        row.push("");
                    row[c] = value;
                }
            }
        }
    }

    /* What a cell is. `t` says how to read `<v>`; with none it is a number, and a
     * date style makes that number a date. A number arrives as the double the file
     * keeps, and a date as the text the rest of this library writes. */
    static value(c, ctx) {
        const type = c.Attr("t") || "n";
        const v    = c.Find("v");
        const raw  = v ? v.Text : "";

        switch (type) {
        case "s": {
            const at = Number(raw);

            return raw === "" || !Number.isInteger(at) || at < 0 || at >= ctx.shared.length ? "" : ctx.shared[at];
        }
        case "inlineStr": return Xlsx.textOf(c.Find("is"));
        case "str":       return raw;
        /* `1` and `0` are the specification's spelling; `true` is a producer
         * being helpful, and reading it as false would be the opposite. */
        case "b":         return raw === "1" || new Regex(/^true$/i).IsMatch(raw);
        case "e":         return raw;
        case "d":         return raw;
        default: {
            if (raw === "")
                return "";

            const style = c.Attr("s");

            const shows = style !== null && ctx.dateStyles[Number(style)];

            if (shows) {
                const serial = Number(raw);

                if (Number.isFinite(serial))
                    return shows === "elapsed" ? Xlsx.elapsedText(serial)
                                               : Xlsx.dateText(serial, ctx.epoch1904);
            }

            const n = Number(raw);

            return Number.isFinite(n) ? n : raw;
        }
        }
    }

    /* --- names and text --------------------------------------------------- */

    /*
     * Text with what XML cannot carry taken out: the control characters other than
     * tab, newline and return, U+FFFE and U+FFFF, and half of a surrogate pair.
     *
     * **`Xml` refuses these and this drops them, and both are right.** The runtime's
     * promise is that what it writes it can read, so it says no and names the
     * character; whether a stray `\u0001` pasted into a client's name should stop an
     * export is the application's question, and for a list somebody asked to take to
     * a spreadsheet the answer is no. A sheet's *name* is not cleaned: it is the
     * program's own text, and a bad one is a mistake to be told about.
     */
    static clean(text) {
        return new Regex(/[\u0000-\u0008\u000B\u000C\u000E-\u001F￾￿]|[\uD800-\uDBFF](?![\uDC00-\uDFFF])|(?<![\uD800-\uDBFF])[\uDC00-\uDFFF]/g).Replace(String(text), "");
    }

    /* A sheet's name is limited by the format and Excel refuses a workbook that
     * breaks the limits, with a message about repairing the file. */
    static checkNames(sheets) {
        const seen = {};

        for (const sheet of sheets) {
            const name = sheet.Name;

            if (typeof name !== "string" || !name.length || name.length > 31)
                throw new Error(`Xlsx.Write: a sheet's name is 1 to 31 characters, not ${JSON.stringify(name)}`);
            if (new Regex(/[\[\]:*?\/\\]/).IsMatch(name) || Xlsx.clean(name) !== name)
                throw new Error(`Xlsx.Write: the sheet name '${name}' has a character a sheet name cannot have ([ ] : * ? / \\ or a control character)`);
            if (name.startsWith("'") || name.endsWith("'"))
                throw new Error(`Xlsx.Write: the sheet name '${name}' starts or ends with an apostrophe`);
            if (Dictionary.Has(seen, "$" + name.toLowerCase()))
                throw new Error(`Xlsx.Write: two sheets are called '${name}' (names are compared without case)`);
            seen["$" + name.toLowerCase()] = true;
        }
    }

    /* 0 -> "A", 25 -> "Z", 26 -> "AA": a column's letters in a cell's reference. */
    static letters(n) {
        let out = "";

        for (let i = n + 1; i > 0; i = Math.floor((i - 1) / 26))
            out = String.fromCharCode(65 + ((i - 1) % 26)) + out;
        return out;
    }

    /* --- building a tree --------------------------------------------------- */

    /* A part's root, in its namespace; what is added under it takes the namespace
     * too, so no element below needs to say it. */
    static root(name, uri) {
        const el = Xml.Element(name);

        el.SetNamespace(uri);
        return el;
    }

    /* A child with its attributes, in the order given -- `Add` with a name makes
     * the element where it goes, with nothing copied. */
    static el(parent, name, attrs) {
        const el = parent.Add(name);

        for (const key of Dictionary.Keys(attrs || {}))
            el.SetAttr(key, String(attrs[key]));
        return el;
    }

    /* --- the parts that are the same for every workbook -------------------- */

    static contentTypes(count) {
        const t = Xlsx.root("Types", CONTENT);

        Xlsx.el(t, "Default", { Extension: "rels", ContentType: "application/vnd.openxmlformats-package.relationships+xml" });
        Xlsx.el(t, "Default", { Extension: "xml", ContentType: "application/xml" });
        Xlsx.el(t, "Override", { PartName: "/xl/workbook.xml",
                                  ContentType: "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml" });
        Xlsx.el(t, "Override", { PartName: "/xl/styles.xml",
                                  ContentType: "application/vnd.openxmlformats-officedocument.spreadsheetml.styles+xml" });
        for (let i = 1; i <= count; i++)
            Xlsx.el(t, "Override", { PartName: `/xl/worksheets/sheet${i}.xml`,
                                      ContentType: "application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml" });
        return t;
    }

    static packageRels() {
        const r = Xlsx.root("Relationships", PACKAGE_REL);

        Xlsx.el(r, "Relationship", { Id: "rId1", Type: `${OFFICE_REL}/officeDocument`, Target: "xl/workbook.xml" });
        return r;
    }

    /* The sheets, each pointing at its part through a relationship id -- `r:id`,
     * in a namespace the workbook declares a prefix for and is not itself in. */
    static workbook(sheets) {
        const book = Xlsx.root("workbook", SPREADSHEET);

        book.DeclareNamespace(OFFICE_REL, "r");

        const list = Xlsx.el(book, "sheets");

        sheets.forEach((s, i) => {
            Xlsx.el(list, "sheet", { name: s.Name, sheetId: i + 1 })
                 .SetAttrNS(OFFICE_REL, "id", `rId${i + 1}`);
        });
        return book;
    }

    static workbookRels(count) {
        const r = Xlsx.root("Relationships", PACKAGE_REL);

        for (let i = 1; i <= count; i++)
            Xlsx.el(r, "Relationship", { Id: `rId${i}`, Type: `${OFFICE_REL}/worksheet`, Target: `worksheets/sheet${i}.xml` });
        Xlsx.el(r, "Relationship", { Id: `rId${count + 1}`, Type: `${OFFICE_REL}/styles`, Target: "styles.xml" });
        return r;
    }

    /* The four styles a cell can name, in the order of the constants above. */
    static styles() {
        const st = Xlsx.root("styleSheet", SPREADSHEET);

        Xlsx.el(Xlsx.el(st, "numFmts", { count: 1 }), "numFmt", { numFmtId: 164, formatCode: "yyyy\\-mm\\-dd" });

        const fonts = Xlsx.el(st, "fonts", { count: 2 });
        const plain = Xlsx.el(fonts, "font");
        const bold  = Xlsx.el(fonts, "font");

        Xlsx.el(plain, "sz", { val: 11 });
        Xlsx.el(plain, "name", { val: "Calibri" });
        Xlsx.el(bold, "b");
        Xlsx.el(bold, "sz", { val: 11 });
        Xlsx.el(bold, "name", { val: "Calibri" });

        const fills = Xlsx.el(st, "fills", { count: 2 });

        Xlsx.el(Xlsx.el(fills, "fill"), "patternFill", { patternType: "none" });
        Xlsx.el(Xlsx.el(fills, "fill"), "patternFill", { patternType: "gray125" });

        const border = Xlsx.el(Xlsx.el(st, "borders", { count: 1 }), "border");

        for (const side of ["left", "right", "top", "bottom", "diagonal"])
            Xlsx.el(border, side);

        Xlsx.el(Xlsx.el(st, "cellStyleXfs", { count: 1 }), "xf", { numFmtId: 0, fontId: 0, fillId: 0, borderId: 0 });

        const xfs = Xlsx.el(st, "cellXfs", { count: 4 });

        Xlsx.el(xfs, "xf", { numFmtId: 0, fontId: 0, fillId: 0, borderId: 0, xfId: 0 });
        Xlsx.el(xfs, "xf", { numFmtId: 0, fontId: 1, fillId: 0, borderId: 0, xfId: 0, applyFont: 1 });
        Xlsx.el(xfs, "xf", { numFmtId: 164, fontId: 0, fillId: 0, borderId: 0, xfId: 0, applyNumberFormat: 1 });
        Xlsx.el(xfs, "xf", { numFmtId: 2, fontId: 0, fillId: 0, borderId: 0, xfId: 0, applyNumberFormat: 1 });

        Xlsx.el(Xlsx.el(st, "cellStyles", { count: 1 }), "cellStyle", { name: "Normal", xfId: 0, builtinId: 0 });
        return st;
    }

    /* --- writing a sheet ---------------------------------------------------- */

    static sheet(sheet) {
        const columns = sheet.Columns || [];
        const rows    = sheet.Rows || [];

        if (!columns.length)
            throw new Error(`Xlsx.Write: the sheet '${sheet.Name}' has no columns`);

        const ws     = Xlsx.root("worksheet", SPREADSHEET);
        const widths = columns.map((c) => Math.max(8, Math.min(60, (c.Width || String(c.Text).length + 4))));

        Xlsx.el(ws, "dimension", { ref: `A1:${Xlsx.letters(columns.length - 1)}${rows.length + 1}` });

        /* The header stays put when the rows scroll. */
        Xlsx.el(Xlsx.el(Xlsx.el(ws, "sheetViews"), "sheetView", { workbookViewId: 0 }), "pane",
                 { ySplit: 1, topLeftCell: "A2", activePane: "bottomLeft", state: "frozen" });

        /* The widths are known only once the rows have been looked at, and `cols`
         * comes before `sheetData` -- so it is placed now and filled at the end. */
        const cols = Xlsx.el(ws, "cols");
        const data = Xlsx.el(ws, "sheetData");

        /* The header row, in bold. */
        const header = Xlsx.el(data, "row", { r: 1 });

        columns.forEach((c, i) => Xlsx.text(header, `${Xlsx.letters(i)}1`, c.Text, STYLE_HEADER));

        rows.forEach((row, r) => {
            if (row.length > columns.length)
                throw new Error(`Xlsx.Write: row ${r + 1} of '${sheet.Name}' has ${row.length} values for ${columns.length} columns`);

            const line = Xlsx.el(data, "row", { r: r + 2 });

            columns.forEach((col, i) => {
                const ref = `${Xlsx.letters(i)}${r + 2}`;

                Xlsx.cell(line, ref, row[i], col.Kind || "text", `'${sheet.Name}' ${ref}`);
                if (typeof row[i] === "string" && (col.Kind || "text") === "text" && !col.Width)
                    widths[i] = Math.max(widths[i], Math.min(60, row[i].length + 2));
            });
        });

        widths.forEach((w, i) => Xlsx.el(cols, "col", { min: i + 1, max: i + 1, width: w, customWidth: 1 }));
        return ws;
    }

    static text(row, ref, value, style) {
        const c = Xlsx.el(row, "c", style ? { r: ref, s: style, t: "inlineStr" } : { r: ref, t: "inlineStr" });
        const t = Xlsx.el(Xlsx.el(c, "is"), "t");

        t.SetAttrNS(XML_NS, "space", "preserve");
        t.Text = Xlsx.clean(value);
    }

    /* One cell, as the kind its column says. `where` names it for the refusal. */
    static cell(row, ref, value, kind, where) {
        if (value === null || value === undefined || value === "")
            return;

        switch (kind) {
        case "text":
            Xlsx.text(row, ref, value, STYLE_DEFAULT);
            return;

        case "number":
        case "money": {
            const digits = String(value);

            /* Plain decimal digits and an optional exponent; `Infinity`, `NaN`
             * and "12 euros" are not numbers, and Excel's answer to one is a
             * workbook it offers to repair. */
            if (!new Regex(/^-?(\d+\.?\d*|\.\d+)([eE][+-]?\d+)?$/).IsMatch(digits))
                throw new Error(`Xlsx.Write: ${where} is ${JSON.stringify(digits)}, which is not a number`);

            const c = Xlsx.el(row, "c", kind === "money" ? { r: ref, s: STYLE_MONEY } : { r: ref });

            Xlsx.el(c, "v").Text = digits;
            return;
        }

        case "date": {
            const date = String(value);
            let   serial;

            /* Days since 1899-12-30, which is the format's day zero for every date
             * after 28 February 1900 -- the invented 29 February is before them.
             * `Day` and not `Date.UTC`, which made 2026-02-30 the 2nd of March. */
            try {
                serial = Day.Between("1899-12-30", date);
            } catch {
                throw new Error(`Xlsx.Write: ${where} is ${JSON.stringify(date)}, which is not a date as YYYY-MM-DD`);
            }

            if (serial < FIRST_DATE) {
                Xlsx.text(row, ref, date, STYLE_DEFAULT);
                return;
            }

            Xlsx.el(Xlsx.el(row, "c", { r: ref, s: STYLE_DATE }), "v").Text = String(serial);
            return;
        }

        case "bool":
            if (value !== true && value !== false)
                throw new Error(`Xlsx.Write: ${where} is ${JSON.stringify(value)}, which is not true or false`);
            Xlsx.el(Xlsx.el(row, "c", { r: ref, t: "b" }), "v").Text = value ? "1" : "0";
            return;

        default:
            throw new Error(`Xlsx.Write: ${where} has a column of kind '${kind}', which is not text, number, money, date or bool`);
        }
    }
}
