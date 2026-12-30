# UPSTREAM: a GtkTextView measured before its first allocation never says its page size

## What the application needed

`GotoLine`, `Select` or `Append` on an editor made in the same turn, and an editor
that stops scrolling at its last line.

## What happens

GTK 4.22.5. A text view validates its lines from an idle. When that ends *before*
the first allocation, the allocation finds nothing changed and does not configure
the vertical adjustment: `page-size` stays 0 and `changed` is not raised. A view
120 pixels high over 2182 of text scrolls to 2182 and not to 2062 -- a page of
nothing -- and whoever waits for the size waits for ever.

A plain `TextEditor` did it 4 times in 30; one with a line asked of it, a third of
the times when another was made beside it. `GtkSourceView` was never seen to.

## What the runtime does

`page_tick` in `runtime/src/bta_text.c`: from `map`, the first frame that finds
the view with a height and the adjustment with no page size sets it.

## When it goes

When `testEditorReveal` passes without `page_tick`, several runs in a row.
