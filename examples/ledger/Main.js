"use strict";

/*
 * A console report: a CSV in, a PDF out, no display.
 *
 *     bintana examples/ledger [data/expenses.csv] [expenses.pdf]
 *     cat expenses.csv | bintana examples/ledger - expenses.pdf
 *
 * It is the smallest application that needs the whole headless path: the core
 * reads and validates the data, `ChartDocument` draws a bar chart into bytes,
 * and `ReportDocument` lays the chart and the detail rows out as a PDF. None of
 * it touches a widget, so the same command works from cron or CI.
 *
 * The numbers are `Decimal`, not floats: an expense report that rounds a cent
 * is a report somebody has to correct by hand. `Csv.Parse` keeps every value as
 * text on purpose, so a postal code or an amount with two decimals stays what
 * the file said; this file decides what each column means.
 *
 * **`-` is stdin**, the Unix convention: `Console.ReadAll()` is the whole of
 * what was piped in, and `Csv.Parse` reads it as `File.LoadCsv` reads a file. It
 * is asked for by name rather than guessed from stdin not being a terminal --
 * under cron or CI stdin is often an empty pipe, and a report that read
 * nothing from it would be no report. What the program says goes to the right
 * place: the line that says what was written is its output (`Console.WriteLine`), and a
 * refusal is a line for the person at the terminal (`Console.Error`), with the
 * program's name in front and no log level.
 */
function Main() {
    const args  = Application.Arguments;
    let input = Path.Join(Application.Directory, "data", "expenses.csv");
    let out   = "expenses.pdf";
    let title = "Expenses";
    let haveIn = false, haveOut = false;

    for (let i = 0; i < args.length; i++) {
        if (args[i] === "--title") {
            title = args[++i] || title;
        } else if (!haveIn && (args[i] === "-" || new Regex(/\.csv$/i).IsMatch(args[i]))) {
            input = args[i];
            haveIn = true;
        } else if (!haveOut) {
            out = args[i];
            haveOut = true;
        } else {
            Console.Error(`ledger: unexpected argument "${args[i]}"`);
            Console.Error("usage: bintana examples/ledger [file.csv | -] [out.pdf] [--title text]");
            Application.Quit(2);
            return;
        }
    }

    let rows;
    try {
        rows = read(input);
    } catch (e) {
        Console.Error(`ledger: ${e.message}`);
        Application.Quit(1);
        return;
    }
    if (!rows.length) {
        Console.Error(`ledger: ${input === "-" ? "stdin" : input}: no expense rows`);
        Application.Quit(1);
        return;
    }

    const totals = new Map();
    for (const row of rows)
        totals.set(row.Category, (totals.get(row.Category) || new Decimal("0")) + row.Amount);

    const categories = [...totals.keys()].sort((a, b) => Locale.Compare(a, b));
    const chart = new ChartDocument();
    chart.Type   = "Bar";
    chart.Title  = `${title} by category`;
    chart.Labels = categories;
    chart.Series = [{ Name: "Amount", Values: categories.map((c) => totals.get(c).ToNumber()) }];

    const image = chart.ToPng(560, 220);
    const report = new ReportDocument();
    report.Paper    = "A4";
    report.Margins  = 40;
    report.Sections = {
        ReportHeader: { Height: 270, Elements: [
            { Kind: "Text", Text: title, X: 0, Y: 0, Font: "Sans Bold 18" },
            { Kind: "Image", Bytes: image, X: 0, Y: 30, Width: 520, Height: 204 },
        ] },
        Detail: { Height: 22, Elements: [
            { Kind: "Field", Field: "Date",     X: 0,   Y: 2, Width: 80 },
            { Kind: "Field", Field: "Category", X: 86,  Y: 2, Width: 100 },
            { Kind: "Field", Field: "Detail",   X: 192, Y: 2, Width: 240 },
            { Kind: "Field", Field: "Amount",   X: 440, Y: 2, Width: 75, Alignment: "Right" },
        ] },
        PageFooter: { Height: 16, Elements: [
            { Kind: "Text", Text: "@Page / @Pages", X: 0, Y: 0, Font: "Sans 8" },
        ] },
    };
    report.Data = rows;
    Directory.Make(Path.Parent(Path.Absolute(out)));
    report.SavePdf(out);

    Console.WriteLine(`wrote ${out}: ${report.PageCount} page(s), ${rows.length} rows`);
}

/* The CSV is the boundary: every failure names the file (or `stdin`) and the
 * 1-based row that could not be read, before anything is drawn. */
function read(input) {
    const path = input === "-" ? "stdin" : input;
    const rows = input === "-" ? Csv.Parse(Console.ReadAll()) : File.LoadCsv(input);
    if (!rows.length)
        throw new Error(`${path}: the file is empty`);

    const head = rows[0].map((s) => s.trim());
    const at   = (name) => head.indexOf(name);
    for (const name of ["Date", "Category", "Detail", "Amount"])
        if (at(name) < 0)
            throw new Error(`${path}: the header has no "${name}" column`);

    const out = [];
    for (let i = 1; i < rows.length; i++) {
        const r = rows[i];
        if (!r.length || r.every((v) => v === ""))
            continue;
        const amount = String(r[at("Amount")] || "").trim();
        let value;
        try {
            value = new Decimal(amount);
        } catch (e) {
            throw new Error(`${path}:${i + 1}: "${amount}" is not an amount`);
        }
        out.push({
            Date:     String(r[at("Date")] || "").trim(),
            Category: String(r[at("Category")] || "").trim() || "Other",
            Detail:   String(r[at("Detail")] || "").trim(),
            Amount:   value,
        });
    }
    return out;
}
