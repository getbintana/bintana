/*
 * `lib/xlsx`, held to what [docs/llm/xlsx.md](../../docs/llm/xlsx.md) promises.
 *
 * **A library agreeing with itself proves nothing**, so every claim is held to
 * the format and not to the round trip: the parts are opened with `Zip`, the
 * sheet is parsed with `Xml` and every kind of cell is read back where the
 * format puts it, and a workbook built by hand (shared strings, a sheet whose
 * file name is not its position, absent rows, a date that is only a number and
 * a style) is what the reader is asked about. The round trip has its own
 * assertions, but they say *these two agree* and not *this is an `.xlsx`*. A
 * value that *looks* right is not enough -- `01234` as a number shows the same
 * in a spreadsheet until somebody in Córdoba is somewhere else, and a date
 * written as text passes every reader that only shows values, which is why the
 * date is asserted as the serial plus the style that names the date format.
 * `unzip -t` is the second opinion when the machine has it; the program that
 * really opens a workbook is the app suite's `soffice`, which is the caller
 * that made this a library.
 */
"use strict";

let passed = 0;
const failures = [];

function check(name, cond, detail) {
    if (cond) passed++;
    else failures.push(detail ? `${name}: ${detail}` : name);
}

function eq(name, got, want) {
    check(name, got === want, `expected ${JSON.stringify(want)}, got ${JSON.stringify(got)}`);
}

function throws(name, fn, part) {
    try {
        fn();
        failures.push(`${name}: expected a throw, none happened`);
    } catch (e) {
        if (part && String(e.message).indexOf(part) < 0)
            failures.push(`${name}: threw ${e.message}, which does not name ${part}`);
        else passed++;
    }
}

/*
 * A zip, built by hand, for the workbook no writer here produces: shared strings,
 * a sheet whose file name is not its position, rows that are simply absent.
 *
 * **Nothing here is our own zip code** -- the CRC and the deflate stream are
 * `Gzip.Compress`'s, so the reader is not checked against a writer that shares its
 * mistakes -- and it is the same builder `tests/widgets` uses.
 */
function zipLe16(x) { return (x & 255).toString(16).padStart(2, "0") + ((x >> 8) & 255).toString(16).padStart(2, "0"); }
function zipLe32(x) { return zipLe16(x & 0xffff) + zipLe16((x >>> 16) & 0xffff); }

function zipBuild(entries) {
    let body = new Bytes(""), dir = new Bytes("");

    for (const e of entries) {
        const data   = typeof e.data === "string" ? new Bytes(e.data) : (e.data || new Bytes(""));
        const gz     = Gzip.Compress(data);
        const method = e.method === undefined ? 0 : e.method;
        const crc    = gz.Slice(gz.Length - 8, 4).ToHex();
        const payload = method === 8 ? gz.Slice(10, gz.Length - 18) : data;
        const offset = body.Length;

        body = body.Concat(
            Bytes.FromHex("504b0304" + zipLe16(20) + zipLe16(0) + zipLe16(method) + zipLe16(25541) +
                          zipLe16(22625) + crc + zipLe32(payload.Length) + zipLe32(data.Length) +
                          zipLe16(new Bytes(e.name).Length) + zipLe16(0)),
            new Bytes(e.name), payload);
        dir = dir.Concat(
            Bytes.FromHex("504b0102" + zipLe16(20) + zipLe16(20) + zipLe16(0) + zipLe16(method) + zipLe16(25541) +
                          zipLe16(22625) + crc + zipLe32(payload.Length) + zipLe32(data.Length) +
                          zipLe16(new Bytes(e.name).Length) + zipLe16(0) + zipLe16(0) + zipLe16(0) + zipLe16(0) +
                          zipLe32(0) + zipLe32(offset)),
            new Bytes(e.name));
    }
    const count = entries.length;

    return body.Concat(dir, Bytes.FromHex("504b0506" + zipLe16(0) + zipLe16(0) + zipLe16(count) + zipLe16(count) +
                                          zipLe32(dir.Length) + zipLe32(body.Length) + zipLe16(0)));
}

const SCRATCH = Path.Join(Environment.TempDirectory,
    `bta-test-xlsx${Application.Arguments[0] ? `-${Application.Arguments[0]}` : ""}`);

class XlsxTest extends Form {

    Form_Open() {
        Directory.Make(SCRATCH);
        try {
            this.run();
        } catch (e) {
            failures.push("threw: " + e.message + "\n" + e.stack);
        }
        /* Cleanup that fails must not sink the report. */
        try {
            if (File.IsDir(SCRATCH)) Directory.DeleteTree(SCRATCH);
        } catch (e) {
            Console.WriteLine(`  (the scratch directory could not be removed: ${e.message})`);
        }
        Console.WriteLine("");
        for (const f of failures) Console.WriteLine(`  FAIL  ${f}`);
        Console.WriteLine(`xlsx: ${passed} passed, ${failures.length} failed`);
        Application.Quit(failures.length ? 1 : 0);
    }

    run() {
        check("Xlsx.Available is a boolean", typeof Xlsx.Available === "boolean");

        /* libxml2 is optional at build time, so this is the fork every optional
         * dependency gets: the writer refuses by name without it, and the
         * round trip below is the build that has it. */
        if (!Xlsx.Available) {
            const said = (fn) => { try { fn(); return ""; } catch (e) { return e.message; } };
            const off = said(() => Xlsx.Write(Path.Join(SCRATCH, "off.xlsx"), [{ Name: "S", Columns: [{ Text: "T" }], Rows: [["x"]] }]));
            check("no libxml2: Write refuses naming the package", off.includes("libxml2"), off);
            check("...and writes nothing", !File.Exists(Path.Join(SCRATCH, "off.xlsx")));
            return;
        }

        const path = Path.Join(SCRATCH, "kinds.xlsx");

        /* One sheet of every kind, and a second sheet so the container is more
         * than one. The text column holds the two cases that make the point:
         * a postal code that must stay text, and a control character the writer
         * drops so `Xml` can write the part at all. */
        const sheets = [
            { Name: "Kinds",
              Columns: [{ Text: "Text" }, { Text: "Number", Kind: "number" }, { Text: "Money", Kind: "money" },
                        { Text: "Date", Kind: "date" }, { Text: "Bool", Kind: "bool" }, { Text: "Empty" }],
              Rows: [
                  ["01234", 1, new Decimal("1234.50"), "2024-03-01", true, ""],
                  ["  spaces  ", -2, new Decimal("-12.75"), "1999-12-31", false, null],
                  ["Álvarez & <Hijos>", 3.5, new Decimal("0.5"), "2000-02-29", true, undefined],
                  ["ctrl\u0001char\ttab", 4, 5, "2026-10-02", false, "x"],
              ] },
            { Name: "Second", Columns: [{ Text: "Only" }], Rows: [["one"]] },
        ];

        eq("Write answers the sheet count", Xlsx.Write(path, sheets), 2);
        check("the workbook is there", File.Exists(path), path);
        check("and leaves no temporary beside it",
              Directory.List(SCRATCH).filter((n) => new Regex(/\.xlsx\.[A-Za-z0-9]{6}$/).IsMatch(n)).length === 0,
              Directory.List(SCRATCH).join(" "));

        const wb = Zip.Open(path);
        for (const part of ["[Content_Types].xml", "_rels/.rels", "xl/workbook.xml",
                            "xl/_rels/workbook.xml.rels", "xl/styles.xml",
                            "xl/worksheets/sheet1.xml", "xl/worksheets/sheet2.xml"])
            check(`the container holds ${part}`, wb.Read(part) !== null);

        const workbook = Xml.ParseBytes(wb.Read("xl/workbook.xml")).Root;
        eq("the workbook lists its sheets in order",
           workbook.Find("sheets").FindAll("sheet").map((s) => s.Attr("name")).join(","), "Kinds,Second");
        check("each pointing at its part through r:id",
              workbook.Find("sheets").FindAll("sheet").every((s) => new Regex(/^rId\d+$/).IsMatch(s.AttrNS("http://schemas.openxmlformats.org/officeDocument/2006/relationships", "id") || "")),
              workbook.Find("sheets").FindAll("sheet").map((s) => s.Attr("r:id")).join(" "));

        const sheet = Xml.ParseBytes(wb.Read("xl/worksheets/sheet1.xml")).Root;
        const cells = {};
        for (const row of sheet.Find("sheetData").FindAll("row"))
            for (const c of row.FindAll("c"))
                cells[c.Attr("r")] = c;
        const value  = (ref) => cells[ref] && cells[ref].Find("v") ? cells[ref].Find("v").Text : null;
        const inline = (ref) => cells[ref] && cells[ref].Find("is") && cells[ref].Find("is").Find("t")
                                ? cells[ref].Find("is").Find("t").Text : null;

        /* text: inline, spaces kept, and `01234` stays text */
        eq("text is an inline string", cells.A2.Attr("t"), "inlineStr");
        eq("...and keeps its leading zero", inline("A2"), "01234");
        eq("...with its spaces kept", inline("A3"), "  spaces  ");
        eq("...its ampersand and angle brackets", inline("A4"), "Álvarez & <Hijos>");
        eq("...and a control character dropped with a tab kept", inline("A5"), "ctrlchar\ttab");
        eq("the text says the space is on purpose",
           cells.A2.Find("is").Find("t").AttrNS("http://www.w3.org/XML/1998/namespace", "space"), "preserve");

        /* number and money: a value, and money names the style */
        eq("a number is a number", value("B2"), "1");
        eq("...negative too", value("B3"), "-2");
        eq("...and a fraction", value("B4"), "3.5");
        eq("a number cell is not an inline string", cells.B2.Attr("t"), null);
        eq("money keeps the decimal's own digits", value("C2"), "1234.50");
        eq("...and the style that shows two", cells.C2.Attr("s"), "3");
        eq("...a negative one", value("C3"), "-12.75");
        eq("...and a plain number in a money column", value("C5"), "5");

        /* date: a serial with the date style, not text */
        eq("2024-03-01 is the number 45352", value("D2"), "45352");
        eq("31 December 1999 is 36525", value("D3"), "36525");
        eq("29 February 2000 is 36585", value("D4"), "36585");
        eq("2 October 2026 is 46297", value("D5"), "46297");
        eq("a date cell is not an inline string", cells.D2.Attr("t"), null);
        eq("...and names the date format", cells.D2.Attr("s"), "2");

        /* bool: the format's own boolean */
        eq("a boolean is a boolean", cells.E2.Attr("t"), "b");
        eq("...true is 1", value("E2"), "1");
        eq("...and false is 0", value("E3"), "0");

        /* empty: no cell at all, which is how an empty cell is written */
        check("an empty value is no cell", cells.F2 === undefined, JSON.stringify(cells.F2));
        check("...nor is null", cells.F3 === undefined);
        check("...nor undefined", cells.F4 === undefined);
        check("...while a value beside them is", cells.F5 !== undefined);

        /* the header row is bold, and a second sheet is a sheet of its own */
        eq("the header is a bold inline string", cells.A1.Attr("t") + ":" + cells.A1.Attr("s"), "inlineStr:1");
        eq("the second sheet has its own part",
           Xml.ParseBytes(wb.Read("xl/worksheets/sheet2.xml")).Root.Find("sheetData").FindAll("row").length, 2);

        /* the styles: the date format and the money format are the two named */
        const styles = Xml.ParseBytes(wb.Read("xl/styles.xml")).Root;
        eq("the date format is declared", styles.Find("numFmts").Find("numFmt").Attr("formatCode"), "yyyy\\-mm\\-dd");
        eq("and four cell formats", styles.Find("cellXfs").FindAll("xf").length, 4);
        wb.Close();

        /* --- reading: the same workbook, through the library ------------------ */
        const back = Xlsx.Read(path);

        eq("Read answers every sheet", back.length, 2);
        eq("in the workbook's order", back.map((s) => s.Name).join(","), "Kinds,Second");
        eq("a header row and four rows", back[0].Rows.length, 5);
        eq("the widest row has six columns", back[0].Width, 6);
        check("nothing was cut", back[0].Truncated === false);

        const at = (row, col) => back[0].Rows[row][col];

        eq("text is text, with its leading zero", at(1, 0), "01234");
        eq("...its spaces kept", at(2, 0), "  spaces  ");
        eq("...and its XML characters back", at(3, 0), "Álvarez & <Hijos>");
        eq("...and a control character gone with the tab kept", at(4, 0), "ctrlchar\ttab");
        eq("a number is a number", at(1, 1), 1);
        eq("...a fraction too", at(3, 1), 3.5);
        eq("money is a number, as the double a spreadsheet keeps", at(1, 2), 1234.5);
        eq("...a negative one", at(2, 2), -12.75);
        eq("a date is text again", at(1, 3), "2024-03-01");
        eq("...the leap day", at(3, 3), "2000-02-29");
        eq("a boolean is a boolean", at(1, 4), true);
        eq("...and false", at(2, 4), false);
        eq("the type is the file's and not the text's",
           typeof at(1, 1) + ":" + typeof at(1, 0) + ":" + typeof at(1, 4), "number:string:boolean");
        eq("a row ends at its last cell, and a hole in it is empty",
           back[0].Rows[1].join("|"), "01234|1|1234.5|2024-03-01|true");
        eq("the second sheet", back[1].Rows.map((r) => r.join("|")).join(";"), "Only;one");
        eq("a written workbook has no merges, hidden rows or formulas",
           back[0].Merges.length + back[0].HiddenRows.length + back[0].HiddenColumns.length +
           Dictionary.Count(back[0].Formulas), 0);

        eq("Sheets says the tab names", Xlsx.Sheets(path).join(","), "Kinds,Second");
        eq("ReadSheet by position answers that sheet", Xlsx.ReadSheet(path, 1).Name, "Second");
        eq("ReadSheet by name too", Xlsx.ReadSheet(path, "Second").Rows[1][0], "one");

        /* A ceiling is the caller's, and `Truncated` is the honest answer. */
        const short = Xlsx.ReadSheet(path, 0, { MaxRows: 2 });
        eq("MaxRows keeps that many rows", short.Rows.length, 2);
        check("...and says the rest is not here", short.Truncated === true);
        const thin = Xlsx.ReadSheet(path, 0, { MaxColumns: 2 });
        eq("MaxColumns keeps that wide", thin.Width, 2);
        check("...and says so", thin.Truncated === true);
        check("a ceiling the sheet never reaches is not truncation",
              Xlsx.ReadSheet(path, 0, { MaxRows: 100, MaxColumns: 100 }).Truncated === false);

        /* --- a workbook no writer here produces -------------------------------- */
        const ns  = 'xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main"';
        const rns = 'xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships"';
        const xml = (body) => '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>' + body;
        const hard = Path.Join(SCRATCH, "hard.xlsx");

        File.SaveBytes(hard, zipBuild([
            { name: "[Content_Types].xml", method: 8,
              data: xml('<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"/>') },
            { name: "xl/workbook.xml", method: 8,
              data: xml(`<workbook ${ns} ${rns}><workbookPr date1904="1"/><sheets>` +
                        '<sheet name="Second" sheetId="2" r:id="__proto__"/>' +
                        '<sheet name="First" sheetId="1" r:id="rId3"/></sheets></workbook>') },
            { name: "xl/_rels/workbook.xml.rels", method: 8,
              data: xml('<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">' +
                        '<Relationship Id="__proto__" Type="x" Target="worksheets/sheet7.xml"/>' +
                        '<Relationship Id="rId3" Type="x" Target="/xl/worksheets/sheet2.xml"/></Relationships>') },
            { name: "xl/styles.xml", method: 8,
              data: xml(`<styleSheet ${ns}><numFmts count="5">` +
                        '<numFmt numFmtId="164" formatCode="dd/mm/yyyy"/>' +
                        '<numFmt numFmtId="165" formatCode="0.00&quot; days&quot;"/>' +
                        '<numFmt numFmtId="166" formatCode="[Red]0"/>' +
                        '<numFmt numFmtId="167" formatCode="[h]:mm"/>' +
                        '<numFmt numFmtId="168" formatCode="[ss]"/>' +
                        '</numFmts><cellXfs count="9">' +
                        '<xf numFmtId="0"/><xf numFmtId="14"/><xf numFmtId="164"/>' +
                        '<xf numFmtId="165"/><xf numFmtId="20"/><xf numFmtId="166"/>' +
                        '<xf numFmtId="167"/><xf numFmtId="46"/><xf numFmtId="168"/>' +
                        '</cellXfs></styleSheet>') },
            { name: "xl/sharedStrings.xml", method: 8,
              data: xml(`<sst ${ns}>` +
                        '<si><t>plain</t></si>' +
                        '<si><r><t>ri</t></r><r><t>ch</t></r><rPh sb="0" eb="2"><t>IGNORED</t></rPh></si>' +
                        '</sst>') },
            { name: "xl/worksheets/sheet7.xml", method: 8,
              data: xml(`<worksheet ${ns}>` +
                        '<cols><col min="2" max="2" hidden="1"/></cols>' +
                        '<sheetData>' +
                        '<row r="1"><c r="A1" t="s"><v>0</v></c><c r="B1" t="s"><v>1</v></c></row>' +
                        /* rows 2 and 3 are absent; row 4 has no A cell and a hole at C */
                        '<row r="4"><c r="B4" t="inlineStr"><is><t>inline</t></is></c>' +
                        '<c r="D4" t="b"><v>1</v></c><c r="E4" t="e"><v>#DIV/0!</v></c></row>' +
                        /* no `r` on the cells: they are where they come, and A5 carries a formula */
                        '<row r="5"><c t="str"><f>CONCAT("for","mula")</f><v>formula</v></c><c><v>7</v></c></row>' +
                        '<row r="6"><c r="A6" s="1"><v>1</v></c><c r="B6" s="2"><v>1.5</v></c>' +
                        '<c r="C6" s="3"><v>1.5</v></c><c r="D6" s="4"><v>0.75</v></c>' +
                        '<c r="E6" s="5"><v>12</v></c><c r="F6" t="b"><v>true</v></c>' +
                        '<c r="G6" s="6"><v>1.5</v></c><c r="H6" s="7"><v>0.0000578703703703704</v></c>' +
                        '<c r="I6" s="8"><v>-0.0625</v></c></row>' +
                        '<row r="7" hidden="1"><c r="A7" t="inlineStr"><is><t>hidden row</t></is></c></row>' +
                        '</sheetData>' +
                        '<mergeCells count="1"><mergeCell ref="A1:B1"/></mergeCells></worksheet>') },
            { name: "xl/worksheets/sheet2.xml", method: 0,
              data: xml(`<worksheet ${ns}><sheetData><row r="1">` +
                        '<c r="A1" t="inlineStr"><is><t>the first sheet</t></is></c>' +
                        '</row></sheetData></worksheet>') },
        ]));

        const h = Xlsx.Read(hard);

        eq("sheets come in the workbook's order, not the file's numbering",
           h.map((s) => s.Name).join(","), "Second,First");
        eq("a shared string", h[0].Rows[0][0], "plain");
        eq("a shared string in runs, without its phonetic reading", h[0].Rows[0][1], "rich");
        eq("an omitted row is an empty one", h[0].Rows.length, 7);
        eq("a row with no A cell starts empty and a hole is empty",
           h[0].Rows[3].join("|"), "|inline||true|#DIV/0!");
        eq("cells with no `r` fall where they come, and a cached formula string shows",
           h[0].Rows[4].join("|"), "formula|7");
        eq("a built-in date style makes a number a date (1904: serial 1 is the 2nd)",
           h[0].Rows[5][0], "1904-01-02");
        eq("and a custom one, with its time", h[0].Rows[5][1], "1904-01-02 12:00");
        eq("a format with a `d` inside quotes is not a date", h[0].Rows[5][2], 1.5);
        eq("a time alone is a time", h[0].Rows[5][3], "18:00");
        eq("a format that is only a colour is not a date", h[0].Rows[5][4], 12);
        eq("a boolean spelled true is true", h[0].Rows[5][5], true);
        eq("a length of time is its hours, not a date", h[0].Rows[5][6], "36:00");
        eq("...with its seconds, the built-in one too", h[0].Rows[5][7], "00:00:05");
        eq("...whatever unit it is shown in, and below zero", h[0].Rows[5][8], "-01:30");
        eq("the second sheet is the file its absolute target names, not sheet2.xml",
           Xlsx.ReadSheet(hard, 1).Rows[0][0], "the first sheet");

        /* what the sheet says besides its cells */
        eq("a merge is reported with its corners",
           h[0].Merges.length === 1
               ? [h[0].Merges[0].Ref, h[0].Merges[0].Top, h[0].Merges[0].Left,
                  h[0].Merges[0].Bottom, h[0].Merges[0].Right].join(",")
               : "none", "A1:B1,0,0,0,1");
        eq("a hidden row is named by its place", h[0].HiddenRows.join(","), "6");
        eq("a hidden column too", h[0].HiddenColumns.join(","), "1");
        eq("a formula is reported beside the value it cached",
           h[0].Formulas.A5, 'CONCAT("for","mula")');
        eq("the merged range's own cells are what the file stores, until asked",
           h[0].Rows[0].join("|"), "plain|rich");
        eq("FillMerges copies the top-left across the range",
           Xlsx.ReadSheet(hard, 0, { FillMerges: true }).Rows[0].join("|"), "plain|plain");

        /* --- the refusals, and that a refusal writes nothing ------------------ */
        const nothing = Path.Join(SCRATCH, "nothing.xlsx");
        const base = { Name: "S", Columns: [{ Text: "T" }], Rows: [["x"]] };

        throws("nothing to write is refused", () => Xlsx.Write(nothing, []), "nothing to write");
        throws("a sheet with no columns is refused", () => Xlsx.Write(nothing, [{ Name: "S", Rows: [] }]), "no columns");
        throws("a name longer than 31 is refused",
               () => Xlsx.Write(nothing, [{ ...base, Name: "x".repeat(32) }]), "31");
        throws("a name with a bracket is refused",
               () => Xlsx.Write(nothing, [{ ...base, Name: "a[b" }]), "cannot have");
        throws("a name in apostrophes is refused",
               () => Xlsx.Write(nothing, [{ ...base, Name: "'S'" }]), "apostrophe");
        throws("two names equal without case are refused",
               () => Xlsx.Write(nothing, [{ ...base, Name: "One" }, { ...base, Name: "one" }]), "two sheets");
        /* A sheet may be called this, and a plain object would take it for its own. */
        throws("...and a name that is a prototype key too",
               () => Xlsx.Write(nothing, [{ ...base, Name: "__proto__" }, { ...base, Name: "__PROTO__" }]), "two sheets");
        throws("a value that is not a number is refused",
               () => Xlsx.Write(nothing, [{ Name: "S", Columns: [{ Text: "N", Kind: "number" }], Rows: [["12 euros"]] }]), "not a number");
        throws("a value that is not a date is refused",
               () => Xlsx.Write(nothing, [{ Name: "S", Columns: [{ Text: "D", Kind: "date" }], Rows: [["2024-3-1"]] }]), "YYYY-MM-DD");
        /* 2026-02-30 went out as the 2nd of March, and nobody was told. */
        for (const day of ["2026-02-30", "2025-02-29", "2026-13-45", "2026-00-10", "0000-01-01", "1850-02-30"])
            throws(`${day} is not a day, and is refused naming its cell`,
                   () => Xlsx.Write(nothing, [{ Name: "S", Columns: [{ Text: "D", Kind: "date" }], Rows: [[day]] }]), "'S' A2");

        /* Before March of 1900 the format has a wrong number or none: text, which
         * every program shows as it is. */
        const old  = ["1900-03-01", "1900-02-28", "1899-12-30", "1850-06-01", "0050-01-01"];
        const aged = Path.Join(SCRATCH, "old-dates.xlsx");
        Xlsx.Write(aged, [{ Name: "S", Columns: [{ Text: "D", Kind: "date" }], Rows: old.map((d) => [d]) }]);
        eq("dates from before 1900 come back as written", Xlsx.Read(aged)[0].Rows.slice(1).join(), old.join());
        const oldBook  = Zip.Open(aged);
        const oldCells = Xml.ParseBytes(oldBook.Read("xl/worksheets/sheet1.xml")).Root.Find("sheetData").FindAll("row").slice(1).map((r) => r.Find("c"));
        oldBook.Close();
        eq("...the first of March of 1900 as a number", oldCells[0].Find("v").Text, "61");
        eq("...and the ones before it as text", oldCells.slice(1).map((c) => c.Attr("t")).join(), "inlineStr,inlineStr,inlineStr,inlineStr");

        throws("a value that is not a boolean is refused",
               () => Xlsx.Write(nothing, [{ Name: "S", Columns: [{ Text: "B", Kind: "bool" }], Rows: [["yes"]] }]), "true or false");
        throws("a kind that is not one of the five is refused",
               () => Xlsx.Write(nothing, [{ Name: "S", Columns: [{ Text: "C", Kind: "color" }], Rows: [["red"]] }]), "not text, number, money, date or bool");
        throws("a row with more values than columns is refused",
               () => Xlsx.Write(nothing, [{ Name: "S", Columns: [{ Text: "T" }], Rows: [["a", "b"]] }]), "values for");
        check("and a refused write leaves no file", !File.Exists(nothing));

        /* --- what a read refuses, in words ------------------------------------ */
        throws("a sheet name the workbook does not have is refused",
               () => Xlsx.ReadSheet(path, "Nope"), "no sheet called");
        throws("a position past the last sheet is refused",
               () => Xlsx.ReadSheet(path, 2), "there is no sheet 2");
        throws("a sheet that is neither named nor numbered is refused",
               () => Xlsx.ReadSheet(path, {}), "named or numbered");
        throws("an option it does not know is refused",
               () => Xlsx.Read(path, { Sheet: 0 }), "not an option");
        throws("MaxRows of zero is refused", () => Xlsx.Read(path, { MaxRows: 0 }), "whole number");
        throws("...and one past the format's own grid",
               () => Xlsx.Read(path, { MaxRows: 1048577 }), "whole number");
        throws("options that are not an object are refused", () => Xlsx.Read(path, 5), "options are an object");
        throws("FillMerges that is not a boolean is refused",
               () => Xlsx.Read(path, { FillMerges: "yes" }), "true or false");

        /* A token stops the read it is handed to, and one nobody raised does not. */
        const raised = new Cancellable();

        raised.Cancel();
        throws("a cancelled Cancellable stops the read",
               () => Xlsx.ReadSheet(path, 0, {}, raised), "cancelled");
        throws("...as the second argument, with no options", () => Xlsx.Read(path, raised), "cancelled");
        throws("...and anything else last is refused",
               () => Xlsx.ReadSheet(path, 0, {}, 5), "Cancellable is the last argument");
        eq("a token nobody cancelled reads the sheet",
           Xlsx.ReadSheet(path, 0, {}, new Cancellable()).Rows.length, 5);

        const plain = Path.Join(SCRATCH, "plain.xlsx");
        const zip   = Zip.Create(plain);

        zip.Add("a.txt", "hi");
        zip.Finish();
        throws("a zip that is not a workbook is refused", () => Xlsx.Read(plain), "not a spreadsheet");
        throws("...and Sheets says the same", () => Xlsx.Sheets(plain), "not a spreadsheet");

        const text = Path.Join(SCRATCH, "text.xlsx");

        File.Save(text, "this is not a zip file at all, only text");
        throws("a file with an .xlsx name that is not a zip is refused as damaged or protected",
               () => Xlsx.Read(text), "not a readable zip");

        /* An OLE container -- an .xls, a protected workbook -- is a different
         * answer from a damaged zip, and the one a customer's file needs. */
        const ole = Path.Join(SCRATCH, "old.xls");

        File.SaveBytes(ole, Bytes.FromHex("d0cf11e0a1b11ae1"));
        throws("an OLE container is named as one, not as a broken zip",
               () => Xlsx.Read(ole), "OLE container");
        try {
            Xlsx.Read(ole);
        } catch (e) {
            check("...and the sentence says what reopens it",
                  e.message.includes(".xls") && e.message.includes(".xlsx"), e.message);
        }

        /* Where the platform sniffs content, a name that says nothing is still
         * named; where it does not, the refusal is Zip's own and not a lie. */
        const mystery = Path.Join(SCRATCH, "mystery");

        File.SaveBytes(mystery, Bytes.FromHex("d0cf11e0a1b11ae1"));

        const sniffed = File.Info(mystery).Type;

        throws("...and with no telling name, from its content or from Zip's own refusal",
               () => Xlsx.Read(mystery),
               new Regex(/x-ole-storage$/).IsMatch(sniffed) ? "OLE container" : "not a zip");

        if (Application.HasCommand("unzip")) {
            const t = Exec.Wait(["unzip", "-t", path], { Timeout: 30000 });
            check("`unzip -t` finds the container sound",
                  t.ExitCode === 0 && t.Output.includes("No errors detected"), t.Output);
        }

        /* --- a real producer's workbook --------------------------------------- *
         * `soffice` writes the other side: a workbook whose shared strings and
         * deflate stream are not this repository's, which is the only answer to
         * "is this an .xlsx" that is not our own code agreeing with itself. */
        if (Application.HasCommand("soffice")) {
            const dir  = Path.Join(SCRATCH, "producer");
            const home = Path.Join(dir, "home");
            const out  = Path.Join(dir, "out");
            const csv  = Path.Join(dir, "producer.csv");

            Directory.Make(out);
            Directory.Make(home);
            File.Save(csv, 'Name,Code,Amount\n"Álvarez & Hijos","B1000",1234.5\n"Ñandú","X2",-12.75\n');

            const conv = Exec.Wait(["soffice", `-env:UserInstallation=file://${Path.Join(home, "libreoffice")}`,
                                    "--headless", "--norestore", "--convert-to", "xlsx", "--outdir", out, csv],
                                   { Timeout: 120000, Environment: { HOME: home, LC_ALL: "C", LANG: "C" } });
            const made = Path.Join(out, "producer.xlsx");

            check("`soffice` converts a CSV to a workbook", conv.ExitCode === 0 && File.Exists(made), conv.Output);

            if (File.Exists(made)) {
                const z = Zip.Open(made);
                const entries = z.Entries.map((e) => e.Name);
                const real = Xlsx.ReadSheet(made, 0);

                z.Close();
                check("the producer uses shared strings, so the read exercises them",
                      entries.includes("xl/sharedStrings.xml"), entries.join(" "));
                eq("a real producer's header", real.Rows[0].join("|"), "Name|Code|Amount");
                eq("its text, with & and an accent", real.Rows[1][0], "Álvarez & Hijos");
                eq("a code that is text", real.Rows[1][1], "B1000");
                eq("a number as a number", real.Rows[1][2], 1234.5);
                eq("a negative number", real.Rows[2][2], -12.75);
            }
        }
    }
}
