/*
 * A PDF on a form: shown, read, searched, and protected.
 *
 * ## Two pieces, and which does what
 *
 *   PdfView      `lib/pdfview` (`"uses"` in `project.btp`): the pages on screen,
 *                one at a time, with its own buttons, zoom and printing. It is
 *                a component -- a `DrawingArea` and `PdfDocument.Draw` -- so in
 *                the `.form` it is a `"type": "PdfView"` like any control.
 *   PdfDocument  the file itself, `Viewer.Document`: its text page by page,
 *                what it says about itself (title, author, the program that
 *                made it, when), the size of each page, the signatures it
 *                carries, **verified** -- and `Encrypt`, which writes a copy.
 *
 * Reading is poppler and writing is PoDoFo, both optional at build time:
 * `PdfDocument.CanRead` and `CanWrite` say what this build has, and *Protect*
 * is offered only where the copy can be written.
 *
 * ## The search
 *
 * The text of every page is read once, when the file opens, and kept as
 * lines; a search is then `Locale.Contains` over them -- accents folded, so
 * `cafe` finds `café` -- and a hit is a row whose key is its page.
 * Selecting the row turns the viewer to it. What a line *means* is the
 * program's: `Text(page)` is the library's reading order, nothing more.
 *
 * ## The sample
 *
 * *A sample* writes a three-page PDF with `Drawing.SavePdf` -- a drawing with
 * no window, a page at a time, on the same `Painter` a `DrawingArea` draws
 * with -- so the example has something to open on a machine with no PDF at
 * hand. It is a mock agreement for using Bintana, **a joke and marked as one
 * on every page**, and it goes in `Application.CacheDirectory`: it can always
 * be made again.
 *
 * ## A protected copy
 *
 * `Encrypt(path, { Password, Permissions })` writes the document to another
 * file, AES-256, opened only with that password. The password is asked with
 * `AskText`'s `Password` option -- hidden while typed, and not trimmed, since
 * a space is part of a password -- and never kept: the copy is opened once
 * with it, through `Viewer.Open(path, password)`, to prove it works.
 *
 *   bintana examples/pdf [file.pdf]
 *   bintana examples/pdf --selftest
 */
"use strict";

const HITS_MAX = 200;

/* The sample's pages: a title on the first, then the clauses. It is a joke. */
const CONTRACT = [
    [
        ["title", "Bintana End-User Agreement of Absolutely No Consequence"],
        ["lead", "A joke. It binds nobody to anything. If you are a lawyer, please look away now."],
        ["text", "Between the Bintana runtime (\u201cthe Runtime\u201d) and you, a person who opened an example (\u201cthe Learner\u201d)."],
        ["clause", "1. Acceptance.", "By reading this sentence the Learner accepts nothing at all. By reading the next one, still nothing."],
        ["clause", "2. Grant of windows.", "The Runtime grants the Learner the right to open as many windows as GTK 4.10 or newer allows, and the solemn duty to close them."],
        ["clause", "3. Python.", "The Learner shall not bring Python into the repository. A desk tool is a Bintana console project with a short .sh in front of it. This is the most serious clause here, and it is still a joke."],
    ],
    [
        ["clause", "4. Regular expressions.", "RegExp has left the building; Regex remains. The Learner waives every claim to new RegExp(), now and forever."],
        ["clause", "5. Privileges.", "The IDE is written in Bintana and has no privileged API. Neither has the Learner. Equality is total."],
        ["clause", "6. Coffee.", "Any café con leche spilled on the keyboard during a build is the Learner's, and so is the keyboard. (Type cafe in Find: the accents fold.)"],
        ["clause", "7. Undo.", "Ctrl+Z takes back one step. It does not take back agreeing to this, which is fine, since nothing was agreed."],
    ],
    [
        ["clause", "8. Termination.", "This agreement ends when the window closes, or sooner, if anybody laughs."],
        ["clause", "9. Governing law.", "It is governed by the law of gravity and by AGENTS.md, in that order."],
        ["clause", "10. Entire agreement.", "These three pages and a sense of humour are the entire agreement."],
        ["sign", "The Learner", "The Runtime (which cannot hold a pen)"],
    ],
];

/* One page of the joke: band, watermark, the page's blocks, the footer. */
function drawContractPage(p, page, pages) {
    const left = 56, width = 483;

    /* JOKE across the sheet, pale, under everything else. There is no
     * save/restore of the transform, so it is undone by hand. */
    p.Translate(297, 470);
    p.Rotate(-35);
    p.Color = "rgba(200,30,30,0.10)";
    p.Font = "Sans Bold 120";
    p.Text("JOKE", -190, -80);
    p.Rotate(35);
    p.Translate(-297, -470);

    p.Color = "#c01c28";
    p.Rectangle(0, 0, 595, 34);
    p.Fill();
    p.Color = "white";
    p.Font = "Sans Bold 11";
    p.Text("JOKE  ·  NOT A REAL CONTRACT  ·  NO LEGAL VALUE", 0, 10, { Width: 595, Align: "Center" });

    let y = 70;
    const block = (text, font, after) => {
        p.Font = font;
        p.Text(text, left, y, { Width: width });
        y += p.TextHeight(text, { Width: width }) + after;
    };
    p.Color = "black";
    for (const item of CONTRACT[page - 1]) {
        if (item[0] === "title") block(item[1], "Serif Bold 22", 10);
        else if (item[0] === "lead") { p.Color = "#c01c28"; block(item[1], "Sans Italic 12", 18); p.Color = "black"; }
        else if (item[0] === "text") block(item[1], "Serif 12", 16);
        else if (item[0] === "clause") { block(item[1], "Serif Bold 13", 4); block(item[2], "Serif 12", 16); }
        else if (item[0] === "sign") {
            y += 30;
            p.Font = "Serif 12";
            p.LineWidth = 0.8;
            for (const [i, who] of [item[1], item[2]].entries()) {
                const x = left + i * 260;
                p.MoveTo(x, y);
                p.LineTo(x + 200, y);
                p.Stroke();
                p.Text(who, x, y + 6, { Width: 220 });
            }
            y += 60;
            block("Nobody is expected to sign this. Please do not.", "Sans Italic 11", 0);
        }
    }

    p.Color = "#77767b";
    p.Font = "Sans 9";
    p.Text(`Page ${page} of ${pages}  ·  A joke, not a contract: no rights or duties arise from it.`,
           left, 806, { Width: width, Align: "Center" });
}

class PdfForm extends Form {

    Form_Open() {
        this.lines = [];             /* per page, from 1: its lines of text */
        this.test  = Application.Arguments.includes("--selftest");
        if (this.test) this.Remember = false;

        if (!PdfDocument.CanRead) {
            LblFile.Text = Locale.Text("This build reads no PDF: it was made without poppler.");
            BtnOpen.Enabled = BtnSample.Enabled = false;
            return;
        }
        const given = Application.Arguments.find((a) => !a.startsWith("--"));
        this.show(given || this.sample());

        if (this.test) Timer.After(0, () => this.selfTest());
    }

    /* --- opening ----------------------------------------------------------- */

    BtnOpen_Click() {
        Dialog.OpenFile(Locale.Text("Open a PDF"),
                        { Filters: [[Locale.Text("PDF documents"), "*.pdf"]] },
                        (path) => this.show(path));
    }

    BtnSample_Click() { this.show(this.sample()); }

    Form_FileDrop(paths) { this.show(paths[0]); }

    /* Opens `path` in the viewer -- with `password` when there is one -- and
     * reads what the side panel shows. A file that wants a password and was
     * not given one asks for it, and is opened again with the answer. */
    show(path, password) {
        try {
            if (password === undefined) Viewer.File = path;
            else Viewer.Open(path, password);
        } catch (e) {
            if (password === undefined && new Regex(/password/i).IsMatch(e.message)) {
                AskText.Prompt(Locale.Text("{0} is protected. Its password:", Path.Name(path)),
                               (pw) => this.show(path, pw),
                               { Title: Locale.Text("Open a PDF"), Password: true });
                return false;
            }
            Message.Error("Could not open {0}:\n{1}", path, e.message);
            return false;
        }
        const doc = Viewer.Document;

        this.Text = `${doc.Title || Path.Name(path)} — PDF`;
        LblFile.Text = path;
        LblFile.Tooltip = path;
        this.about(doc);
        this.readText(doc);
        this.signatures(doc);
        BtnProtect.Enabled = PdfDocument.CanWrite;
        return true;
    }

    /* --- what the document says about itself ------------------------------- */

    about(doc) {
        const none = Locale.Text("(not said)");
        LblTitle.Text    = doc.Title || none;
        LblAuthor.Text   = doc.Author || none;
        LblProducer.Text = [doc.Creator, doc.Producer].filter((s) => s).join(" · ") || none;
        LblCreated.Text  = doc.Created ? Locale.Date(doc.Created) : none;
        LblPages.Text    = String(doc.Pages);
        this.pageSize();
    }

    /* The page's size in millimetres -- `PageSize` answers points, 72 to the
     * inch -- since pages need not all be one size. */
    pageSize() {
        const doc = Viewer.Document;
        if (!doc) return;
        const size = doc.PageSize(Viewer.Page);
        const mm = (pt) => Locale.Number(pt * 25.4 / 72, 0);
        LblSize.Text = Locale.Text("{0} of {1}: {2} × {3} mm", Viewer.Page, doc.Pages,
                                   mm(size.Width), mm(size.Height));
    }

    Viewer_PageChange() { this.pageSize(); }

    /* --- the search -------------------------------------------------------- */

    readText(doc) {
        this.lines = [[]];
        for (let page = 1; page <= doc.Pages; page++)
            this.lines.push(doc.Text(page).split("\n"));
        this.search();
    }

    TxtSearch_Change() { this.search(); }

    search() {
        const needle = TxtSearch.Text.trim();
        let found = 0;

        LstHits.Clear();
        if (needle) {
            for (let page = 1; page < this.lines.length; page++) {
                for (const line of this.lines[page]) {
                    if (!Locale.Contains(line, needle)) continue;
                    if (++found <= HITS_MAX)
                        LstHits.Add(Locale.Text("p. {0}: {1}", page, line.trim()), String(page));
                }
            }
        }
        LblHits.Text = !needle ? ""
            : found > HITS_MAX ? Locale.Text("{0} matches; the first {1} shown", found, HITS_MAX)
            : Locale.Plural("{0} match", "{0} matches", found);
    }

    LstHits_Select() {
        if (LstHits.Key) Viewer.Page = Number(LstHits.Key);
        this.pageSize();
    }

    /* --- signatures -------------------------------------------------------- */

    /* Each one already verified by the reader: whether the bytes it covers
     * are the bytes signed, and who signed them, according to the
     * certificate it carries. Whether that certificate is one to trust is
     * another question, and not one a file can answer about itself. */
    signatures(doc) {
        const list = doc.Signatures();
        LstSigns.Clear();
        for (const s of list) {
            const state = s.Signature === "Valid" ? Locale.Text("intact") : String(s.Signature);
            const when  = s.Time ? Locale.Date(s.Time) : "";
            LstSigns.Add(`${s.Signer || s.Field} · ${state}${when ? ` · ${when}` : ""}`, s.Field);
        }
        LblSigns.Text = list.length
            ? Locale.Text("Whether the signer is one to trust is not something the file can say.")
            : Locale.Text("This document carries no signature.");
    }

    /* --- a protected copy -------------------------------------------------- */

    BtnProtect_Click() {
        AskText.Prompt(Locale.Text("A password for the copy:"),
                       (pw) => this.protect(pw),
                       { Title: Locale.Text("Protect a copy"), Password: true });
    }

    /* `<name>-protected.pdf` beside the original, printing allowed and
     * nothing else; then the copy is opened with the password, which is the
     * proof that it is the password that opens it. */
    protect(password) {
        const doc  = Viewer.Document;
        const from = doc.Path;
        const out  = Path.Join(Path.Parent(from),
                               `${Path.Stem(from)}-protected.pdf`);
        try {
            doc.Encrypt(out, { Password: password, Permissions: ["Print"] });
        } catch (e) {
            Message.Error("The copy was not written:\n{0}", e.message);
            return "";
        }
        this.show(out, password);
        Toast.New(Locale.Text("Written, and opened with its password: {0}", Path.Name(out))).Show();
        return out;
    }

    /* --- the sample -------------------------------------------------------- */

    /*
     * A three-page "contract" for using Bintana -- **a joke, and it says so on
     * every page**: a red band across the top, JOKE across the sheet, and a
     * footer that no rights or duties arise from it. A sample nobody could
     * mistake for a real agreement is the only kind worth shipping.
     *
     * A4 in points (595 × 842), drawn with no window: `Drawing.SavePdf` calls
     * the function once per page with a `Painter`. Text wraps at `Width`, and
     * `TextHeight` with the same options says how far down the next paragraph
     * starts.
     */
    sample() {
        const path = Path.Join(Application.CacheDirectory, "sample.pdf");
        Drawing.SavePdf(path, 595, 842, CONTRACT.length,
                        (p, page) => drawContractPage(p, page, CONTRACT.length));
        return path;
    }

    /* --- --selftest -------------------------------------------------------- */

    selfTest() {
        Application.OnError = (message) => {
            Logger.Error(`pdf: ${message}`);
            Application.Quit(1);
        };
        const wrong = [];
        const check = (what, ok) => { if (!ok) wrong.push(what); };
        const doc = Viewer.Document;

        check("the sample opens", !!doc && doc.Pages === 3);
        check("its pages are A4", LblSize.Text.includes("210") && LblSize.Text.includes("297"));
        check("and its producer is said", LblProducer.Text.includes("cairo"));
        check("it carries no signature", LstSigns.Count === 0);

        check("and says it is a joke on every page",
              [1, 2, 3].every((n) => doc.Text(n).includes("NOT A REAL CONTRACT")));

        TxtSearch.Text = "cafe";
        check(`the search folds accents (${LstHits.Count})`, LstHits.Count >= 1 &&
              this.lines[2].some((l) => l.includes("café")));
        LstHits.Index = 0;
        check("a match turns to its page", Viewer.Page === 2);

        const copy = PdfDocument.CanWrite ? this.protect("a pass word") : "";
        if (copy) {
            check("the copy is open, with its password", Viewer.Document.Path === copy &&
                                                         Viewer.Document.Pages === 3);
            let refused = false;
            try { PdfDocument.Load(copy).Close(); } catch (e) { refused = new Regex(/password/i).IsMatch(e.message); }
            check("and does not open without it", refused);
            File.Delete(copy);
        }
        Console.WriteLine(wrong.length ? `pdf: wrong: ${wrong.join("; ")}` : "pdf: ok");
        Application.Quit(wrong.length ? 1 : 0);
    }
}
