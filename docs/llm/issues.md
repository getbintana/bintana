# When the runtime is missing something

You were asked for an application. If the runtime cannot express part of it, the
useful thing you can do is say so precisely. The useless things are inventing an
API that does not exist, and building a large workaround around a small gap
without mentioning it.

## The rule

**Describe what is missing. Never how to add it.**

You do not have the technical documentation, you have not read the C, and you do
not know what the gap costs to fill or what else it touches. A guess at the
implementation makes the issue harder to answer, not easier: whoever reads it now
has to work out what is a requirement and what is your speculation, and the two
look the same on the page.

What you *do* know, and nobody else does, is what the application needed. That is
the whole value of the report.

## Before writing one

Three checks, in this order. Most candidate issues die here.

**1. Is it already there under another name?** The vocabulary is deliberately
small and words are reused. A row is a `Panel` with `Arrangement: "Horizontal"`.
A radio is a `CheckButton` with a `Group`. A toolbar is a `Style`. A menu button
is `PopupMenu`. A modal question is a form. Check
[controls.md](https://github.com/getbintana/bintana-docs/blob/main/docs/llm/controls.md#what-is-deliberately-not-here) and
[language.md](https://github.com/getbintana/bintana-llm/blob/main/docs/llm/language.md#instead-of-write).

**2. Is it already decided?** See [below](#already-decided). Those arguments are
written down so they are not had twice.

**3. Can the application be written without it?** If the answer is *yes, less
well*, that is still an issue worth filing — but say so, and **deliver the
working version anyway**. An issue is not a reason to hand back nothing.

## The form

Write it as `ISSUE.md` beside the project, or in your reply — whichever the
person asked for. Keep it to one page.

```markdown
# ISSUE: <one line, naming the missing capability>

## What the application needed
The concrete thing, in the application's own terms. Not "a way to do X in
general" — the screen, the field, the interaction that could not be built.

## What I wrote instead
The workaround, if there is one, and what it costs: the lines it took, what it
gets wrong, what the user sees that they should not. "Nothing — this part is not
implemented" is an answer.

## The code I wish I could have written
A `.form` fragment or a handler, in the vocabulary of this runtime, that would
have expressed it. This is a specification, not a proposal: it says what the
declaration should look like from the outside and nothing about what happens
underneath.

## Why the existing words do not cover it
Name the ones you tried and say what each one could not do. This is the part
that gets an issue taken seriously, and the part that most often ends with the
issue being withdrawn.

## Prior art
What VB, Delphi, Gambas, .NET, Qt or GTK4 itself call this, if they do. One line
each. If GTK4 removed it, say so — that is usually the answer.

## How much it mattered
One of: the application cannot be written; it works but a part of it is
noticeably worse; it works and this would only have been tidier.
```

## An example, filled in

**This one was written, filed, and granted** — a record holds a list of records
now, and the declaration under *the code I wish I could have written* is the API
that exists ([`Field.List(Line)`](https://github.com/getbintana/bintana-docs/blob/main/docs/llm/library.md#a-record-inside-a-record)). It is
quoted here because it is what a good issue looks like, and because what it asked
for is what arrived: **do not file this one again.**

**A granted issue is deleted, not archived.** Its file goes; what the runtime can
do is documented where every other capability is, and a gap kept past its answer
is a second description of the same feature written by somebody who did not have
it yet. This one survives as an example inside this page and not as an issue.
Before filing anything, check [controls.md](https://github.com/getbintana/bintana-docs/blob/main/docs/llm/controls.md),
[library.md](https://github.com/getbintana/bintana-docs/blob/main/docs/llm/library.md) and [report.md](https://github.com/getbintana/bintana-docs/blob/main/docs/llm/report.md) for what is *there*: several
of the gaps this page used to list are ordinary API now, and an issue against one
of them is an afternoon of somebody's time answering a question that has an
answer.

```markdown
# ISSUE: a Record cannot hold a list of Records

## What the application needed
An invoice with its lines. One header — customer, date, total — and N lines,
each a description, a quantity and a price. The header is a `Record`; the lines
have exactly the shape a `Record` is for.

## What I wrote instead
Two records and a parallel array: `Invoice` holds `LineIds:
Field.List(Field.Text())`, and the lines live in a second file keyed by id.
Saving is two writes that must both succeed, and nothing enforces that they do.
`Problems` on the header says nothing about a bad line.

## The code I wish I could have written
    class Line extends Record {
        static Fields = { Description: Field.Text(), Qty: Field.Int(),
                          Price: Field.Decimal({ decimals: 2 }) };
    }
    class Invoice extends Record {
        static Fields = { Customer: Field.Text({ required: true }),
                          Lines:    Field.List(Line) };
    }
Then `File.SaveJson(path, invoice)` is one write and `Invoice.Load(json)`
reports a bad line the way it reports a bad field.

## Why the existing words do not cover it
`Field.List(item)` takes a field, not a record: `Field.List(Line)` throws
`Field.List: expected a Field for its entries` while the class is being
declared. `Field.Text()` holding stringified JSON gives up
every check a `Record` exists for. A hand-written accessor can hold the array,
but then `Serialize`, `Load` and `Problems` do not know about it, which is the
whole of what `Record` was for.

## Prior art
Gambas has no equivalent. .NET's `System.ComponentModel.DataAnnotations`
validates nested objects with `[ValidateComplexType]`. JSON Schema nests by
construction.

## How much it mattered
It works, and one part of it is noticeably worse: master-detail is the shape most
business forms have, and this is the one place the application keeps two files
in step by hand.
```

Notice what that example does not say: which C file to change, what the property
should be called internally, how validation should recurse, or whether it is
easy. It says what could not be written and what the declaration should look
like. That is enough to decide, and deciding is somebody else's job.

And notice which part of it did the work. The *shape of the declaration* is what
was granted verbatim; the workaround, the prior art and the one-line measure of
how much it mattered are what made it worth granting. None of it guessed at an
implementation, and the implementation is not what it got right.

## Already decided

These have been argued and answered. Do not file them again; the reasoning is in
[widgets.md](https://github.com/getbintana/bintana-docs/blob/main/docs/widgets.md#three-things-that-were-considered-and-are-not-coming)
and in [controls.md](https://github.com/getbintana/bintana-docs/blob/main/docs/llm/controls.md#what-is-deliberately-not-here).

| Not coming | Because |
|---|---|
| `RadioButton` | GTK4 removed it. A radio is a `CheckButton` with a `Group` |
| `ToolBar` | GTK4 removed `GtkToolbar`. A toolbar is a `Panel` with `Style: "toolbar"` |
| `ToolButton` | A `Button` with `Icon` and `Style: "flat"` |
| `MenuButton` | A `Button` with a `Menu` and one `PopupMenu` call |
| a mnemonic on a control | The marker lives inside translated prose and collisions are silent. Controls have `Shortcut`; menus have mnemonics |
| reading a supplier's invoice out of its PDF (the number, the date, the lines) | Its layout is the supplier's, not PDF's: every supplier is a parser. `PdfDocument.Text(page)` is the text in reading order, which is what a search, an index or a program's own parser starts from |
| a blocking `MsgBox` | GTK4's dialogs are asynchronous. A question is a form |
| `setTimeout` | `Timer.After` |
| `Object.keys` and the rest of `Object` | `Dictionary`, and `get`/`set` in a class |
| a box container class | A container with `Arrangement: "Horizontal"` *is* one |
| `TabStop` | `Focusable: false` is the same sentence said once |

## What is known to be missing

Written down already, with the design where there is one. Referring to one of
these is more useful than re-reporting it — say which part your application
needed and what it did instead.

| Gap | Where it is written down |
|---|---|
| Git in the IDE stops at a fast-forward — a pull that cannot merge, a rebase and a conflict are the `Terminal` tab, and staging is per file rather than per hunk | [`docs/plans/git-plan.md`](../plans/git-plan.md) (all seven stages built, this is what is not in it), [git-collaboration-plan.md](../plans/git-collaboration-plan.md) (deferred while one person works alone, with the triggers) and [ide.md](https://github.com/getbintana/bintana-docs/blob/main/docs/ide.md#what-git-does-not-do) |
| A word for *do this, then that* | [`docs/plans/async-plan.md`](../plans/async-plan.md) |
| A **native PostgreSQL driver** — `Database.Odbc` reaches PostgreSQL, SQL Server, MySQL and Firebird through the machine's driver, but a program that cannot ask for one (a Flatpak, an installation that ships its own runtime) has no libpq driver | [`docs/plans/postgres-plan.md`](../plans/postgres-plan.md) |
| A released application cannot change its schema — `Model.Ensure` creates a table and never alters one | [`docs/plans/migrations-plan.md`](../plans/migrations-plan.md) |
| A library cannot be published, versioned or installed — `uses` resolves a directory, and there is no registry, lock or `bintana add`; a project also starts from an empty form rather than a template | [`docs/plans/ecosystem-plan.md`](../plans/ecosystem-plan.md) |
| No AppImage, no deb or rpm, no signing, no updates | [ISSUE-appimage-packaging](../issues/ISSUE-appimage-packaging.md), with the design in [distribution-plan.md](../plans/distribution-plan.md) |
| A control laid onto a page — `Print` sends what a `Draw` paints, so a form with real widgets on it still has no path to paper except drawing it by hand | [controls.md](https://github.com/getbintana/bintana-docs/blob/main/docs/llm/controls.md#drawingarea) |

## Upstream

These are defects in something the runtime sits on, not words it is missing.
The runtime carries a workaround where it can; the issue stays until the
dependency is fixed, and a workaround is not an answer. Their files are named
`UPSTREAM-`, apart from the runtime's own `ISSUE-`. Before reporting one as
a runtime gap, check here and name the project and version.

| Upstream defect | Where it is written down |
|---|---|
| A `WebSocket` on a server takes 128 KiB from a client and cannot be told to take more -- libsoup 3.6.6 with a distribution's security fix (Fedora 44); its `MaxSize` says `131072` there | [UPSTREAM-libsoup-websocket-128k](../issues/UPSTREAM-libsoup-websocket-128k.md) |
| On Windows, replacing clipboard text with an image can crash the program when another program reads the clipboard -- GTK 4.24.1's Win32 clipboard render | [UPSTREAM-windows-clipboard-crash](../issues/UPSTREAM-windows-clipboard-crash.md) |
| Unmapping a scrolled window whose adjustment is animating makes GTK 4.22.5 print two criticals and lose count of a frame-clock update -- the runtime's own trigger is only a `Notebook` page switch | [UPSTREAM-gtk-animation-reentry](../issues/UPSTREAM-gtk-animation-reentry.md), no workaround that keeps smooth scrolling |
| `SourceEditor.Completion` offers a word only about five seconds after it was written, later while typing goes on -- GtkSourceView 5.20's words provider waits that long before indexing new text | [UPSTREAM-gtksourceview-words-delay](../issues/UPSTREAM-gtksourceview-words-delay.md), no workaround short of a provider of our own |
| A window that loses its focus while an autohide popover is visible makes GTK print `gtk_widget_is_ancestor: assertion 'GTK_IS_WIDGET (widget)' failed` -- the popover's focus vfunc passes a NULL focus | [UPSTREAM-gtk-popover-null-focus](../issues/UPSTREAM-gtk-popover-null-focus.md), the same code in 4.14 and 4.22, no workaround |
| On Windows, a window maximized from the system title bar shrinks when a menu opens -- GTK 4.24.1's Win32 backend does not read the actual maximized state when it lays the window out | [UPSTREAM-windows-maximize-restyle](../issues/UPSTREAM-windows-maximize-restyle.md) |
| On Windows a program's first HTTP request waited 2.4-3 s, to `127.0.0.1` too -- GIO's proxy resolver (glib-networking 2.90.1) discovers on its own what Windows already knows; the runtime asks Windows through WinHTTP and sends the machine's own addresses direct | [UPSTREAM-windows-proxy-wpad](../issues/UPSTREAM-windows-proxy-wpad.md) |
| With no session bus, opening an address crashes inside GTK -- GTK 4.14.5's `GtkUriLauncher` looks for the OpenURI portal anyway; `Desktop.OpenUri` goes to GIO directly when there is no bus | [UPSTREAM-gtk-uri-launcher-no-bus](../issues/UPSTREAM-gtk-uri-launcher-no-bus.md) |
| `Stop` while a clip is still starting froze the program, and a `Play` after it aborted -- GStreamer 1.28.8's playsink; the runtime readies the video sink first and builds the pipeline again. With no sound server it can still hang | [UPSTREAM-gst-playsink-stopped-early](../issues/UPSTREAM-gst-playsink-stopped-early.md) |
| On a machine with one processor, a clip played right after stopping another that was still starting stayed with no picture, `Playing` true and `Position` 0 -- GStreamer 1.28.8's playbin3 starts its source before its decoder; the runtime starts the decoder first | [UPSTREAM-gst-playbin3-stuck-start](../issues/UPSTREAM-gst-playbin3-stuck-start.md) |
| A text view measured before it has a size scrolls a page past its end -- GTK 4.22.5; the runtime says the size itself | [UPSTREAM-gtk-textview-page-size](../issues/UPSTREAM-gtk-textview-page-size.md) |

## One more thing

If what you are missing is not a runtime capability but a *sentence in this
documentation* — something you had to find out by trial, or that these nine files
say wrongly — that is worth reporting too, and it is cheaper to fix. Say which
file, what you expected it to tell you, and what you had to do instead.
