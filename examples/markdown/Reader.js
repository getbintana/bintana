/*
 * A Markdown reader: the document on the right, its headings on the left.
 *
 * The `Markdown` in `lib/markdown` is the whole of the parsing, the layout and
 * the drawing; this form is what using it looks like, and it is forty lines
 * because everything a reader needs is already a property:
 *
 *   Load(path)       the file, and where it came from, so its pictures resolve
 *   Headings         what a table of contents is built from
 *   ScrollTo(id)     what clicking one does
 *   Selection/Copy() what the reader dragged over, and onto the clipboard
 *   Link(href, text) a click on a link, for this form to decide about
 *   SavePdf(path)    the document as a document, not as a screenshot
 *
 * **`MaxWidth` is the one property worth arguing about.** A document that fills
 * a maximised window is a line of ninety words, which nobody reads; the column
 * is capped at 720 pixels in the `.form` and centred in whatever room there is.
 * That is a decision about *reading*, and it belongs in the form the same way a
 * font does.
 *
 * Run it with no arguments and it shows the guide it ships with; pass a `.md` on
 * the command line, press the button, or **drop a file on the window**
 * (`AcceptFiles` in the `.form`, `Form_FileDrop` below), and it shows that one.
 *
 * **Links browse.** A `.md` beside the one that is open replaces it, anything
 * else that is a real file goes to the desktop with `Desktop.OpenFile`, a web address
 * goes to it with `Desktop.OpenUri` -- the browser, or the mail program for a
 * `mailto:` -- and a `#anchor` needs no handler at all: the component scrolls
 * to it when nobody claims it.
 */
"use strict";

class Reader extends Form {

    Form_Open() {
        const given = Application.Arguments[0];
        this.show(given && File.Exists(given)
                    ? given : Path.Join(Application.Directory, "Guide.md"));
    }

    /* One document, and the contents beside it. Everything else on this form is
     * a consequence of these four lines. */
    show(path) {
        Doc.Load(path);
        LblWhere.Text = path;
        this.Text          = Path.Name(path);

        Contents.Clear();
        /* Indented by level, which is the whole of the hierarchy a contents list
         * needs -- a `TreeView` here would be a tree nobody collapses. */
        for (const h of Doc.Headings)
            Contents.Add(`${"    ".repeat(Math.max(0, h.Level - 1))}${h.Text}`);
    }

    /*
     * A link was clicked, and what to do about it is **this form's** decision.
     *
     * The component reports and does not act: it has no idea whether this
     * application browses documents, opens them in an editor or refuses to
     * leave the page. Answering `true` says it has been dealt with; answering
     * nothing leaves it, and a `#anchor` that nobody claims scrolls the
     * document on its own -- which is why there is no case for one here.
     */
    Doc_Link(href, text) {
        const beside = Path.Join(Path.Parent(Doc.Path), href);

        if (Path.IsExtension(href, "md") && File.Exists(beside)) {
            this.show(beside);                 /* the next document, in place */
            return true;
        }
        if (!href.includes("://") && File.Exists(beside)) {
            Desktop.OpenFile(beside);                 /* whatever the desktop opens it with */
            return true;
        }

        /* An address with a scheme -- `https:`, `mailto:` -- is the desktop's:
         * `Desktop.OpenUri` hands it over and answers before the browser is up.
         * Two letters at least, so a Windows drive (`C:`) is not one. */
        if (new Regex(/^[a-z][a-z0-9+.-]+:/i).IsMatch(href)) {
            Desktop.OpenUri(href);
            return true;
        }

        LblWhere.Text = Locale.Text("{0} is not a file beside this one", href);
        return true;
    }

    /* The selection, as a button.
     *
     * `Select` arrives when a drag ends and not while it is moving, which is
     * what makes this an ordinary handler and not a throttle: the button is
     * enabled once per selection, and `Copy()` is the same verb Ctrl+C runs. */
    Doc_Select(text) {
        BtnCopy.Enabled = !!text;
        LblWhere.Text   = text ? Locale.Plural("{0} character selected",
                                               "{0} characters selected", text.length)
                               : Doc.Path;
    }

    BtnCopy_Click() { Doc.Copy(); }

    Contents_Select() {
        const at = Doc.Headings[Contents.Index];
        if (at) Doc.ScrollTo(at.Id);
    }

    BtnOpen_Click() {
        Dialog.OpenFile(Locale.Text("Open a document"),
                        { Filters: [["Markdown", "*.md"], [Locale.Text("Every file"), "*"]] },
                        /* Not called when the user cancels, which is why there
                         * is nothing to test for here. */
                        (path) => this.show(path));
    }

    /* The document as a document. `SavePdf` answers how many pages it wrote,
     * which is the only interesting thing to say about it afterwards. */
    BtnPdf_Click() {
        Dialog.SaveFile(Locale.Text("Export as PDF"), { Name: `${Path.Stem(Doc.Path)}.pdf` },
            (path) => {
                const pages = Doc.SavePdf(path);
                LblWhere.Text = Locale.Plural("{0} page to {1}", "{0} pages to {1}",
                                              pages, path);
            });
    }

    Form_FileDrop(paths) {
        const md = paths.find((p) => Path.IsExtension(p, "md"));
        if (md) this.show(md);
    }
}
